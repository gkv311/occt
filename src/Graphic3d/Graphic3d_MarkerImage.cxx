// Created on: 2013-06-25
// Created by: Dmitry BOBYLEV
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

#include <Graphic3d_MarkerImage.hxx>

#include <Image_PixMap.hxx>
#include <Quantity_Color.hxx>
#include <Standard_Atomic.hxx>
#include <TColStd_HArray1OfByte.hxx>

IMPLEMENT_STANDARD_RTTIEXT(Graphic3d_MarkerImage,Standard_Transient)

namespace
{
  static volatile Standard_Integer THE_MARKER_IMAGE_COUNTER = 0;

  //! Names of built-in markers
  static const char* THE_MARKER_NAMES[Aspect_TOM_USERDEFINED] =
  {
    ".",     // Aspect_TOM_POINT
    "+",     // Aspect_TOM_PLUS
    "*",     // Aspect_TOM_STAR
    "x",     // Aspect_TOM_X
    "o",     // Aspect_TOM_O
    "o.",    // Aspect_TOM_O_POINT
    "o+",    // Aspect_TOM_O_PLUS
    "o*",    // Aspect_TOM_O_STAR
    "ox",    // Aspect_TOM_O_X
    "ring1", // Aspect_TOM_RING1
    "ring2", // Aspect_TOM_RING2
    "ring3", // Aspect_TOM_RING3
    "ball",  // Aspect_TOM_BALL
    "disk",   // Aspect_TOM_O_DISK
    "square", // Aspect_TOM_SQUARE
    "diamond" // Aspect_TOM_DIAMOND

  };

  //! Number of predefined marker size steps (marker scale from 1.0 to 7.0 with 0.5 step).
  static const int THE_NB_MARKER_SIZES = 13;

  //! Logical marker dimensions (width, height) in pixels at resolution ratio 1.0
  //! for each base marker shape (Aspect_TOM_PLUS, Aspect_TOM_STAR, Aspect_TOM_X, Aspect_TOM_O)
  //! and scale step. These tables define the marker size growth with scale.
  static const float THE_MARKER_DIMS[4][THE_NB_MARKER_SIZES][2] =
  {
    // Aspect_TOM_PLUS
    { { 9,  9}, {11, 11}, {13, 13}, {15, 15}, {17, 17}, {19, 19}, {21, 21},
      {23, 23}, {25, 25}, {27, 27}, {29, 29}, {31, 31}, {32, 32} },
    // Aspect_TOM_STAR
    { { 7,  9}, { 9, 11}, {11, 13}, {13, 15}, {13, 17}, {15, 19}, {17, 21},
      {19, 23}, {21, 25}, {23, 27}, {25, 29}, {32, 32}, {32, 32} },
    // Aspect_TOM_X
    { { 7,  7}, { 9,  9}, {11, 11}, {13, 13}, {15, 15}, {17, 17}, {19, 19},
      {21, 21}, {23, 23}, {25, 25}, {27, 27}, {32, 32}, {32, 32} },
    // Aspect_TOM_O
    { { 7,  7}, { 9,  9}, { 9,  9}, {11, 11}, {13, 13}, {15, 15}, {17, 17},
      {19, 19}, {21, 21}, {23, 23}, {25, 25}, {27, 27}, {29, 29} }
  };

  //! Return index of the marker dimensions table row:
  //! 0 - Aspect_TOM_PLUS-based shapes, 1 - Aspect_TOM_STAR-based, 2 - Aspect_TOM_X-based,
  //! 3 - circle-based shapes (Aspect_TOM_O and markers based on ring / filled circle).
  static int markerDimsBase(const Aspect_TypeOfMarker theType)
  {
    switch (theType)
    {
      case Aspect_TOM_PLUS:
      case Aspect_TOM_O_PLUS:  return 0;
      case Aspect_TOM_STAR:
      case Aspect_TOM_O_STAR:  return 1;
      case Aspect_TOM_X:
      case Aspect_TOM_O_X:     return 2;
      case Aspect_TOM_SQUARE:
      case Aspect_TOM_DIAMOND: return 0;
      case Aspect_TOM_O_DISK:  return 3;
      default:                 return 3; // Aspect_TOM_O and markers based on ring
    }
  }

  //! Return rasterized shape code:
  //! 0 - Aspect_TOM_PLUS, 1 - Aspect_TOM_STAR, 2 - Aspect_TOM_X, 3 - Aspect_TOM_O (ring),
  //! 4 - Aspect_TOM_SQUARE, 5 - Aspect_TOM_DIAMOND, 6 - Aspect_TOM_O_DISK (filled disc).
  static int markerShapeCode(const Aspect_TypeOfMarker theType)
  {
    switch (theType)
    {
      case Aspect_TOM_PLUS:
      case Aspect_TOM_O_PLUS:  return 0;
      case Aspect_TOM_STAR:
      case Aspect_TOM_O_STAR:  return 1;
      case Aspect_TOM_X:
      case Aspect_TOM_O_X:     return 2;
      case Aspect_TOM_SQUARE:  return 4;
      case Aspect_TOM_DIAMOND: return 5;
      case Aspect_TOM_O_DISK:  return 6;
      default:                 return 3; // Aspect_TOM_O and markers based on ring
    }
  }

