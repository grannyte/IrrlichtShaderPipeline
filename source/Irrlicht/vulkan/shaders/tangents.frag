// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The normal and parallax maps. The second texture has the normal, and the height as its alpha.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "ps_common.glsl"

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec3 vWorldPos;
layout(location = 3) in vec3 vWorldNormal;
layout(location = 4) in vec3 vWorldTangent;
layout(location = 5) in vec3 vWorldBinormal;
layout(location = 6) in float vFogDist;

void main()
{
    applyClipPlanes(vWorldPos);
    vec3 n = normalize(vWorldNormal);
    vec3 t = normalize(vWorldTangent);
    vec3 b = normalize(vWorldBinormal);

    vec2 uv = vUV;
    vec3 normal = vec3(0.0, 0.0, 1.0);
    if (Operation != 0)
    {
        vec3 toEye = CameraPosWorld.xyz - vWorldPos;
        vec3 eye = normalize(vec3(dot(toEye, t), dot(toEye, b), dot(toEye, n)));
        uv += eye.xy * vec2(1.0, -1.0) * (texture(Layer1Texture, uv).a * ParallaxScale);
        normal = texture(Layer1Texture, uv).rgb * 2.0 - 1.0;
    }
    vec4 base = texture(BaseTexture, uv);
    SLitColors lit = calcLighting(normalize(normal.x * t + normal.y * b + normal.z * n), vWorldPos, vColor);
    FragColor = finish(base.rgb * lit.Diffuse.rgb, base.a, lit.Diffuse.a, lit.Specular.rgb, vFogDist);
}
