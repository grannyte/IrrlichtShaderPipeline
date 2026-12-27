// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_MATERIAL_H_INCLUDED__
#define __S_MATERIAL_H_INCLUDED__

#include "SColor.h"
#include "matrix4.h"
#include "irrArray.h"
#include "irrMath.h"
#include "EMaterialTypes.h"
#include "EMaterialFlags.h"
#include "SMaterialLayer.h"
#include "SMaterialConstants.h"

namespace irr
{
namespace video
{
	class ITexture;

	//! Flag for EMT_ONETEXTURE_BLEND, ( BlendFactor ) BlendFunc = source * sourceFactor + dest * destFactor
	enum E_BLEND_FACTOR
	{
		EBF_ZERO	= 0,		//!< src & dest	(0, 0, 0, 0)
		EBF_ONE,			//!< src & dest	(1, 1, 1, 1)
		EBF_DST_COLOR,			//!< src	(destR, destG, destB, destA)
		EBF_ONE_MINUS_DST_COLOR,	//!< src	(1-destR, 1-destG, 1-destB, 1-destA)
		EBF_SRC_COLOR,			//!< dest	(srcR, srcG, srcB, srcA)
		EBF_ONE_MINUS_SRC_COLOR,	//!< dest	(1-srcR, 1-srcG, 1-srcB, 1-srcA)
		EBF_SRC_ALPHA,			//!< src & dest	(srcA, srcA, srcA, srcA)
		EBF_ONE_MINUS_SRC_ALPHA,	//!< src & dest	(1-srcA, 1-srcA, 1-srcA, 1-srcA)
		EBF_DST_ALPHA,			//!< src & dest	(destA, destA, destA, destA)
		EBF_ONE_MINUS_DST_ALPHA,	//!< src & dest	(1-destA, 1-destA, 1-destA, 1-destA)
		EBF_SRC_ALPHA_SATURATE,		//!< src	(min(srcA, 1-destA), idem, ...)

		// Dual-source blending (EVDF_DUAL_SOURCE_BLEND): the second source is the pixel shader's
		// SV_Target1 output. Render target 0 only; a driver seeing one of these on another slot
		// falls back to EBF_ONE and warns. Appended so the values above keep their numbers.
		EBF_SRC1_COLOR,			//!< src & dest	(src1R, src1G, src1B, src1A)
		EBF_ONE_MINUS_SRC1_COLOR,	//!< src & dest	(1-src1R, 1-src1G, 1-src1B, 1-src1A)
		EBF_SRC1_ALPHA,			//!< src & dest	(src1A, src1A, src1A, src1A)
		EBF_ONE_MINUS_SRC1_ALPHA,	//!< src & dest	(1-src1A, 1-src1A, 1-src1A, 1-src1A)

		// SMaterial::BlendConstant. Only D3D11, D3D12 and Vulkan know them.
		EBF_CONSTANT,			//!< src & dest	the constant
		EBF_ONE_MINUS_CONSTANT		//!< src & dest	1 - the constant
	};

	//! Logic operation applied in place of blending (SMaterial::LogicOp, EVDF_LOGIC_OP).
	/** Integer and UNORM render targets only: the D3D drivers ignore it when one of the bound targets
	has another format, Vulkan leaves such a target out. The names follow D3D12_LOGIC_OP / VkLogicOp:
	s = source, d = destination. */
	enum E_LOGIC_OP
	{
		ELO_NONE = 0,		//!< blend as the material says
		ELO_CLEAR,		//!< 0
		ELO_SET,		//!< 1
		ELO_COPY,		//!< s
		ELO_COPY_INVERTED,	//!< ~s
		ELO_NOOP,		//!< d
		ELO_INVERT,		//!< ~d
		ELO_AND,		//!< s & d
		ELO_NAND,		//!< ~(s & d)
		ELO_OR,			//!< s | d
		ELO_NOR,		//!< ~(s | d)
		ELO_XOR,		//!< s ^ d
		ELO_EQUIV,		//!< ~(s ^ d)
		ELO_AND_REVERSE,	//!< s & ~d
		ELO_AND_INVERTED,	//!< ~s & d
		ELO_OR_REVERSE,		//!< s | ~d
		ELO_OR_INVERTED		//!< ~s | d
	};

	//! Values defining the blend operation
	enum E_BLEND_OPERATION
	{
		EBO_NONE = 0,	//!< No blending happens
		EBO_ADD,	//!< Default blending adds the color values
		EBO_SUBTRACT,	//!< This mode subtracts the color values
		EBO_REVSUBTRACT,//!< This modes subtracts destination from source
		EBO_MIN,	//!< Choose minimum value of each color channel
		EBO_MAX,	//!< Choose maximum value of each color channel
		EBO_MIN_FACTOR,	//!< Choose minimum value of each color channel after applying blend factors, not widely supported
		EBO_MAX_FACTOR,	//!< Choose maximum value of each color channel after applying blend factors, not widely supported
		EBO_MIN_ALPHA,	//!< Choose minimum value of each color channel based on alpha value, not widely supported
		EBO_MAX_ALPHA	//!< Choose maximum value of each color channel based on alpha value, not widely supported
	};

	//! MaterialTypeParam: e.g. DirectX: D3DTOP_MODULATE, D3DTOP_MODULATE2X, D3DTOP_MODULATE4X
	enum E_MODULATE_FUNC
	{
		EMFN_MODULATE_1X	= 1,
		EMFN_MODULATE_2X	= 2,
		EMFN_MODULATE_4X	= 4
	};

	//! Comparison function, e.g. for depth buffer test
	enum E_COMPARISON_FUNC
	{
		//! Depth test disabled (disable also write to depth buffer)
		ECFN_DISABLED=0,
		//! <= test, default for e.g. depth test
		ECFN_LESSEQUAL=1,
		//! Exact equality
		ECFN_EQUAL=2,
		//! exclusive less comparison, i.e. <
		ECFN_LESS,
		//! Succeeds almost always, except for exact equality
		ECFN_NOTEQUAL,
		//! >= test
		ECFN_GREATEREQUAL,
		//! inverse of <=
		ECFN_GREATER,
		//! test succeeds always
		ECFN_ALWAYS,
		//! Test never succeeds
		ECFN_NEVER
	};

