// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CFixedFunction.h"
#include <string>
#include <string.h>

namespace irr
{
	namespace video
	{
		namespace
		{
			const c8 FixedFunctionHLSL[] = R"(
cbuffer PerObject : DRIVER_REGISTER(b0)
{
	float4x4 World;
	float4 TextureRows[4];
	int2 Coordinates;
	int RangeFog;
	int ObjectPad;
};

cbuffer PerFrame : DRIVER_REGISTER(b1)
{
	float4x4 View;
	float4x4 Proj;
	float4 CameraPosWorld;
};

cbuffer ClipPlanesCB : DRIVER_REGISTER(b2)
{
	float4 ClipPlanes[3];
};

#define MAX_LIGHTS 8

struct SLight
{
	float4 Position;
	float4 Direction;
	float4 Diffuse;
	float4 Specular;
	float4 Ambient;
	float4 Attenuation;
	float4 Cone;
};

cbuffer LightingCB : DRIVER_REGISTER(b3)
{
	float4 MaterialAmbient;
	float4 MaterialDiffuse;
	float4 MaterialSpecular;
	float4 MaterialEmissive;
	float4 GlobalAmbient;
	int LightCount;
	int EnableLighting;
	int ColorMaterial;
	float Shininess;
	SLight Lights[MAX_LIGHTS];
};

cbuffer FogCB : DRIVER_REGISTER(b4)
{
	float4 FogColor;
	int FogMode;
	float FogStart;
	float FogEnd;
	float FogDensity;
	int Operation;
	float Scale;
	int UseDiffuse;
	int AlphaSource;
	float AlphaRef;
	float ParallaxScale;
	float2 PixelPad;
};

Texture2D BaseTexture : register(t0);
SamplerState BaseSampler : register(s0);
Texture2D Layer1Texture : register(t1);
SamplerState Layer1Sampler : register(s1);

// By the inverse transpose of the world matrix, but for a positive factor.
float3 toWorldNormal(float3 normal)
{
	float3x3 m = (float3x3)World;
	float3x3 cofactors = float3x3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
	return mul(normal, cofactors) * (dot(m[0], cofactors[0]) < 0 ? -1.0 : 1.0);
}

struct SLitColors
{
	float4 Diffuse;
	float4 Specular;
};

SLitColors calcLighting(float3 normal, float3 worldPos, float4 vertexColor)
{
	SLitColors result;
	result.Diffuse = vertexColor;
	result.Specular = 0;
	[branch]
	if (EnableLighting)
	{
		// ECM_DIFFUSE 1, ECM_AMBIENT 2, ECM_EMISSIVE 3, ECM_SPECULAR 4, ECM_DIFFUSE_AND_AMBIENT 5
		float4 matDiffuse = ColorMaterial == 1 || ColorMaterial == 5 ? vertexColor : MaterialDiffuse;
		float3 matAmbient = ColorMaterial == 2 || ColorMaterial == 5 ? vertexColor.rgb : MaterialAmbient.rgb;
		float3 matEmissive = ColorMaterial == 3 ? vertexColor.rgb : MaterialEmissive.rgb;
		float3 matSpecular = ColorMaterial == 4 ? vertexColor.rgb : MaterialSpecular.rgb;

		float3 toEye = normalize(CameraPosWorld.xyz - worldPos);
		float3 ambient = GlobalAmbient.rgb;
		float3 diffuse = 0;
		float3 specular = 0;
		for (int i = 0; i < min(LightCount, MAX_LIGHTS); ++i)
		{
			float3 toLight = -Lights[i].Direction.xyz;
			float strength = 1;
			if (Lights[i].Position.w != 2) // not directional
			{
				toLight = Lights[i].Position.xyz - worldPos;
				float range = length(toLight);
				toLight /= max(range, 1e-6);
				strength = range > Lights[i].Attenuation.w ? 0.0 :
					1.0 / max(dot(Lights[i].Attenuation.xyz, float3(1, range, range * range)), 1e-6);
				if (Lights[i].Position.w == 1) // spot
				{
					float inCone = saturate((dot(-toLight, Lights[i].Direction.xyz) - Lights[i].Cone.y) /
						max(Lights[i].Cone.x - Lights[i].Cone.y, 1e-6));
					strength *= inCone > 0 ? pow(inCone, Lights[i].Direction.w) : 0.0;
				}
			}
			ambient += Lights[i].Ambient.rgb * strength;
			float facing = dot(normal, toLight);
			if (facing > 0)
			{
				diffuse += Lights[i].Diffuse.rgb * (facing * strength);
				if (Shininess > 0)
					specular += Lights[i].Specular.rgb *
						(pow(max(dot(normal, normalize(toLight + toEye)), 1e-6), Shininess) * strength);
			}
		}
		result.Diffuse = saturate(float4(matEmissive + matAmbient * ambient + matDiffuse.rgb * diffuse, matDiffuse.a));
		result.Specular = float4(saturate(matSpecular * specular), 0);
	}
	return result;
}

float calcFogDistance(float3 viewPos)
{
	return RangeFog ? length(viewPos) : viewPos.z;
}

struct VSInput
{
	float3 Pos    : POSITION;
	float3 Normal : NORMAL;
	float4 Color  : COLOR;
	float2 UV     : TEXCOORD0;
};

struct VSInput2TCoords
{
	float3 Pos    : POSITION;
	float3 Normal : NORMAL;
	float4 Color  : COLOR;
	float2 UV     : TEXCOORD0;
	float2 UV2    : TEXCOORD1;
};

struct PSInput
{
	float4 Pos      : SV_POSITION;
	float4 ColorD   : COLOR0;
	float4 ColorS   : COLOR1;
	float2 UV       : TEXCOORD0;
	float3 WorldPos : TEXCOORD1;
	float FogDist   : TEXCOORD2;
	float2 UV2      : TEXCOORD3;
};

float2 getCoordinates(int source, float2 uv, float2 uv2, float3 normal, float3 viewPos)
{
	if (source < 2)
		return source == 0 ? uv : uv2;
	float3 n = mul(normal, (float3x3)View);
	if (source == 3) // the reflection of the eye, else a sphere map by the normal
	{
		float3 toEye = -normalize(viewPos);
		n = 2 * dot(toEye, n) * n - toEye;
	}
	return n.xy * float2(0.5, -0.5) + 0.5;
}

PSInput shadeVertex(float3 pos, float3 normal, float4 color, float2 uv, float2 uv2)
{
	PSInput o;
	float4 worldPos = mul(float4(pos, 1.0), World);
	float4 viewPos = mul(worldPos, View);
	o.Pos = mul(viewPos, Proj);
	o.WorldPos = worldPos.xyz;
	o.FogDist = calcFogDistance(viewPos.xyz);

	float3 worldNormal = 0;
	if (EnableLighting || any(Coordinates > 1))
		worldNormal = normalize(toWorldNormal(normal));
	SLitColors lit = calcLighting(worldNormal, worldPos.xyz, color);
	o.ColorD = lit.Diffuse;
	o.ColorS = lit.Specular;

	float3 first = float3(getCoordinates(Coordinates.x, uv, uv2, worldNormal, viewPos.xyz), 1);
	float3 second = float3(getCoordinates(Coordinates.y, uv, uv2, worldNormal, viewPos.xyz), 1);
	o.UV = float2(dot(first, TextureRows[0].xyz), dot(first, TextureRows[1].xyz));
	o.UV2 = float2(dot(second, TextureRows[2].xyz), dot(second, TextureRows[3].xyz));
	return o;
}

PSInput VSMain(VSInput input)
{
	return shadeVertex(input.Pos, input.Normal, input.Color, input.UV, input.UV);
}

PSInput VSMain2TCoords(VSInput2TCoords input)
{
	return shadeVertex(input.Pos, input.Normal, input.Color, input.UV, input.UV2);
}

void applyClipPlanes(float3 worldPos)
{
	float4 p = float4(worldPos, 1.0);
	clip(float3(dot(p, ClipPlanes[0]), dot(p, ClipPlanes[1]), dot(p, ClipPlanes[2])));
}

// The color of the fog does not change the alpha.
float4 finish(float3 color, float textureAlpha, float vertexAlpha, float3 specular, float fogDist)
{
	color += specular;
	if (FogMode)
	{
		float f = FogMode == 1 ? (FogEnd - fogDist) / (FogEnd - FogStart) :
			FogMode == 2 ? exp(-fogDist * FogDensity) : exp(-fogDist * fogDist * FogDensity * FogDensity);
		color = lerp(FogColor.rgb, color, saturate(f));
	}
	if (AlphaRef > 0)
		clip(textureAlpha - AlphaRef);
	return float4(color, AlphaSource == 0 ? textureAlpha * vertexAlpha : AlphaSource == 1 ? textureAlpha : vertexAlpha);
}

float4 PSMain(PSInput input) : SV_TARGET
{
	applyClipPlanes(input.WorldPos);
	float4 base = BaseTexture.Sample(BaseSampler, input.UV);
	float3 color = base.rgb;
	if (UseDiffuse)
		color *= input.ColorD.rgb;
	[branch]
	if (Operation)
	{
		float3 layer = Layer1Texture.Sample(Layer1Sampler, input.UV2).rgb;
		if (Operation == 1)
			color *= layer;
		else if (Operation == 2)
			color += layer;
		else if (Operation == 3)
			color = max(color + layer - 0.5, 0);
		else
			color = lerp(color, layer, input.ColorD.a);
	}
	return finish(color * Scale, base.a, input.ColorD.a, input.ColorS.rgb, input.FogDist);
}
)"
// A string literal may not be longer than 16 KB.
R"(
// Normal and parallax maps: lit per pixel. The second texture has the normal, and the height as its alpha.
struct VSInputTangents
{
	float3 Pos      : POSITION;
	float3 Normal   : NORMAL;
	float4 Color    : COLOR;
	float2 UV       : TEXCOORD0;
	float3 Tangent  : TANGENT;
	float3 Binormal : BINORMAL;
};

struct PSInputTangents
{
	float4 Pos           : SV_POSITION;
	float4 Color         : COLOR0;
	float2 UV            : TEXCOORD0;
	float3 WorldPos      : TEXCOORD1;
	float3 WorldNormal   : TEXCOORD2;
	float3 WorldTangent  : TEXCOORD3;
	float3 WorldBinormal : TEXCOORD4;
	float FogDist        : TEXCOORD5;
};

PSInputTangents VSMainTangents(VSInputTangents input)
{
	PSInputTangents o;
	float4 worldPos = mul(float4(input.Pos, 1.0), World);
	float4 viewPos = mul(worldPos, View);
	o.Pos = mul(viewPos, Proj);
	o.Color = input.Color;
	o.UV = input.UV;
	o.WorldPos = worldPos.xyz;
	o.WorldNormal = toWorldNormal(input.Normal);
	o.WorldTangent = mul(input.Tangent, (float3x3)World);
	o.WorldBinormal = mul(input.Binormal, (float3x3)World);
	o.FogDist = calcFogDistance(viewPos.xyz);
	return o;
}

float4 PSMainTangents(PSInputTangents input) : SV_TARGET
{
	applyClipPlanes(input.WorldPos);
	float3 n = normalize(input.WorldNormal);
	float3 t = normalize(input.WorldTangent);
	float3 b = normalize(input.WorldBinormal);

	float2 uv = input.UV;
	float3 normal = float3(0, 0, 1);
	[branch]
	if (Operation)
	{
		float3 toEye = CameraPosWorld.xyz - input.WorldPos;
		float3 eye = normalize(float3(dot(toEye, t), dot(toEye, b), dot(toEye, n)));
		uv += eye.xy * float2(1, -1) * (Layer1Texture.Sample(Layer1Sampler, uv).a * ParallaxScale);
		normal = Layer1Texture.Sample(Layer1Sampler, uv).rgb * 2.0 - 1.0;
	}
	float4 base = BaseTexture.Sample(BaseSampler, uv);
	SLitColors lit = calcLighting(normalize(normal.x * t + normal.y * b + normal.z * n), input.WorldPos, input.Color);
	return finish(base.rgb * lit.Diffuse.rgb, base.a, lit.Diffuse.a, lit.Specular.rgb, input.FogDist);
}
)";

