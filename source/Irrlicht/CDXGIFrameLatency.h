// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DXGI_FRAME_LATENCY_H_INCLUDED__
#define __C_DXGI_FRAME_LATENCY_H_INCLUDED__

#include "irrTypes.h"
#include "os.h"
#include <dxgi1_3.h>

namespace irr
{
namespace video
{
	//! IVideoDriver::setMaxFrameLatency() of the D3D drivers: the limit and the object to wait for.
	/** DXGI settles at the creation of a swapchain whether it has that object. */
	class CDXGIFrameLatency
	{
	public:
		static const u32 MaxFrames = 16; //!< DXGI takes no more

		~CDXGIFrameLatency() { close(); }

		u32 getFrames() const { return Frames; }
		void setFrames(u32 frames) { Frames = frames; }

		//! For the creation and every ResizeBuffers() of the swapchain.
		UINT getSwapchainFlags() const { return Frames ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0; }

		//! A window has one flip-model swapchain, so the old one has to go before its successor comes.
		static bool canReplace(IDXGISwapChain* swapChain)
		{
			swapChain->AddRef();
			if (swapChain->Release() == 1)
				return true;
			os::Printer::log("setMaxFrameLatency: somebody else holds a reference to the swapchain", ELL_ERROR);
			return false;
		}

		//! After the swapchain was created with getSwapchainFlags().
		void open(IDXGISwapChain* swapChain)
		{
			close();
			IDXGISwapChain2* swapChain2 = NULL;
			if (!Frames || FAILED(swapChain->QueryInterface(__uuidof(IDXGISwapChain2), reinterpret_cast<void**>(&swapChain2))))
				return;
			swapChain2->SetMaximumFrameLatency(Frames);
			Waitable = swapChain2->GetFrameLatencyWaitableObject();
			swapChain2->Release();
		}

		void close()
		{
			if (Waitable)
				CloseHandle(Waitable);
			Waitable = NULL;
			Waited = false;
		}

		//! Takes one frame from the object, which gets one back for every frame shown.
		void wait()
		{
			// Not for ever: a frame that failed to present gives nothing back.
			if (Waitable && !Waited)
				WaitForSingleObjectEx(Waitable, 1000, FALSE);
			Waited = true;
		}

		//! After Present(): the next wait() is for another frame.
		void presented() { Waited = false; }

	private:
		u32 Frames = 0;
		HANDLE Waitable = NULL;
		bool Waited = false;
	};
} // end namespace video
} // end namespace irr

#endif