	//! Enum values for enabling/disabling color planes for rendering
	enum E_COLOR_PLANE
	{
		//! No color enabled
		ECP_NONE=0,
		//! Alpha enabled
		ECP_ALPHA=1,
		//! Red enabled
		ECP_RED=2,
		//! Green enabled
		ECP_GREEN=4,
		//! Blue enabled
		ECP_BLUE=8,
		//! All colors, no alpha
		ECP_RGB=14,
		//! All planes enabled
		ECP_ALL=15
	};

	//! Source of the alpha value to take
	/** This is currently only supported in EMT_ONETEXTURE_BLEND. You can use an
	or'ed combination of values. Alpha values are modulated (multiplicated). */
	enum E_ALPHA_SOURCE
	{
		//! Use no alpha, somewhat redundant with other settings
		EAS_NONE=0,
		//! Use vertex color alpha
		EAS_VERTEX_COLOR,
		//! Use texture alpha channel
		EAS_TEXTURE
	};

	//! Pack srcRGBFact, dstRGBFact, srcAlphaFact, dstAlphaFact, Modulate and alpha source to MaterialTypeParam or BlendFactor
	/** alpha source can be an OR'ed combination of E_ALPHA_SOURCE values.
	alphaOperation is for BlendFactor only: the operation of the alpha channel, EBO_NONE for that of the color.
	D3D11, D3D12 and Vulkan; the older drivers ignore it. */
	inline f32 pack_textureBlendFuncSeparate(const E_BLEND_FACTOR srcRGBFact, const E_BLEND_FACTOR dstRGBFact,
			const E_BLEND_FACTOR srcAlphaFact, const E_BLEND_FACTOR dstAlphaFact,
			const E_MODULATE_FUNC modulate=EMFN_MODULATE_1X, const u32 alphaSource=EAS_TEXTURE,
			const E_BLEND_OPERATION alphaOperation=EBO_NONE)
	{
		// The fifth bit of each factor has a place of its own, so that values packed before it existed stay valid.
		const u32 high = ((u32)srcAlphaFact >> 4 << 3) | ((u32)dstAlphaFact >> 4 << 2) |
			((u32)srcRGBFact >> 4 << 1) | ((u32)dstRGBFact >> 4);
		const u32 tmp = ((u32)alphaOperation << 28) | (high << 24) | (alphaSource << 20) | ((u32)modulate << 16) |
			((srcAlphaFact & 0xfu) << 12) | ((dstAlphaFact & 0xfu) << 8) | ((srcRGBFact & 0xfu) << 4) | (dstRGBFact & 0xfu);
		return FR(tmp);
	}

	//! Pack srcFact, dstFact, Modulate and alpha source to MaterialTypeParam or BlendFactor
	/** alpha source can be an OR'ed combination of E_ALPHA_SOURCE values. */
	inline f32 pack_textureBlendFunc(const E_BLEND_FACTOR srcFact, const E_BLEND_FACTOR dstFact,
			const E_MODULATE_FUNC modulate=EMFN_MODULATE_1X, const u32 alphaSource=EAS_TEXTURE)
	{
		return pack_textureBlendFuncSeparate(srcFact, dstFact, srcFact, dstFact, modulate, alphaSource);
	}

	//! Unpack srcRGBFact, dstRGBFact, srcAlphaFact, dstAlphaFact, modulo and alphaSource factors
	inline void unpack_textureBlendFuncSeparate(E_BLEND_FACTOR &srcRGBFact, E_BLEND_FACTOR &dstRGBFact,
			E_BLEND_FACTOR &srcAlphaFact, E_BLEND_FACTOR &dstAlphaFact,
			E_MODULATE_FUNC &modulo, u32& alphaSource, const f32 param)
	{
		const u32 state = IR(param);
		alphaSource = (state & 0x00F00000) >> 20;
		modulo = E_MODULATE_FUNC( ( state & 0x000F0000 ) >> 16 );
		srcAlphaFact = E_BLEND_FACTOR ( ( ( state & 0x0000F000 ) >> 12 ) | ( ( state & 0x08000000 ) >> 23 ) );
		dstAlphaFact = E_BLEND_FACTOR ( ( ( state & 0x00000F00 ) >> 8 ) | ( ( state & 0x04000000 ) >> 22 ) );
		srcRGBFact = E_BLEND_FACTOR ( ( ( state & 0x000000F0 ) >> 4 ) | ( ( state & 0x02000000 ) >> 21 ) );
		dstRGBFact = E_BLEND_FACTOR ( ( state & 0x0000000F ) | ( ( state & 0x01000000 ) >> 20 ) );
	}

	//! Unpack srcFact, dstFact, modulo and alphaSource factors
	inline void unpack_textureBlendFunc(E_BLEND_FACTOR &srcFact, E_BLEND_FACTOR &dstFact,
			E_MODULATE_FUNC &modulo, u32& alphaSource, const f32 param)
	{
		E_BLEND_FACTOR srcAlphaFact, dstAlphaFact;
		unpack_textureBlendFuncSeparate(srcFact, dstFact, srcAlphaFact, dstAlphaFact, modulo, alphaSource, param);
	}

	//! Unpack the operation of the alpha channel, EBO_NONE for that of the color
	inline E_BLEND_OPERATION unpack_textureBlendAlphaOperation(const f32 param)
	{
		return E_BLEND_OPERATION ( IR(param) >> 28 );
	}

	//! has blend factor alphablending
	inline bool textureBlendFunc_hasAlpha ( const E_BLEND_FACTOR factor )
	{
		switch ( factor )
		{
			case EBF_SRC_ALPHA:
			case EBF_ONE_MINUS_SRC_ALPHA:
			case EBF_DST_ALPHA:
			case EBF_ONE_MINUS_DST_ALPHA:
			case EBF_SRC_ALPHA_SATURATE:
				return true;
			default:
				return false;
		}
	}