  //! Return logical marker dimensions for the specified base shape and scale
  //! (linearly interpolated between predefined scale steps).
  static void markerLogicalDims(const int   theBase,
                                const float theScale,
                                float&      theWidth,
                                float&      theHeight)
  {
    if (theScale <= 1.0f)
    {
      theWidth  = THE_MARKER_DIMS[theBase][0][0];
      theHeight = THE_MARKER_DIMS[theBase][0][1];
    }
    else if (theScale >= 7.0f)
    {
      theWidth  = THE_MARKER_DIMS[theBase][THE_NB_MARKER_SIZES - 1][0];
      theHeight = THE_MARKER_DIMS[theBase][THE_NB_MARKER_SIZES - 1][1];
    }
    else
    {
      const double anIndex = (theScale - 1.0f) * 2.0; // predefined scale steps with 0.5 delta
      const int    anId    = int(anIndex);
      const double aFrac   = anIndex - anId;
      theWidth  = float(THE_MARKER_DIMS[theBase][anId][0]
                + aFrac * (THE_MARKER_DIMS[theBase][anId + 1][0] - THE_MARKER_DIMS[theBase][anId][0]));
      theHeight = float(THE_MARKER_DIMS[theBase][anId][1]
                + aFrac * (THE_MARKER_DIMS[theBase][anId + 1][1] - THE_MARKER_DIMS[theBase][anId][1]));
    }
  }

  //! Return marker dimensions in device pixels for the specified base shape, scale and resolution ratio.
  static void markerDeviceDims(const int   theBase,
                               const float theScale,
                               const float theRatio,
                               int&        theWidth,
                               int&        theHeight)
  {
    float aWidth = 1.0f, aHeight = 1.0f;
    markerLogicalDims(theBase, theScale, aWidth, aHeight);
    theWidth  = Max(1, int(aWidth  * theRatio + 0.5f));
    theHeight = Max(1, int(aHeight * theRatio + 0.5f));
    // circle-based shapes prefer odd dimensions: the half-integer outer radius keeps
    // pixel centers away from the shape boundary at the cardinal points (no 1-px tips)
    if (theBase == 3)
    {
      if (theWidth  % 2 == 0) { --theWidth;  }
      if (theHeight % 2 == 0) { --theHeight; }
    }
  }