			void setColor(f32* out, const SColorf& color)
			{
				out[0] = color.r;
				out[1] = color.g;
				out[2] = color.b;
				out[3] = color.a;
			}

			void setVector(f32* out, const core::vector3df& vector, f32 w)
			{
				out[0] = vector.X;
				out[1] = vector.Y;
				out[2] = vector.Z;
				out[3] = w;
			}

			void setTransposed(f32* out, const core::matrix4& matrix)
			{
				memcpy(out, matrix.getTransposed().pointer(), sizeof(f32) * 16);
			}
		}

		const c8* getFixedFunctionHLSL(bool registerSpaces)
		{
			static const std::string plain = std::string("#define DRIVER_REGISTER(r) register(r)\n") + FixedFunctionHLSL;
			static const std::string spaces = std::string("#define DRIVER_REGISTER(r) register(r, space4)\n") + FixedFunctionHLSL;
			return (registerSpaces ? spaces : plain).c_str();
		}

		void fillFixedFunction(SFixedFunctionObject& out, const core::matrix4& world, const SMaterial* material, bool rangeFog)
		{
			setTransposed(out.World, world);
			for (u32 layer = 0; layer < 2; ++layer)
			{
				const core::matrix4& m = material ? material->getTextureMatrix(layer) : core::IdentityMatrix;
				for (u32 i = 0; i < 2; ++i)
				{
					f32* const row = out.Texture[layer * 2 + i];
					row[0] = m[i];
					row[1] = m[4 + i];
					row[2] = m[8 + i];
					row[3] = 0;
				}
			}

			const E_MATERIAL_TYPE type = material ? material->MaterialType : EMT_SOLID;
			out.Coordinates[0] = type == EMT_SPHERE_MAP ? EFFC_NORMAL : EFFC_FIRST;
			out.Coordinates[1] = type == EMT_REFLECTION_2_LAYER || type == EMT_TRANSPARENT_REFLECTION_2_LAYER ? EFFC_REFLECTION :
				type == EMT_SOLID_2_LAYER ? EFFC_FIRST : EFFC_SECOND;
			out.RangeFog = rangeFog;
			out.Pad = 0;
		}

		void fillFixedFunction(SFixedFunctionFrame& out, const core::matrix4& view, const core::matrix4& projection)
		{
			setTransposed(out.View, view);
			setTransposed(out.Proj, projection);
			core::matrix4 inverse = view;
			inverse.makeInverse();
			setVector(out.CameraPosWorld, inverse.getTranslation(), 1);
		}

		void fillFixedFunction(SFixedFunctionClip& out, const core::plane3df* planes, const bool* enabled)
		{
			for (u32 i = 0; i < 3; ++i)
				if (enabled[i])
					setVector(out.Planes[i], planes[i].Normal, planes[i].D);
				else
					setVector(out.Planes[i], core::vector3df(), 1);
		}

		void fillFixedFunction(SFixedFunctionLighting& out, const SMaterial& material, const IVideoDriver& driver,
			const SColorf& ambientLight)
		{
			memset(&out, 0, sizeof(out));
			if (!material.Lighting)
				return;
			out.EnableLighting = 1;
			setColor(out.Ambient, material.AmbientColor);
			setColor(out.Diffuse, material.DiffuseColor);
			setColor(out.Specular, material.SpecularColor);
			setColor(out.Emissive, material.EmissiveColor);
			setColor(out.GlobalAmbient, ambientLight);
			out.ColorMaterial = material.ColorMaterial;
			out.Shininess = material.Shininess;
			out.LightCount = core::min_(driver.getDynamicLightCount(), SFixedFunctionLighting::MaxLights + 0);
			for (s32 i = 0; i < out.LightCount; ++i)
			{
				const SLight& light = driver.getDynamicLight(i);
				SFixedFunctionLight& l = out.Lights[i];
				setVector(l.Position, light.Position, (f32)light.Type);
				core::vector3df direction = light.Direction;
				setVector(l.Direction, direction.normalize(), light.Falloff);
				setColor(l.Diffuse, light.DiffuseColor);
				setColor(l.Specular, light.SpecularColor);
				setColor(l.Ambient, light.AmbientColor);
				setVector(l.Attenuation, light.Attenuation, light.Radius);
				l.Cone[0] = cosf(light.InnerCone * core::DEGTORAD);
				l.Cone[1] = cosf(light.OuterCone * core::DEGTORAD);
			}
		}

		void fillFixedFunction(SFixedFunctionPixel& out, const SMaterial& material, SColor fogColor, E_FOG_TYPE fogType,
			f32 fogStart, f32 fogEnd, f32 fogDensity)
		{
			memset(&out, 0, sizeof(out));
			setColor(out.FogColor, SColorf(fogColor));
			out.FogMode = !material.FogEnable ? EFFF_NONE : fogType == EFT_FOG_LINEAR ? EFFF_LINEAR :
				fogType == EFT_FOG_EXP ? EFFF_EXP : EFFF_EXP2;
			out.FogStart = fogStart;
			out.FogEnd = fogEnd;
			out.FogDensity = fogDensity;

			out.Scale = 1;
			out.UseDiffuse = 1;
			switch (material.MaterialType)
			{
			case EMT_SOLID_2_LAYER:
				out.Operation = EFFO_BLEND_DIFFUSE_ALPHA;
				out.UseDiffuse = 0;
				break;
			case EMT_LIGHTMAP:
			case EMT_LIGHTMAP_M2:
			case EMT_LIGHTMAP_M4:
				out.UseDiffuse = 0;
				// fall through
			case EMT_LIGHTMAP_LIGHTING:
			case EMT_LIGHTMAP_LIGHTING_M2:
			case EMT_LIGHTMAP_LIGHTING_M4:
				out.Operation = EFFO_MODULATE;
				if (material.MaterialType == EMT_LIGHTMAP_M2 || material.MaterialType == EMT_LIGHTMAP_LIGHTING_M2)
					out.Scale = 2;
				if (material.MaterialType == EMT_LIGHTMAP_M4 || material.MaterialType == EMT_LIGHTMAP_LIGHTING_M4)
					out.Scale = 4;
				break;
			case EMT_LIGHTMAP_ADD:
				out.Operation = EFFO_ADD;
				out.UseDiffuse = 0;
				break;
			case EMT_DETAIL_MAP:
				out.Operation = EFFO_ADD_SIGNED;
				break;
			case EMT_REFLECTION_2_LAYER:
				out.Operation = EFFO_MODULATE;
				break;
			case EMT_TRANSPARENT_REFLECTION_2_LAYER:
				out.Operation = EFFO_MODULATE;
				out.Alpha = EFFA_VERTEX;
				break;
			case EMT_TRANSPARENT_VERTEX_ALPHA:
				out.Alpha = EFFA_VERTEX;
				break;
			case EMT_TRANSPARENT_ALPHA_CHANNEL:
				out.AlphaRef = floorf(material.MaterialTypeParam * 255) / 255;
				break;
			case EMT_TRANSPARENT_ALPHA_CHANNEL_REF:
				out.AlphaRef = 127 / 255.f;
				break;
			case EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA:
			case EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA:
				out.Alpha = EFFA_VERTEX;
				// fall through
			case EMT_NORMAL_MAP_SOLID:
			case EMT_NORMAL_MAP_TRANSPARENT_ADD_COLOR:
			case EMT_PARALLAX_MAP_SOLID:
			case EMT_PARALLAX_MAP_TRANSPARENT_ADD_COLOR:
				out.Operation = EFFO_MODULATE;	// says that there is a map
				if (material.MaterialType >= EMT_PARALLAX_MAP_SOLID)
					out.ParallaxScale = material.MaterialTypeParam != 0 ? material.MaterialTypeParam : 0.02f;
				break;
			case EMT_ONETEXTURE_BLEND:
			{
				E_BLEND_FACTOR srcColor, dstColor, srcAlpha, dstAlpha;
				E_MODULATE_FUNC modulate;
				u32 alphaSource;
				unpack_textureBlendFuncSeparate(srcColor, dstColor, srcAlpha, dstAlpha, modulate, alphaSource,
					material.MaterialTypeParam);
				if (modulate == EMFN_MODULATE_2X || modulate == EMFN_MODULATE_4X)
					out.Scale = (f32)modulate;
				out.Alpha = alphaSource == EAS_TEXTURE ? EFFA_TEXTURE : alphaSource == EAS_VERTEX_COLOR ? EFFA_VERTEX : EFFA_BOTH;
				break;
			}
			default:
				break;
			}
			// Without a second texture there is nothing to combine.
			if (!material.getTexture(1))
				out.Operation = EFFO_NONE;
		}
	}
}
