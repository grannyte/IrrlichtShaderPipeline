// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What the fragment shaders share: clip planes, fog, alpha test, textures.

#ifndef IRR_VK_PS_COMMON_GLSL
#define IRR_VK_PS_COMMON_GLSL

#include "common.glsl"

layout(std140, set = 4, binding = 2) uniform ClipPlanesCB
{
    vec4 ClipPlanes[3];
};

layout(std140, set = 4, binding = 4) uniform FogCB
{
    vec4 FogColor;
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
    vec2 PixelPad;
};

// The driver binds a default texture on layer 1 for single-texture materials so the set stays complete.
layout(set = 0, binding = 0) uniform sampler2D BaseTexture;
layout(set = 0, binding = 1) uniform sampler2D Layer1Texture;

layout(location = 0) out vec4 FragColor;

void applyClipPlanes(vec3 worldPos)
{
    vec4 p = vec4(worldPos, 1.0);
    if (dot(p, ClipPlanes[0]) < 0.0 || dot(p, ClipPlanes[1]) < 0.0 || dot(p, ClipPlanes[2]) < 0.0)
        discard;
}

// The color of the fog does not change the alpha.
vec4 finish(vec3 color, float textureAlpha, float vertexAlpha, vec3 specular, float fogDist)
{
    color += specular;
    if (FogMode != 0)
    {
        float f = FogMode == 1 ? (FogEnd - fogDist) / (FogEnd - FogStart) :
            FogMode == 2 ? exp(-fogDist * FogDensity) : exp(-fogDist * fogDist * FogDensity * FogDensity);
        color = mix(FogColor.rgb, color, clamp(f, 0.0, 1.0));
    }
    if (AlphaRef > 0.0 && textureAlpha < AlphaRef)
        discard;
    return vec4(color, AlphaSource == 0 ? textureAlpha * vertexAlpha : AlphaSource == 1 ? textureAlpha : vertexAlpha);
}

#endif
