// Created on: 1992-08-19
// Created by: Modelistation
// Copyright (c) 1992-1999 Matra Datavision
// Copyright (c) 1999-2014 OPEN CASCADE SAS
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

#include <Hatch_Hatcher.hxx>

#include <BVH_BoxSet.hxx>
#include <BVH_Ray.hxx>
#include <BVH_Tools.hxx>
#include <BVH_Traverse.hxx>
#include <gp_Dir2d.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Vec2d.hxx>
#include <Hatch_Line.hxx>
#include <Hatch_Parameter.hxx>
#include <IntAna2d_AnaIntersection.hxx>
#include <IntAna2d_IntPoint.hxx>
#include <Standard_OutOfRange.hxx>

#include <utility>

namespace
{
  //! Functor selecting pairs of overlapping hatch lines and trimming segments.
  class Hatch_LineSegmentSelector : public BVH_PairTraverse< double, 2, BVH_BoxSet<double, 2, Standard_Integer> >
  {
  public:

    //! Rejection of the pair of nodes by bounding boxes intersection.
    virtual Standard_Boolean RejectNode(const BVH_Vec2d& theCornerMin1,
                                        const BVH_Vec2d& theCornerMax1,
                                        const BVH_Vec2d& theCornerMin2,
                                        const BVH_Vec2d& theCornerMax2,
                                        double& theMetric) const Standard_OVERRIDE
    {
      (void )theMetric;
      return BVH_Box<double, 2>(theCornerMin1, theCornerMax1).IsOut (theCornerMin2, theCornerMax2);
    }

    //! Buffers the pair of indices of overlapping elements.
    virtual Standard_Boolean Accept(const Standard_Integer theIndex1,
                                    const Standard_Integer theIndex2) Standard_OVERRIDE
    {
      myPairs.push_back (std::make_pair(myBVHSet1->Element (theIndex1),
                                        myBVHSet2->Element (theIndex2)));
      return Standard_False;
    }

    //! Pairs of indices of overlapping elements: line index and segment index.
    std::vector<std::pair<Standard_Integer, Standard_Integer> > myPairs;
  };
}

//=======================================================================
//function : Hatch_Hatcher
//purpose  : 
//=======================================================================
Hatch_Hatcher::Hatch_Hatcher(const Standard_Real Tol,
			     const Standard_Boolean Oriented) :
       myToler(Tol),
       myOrient(Oriented)
{
}

//=======================================================================
//function : AddLine
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::AddLine(const gp_Lin2d& L, const Hatch_LineForm T)
{
  Hatch_Line HL(L,T);
  myLines.Append(HL);
}

//=======================================================================
//function : AddLine
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::AddLine(const gp_Dir2d& D, 
			     const Standard_Real Dist)
{
  Standard_Real X = D.X();
  Standard_Real Y = D.Y();
  gp_Pnt2d O(-Y * Dist, X * Dist);
  gp_Lin2d L(O,D);
  AddLine(L,Hatch_ANYLINE);
}

//=======================================================================
//function : AddXLine
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::AddXLine(const Standard_Real X)
{
  gp_Pnt2d O(X,0);
  gp_Dir2d D(0,1);
  gp_Lin2d L(O,D);
  AddLine(L,Hatch_XLINE);
}

//=======================================================================
//function : AddYLine
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::AddYLine(const Standard_Real Y)
{
  gp_Pnt2d O(0,Y);
  gp_Dir2d D(1,0);
  gp_Lin2d L(O,D);
  AddLine(L,Hatch_YLINE);
}

//=======================================================================
//function : Trim
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::Trim
  (const gp_Lin2d& L,
   const Standard_Integer Index)
{
  Trim(L,RealFirst(),RealLast(),Index);
}

//=======================================================================
//function : Trim
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::Trim
  (const gp_Lin2d& L,
   const Standard_Real Start,
   const Standard_Real End,
   const Standard_Integer Index)
{
  for (Standard_Integer iLine = 1; iLine <= myLines.Length(); iLine++)
  {
    intersectLineWithTrim(iLine, L, Start, End, Index);
  }
}

