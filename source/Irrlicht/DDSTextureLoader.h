#include <d3d11.h>

//--------------------------------------------------------------------------------------
// File: DDSTextureLoader.h
//
// Function for loading a DDS texture and creating a Direct3D 11 runtime resource for it
//
// Note this function is useful as a light-weight runtime loader for DDS files. For
// a full-featured DDS file reader, writer, and texture processing pipeline, see
// the 'Texconv' sample and the 'DirectXTex' library.
//
// THIS CODE AND INFORMATION IS PROVIDED "AS IS" WITHOUT WARRANTY OF
// ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING BUT NOT LIMITED TO
// THE IMPLIED WARRANTIES OF MERCHANTABILITY AND/OR FITNESS FOR A
// PARTICULAR PURPOSE.
//
// Copyright (c) Microsoft Corporation. All rights reserved.
//--------------------------------------------------------------------------------------
#pragma once

void CreateDDSTextureFromMemory(
    _In_ ID3D11Device* d3dDevice,
    _In_reads_bytes_(ddsDataSize) const byte* ddsData,
    _In_ size_t ddsDataSize,
    _Out_opt_ ID3D11Resource** texture,
    _Out_opt_ ID3D11ShaderResourceView** textureView,
    _In_ size_t maxsize = 0
);

// What a texture is created with so that a view can read it with and without sRGB: typeless for the block-compressed
// formats that come in both, otherwise `format`. Direct3D 11 does not cast a typed one.
DXGI_FORMAT getCastableFormat(DXGI_FORMAT format);

// One 2D texture array, slice i from DDS file i; every file a plain 2D DDS of one size, format and mip count.
void CreateDDSTextureArrayFromMemory(
    _In_ ID3D11Device* d3dDevice,
    _In_ size_t count,
    _In_reads_(count) const byte* const* ddsData,
    _In_reads_(count) const size_t* ddsDataSize,
    _Out_opt_ ID3D11Resource** texture,
    _Out_opt_ ID3D11ShaderResourceView** textureView
);