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

#ifndef _OpenGl_TextureBuffer_H__
#define _OpenGl_TextureBuffer_H__

#include <Graphic3d_TextureUnit.hxx>
#include <Graphic3d_Vec2.hxx>
#include <OpenGl_Buffer.hxx>

#include <vector>

//! Texture Buffer Object.
//! This is a special 1D texture that VBO-style initialized.
//! The main differences from general 1D texture:
//!  - no interpolation between field;
//!  - greater sizes;
//!  - special sampler object in GLSL shader to access data by index.
//!
//! Notice that though TBO is inherited from VBO this is to unify design
//! user shouldn't cast it to base class and all really useful methods
//! are declared in this class.
//!
//! The class supports an alternative presentation of a linear buffer as a plain 2D texture
//! (see 2D-fallback constructor) intended for OpenGL ES 3.0 / WebGL 2.0 contexts lacking texture buffer objects.
//! Each element is packed into a single RGBA texel (4 x 32-bit components, zero-padded)
//! laid out row-wise, and uploaded to GPU lazily at BindTexture() time.
class OpenGl_TextureBuffer : public OpenGl_Buffer
{
  DEFINE_STANDARD_RTTIEXT(OpenGl_TextureBuffer, OpenGl_Buffer)
public:

  //! Helpful constants
  static const unsigned int NO_TEXTURE = 0;

public:

  //! Create uninitialized TBO.
  //! @param[in] theToUse2DFallback  create plain 2D texture instead of TBO
  Standard_EXPORT explicit OpenGl_TextureBuffer(bool theToUse2DFallback);

  //! Create uninitialized TBO.
  OpenGl_TextureBuffer() : OpenGl_TextureBuffer(false) {}

  //! Destroy object, will throw exception if GPU memory not released with Release() before.
  Standard_EXPORT virtual ~OpenGl_TextureBuffer();

  //! Override VBO target
  Standard_EXPORT virtual unsigned int GetTarget() const Standard_OVERRIDE;

  //! Returns true if TBO is valid.
  //! Notice that no any real GL call is performed!
  bool IsValid() const
  {
    if (myIs2DFallback)
    {
      return myTextureId != NO_TEXTURE
          && !my2DData.empty();
    }
    return OpenGl_Buffer::IsValid()
        && myTextureId != NO_TEXTURE;
  }

  //! Destroy object - will release GPU memory if any.
  Standard_EXPORT virtual void Release (OpenGl_Context* theGlCtx) Standard_OVERRIDE;

  //! Creates VBO and Texture names (ids) if not yet generated.
  //! Data should be initialized by another method.
  Standard_EXPORT bool Create (const Handle(OpenGl_Context)& theGlCtx) Standard_OVERRIDE;

  //! Perform TBO initialization with specified data.
  //! Existing data will be deleted.
  Standard_EXPORT bool Init (const Handle(OpenGl_Context)& theGlCtx,
                             const unsigned int     theComponentsNb,
                             const Standard_Integer theElemsNb,
                             const float* theData);

  //! Perform TBO initialization with specified data.
  //! Existing data will be deleted.
  Standard_EXPORT bool Init (const Handle(OpenGl_Context)& theGlCtx,
                             const unsigned int     theComponentsNb,
                             const Standard_Integer theElemsNb,
                             const unsigned int*    theData);

  //! Perform TBO initialization with specified data.
  //! Existing data will be deleted.
  Standard_EXPORT bool Init (const Handle(OpenGl_Context)& theGlCtx,
                             const unsigned int     theComponentsNb,
                             const Standard_Integer theElemsNb,
                             const unsigned short*  theData);

  //! Perform TBO initialization with specified data.
  //! Existing data will be deleted.
  Standard_EXPORT bool Init (const Handle(OpenGl_Context)& theGlCtx,
                             const unsigned int     theComponentsNb,
                             const Standard_Integer theElemsNb,
                             const Standard_Byte*   theData);

  //! Bind TBO to specified Texture Unit.
  Standard_EXPORT void BindTexture (const Handle(OpenGl_Context)& theGlCtx,
                                    const Graphic3d_TextureUnit   theTextureUnit) const;

  //! Unbind TBO.
  Standard_EXPORT void UnbindTexture (const Handle(OpenGl_Context)& theGlCtx,
                                      const Graphic3d_TextureUnit   theTextureUnit) const;

  //! Returns name of TBO.
  unsigned int TextureId() const { return myTextureId; }

  //! Returns internal texture format.
  unsigned int TextureFormat() const { return myTexFormat; }

  //! Returns width of 2D texture presenting linear buffer in 2D-fallback mode.
  int Width2D() const { return my2DSize.x(); }

  //! Returns height of 2D texture presenting linear buffer in 2D-fallback mode.
  int Height2D() const { return my2DSize.y(); }

  //! Returns estimated GPU memory usage for holding data without considering overheads and allocation alignment rules.
  virtual Standard_Size EstimatedDataSize() const Standard_OVERRIDE
  {
    return myIs2DFallback
         ? my2DData.size() * sizeof(unsigned int)
         : base_type::EstimatedDataSize();
  }

protected:

  //! Initializes 2D texture presenting a linear buffer of RGBA texels (2D-fallback mode).
  Standard_EXPORT bool init2DFallback(const Handle(OpenGl_Context)& theGlCtx,
                                      const unsigned int     theComponentsNb,
                                      const Standard_Integer theElemsNb,
                                      const void*            theData,
                                      const unsigned int     theDataType);

  //! Update part of the buffer with new data (also handles 2D-fallback mode).
  Standard_EXPORT virtual bool subData (const Handle(OpenGl_Context)& theGlCtx,
                                        const Standard_Integer theElemFrom,
                                        const Standard_Integer theElemsNb,
                                        const void*            theData,
                                        const unsigned int     theDataType) Standard_OVERRIDE;

  //! Uploads pending data of 2D texture in fallback mode (texture should be bound).
  Standard_EXPORT void flush2DFallback(const Handle(OpenGl_Context)& theGlCtx) const;

protected:

  unsigned int myTextureId = 0; //!< texture id
  unsigned int myTexFormat = 0; //!< internal texture format

protected:

  std::vector<unsigned int> my2DData;               //!< host copy of 2D texture data in fallback mode
  Graphic3d_Vec2i           my2DSize;               //!< width and height of 2D texture in fallback mode
  bool                      myIs2DFallback = false; //!< 2D texture fallback mode instead of TBO
  mutable bool              my2DIsDirty = false;    //!< pending upload of 2D texture in fallback mode

};

DEFINE_STANDARD_HANDLE(OpenGl_TextureBuffer, OpenGl_Buffer)

#endif // _OpenGl_TextureBuffer_H__
