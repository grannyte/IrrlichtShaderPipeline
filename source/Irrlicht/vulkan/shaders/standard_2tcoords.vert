// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// EVT_2TCOORDS
#version 450
#extension GL_GOOGLE_include_directive : require
#include "vs_standard.glsl"

layout(location = 4) in vec2 aUV2;

void main()
{
    shadeVertex(aUV2);
}
