// Created on: 2014-10-14
// Created by: Anton POLETAEV
// Copyright (c) 2013-2014 OPEN CASCADE SAS
//
// This file is part of Open CASCADE Technology software library.
//
// This library is free software; you can redistribute it and/or modify it under
// the terms of the GNU Lesser General Public License version 2.1 as published
// by the Free Software Foundation, with special exception defined in the file
// OCCT_LGPL_EXCEPTION.txt. Consult the file LICENSE_LGPL_21.txt included in OCCT
// distribution for complete text of the license and disclaimer of any warranty.
//
// Alternatively, this file may be used under the terms of Open CASCADE
// commercial license or contractual agreement.

#include <StdPrs_Isolines.hxx>

#include <Adaptor3d_CurveOnSurface.hxx>
#include <Adaptor3d_IsoCurve.hxx>
#include <Bnd_Range.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <BVH_Box.hxx>
#include <BVH_Tools.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <Geom2d_Line.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom_BezierSurface.hxx>
#include <GeomAdaptor_Curve.hxx>
#include <gp_Lin2d.hxx>
#include <Hatch_Hatcher.hxx>
#include <NCollection_StdAllocator.hxx>
#include <NCollection_Shared.hxx>
#include <OSD_Parallel.hxx>
#include <Prs3d.hxx>
#include <Prs3d_IsoAspect.hxx>
#include <Poly_Array1OfTriangle.hxx>
#include <Poly_Triangulation.hxx>
#include <StdPrs_DeflectionCurve.hxx>
#include <StdPrs_ToolRFace.hxx>
#include <StdPrs_ShapeTool.hxx>
#include <TColgp_SequenceOfPnt2d.hxx>
#include <TopoDS.hxx>
#include <Standard_ErrorHandler.hxx>
#include <Geom_Surface.hxx>
#include <Geom_OffsetSurface.hxx>
#include <Geom_RectangularTrimmedSurface.hxx>

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
  const gp_Lin2d isoU (const Standard_Real theU) { return gp_Lin2d (gp_Pnt2d (theU, 0.0), gp::DY2d()); }
  const gp_Lin2d isoV (const Standard_Real theV) { return gp_Lin2d (gp_Pnt2d (0.0, theV), gp::DX2d()); }

  typedef NCollection_Shared< NCollection_Vector<StdPrs_Isolines::SegOnIso> > VecOfSegments;
  typedef NCollection_Sequence<Handle(VecOfSegments)> SeqOfVecOfSegments;

  //! Pack isoline segments into polylines.
  static void sortSegments (const SeqOfVecOfSegments&   theSegments,
                            Prs3d_NListOfSequenceOfPnt& thePolylines)
  {
    for (SeqOfVecOfSegments::Iterator aLineIter (theSegments); aLineIter.More(); aLineIter.Next())
    {
      Handle(VecOfSegments)& anIsoSegs = aLineIter.ChangeValue();
      std::stable_sort (anIsoSegs->begin(), anIsoSegs->end());

      Handle(TColgp_HSequenceOfPnt) aPolyline = new TColgp_HSequenceOfPnt();
      thePolylines.Append (aPolyline);
      Standard_Real aLast = 0.0;
      for (VecOfSegments::Iterator aSegIter (*anIsoSegs); aSegIter.More(); aSegIter.Next())
      {
        if (!aPolyline->IsEmpty()
         && Abs (aSegIter.Value()[0].Param - aLast) > Precision::PConfusion())
        {
          aPolyline = new TColgp_HSequenceOfPnt();
          thePolylines.Append (aPolyline);
        }

        aPolyline->Append (aSegIter.Value()[0].Pnt);
        aPolyline->Append (aSegIter.Value()[1].Pnt);
        aLast = aSegIter.Value()[1].Param;
      }
    }
  }

  //! Reorder and adjust to the limit a curve's parameter values.
  //! @param theCurve [in] the curve.
  //! @param theLimit [in] the parameter limit value.
  //! @param theFirst [in/out] the first parameter value.
  //! @param theLast  [in/out] the last parameter value.
  static void findLimits (const Adaptor3d_Curve& theCurve,
                          const Standard_Real    theLimit,
                          Standard_Real&         theFirst,
                          Standard_Real&         theLast)
  {
    theFirst = Max (theCurve.FirstParameter(), theFirst);
    theLast  = Min (theCurve.LastParameter(), theLast);

    Standard_Boolean isFirstInf = Precision::IsNegativeInfinite (theFirst);
    Standard_Boolean isLastInf  = Precision::IsPositiveInfinite (theLast);

    if (!isFirstInf && !isLastInf)
    {
      return;
    }

    gp_Pnt aP1, aP2;
    Standard_Real aDelta = 1.0;
    if (isFirstInf && isLastInf)
    {
      do
      {
        aDelta *= 2.0;
        theFirst = -aDelta;
        theLast  =  aDelta;
        theCurve.D0 (theFirst, aP1);
        theCurve.D0 (theLast,  aP2);
      }
      while (aP1.Distance (aP2) < theLimit);
    }
    else if (isFirstInf)
    {
      theCurve.D0 (theLast, aP2);
      do
      {
        aDelta *= 2.0;
        theFirst = theLast - aDelta;
        theCurve.D0 (theFirst, aP1);
      }
      while (aP1.Distance (aP2) < theLimit);
    }
    else if (isLastInf)
    {
      theCurve.D0 (theFirst, aP1);
      do
      {
        aDelta *= 2.0;
        theLast = theFirst + aDelta;
        theCurve.D0 (theLast, aP2);
      }
      while (aP1.Distance (aP2) < theLimit);
    }
  }

  //! Collects trimming segments (pairs of UV points) restricting the face
  //! and computes the tolerance for hatching.
  //! @param[in] theSurface  the surface.
  //! @param[in] theEdgeTool  the iterator over edges restricting the face.
  //! @param[in] theSamplerDeflection  the deflection for sampling edge uv curves.
  //! @param[in] theUVLimit  the u, v parameter value limit.
  //! @param[out] theTrimPoints  the sequence of pairs of UV points of trimming segments.
  //! @param[out] theHatchingTolerance  the tolerance for intersections.
  static void collectFaceTrimPoints(const Handle(BRepAdaptor_Surface)& theSurface,
                                    StdPrs_ToolRFace&                  theEdgeTool,
                                    const Standard_Real                theSamplerDeflection,
                                    const Standard_Real                theUVLimit,
                                    TColgp_SequenceOfPnt2d&            theTrimPoints,
                                    Standard_Real&                     theHatchingTolerance)
  {
    TopLoc_Location aFaceLoc, anEdgeLoc;
    const Handle(Poly_Triangulation)& aTris = BRep_Tool::Triangulation(theSurface->Face(), aFaceLoc);
    for (theEdgeTool.Init(); theEdgeTool.More(); theEdgeTool.Next())
    {
      TopAbs_Orientation anOrientation = theEdgeTool.Orientation();
      const Adaptor2d_Curve2d* anEdgeCurve = &theEdgeTool.Value();
      if (anEdgeCurve->GetType() != GeomAbs_Line && !aTris.IsNull() && aTris->HasUVNodes())
      {
        const Handle(Poly_PolygonOnTriangulation)& aPolyOnTri =
          BRep_Tool::PolygonOnTriangulation(theEdgeTool.Edge(), aTris, anEdgeLoc);
        if (!aPolyOnTri.IsNull())
        {
          const Standard_Integer aNbPoints = aPolyOnTri->NbNodes();
          for (Standard_Integer aSegIter = 1; aSegIter < aNbPoints; ++aSegIter)
          {
            const Standard_Integer anInd1 = aPolyOnTri->Node(anOrientation == TopAbs_FORWARD ? aSegIter : aNbPoints - aSegIter + 1);
            const Standard_Integer anInd2 = aPolyOnTri->Node(anOrientation == TopAbs_FORWARD ? aSegIter + 1 : aNbPoints - aSegIter);
            const gp_Pnt2d aP1 = aTris->UVNode(anInd1);
            const gp_Pnt2d aP2 = aTris->UVNode(anInd2);
            theHatchingTolerance = Min(aP1.SquareDistance(aP2), theHatchingTolerance);
            theTrimPoints.Append(aP1);
            theTrimPoints.Append(aP2);
          }
          continue;
        }
      }

      if (anEdgeCurve->GetType() != GeomAbs_Line)
      {
        GCPnts_QuasiUniformDeflection aSampler (*anEdgeCurve, theSamplerDeflection);
        if (!aSampler.IsDone())
          continue;

        const Standard_Integer aNbPoints = aSampler.NbPoints();
        for (Standard_Integer aSegIter = 1; aSegIter < aNbPoints; ++aSegIter)
        {
          const gp_Pnt aPnt1 = aSampler.Value(anOrientation == TopAbs_FORWARD ? aSegIter : aNbPoints - aSegIter + 1);
          const gp_Pnt aPnt2 = aSampler.Value(anOrientation == TopAbs_FORWARD ? aSegIter + 1 : aNbPoints - aSegIter);

          const gp_Pnt2d aP1(aPnt1.X(), aPnt1.Y());
          const gp_Pnt2d aP2(aPnt2.X(), aPnt2.Y());

          theHatchingTolerance = Min(aP1.SquareDistance(aP2), theHatchingTolerance);

          theTrimPoints.Append(aP1);
          theTrimPoints.Append(aP2);
        }
      }
      else
      {
        Standard_Real aU1 = anEdgeCurve->FirstParameter();
        Standard_Real aU2 = anEdgeCurve->LastParameter();

        // MSV 17.08.06 OCC13144: U2 occurred less than U1, to overcome it
        // ensure that distance U2-U1 is not greater than aLimit*2,
        // if greater then choose an origin and use aLimit to define
        // U1 and U2 anew.
        Standard_Real anOrigin = 0.0;

        if (!Precision::IsNegativeInfinite(aU1) || !Precision::IsPositiveInfinite(aU2))
        {
          if (Precision::IsNegativeInfinite(aU1))
          {
            anOrigin = aU2 - theUVLimit;
          }
          else if (Precision::IsPositiveInfinite(aU2))
          {
            anOrigin = aU1 + theUVLimit;
          }
          else
          {
            anOrigin = (aU1 + aU2) * 0.5;
          }
        }

        aU1 = Max(anOrigin - theUVLimit, aU1);
        aU2 = Min(anOrigin + theUVLimit, aU2);

        gp_Pnt2d aP1 = anEdgeCurve->Value(aU1);
        gp_Pnt2d aP2 = anEdgeCurve->Value(aU2);

        theHatchingTolerance = Min(aP1.SquareDistance(aP2), theHatchingTolerance);

        theTrimPoints.Append(anOrientation == TopAbs_FORWARD ? aP1 : aP2);
        theTrimPoints.Append(anOrientation == TopAbs_FORWARD ? aP2 : aP1);
      }
    }
  }

  // Protect from too dense definition
  static constexpr Standard_Integer MaxNbHatchOffsets = 2000;
  static constexpr Standard_Integer MaxNbHatchDashes  = 1000;

  //! Re-scale hatch pattern parameters from metric-like units to the parametric space of the face,
  //! whose U/V units may differ considerably (e.g. radians and length units on cylinder side face).
  //! @param[in] thePattern  the original pattern definition
  //! @param[in] theUScale   the U scale factor
  //! @param[in] theVScale   the V scale factor
  //! @return the scaled pattern.
  static StdPrs_HatchPattern scaleHatchPattern(const StdPrs_HatchPattern& thePattern,
                                               const Standard_Real        theUScale,
                                               const Standard_Real        theVScale)
  {
    StdPrs_HatchPattern aScaledPattern;
    aScaledPattern.reserve(thePattern.size());
    for (const StdPrs_HatchLine& aLineOriginal : thePattern)
    {
      StdPrs_HatchLine aLine = aLineOriginal;
      aLine.BasePoint = Graphic3d_Vec2d(aLine.BasePoint.x() * theUScale, aLine.BasePoint.y() * theVScale);
      aLine.Offset    = Graphic3d_Vec2d(aLine.Offset.x()    * theUScale, aLine.Offset.y()    * theVScale);
      const Graphic3d_Vec2d aMainDir = aLineOriginal.MainDirection();
      const double aDashScale = std::sqrt((aMainDir.x() * theUScale) * (aMainDir.x() * theUScale)
                                        + (aMainDir.y() * theVScale) * (aMainDir.y() * theVScale));
      aLine.Angle = std::atan2(aMainDir.y() * theVScale, aMainDir.x() * theUScale);
      for (double& aDashIter : aLine.Dashes)
        aDashIter *= aDashScale;

      aScaledPattern.push_back(aLine);
    }
    return aScaledPattern;
  }

  //! Generate the family of hatch lines covering the UV box for each pattern line.
  //! The dash phase of each line is anchored at the line origin (base point shifted by the offset vector),
  //! so that hatching of neighboring faces with the same pattern is visually sewn.
  //! @param[in] thePattern  the hatch pattern definition.
  //! @param[in] theBoxCorners  the UV box corners.
  //! @param[out] theLines  the generated hatch lines.
  //! @param[out] thePatternOfLine  the index of the pattern line for each generated line.
  static void generateHatchLines(const StdPrs_HatchPattern&     thePattern,
                                 const gp_Pnt2d*                theBoxCorners,
                                 std::vector<gp_Lin2d>&         theLines,
                                 std::vector<Standard_Integer>& thePatternOfLine)
  {
    for (size_t aPatternIdx = 0; aPatternIdx < thePattern.size(); ++aPatternIdx)
    {
      const StdPrs_HatchLine& aPatternLine = thePattern[aPatternIdx];
      const Graphic3d_Vec2d aMainDir = aPatternLine.MainDirection();
      const Graphic3d_Vec2d anOffset = aPatternLine.Offset;
      const Graphic3d_Vec2d aPerpDir (-aMainDir.y(), aMainDir.x());
      const gp_Dir2d aMainDir2d (aMainDir.x(), aMainDir.y());

      // take all family lines covering the UV box;
      // neighbor lines are shifted by the offset vector, whose component perpendicular
      // to the main direction defines the distance between the lines
      Standard_Real aPerpMin =  RealLast(), aPerpMax = -RealLast();
      for (Standard_Integer aCornerIter = 0; aCornerIter < 4; ++aCornerIter)
      {
        const Standard_Real aProj = theBoxCorners[aCornerIter].X() * aPerpDir.x()
                                  + theBoxCorners[aCornerIter].Y() * aPerpDir.y();
        aPerpMin = Min (aPerpMin, aProj);
        aPerpMax = Max (aPerpMax, aProj);
      }
      const Graphic3d_Vec2d& aBasePnt = aPatternLine.BasePoint;
      const Standard_Real aBasePerp = aBasePnt.x() * aPerpDir.x() + aBasePnt.y() * aPerpDir.y();
      const Standard_Real aPerpStep = anOffset.x() * aPerpDir.x() + anOffset.y() * aPerpDir.y();
      if (Abs (aPerpStep) <= Precision::Confusion())
      {
        continue; // offset vector is parallel to the main direction
      }
      Standard_Real aJFirst = std::floor(Min((aPerpMin - aBasePerp) / aPerpStep,
                                             (aPerpMax - aBasePerp) / aPerpStep));
      Standard_Real aJLast  = std::ceil (Max((aPerpMin - aBasePerp) / aPerpStep,
                                             (aPerpMax - aBasePerp) / aPerpStep));
      // protect visualization from too dense hatching definition
      if (aJLast - aJFirst + 1.0 > MaxNbHatchOffsets)
      {
        aJFirst = std::floor(0.5 * (aJFirst + aJLast)) - 0.5 * MaxNbHatchOffsets;
        aJLast  = aJFirst + MaxNbHatchOffsets - 1.0;
      }
      for (Standard_Real aJIter = aJFirst; aJIter <= aJLast; aJIter += 1.0)
      {
        const Graphic3d_Vec2d anOrigin = aBasePnt + anOffset * aJIter;
        theLines.push_back(gp_Lin2d(gp_Pnt2d (anOrigin.x(), anOrigin.y()), aMainDir2d));
        thePatternOfLine.push_back(Standard_Integer (aPatternIdx));
      }
    }
  }

  //! Evaluates 3D points of the hatch line UV segment and appends the polyline to the result.
  static void addHatchPolyline(Adaptor3d_CurveOnSurface&   theCurve,
                               const Standard_Real         theStart,
                               const Standard_Real         theEnd,
                               const Standard_Real         theDeflection,
                               const Standard_Real         theDeviationAngle,
                               Prs3d_NListOfSequenceOfPnt& thePolylines)
  {
    if (theEnd - theStart <= Precision::Confusion())
      return;

    Handle(TColgp_HSequenceOfPnt) aPoints = new TColgp_HSequenceOfPnt();
    StdPrs_DeflectionCurve::Add(Handle(Prs3d_Presentation)(),
                                theCurve,
                                theStart, theEnd,
                                theDeflection,
                                aPoints->ChangeSequence(),
                                theDeviationAngle,
                                Standard_False);
    if (aPoints->Length() >= 2)
      thePolylines.Append(aPoints);
  }

  //! Emits the 3D polylines for the hatch line segment within [theStart, theEnd] parameters
  //! along the line, taking the dashes cycle of the pattern line into account.
  //! The dashes cycle is aligned with the line anchoring point (parameter 0),
  //! so that dashes of neighboring faces with the same pattern are visually sewn.
  static void emitHatchSegment(const StdPrs_HatchLine&     thePatternLine,
                               Adaptor3d_CurveOnSurface&   theCurve,
                               const Standard_Real         theStart,
                               const Standard_Real         theEnd,
                               const Standard_Real         theDeflection,
                               const Standard_Real         theDeviationAngle,
                               Prs3d_NListOfSequenceOfPnt& thePolylines)
  {
    if (theEnd - theStart <= Precision::Confusion())
      return;

    const double aDashesLen = thePatternLine.DashesLength();
    if (aDashesLen <= Precision::Confusion())
    {
      // solid line
      addHatchPolyline(theCurve, theStart, theEnd, theDeflection, theDeviationAngle, thePolylines);
      return;
    }

    const size_t aNbDashes = thePatternLine.Dashes.size();
    const double aCycleFirst = std::floor(theStart / aDashesLen) * aDashesLen;
    const double aCycleLast  = std::ceil (theEnd   / aDashesLen) * aDashesLen;

    double aPnt1Pos = aCycleFirst;
    double aPnt2Pos = 0.0;
    size_t aNbSplits = size_t(std::round((aCycleLast - aCycleFirst) / aDashesLen) + 1) * aNbDashes;
    if (aNbSplits > size_t(MaxNbHatchDashes))
    {
      aNbSplits = MaxNbHatchDashes;
    }

    for (size_t aDashIter = 0; aDashIter < aNbSplits; ++aDashIter)
    {
      const size_t aDashMod = aDashIter % aNbDashes;
      const double aDash    = thePatternLine.Dashes[aDashMod];
      aPnt2Pos = aPnt1Pos + Abs(aDash);
      if (aDash < 0.0 // negative value means 'pen up'
      || aPnt2Pos < theStart
      || aPnt1Pos > theEnd)
      {
        // also skip dashes overrun out of the segment (appeared due to alignment)
        aPnt1Pos = aPnt2Pos;
        continue;
      }

      double aDashStart = aPnt1Pos;
      if (aDash < Precision::Confusion())
        aDashStart -= aDashesLen / 100.0; // zero value means a dot; display it as a short segment

      // clamp the dash by the segment
      addHatchPolyline(theCurve, Max (aDashStart, theStart), Min (aPnt2Pos, theEnd),
                       theDeflection, theDeviationAngle, thePolylines);
      aPnt1Pos = aPnt2Pos;
    }
  }

  //! Find hatch line segment on a triangle.
  //! @param[in] theLine  the hatch line in uv coordinates.
  //! @param[in] theNodesXYZ  the XYZ coordinates of triangle nodes.
  //! @param[in] theNodesUV  the UV coordinates of triangle nodes.
  //! @param[out] theSegment  the XYZ points of crossed triangle's links
  //!                         with parameters along the hatch line.
  //! @return TRUE if the line passes through the triangle.
  static Standard_Boolean findHatchSegmentOnTriangulation(const gp_Lin2d&            theLine,
                                                          const gp_Pnt*              theNodesXYZ,
                                                          const gp_Pnt2d*            theNodesUV,
                                                          StdPrs_Isolines::SegOnIso& theSegment)
  {
    const gp_XY aDirXY = theLine.Direction().XY();
    const double aLocProj = theLine.Location().X() * aDirXY.X() + theLine.Location().Y() * aDirXY.Y();
    auto aParamOf = [=] (const gp_Pnt2d& thePnt)
    {
      return thePnt.X() * aDirXY.X() + thePnt.Y() * aDirXY.Y() - aLocProj;
    };

    Standard_Integer aNPoints = 0;
    for (Standard_Integer aLinkIter = 0; aLinkIter < 3 && aNPoints < 2; ++aLinkIter)
    {
      const gp_Pnt2d& aNodeUV1 = theNodesUV[aLinkIter];
      const gp_Pnt2d& aNodeUV2 = theNodesUV[(aLinkIter + 1) % 3];
      const gp_Pnt& aNode1 = theNodesXYZ[aLinkIter];
      const gp_Pnt& aNode2 = theNodesXYZ[(aLinkIter + 1) % 3];

      // Compute distance of uv points to the line taking into consideration their relative
      // location against the line (left or right).
      // Null value for a node means that the line crosses the node.
      // Both positive or negative means that the line does not cross the segment.
      Standard_Boolean isLeftUV1 = (aDirXY ^ gp_Vec2d(theLine.Location(), aNodeUV1).XY()) > 0.0;
      Standard_Boolean isLeftUV2 = (aDirXY ^ gp_Vec2d(theLine.Location(), aNodeUV2).XY()) > 0.0;
      Standard_Real aDistanceUV1 = isLeftUV1 ? theLine.Distance(aNodeUV1) : -theLine.Distance(aNodeUV1);
      Standard_Real aDistanceUV2 = isLeftUV2 ? theLine.Distance(aNodeUV2) : -theLine.Distance(aNodeUV2);

      // Line crosses first point of an edge.
      if (Abs(aDistanceUV1) < Precision::PConfusion())
      {
        theSegment[aNPoints].Param = aParamOf(aNodeUV1);
        theSegment[aNPoints].Pnt   = aNode1;
        ++aNPoints;
        continue;
      }

      // Line crosses second point of an edge.
      if (Abs(aDistanceUV2) < Precision::PConfusion())
      {
        theSegment[aNPoints].Param = aParamOf(aNodeUV2);
        theSegment[aNPoints].Pnt   = aNode2;

        ++aNPoints;
        ++aLinkIter;
        continue;
      }

      // Line does not cross the triangle link.
      if (aDistanceUV1 * aDistanceUV2 > 0.0)
        continue;

      // Line crosses degenerated link.
      if (aNode1.SquareDistance(aNode2) < Precision::PConfusion())
      {
        theSegment[aNPoints].Param = aParamOf(aNodeUV1);
        theSegment[aNPoints].Pnt   = aNode1;
        ++aNPoints;
        continue;
      }

      // Derive cross-point from parametric coordinates.
      const Standard_Real anAlpha = Abs(aDistanceUV1) / (Abs(aDistanceUV1) + Abs(aDistanceUV2));
      const Standard_Real aCrossU = aNodeUV1.X() + anAlpha * (aNodeUV2.X() - aNodeUV1.X());
      const Standard_Real aCrossV = aNodeUV1.Y() + anAlpha * (aNodeUV2.Y() - aNodeUV1.Y());

      // Do linear interpolation of point coordinates using triangulation nodes,
      // so that the segment ends lie exactly on the displayed triangulation.
      theSegment[aNPoints].Param = aParamOf(gp_Pnt2d (aCrossU, aCrossV));
      theSegment[aNPoints].Pnt   = (aNode2.XYZ() - aNode1.XYZ()) * anAlpha + aNode1.XYZ();
      ++aNPoints;
    }

    if (aNPoints != 2
     || Abs(theSegment[1].Param - theSegment[0].Param) <= Precision::PConfusion())
      return false;

    if (theSegment[1].Param < theSegment[0].Param)
      std::swap(theSegment[0], theSegment[1]);

    return true;
  }

  //! Emits 3D polylines for the hatch line segments collected on triangulation,
  //! taking the dashes cycle of the pattern line into account.
  //! The dashes cycle is aligned with the line anchoring point (parameter 0),
  //! so that dashes of neighboring faces with the same pattern are visually sewn.
  static void emitHatchTriangulationLine(const StdPrs_HatchLine&                       thePatternLine,
                                         const std::vector<StdPrs_Isolines::SegOnIso>& theSegments,
                                         Prs3d_NListOfSequenceOfPnt&                   thePolylines)
  {
    std::vector<StdPrs_Isolines::SegOnIso> aSortedSegs(theSegments);
    std::stable_sort(aSortedSegs.begin(), aSortedSegs.end());
    if (aSortedSegs.empty())
    {
      return;
    }

    Standard_Real aPFirst = aSortedSegs.front()[0].Param;
    Standard_Real aPLast  = aPFirst;
    for (const StdPrs_Isolines::SegOnIso& aSegIter : aSortedSegs)
    {
      aPFirst = Min(aPFirst, aSegIter[0].Param);
      aPLast  = Max(aPLast,  aSegIter[1].Param);
    }

    const double aDashesLen = thePatternLine.DashesLength();
    if (aDashesLen <= Precision::Confusion())
    {
      // solid line
      Handle(TColgp_HSequenceOfPnt) aPolyline = new TColgp_HSequenceOfPnt();
      thePolylines.Append(aPolyline);
      double aLast = 0.0;
      for (const StdPrs_Isolines::SegOnIso& aSegIter : aSortedSegs)
      {
        if (!aPolyline->IsEmpty()
         && Abs(aSegIter[0].Param - aLast) > Precision::PConfusion())
        {
          aPolyline = new TColgp_HSequenceOfPnt();
          thePolylines.Append(aPolyline);
        }
        aPolyline->Append(aSegIter[0].Pnt);
        aPolyline->Append(aSegIter[1].Pnt);
        aLast = aSegIter[1].Param;
      }
      return;
    }

    // interpolate 3D point within a segment by parameter along the line
    auto aPointAtParam = [](const StdPrs_Isolines::SegOnIso& theSeg, const double theParam)
    {
      const double anAlpha = (theParam - theSeg[0].Param) / (theSeg[1].Param - theSeg[0].Param);
      return gp_Pnt((theSeg[1].Pnt.XYZ() - theSeg[0].Pnt.XYZ()) * anAlpha + theSeg[0].Pnt.XYZ());
    };

    const size_t aNbDashes = thePatternLine.Dashes.size();
    const double aCycleFirst = std::floor(aPFirst / aDashesLen) * aDashesLen;
    const double aCycleLast  = std::ceil (aPLast  / aDashesLen) * aDashesLen;
    double aPnt1Pos = aCycleFirst;
    double aPnt2Pos = 0.0;
    size_t aNbSplits = size_t(std::round((aCycleLast - aCycleFirst) / aDashesLen) + 1) * aNbDashes;
    if (aNbSplits > size_t(MaxNbHatchDashes))
      aNbSplits = MaxNbHatchDashes;

    for (size_t aDashIter = 0; aDashIter < aNbSplits && aPnt1Pos < aPLast; ++aDashIter)
    {
      const size_t aDashMod = aDashIter % aNbDashes;
      const double aDash    = thePatternLine.Dashes[aDashMod];
      aPnt2Pos = aPnt1Pos + Abs(aDash);
      if (aDash < 0.0) // negative value means 'pen up'
      {
        aPnt1Pos = aPnt2Pos;
        continue;
      }
      double aDashStart = aPnt1Pos;
      if (aDash < Precision::Confusion())
      {
        // zero value means a dot; display it as a short segment
        aDashStart -= aDashesLen / 100.0;
      }
      const double aDashStartClamped = Max(aDashStart, aPFirst);
      const double aDashEnd = Min(aPnt2Pos, aPLast);

      Handle(TColgp_HSequenceOfPnt) aPolyline;
      double aLastParam = 0.0;
      for (const StdPrs_Isolines::SegOnIso& aSegIter : aSortedSegs)
      {
        if (aSegIter[1].Param <= aDashStartClamped
         || aSegIter[0].Param >= aDashEnd)
          continue;

        const double aParam0 = Max(aSegIter[0].Param, aDashStartClamped);
        const double aParam1 = Min(aSegIter[1].Param, aDashEnd);
        if (aParam1 - aParam0 <= Precision::PConfusion())
          continue;

        if (aPolyline.IsNull()
         || Abs (aParam0 - aLastParam) > Precision::PConfusion())
        {
          aPolyline = new TColgp_HSequenceOfPnt();
          thePolylines.Append(aPolyline);
        }
        aPolyline->Append(aPointAtParam(aSegIter, aParam0));
        aPolyline->Append(aPointAtParam(aSegIter, aParam1));
        aLastParam = aParam1;
      }
      aPnt1Pos = aPnt2Pos;
    }
  }

}

