// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What standard.vert and standard_2tcoords.vert share.

#ifndef IRR_VK_VS_STANDARD_GLSL
#define IRR_VK_VS_STANDARD_GLSL

#include "common.glsl"

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aColor;
layout(location = 3) in vec2 aUV;

layout(location = 0) out vec4 vColorD;
layout(location = 1) out vec4 vColorS;
layout(location = 2) out vec2 vUV;
layout(location = 3) out vec3 vWorldPos;
layout(location = 4) out float vFogDist;
layout(location = 5) out vec2 vUV2;

vec2 getCoordinates(int source, vec2 uv, vec2 uv2, vec3 normal, vec3 viewPos)
{
    if (source < 2)
        return source == 0 ? uv : uv2;
    vec3 n = normal * mat3(View);
    if (source == 3) // the reflection of the eye, else a sphere map by the normal
    {
        vec3 toEye = -normalize(viewPos);
        n = 2.0 * dot(toEye, n) * n - toEye;
    }
    return n.xy * vec2(0.5, -0.5) + 0.5;
}

void shadeVertex(vec2 uv2)
{
    vec4 worldPos = vec4(aPos, 1.0) * World;
    vec4 viewPos = worldPos * View;
    gl_Position = toClipSpace(viewPos);
    vWorldPos = worldPos.xyz;
    vFogDist = calcFogDistance(viewPos.xyz);

    vec3 worldNormal = vec3(0.0);
    if (EnableLighting != 0 || Coordinates.x > 1 || Coordinates.y > 1)
        worldNormal = normalize(toWorldNormal(aNormal));
    SLitColors lit = calcLighting(worldNormal, worldPos.xyz, aColor);
    vColorD = lit.Diffuse;
    vColorS = lit.Specular;

    vec3 first = vec3(getCoordinates(Coordinates.x, aUV, uv2, worldNormal, viewPos.xyz), 1.0);
    vec3 second = vec3(getCoordinates(Coordinates.y, aUV, uv2, worldNormal, viewPos.xyz), 1.0);
    vUV = vec2(dot(first, TextureRows[0].xyz), dot(first, TextureRows[1].xyz));
    vUV2 = vec2(dot(second, TextureRows[2].xyz), dot(second, TextureRows[3].xyz));
}

#endif