	//! These flags are used to specify the anti-aliasing and smoothing modes
	/** Techniques supported are multisampling, geometry smoothing, and alpha
	to coverage.
	Some drivers don't support a per-material setting of the anti-aliasing
	modes. In those cases, FSAA/multisampling is defined by the device mode
	chosen upon creation via irr::SIrrCreationParameters.
	*/
	enum E_ANTI_ALIASING_MODE
	{
		//! Use to turn off anti-aliasing for this material
		EAAM_OFF=0,
		//! Default anti-aliasing mode
		EAAM_SIMPLE=1,
		//! High-quality anti-aliasing, not always supported, automatically enables SIMPLE mode
		EAAM_QUALITY=3,
		//! Line smoothing
		EAAM_LINE_SMOOTH=4,
		//! point smoothing, often in software and slow, only with OpenGL
		EAAM_POINT_SMOOTH=8,
		//! All typical anti-alias and smooth modes
		EAAM_FULL_BASIC=15,
		//! Enhanced anti-aliasing for transparent materials
		/** Usually used with EMT_TRANSPARENT_ALPHA_REF and multisampling. */
		EAAM_ALPHA_TO_COVERAGE=16
	};

	//! These flags allow to define the interpretation of vertex color when lighting is enabled
	/** Without lighting being enabled the vertex color is the only value defining the fragment color.
	Once lighting is enabled, the four values for diffuse, ambient, emissive, and specular take over.
	With these flags it is possible to define which lighting factor shall be defined by the vertex color
	instead of the lighting factor which is the same for all faces of that material.
	The default is to use vertex color for the diffuse value, another pretty common value is to use
	vertex color for both diffuse and ambient factor. */
	enum E_COLOR_MATERIAL
	{
		//! Don't use vertex color for lighting
		ECM_NONE=0,
		//! Use vertex color for diffuse light, this is default
		ECM_DIFFUSE,
		//! Use vertex color for ambient light
		ECM_AMBIENT,
		//! Use vertex color for emissive light
		ECM_EMISSIVE,
		//! Use vertex color for specular light
		ECM_SPECULAR,
		//! Use vertex color for both diffuse and ambient light
		ECM_DIFFUSE_AND_AMBIENT
	};

	//! Flags for the definition of the polygon offset feature
	/** These flags define whether the offset should be into the screen, or towards the eye. */
	enum E_POLYGON_OFFSET
	{
		//! Push pixel towards the far plane, away from the eye
		/** This is typically used for rendering inner areas. */
		EPO_BACK=0,
		//! Pull pixels towards the camera.
		/** This is typically used for polygons which should appear on top
		of other elements, such as decals. */
		EPO_FRONT=1
	};

	//! Names for polygon offset direction
	const c8* const PolygonOffsetDirectionNames[] =
	{
		"Back",
		"Front",
		0
	};


	//! What happens to the stencil value of a sample
	enum E_STENCIL_OP
	{
		ESO_KEEP = 0,	//!< Unchanged
		ESO_ZERO,	//!< Set to 0
		ESO_REPLACE,	//!< Set to SStencilState::Ref
		ESO_INCR_SAT,	//!< Plus 1, stops at 255
		ESO_DECR_SAT,	//!< Minus 1, stops at 0
		ESO_INVERT,	//!< All bits inverted
		ESO_INCR,	//!< Plus 1, 255 becomes 0
		ESO_DECR	//!< Minus 1, 0 becomes 255
	};

	//! Stencil test and operations for one side of the polygons
	struct SStencilFace
	{
		//! Passes when "reference Func stored value" holds, both masked with ReadMask. E_COMPARISON_FUNC
		/** ECFN_DISABLED is ECFN_ALWAYS. */
		u8 Func = ECFN_ALWAYS;
		//! E_STENCIL_OP when the stencil test fails
		u8 FailOp = ESO_KEEP;
		//! E_STENCIL_OP when the stencil test passes and the depth test fails
		u8 DepthFailOp = ESO_KEEP;
		//! E_STENCIL_OP when both pass
		u8 PassOp = ESO_KEEP;

		bool operator==(const SStencilFace& b) const
		{
			return Func == b.Func && FailOp == b.FailOp && DepthFailOp == b.DepthFailOp && PassOp == b.PassOp;
		}
		bool operator!=(const SStencilFace& b) const { return !(*this == b); }
	};

	//! Stencil state of a material (SMaterial::Stencil, EVDF_STENCIL_STATE)
	/** Ignored on a target whose depth buffer has no stencil plane. The stencil shadows of the scene
	manager keep their own state and share the plane. */
	struct SStencilState
	{
		bool Enable = false;
		//! Reference value. Cheap to change between draws, unlike everything else here.
		u8 Ref = 0;
		u8 ReadMask = 0xff;
		//! Bits the operations may change
		u8 WriteMask = 0xff;
		//! Front faces are the ones backface culling keeps
		SStencilFace Front;
		SStencilFace Back;

		bool operator==(const SStencilState& b) const
		{
			return Enable == b.Enable && Ref == b.Ref && ReadMask == b.ReadMask && WriteMask == b.WriteMask &&
				Front == b.Front && Back == b.Back;
		}
		bool operator!=(const SStencilState& b) const { return !(*this == b); }
	};

	//! The render targets a material can blend into one by one, see SMaterial::setTargetBlend()
	const u32 MATERIAL_MAX_BLEND_TARGETS = 8;

	//! Pixels shaded together, width x height (SMaterial::ShadingRate)
	enum E_SHADING_RATE
	{
		ESR_1X1 = 0,
		ESR_1X2,
		ESR_2X1,
		ESR_2X2,
		ESR_2X4,
		ESR_4X2,
		ESR_4X4
	};

	//! What a texel of SRenderPassDesc::ShadingRateImage holds for a rate: log2(width) * 4 + log2(height)
	inline u8 getShadingRateTexel(E_SHADING_RATE rate)
	{
		static const u8 texels[ESR_4X4 + 1] = { 0, 1, 4, 5, 6, 9, 10 };
		return texels[rate];
	}

	//! Maximum number of texture an SMaterial can have.
	const u32 MATERIAL_MAX_TEXTURES = _IRR_MATERIAL_MAX_TEXTURES_;