  //! Draw line segment using a square pen of the specified half width.
  //! theIsAntialiased defines rasterization mode: anti-aliased (smooth 1-pixel transition at edges)
  //! or crisp (binary coverage without anti-aliasing).
  static void drawSegment(Image_PixMap& theImage,
                          const float theX1, const float theY1,
                          const float theX2, const float theY2,
                          const float theHalfWidth,
                          const bool theIsAntialiased)
  {
    const int   aSizeX   = int(theImage.Width());
    const int   aSizeY   = int(theImage.Height());
    const float aVecX    = theX2 - theX1;
    const float aVecY    = theY2 - theY1;
    const float aLen2    = aVecX * aVecX + aVecY * aVecY;
    const float aHalfW2  = theHalfWidth * theHalfWidth;
    const int   aRow0    = Max(0,          int(Min(theY1, theY2) - theHalfWidth - 1.0f));
    const int   aRow1    = Min(aSizeY - 1, int(Max(theY1, theY2) + theHalfWidth + 1.0f));
    const int   aCol0    = Max(0,          int(Min(theX1, theX2) - theHalfWidth - 1.0f));
    const int   aCol1    = Min(aSizeX - 1, int(Max(theX1, theX2) + theHalfWidth + 1.0f));
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow ((Standard_Size )aRow);
      const float aDeltaY = aRow - theY1;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        float aParam = aLen2 != 0.0f
                     ? ((aCol - theX1) * aVecX + aDeltaY * aVecY) / aLen2
                     : 0.0f;
        aParam = Max(0.0f, Min(1.0f, aParam));
        const float aDeltaX = aCol - theX1 - aParam * aVecX;
        const float aDiffY  = aDeltaY - aParam * aVecY;
        const float aDist2  = aDeltaX * aDeltaX + aDiffY * aDiffY;
        float aCov = 0.0f;
        if (theIsAntialiased)
        {
          if (aDist2 > (theHalfWidth + 0.5f) * (theHalfWidth + 0.5f))
            continue;

          aCov = Max(0.0f, Min(1.0f, theHalfWidth + 0.5f - (float)Sqrt(aDist2)));
        }
        else if (aDist2 <= aHalfW2)
        {
          aCov = 1.0f;
        }
        if (aCov > 0.0f)
        {
          const Standard_Byte aValue = Standard_Byte(255.0f * aCov + 0.5f);
          if (aValue > aRowPtr[aCol])
            aRowPtr[aCol] = aValue;
        }
      }
    }
  }

  //! Draw ring (annulus) centered at the specified point.
  //! theIsAntialiased defines rasterization mode: anti-aliased (smooth 1-pixel transition at edges)
  //! or crisp (binary coverage without anti-aliasing).
  static void drawRing(Image_PixMap& theImage,
                       const float theCx,  const float theCy,
                       const float theRIn, const float theROut,
                       const bool theIsAntialiased)
  {
    const int   aSizeX = (int )theImage.Width();
    const int   aSizeY = (int )theImage.Height();
    const float aRIn2  = theRIn > 0.0f ? theRIn * theRIn : -1.0f;
    const float aROut2 = theROut * theROut;
    const int   aRow0  = Max(0,          int(theCy - theROut - 1.0f));
    const int   aRow1  = Min(aSizeY - 1, int(theCy + theROut + 1.0f));
    const int   aCol0  = Max(0,          int(theCx - theROut - 1.0f));
    const int   aCol1  = Min(aSizeX - 1, int(theCx + theROut + 1.0f));
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow((Standard_Size )aRow);
      const float    aDeltaY = aRow - theCy;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        const float aDeltaX = aCol - theCx;
        const float aDist2  = aDeltaX * aDeltaX + aDeltaY * aDeltaY;
        float aCov = 0.0f;
        if (theIsAntialiased)
        {
          if (aDist2 > (theROut + 0.5f) * (theROut + 0.5f))
            continue;

          const float aDist   = (float)Sqrt(aDist2);
          const float aCovOut = Max(0.0f, Min(1.0f, theROut + 0.5f - aDist));
          const float aCovIn  = Max(0.0f, Min(1.0f, aDist - theRIn + 0.5f));
          aCov = Min (aCovOut, aCovIn);
        }
        else if (aDist2 > aRIn2
              && aDist2 <= aROut2)
        {
          aCov = 1.0f;
        }
        if (aCov > 0.0f)
        {
          const Standard_Byte aValue = Standard_Byte(255.0f * aCov + 0.5f);
          if (aValue > aRowPtr[aCol])
            aRowPtr[aCol] = aValue;
        }
      }
    }
  }

  //! Draw filled square of the specified size centered at the specified point.
  static void drawRect(Image_PixMap& theImage,
                       const float theCx, const float theCy,
                       const int theSize)
  {
    const int   aSizeX = (int )theImage.Width();
    const int   aSizeY = (int )theImage.Height();
    const float aHalf  = 0.5f * theSize;
    const int   aRow0  = Max(0,          int(theCy - aHalf - 1.0f));
    const int   aRow1  = Min(aSizeY - 1, int(theCy + aHalf + 1.0f));
    const int   aCol0  = Max(0,          int(theCx - aHalf - 1.0f));
    const int   aCol1  = Min(aSizeX - 1, int(theCx + aHalf + 1.0f));
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow((Standard_Size )aRow);
      const float    aDeltaY = aRow - theCy;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        const float aDeltaX = aCol - theCx;
        if (aDeltaX >= -aHalf
         && aDeltaX <   aHalf
         && aDeltaY >= -aHalf
         && aDeltaY <   aHalf)
        {
          aRowPtr[aCol] = 255;
        }
      }
    }
  }

  //! Draw square outline centered at the specified point (border defined by Chebyshev distance).
  //! theIsAntialiased defines rasterization mode: anti-aliased (smooth 1-pixel transition at edges)
  //! or crisp (binary coverage without anti-aliasing).
  static void drawSquareOutline(Image_PixMap& theImage,
                                const float theCx,  const float theCy,
                                const float theHalfSize,
                                const float theThickness,
                                const bool  theIsAntialiased)
  {
    const int   aSizeX  = (int )theImage.Width();
    const int   aSizeY  = (int )theImage.Height();
    const int   aRow0   = Max(0,          int(theCy - theHalfSize - 1.0f));
    const int   aRow1   = Min(aSizeY - 1, int(theCy + theHalfSize + 1.0f));
    const int   aCol0   = Max(0,          int(theCx - theHalfSize - 1.0f));
    const int   aCol1   = Min(aSizeX - 1, int(theCx + theHalfSize + 1.0f));
    const float aHalfIn = theHalfSize - theThickness;
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow((Standard_Size )aRow);
      const float    aDeltaY = aRow - theCy;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        const float aDeltaX = aCol - theCx;
        const float aDistX  = Max(aDeltaX, -aDeltaX);
        const float aDistY  = Max(aDeltaY, -aDeltaY);
        const float aDist   = Max(aDistX, aDistY);
        float aCov = 0.0f;
        if (theIsAntialiased)
        {
          if (aDist > theHalfSize + 0.5f)
            continue;

          const float aCovOut = Max(0.0f, Min(1.0f, theHalfSize + 0.5f - aDist));
          const float aCovIn  = Max(0.0f, Min(1.0f, aDist - aHalfIn + 0.5f));
          aCov = Min(aCovOut, aCovIn);
        }
        else if (aDist <= theHalfSize
              && aDist >  aHalfIn)
        {
          aCov = 1.0f;
        }
        if (aCov > 0.0f)
        {
          const Standard_Byte aValue = Standard_Byte(255.0f * aCov + 0.5f);
          if (aValue > aRowPtr[aCol])
            aRowPtr[aCol] = aValue;
        }
      }
    }
  }

  //! Draw diamond outline centered at the specified point.
  static void drawDiamondOutline(Image_PixMap& theImage,
                                 const float theCx, const float theCy,
                                 const float theHalfSize,
                                 const float theThickness,
                                 const bool  theIsAntialiased)
  {
    const int   aSizeX  = (int )theImage.Width();
    const int   aSizeY  = (int )theImage.Height();
    const int   aRow0   = Max(0,          int(theCy - theHalfSize - 1.0f));
    const int   aRow1   = Min(aSizeY - 1, int(theCy + theHalfSize + 1.0f));
    const int   aCol0   = Max(0,          int(theCx - theHalfSize - 1.0f));
    const int   aCol1   = Min(aSizeX - 1, int(theCx + theHalfSize + 1.0f));
    const float aHalfIn = theHalfSize - theThickness;
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow((Standard_Size )aRow);
      const float    aDeltaY = aRow - theCy;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        const float aDeltaX = aCol - theCx;
        const float aDistX  = Max(aDeltaX, -aDeltaX);
        const float aDistY  = Max(aDeltaY, -aDeltaY);
        const float aDist   = aDistX + aDistY;
        float aCov = 0.0f;
        if (theIsAntialiased)
        {
          if (aDist > theHalfSize + 0.5f)
            continue;

          const float aCovOut = Max(0.0f, Min(1.0f, theHalfSize + 0.5f - aDist));
          const float aCovIn  = Max(0.0f, Min(1.0f, aDist - aHalfIn + 0.5f));
          aCov = Min(aCovOut, aCovIn);
        }
        else if (aDist <= theHalfSize
              && aDist >  aHalfIn)
        {
          aCov = 1.0f;
        }
        if (aCov > 0.0f)
        {
          const Standard_Byte aValue = Standard_Byte(255.0f * aCov + 0.5f);
          if (aValue > aRowPtr[aCol])
            aRowPtr[aCol] = aValue;
        }
      }
    }
  }

  //! Draw filled disc centered at the specified point.
  static void drawDisc(Image_PixMap& theImage,
                       const float theCx, const float theCy,
                       const float theROut,
                       const bool  theIsAntialiased)
  {
    const int aSizeX = (int )theImage.Width();
    const int aSizeY = (int )theImage.Height();
    const int aRow0  = Max(0,          int(theCy - theROut - 1.0f));
    const int aRow1  = Min(aSizeY - 1, int(theCy + theROut + 1.0f));
    const int aCol0  = Max(0,          int(theCx - theROut - 1.0f));
    const int aCol1  = Min(aSizeX - 1, int(theCx + theROut + 1.0f));
    for (int aRow = aRow0; aRow <= aRow1; ++aRow)
    {
      Standard_Byte* aRowPtr = theImage.ChangeRow((Standard_Size )aRow);
      const float    aDeltaY = aRow - theCy;
      for (int aCol = aCol0; aCol <= aCol1; ++aCol)
      {
        const float aDeltaX = aCol - theCx;
        const float aDist2  = aDeltaX * aDeltaX + aDeltaY * aDeltaY;
        float aCov = 0.0f;
        if (theIsAntialiased)
        {
          if (aDist2 > (theROut + 0.5f) * (theROut + 0.5f))
            continue;

          aCov = Max(0.0f, Min(1.0f, theROut + 0.5f - (float)Sqrt(aDist2)));
        }
        else if (aDist2 <= theROut * theROut)
        {
          aCov = 1.0f;
        }
        if (aCov > 0.0f)
        {
          const Standard_Byte aValue = Standard_Byte(255.0f * aCov + 0.5f);
          if (aValue > aRowPtr[aCol])
            aRowPtr[aCol] = aValue;
        }
      }
    }
  }

  //! Rasterize marker shape (Aspect_TOM_PLUS, Aspect_TOM_STAR, Aspect_TOM_X, Aspect_TOM_O,
  //! Aspect_TOM_SQUARE, Aspect_TOM_DIAMOND or Aspect_TOM_O_DISK)
  //! of the specified dimensions in device pixels and line thickness.
  //! The shape is centered within the image leaving the margins empty, like legacy marker bitmaps.
  static void rasterizeBaseMarker(const int theShape,
                                  const int theWidthDev, const int theHeightDev,
                                  const float theThickness,
                                  const bool theIsAntialiased,
                                  Image_PixMap& theImage)
  {
    const int aSizeX = (int )theImage.Width();
    const int aSizeY = (int )theImage.Height();
    // shape is centered exactly at the image center, which may be a half-pixel
    // for even dimensions - this keeps ring and inner shapes of composite markers
    // (Aspect_TOM_O_PLUS and alike) mutually aligned
    const float aCx = 0.5f * (aSizeX - 1);
    const float aCy = 0.5f * (aSizeY - 1);
    const float aHalfSpanX = 0.5f * (theWidthDev  - 1);
    const float aHalfSpanY = 0.5f * (theHeightDev - 1);
    // shift the pen by half pixel onto the pixel grid giving a symmetric line band:
    // odd thickness (2k+1 px) is centered at integer coordinate, even (2k px) at half-integer one;
    // the shape is shifted as whole to keep its elements (arms, diagonals) mutually aligned
    // (crisp rasterization only; anti-aliased rendering doesn't need alignment to pixel grid)
    const float anOff = !theIsAntialiased
                     && ((int(theThickness) % 2 == 0) == (aCx == int(aCx))) ? 0.5f : 0.0f;
    const float aCxs = aCx + anOff;
    const float aCys = aCy + anOff;
    const float aHalfW = 0.5f * theThickness;
    switch (theShape)
    {
      case 0: // Aspect_TOM_PLUS
      {
        drawSegment(theImage, aCxs - aHalfSpanX, aCys, aCxs + aHalfSpanX, aCys, aHalfW, theIsAntialiased);
        drawSegment(theImage, aCxs, aCys - aHalfSpanY, aCxs, aCys + aHalfSpanY, aHalfW, theIsAntialiased);
        break;
      }
      case 1: // Aspect_TOM_STAR
      {
        drawSegment(theImage, aCxs, aCys - aHalfSpanY, aCxs, aCys + aHalfSpanY, aHalfW, theIsAntialiased);
        const int aDr = theHeightDev / 4; // diagonal slope of legacy star
        drawSegment(theImage, aCxs - aHalfSpanX, aCys - aDr, aCxs + aHalfSpanX, aCys + aDr, aHalfW, theIsAntialiased);
        drawSegment(theImage, aCxs - aHalfSpanX, aCys + aDr, aCxs + aHalfSpanX, aCys - aDr, aHalfW, theIsAntialiased);
        break;
      }
      case 2: // Aspect_TOM_X
      {
        drawSegment(theImage, aCx - aHalfSpanX, aCy - aHalfSpanY, aCx + aHalfSpanX, aCy + aHalfSpanY, aHalfW, theIsAntialiased);
        drawSegment(theImage, aCx - aHalfSpanX, aCy + aHalfSpanY, aCx + aHalfSpanX, aCy - aHalfSpanY, aHalfW, theIsAntialiased);
        break;
      }
      case 3: // Aspect_TOM_O
      {
        float aROut = 0.5f * Min (theWidthDev, theHeightDev);
        // snap the radius down when the ring boundary falls exactly onto pixel centers
        // producing 1px-wide cardinal tips (crisp rasterization only)
        if (!theIsAntialiased
         && (aCx == int(aCx)) == (aROut == int(aROut)))
        {
          aROut -= 0.5f;
        }
        drawRing(theImage, aCx, aCy, aROut - theThickness, aROut, theIsAntialiased);
        break;
      }
      case 4: // Aspect_TOM_SQUARE
      {
        const float aHalfSize = 0.5f * Min (theWidthDev, theHeightDev);
        drawSquareOutline(theImage, aCx, aCy, aHalfSize, theThickness, theIsAntialiased);
        break;
      }
      case 5: // Aspect_TOM_DIAMOND
      {
        const float aHalfSize = 0.5f * Min (theWidthDev, theHeightDev);
        drawDiamondOutline(theImage, aCx, aCy, aHalfSize, theThickness, theIsAntialiased);
        break;
      }
      case 6: // Aspect_TOM_O_DISK
      {
        const float aROut = 0.5f * Min (theWidthDev, theHeightDev);
        drawDisc(theImage, aCx, aCy, aROut, theIsAntialiased);
        break;
      }
    }
  }
}

