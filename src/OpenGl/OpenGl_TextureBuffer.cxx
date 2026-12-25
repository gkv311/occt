// Created by: Kirill GAVRILOV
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

#include <OpenGl_TextureBuffer.hxx>

#include <OpenGl_ArbTBO.hxx>
#include <OpenGl_GlCore20.hxx>
#include <OpenGl_Context.hxx>
#include <Standard_Assert.hxx>

#include <cstring>

IMPLEMENT_STANDARD_RTTIEXT(OpenGl_TextureBuffer, OpenGl_Buffer)

// =======================================================================
// function : OpenGl_TextureBuffer
// purpose  :
// =======================================================================
OpenGl_TextureBuffer::OpenGl_TextureBuffer(bool theToUse2DFallback)
: myTextureId(NO_TEXTURE),
  myTexFormat(GL_RGBA32F),
  myIs2DFallback(theToUse2DFallback)
{
  //
}

// =======================================================================
// function : ~OpenGl_TextureBuffer
// purpose  :
// =======================================================================
OpenGl_TextureBuffer::~OpenGl_TextureBuffer()
{
  Release (NULL);
}

// =======================================================================
// function : GetTarget
// purpose  :
// =======================================================================
unsigned int OpenGl_TextureBuffer::GetTarget() const
{
  if (myIs2DFallback)
    return GL_TEXTURE_2D; // 2D texture presenting linear buffer

  return GL_TEXTURE_BUFFER; // GL_TEXTURE_BUFFER for OpenGL 3.1+, OpenGL ES 3.2
}

// =======================================================================
// function : Release
// purpose  :
// =======================================================================
void OpenGl_TextureBuffer::Release (OpenGl_Context* theGlCtx)
{
  if (myTextureId != NO_TEXTURE)
  {
    // application can not handle this case by exception - this is bug in code
    Standard_ASSERT_RETURN (theGlCtx != NULL,
      "OpenGl_TextureBuffer destroyed without GL context! Possible GPU memory leakage...",);

    if (theGlCtx->IsValid())
    {
      theGlCtx->core20fwd->glDeleteTextures (1, &myTextureId);
    }
    myTextureId = NO_TEXTURE;
  }
  my2DSize.SetValues(0, 0);
  my2DIsDirty = false;
  my2DData.clear();
  base_type::Release (theGlCtx);
}

// =======================================================================
// function : Create
// purpose  :
// =======================================================================
bool OpenGl_TextureBuffer::Create (const Handle(OpenGl_Context)& theGlCtx)
{
  if (!myIs2DFallback
   && !base_type::Create (theGlCtx))
  {
    return false;
  }

  if (myTextureId == NO_TEXTURE)
  {
    theGlCtx->core20fwd->glGenTextures (1, &myTextureId);
  }
  return myTextureId != NO_TEXTURE;
}

// =======================================================================
// function : init2DFallback
// =======================================================================
bool OpenGl_TextureBuffer::init2DFallback(const Handle(OpenGl_Context)& theGlCtx,
                                          const unsigned int     theComponentsNb,
                                          const Standard_Integer theElemsNb,
                                          const void*            theData,
                                          const unsigned int     theDataType)
{
  if (theComponentsNb < 1 || theComponentsNb > 4)
    return false; // unsupported format

  myDataType     = theDataType;
  myComponentsNb = theComponentsNb;
  myElemsNb      = theElemsNb;

  switch (theDataType)
  {
    case GL_FLOAT:        myTexFormat = GL_RGBA32F; break;
    case GL_UNSIGNED_INT: myTexFormat = GL_RGBA32I; break;
    default:
      return false; // 2D-fallback packing supports only elements of 32-bit size
  }

  // pack elements into RGBA texels laid out row-wise
  const int aWidth  = theElemsNb > 0 ? Min(theElemsNb, theGlCtx->MaxTextureSize()) : 0;
  const int aHeight = aWidth > 0 ? (theElemsNb + aWidth - 1) / aWidth : 0;
  my2DSize.SetValues(aWidth, aHeight);
  my2DData.assign (4 * aWidth * aHeight, 0u);
  if (theData != nullptr)
  {
    const Standard_Byte* aData = static_cast<const Standard_Byte*> (theData);
    for (int anElem = 0; anElem < theElemsNb; ++anElem)
    {
      unsigned int* aTexel = &my2DData[anElem * 4];
      for (unsigned int aComp = 0; aComp < theComponentsNb; ++aComp)
      {
        unsigned int aComp32 = 0;
        memcpy(&aComp32, aData + (anElem * theComponentsNb + aComp) * sizeof (unsigned int), sizeof (unsigned int));
        aTexel[aComp] = aComp32;
      }
    }
  }

  my2DIsDirty = true;
  if (!Create(theGlCtx))
    return false;

  // set sampler state once; data will be uploaded lazily at BindTexture() time
  theGlCtx->core20fwd->glActiveTexture(GL_TEXTURE0 + Graphic3d_TextureUnit_0);
  theGlCtx->core20fwd->glBindTexture(GL_TEXTURE_2D, myTextureId);
  theGlCtx->core20fwd->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  theGlCtx->core20fwd->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  theGlCtx->core20fwd->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  theGlCtx->core20fwd->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  theGlCtx->core20fwd->glBindTexture(GL_TEXTURE_2D, NO_TEXTURE);
  return true;
}