	//! Struct for holding parameters for a material renderer
	class SMaterial
	{
	public:
		//! Default constructor. Creates a solid, lit material with white colors
		SMaterial()
		: MaterialType(EMT_SOLID), AmbientColor(255,255,255,255), DiffuseColor(255,255,255,255),
			EmissiveColor(0,0,0,0), SpecularColor(255,255,255,255),
			Shininess(0.0f), MaterialTypeParam(0.0f), MaterialTypeParam2(0.0f), EntityId(-1), Thickness(1.0f),
			ZBuffer(ECFN_GREATER), AntiAliasing(EAAM_SIMPLE), ColorMask(ECP_ALL),
			ColorMaterial(ECM_DIFFUSE), BlendOperation(EBO_NONE), BlendFactor(0.0f), TargetBlendOperation(0), TargetColorMask(~0u),
			PolygonOffsetFactor(0), PolygonOffsetDirection(EPO_FRONT),
			Wireframe(false), PointCloud(false), GouraudShading(true),
			Lighting(true), ZWriteEnable(true), BackfaceCulling(true), FrontfaceCulling(false),
			FogEnable(false), NormalizeNormals(false), UseMipMaps(true),
			LogicOp(ELO_NONE), ConservativeRaster(false), SampleMask(0xffffffffu),
			PolygonOffsetDepthBias(0.f), PolygonOffsetSlopeScale(0.f), PolygonOffsetClamp(0.f),
			DepthBoundsMin(0.f), DepthBoundsMax(1.f), DepthClamp(false), ShadingRate(ESR_1X1)
		{
			for (u32 i=0; i<MATERIAL_MAX_BLEND_TARGETS-1; ++i)
				TargetBlendFactor[i] = 0;
		}

		//! Copy constructor
		/** \param other Material to copy from. */
		SMaterial(const SMaterial& other)
		{
			// These pointers are checked during assignment
			for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
				TextureLayer[i].TextureMatrix = 0;
			*this = other;
		}

		//! Assignment operator
		/** \param other Material to copy from. */
		SMaterial& operator=(const SMaterial& other)
		{
			// Check for self-assignment!
			if (this == &other)
				return *this;

			MaterialType = other.MaterialType;

			AmbientColor = other.AmbientColor;
			DiffuseColor = other.DiffuseColor;
			EmissiveColor = other.EmissiveColor;
			SpecularColor = other.SpecularColor;
			Shininess = other.Shininess;
			MaterialTypeParam = other.MaterialTypeParam;
			MaterialTypeParam2 = other.MaterialTypeParam2;
			EntityId = other.EntityId;
			Thickness = other.Thickness;
			for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
			{
				TextureLayer[i] = other.TextureLayer[i];
			}

			Wireframe = other.Wireframe;
			PointCloud = other.PointCloud;
			GouraudShading = other.GouraudShading;
			Lighting = other.Lighting;
			ZWriteEnable = other.ZWriteEnable;
			BackfaceCulling = other.BackfaceCulling;
			FrontfaceCulling = other.FrontfaceCulling;
			FogEnable = other.FogEnable;
			NormalizeNormals = other.NormalizeNormals;
			ZBuffer = other.ZBuffer;
			AntiAliasing = other.AntiAliasing;
			ColorMask = other.ColorMask;
			ColorMaterial = other.ColorMaterial;
			BlendOperation = other.BlendOperation;
			BlendFactor = other.BlendFactor;
			PolygonOffsetFactor = other.PolygonOffsetFactor;
			PolygonOffsetDirection = other.PolygonOffsetDirection;
			UseMipMaps = other.UseMipMaps;
			LogicOp = other.LogicOp;
			ConservativeRaster = other.ConservativeRaster;
			SampleMask = other.SampleMask;
			Stencil = other.Stencil;
			BlendConstant = other.BlendConstant;
			TargetBlendOperation = other.TargetBlendOperation;
			TargetColorMask = other.TargetColorMask;
			for (u32 i=0; i<MATERIAL_MAX_BLEND_TARGETS-1; ++i)
				TargetBlendFactor[i] = other.TargetBlendFactor[i];
			PolygonOffsetDepthBias = other.PolygonOffsetDepthBias;
			PolygonOffsetSlopeScale = other.PolygonOffsetSlopeScale;
			PolygonOffsetClamp = other.PolygonOffsetClamp;
			DepthBoundsMin = other.DepthBoundsMin;
			DepthBoundsMax = other.DepthBoundsMax;
			DepthClamp = other.DepthClamp;
			ShadingRate = other.ShadingRate;
			Constants = other.Constants;

			return *this;
		}

		//! Texture layer array.
		SMaterialLayer TextureLayer[MATERIAL_MAX_TEXTURES];

		//! Type of the material. Specifies how everything is blended together
		E_MATERIAL_TYPE MaterialType;

		//! How much ambient light (a global light) is reflected by this material.
		/** The default is full white, meaning objects are completely
		globally illuminated. Reduce this if you want to see diffuse
		or specular light effects. */
		SColor AmbientColor;

		//! How much diffuse light coming from a light source is reflected by this material.
		/** The default is full white. */
		SColor DiffuseColor;

		//! Light emitted by this material. Default is to emit no light.
		SColor EmissiveColor;

		//! How much specular light (highlights from a light) is reflected.
		/** The default is to reflect white specular light. See
		SMaterial::Shininess on how to enable specular lights. */
		SColor SpecularColor;

		//! Value affecting the size of specular highlights.
		/** A value of 20 is common. If set to 0, no specular
		highlights are being used. To activate, simply set the
		shininess of a material to a value in the range [0.5;128]:
		\code
		sceneNode->getMaterial(0).Shininess = 20.0f;
		\endcode

		You can change the color of the highlights using
		\code
		sceneNode->getMaterial(0).SpecularColor.set(255,255,255,255);
		\endcode

		The specular color of the dynamic lights
		(SLight::SpecularColor) will influence the the highlight color
		too, but they are set to a useful value by default when
		creating the light scene node. Here is a simple example on how
		to use specular highlights:
		\code
		// load and display mesh
		scene::IAnimatedMeshSceneNode* node = smgr->addAnimatedMeshSceneNode(
		smgr->getMesh("data/faerie.md2"));
		node->setMaterialTexture(0, driver->getTexture("data/Faerie2.pcx")); // set diffuse texture
		node->setMaterialFlag(video::EMF_LIGHTING, true); // enable dynamic lighting
		node->getMaterial(0).Shininess = 20.0f; // set size of specular highlights

		// add white light
		scene::ILightSceneNode* light = smgr->addLightSceneNode(0,
			core::vector3df(5,5,5), video::SColorf(1.0f, 1.0f, 1.0f));
		\endcode */
		f32 Shininess;