// =======================================================================
// function : Graphic3d_MarkerImage
// purpose  :
// =======================================================================
Graphic3d_MarkerImage::Graphic3d_MarkerImage (const Handle(Image_PixMap)& theImage,
                                              const Handle(Image_PixMap)& theImageAlpha)
: myImage  (theImage),
  myImageAlpha (theImageAlpha),
  myMargin (1),
  myWidth  ((Standard_Integer )theImage->Width()),
  myHeight ((Standard_Integer )theImage->Height())
{
  myImageId = TCollection_AsciiString ("Graphic3d_MarkerImage_")
            + TCollection_AsciiString (Standard_Atomic_Increment (&THE_MARKER_IMAGE_COUNTER));

  myImageAlphaId = TCollection_AsciiString ("Graphic3d_MarkerImageAlpha_")
                 + TCollection_AsciiString (THE_MARKER_IMAGE_COUNTER);

  if (!theImageAlpha.IsNull())
  {
    if (theImageAlpha->Format() != Image_Format_Alpha
     && theImageAlpha->Format() != Image_Format_Gray)
    {
      throw Standard_ProgramError ("Graphic3d_MarkerImage, wrong color format of alpha image");
    }
    if (theImageAlpha->SizeX() != theImage->SizeX()
     || theImageAlpha->SizeY() != theImage->SizeY())
    {
      throw Standard_ProgramError ("Graphic3d_MarkerImage, wrong dimensions of alpha image");
    }
  }
}