//==================================================================
// function : AddOnTriangulation
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnTriangulation (const Handle(Prs3d_Presentation)& thePresentation,
                                          const TopoDS_Face&                theFace,
                                          const Handle(Prs3d_Drawer)&       theDrawer)
{
  Prs3d_NListOfSequenceOfPnt aUPolylines, aVPolylines;
  AddOnTriangulation (theFace, theDrawer, aUPolylines, aVPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->UIsoAspect(), aUPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->VIsoAspect(), aVPolylines);
}

//==================================================================
// function : AddOnTriangulation
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnTriangulation (const TopoDS_Face&          theFace,
                                          const Handle(Prs3d_Drawer)& theDrawer,
                                          Prs3d_NListOfSequenceOfPnt& theUPolylines,
                                          Prs3d_NListOfSequenceOfPnt& theVPolylines)
{
  const Standard_Integer aNbIsoU = theDrawer->UIsoAspect()->Number();
  const Standard_Integer aNbIsoV = theDrawer->VIsoAspect()->Number();
  if (aNbIsoU < 1 && aNbIsoV < 1)
  {
    return;
  }

  // Evaluate parameters for uv isolines.
  TColStd_SequenceOfReal aUIsoParams;
  TColStd_SequenceOfReal aVIsoParams;
  Standard_Real aUmin = 0., aUmax = 0., aVmin = 0., aVmax = 0.;
  UVIsoParameters (theFace, aNbIsoU, aNbIsoV, theDrawer->MaximalParameterValue(), aUIsoParams, aVIsoParams,
                   aUmin, aUmax, aVmin, aVmax);

  // Access surface definition.
  TopLoc_Location aLocSurface;
  Handle(Geom_Surface) aSurface = BRep_Tool::Surface (theFace, aLocSurface);
  if (aSurface.IsNull())
  {
    return;
  }

  // Access triangulation.
  TopLoc_Location aLocTriangulation;
  const Handle(Poly_Triangulation)& aTriangulation = BRep_Tool::Triangulation (theFace, aLocTriangulation);
  if (aTriangulation.IsNull())
  {
    return;
  }

  // Setup equal location for surface and triangulation.
  if (!aLocTriangulation.IsEqual (aLocSurface))
  {
    aSurface = Handle (Geom_Surface)::DownCast (
      aSurface->Transformed ((aLocSurface / aLocTriangulation).Transformation()));
  }

  const Handle(Standard_Type)& TheType = aSurface->DynamicType();
  if (TheType == STANDARD_TYPE(Geom_OffsetSurface))
  {
    Standard_Real u1, u2, v1, v2;
    aSurface->Bounds(u1, u2, v1, v2);
    //Isolines of Offset surfaces are calculated by approximation and
    //cannot be calculated for infinite limits.
    if (Precision::IsInfinite(u1) || Precision::IsInfinite(u2) || 
      Precision::IsInfinite(v1) || Precision::IsInfinite(v2))
    {
      u1 = Max(aUmin, u1);
      u2 = Min(aUmax, u2);
      v1 = Max(aVmin, v1);
      v2 = Min(aVmax, v2);
      aSurface = new Geom_RectangularTrimmedSurface(aSurface, u1, u2, v1, v2);
    }
  }

  addOnTriangulation (aTriangulation, aSurface, aLocTriangulation, aUIsoParams, aVIsoParams, theUPolylines, theVPolylines);
}

