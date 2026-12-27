// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_FIXED_FUNCTION_H_INCLUDED__
#define __C_FIXED_FUNCTION_H_INCLUDED__

#include "EMaterialTypes.h"
#include "IVideoDriver.h"
#include "SLight.h"
#include "SMaterial.h"

namespace irr
{
	namespace video
	{
		// The fixed-function pipeline of Direct3D 9, as shaders for the drivers that have none: Direct3D 11, 12 and Vulkan.
		// One set of shaders draws all the built-in materials. What a material does with its textures and its color is
		// numbers in the constants below, which the functions here fill in for all three drivers.
		//
		// Vertex shaders: VSMain, VSMain2TCoords and VSMainTangents, by the vertex type.
		// Pixel shaders: PSMain, and PSMainTangents for the normal and parallax maps.
		//
		// The HLSL is in CFixedFunction.cpp, the same in GLSL in vulkan/shaders. A change goes into both.
		//
		// Not as in Direct3D 9:
		// - normals are always normalized, whatever SMaterial::NormalizeNormals says,
		// - setFog() takes a range fog with a pixel fog as well,
		// - the alpha of EMT_TRANSPARENT_ALPHA_CHANNEL is that of the texture and that of the vertex, not only the first,
		// - normal and parallax maps have all the lights, not two, and are unlit without SMaterial::Lighting.

		//! PerObject: vertex shader
		struct SFixedFunctionObject
		{
			f32 World[16];			//!< transposed, like all the matrices
			f32 Texture[4][4];		//!< u and v of the first layer, then of the second: each times (u, v, 1, 0)
			s32 Coordinates[2];		//!< of each layer, EFFC_
			s32 RangeFog;
			s32 Pad;
		};

		//! PerFrame: vertex shader, pixel shader for the maps
		struct SFixedFunctionFrame
		{
			f32 View[16];
			f32 Proj[16];
			f32 CameraPosWorld[4];
		};

		//! ClipPlanesCB: pixel shader
		struct SFixedFunctionClip
		{
			f32 Planes[3][4];		//!< 0, 0, 0, 1 for one that is off
		};

		struct SFixedFunctionLight
		{
			f32 Position[4];		//!< w: E_LIGHT_TYPE
			f32 Direction[4];		//!< w: falloff of a spot
			f32 Diffuse[4];
			f32 Specular[4];
			f32 Ambient[4];
			f32 Attenuation[4];		//!< constant, linear, quadratic, range
			f32 Cone[4];			//!< cosines of the inner and the outer angle of a spot
		};

		//! LightingCB: vertex shader, pixel shader for the maps
		struct SFixedFunctionLighting
		{
			static const u32 MaxLights = 8;

			f32 Ambient[4];
			f32 Diffuse[4];
			f32 Specular[4];
			f32 Emissive[4];
			f32 GlobalAmbient[4];
			s32 LightCount;
			s32 EnableLighting;
			s32 ColorMaterial;		//!< E_COLOR_MATERIAL
			f32 Shininess;
			SFixedFunctionLight Lights[MaxLights];
		};

		//! FogCB: pixel shader. The fog, and how a pixel gets its color.
		struct SFixedFunctionPixel
		{
			f32 FogColor[4];
			s32 FogMode;			//!< EFFF_
			f32 FogStart;
			f32 FogEnd;
			f32 FogDensity;
			s32 Operation;			//!< EFFO_
			f32 Scale;				//!< of the textures, once combined
			s32 UseDiffuse;			//!< Whether the first texture is multiplied with the color.
			s32 Alpha;				//!< EFFA_
			f32 AlphaRef;			//!< The least alpha of the first texture that is drawn.
			f32 ParallaxScale;		//!< 0 for a normal map
			f32 Pad[2];
		};

		enum E_FIXED_FUNCTION_COORDINATES { EFFC_FIRST, EFFC_SECOND, EFFC_NORMAL, EFFC_REFLECTION };
		enum E_FIXED_FUNCTION_FOG { EFFF_NONE, EFFF_LINEAR, EFFF_EXP, EFFF_EXP2 };
		//! What the second texture does to the first
		enum E_FIXED_FUNCTION_OPERATION { EFFO_NONE, EFFO_MODULATE, EFFO_ADD, EFFO_ADD_SIGNED, EFFO_BLEND_DIFFUSE_ALPHA };
		enum E_FIXED_FUNCTION_ALPHA { EFFA_BOTH, EFFA_TEXTURE, EFFA_VERTEX };

		//! \param registerSpaces Direct3D 12: the constants are in space4, which leaves space0 to 3 to the application.
		const c8* getFixedFunctionHLSL(bool registerSpaces);

		//! Whether a material type is one of the normal and parallax maps, drawn with the tangents shaders.
		inline bool isFixedFunctionMap(E_MATERIAL_TYPE type)
		{
			return type >= EMT_NORMAL_MAP_SOLID && type <= EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA;
		}

		//! \param material Null for the plain EMT_SOLID
		void fillFixedFunction(SFixedFunctionObject& out, const core::matrix4& world, const SMaterial* material, bool rangeFog);
		void fillFixedFunction(SFixedFunctionFrame& out, const core::matrix4& view, const core::matrix4& projection);
		void fillFixedFunction(SFixedFunctionClip& out, const core::plane3df* planes, const bool* enabled);
		//! \param driver Whose lights
		void fillFixedFunction(SFixedFunctionLighting& out, const SMaterial& material, const IVideoDriver& driver,
			const SColorf& ambientLight);
		void fillFixedFunction(SFixedFunctionPixel& out, const SMaterial& material, SColor fogColor, E_FOG_TYPE fogType,
			f32 fogStart, f32 fogEnd, f32 fogDensity);
	}
}

#endif
