// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The built-in materials, see CFixedFunction.h: the same as its HLSL, and a change goes into both.
// The constants are in descriptor set 4, which leaves sets 0..3 to the application.
//
// Matrices are uploaded transposed, so "v * M" is that of core::matrix4, and the rows of a matrix
// are those of transpose(M).

#ifndef IRR_VK_COMMON_GLSL
#define IRR_VK_COMMON_GLSL

layout(std140, set = 4, binding = 0) uniform PerObject
{
    mat4 World;
    vec4 TextureRows[4];
    ivec2 Coordinates;
    int RangeFog;
    int ObjectPad;
};

layout(std140, set = 4, binding = 1) uniform PerFrame
{
    mat4 View;
    mat4 Proj;
    vec4 CameraPosWorld;
};

#define MAX_LIGHTS 8

struct SLight
{
    vec4 Position;
    vec4 Direction;
    vec4 Diffuse;
    vec4 Specular;
    vec4 Ambient;
    vec4 Attenuation;
    vec4 Cone;
};

layout(std140, set = 4, binding = 3) uniform LightingCB
{
    vec4 MaterialAmbient;
    vec4 MaterialDiffuse;
    vec4 MaterialSpecular;
    vec4 MaterialEmissive;
    vec4 GlobalAmbient;
    int LightCount;
    int EnableLighting;
    int ColorMaterial;
    float Shininess;
    SLight Lights[MAX_LIGHTS];
};

// By the inverse transpose of the world matrix, but for a positive factor.
vec3 toWorldNormal(vec3 normal)
{
    mat3 m = transpose(mat3(World));
    vec3 x = cross(m[1], m[2]);
    return (normal.x * x + normal.y * cross(m[2], m[0]) + normal.z * cross(m[0], m[1])) *
        (dot(m[0], x) < 0.0 ? -1.0 : 1.0);
}

struct SLitColors
{
    vec4 Diffuse;
    vec4 Specular;
};

SLitColors calcLighting(vec3 normal, vec3 worldPos, vec4 vertexColor)
{
    SLitColors result;
    result.Diffuse = vertexColor;
    result.Specular = vec4(0.0);
    if (EnableLighting != 0)
    {
        // ECM_DIFFUSE 1, ECM_AMBIENT 2, ECM_EMISSIVE 3, ECM_SPECULAR 4, ECM_DIFFUSE_AND_AMBIENT 5
        vec4 matDiffuse = ColorMaterial == 1 || ColorMaterial == 5 ? vertexColor : MaterialDiffuse;
        vec3 matAmbient = ColorMaterial == 2 || ColorMaterial == 5 ? vertexColor.rgb : MaterialAmbient.rgb;
        vec3 matEmissive = ColorMaterial == 3 ? vertexColor.rgb : MaterialEmissive.rgb;
        vec3 matSpecular = ColorMaterial == 4 ? vertexColor.rgb : MaterialSpecular.rgb;

        vec3 toEye = normalize(CameraPosWorld.xyz - worldPos);
        vec3 ambient = GlobalAmbient.rgb;
        vec3 diffuse = vec3(0.0);
        vec3 specular = vec3(0.0);
        for (int i = 0; i < min(LightCount, MAX_LIGHTS); ++i)
        {
            vec3 toLight = -Lights[i].Direction.xyz;
            float strength = 1.0;
            if (Lights[i].Position.w != 2.0) // not directional
            {
                toLight = Lights[i].Position.xyz - worldPos;
                float range = length(toLight);
                toLight /= max(range, 1e-6);
                strength = range > Lights[i].Attenuation.w ? 0.0 :
                    1.0 / max(dot(Lights[i].Attenuation.xyz, vec3(1.0, range, range * range)), 1e-6);
                if (Lights[i].Position.w == 1.0) // spot
                {
                    float inCone = clamp((dot(-toLight, Lights[i].Direction.xyz) - Lights[i].Cone.y) /
                        max(Lights[i].Cone.x - Lights[i].Cone.y, 1e-6), 0.0, 1.0);
                    strength *= inCone > 0.0 ? pow(inCone, Lights[i].Direction.w) : 0.0;
                }
            }
            ambient += Lights[i].Ambient.rgb * strength;
            float facing = dot(normal, toLight);
            if (facing > 0.0)
            {
                diffuse += Lights[i].Diffuse.rgb * (facing * strength);
                if (Shininess > 0.0)
                    specular += Lights[i].Specular.rgb *
                        (pow(max(dot(normal, normalize(toLight + toEye)), 1e-6), Shininess) * strength);
            }
        }
        result.Diffuse = clamp(vec4(matEmissive + matAmbient * ambient + matDiffuse.rgb * diffuse, matDiffuse.a), 0.0, 1.0);
        result.Specular = vec4(clamp(matSpecular * specular, 0.0, 1.0), 0.0);
    }
    return result;
}

float calcFogDistance(vec3 viewPos)
{
    return RangeFog != 0 ? length(viewPos) : viewPos.z;
}

// Vulkan NDC has +y down where D3D has +y up: flipped here so the driver can use a plain
// positive-height VkViewport. Depth needs nothing: Proj is already the reversed-Z matrix
// (near -> ~1, far -> ~0) and Vulkan's z range [0,1] matches D3D's.
vec4 toClipSpace(vec4 viewPos)
{
    vec4 clipPos = viewPos * Proj;
    clipPos.y = -clipPos.y;
    return clipPos;
}

#endif