// =======================================================================
// function : Graphic3d_MarkerImage
// purpose  :
// =======================================================================
Graphic3d_MarkerImage::Graphic3d_MarkerImage (const TCollection_AsciiString& theId,
                                              const TCollection_AsciiString& theAlphaId,
                                              const Handle(Image_PixMap)& theImage,
                                              const Handle(Image_PixMap)& theImageAlpha)
: myImageId (theId),
  myImageAlphaId (theAlphaId),
  myImage  (theImage),
  myImageAlpha (theImageAlpha),
  myMargin (1),
  myWidth  ((Standard_Integer )theImage->Width()),
  myHeight ((Standard_Integer )theImage->Height())
{
  if (!theImageAlpha.IsNull())
  {
    if (theImageAlpha->Format() != Image_Format_Alpha
     && theImageAlpha->Format() != Image_Format_Gray)
    {
      throw Standard_ProgramError ("Graphic3d_MarkerImage, wrong color format of alpha image");
    }
    if (theImageAlpha->SizeX() != theImage->SizeX()
     || theImageAlpha->SizeY() != theImage->SizeY())
    {
      throw Standard_ProgramError ("Graphic3d_MarkerImage, wrong dimensions of alpha image");
    }
  }
}

// =======================================================================
// function : Graphic3d_MarkerImage
// purpose  :
// =======================================================================
Graphic3d_MarkerImage::Graphic3d_MarkerImage (const Handle(TColStd_HArray1OfByte)& theBitMap,
                                              const Standard_Integer theWidth,
                                              const Standard_Integer theHeight)
: myBitMap (theBitMap),
  myMargin (1),
  myWidth  (theWidth),
  myHeight (theHeight)
{
  myImageId = TCollection_AsciiString ("Graphic3d_MarkerImage_")
            + TCollection_AsciiString (Standard_Atomic_Increment (&THE_MARKER_IMAGE_COUNTER));

  myImageAlphaId = TCollection_AsciiString ("Graphic3d_MarkerImageAlpha_")
                 + TCollection_AsciiString (THE_MARKER_IMAGE_COUNTER);
}

// =======================================================================
// function : IsColoredImage
// purpose  :
// =======================================================================
bool Graphic3d_MarkerImage::IsColoredImage() const
{
  return !myImage.IsNull()
       && myImage->Format() != Image_Format_Alpha
       && myImage->Format() != Image_Format_Gray;
}