		//! Free parameter, dependent on the material type.
		/** Mostly ignored, used for example in EMT_PARALLAX_MAP_SOLID
		and EMT_TRANSPARENT_ALPHA_CHANNEL. */
		f32 MaterialTypeParam;

		//! Second free parameter, dependent on the material type.
		/** Mostly ignored. */
		f32 MaterialTypeParam2;

		//! Entity id handed to shader callbacks; 64-bit so it survives ids a float cannot hold. -1 = none.
		s64 EntityId;

		//! Thickness of non-3dimensional elements such as lines and points.
		f32 Thickness;

		//! Is the ZBuffer enabled? Default: ECFN_LESSEQUAL
		/** If you want to disable depth test for this material
		just set this parameter to ECFN_DISABLED.
		Values are from E_COMPARISON_FUNC. */
		u8 ZBuffer;

		//! Sets the antialiasing mode
		/** Values are chosen from E_ANTI_ALIASING_MODE. Default is
		EAAM_SIMPLE|EAAM_LINE_SMOOTH, i.e. simple multi-sample
		anti-aliasing and lime smoothing is enabled. */
		u8 AntiAliasing;

		//! Defines the enabled color planes
		/** Values are defined as or'ed values of the E_COLOR_PLANE enum.
		Only enabled color planes will be rendered to the current render
		target. Typical use is to disable all colors when rendering only to
		depth or stencil buffer, or using Red and Green for Stereo rendering. */
		u8 ColorMask:4;

		//! Defines the interpretation of vertex color in the lighting equation
		/** Values should be chosen from E_COLOR_MATERIAL.
		When lighting is enabled, vertex color can be used instead of the
		material values for light modulation. This allows to easily change e.g. the
		diffuse light behavior of each face. The default, ECM_DIFFUSE, will result in
		a very similar rendering as with lighting turned off, just with light shading. */
		u8 ColorMaterial:3;

		//! Store the blend operation of choice
		/** Values to be chosen from E_BLEND_OPERATION. */
		E_BLEND_OPERATION BlendOperation:4;

		//! Store the blend factors
		/** textureBlendFunc/textureBlendFuncSeparate functions should be used to write
		properly blending factors to this parameter. If you use EMT_ONETEXTURE_BLEND
		type for this material, this field should be equal to MaterialTypeParam.
		With 0 the material type keeps its own blending. This and BlendOperation are for
		render target 0 and all others without a setting of their own, see setTargetBlend(). */
		f32 BlendFactor;

		//! Factor specifying how far the polygon offset should be made
		/** Specifying 0 disables the polygon offset. The direction is specified spearately.
		The factor can be from 0 to 7.*/
		u8 PolygonOffsetFactor:3;

		//! Flag defining the direction the polygon offset is applied to.
		/** Can be to front or to back, specififed by values from E_POLYGON_OFFSET. */
		E_POLYGON_OFFSET PolygonOffsetDirection:1;

		//! Draw as wireframe or filled triangles? Default: false
		/** The user can access a material flag using
		\code material.Wireframe=true \endcode
		or \code material.setFlag(EMF_WIREFRAME, true); \endcode */
		bool Wireframe:1;

		//! Draw as point cloud or filled triangles? Default: false
		bool PointCloud:1;

		//! Flat or Gouraud shading? Default: true
		bool GouraudShading:1;

		//! Will this material be lighted? Default: true
		bool Lighting:1;

		//! Is the zbuffer writeable or is it read-only. Default: true.
		/** This flag is forced to false if the MaterialType is a
		transparent type and the scene parameter
		ALLOW_ZWRITE_ON_TRANSPARENT is not set. If you set this parameter
		to true, make sure that ZBuffer value is other than ECFN_DISABLED */
		bool ZWriteEnable:1;

		//! Is backface culling enabled? Default: true
		bool BackfaceCulling:1;

		//! Is frontface culling enabled? Default: false
		bool FrontfaceCulling:1;

		//! Is fog enabled? Default: false
		bool FogEnable:1;

		//! Should normals be normalized?
		/** Always use this if the mesh lit and scaled. Default: false */
		bool NormalizeNormals:1;

		//! Shall mipmaps be used if available
		/** Sometimes, disabling mipmap usage can be useful. Default: true */
		bool UseMipMaps:1;

		//! Rasterize every pixel a primitive touches, not only those whose centre it covers.
		/** Needs EVDF_CONSERVATIVE_RASTERIZATION, ignored (warned once) elsewhere. Default: false */
		bool ConservativeRaster:1;

		//! Logic operation in place of blending, values from E_LOGIC_OP. Default: ELO_NONE
		/** Applies to every bound render target (the APIs allow one per pipeline) and needs an
		integer or UNORM target and EVDF_LOGIC_OP; ignored (warned once) elsewhere. */
		u8 LogicOp:5;

		//! Coverage mask applied after alpha to coverage; bit n enables sample n. Default: all ones
		/** No effect on a single-sample target unless bit 0 is clear, which discards everything. */
		u32 SampleMask;

		//! Stencil test and operations. Default: off
		SStencilState Stencil;

		//! The color EBF_CONSTANT stands for, in the channels the pixel shader writes. Cheap to change between draws.
		/** One for all render targets, the APIs have no more. */
		SColorf BlendConstant;

		//! Blending of the render targets 1 to 7, 4 bits each from bit 4 on. Use setTargetBlend().
		u32 TargetBlendOperation;

		//! BlendFactor of the render targets 1 to 7, as bits. Use setTargetBlend().
		u32 TargetBlendFactor[MATERIAL_MAX_BLEND_TARGETS - 1];

		//! E_COLOR_PLANE bits of the render targets 0 to 7, 4 each. Use setTargetColorMask().
		u32 TargetColorMask;