//==================================================================
// function : AddOnTriangulation
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnTriangulation (const Handle(Prs3d_Presentation)& thePresentation,
                                          const Handle(Poly_Triangulation)& theTriangulation,
                                          const Handle(Geom_Surface)&       theSurface,
                                          const TopLoc_Location&            theLocation,
                                          const Handle(Prs3d_Drawer)&       theDrawer,
                                          const TColStd_SequenceOfReal&     theUIsoParams,
                                          const TColStd_SequenceOfReal&     theVIsoParams)
{
  Prs3d_NListOfSequenceOfPnt aUPolylines, aVPolylines;
  addOnTriangulation (theTriangulation, theSurface, theLocation, theUIsoParams, theVIsoParams, aUPolylines, aVPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->UIsoAspect(), aUPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->VIsoAspect(), aVPolylines);
}

//==================================================================
// function : addOnTriangulation
// purpose  :
//==================================================================
void StdPrs_Isolines::addOnTriangulation (const Handle(Poly_Triangulation)& theTriangulation,
                                          const Handle(Geom_Surface)&       theSurface,
                                          const TopLoc_Location&            theLocation,
                                          const TColStd_SequenceOfReal&     theUIsoParams,
                                          const TColStd_SequenceOfReal&     theVIsoParams,
                                          Prs3d_NListOfSequenceOfPnt&       theUPolylines,
                                          Prs3d_NListOfSequenceOfPnt&       theVPolylines)
{
  for (Standard_Integer anUVIter = 0; anUVIter < 2; ++anUVIter)
  {
    const Standard_Boolean        isUIso      = anUVIter == 0;
    const TColStd_SequenceOfReal& anIsoParams = isUIso ? theUIsoParams : theVIsoParams;
    const Standard_Integer aNbIsolines = anIsoParams.Length();
    if (aNbIsolines == 0)
    {
      continue;
    }

    SeqOfVecOfSegments aPolylines;
    TColStd_Array1OfInteger anIsoIndexes (1, aNbIsolines);
    anIsoIndexes.Init (-1);
    for (Standard_Integer anIsoIdx = 1; anIsoIdx <= aNbIsolines; ++anIsoIdx)
    {
      const gp_Lin2d anIsolineUV = isUIso ? isoU (anIsoParams.Value (anIsoIdx)) : isoV (anIsoParams.Value (anIsoIdx));
      Handle(VecOfSegments) anIsoPnts;
      if (anIsoIndexes.Value (anIsoIdx) != -1)
      {
        anIsoPnts = aPolylines.ChangeValue (anIsoIndexes.Value (anIsoIdx));
      }

      for (Standard_Integer aTriIter = 1; aTriIter <= theTriangulation->NbTriangles(); ++aTriIter)
      {
        Standard_Integer aNodeIdxs[3];
        theTriangulation->Triangle (aTriIter).Get (aNodeIdxs[0], aNodeIdxs[1],aNodeIdxs[2]);
        const gp_Pnt aNodesXYZ[3] = { theTriangulation->Node (aNodeIdxs[0]),
                                      theTriangulation->Node (aNodeIdxs[1]),
                                      theTriangulation->Node (aNodeIdxs[2]) };
        const gp_Pnt2d aNodesUV[3] = { theTriangulation->UVNode (aNodeIdxs[0]),
                                       theTriangulation->UVNode (aNodeIdxs[1]),
                                       theTriangulation->UVNode (aNodeIdxs[2]) };

        // Find intersections with triangle in uv space and its projection on triangulation.
        SegOnIso aSegment;
        if (!findSegmentOnTriangulation (theSurface, isUIso, anIsolineUV, aNodesXYZ, aNodesUV, aSegment))
        {
          continue;
        }

        if (anIsoPnts.IsNull())
        {
          aPolylines.Append (new VecOfSegments());
          anIsoIndexes.SetValue (anIsoIdx, aPolylines.Size());
          anIsoPnts = aPolylines.ChangeValue (anIsoIndexes.Value (anIsoIdx));
        }

        if (!theLocation.IsIdentity())
        {
          aSegment[0].Pnt.Transform (theLocation);
          aSegment[1].Pnt.Transform (theLocation);
        }
        anIsoPnts->Append (aSegment);
      }
    }

    sortSegments (aPolylines, isUIso ? theUPolylines : theVPolylines);
  }
}