// =======================================================================
// function : GetBitMapArray
// purpose  :
// =======================================================================
Handle(TColStd_HArray1OfByte) Graphic3d_MarkerImage::GetBitMapArray (const Standard_Real theAlphaValue,
                                                                     const Standard_Boolean theIsTopDown) const
{
  if (!myBitMap.IsNull()
    || myImage.IsNull())
  {
    return myBitMap;
  }

  const Standard_Integer aNumOfBytesInRow = (Standard_Integer )(myImage->Width() / 8) + (myImage->Width() % 8 ? 1 : 0);
  const Standard_Integer aNumOfBytes      = (Standard_Integer )(aNumOfBytesInRow * myImage->Height());
  const Standard_Integer aHeight = (Standard_Integer )myImage->Height();
  const Standard_Integer aWidth  = (Standard_Integer )myImage->Width();
  Handle(TColStd_HArray1OfByte) aBitMap = new TColStd_HArray1OfByte (0, aNumOfBytes - 1);
  aBitMap->Init (0);
  for (Standard_Integer aRow = 0; aRow < aHeight; aRow++)
  {
    const Standard_Integer aResRow = !theIsTopDown ? (aHeight - aRow - 1) : aRow;
    for (Standard_Integer aColumn = 0; aColumn < aWidth; aColumn++)
    {
      const Quantity_ColorRGBA aColor = myImage->PixelColor (aColumn, aRow);
      Standard_Boolean aBitOn = Standard_False;
      if (myImage->Format() == Image_Format_Gray)
      {
        aBitOn = aColor.GetRGB().Red() > theAlphaValue;
      }
      else //if (myImage->Format() == Image_Format_Alpha)
      {
        aBitOn = aColor.Alpha() > theAlphaValue;
      }

      Standard_Integer anIndex = aNumOfBytesInRow * aResRow + aColumn / 8;
      aBitMap->SetValue (anIndex, (Standard_Byte)(aBitMap->Value (anIndex) +
                                                  (aBitOn ? (0x80 >> (aColumn % 8)) : 0)));
    }
  }

  return aBitMap;
}

// =======================================================================
// function : GetImage
// purpose  :
// =======================================================================
const Handle(Image_PixMap)& Graphic3d_MarkerImage::GetImage()
{
  if (!myImage.IsNull()
    || myBitMap.IsNull())
  {
    return myImage;
  }

  // Converting a byte array to bitmap image. Row and column offsets are used
  // to store bitmap in a square image, so the image will not be stretched
  // when rendering with point sprites.
  const Standard_Integer aNumOfBytesInRow = myWidth / 8 + (myWidth % 8 ? 1 : 0);
  const Standard_Integer aSize            = Max (myWidth, myHeight);
  const Standard_Integer aRowOffset       = (aSize - myHeight) / 2 + myMargin;
  const Standard_Integer aColumnOffset    = (aSize - myWidth ) / 2 + myMargin;
  const Standard_Integer aLowerIndex      = myBitMap->Lower();

  myImage = new Image_PixMap();
  myImage->InitZero (Image_Format_Alpha, aSize + myMargin * 2, aSize + myMargin * 2);
  for (Standard_Integer aRowIter = 0; aRowIter < myHeight; aRowIter++)
  {
    Standard_Byte* anImageRow = myImage->ChangeRow (aRowIter + aRowOffset);
    for (Standard_Integer aColumnIter = 0; aColumnIter < myWidth; aColumnIter++)
    {
      Standard_Boolean aBitOn = (myBitMap->Value (aLowerIndex + aNumOfBytesInRow * aRowIter + aColumnIter / 8) & (0x80 >> (aColumnIter % 8))) != 0;
      anImageRow[aColumnIter + aColumnOffset] = aBitOn ? 255 : 0;
    }
  }

  return myImage;
}

// =======================================================================
// function : GetImageAlpha
// purpose  :
// =======================================================================
const Handle(Image_PixMap)& Graphic3d_MarkerImage::GetImageAlpha()
{
  if (!myImageAlpha.IsNull())
  {
    return myImageAlpha;
  }

  if (!myImage.IsNull())
  {
    if (myImage->Format() == Image_Format_Gray
     || myImage->Format() == Image_Format_Alpha)
    {
      myImageAlpha = myImage;
    }
    else
    {
      myImageAlpha = new Image_PixMap();
      myImageAlpha->InitZero (Image_Format_Alpha, myImage->Width(), myImage->Height());
      myImageAlpha->SetTopDown (Standard_False);
      for (Standard_Size aRowIter = 0; aRowIter < myImage->Height(); aRowIter++)
      {
        Standard_Byte* anImageRow = myImageAlpha->ChangeRow (aRowIter);
        for (Standard_Size aColumnIter = 0; aColumnIter < myImage->Width(); aColumnIter++)
        {
          const Quantity_ColorRGBA aColor = myImage->PixelColor ((Standard_Integer)aColumnIter, (Standard_Integer)aRowIter);
          anImageRow[aColumnIter] = Standard_Byte (255.0 * aColor.Alpha());
        }
      }
    }
  }

  return myImageAlpha;
}

// =======================================================================
// function : GetImageId
// purpose  :
// =======================================================================
const TCollection_AsciiString& Graphic3d_MarkerImage::GetImageId() const
{
  return myImageId;
}

// =======================================================================
// function : GetImageAlphaId
// purpose  :
// =======================================================================
const TCollection_AsciiString& Graphic3d_MarkerImage::GetImageAlphaId() const
{
  return myImageAlphaId;
}