		//! Blend one of several render targets in its own way
		/** Materials drawn into the same targets can each blend differently. A target not set here blends like
		target 0, or by its IRenderTarget entry after IVideoDriver::setPerTargetBlend(). To write a target without
		blending while others blend, use EBO_ADD with EBF_ONE and EBF_ZERO. The factors of a second pixel shader
		output (EBF_SRC1_*) are for target 0 alone. EVDF_MRT_BLEND; D3D11, D3D12 and Vulkan.
		\param target 0 to 7; 0 is the same as setting BlendOperation and BlendFactor
		\param operation A value from E_BLEND_OPERATION, EBO_NONE to take the setting back
		\param factor From pack_textureBlendFunc() or pack_textureBlendFuncSeparate(). 0 counts as not set. */
		void setTargetBlend(u32 target, E_BLEND_OPERATION operation, f32 factor)
		{
			if (!target)
			{
				BlendOperation = operation;
				BlendFactor = factor;
			}
			else if (target < MATERIAL_MAX_BLEND_TARGETS)
			{
				TargetBlendOperation = (TargetBlendOperation & ~(0xfu << (4 * target))) | ((operation & 0xfu) << (4 * target));
				TargetBlendFactor[target - 1] = IR(factor);
			}
		}

		//! The operation setTargetBlend() has set, EBO_NONE for none
		E_BLEND_OPERATION getTargetBlendOperation(u32 target) const
		{
			if (target >= MATERIAL_MAX_BLEND_TARGETS)
				return EBO_NONE;
			return E_BLEND_OPERATION((target ? TargetBlendOperation >> (4 * target) : (u32)BlendOperation) & 0xf);
		}

		//! The packed factors setTargetBlend() has set
		f32 getTargetBlendFactor(u32 target) const
		{
			if (target >= MATERIAL_MAX_BLEND_TARGETS)
				return 0.f;
			return target ? FR(TargetBlendFactor[target - 1]) : BlendFactor;
		}

		//! Whether the material itself says how to blend into a target, with an operation and factors
		bool hasTargetBlend(u32 target) const
		{
			return getTargetBlendOperation(target) != EBO_NONE && IR(getTargetBlendFactor(target)) != 0;
		}

		//! Choose the channels written to one of several render targets
		/** On top of ColorMask, which counts for all targets: a channel is written when both have it, and the mask of
		the render pass too. Without independent blending a Vulkan device takes the mask of target 0 for all. D3D11 and
		D3D12 ignore LogicOp when the masks of the bound targets differ. EVDF_MRT_COLOR_MASK; D3D11, D3D12 and Vulkan.
		\param target 0 to 7
		\param mask E_COLOR_PLANE bits, ECP_ALL to take the setting back */
		void setTargetColorMask(u32 target, u32 mask)
		{
			if (target < MATERIAL_MAX_BLEND_TARGETS)
				TargetColorMask = (TargetColorMask & ~(0xfu << (4 * target))) | ((mask & 0xfu) << (4 * target));
		}

		//! The channels setTargetColorMask() leaves, ECP_ALL without a setting
		E_COLOR_PLANE getTargetColorMask(u32 target) const
		{
			return target < MATERIAL_MAX_BLEND_TARGETS ? E_COLOR_PLANE((TargetColorMask >> (4 * target)) & 0xf) : ECP_ALL;
		}

		//! Constant depth offset, in the smallest steps of the depth buffer: positive is away from the viewer
		/** With this or PolygonOffsetSlopeScale set, PolygonOffsetFactor and PolygonOffsetDirection are ignored.
		The sign means the same for normal and reversed depth, which the driver tells apart by ZBuffer: ECFN_LESS and
		ECFN_LESSEQUAL are normal, everything else counts as reversed, the engine's default. D3D rounds the value to
		an integer. EVDF_POLYGON_OFFSET; D3D11, D3D12 and Vulkan. */
		f32 PolygonOffsetDepthBias;

		//! Depth offset per unit of depth slope: positive is away from the viewer
		f32 PolygonOffsetSlopeScale;

		//! Limit of the whole offset as a depth, 0 for none
		/** Positive limits an offset away from the viewer, negative one towards the viewer. */
		f32 PolygonOffsetClamp;

		//! Draw only where the depth already stored is in this range, limits included. Default: 0 to 1, off
		/** Compared is the depth in the buffer, not that of the pixel drawn, whatever ZBuffer says, also ECFN_DISABLED.
		With the engine's projections depth is reversed: 0 is the far plane and a cleared buffer, 1 the near plane. The
		limits are clamped to 0..1. A draw with DepthBoundsMin above DepthBoundsMax is skipped. Without a depth buffer the
		test passes everywhere. Needs EVDF_DEPTH_BOUNDS, ignored with a warning elsewhere. */
		f32 DepthBoundsMin;
		f32 DepthBoundsMax;

		//! Clamp the depth to that of the viewport instead of clipping at the near and far plane. Default: false
		/** Needs EVDF_DEPTH_CLAMP, ignored elsewhere. */
		bool DepthClamp;

		//! Pixels shaded together, values from E_SHADING_RATE. Default: ESR_1X1
		/** The pixel shader runs once for that many pixels; coverage and depth stay per pixel. Of a rate the
		device lacks, the largest allowed one that is neither wider nor taller is used. Bit n of
		IVideoDriver::getDriverAttributes() "ShadingRates" says that E_SHADING_RATE n is allowed. Fewer pixels may be
		shaded together, down to one, on a multisampled target and with a shader that writes depth or runs per
		sample. Needs EVDF_VARIABLE_RATE_SHADING, ignored with a warning elsewhere. For a rate per part of the target,
		see SRenderPassDesc::ShadingRateImage. */
		u8 ShadingRate;

		//! The shader constants of this material, with the constant buffers that hold them on the device. Default: none
		/** Each object can so have constants of its own with one material type, and set them on any thread, before it is
		drawn or dispatched:
		\code
		material.MaterialType = (video::E_MATERIAL_TYPE)type; // of addHighLevelShaderMaterial()
		driver->createMaterialConstants(material);
		material.Constants.set("tint", &tint.r, 4, video::EST_PIXEL_SHADER);
		\endcode
		Copies of a material have values of their own. A draw writes the values that have changed and binds the other buffers
		as they are. Where the type has an IShaderConstantSetCallBack, it sets the constants of the material that is
		drawn, over the values that are there; a material without constants then gets them from its first draw.
		The driver takes the values when it draws, not in setMaterial().
		Needs a new createMaterialConstants() after a change of MaterialType. Not written by
		IVideoDriver::createAttributesFromMaterial(). Direct3D 11, Direct3D 12 and Vulkan. */
		SMaterialConstants Constants;