//=======================================================================
//function : intersectLineWithTrim
//=======================================================================
void Hatch_Hatcher::intersectLineWithTrim(const Standard_Integer theLineIdx,
                                          const gp_Lin2d& L,
                                          const Standard_Real Start,
                                          const Standard_Real End,
                                          const Standard_Integer Index)
{
  IntAna2d_IntPoint        Pinter;
  IntAna2d_AnaIntersection Inters;
  Inters.Perform(myLines(theLineIdx).myLin,L);
  if (!Inters.IsDone())
  {
    return;
  }

  if (Inters.IdenticalElements() || Inters.ParallelElements())
  {
    return;
  }

  // we have got something
  Pinter  = Inters.Point(1);
  Standard_Real linePar = Pinter.ParamOnSecond();
  if (linePar -   Start < - myToler) return;
  if (linePar -   End   >   myToler) return;
  Standard_Real norm = L.Direction() ^ myLines(theLineIdx).myLin.Direction();
  if (linePar -   Start <   myToler)
  {
    // on the limit of the trimming segment
    // accept if the other extremity is on the left
    if (norm < 0) return;
  }
  if (linePar -   End   >  -myToler)
  {
    // on the limit of the trimming segment
    // accept if the other extremity is on the left
    if (norm > 0) return;
  }
  // insert the parameter
  myLines(theLineIdx).AddIntersection (Pinter.ParamOnFirst(),
          norm > 0,
          Index,
          Pinter.ParamOnSecond(),
          myToler);
}

// =======================================================================
// function : AddBoundarySegment
// =======================================================================
void Hatch_Hatcher::AddBoundarySegment(const gp_Pnt2d& P1,
                                       const gp_Pnt2d& P2,
                                       const Standard_Integer Index)
{
  gp_Vec2d V(P1, P2);
  if (Abs(V.X()) > 0.9 * RealLast())
    V.Multiply(1/V.X());
  else if (Abs(V.Y()) > 0.9 * RealLast())
    V.Multiply(1/V.Y());

  if (V.Magnitude() > myToler)
  {
    BndSegment aSegment;
    aSegment.Line   = gp_Lin2d(P1, gp_Dir2d(V));
    aSegment.Length = P1.Distance(P2);
    aSegment.Index  = Index;
    myBndSegments.push_back(aSegment);
  }
}