//==================================================================
// function : AddOnSurface
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnSurface (const Handle(Prs3d_Presentation)& thePresentation,
                                    const TopoDS_Face&                theFace,
                                    const Handle(Prs3d_Drawer)&       theDrawer,
                                    const Standard_Real               theDeflection)
{
  Prs3d_NListOfSequenceOfPnt aUPolylines, aVPolylines;
  AddOnSurface (theFace, theDrawer, theDeflection, aUPolylines, aVPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->UIsoAspect(), aUPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->VIsoAspect(), aVPolylines);
}

//==================================================================
// function : AddOnSurface
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnSurface (const TopoDS_Face&          theFace,
                                    const Handle(Prs3d_Drawer)& theDrawer,
                                    const Standard_Real         theDeflection,
                                    Prs3d_NListOfSequenceOfPnt& theUPolylines,
                                    Prs3d_NListOfSequenceOfPnt& theVPolylines)
{
  const Standard_Integer aNbIsoU = theDrawer->UIsoAspect()->Number();
  const Standard_Integer aNbIsoV = theDrawer->VIsoAspect()->Number();
  if (aNbIsoU < 1 && aNbIsoV < 1)
  {
    return;
  }

  // Evaluate parameters for uv isolines.
  TColStd_SequenceOfReal aUIsoParams, aVIsoParams;
  Standard_Real aUmin = 0., aUmax = 0., aVmin = 0., aVmax = 0.;
  UVIsoParameters (theFace, aNbIsoU, aNbIsoV, theDrawer->MaximalParameterValue(), aUIsoParams, aVIsoParams,
                   aUmin, aUmax, aVmin, aVmax);

  BRepAdaptor_Surface aSurface (theFace);
  addOnSurface (new BRepAdaptor_Surface (aSurface),
                theDrawer,
                theDeflection,
                aUIsoParams,
                aVIsoParams,
                theUPolylines,
                theVPolylines);
}