		//! Gets the texture transformation matrix for level i
		/** \param i The desired level. Must not be larger than MATERIAL_MAX_TEXTURES.
		\return Texture matrix for texture level i. */
		core::matrix4& getTextureMatrix(u32 i)
		{
			return TextureLayer[i].getTextureMatrix();
		}

		//! Gets the immutable texture transformation matrix for level i
		/** \param i The desired level.
		\return Texture matrix for texture level i, or identity matrix for levels larger than MATERIAL_MAX_TEXTURES. */
		const core::matrix4& getTextureMatrix(u32 i) const
		{
			if (i<MATERIAL_MAX_TEXTURES)
				return TextureLayer[i].getTextureMatrix();
			else
				return core::IdentityMatrix;
		}

		//! Sets the i-th texture transformation matrix
		/** \param i The desired level.
		\param mat Texture matrix for texture level i. */
		void setTextureMatrix(u32 i, const core::matrix4& mat)
		{
			if (i>=MATERIAL_MAX_TEXTURES)
				return;
			TextureLayer[i].setTextureMatrix(mat);
		}

		//! Gets the i-th texture
		/** \param i The desired level.
		\return Texture for texture level i, if defined, else 0. */
		ITexture* getTexture(u32 i) const
		{
			return i < MATERIAL_MAX_TEXTURES ? TextureLayer[i].Texture : 0;
		}

		//! Sets the i-th texture
		/** If i>=MATERIAL_MAX_TEXTURES this setting will be ignored.
		\param i The desired level.
		\param tex Texture for texture level i. */
		void setTexture(u32 i, ITexture* tex)
		{
			if (i>=MATERIAL_MAX_TEXTURES)
				return;
			TextureLayer[i].Texture = tex;
		}

		//! Sets the Material flag to the given value
		/** \param flag The flag to be set.
		\param value The new value for the flag. */
		void setFlag(E_MATERIAL_FLAG flag, bool value)
		{
			switch (flag)
			{
				case EMF_WIREFRAME:
					Wireframe = value; break;
				case EMF_POINTCLOUD:
					PointCloud = value; break;
				case EMF_GOURAUD_SHADING:
					GouraudShading = value; break;
				case EMF_LIGHTING:
					Lighting = value; break;
				case EMF_ZBUFFER:
					ZBuffer = value; break;
				case EMF_ZWRITE_ENABLE:
					ZWriteEnable = value; break;
				case EMF_BACK_FACE_CULLING:
					BackfaceCulling = value; break;
				case EMF_FRONT_FACE_CULLING:
					FrontfaceCulling = value; break;
				case EMF_BILINEAR_FILTER:
				{
					for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
						TextureLayer[i].BilinearFilter = value;
				}
				break;
				case EMF_TRILINEAR_FILTER:
				{
					for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
						TextureLayer[i].TrilinearFilter = value;
				}
				break;
				case EMF_ANISOTROPIC_FILTER:
				{
					if (value)
						for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
							TextureLayer[i].AnisotropicFilter = 0x10;
					else
						for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
							TextureLayer[i].AnisotropicFilter = 0;
				}
				break;
				case EMF_FOG_ENABLE:
					FogEnable = value; break;
				case EMF_NORMALIZE_NORMALS:
					NormalizeNormals = value; break;
				case EMF_TEXTURE_WRAP:
				{
					for (u32 i=0; i<MATERIAL_MAX_TEXTURES; ++i)
					{
						TextureLayer[i].TextureWrapU = (E_TEXTURE_CLAMP)value;
						TextureLayer[i].TextureWrapV = (E_TEXTURE_CLAMP)value;
						TextureLayer[i].TextureWrapW = (E_TEXTURE_CLAMP)value;
					}
				}
				break;
				case EMF_ANTI_ALIASING:
					AntiAliasing = value?EAAM_SIMPLE:EAAM_OFF; break;
				case EMF_COLOR_MASK:
					ColorMask = value?ECP_ALL:ECP_NONE;
					if (value)
						TargetColorMask = ~0u;
					break;
				case EMF_COLOR_MATERIAL:
					ColorMaterial = value?ECM_DIFFUSE:ECM_NONE; break;
				case EMF_USE_MIP_MAPS:
					UseMipMaps = value; break;
				case EMF_BLEND_OPERATION:
					BlendOperation = value?EBO_ADD:EBO_NONE;
					if (!value)
						TargetBlendOperation = 0;
					break;
				case EMF_BLEND_FACTOR:
					break;
				case EMF_POLYGON_OFFSET:
					PolygonOffsetFactor = value?1:0;
					PolygonOffsetDirection = EPO_BACK;
					if (!value)
						PolygonOffsetDepthBias = PolygonOffsetSlopeScale = PolygonOffsetClamp = 0.f;
					break;
				case EMF_CONSERVATIVE_RASTER:
					ConservativeRaster = value; break;
				case EMF_STENCIL:
					Stencil.Enable = value; break;
				case EMF_DEPTH_CLAMP:
					DepthClamp = value; break;
				default:
					break;
			}
		}