// =======================================================================
// function : Intersect
// =======================================================================
void Hatch_Hatcher::Intersect()
{
  if (myBndSegments.empty() || myLines.IsEmpty())
  {
    return;
  }

  typedef BVH_Box<double, 2>::BVH_VecNt BVH_Vec2;

  // bounding box of trimming segments
  BVH_Box<double, 2> aSegsBox;
  for (size_t aSegIdx = 0; aSegIdx < myBndSegments.size(); ++aSegIdx)
  {
    const BndSegment& aSegment = myBndSegments[aSegIdx];
    aSegsBox.Add(BVH_Vec2(aSegment.Line.Location().X(), aSegment.Line.Location().Y()));
    aSegsBox.Add(BVH_Vec2(aSegment.Line.Location().X() + aSegment.Line.Direction().X() * aSegment.Length,
                          aSegment.Line.Location().Y() + aSegment.Line.Direction().Y() * aSegment.Length));
  }

  const BVH_Vec2 aHalfToler(myToler, myToler);

  // add hatch lines clipped by the segments bounding box
  BVH_BoxSet<double, 2, Standard_Integer> aLinesSet;
  for (Standard_Integer aLineIdx = 1; aLineIdx <= myLines.Length(); ++aLineIdx)
  {
    const gp_Lin2d& aLine = myLines(aLineIdx).myLin;
    BVH_Ray<double, 2> aRay(BVH_Vec2(aLine.Location().X(), aLine.Location().Y()),
                            BVH_Vec2(aLine.Direction().X(), aLine.Direction().Y()));
    double aParamIn = 0.0, aParamOut = 0.0;
    if (!BVH_Tools<double, 2>::LineBoxIntersection(aRay, aSegsBox, aParamIn, aParamOut))
    {
      continue;
    }

    BVH_Box<double, 2> aLineBox;
    aLineBox.Add(aRay.Origin + aRay.Direct * aParamIn);
    aLineBox.Add(aRay.Origin + aRay.Direct * aParamOut);
    aLinesSet.Add(aLineIdx,
                  BVH_Box<double, 2>(aLineBox.CornerMin() - aHalfToler,
                                     aLineBox.CornerMax() + aHalfToler));
  }
  if (aLinesSet.Size() == 0)
  {
    return;
  }

  aLinesSet.Build();

  // build BVH over trimming segments
  BVH_BoxSet<double, 2, Standard_Integer> aSegsSet;
  for (size_t aSegIdx = 0; aSegIdx < myBndSegments.size(); ++aSegIdx)
  {
    const BndSegment& aSegment = myBndSegments[aSegIdx];
    const BVH_Vec2 aP1(aSegment.Line.Location().X(), aSegment.Line.Location().Y());
    const BVH_Vec2 aP2(aP1.x() + aSegment.Line.Direction().X() * aSegment.Length,
                       aP1.y() + aSegment.Line.Direction().Y() * aSegment.Length);
    BVH_Box<double, 2> aSegBox;
    aSegBox.Add(aP1);
    aSegBox.Add(aP2);
    aSegsSet.Add(static_cast<Standard_Integer>(aSegIdx),
                 BVH_Box<double, 2>(aSegBox.CornerMin() - aHalfToler,
                                    aSegBox.CornerMax() + aHalfToler));
  }
  aSegsSet.Build();

  // select pairs of overlapping lines and segments
  Hatch_LineSegmentSelector aSelector;
  aSelector.SetBVHSets(&aLinesSet, &aSegsSet);
  aSelector.Select();

  // compute exact intersections for the selected pairs
  for (size_t aPairIdx = 0; aPairIdx < aSelector.myPairs.size(); ++aPairIdx)
  {
    const BndSegment& aSegment = myBndSegments[aSelector.myPairs[aPairIdx].second];
    intersectLineWithTrim(aSelector.myPairs[aPairIdx].first,
                          aSegment.Line, 0.0, aSegment.Length, aSegment.Index);
  }
}

//=======================================================================
//function : Trim
//purpose  : 
//=======================================================================

void  Hatch_Hatcher::Trim
  (const gp_Pnt2d& P1, 
   const gp_Pnt2d& P2,
   const Standard_Integer Index)
{
  gp_Vec2d V(P1,P2);
  if (Abs(V.X()) > .9 * RealLast())
    V.Multiply(1/V.X());
  else if (Abs(V.Y()) > .9 * RealLast())
    V.Multiply(1/V.Y());
  if (V.Magnitude() > myToler) {
    gp_Dir2d D(V);
    gp_Lin2d L(P1,D);
    Trim(L,0,P1.Distance(P2),Index);
  }
}

//=======================================================================
//function : NbIntervals
//purpose  : 
//=======================================================================

Standard_Integer Hatch_Hatcher::NbIntervals() const
{
  Standard_Integer i, nb = 0;
  for (i = 1; i <= myLines.Length(); i++)
    nb += NbIntervals(i);
  return nb;
}

//=======================================================================
//function : NbLines
//purpose  : 
//=======================================================================

Standard_Integer Hatch_Hatcher::NbLines() const
{
  return myLines.Length();
}

//=======================================================================
//function : Line
//purpose  : 
//=======================================================================

const gp_Lin2d& Hatch_Hatcher::Line(const Standard_Integer I) const
{
  return myLines(I).myLin;
}

//=======================================================================
//function : LineForm
//purpose  : 
//=======================================================================