//==================================================================
// function : AddOnSurface
// purpose  :
//==================================================================
void StdPrs_Isolines::AddOnSurface (const Handle(Prs3d_Presentation)&   thePresentation,
                                    const Handle(BRepAdaptor_Surface)& theSurface,
                                    const Handle(Prs3d_Drawer)&         theDrawer,
                                    const Standard_Real                 theDeflection,
                                    const TColStd_SequenceOfReal&       theUIsoParams,
                                    const TColStd_SequenceOfReal&       theVIsoParams)
{
  Prs3d_NListOfSequenceOfPnt aUPolylines, aVPolylines;
  addOnSurface (theSurface, theDrawer, theDeflection, theUIsoParams, theVIsoParams, aUPolylines, aVPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->UIsoAspect(), aUPolylines);
  Prs3d::AddPrimitivesGroup (thePresentation, theDrawer->VIsoAspect(), aVPolylines);
}

//==================================================================
// function : addOnSurface
// purpose  :
//==================================================================
void StdPrs_Isolines::addOnSurface (const Handle(BRepAdaptor_Surface)& theSurface,
                                    const Handle(Prs3d_Drawer)&         theDrawer,
                                    const Standard_Real                 theDeflection,
                                    const TColStd_SequenceOfReal&       theUIsoParams,
                                    const TColStd_SequenceOfReal&       theVIsoParams,
                                    Prs3d_NListOfSequenceOfPnt&         theUPolylines,
                                    Prs3d_NListOfSequenceOfPnt&         theVPolylines)
{
  // Choose a deflection for sampling edge uv curves.
  Standard_Real aUVLimit = theDrawer->MaximalParameterValue();
  Standard_Real aUmin  = Max (theSurface->FirstUParameter(), -aUVLimit);
  Standard_Real aUmax  = Min (theSurface->LastUParameter(),   aUVLimit);
  Standard_Real aVmin  = Max (theSurface->FirstVParameter(), -aUVLimit);
  Standard_Real aVmax  = Min (theSurface->LastVParameter(),   aUVLimit);
  Standard_Real aSamplerDeflection = Max (aUmax - aUmin, aVmax - aVmin) * theDrawer->DeviationCoefficient();
  Standard_Real aHatchingTolerance = RealLast();

  try
  {
    OCC_CATCH_SIGNALS
    // Determine edge points for trimming uv hatch region.
    TColgp_SequenceOfPnt2d aTrimPoints;
    StdPrs_ToolRFace anEdgeTool (theSurface);
    collectFaceTrimPoints(theSurface, anEdgeTool, aSamplerDeflection, aUVLimit, aTrimPoints, aHatchingTolerance);

    // re-calculate UV-range basing on p-curves tessellation
    Bnd_Range aTrimU, aTrimV;
    for (Standard_Integer anI = 1; anI <= aTrimPoints.Length(); ++anI)
    {
      const gp_Pnt2d& aTrimPnt = aTrimPoints.Value (anI);
      aTrimU.Add (aTrimPnt.X());
      aTrimV.Add (aTrimPnt.Y());
    }
    // ignore p-curves tessellation under sampler deflection - it might clamp range
    if (!aTrimU.IsVoid() && aTrimU.Delta() <= aSamplerDeflection)
    {
      aTrimU.SetVoid();
    }
    if (!aTrimV.IsVoid() && aTrimV.Delta() <= aSamplerDeflection)
    {
      aTrimV.SetVoid();
    }

    // Compute a hatching tolerance.
    aHatchingTolerance *= 0.1;
    aHatchingTolerance = Max (Precision::Confusion(), aHatchingTolerance);
    aHatchingTolerance = Min (1.0E-5, aHatchingTolerance);

    // Load isolines into hatcher.
    Hatch_Hatcher aHatcher (aHatchingTolerance, anEdgeTool.IsOriented());

    for (Standard_Integer anIso = 1; anIso <= theUIsoParams.Length(); ++anIso)
    {
      const Standard_Real anIsoParamU = theUIsoParams.Value (anIso);
      if (aTrimU.IsVoid()
      || !aTrimU.IsOut (anIsoParamU))
      {
        aHatcher.AddXLine (anIsoParamU);
      }
    }
    for (Standard_Integer anIso = 1; anIso <= theVIsoParams.Length(); ++anIso)
    {
      const Standard_Real anIsoParamV = theVIsoParams.Value (anIso);
      if (aTrimV.IsVoid()
      || !aTrimV.IsOut (anIsoParamV))
      {
        aHatcher.AddYLine (anIsoParamV);
      }
    }

    // Trim hatching region.
    for (Standard_Integer anI = 1; anI <= aTrimPoints.Length(); anI += 2)
    {
      aHatcher.Trim (aTrimPoints (anI), aTrimPoints (anI + 1));
    }

    // Use surface definition for evaluation of Bezier, B-spline surface.
    // Use isoline adapter for other types of surfaces.
    GeomAbs_SurfaceType  aSurfType = theSurface->GetType();
    Handle(Geom_Surface) aBSurface;
    GeomAdaptor_Curve    aBSurfaceCurve;
    Adaptor3d_IsoCurve   aCanonicalCurve;
    if (aSurfType == GeomAbs_BezierSurface)
    {
      aBSurface = theSurface->Bezier();
    }
    else if (aSurfType == GeomAbs_BSplineSurface)
    {
      aBSurface = theSurface->BSpline();
    }
    else
    {
      aCanonicalCurve.Load (theSurface);
    }

    // For each isoline: compute its segments.
    for (Standard_Integer anI = 1; anI <= aHatcher.NbLines(); anI++)
    {
      Standard_Real anIsoParam = aHatcher.Coordinate (anI);
      Standard_Boolean isIsoU  = aHatcher.IsXLine (anI);

      // For each isoline's segment: evaluate its points.
      for (Standard_Integer aJ = 1; aJ <= aHatcher.NbIntervals (anI); aJ++)
      {
        Standard_Real aSegmentP1 = aHatcher.Start (anI, aJ);
        Standard_Real aSegmentP2 = aHatcher.End (anI, aJ);

        if (!aBSurface.IsNull())
        {
          aBSurfaceCurve.Load (isIsoU ? aBSurface->UIso (anIsoParam) : aBSurface->VIso (anIsoParam));

          findLimits (aBSurfaceCurve, aUVLimit, aSegmentP1, aSegmentP2);

          if (aSegmentP2 - aSegmentP1 <= Precision::Confusion())
          {
            continue;
          }
        }
        else
        {
          aCanonicalCurve.Load (isIsoU ? GeomAbs_IsoU : GeomAbs_IsoV, anIsoParam, aSegmentP1, aSegmentP2);

          findLimits (aCanonicalCurve, aUVLimit, aSegmentP1, aSegmentP2);

          if (aSegmentP2 - aSegmentP1 <= Precision::Confusion())
          {
            continue;
          }
        }
        Adaptor3d_Curve* aCurve = aBSurface.IsNull() ? (Adaptor3d_Curve*) &aCanonicalCurve
          : (Adaptor3d_Curve*) &aBSurfaceCurve;

        Handle(TColgp_HSequenceOfPnt) aPoints = new TColgp_HSequenceOfPnt();
        StdPrs_DeflectionCurve::Add (Handle(Prs3d_Presentation)(),
                                     *aCurve,
                                     aSegmentP1,
                                     aSegmentP2,
                                     theDeflection,
                                     aPoints->ChangeSequence(),
                                     theDrawer->DeviationAngle(),
                                     Standard_False);
        if (aPoints->IsEmpty())
        {
          continue;
        }

        if (isIsoU)
        {
          theUPolylines.Append (aPoints);
        }
        else
        {
          theVPolylines.Append (aPoints);
        }
      }
    }
  }
  catch (Standard_Failure const&)
  {
    // ...
  }
}