// =======================================================================
// function : GetTextureSize
// purpose  :
// =======================================================================
void Graphic3d_MarkerImage::GetTextureSize (Standard_Integer& theWidth,
                                            Standard_Integer& theHeight) const
{
  theWidth  = myWidth;
  theHeight = myHeight;
}

// =======================================================================
// function : GetMarkerImage
// purpose  :
// =======================================================================
Handle(Graphic3d_MarkerImage) Graphic3d_MarkerImage::StandardMarker (const Aspect_TypeOfMarker theMarkerType,
                                                                     const Standard_ShortReal theScale,
                                                                     const Graphic3d_Vec4& theColor,
                                                                     const Standard_ShortReal theResolutionRatio,
                                                                     const Standard_Boolean theIsAntialiased)
{
  if (theMarkerType == Aspect_TOM_USERDEFINED
   || theMarkerType == Aspect_TOM_EMPTY
   || theMarkerType == Aspect_TOM_POINT)
  {
    // just simple point without texture
    return Handle(Graphic3d_MarkerImage)();
  }

  const float aRatio = theResolutionRatio > 0.0f ? theResolutionRatio : 1.0f;
  // line thickness: fractional in anti-aliased mode, aligned to pixel grid in crisp mode
  const float aThickness = theIsAntialiased
                         ? Max(1.0f, aRatio)
                         : float(Max(1, int(aRatio + 0.5f)));
  const int aNbMarginPx = Max(1, int(aRatio + 0.5f));

  // predefined markers are defined with 0.5 scale step
  const int aScaleInt = int(theScale * 10.0f + 0.5f);
  const int aRatioInt = int(aRatio * 100.0f + 0.5f);
  TCollection_AsciiString aKey  = TCollection_AsciiString ("Graphic3d_MarkerImage_")      + THE_MARKER_NAMES[theMarkerType] + "_" + aScaleInt + "_" + aRatioInt;
  TCollection_AsciiString aKeyA = TCollection_AsciiString ("Graphic3d_MarkerImageAlpha_") + THE_MARKER_NAMES[theMarkerType] + "_" + aScaleInt + "_" + aRatioInt;
  if (theIsAntialiased)
  {
    aKey  += "_aa";
    aKeyA += "_aa";
  }
  if (theMarkerType == Aspect_TOM_BALL)
  {
    unsigned int aColor[3] =
    {
      (unsigned int )(255.0f * theColor.r()),
      (unsigned int )(255.0f * theColor.g()),
      (unsigned int )(255.0f * theColor.b())
    };
    char aBytes[8];
    Snprintf (aBytes, "%02X%02X%02X", aColor[0], aColor[1], aColor[2]);
    aKey += aBytes;
  }

  switch (theMarkerType)
  {
    case Aspect_TOM_O_POINT:
    case Aspect_TOM_O_PLUS:
    case Aspect_TOM_O_STAR:
    case Aspect_TOM_O_X:
    {
      // ring with the inner shape rendered at the same scale
      int aRingW = 0, aRingH = 0;
      markerDeviceDims(3, theScale, aRatio, aRingW, aRingH);
      int anInnerW = aRingW, anInnerH = aRingH;
      if (theMarkerType != Aspect_TOM_O_POINT)
      {
        markerDeviceDims(markerDimsBase(theMarkerType), theScale, aRatio, anInnerW, anInnerH);
      }
      else
      {
        const int aPointSize = theScale > 7.0f ? 7 : Max(1, int(theScale + 0.5f));
        anInnerW = Max(1, int(aPointSize * aRatio + 0.5f));
        // odd square is centered symmetrically on the pixel grid (even size would be biased)
        if (anInnerW % 2 == 0) { --anInnerW; }
        anInnerH = anInnerW;
      }

      const Standard_Integer aSize = Max(Max(aRingW, aRingH), Max(anInnerW, anInnerH)) + 2 * aNbMarginPx;
      Handle(Image_PixMap) anImage = new Image_PixMap();
      anImage->InitZero(Image_Format_Alpha, aSize, aSize);
      rasterizeBaseMarker(3, aRingW, aRingH, aThickness, theIsAntialiased, *anImage);
      if (theMarkerType == Aspect_TOM_O_POINT)
        drawRect(*anImage, 0.5f * (aSize - 1), 0.5f * (aSize - 1), anInnerW);
      else
        rasterizeBaseMarker(markerShapeCode(theMarkerType), anInnerW, anInnerH, aThickness, theIsAntialiased, *anImage);

      Handle(Graphic3d_MarkerImage) aNewMarkerImage = new Graphic3d_MarkerImage(aKey, aKey, anImage);
      return aNewMarkerImage;
    }
    case Aspect_TOM_RING1:
    case Aspect_TOM_RING2:
    case Aspect_TOM_RING3:
    {
      // thick ring composed of several single rings
      Standard_ShortReal aLimit = 0.0f;
      if (theMarkerType == Aspect_TOM_RING1)
        aLimit = theScale * 0.2f;
      else if (theMarkerType == Aspect_TOM_RING2)
        aLimit = theScale * 0.5f;
      else if (theMarkerType == Aspect_TOM_RING3)
        aLimit = theScale * 0.8f;

      int aRingW = 0, aRingH = 0;
      markerDeviceDims(3, theScale, aRatio, aRingW, aRingH);
      const int aSize = Max(aRingW, aRingH) + 2 * aNbMarginPx;
      Handle(Image_PixMap) anImage = new Image_PixMap();
      anImage->InitZero(Image_Format_Alpha, aSize, aSize);
      const float aCx = 0.5f * (aSize - 1);
      const float aCy = 0.5f * (aSize - 1);
      for (float aScale = Max(theScale, 1.0f); aScale > aLimit && aScale >= 1.0f; aScale -= 0.1f)
      {
        int aW = 0, aH = 0;
        markerDeviceDims(3, aScale, aRatio, aW, aH);
        const float aROut = 0.5f * Min(aW, aH);
        drawRing(*anImage, aCx, aCy, aROut - aThickness, aROut, theIsAntialiased);
      }

      Handle(Graphic3d_MarkerImage) aNewMarkerImage = new Graphic3d_MarkerImage(aKey, aKey, anImage);
      return aNewMarkerImage;
    }
    case Aspect_TOM_BALL:
    {
      // shaded ball - set of rings with lightness decreasing towards the center
      Standard_Integer aRingW = 0, aRingH = 0;
      markerDeviceDims(3, theScale, aRatio, aRingW, aRingH);
      const Standard_Integer aSize = Max(aRingW, aRingH) + 2 * aNbMarginPx;
      Handle(Image_PixMap) anImage  = new Image_PixMap();
      Handle(Image_PixMap) anImageA = new Image_PixMap();
      anImage ->InitZero(Image_Format_RGBA,  aSize, aSize);
      anImageA->InitZero(Image_Format_Alpha, aSize, aSize);

      NCollection_Vec4<Standard_Real> aColor(theColor);
      Image_ColorRGBA aColor32;
      aColor32.a() = 255;
      Standard_Real aHLS[3];
      const float aCx = 0.5f * (aSize - 1);
      const float aCy = 0.5f * (aSize - 1);
      for (float aScale = Max(theScale, 1.0f); aScale >= 1.0f; aScale -= 0.1f)
      {
        Quantity_Color::RgbHls(aColor.r(), aColor.g(), aColor.b(), aHLS[0], aHLS[1], aHLS[2]);
        aHLS[2] *= 0.95; // 5% lightness change
        Quantity_Color::HlsRgb(aHLS[0], aHLS[1], aHLS[2], aColor.r(), aColor.g(), aColor.b());
        aColor32.r() = Standard_Byte(255.0 * aColor.r());
        aColor32.g() = Standard_Byte(255.0 * aColor.g());
        aColor32.b() = Standard_Byte(255.0 * aColor.b());

        int aW = 0, aH = 0;
        markerDeviceDims(3, aScale, aRatio, aW, aH);
        const float aROut = 0.5f * Min(aW, aH);
        for (int aRow = Max(0, int(aCy - aROut - 1.0f));
             aRow <= Min(aSize - 1, int(aCy + aROut + 1.0f)); ++aRow)
        {
          const float aDeltaY = aRow - aCy;
          for (int aCol = Max(0, int(aCx - aROut - 1.0f));
               aCol <= Min(aSize - 1, int(aCx + aROut + 1.0f)); ++aCol)
          {
            const float aDeltaX = aCol - aCx;
            const float aDist2  = aDeltaX * aDeltaX + aDeltaY * aDeltaY;
            float aCov = 0.0f;
            if (theIsAntialiased)
            {
              if (aDist2 > (aROut + 0.5f) * (aROut + 0.5f))
                continue;

              const float aDist   = (float)Sqrt(aDist2);
              const float aCovOut = Max(0.0f, Min(1.0f, aROut + 0.5f - aDist));
              const float aCovIn  = Max(0.0f, Min(1.0f, aDist - (aROut - aThickness) + 0.5f));
              aCov = Min(aCovOut, aCovIn);
            }
            else if (aDist2 > (aROut - aThickness) * (aROut - aThickness)
                  && aDist2 <= aROut * aROut)
            {
              aCov = 1.0f;
            }
            if (aCov > 0.0f)
            {
              const Standard_Byte anAlpha = Standard_Byte(255.0f * aCov + 0.5f);
              Image_ColorRGBA& aColorRgba = anImage->ChangeValue<Image_ColorRGBA>((Standard_Size )aRow, (Standard_Size )aCol);
              aColorRgba.r() = aColor32.r();
              aColorRgba.g() = aColor32.g();
              aColorRgba.b() = aColor32.b();
              if (anAlpha > aColorRgba.a())
                aColorRgba.a() = anAlpha;

              Standard_Byte& anAlphaA = anImageA->ChangeValue<Standard_Byte>((Standard_Size )aRow, (Standard_Size )aCol);
              if (anAlpha > anAlphaA)
                anAlphaA = anAlpha;
            }
          }
        }
      }
      Handle(Graphic3d_MarkerImage) aNewMarkerImage = new Graphic3d_MarkerImage(aKey, aKeyA, anImage, anImageA);
      return aNewMarkerImage;
    }
    default:
    {
      // Aspect_TOM_PLUS, Aspect_TOM_STAR, Aspect_TOM_X, Aspect_TOM_O and the new shapes
      int aWidth = 0, aHeight = 0;
      markerDeviceDims(markerDimsBase(theMarkerType), theScale, aRatio, aWidth, aHeight);
      const int aSize = Max(aWidth, aHeight) + 2 * aNbMarginPx;
      Handle(Image_PixMap) anImage = new Image_PixMap();
      anImage->InitZero(Image_Format_Alpha, aSize, aSize);
      rasterizeBaseMarker(markerShapeCode(theMarkerType), aWidth, aHeight, aThickness, theIsAntialiased, *anImage);
      Handle(Graphic3d_MarkerImage) aNewMarkerImage = new Graphic3d_MarkerImage(aKey, aKey, anImage);
      return aNewMarkerImage;
    }
  }
}