// =======================================================================
// function : Init
// purpose  :
// =======================================================================
bool OpenGl_TextureBuffer::Init (const Handle(OpenGl_Context)& theGlCtx,
                                 const unsigned int     theComponentsNb,
                                 const Standard_Integer theElemsNb,
                                 const float* theData)
{
  if (myIs2DFallback)
    return init2DFallback(theGlCtx, theComponentsNb, theElemsNb, theData, GL_FLOAT);

  if (theGlCtx->arbTBO == NULL)
  {
    return false;
  }
  else if (theComponentsNb < 1
        || theComponentsNb > 4)
  {
    // unsupported format
    return false;
  }
  else if (theComponentsNb == 3
       && !theGlCtx->arbTboRGB32)
  {
    return false;
  }
  else if (!Create (theGlCtx)
        || !base_type::Init (theGlCtx, theComponentsNb, theElemsNb, theData))
  {
    return false;
  }

  switch (theComponentsNb)
  {
    case 1: myTexFormat = GL_R32F;    break;
    case 2: myTexFormat = GL_RG32F;   break;
    case 3: myTexFormat = GL_RGB32F;  break; // GL_ARB_texture_buffer_object_rgb32
    case 4: myTexFormat = GL_RGBA32F; break;
  }

  Bind (theGlCtx);
  BindTexture  (theGlCtx, Graphic3d_TextureUnit_0);
  theGlCtx->arbTBO->glTexBuffer (GetTarget(), myTexFormat, myBufferId);
  UnbindTexture(theGlCtx, Graphic3d_TextureUnit_0);
  Unbind (theGlCtx);
  return true;
}

// =======================================================================
// function : Init
// purpose  :
// =======================================================================
bool OpenGl_TextureBuffer::Init (const Handle(OpenGl_Context)& theGlCtx,
                                 const unsigned int     theComponentsNb,
                                 const Standard_Integer theElemsNb,
                                 const unsigned int*    theData)
{
  if (myIs2DFallback)
    return init2DFallback(theGlCtx, theComponentsNb, theElemsNb, theData, GL_UNSIGNED_INT);

  if (theGlCtx->arbTBO == NULL)
  {
    return false;
  }
  else if (theComponentsNb < 1
        || theComponentsNb > 4)
  {
    // unsupported format
    return false;
  }
  else if (theComponentsNb == 3
       && !theGlCtx->arbTboRGB32)
  {
    return false;
  }
  else if (!Create (theGlCtx)
        || !base_type::Init (theGlCtx, theComponentsNb, theElemsNb, theData))
  {
    return false;
  }

  switch (theComponentsNb)
  {
    case 1: myTexFormat = GL_R32I;    break;
    case 2: myTexFormat = GL_RG32I;   break;
    case 3: myTexFormat = GL_RGB32I;  break;
    case 4: myTexFormat = GL_RGBA32I; break;
  }

  Bind (theGlCtx);
  BindTexture  (theGlCtx, Graphic3d_TextureUnit_0);
  theGlCtx->arbTBO->glTexBuffer (GetTarget(), myTexFormat, myBufferId);
  UnbindTexture(theGlCtx, Graphic3d_TextureUnit_0);
  Unbind (theGlCtx);
  return true;
}

// =======================================================================
// function : Init
// purpose  :
// =======================================================================
bool OpenGl_TextureBuffer::Init (const Handle(OpenGl_Context)& theGlCtx,
                                 const unsigned int     theComponentsNb,
                                 const Standard_Integer theElemsNb,
                                 const unsigned short*  theData)
{
  if (myIs2DFallback)
    return init2DFallback(theGlCtx, theComponentsNb, theElemsNb, theData, GL_UNSIGNED_SHORT);

  if (theGlCtx->arbTBO == NULL)
  {
    return false;
  }
  else if (theComponentsNb < 1
        || theComponentsNb > 4)
  {
    // unsupported format
    return false;
  }
  else if (!Create (theGlCtx)
        || !base_type::Init (theGlCtx, theComponentsNb, theElemsNb, theData))
  {
    return false;
  }

  switch (theComponentsNb)
  {
    case 1: myTexFormat = GL_R16I;    break;
    case 2: myTexFormat = GL_RG16I;   break;
    case 3: myTexFormat = GL_RGB16I;  break;
    case 4: myTexFormat = GL_RGBA16I; break;
  }

  Bind (theGlCtx);
  BindTexture  (theGlCtx, Graphic3d_TextureUnit_0);
  theGlCtx->arbTBO->glTexBuffer (GetTarget(), myTexFormat, myBufferId);
  UnbindTexture(theGlCtx, Graphic3d_TextureUnit_0);
  Unbind (theGlCtx);
  return true;
}