//==================================================================
// function : AddHatch
//==================================================================
void StdPrs_Isolines::AddHatch(Prs3d_NListOfSequenceOfPnt& thePolylines,
                               const TopoDS_Shape&         theShape,
                               const StdPrs_HatchPattern&  thePattern,
                               const Handle(Prs3d_Drawer)& theDrawer,
                               const Standard_Real         theDeflection,
                               const Standard_Boolean      theToRescaleParams,
                               const Standard_Boolean      theToIgnoreFaceBounds)
{
  if (theShape.IsNull())
    return;

  for (const TopoDS_Shape& aFaceIter : TopExp_Explorer(theShape, TopAbs_FACE))
  {
    const TopoDS_Face& aFace = TopoDS::Face(aFaceIter);
    if (theDrawer->IsoOnTriangulation() && StdPrs_ToolTriangulatedShape::IsTriangulated(aFace))
    {
      addHatchOnTriangulation(thePolylines, aFace, thePattern, theToRescaleParams);
      continue;
    }

    Handle(BRepAdaptor_Surface) aSurface = new BRepAdaptor_Surface(aFace);
    addHatchOnSurface(thePolylines, aSurface, thePattern, theDrawer, theDeflection,
                      theToRescaleParams, theToIgnoreFaceBounds);
  }
}

//==================================================================
// function : addHatchOnSurface
//==================================================================
void StdPrs_Isolines::addHatchOnSurface(Prs3d_NListOfSequenceOfPnt&        thePolylines,
                                        const Handle(BRepAdaptor_Surface)& theSurface,
                                        const StdPrs_HatchPattern&         thePattern,
                                        const Handle(Prs3d_Drawer)&        theDrawer,
                                        const Standard_Real                theDeflection,
                                        const Standard_Boolean             theToRescaleParams,
                                        const Standard_Boolean             theToIgnoreFaceBounds)
{
  if (thePattern.empty())
    return;

  // Choose a deflection for sampling edge uv curves.
  const Standard_Real aUVLimit = theDrawer->MaximalParameterValue();
  const Standard_Real aUmin  = Max(theSurface->FirstUParameter(), -aUVLimit);
  const Standard_Real aUmax  = Min(theSurface->LastUParameter(),   aUVLimit);
  const Standard_Real aVmin  = Max(theSurface->FirstVParameter(), -aUVLimit);
  const Standard_Real aVmax  = Min(theSurface->LastVParameter(),   aUVLimit);
  Standard_Real aSamplerDeflection = Max(aUmax - aUmin, aVmax - aVmin) * theDrawer->DeviationCoefficient();
  Standard_Real aHatchingTolerance = RealLast();

  try
  {
    OCC_CATCH_SIGNALS
    // Determine edge points for trimming uv hatch region.
    TColgp_SequenceOfPnt2d aTrimPoints;
    StdPrs_ToolRFace anEdgeTool(theSurface);
    collectFaceTrimPoints(theSurface, anEdgeTool, aSamplerDeflection, aUVLimit, aTrimPoints, aHatchingTolerance);

    // re-calculate UV-range basing on p-curves tessellation
    Bnd_Range aTrimU, aTrimV;
    for (Standard_Integer anI = 1; anI <= aTrimPoints.Length(); ++anI)
    {
      const gp_Pnt2d& aTrimPnt = aTrimPoints.Value(anI);
      aTrimU.Add(aTrimPnt.X());
      aTrimV.Add(aTrimPnt.Y());
    }
    // ignore p-curves tessellation under sampler deflection - it might clamp range
    if (!aTrimU.IsVoid() && aTrimU.Delta() <= aSamplerDeflection)
      aTrimU.SetVoid();

    if (!aTrimV.IsVoid() && aTrimV.Delta() <= aSamplerDeflection)
      aTrimV.SetVoid();

    // Compute a hatching tolerance.
    aHatchingTolerance *= 0.1;
    aHatchingTolerance = Max(Precision::Confusion(), aHatchingTolerance);
    aHatchingTolerance = Min(1.0E-5, aHatchingTolerance);

    // Load trimming segments into hatcher.
    Hatch_Hatcher aHatcher (aHatchingTolerance, anEdgeTool.IsOriented());
    Bnd_Range aBoxU, aBoxV;
    if (theToIgnoreFaceBounds || aTrimPoints.IsEmpty())
    {
      // clamp by the 2D parametric range of the face only
      // (also when no valid boundaries have been collected, to avoid open intervals)
      Standard_Real aRectUmin = 0.0, aRectUmax = 0.0, aRectVmin = 0.0, aRectVmax = 0.0;
      BRepTools::UVBounds(theSurface->Face(), aRectUmin, aRectUmax, aRectVmin, aRectVmax);
      if (Precision::IsInfinite(aRectUmin)) { aRectUmin = aUmin; }
      if (Precision::IsInfinite(aRectUmax)) { aRectUmax = aUmax; }
      if (Precision::IsInfinite(aRectVmin)) { aRectVmin = aVmin; }
      if (Precision::IsInfinite(aRectVmax)) { aRectVmax = aVmax; }
      if (aRectUmin > aRectUmax || aRectVmin > aRectVmax)
        return;

      aBoxU.Add(aRectUmin);
      aBoxU.Add(aRectUmax);
      aBoxV.Add(aRectVmin);
      aBoxV.Add(aRectVmax);

      // counter-clockwise rect edges, so that the interior is on the left
      aHatcher.AddBoundarySegment(gp_Pnt2d(aRectUmin, aRectVmin), gp_Pnt2d(aRectUmax, aRectVmin));
      aHatcher.AddBoundarySegment(gp_Pnt2d(aRectUmax, aRectVmin), gp_Pnt2d(aRectUmax, aRectVmax));
      aHatcher.AddBoundarySegment(gp_Pnt2d(aRectUmax, aRectVmax), gp_Pnt2d(aRectUmin, aRectVmax));
      aHatcher.AddBoundarySegment(gp_Pnt2d(aRectUmin, aRectVmax), gp_Pnt2d(aRectUmin, aRectVmin));
    }
    else
    {
      aBoxU = aTrimU.IsVoid() ? Bnd_Range(aUmin, aUmax) : aTrimU;
      aBoxV = aTrimV.IsVoid() ? Bnd_Range(aVmin, aVmax) : aTrimV;

      // trim by face boundaries and holes
      for (Standard_Integer anI = 1; anI <= aTrimPoints.Length(); anI += 2)
        aHatcher.AddBoundarySegment(aTrimPoints(anI), aTrimPoints(anI + 1));
    }

    // Generate the family of hatch lines covering the UV box for each pattern line.
    Standard_Real aBoxUmin = 0.0, aBoxUmax = 0.0, aBoxVmin = 0.0, aBoxVmax = 0.0;
    aBoxU.GetMin(aBoxUmin); aBoxU.GetMax(aBoxUmax);
    aBoxV.GetMin(aBoxVmin); aBoxV.GetMax(aBoxVmax);
    const gp_Pnt2d aBoxCorners[4] = { gp_Pnt2d(aBoxUmin, aBoxVmin),
                                      gp_Pnt2d(aBoxUmin, aBoxVmax),
                                      gp_Pnt2d(aBoxUmax, aBoxVmin),
                                      gp_Pnt2d(aBoxUmax, aBoxVmax) };

    // re-scale pattern parameters from metric-like units to the parametric space of the face,
    // whose U/V units may differ considerably (e.g. radians and length units on cylinder side face)
    StdPrs_HatchPattern aScaledPattern;
    if (theToRescaleParams)
      aScaledPattern = scaleHatchPattern(thePattern, theSurface->UResolution(1.0), theSurface->VResolution(1.0));

    const StdPrs_HatchPattern& aPattern = theToRescaleParams ? aScaledPattern : thePattern;

    // Generate the family of hatch lines covering the UV box for each pattern line.
    std::vector<gp_Lin2d> aHatchLines;
    std::vector<Standard_Integer> aPatternOfLine;
    generateHatchLines(aPattern, aBoxCorners, aHatchLines, aPatternOfLine);
    for (const gp_Lin2d& aHatchLine : aHatchLines)
      aHatcher.AddLine(aHatchLine);

    // Trim hatching region.
    aHatcher.Intersect();

    // For each hatch line: compute its segments.
    const BVH_Box<double, 2>::BVH_VecNt aBoxCMin(aBoxUmin, aBoxVmin);
    const BVH_Box<double, 2>::BVH_VecNt aBoxCMax(aBoxUmax, aBoxVmax);
    for (Standard_Integer anI = 1; anI <= aHatcher.NbLines(); ++anI)
    {
      const gp_Lin2d& aLine = aHatcher.Line(anI);
      const StdPrs_HatchLine& aPatternLine = aPattern[size_t(aPatternOfLine[anI - 1])];

      // clamp the line intervals by the UV box to guard against degenerate open intervals
      double aPIn = 0.0, aPOut = 0.0;
      if (!BVH_Tools<double, 2>::LineBoxIntersection(BVH_Box<double, 2>::BVH_VecNt(aLine.Location().X(), aLine.Location().Y()),
                                                     BVH_Box<double, 2>::BVH_VecNt(aLine.Direction().X(), aLine.Direction().Y()),
                                                     aBoxCMin, aBoxCMax, aPIn, aPOut))
        continue;

      Handle(Geom2d_Line) aUVLine = new Geom2d_Line(aLine);
      Handle(Geom2dAdaptor_Curve) aUVCurve = new Geom2dAdaptor_Curve(aUVLine);
      Adaptor3d_CurveOnSurface aCurveOnSurf(aUVCurve, theSurface);

      // For each hatch line's segment: evaluate its points.
      for (Standard_Integer aJ = 1; aJ <= aHatcher.NbIntervals(anI); ++aJ)
      {
        emitHatchSegment(aPatternLine, aCurveOnSurf,
                         Max(aHatcher.Start(anI, aJ), aPIn),
                         Min(aHatcher.End(anI, aJ), aPOut),
                         theDeflection, theDrawer->DeviationAngle(),
                         thePolylines);
      }
    }
  }
  catch (const Standard_Failure&)
  {
    // ...
  }
}