Hatch_LineForm Hatch_Hatcher::LineForm(const Standard_Integer I) const
{
  return myLines(I).myForm;
}

//=======================================================================
//function : Coordinate
//purpose  : 
//=======================================================================

Standard_Real Hatch_Hatcher::Coordinate(const Standard_Integer I) const
{
  switch (myLines(I).myForm) {
    
  case Hatch_XLINE :
    return myLines(I).myLin.Location().X();

  case Hatch_YLINE :
    return myLines(I).myLin.Location().Y();

  case Hatch_ANYLINE :
    throw Standard_OutOfRange("Hatcher : not an X or Y line");
  }

  return 0.;
}

//=======================================================================
//function : NbIntervals
//purpose  : 
//=======================================================================

Standard_Integer Hatch_Hatcher::NbIntervals(const Standard_Integer I) const
{
  Standard_Integer l = myLines(I).myInters.Length();
  if (l == 0)
    l = myOrient ? 1 : 0;
  else {
    l = l/2;
    if (myOrient) if (!myLines(I).myInters(1).myStart) l++;
  }
  return l;
}

//=======================================================================
//function : Start
//purpose  : 
//=======================================================================

Standard_Real Hatch_Hatcher::Start(const Standard_Integer I,
				   const Standard_Integer J) const
{
  if (myLines(I).myInters.IsEmpty()) {
    if (J != 1 || !myOrient) throw Standard_OutOfRange();
    return RealFirst();
  }
  else {
    Standard_Integer jj = 2*J - 1;
    if (!myLines(I).myInters(1).myStart && myOrient) jj--;
    if (jj == 0) return RealFirst();
    return myLines(I).myInters(jj).myPar1;
  }
}

//=======================================================================
//function : StartIndex
//purpose  : 
//=======================================================================

void Hatch_Hatcher::StartIndex
  (const Standard_Integer I,
   const Standard_Integer J,
   Standard_Integer& Index,
   Standard_Real& Par2) const
{
  if (myLines(I).myInters.IsEmpty()) {
    if (J != 1) throw Standard_OutOfRange();
    Index = 0;
    Par2  = 0;
  }
  else {
    Standard_Integer jj = 2*J - 1;
    if (!myLines(I).myInters(1).myStart && myOrient) jj--;
    if (jj == 0) {
      Index = 0;
      Par2  = 0;
    }
    else {
      Index = myLines(I).myInters(jj).myIndex;
      Par2  = myLines(I).myInters(jj).myPar2;
    }
  }
}

//=======================================================================
//function : End
//purpose  : 
//=======================================================================

Standard_Real Hatch_Hatcher::End(const Standard_Integer I,
				 const Standard_Integer J) const
{
  if (myLines(I).myInters.IsEmpty()) {
    if (J != 1 || !myOrient) throw Standard_OutOfRange();
    return RealLast();
  }
  else {
    Standard_Integer jj = 2*J;
    if (!myLines(I).myInters(1).myStart && myOrient) jj--;
    if (jj > myLines(I).myInters.Length()) return RealLast();
    return myLines(I).myInters(jj).myPar1;
  }
}

//=======================================================================
//function : EndIndex
//purpose  : 
//=======================================================================

void Hatch_Hatcher::EndIndex
  (const Standard_Integer I,
   const Standard_Integer J,
   Standard_Integer& Index,
   Standard_Real& Par2) const
{
  if (myLines(I).myInters.IsEmpty()) {
    if (J != 1) throw Standard_OutOfRange();
    Index = 0;
    Par2  = 0;
  }
  else {
    Standard_Integer jj = 2*J;
    if (!myLines(I).myInters(1).myStart && myOrient) jj--;
    if (jj > myLines(I).myInters.Length()) {
      Index = 0;
      Par2  = 0;
    }
    else {
      Index = myLines(I).myInters(jj).myIndex;
      Par2  = myLines(I).myInters(jj).myPar2;
    }
  }
}
