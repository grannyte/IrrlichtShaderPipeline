// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_D3D12_DEFAULT_SHADERS_H_INCLUDED__
#define __C_D3D12_DEFAULT_SHADERS_H_INCLUDED__

namespace irr
{
	namespace video
	{
		// Mipmap generation shader. D3D12 has no equivalent to GenerateMips (see
		// CD3D12Texture.h): each mip is produced by a pixel-shader blit from the previous mip
		// (createMipGenPipeline()/generateMips()). Full-screen triangle from SV_VertexID, no
		// vertex buffer needed. Bilinear sampling at the destination texel center implicitly
		// averages the 4 corresponding source texels (a 2x2 box filter). The source is a one-slice
		// array view, so the same blit serves plain textures and any slice of an array or cube.
		static const char* const D3D12MipGenShaderHLSL = R"(
Texture2DArray SrcTexture : register(t0);
SamplerState LinearClampSampler : register(s0);

struct VSOut
{
    float4 Pos : SV_POSITION;
    float2 UV  : TEXCOORD0;
};

VSOut VSMipGen(uint vertexID : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    o.Pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    o.UV = uv;
    return o;
}

float4 PSMipGen(VSOut input) : SV_TARGET
{
    return SrcTexture.Sample(LinearClampSampler, float3(input.UV, 0.0));
}
)";

	}
}

#endif
