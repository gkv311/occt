// Created on: 2010-09-16
// Created by: KGV
// Copyright (c) 2010-2014 OPEN CASCADE SAS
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

#include <Image_AlienPixMap.hxx>

#include <Message.hxx>

IMPLEMENT_STANDARD_RTTIEXT(Image_AlienPixMap,Image_PixMap)

// =======================================================================
// function : Image_AlienPixMap
// purpose  :
// =======================================================================
Image_AlienPixMap::Image_AlienPixMap()
{
  myLibImage = Image_RWPixMap::DefaultSelector();
  SetTopDown (myLibImage->IsTopDownDefault());
}

// =======================================================================
// function : ~Image_AlienPixMap
// purpose  :
// =======================================================================
Image_AlienPixMap::~Image_AlienPixMap()
{
  //
}

// =======================================================================
// function : InitTrash
// purpose  :
// =======================================================================
bool Image_AlienPixMap::InitTrash (Image_Format        thePixelFormat,
                                   const Standard_Size theSizeX,
                                   const Standard_Size theSizeY,
                                   const Standard_Size theSizeRowBytes)
{
  return myLibImage->InitTrash(*this, thePixelFormat, NCollection_Vec3<Standard_Size>(theSizeX, theSizeY, 1), theSizeRowBytes);
}

// =======================================================================
// function : IsTopDownDefault
// purpose  :
// =======================================================================
bool Image_AlienPixMap::IsTopDownDefault()
{
  return Image_RWPixMap::DefaultSelector()->IsTopDownDefault();
}

// =======================================================================
// function : Load
// purpose  :
// =======================================================================
bool Image_AlienPixMap::Load (const Standard_Byte* theData,
                              Standard_Size theLength,
                              const TCollection_AsciiString& theImagePath)
{
  Handle(NCollection_Buffer) aBuffer;
  if (theData != nullptr)
  {
    aBuffer = new NCollection_Buffer(nullptr, theLength, const_cast<Standard_Byte*>(theData));
  }
  return myLibImage->Read(*this, aBuffer, nullptr, theImagePath);
}

// =======================================================================
// function : Load
// purpose  :
// =======================================================================
bool Image_AlienPixMap::Load (std::istream& theStream,
                              const TCollection_AsciiString& theFileName)
{
  return myLibImage->Read(*this, Handle(NCollection_Buffer)(), &theStream, theFileName);
}

// =======================================================================
// function : Save
// purpose  :
// =======================================================================
bool Image_AlienPixMap::Save (const TCollection_AsciiString& theFileName)
{
  return myLibImage->Write(*this, theFileName, "");
}

// =======================================================================
// function : AdjustGamma
// purpose  :
// =======================================================================
bool Image_AlienPixMap::AdjustGamma (const Standard_Real theGammaCorr)
{
  return myLibImage->AdjustGamma(*this, theGammaCorr);
}

// =======================================================================
// function : Dump
// =======================================================================
void Image_AlienPixMap::Dump(Standard_OStream& theStream,
                             const Image_PixMap& thePixmap,
                             const int theMaxWidth,
                             const bool theToColor)
{
  if (thePixmap.IsEmpty())
    return;

  // terminal character cells are about twice taller than wider,
  // hence the vertical scale is halved in the ASCII-art mode and two characters
  // are emitted per pixel in the truecolor blocks mode
  const int aNbCols = theToColor
                    ? Min((int )thePixmap.SizeX(), theMaxWidth / 2)
                    : Min((int )thePixmap.SizeX(), theMaxWidth);
  if (aNbCols < 1)
    return;

  const int aNbRows = Max(1, int(double(thePixmap.SizeY()) * double(aNbCols)
                               / double(thePixmap.SizeX()) * (theToColor ? 1.0 : 0.5) + 0.5));

  static constexpr char theAsciiRamp[] = " .:-=+*#%@";
  constexpr int aRampNb = int(sizeof(theAsciiRamp) - 1);
  for (int aRow = 0; aRow < aNbRows; ++aRow)
  {
    // the color state is reset at the end of each row, hence the first pixel
    // of the row should emit the color escape sequence even if it is unchanged
    float aPrevR = -1.0f, aPrevG = -1.0f, aPrevB = -1.0f;
    const size_t aSrcY0  = (size_t(aRow)     * thePixmap.SizeY()) / aNbRows;
    const size_t aSrcY1  = (size_t(aRow + 1) * thePixmap.SizeY()) / aNbRows;
    for (int aCol = 0; aCol < aNbCols; ++aCol)
    {
      const size_t aSrcX0 = (size_t(aCol)     * thePixmap.SizeX()) / aNbCols;
      const size_t aSrcX1 = (size_t(aCol + 1) * thePixmap.SizeX()) / aNbCols;
      float aR = 0.0f, aG = 0.0f, aB = 0.0f;
      size_t aNbPixels = 0;
      for (size_t aSrcY = aSrcY0; aSrcY < aSrcY1; ++aSrcY)
      {
        for (size_t aSrcX = aSrcX0; aSrcX < aSrcX1; ++aSrcX)
        {
          const NCollection_Vec4<float> aRgba = thePixmap.PixelColor((int )aSrcX, (int )aSrcY);
          // composite the color over the black background
          const float anAlpha = aRgba.a();
          aR += aRgba.r() * anAlpha;
          aG += aRgba.g() * anAlpha;
          aB += aRgba.b() * anAlpha;
          ++aNbPixels;
        }
      }
      if (aNbPixels == 0)
        continue;

      aR = Min(aR / float(aNbPixels), 1.0f);
      aG = Min(aG / float(aNbPixels), 1.0f);
      aB = Min(aB / float(aNbPixels), 1.0f);
      if (theToColor)
      {
        // emit the background color escape sequence only when the color changes
        if (aR != aPrevR || aG != aPrevG || aB != aPrevB)
        {
          aPrevR = aR; aPrevG = aG; aPrevB = aB;
          char aBuf[64];
          Snprintf(aBuf, sizeof(aBuf), "\x1b[48;2;%d;%d;%dm",
                   int(aR * 255.0f + 0.5f), int(aG * 255.0f + 0.5f), int(aB * 255.0f + 0.5f));
          theStream << aBuf;
        }
        theStream << "  ";
      }
      else
      {
        const float aLum = 0.2126f * aR + 0.7152f * aG + 0.0722f * aB;
        theStream << theAsciiRamp[Min(int(aLum * aRampNb), aRampNb - 1)];
      }
    }
    if (theToColor)
      theStream << "\x1b[0m";

    theStream << "\n";
  }
}
