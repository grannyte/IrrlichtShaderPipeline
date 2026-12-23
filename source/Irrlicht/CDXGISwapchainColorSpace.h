// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DXGI_SWAPCHAIN_COLOR_SPACE_H_INCLUDED__
#define __C_DXGI_SWAPCHAIN_COLOR_SPACE_H_INCLUDED__

#include "SIrrCreationParameters.h"
#include "SDisplayColorInfo.h"
#include "irrString.h"
#include "os.h"

#include <dxgi1_6.h>

namespace irr
{
namespace video
{
	//! The swapchains whose buffer is wider than 8 bits and needs a DXGI colour space.
	inline bool isHDRColorSpace(E_SWAPCHAIN_COLOR_SPACE space)
	{
		return space == ESCS_SCRGB_LINEAR || space == ESCS_HDR10_ST2084;
	}

	//! Format of the swapchain's buffers. Flip-model swapchains refuse *_SRGB, see getSwapchainViewFormat().
	inline DXGI_FORMAT getSwapchainBufferFormat(E_SWAPCHAIN_COLOR_SPACE space)
	{
		switch (space)
		{
		case ESCS_SCRGB_LINEAR: return DXGI_FORMAT_R16G16B16A16_FLOAT;
		case ESCS_HDR10_ST2084: return DXGI_FORMAT_R10G10B10A2_UNORM;
		default: return DXGI_FORMAT_R8G8B8A8_UNORM;
		}
	}

	//! Format of the render target views on them: ESCS_SRGB_LINEAR encodes through the view.
	inline DXGI_FORMAT getSwapchainViewFormat(E_SWAPCHAIN_COLOR_SPACE space)
	{
		return space == ESCS_SRGB_LINEAR ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : getSwapchainBufferFormat(space);
	}

	//! Format of the multisampled texture that is resolved into them, castable to the view format.
	inline DXGI_FORMAT getSwapchainResolveSourceFormat(E_SWAPCHAIN_COLOR_SPACE space)
	{
		return space == ESCS_SRGB_LINEAR ? DXGI_FORMAT_R8G8B8A8_TYPELESS : getSwapchainBufferFormat(space);
	}

	//! Tells DXGI how to read the buffers.
	/** \return false when the runtime or the display refuses the colour space. */
	inline bool declareSwapchainColorSpace(IDXGISwapChain* swapChain, E_SWAPCHAIN_COLOR_SPACE space)
	{
		DXGI_COLOR_SPACE_TYPE type = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
		if (space == ESCS_SCRGB_LINEAR)
			type = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
		else if (space == ESCS_HDR10_ST2084)
			type = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;

		IDXGISwapChain3* swapChain3 = NULL;
		if (!swapChain || FAILED(swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapChain3))))
			return false;
		UINT support = 0;
		const bool done = SUCCEEDED(swapChain3->CheckColorSpaceSupport(type, &support)) &&
			(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
			SUCCEEDED(swapChain3->SetColorSpace1(type));
		swapChain3->Release();
		return done;
	}

	//! IVideoDriver::setHDRMetadata(), on a swapchain that isHDRColorSpace().
	inline bool setSwapchainHDRMetadata(IDXGISwapChain* swapChain, const SHDRMetadata& metadata)
	{
		IDXGISwapChain4* swapChain4 = NULL;
		if (FAILED(swapChain->QueryInterface(__uuidof(IDXGISwapChain4), reinterpret_cast<void**>(&swapChain4))))
			return false;
		// Coordinates in 1/50000, the lowest luminance in 1/10000 nits, the others in nits.
		DXGI_HDR_METADATA_HDR10 hdr10 = {};
		const core::vector2df* const points[4] = { &metadata.RedPrimary, &metadata.GreenPrimary, &metadata.BluePrimary, &metadata.WhitePoint };
		UINT16* const targets[4] = { hdr10.RedPrimary, hdr10.GreenPrimary, hdr10.BluePrimary, hdr10.WhitePoint };
		for (u32 i = 0; i < 4; ++i)
		{
			targets[i][0] = static_cast<UINT16>(points[i]->X * 50000.f + 0.5f);
			targets[i][1] = static_cast<UINT16>(points[i]->Y * 50000.f + 0.5f);
		}
		hdr10.MaxMasteringLuminance = static_cast<UINT>(metadata.MaxLuminance + 0.5f);
		hdr10.MinMasteringLuminance = static_cast<UINT>(metadata.MinLuminance * 10000.f + 0.5f);
		hdr10.MaxContentLightLevel = static_cast<UINT16>(metadata.MaxContentLight + 0.5f);
		hdr10.MaxFrameAverageLightLevel = static_cast<UINT16>(metadata.MaxFrameAverageLight + 0.5f);
		const HRESULT hr = swapChain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(hdr10), &hdr10);
		swapChain4->Release();
		return SUCCEEDED(hr);
	}

	//! ResizeBuffers() to the format of a colour space, then declares that space.
	/** When DXGI refuses it, does the same with the space in use so far, then with the 8-bit default.
	The buffers really go back to 8 bits: DXGI reads float ones as linear, so sRGB values would show
	wrong. No reference to a back buffer may be held.
	\param size Never 0, which means the size of the window and not that of the buffers.
	\param current The space in use; receives the one obtained, and is kept when every resize fails. */
	inline HRESULT resizeSwapchainBuffers(IDXGISwapChain* swapChain, UINT bufferCount, const core::dimension2d<u32>& size,
		UINT flags, E_SWAPCHAIN_COLOR_SPACE wanted, E_SWAPCHAIN_COLOR_SPACE& current)
	{
		const E_SWAPCHAIN_COLOR_SPACE candidates[3] = { wanted, current, ESCS_SRGB_NONLINEAR };
		HRESULT hr = E_FAIL;
		for (u32 i = 0; i < 3; ++i)
		{
			if (i && candidates[i] == candidates[i - 1])
				continue;
			hr = swapChain->ResizeBuffers(bufferCount, size.Width, size.Height, getSwapchainBufferFormat(candidates[i]), flags);
			if (FAILED(hr))
				continue;
			// Only HDR depends on the declaration, 8-bit sRGB is what DXGI assumes without one.
			if (declareSwapchainColorSpace(swapChain, candidates[i]) || !isHDRColorSpace(candidates[i]))
			{
				current = candidates[i];
				break;
			}
		}
		if (current != wanted)
			os::Printer::log("Swapchain colour space refused, E_SWAPCHAIN_COLOR_SPACE in use", core::stringc((s32)current).c_str(), ELL_WARNING);
		return hr;
	}
} // end namespace video
} // end namespace irr

#endif