		//! Gets the Material flag
		/** \param flag The flag to query.
		\return The current value of the flag. */
		bool getFlag(E_MATERIAL_FLAG flag) const
		{
			switch (flag)
			{
				case EMF_WIREFRAME:
					return Wireframe;
				case EMF_POINTCLOUD:
					return PointCloud;
				case EMF_GOURAUD_SHADING:
					return GouraudShading;
				case EMF_LIGHTING:
					return Lighting;
				case EMF_ZBUFFER:
					return ZBuffer!=ECFN_DISABLED;
				case EMF_ZWRITE_ENABLE:
					return ZWriteEnable;
				case EMF_BACK_FACE_CULLING:
					return BackfaceCulling;
				case EMF_FRONT_FACE_CULLING:
					return FrontfaceCulling;
				case EMF_BILINEAR_FILTER:
					return TextureLayer[0].BilinearFilter;
				case EMF_TRILINEAR_FILTER:
					return TextureLayer[0].TrilinearFilter;
				case EMF_ANISOTROPIC_FILTER:
					return TextureLayer[0].AnisotropicFilter!=0;
				case EMF_FOG_ENABLE:
					return FogEnable;
				case EMF_NORMALIZE_NORMALS:
					return NormalizeNormals;
				case EMF_TEXTURE_WRAP:
					return !(TextureLayer[0].TextureWrapU ||
							TextureLayer[0].TextureWrapV ||
							TextureLayer[0].TextureWrapW ||
							TextureLayer[1].TextureWrapU ||
							TextureLayer[1].TextureWrapV ||
							TextureLayer[1].TextureWrapW ||
							TextureLayer[2].TextureWrapU ||
							TextureLayer[2].TextureWrapV ||
							TextureLayer[2].TextureWrapW ||
							TextureLayer[3].TextureWrapU ||
							TextureLayer[3].TextureWrapV ||
							TextureLayer[3].TextureWrapW);
				case EMF_ANTI_ALIASING:
					return (AntiAliasing==1);
				case EMF_COLOR_MASK:
					return (ColorMask!=ECP_NONE);
				case EMF_COLOR_MATERIAL:
					return (ColorMaterial != ECM_NONE);
				case EMF_USE_MIP_MAPS:
					return UseMipMaps;
				case EMF_BLEND_OPERATION:
					return BlendOperation != EBO_NONE;
				case EMF_BLEND_FACTOR:
					return BlendFactor != 0.f;
				case EMF_POLYGON_OFFSET:
					return PolygonOffsetFactor != 0 || PolygonOffsetDepthBias != 0.f || PolygonOffsetSlopeScale != 0.f;
				case EMF_CONSERVATIVE_RASTER:
					return ConservativeRaster;
				case EMF_STENCIL:
					return Stencil.Enable;
				case EMF_DEPTH_CLAMP:
					return DepthClamp;
			}

			return false;
		}

		//! Inequality operator
		/** \param b Material to compare to.
		\return True if the materials differ, else false. */
		inline bool operator!=(const SMaterial& b) const
		{
			bool different =
				MaterialType != b.MaterialType ||
				AmbientColor != b.AmbientColor ||
				DiffuseColor != b.DiffuseColor ||
				EmissiveColor != b.EmissiveColor ||
				SpecularColor != b.SpecularColor ||
				Shininess != b.Shininess ||
				MaterialTypeParam != b.MaterialTypeParam ||
				MaterialTypeParam2 != b.MaterialTypeParam2 ||
				EntityId != b.EntityId ||
				Thickness != b.Thickness ||
				Wireframe != b.Wireframe ||
				PointCloud != b.PointCloud ||
				GouraudShading != b.GouraudShading ||
				Lighting != b.Lighting ||
				ZBuffer != b.ZBuffer ||
				ZWriteEnable != b.ZWriteEnable ||
				BackfaceCulling != b.BackfaceCulling ||
				FrontfaceCulling != b.FrontfaceCulling ||
				FogEnable != b.FogEnable ||
				NormalizeNormals != b.NormalizeNormals ||
				AntiAliasing != b.AntiAliasing ||
				ColorMask != b.ColorMask ||
				ColorMaterial != b.ColorMaterial ||
				BlendOperation != b.BlendOperation ||
				IR(BlendFactor) != IR(b.BlendFactor) || // bits, packed values are denormal numbers
				PolygonOffsetFactor != b.PolygonOffsetFactor ||
				PolygonOffsetDirection != b.PolygonOffsetDirection ||
				UseMipMaps != b.UseMipMaps ||
				LogicOp != b.LogicOp ||
				ConservativeRaster != b.ConservativeRaster ||
				SampleMask != b.SampleMask ||
				Stencil != b.Stencil ||
				TargetBlendOperation != b.TargetBlendOperation ||
				TargetColorMask != b.TargetColorMask ||
				!(BlendConstant == b.BlendConstant) ||
				PolygonOffsetDepthBias != b.PolygonOffsetDepthBias ||
				PolygonOffsetSlopeScale != b.PolygonOffsetSlopeScale ||
				PolygonOffsetClamp != b.PolygonOffsetClamp ||
				DepthBoundsMin != b.DepthBoundsMin ||
				DepthBoundsMax != b.DepthBoundsMax ||
				DepthClamp != b.DepthClamp ||
				ShadingRate != b.ShadingRate;
			if (TargetBlendOperation)
				for (u32 i=0; i<MATERIAL_MAX_BLEND_TARGETS-1; ++i)
					different |= TargetBlendFactor[i] != b.TargetBlendFactor[i];
			for (u32 i=0; (i<MATERIAL_MAX_TEXTURES) && !different; ++i)
			{
				different |= (TextureLayer[i] != b.TextureLayer[i]);
			}
			return different || Constants != b.Constants;
		}

		//! Equality operator
		/** \param b Material to compare to.
		\return True if the materials are equal, else false. */
		inline bool operator==(const SMaterial& b) const
		{ return !(b!=*this); }

		bool isTransparent() const
		{
			bool status = false;

			if (hasTargetBlend(0))
			{
				E_BLEND_FACTOR srcRGBFact = EBF_ZERO;
				E_BLEND_FACTOR dstRGBFact = EBF_ZERO;
				E_BLEND_FACTOR srcAlphaFact = EBF_ZERO;
				E_BLEND_FACTOR dstAlphaFact = EBF_ZERO;
				E_MODULATE_FUNC modulo = EMFN_MODULATE_1X;
				u32 alphaSource = 0;

				unpack_textureBlendFuncSeparate(srcRGBFact, dstRGBFact, srcAlphaFact, dstAlphaFact, modulo, alphaSource, BlendFactor);

				if (textureBlendFunc_hasAlpha(srcRGBFact) || textureBlendFunc_hasAlpha(dstRGBFact) ||
					textureBlendFunc_hasAlpha(srcAlphaFact) || textureBlendFunc_hasAlpha(dstAlphaFact) ||
					srcRGBFact >= EBF_CONSTANT || dstRGBFact >= EBF_CONSTANT)
				{
					status = true;
				} 
			}

			return status;
		}
	};

	//! global const identity Material
	IRRLICHT_API extern SMaterial IdentityMaterial;

} // end namespace video
} // end namespace irr

#endif