// =======================================================================
// function : Init
// purpose  :
// =======================================================================
bool OpenGl_TextureBuffer::Init (const Handle(OpenGl_Context)& theGlCtx,
                                 const unsigned int     theComponentsNb,
                                 const Standard_Integer theElemsNb,
                                 const Standard_Byte*   theData)
{
  if (myIs2DFallback)
    return init2DFallback(theGlCtx, theComponentsNb, theElemsNb, theData, GL_UNSIGNED_BYTE);

  if (theGlCtx->arbTBO == NULL)
  {
    return false;
  }
  else if (theComponentsNb < 1
        || theComponentsNb > 4)
  {
    // unsupported format
    return false;
  }
  else if (!Create (theGlCtx)
        || !base_type::Init (theGlCtx, theComponentsNb, theElemsNb, theData))
  {
    return false;
  }

  switch (theComponentsNb)
  {
    case 1: myTexFormat = GL_R8;    break;
    case 2: myTexFormat = GL_RG8;   break;
    case 3: myTexFormat = GL_RGB8;  break;
    case 4: myTexFormat = GL_RGBA8; break;
  }

  Bind (theGlCtx);
  BindTexture  (theGlCtx, Graphic3d_TextureUnit_0);
  theGlCtx->arbTBO->glTexBuffer (GetTarget(), myTexFormat, myBufferId);
  UnbindTexture(theGlCtx, Graphic3d_TextureUnit_0);
  Unbind (theGlCtx);
  return true;
}

// =======================================================================
// function : subData
// purpose  : Update part of the buffer with new data
// =======================================================================
bool OpenGl_TextureBuffer::subData (const Handle(OpenGl_Context)& theGlCtx,
                                    const Standard_Integer theElemFrom,
                                    const Standard_Integer theElemsNb,
                                    const void*            theData,
                                    const unsigned int     theDataType)
{
  if (myIs2DFallback)
  {
    if (my2DData.empty() || myDataType != theDataType
     || theElemFrom < 0 || (theElemFrom + theElemsNb) > myElemsNb)
      return false;

    const Standard_Byte* aData = static_cast<const Standard_Byte*> (theData);
    for (Standard_Integer anElem = 0; anElem < theElemsNb; ++anElem)
    {
      unsigned int* aTexel = &my2DData[(theElemFrom + anElem) * 4];
      for (unsigned int aComp = 0; aComp < myComponentsNb; ++aComp)
      {
        unsigned int aComp32 = 0;
        memcpy(&aComp32, aData + (anElem * myComponentsNb + aComp) * sizeof(unsigned int), sizeof(unsigned int));
        aTexel[aComp] = aComp32;
      }
    }
    my2DIsDirty = true;
    return true;
  }
  return base_type::subData (theGlCtx, theElemFrom, theElemsNb, theData, theDataType);
}

// =======================================================================
// function : flush2DFallback
// =======================================================================
void OpenGl_TextureBuffer::flush2DFallback (const Handle(OpenGl_Context)& theGlCtx) const
{
  if (!my2DIsDirty)
    return;

  switch (myTexFormat)
  {
    case GL_RGBA32I:
      theGlCtx->core20fwd->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32I, my2DSize.x(), my2DSize.y(), 0,
                                        GL_RGBA_INTEGER, GL_INT, my2DData.data());
      break;
    default:
      theGlCtx->core20fwd->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, my2DSize.x(), my2DSize.y(), 0,
                                        GL_RGBA, GL_FLOAT, my2DData.data());
      break;
  }
  my2DIsDirty = false;
}

// =======================================================================
// function : BindTexture
// purpose  :
// =======================================================================
void OpenGl_TextureBuffer::BindTexture (const Handle(OpenGl_Context)& theGlCtx,
                                        const Graphic3d_TextureUnit   theTextureUnit) const
{
  theGlCtx->core20fwd->glActiveTexture (GL_TEXTURE0 + theTextureUnit);
  theGlCtx->core20fwd->glBindTexture (GetTarget(), myTextureId);
  if (myIs2DFallback)
    flush2DFallback(theGlCtx);
}

// =======================================================================
// function : UnbindTexture
// purpose  :
// =======================================================================
void OpenGl_TextureBuffer::UnbindTexture (const Handle(OpenGl_Context)& theGlCtx,
                                          const Graphic3d_TextureUnit   theTextureUnit) const
{
  theGlCtx->core20fwd->glActiveTexture (GL_TEXTURE0 + theTextureUnit);
  theGlCtx->core20fwd->glBindTexture (GetTarget(), NO_TEXTURE);
}
