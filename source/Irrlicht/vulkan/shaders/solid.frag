// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// All the built-in materials but the normal and parallax maps. The constants say what each does.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "ps_common.glsl"

layout(location = 0) in vec4 vColorD;
layout(location = 1) in vec4 vColorS;
layout(location = 2) in vec2 vUV;
layout(location = 3) in vec3 vWorldPos;
layout(location = 4) in float vFogDist;
layout(location = 5) in vec2 vUV2;

void main()
{
    applyClipPlanes(vWorldPos);
    vec4 base = texture(BaseTexture, vUV);
    vec3 color = base.rgb;
    if (UseDiffuse != 0)
        color *= vColorD.rgb;
    if (Operation != 0)
    {
        vec3 layer = texture(Layer1Texture, vUV2).rgb;
        if (Operation == 1)
            color *= layer;
        else if (Operation == 2)
            color += layer;
        else if (Operation == 3)
            color = max(color + layer - 0.5, 0.0);
        else
            color = mix(color, layer, vColorD.a);
    }
    FragColor = finish(color * Scale, base.a, vColorD.a, vColorS.rgb, vFogDist);
}