//==================================================================
// function : addHatchOnTriangulation
//==================================================================
void StdPrs_Isolines::addHatchOnTriangulation(Prs3d_NListOfSequenceOfPnt& thePolylines,
                                              const TopoDS_Face&          theFace,
                                              const StdPrs_HatchPattern&  thePattern,
                                              const Standard_Boolean      theToRescaleParams)
{
  if (thePattern.empty())
    return;

  // Access triangulation.
  TopLoc_Location aLocTriangulation;
  Handle(Poly_Triangulation) aTriangulation = BRep_Tool::Triangulation(theFace, aLocTriangulation);
  if (aTriangulation.IsNull() || !aTriangulation->HasUVNodes())
    return;

  // Determine the triangulation UV box.
  Bnd_Range aBoxU, aBoxV;
  for (Standard_Integer aNodeIter = 1; aNodeIter <= aTriangulation->NbNodes(); ++aNodeIter)
  {
    const gp_Pnt2d& aNodeUV = aTriangulation->UVNode(aNodeIter);
    aBoxU.Add(aNodeUV.X());
    aBoxV.Add(aNodeUV.Y());
  }
  Standard_Real aBoxUmin = 0.0, aBoxUmax = 0.0, aBoxVmin = 0.0, aBoxVmax = 0.0;
  aBoxU.GetMin(aBoxUmin); aBoxU.GetMax(aBoxUmax);
  aBoxV.GetMin(aBoxVmin); aBoxV.GetMax(aBoxVmax);
  const gp_Pnt2d aBoxCorners[4] = { gp_Pnt2d(aBoxUmin, aBoxVmin),
                                    gp_Pnt2d(aBoxUmin, aBoxVmax),
                                    gp_Pnt2d(aBoxUmax, aBoxVmin),
                                    gp_Pnt2d(aBoxUmax, aBoxVmax) };

  // re-scale pattern parameters from metric-like units to the parametric space of the face,
  // whose U/V units may differ considerably (e.g. radians and length units on cylinder side face)
  StdPrs_HatchPattern aScaledPattern;
  if (theToRescaleParams)
  {
    BRepAdaptor_Surface aFaceSurface (theFace);
    aScaledPattern = scaleHatchPattern (thePattern, aFaceSurface.UResolution (1.0), aFaceSurface.VResolution (1.0));
  }
  const StdPrs_HatchPattern& aPattern = theToRescaleParams ? aScaledPattern : thePattern;

  // Generate the family of hatch lines covering the UV box for each pattern line.
  std::vector<gp_Lin2d> aHatchLines;
  std::vector<Standard_Integer> aPatternOfLine;
  generateHatchLines(aPattern, aBoxCorners, aHatchLines, aPatternOfLine);

  // Collect hatch line segments on triangulation.
  std::vector<std::vector<SegOnIso>> aLineSegments (aHatchLines.size());
  for (Standard_Integer aTriIter = 1; aTriIter <= aTriangulation->NbTriangles(); ++aTriIter)
  {
    Standard_Integer aNodeIdxs[3];
    aTriangulation->Triangle (aTriIter).Get(aNodeIdxs[0], aNodeIdxs[1], aNodeIdxs[2]);
    const gp_Pnt aNodesXYZ[3] = { aTriangulation->Node(aNodeIdxs[0]),
                                  aTriangulation->Node(aNodeIdxs[1]),
                                  aTriangulation->Node(aNodeIdxs[2]) };
    const gp_Pnt2d aNodesUV[3] = { aTriangulation->UVNode(aNodeIdxs[0]),
                                   aTriangulation->UVNode(aNodeIdxs[1]),
                                   aTriangulation->UVNode(aNodeIdxs[2]) };
    for (size_t aLineIdx = 0; aLineIdx < aHatchLines.size(); ++aLineIdx)
    {
      SegOnIso aSegment;
      if (!findHatchSegmentOnTriangulation(aHatchLines[aLineIdx], aNodesXYZ, aNodesUV, aSegment))
        continue;

      if (!aLocTriangulation.IsIdentity())
      {
        aSegment[0].Pnt.Transform (aLocTriangulation);
        aSegment[1].Pnt.Transform (aLocTriangulation);
      }
      aLineSegments[aLineIdx].push_back (aSegment);
    }
  }

  // Emit polylines taking the dashes cycle of each pattern line into account.
  for (size_t aLineIdx = 0; aLineIdx < aHatchLines.size(); ++aLineIdx)
    emitHatchTriangulationLine(aPattern[size_t(aPatternOfLine[aLineIdx])], aLineSegments[aLineIdx], thePolylines);
}

//==================================================================
// function : UVIsoParameters
// purpose  :
//==================================================================
void StdPrs_Isolines::UVIsoParameters (const TopoDS_Face&      theFace,
                                       const Standard_Integer  theNbIsoU,
                                       const Standard_Integer  theNbIsoV,
                                       const Standard_Real     theUVLimit,
                                       TColStd_SequenceOfReal& theUIsoParams,
                                       TColStd_SequenceOfReal& theVIsoParams,
                                       Standard_Real& theUmin,
                                       Standard_Real& theUmax,
                                       Standard_Real& theVmin,
                                       Standard_Real& theVmax)
{

  TopLoc_Location aLocation;
  const Handle(Geom_Surface)& aSurface = BRep_Tool::Surface(theFace, aLocation);
  if (aSurface.IsNull())
  {
    return;
  }

  BRepTools::UVBounds (theFace, theUmin, theUmax, theVmin, theVmax);

  Standard_Real aUmin = theUmin;
  Standard_Real aUmax = theUmax;
  Standard_Real aVmin = theVmin;
  Standard_Real aVmax = theVmax;

  if (Precision::IsInfinite (aUmin))
    aUmin = -theUVLimit;
  if (Precision::IsInfinite (aUmax))
    aUmax = theUVLimit;
  if (Precision::IsInfinite (aVmin))
    aVmin = -theUVLimit;
  if (Precision::IsInfinite (aVmax))
    aVmax = theUVLimit;


  const Standard_Boolean isUClosed = aSurface->IsUClosed();
  const Standard_Boolean isVClosed = aSurface->IsVClosed();

  if (!isUClosed)
  {
    aUmin = aUmin + (aUmax - aUmin) / 1000.0;
    aUmax = aUmax - (aUmax - aUmin) / 1000.0;
  }

  if (!isVClosed)
  {
    aVmin = aVmin + (aVmax - aVmin) / 1000.0;
    aVmax = aVmax - (aVmax - aVmin) / 1000.0;
  }

  Standard_Real aUstep = (aUmax - aUmin) / (1 + theNbIsoU);
  Standard_Real aVstep = (aVmax - aVmin) / (1 + theNbIsoV);

  for (Standard_Integer anIso = 1; anIso <= theNbIsoU; ++anIso)
  {
    theUIsoParams.Append (aUmin + aUstep * anIso);
  }

  for (Standard_Integer anIso = 1; anIso <= theNbIsoV; ++anIso)
  {
    theVIsoParams.Append (aVmin + aVstep * anIso);
  }
}

//==================================================================
// function : FindSegmentOnTriangulation
// purpose  :
//==================================================================
Standard_Boolean StdPrs_Isolines::findSegmentOnTriangulation (const Handle(Geom_Surface)& theSurface,
                                                              const bool                  theIsU,
                                                              const gp_Lin2d&             theIsoline,
                                                              const gp_Pnt*               theNodesXYZ,
                                                              const gp_Pnt2d*             theNodesUV,
                                                              SegOnIso&                   theSegment)
{
  Standard_Integer aNPoints = 0;

  for (Standard_Integer aLinkIter = 0; aLinkIter < 3 && aNPoints < 2; ++aLinkIter)
  {
    // ...
    // Check that uv isoline crosses the triangulation link in parametric space
    // ...

    const gp_Pnt2d& aNodeUV1 = theNodesUV[aLinkIter];
    const gp_Pnt2d& aNodeUV2 = theNodesUV[(aLinkIter + 1) % 3];
    const gp_Pnt& aNode1 = theNodesXYZ[aLinkIter];
    const gp_Pnt& aNode2 = theNodesXYZ[(aLinkIter + 1) % 3];

    // Compute distance of uv points to isoline taking into consideration their relative
    // location against the isoline (left or right). Null value for a node means that the
    // isoline crosses the node. Both positive or negative means that the isoline does not
    // cross the segment.
    Standard_Boolean isLeftUV1 = (theIsoline.Direction().XY() ^ gp_Vec2d (theIsoline.Location(), aNodeUV1).XY()) > 0.0;
    Standard_Boolean isLeftUV2 = (theIsoline.Direction().XY() ^ gp_Vec2d (theIsoline.Location(), aNodeUV2).XY()) > 0.0;
    Standard_Real aDistanceUV1 = isLeftUV1 ? theIsoline.Distance (aNodeUV1) : -theIsoline.Distance (aNodeUV1);
    Standard_Real aDistanceUV2 = isLeftUV2 ? theIsoline.Distance (aNodeUV2) : -theIsoline.Distance (aNodeUV2);

    // Isoline crosses first point of an edge.
    if (Abs (aDistanceUV1) < Precision::PConfusion())
    {
      theSegment[aNPoints].Param = theIsU ? aNodeUV1.Y() : aNodeUV1.X();
      theSegment[aNPoints].Pnt   = aNode1;
      ++aNPoints;
      continue;
    }

    // Isoline crosses second point of an edge.
    if (Abs (aDistanceUV2) < Precision::PConfusion())
    {
      theSegment[aNPoints].Param = theIsU ? aNodeUV2.Y() : aNodeUV2.X();
      theSegment[aNPoints].Pnt   = aNode2;

      ++aNPoints;
      ++aLinkIter;
      continue;
    }

    // Isoline does not cross the triangle link.
    if (aDistanceUV1 * aDistanceUV2 > 0.0)
    {
      continue;
    }

    // Isoline crosses degenerated link.
    if (aNode1.SquareDistance (aNode2) < Precision::PConfusion())
    {
      theSegment[aNPoints].Param = theIsU ? aNodeUV1.Y() : aNodeUV1.X();
      theSegment[aNPoints].Pnt   = aNode1;
      ++aNPoints;
      continue;
    }

    // ...
    // Derive cross-point from parametric coordinates
    // ...

    Standard_Real anAlpha = Abs (aDistanceUV1) / (Abs (aDistanceUV1) + Abs (aDistanceUV2));

    gp_Pnt aCross (0.0, 0.0, 0.0);
    Standard_Real aCrossU = aNodeUV1.X() + anAlpha * (aNodeUV2.X() - aNodeUV1.X());
    Standard_Real aCrossV = aNodeUV1.Y() + anAlpha * (aNodeUV2.Y() - aNodeUV1.Y());
    Standard_Real aCrossParam = theIsU ? aCrossV : aCrossU;
    if (theSurface.IsNull())
    {
      // Do linear interpolation of point coordinates using triangulation nodes.
      aCross.SetX (aNode1.X() + anAlpha * (aNode2.X() - aNode1.X()));
      aCross.SetY (aNode1.Y() + anAlpha * (aNode2.Y() - aNode1.Y()));
      aCross.SetZ (aNode1.Z() + anAlpha * (aNode2.Z() - aNode1.Z()));
    }
    else
    {
      // Do linear interpolation of point coordinates by triangulation nodes.
      // Get 3d point on surface.
      Handle(Geom_Curve) anIso1, anIso2;
      Standard_Real aPntOnNode1Iso = 0.0;
      Standard_Real aPntOnNode2Iso = 0.0;
      Standard_Real aPntOnNode3Iso = 0.0;

      if (theIsoline.Direction().X() == 0.0)
      {
        aPntOnNode1Iso = aNodeUV1.X();
        aPntOnNode2Iso = aNodeUV2.X();
        aPntOnNode3Iso = aCrossU;
        anIso1 = theSurface->VIso (aNodeUV1.Y());
        anIso2 = theSurface->VIso (aNodeUV2.Y());
      }
      else if (theIsoline.Direction().Y() == 0.0)
      {
        aPntOnNode1Iso = aNodeUV1.Y();
        aPntOnNode2Iso = aNodeUV2.Y();
        aPntOnNode3Iso = aCrossV;
        anIso1 = theSurface->UIso (aNodeUV1.X());
        anIso2 = theSurface->UIso (aNodeUV2.X());
      }

      GeomAdaptor_Curve aCurveAdaptor1 (anIso1);
      GeomAdaptor_Curve aCurveAdaptor2 (anIso2);
      Standard_Real aLength1 = GCPnts_AbscissaPoint::Length (aCurveAdaptor1, aPntOnNode1Iso, aPntOnNode3Iso, 1e-2);
      Standard_Real aLength2 = GCPnts_AbscissaPoint::Length (aCurveAdaptor2, aPntOnNode2Iso, aPntOnNode3Iso, 1e-2);
      if (Abs (aLength1) < Precision::Confusion() || Abs (aLength2) < Precision::Confusion())
      {
        theSegment[aNPoints].Param = aCrossParam;
        theSegment[aNPoints].Pnt   = (aNode2.XYZ() - aNode1.XYZ()) * anAlpha + aNode1.XYZ();
        ++aNPoints;
        continue;
      }

      aCross = (aNode2.XYZ() - aNode1.XYZ()) * (aLength1 / (aLength1 + aLength2)) + aNode1.XYZ();
    }

    theSegment[aNPoints].Param = aCrossParam;
    theSegment[aNPoints].Pnt   = aCross;
    ++aNPoints;
  }

  if (aNPoints != 2
   || Abs (theSegment[1].Param - theSegment[0].Param) <= Precision::PConfusion())
  {
    return false;
  }

  if (theSegment[1].Param < theSegment[0].Param)
  {
    std::swap (theSegment[0], theSegment[1]);
  }
  return true;
}

//! Functor for executing StdPrs_Isolines in parallel threads.
class StdPrs_Isolines::IsoFunctor
{
public:

  //! Constructor.
  IsoFunctor(const Standard_Integer      theNbFaces,
             Prs3d_NListOfSequenceOfPnt& thePolylinesU,
             Prs3d_NListOfSequenceOfPnt& thePolylinesV,
             const Handle(Prs3d_Drawer)& theDrawer,
             Standard_Real               theShapeDeflection)
  : myPolylinesU(thePolylinesU),
    myPolylinesV(thePolylinesV),
    myDrawer(theDrawer),
    myShapeDeflection(theShapeDeflection)
  {
    myFaces.reserve(theNbFaces);
  }

  //! Return faces.
  std::vector<TopoDS_Face, NCollection_StdAllocator<TopoDS_Face>>& Faces() { return myFaces; }

  //! Handle face.
  void operator()(const Standard_Integer theIndex) const
  {
    Prs3d_NListOfSequenceOfPnt aPolylinesU, aPolylinesV;
    const TopoDS_Face&         aFace = myFaces[theIndex];
    StdPrs_Isolines::Add(aFace, myDrawer, myShapeDeflection, aPolylinesU, aPolylinesV);
    {
      Standard_Mutex::Sentry aLock(myMutex);
      myPolylinesU.Append(aPolylinesU);
      myPolylinesV.Append(aPolylinesV);
    }
  }

private:

  IsoFunctor operator=(IsoFunctor&) Standard_DELETE;

private:

  std::vector<TopoDS_Face, NCollection_StdAllocator<TopoDS_Face>> myFaces;

  Prs3d_NListOfSequenceOfPnt& myPolylinesU;
  Prs3d_NListOfSequenceOfPnt& myPolylinesV;
  const Handle(Prs3d_Drawer)& myDrawer;
  mutable Standard_Mutex      myMutex;
  const Standard_Real         myShapeDeflection;
};

//==================================================================
// function : Add
// purpose  :
//==================================================================
void StdPrs_Isolines::Add(const TopoDS_Shape&         theShape,
                          const Handle(Prs3d_Drawer)& theDrawer,
                          const Standard_Real         theDeflection,
                          const Standard_Boolean      theIsParallel,
                          Prs3d_NListOfSequenceOfPnt& theUPolylines,
                          Prs3d_NListOfSequenceOfPnt& theVPolylines)
{
  if (theShape.IsNull())
    return;

  if (theIsParallel)
  {
    Standard_Integer aNbFaces = 0;
    for (TopExp_Explorer aFaceIter(theShape, TopAbs_FACE); aFaceIter.More(); aFaceIter.Next())
      ++aNbFaces;

    if (aNbFaces > 1)
    {
      StdPrs_Isolines::IsoFunctor anIsoFunctor(aNbFaces, theUPolylines, theVPolylines, theDrawer, theDeflection);
      for (const TopoDS_Shape& aFaceIter : TopExp_Explorer(theShape, TopAbs_FACE))
      {
        const TopoDS_Face& aFace = TopoDS::Face(aFaceIter);
        if (theDrawer->IsoOnPlane() || !StdPrs_ShapeTool::IsPlanarFace(aFace))
          anIsoFunctor.Faces().push_back(aFace);
      }

      OSD_Parallel::For(0, int(anIsoFunctor.Faces().size()), anIsoFunctor, anIsoFunctor.Faces().size() < 2);
      return;
    }
  }

  for (const TopoDS_Shape& aFaceIter : TopExp_Explorer(theShape, TopAbs_FACE))
  {
    const TopoDS_Face& aFace = TopoDS::Face(aFaceIter);
    if (theDrawer->IsoOnPlane() || !StdPrs_ShapeTool::IsPlanarFace(aFace))
      StdPrs_Isolines::Add(aFace, theDrawer, theDeflection, theUPolylines, theVPolylines);
  }
}
