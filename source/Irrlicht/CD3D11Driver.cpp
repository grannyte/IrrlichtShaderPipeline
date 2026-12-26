// Copyright (C) 2002-2009 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h
//

#include "CD3D11Driver.h"
#include "CD3D11DeferredContext.h"

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "os.h"
#include "S3DVertex.h"
#include "CImage.h"

#include "CD3D11Texture.h"
#include "CD3D11HardwareBuffer.h"
#include "CD3D11FixedPipelineRenderer.h"
#include "CD3D11MaterialRenderer.h"
#include "CD3D11NormalMapRenderer.h"
#include "CD3D11ParallaxMapRenderer.h"
#include "CD3D11VertexDescriptor.h"
#include "CDriverProfile.h"
#include "CDXGIFormats.h"
#include "CDXGISwapchainColorSpace.h"
#include "CDXGIVideoMemory.h"
#include "HDROutput.h"
#include <iostream>
#include <vector>
#include <chrono>
#include <d3d11sdklayers.h>

inline void unpack_texureBlendFunc(irr::video::E_BLEND_FACTOR& srcFact, irr::video::E_BLEND_FACTOR& dstFact,
	irr::video::E_MODULATE_FUNC& modulo, irr::u32& alphaSource, const irr::f32 param)
{
	const irr::u32 state = IR(param);
	alphaSource = (state & 0x0000F000) >> 12;
	modulo = irr::video::E_MODULATE_FUNC((state & 0x00000F00) >> 8);
	srcFact = irr::video::E_BLEND_FACTOR((state & 0x000000F0) >> 4);
	dstFact = irr::video::E_BLEND_FACTOR((state & 0x0000000F));
}

namespace irr
{
	namespace video
	{
		inline void logFormatError(HRESULT hr, irr::core::stringc msg)
		{
			LPTSTR errorText = NULL;
			FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS,
				NULL,
				hr,
				MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
				(LPTSTR)&errorText,
				0,
				NULL);

			if (errorText != NULL)
			{
				irr::os::Printer::log(msg.c_str(), errorText, irr::ELL_ERROR);
			}
			else
			{
				irr::os::Printer::log((msg + ".").c_str(), irr::ELL_ERROR);
			}

			LocalFree(errorText);
			errorText = NULL;
		}

		//! constructor
		CD3D11Driver::CD3D11Driver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window)
			: CNullDriver(io, params.WindowSize),
			Params(params),
			ResetRenderStates(true), Transformation3DChanged(false),
			DriverType(D3D_DRIVER_TYPE_HARDWARE), BridgeCalls(NULL),
			D3DLibrary(NULL), Device(NULL), Context(NULL), SwapChain(NULL), Adapter(NULL), DXGIFactory(NULL),
			Output(NULL), DefaultBackBuffer(NULL), DefaultDepthBuffer(NULL),
			DynVertexBuffer(NULL), DynIndexBuffer(NULL), DynVertexBufferSize(NULL), DynIndexBufferSize(NULL),
			SceneSourceRect(0), VendorID(0), ColorFormat(ECF_A8R8G8B8),
			CurrentRenderMode(ERM_NONE), MaxActiveLights(8), AlphaToCoverageSupport(true),
			DepthStencilFormat(DXGI_FORMAT_UNKNOWN), D3DColorFormat(DXGI_FORMAT_R8G8B8A8_UNORM),
			NullTexture(NULL), MaxTextureUnits(MATERIAL_MAX_TEXTURES), // DirectX 11 can handle much more than this value, but keep compatibility
			SavedImmediateContext(NULL), SavedImmediateBridge(NULL), CompletionQuery(NULL),
			GpuDisjointOpenSlot(-1), GpuTimerWriteSlot(0), GpuDisjointQueriesCreated(false),
			Name("Direct3D ") // which version will be added later
		{
#ifdef _DEBUG
			setDebugName("CD3D11Driver");
#endif
			AllowZWriteOnTransparent = false;
			disableTextures();

			for (u32 i = 0; i < SGpuTimerD3D11::RingSize; ++i)
			{
				GpuDisjointQueries[i] = nullptr;
				GpuTimerSlotInFlight[i] = false;
			}
			addGpuTimer(GPU_TIMER_WHOLE_FRAME);

			// init clip planes
			ClipPlanes.push_back(core::plane3df());
			ClipPlanes.push_back(core::plane3df());
			ClipPlanes.push_back(core::plane3df());
			ClipPlaneEnabled[0] = ClipPlaneEnabled[1] = ClipPlaneEnabled[2] = false;

			UnitMapMatrix = core::matrix4();
			float s[] = { 0.5f, 0.0f, 0.0f, 0.0f,
				0.0f, -0.5f, 0.0f, 0.0f,
				0.0f, 0.0f, 1.0f, 0.0f,
				0.5f, 0.5f, 0.0f, 1.0f };

			SphereMapMatrix.setM(s);
		}

		CD3D11Driver::~CD3D11Driver()
		{
			//ID3D11Debug* debugDev2 = NULL;
			//Device->QueryInterface(__uuidof(ID3D11Debug), reinterpret_cast<void**>(&debugDev2));
			//debugDev2->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL);

			if (CompletionQuery)
				CompletionQuery->Release();
			FreeTicketQueries.insert(FreeTicketQueries.end(), TicketQueries.begin(), TicketQueries.end());
			for (ID3D11Query* query : FreeTicketQueries)
				query->Release();

			// Defensive: shouldn't happen in correct usage (execute() should
			// always be called to close out a recording before the driver is
			// destroyed), but avoid leaking the deferred context/bridge if it
			// does.
			if (SavedImmediateContext)
			{
				os::Printer::log("CD3D11Driver::~CD3D11Driver: destroyed while still recording a deferred context", ELL_WARNING);
				if (BridgeCalls)
					delete BridgeCalls;
				if (Context)
					Context->Release();
				Context = SavedImmediateContext;
				BridgeCalls = SavedImmediateBridge;
			}

			// Delete renderers and textures
			deleteVertexDescriptors();
			deleteMaterialRenders();
			deleteAllTextures();
			removeAllOcclusionQueries();
			removeAllGpuTimers();
			for (SStreamCapture& capture : StreamCaptures)
				capture.release();
			for (SGpuTimerD3D11& timer : IdTimers)
				releaseGpuTimerQueries(timer);
			for (u32 i = 0; i < SGpuTimerD3D11::RingSize; ++i)
			{
				if (GpuDisjointQueries[i])
					GpuDisjointQueries[i]->Release();
				if (StatsQueries[i])
					StatsQueries[i]->Release();
			}
			for (SPixelUAV& uav : PixelUAV)
			{
				if (uav.Buffer)
					uav.Buffer->drop();
				if (uav.Texture)
					uav.Texture->drop();
			}
			for (SResourceSlot& slot : ComputeSRV)
				slot.set(0, 0);
			for (SResourceSlot& slot : ComputeUAV)
				slot.set(0, 0);
			unbindGraphicsBuffers();
			for (u32 i = 0; i < OutputTextures.size(); ++i)
				OutputTextures[i]->drop();
			removeAllHardwareBuffers();

			if (BridgeCalls)
				delete BridgeCalls;

			// Set windowed mode before release swap chain
			if (SwapChain)
				SwapChain->SetFullscreenState(FALSE, NULL);

			if (NullTexture)
				NullTexture->drop();

			ClipPlanes.clear();

			if (DynIndexBuffer)
				DynIndexBuffer->Release();

			if (DynVertexBuffer)
				DynVertexBuffer->Release();

			if (SwapChain)
				SwapChain->Release();

			if (DefaultDepthBuffer)
				DefaultDepthBuffer->drop();

			for (u32 i = 0; i < DepthBuffers.size(); ++i)
				DepthBuffers[i]->drop();
			DepthBuffers.clear();

			if (DefaultBackBuffer)
				DefaultBackBuffer->Release();
			if (MultisampledBackBuffer)
				MultisampledBackBuffer->Release();

			if (Output)
				Output->Release();

			if (Adapter)
				Adapter->Release();

			if (Annotation) Annotation->Release();
			if (Context2) Context2->Release();
			if (Context1) Context1->Release();
			if (Device3) Device3->Release();
			if (Device2) Device2->Release();
			if (Device1) Device1->Release();

			if (Context)
			{
				// Unbound all shader resources
				ID3D11ShaderResourceView* views[1] = { NULL };

				Context->VSSetShaderResources(0, 1, views);
				Context->HSSetShaderResources(0, 1, views);
				Context->DSSetShaderResources(0, 1, views);
				Context->GSSetShaderResources(0, 1, views);
				Context->PSSetShaderResources(0, 1, views);
				Context->CSSetShaderResources(0, 1, views);

				Context->ClearState();
				Context->Flush();

				Context->Release();
			}
			if (DXGIFactory)
				DXGIFactory->Release();

			if (Device)
				Device->Release();

			FreeLibrary(D3DLibrary);
		}

		inline std::shared_ptr<CD3D11HardwareBuffer> CD3D11Driver::GetTempBuffer(E_HARDWARE_BUFFER_TYPE type, irr::u32 size, irr::u32 flags, irr::u32 Stride, const void* initialData)
		{
			if (!MeshBuffer2dQueues[type][Stride].empty())
			{
				auto  mb2d = MeshBuffer2dQueues[type][Stride].front();
				MeshBuffer2dQueues[type][Stride].pop();
				MeshBuffer2dBacks[type][Stride].push(mb2d);

				//std::cout << "Grabbed buffer type : " << type << " size : " <<size << std::endl;

				mb2d->update(irr::scene::E_HARDWARE_MAPPING::EHM_DYNAMIC, size, initialData);

				return mb2d;
			}
			return CreateTempBuffer(type, size, flags, Stride, initialData);
		}

		inline std::shared_ptr<CD3D11HardwareBuffer> CD3D11Driver::CreateTempBuffer(E_HARDWARE_BUFFER_TYPE type, irr::u32 size, irr::u32 flags, irr::u32 Stride, const void* initialData)
		{
			auto hwbuf = std::make_shared<CD3D11HardwareBuffer>(this, type, irr::scene::E_HARDWARE_MAPPING::EHM_DYNAMIC, size, flags, Stride, initialData);
			MeshBuffer2dBacks[type][Stride].push(hwbuf);
			//std::cout << "created buffer type : " << type << " size : " << size << std::endl;
			return hwbuf;
		}

		inline void CD3D11Driver::revertTempHWBuffers()
		{
			//std::cout << "Buffers  count : " << MeshBuffer2dBack.size() << std::endl;
			for (int type = 0; type < (irr::video::E_HARDWARE_BUFFER_TYPE::EHBT_SYSTEM + 1); type++)
				for (auto& it : MeshBuffer2dBacks[(irr::video::E_HARDWARE_BUFFER_TYPE)type])
					while (!MeshBuffer2dBacks[(irr::video::E_HARDWARE_BUFFER_TYPE)type][it.first].empty())
					{
						MeshBuffer2dQueues[(irr::video::E_HARDWARE_BUFFER_TYPE)type][it.first].push(MeshBuffer2dBacks[(irr::video::E_HARDWARE_BUFFER_TYPE)type][it.first].front());
						MeshBuffer2dBacks[(irr::video::E_HARDWARE_BUFFER_TYPE)type][it.first].pop();
					}
		}

		void CD3D11Driver::createMaterialRenderers()
		{
			// create D3D11 material renderers
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_SOLID(Device, this, BridgeCalls));
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_SOLID_2_LAYER(Device, this, BridgeCalls)); // video::EMT_SOLID_2_LAYER;

			// add the same renderer for all lightmap types
			CD3D11MaterialRenderer_LIGHTMAP* lmr = new CD3D11MaterialRenderer_LIGHTMAP(Device, this, BridgeCalls);
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_ADD
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_M2
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_M4
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_LIGHTING
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_LIGHTING_M2
			addMaterialRenderer(lmr); // video::EMT_LIGHTMAP_LIGHTING_M4
			lmr->drop();

			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_DETAIL_MAP(Device, this, BridgeCalls)); // video::EMT_DETAIL_MAP
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_SPHERE_MAP(Device, this, BridgeCalls)); // video::EMT_SPHERE_MAP
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_REFLECTION_2_LAYER(Device, this, BridgeCalls)); // video::EMT_REFLECTION_2_LAYER
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_TRANSPARENT_ADD_COLOR(Device, this, BridgeCalls)); // video::EMT_TRANSPARENT_ADD_COLOR
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_TRANSPARENT_ALPHA_CHANNEL(Device, this, BridgeCalls)); // video::EMT_TRANSPARENT_ALPHA_CHANNEL
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_TRANSPARENT_ALPHA_CHANNEL_REF(Device, this, BridgeCalls)); // video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_TRANSPARENT_VERTEX_ALPHA(Device, this, BridgeCalls)); // video::EMT_TRANSPARENT_VERTEX_ALPHA
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_TRANSPARENT_REFLECTION_2_LAYER(Device, this, BridgeCalls)); // video::EMT_TRANSPARENT_REFLECTION_2_LAYER

			// add normal map renderers
			s32 tmp = 0;
			video::IMaterialRenderer* renderer = 0;

			renderer = new CD3D11NormalMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_SOLID].Renderer);
			renderer->drop();

			renderer = new CD3D11NormalMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_TRANSPARENT_ADD_COLOR].Renderer);
			renderer->drop();

			renderer = new CD3D11NormalMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_TRANSPARENT_VERTEX_ALPHA].Renderer);
			renderer->drop();

			// The following shall be changed to parallax in future
			renderer = new CD3D11ParallaxMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_SOLID].Renderer);
			renderer->drop();

			renderer = new CD3D11ParallaxMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_TRANSPARENT_ADD_COLOR].Renderer);
			renderer->drop();

			renderer = new CD3D11ParallaxMapRenderer(Device, this, BridgeCalls, tmp,
				MaterialRenderers[EMT_TRANSPARENT_VERTEX_ALPHA].Renderer);
			renderer->drop();

			// The following shall be changed to one blend in future
			addAndDropMaterialRenderer(new CD3D11MaterialRenderer_ONETEXTURE_BLEND(Device, this, BridgeCalls));

			// Appended past the built-ins so no E_MATERIAL_TYPE index moves; found by name.
			{
				IMaterialRenderer* r = new CD3D11MaterialRenderer_TRANSPARENT_PREMULTIPLIED(Device, this, BridgeCalls);
				addMaterialRenderer(r, "TransparentPremultiplied");
				r->drop();
			}
		}

		//! initialises the Direct3D API
		bool CD3D11Driver::initDriver(HWND hwnd, bool pureSoftware)
		{
			HRESULT hr;
			ShaderCache.init(Params.PipelineCacheDirectory, Params.VerifyShaderCache, Params.ReadOnlyShaderCache);

			if (!Device)
			{
				D3DLibrary = LoadLibrary(__TEXT("d3d11.dll"));
				if (!D3DLibrary)
				{
					os::Printer::log("Could not load d3d11.dll.", ELL_ERROR);
					return false;
				}

				// Get function address
				PFN_D3D11_CREATE_DEVICE CreateDeviceFunc = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(D3DLibrary, "D3D11CreateDevice");
				if (!CreateDeviceFunc)
				{
					os::Printer::log("Could not get D3D11CreateDevice function.", ELL_ERROR);
					return false;
				}

				// Device flags
				UINT deviceFlags = 0;

#ifdef _DEBUG
				deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#else
				// Release opt-in: an invalid call is a silent no-op without the validation layer.
				{
					size_t envLen = 0;
					char envVal[8] = { 0 };
					if (getenv_s(&envLen, envVal, sizeof(envVal), "IRR_D3D11_DEBUG") == 0 && envLen > 1 && envVal[0] != '0')
						deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
				}
#endif

				if (!Params.DriverMultithreaded)
					deviceFlags |= D3D11_CREATE_DEVICE_SINGLETHREADED;

				// a specific video card?
				if (Params.DisplayAdapter)
				{
					// d3d11.dll depends on dxgi.dll, so it is loaded already.
					typedef HRESULT(__stdcall* pICFUNC)(const IID&, void**);
					const HMODULE dxgi = GetModuleHandle(__TEXT("dxgi.dll"));
					const pICFUNC CreateDXGIFactoryFunc = dxgi ? (pICFUNC)GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
					if (!CreateDXGIFactoryFunc)
					{
						os::Printer::log("Could not get CreateDXGIFactory1 function.", ELL_ERROR);
						return false;
					}

					IDXGIFactory* pFactory;
					hr = CreateDXGIFactoryFunc(__uuidof(IDXGIFactory), (void**)(&pFactory));
					if (FAILED(hr))
					{
						logFormatError(hr, "Could not create factory");

						return false;
					}

					hr = pFactory->EnumAdapters(Params.DisplayAdapter, &Adapter);
					if (FAILED(hr))
					{
						pFactory->Release();

						logFormatError(hr, "Could not find display adapter");

						return false;
					}

					pFactory->Release();
				}

				if (pureSoftware)
					DriverType = D3D_DRIVER_TYPE_SOFTWARE;

				// Try creating hardware device
				//! If you got an error here that 'D3D_FEATURE_LEVEL_11_1' is undeclared you have to download an appropriate DXSDK
				//! Download: http://msdn.microsoft.com/en-us/windows/desktop/hh852363.aspx
				D3D_FEATURE_LEVEL RequestedLevels[] = {
					D3D_FEATURE_LEVEL_12_1,
					D3D_FEATURE_LEVEL_12_0,
					D3D_FEATURE_LEVEL_11_1,
					D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };

				const u32 featureLevelSize = sizeof(RequestedLevels) / sizeof(RequestedLevels[0]);

				hr = CreateDeviceFunc(Adapter, Adapter ? D3D_DRIVER_TYPE_UNKNOWN : DriverType, NULL, deviceFlags, RequestedLevels, featureLevelSize, D3D11_SDK_VERSION, &Device, &FeatureLevel, &Context);
				if (FAILED(hr) && (deviceFlags & D3D11_CREATE_DEVICE_DEBUG))
				{
					// SDK layers missing: retry unvalidated rather than dropping to WARP.
					os::Printer::log("D3D11 debug layer unavailable, creating device without it.", ELL_WARNING);
					deviceFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
					hr = CreateDeviceFunc(Adapter, Adapter ? D3D_DRIVER_TYPE_UNKNOWN : DriverType, NULL, deviceFlags, RequestedLevels, featureLevelSize, D3D11_SDK_VERSION, &Device, &FeatureLevel, &Context);
				}
				// An adapter asked for by number is not silently replaced.
				if (FAILED(hr) && !Adapter)
				{
					// Try creating warp device
					DriverType = D3D_DRIVER_TYPE_WARP;
					hr = CreateDeviceFunc(Adapter, Adapter ? D3D_DRIVER_TYPE_UNKNOWN : DriverType, NULL, deviceFlags, RequestedLevels, featureLevelSize, D3D11_SDK_VERSION, &Device, &FeatureLevel, &Context);

					if (FAILED(hr))
					{
						logFormatError(hr, "Could not create warp or hardware device");

						return false;
					}

					Name += "WARP ";
				}
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create a device on the display adapter");
					return false;
				}
				Name += "11 Feature:";

				Name +=
					(FeatureLevel == D3D_FEATURE_LEVEL_12_1) ? "12.1" :
					(FeatureLevel == D3D_FEATURE_LEVEL_12_0) ? "12.0" :
					(FeatureLevel == D3D_FEATURE_LEVEL_11_1) ? "11.1" :
					(FeatureLevel == D3D_FEATURE_LEVEL_11_0) ? "11.0" :
					(FeatureLevel == D3D_FEATURE_LEVEL_10_1) ? "10.1" : "10.0";
			}
			return BuildDriverInternal(hr, hwnd);

		}

		bool CD3D11Driver::BuildDriverInternal(HRESULT& hr, const HWND& hwnd)
		{
			printVersion();

			// The 11.1+ interfaces, absent on an old runtime: every user checks for null.
			Device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&Device1));
			Device->QueryInterface(__uuidof(ID3D11Device2), reinterpret_cast<void**>(&Device2));
			Device->QueryInterface(__uuidof(ID3D11Device3), reinterpret_cast<void**>(&Device3));
			Context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&Context1));
			Context->QueryInterface(__uuidof(ID3D11DeviceContext2), reinterpret_cast<void**>(&Context2));
			ID3D11InfoQueue* messages = NULL;
			if (SUCCEEDED(Device->QueryInterface(__uuidof(ID3D11InfoQueue), reinterpret_cast<void**>(&messages))))
			{
				// Comes with every box in a deferred context, but addsBoxToSource() allows for that bug. The call
				// it prefers left wrong texels in large boxes on an AMD card.
				D3D11_MESSAGE_ID known[] = { D3D11_MESSAGE_ID_UPDATESUBRESOURCE_PREFERUPDATESUBRESOURCE1 };
				D3D11_INFO_QUEUE_FILTER filter = {};
				filter.DenyList.NumIDs = 1;
				filter.DenyList.pIDList = known;
				messages->AddStorageFilterEntries(&filter);
				messages->Release();
			}
			if (FAILED(Device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &FeatureOptions, sizeof(FeatureOptions))))
				::ZeroMemory(&FeatureOptions, sizeof(FeatureOptions));
			if (FAILED(Device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1, &FeatureOptions1, sizeof(FeatureOptions1))))
				::ZeroMemory(&FeatureOptions1, sizeof(FeatureOptions1));
			if (FAILED(Device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &FeatureOptions2, sizeof(FeatureOptions2))))
				::ZeroMemory(&FeatureOptions2, sizeof(FeatureOptions2));
			if (FAILED(Device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS3, &FeatureOptions3, sizeof(FeatureOptions3))))
				::ZeroMemory(&FeatureOptions3, sizeof(FeatureOptions3));

			// Get adapter used by this device and query informations
			IDXGIDevice4* DXGIDevice = NULL;
			Device->QueryInterface(__uuidof(IDXGIDevice4), reinterpret_cast<void**>(&DXGIDevice));
			if (Adapter)
				Adapter->Release();
			Adapter = NULL;
			if (SUCCEEDED(DXGIDevice->GetAdapter(&Adapter)))
			{
				DXGI_ADAPTER_DESC adapDesc;
				::ZeroMemory(&adapDesc, sizeof(DXGI_ADAPTER_DESC));

				Adapter->GetDesc(&adapDesc);

				wchar_t tmp[512];
				swprintf(tmp, L"%s Rev. %d", adapDesc.Description, adapDesc.Revision);
				os::Printer::log(tmp, ELL_INFORMATION);

				// Assign vendor name based on vendor id.
				VendorID = adapDesc.VendorId;
				switch (VendorID)
				{
				case 0x1002: VendorName = "Advanced Micro Devices, inc."; break;
				case 0x10DE: VendorName = "NVIDIA Corporation"; break;
				case 0x102B: VendorName = "Matrox Electronic Systems Ltd."; break;
				case 0x121A: VendorName = "3dfx Interactive Inc"; break;
				case 0x5333: VendorName = "S3 Graphics Co., Ltd."; break;
				case 0x8086: VendorName = "Intel Corporation"; break;
				default: VendorName = "Unknown VendorId: "; VendorName += (u32)adapDesc.VendorId; break;
				}
			}

			// get DXGI factory
			hr = Adapter->GetParent(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&DXGIFactory));
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not get DXGI factory");

				return false;
			}

			// get DXGI output used (the monitor)
			// None on the software adapter or a second card without a monitor: it can still present.
			if (FAILED(Adapter->EnumOutputs(0, &Output)))
				Output = NULL;

			// Preparing for swap chain creation
			::ZeroMemory(&present, sizeof(DXGI_SWAP_CHAIN_DESC));
			// Not FLIP_DISCARD: createScreenShot() reads the presented buffer back.
			present.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			present.BufferCount = 2;
			// Not D3DColorFormat, which render targets of unspecified format also use.
			present.BufferDesc.Format = getSwapchainBufferFormat(ESCS_SRGB_NONLINEAR);
			present.BufferDesc.Width = Params.WindowSize.Width;
			present.BufferDesc.Height = Params.WindowSize.Height;
			present.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			//present.BufferUsage |= DXGI_USAGE_SHADER_INPUT;
			present.SampleDesc.Count = 1;
			present.SampleDesc.Quality = 0;
			present.OutputWindow = (HWND)Params.WindowId;

			if (Params.Vsync)
				present.BufferDesc.RefreshRate.Numerator = 60;
			else
				present.BufferDesc.RefreshRate.Numerator = 0;

			present.BufferDesc.RefreshRate.Denominator = 1;
			// Always windowed: the device changes the display mode and covers the monitor for
			// fullscreen, so every driver shares one path (no DXGI exclusive state).
			present.Windowed = TRUE;

			BOOL allowTearing = FALSE;
			TearingSupported = DXGIFactory && SUCCEEDED(DXGIFactory->CheckFeatureSupport(
				DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))) && allowTearing;

			// The largest supported count not above the one asked for, colour and depth alike.
			EvaluateBestDepthFormat();
			for (UINT samples = 2; samples <= 32 && samples <= Params.AntiAlias; samples *= 2)
			{
				UINT colorLevels = 0, depthLevels = 0;
				if (SUCCEEDED(Device->CheckMultisampleQualityLevels(present.BufferDesc.Format, samples, &colorLevels)) && colorLevels &&
					SUCCEEDED(Device->CheckMultisampleQualityLevels(DepthStencilFormat, samples, &depthLevels)) && depthLevels)
					BackBufferSamples = samples;
			}

			DXGIDevice->Release();
			if (!createSwapChain())
				return false;

			resizeBackBuffers(core::dimension2d<u32>(present.BufferDesc.Width, present.BufferDesc.Height), Params.ColorSpace);

			// Get default render target
			if (!createBackBufferView())
				return false;

			// set exposed data
			ExposedData.D3D11.D3DDev11 = Device;
			ExposedData.D3D11.HWnd = hwnd;

			// creating depth buffer
			DefaultDepthBuffer = createDepthStencilView(ScreenSize, getColorFormatFromD3DFormat(DepthStencilFormat), BackBufferSamples);

			if (!BridgeCalls)
				BridgeCalls = new CD3D11CallBridge(Device, this);

			// init creates vertex descriptors based on the driver for built-in vertex structures.
			createVertexDescriptors();

			// init states description
			BlendDesc.reset();
			RasterizerDesc.reset();
			DepthStencilDesc.reset();
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
				SamplerDesc[i].reset();

			// Init dynamic buffers
			reallocateDynamicBuffers(32768 * sizeof(S3DVertexTangents), 32768 * sizeof(int));

			// With all DX 11 objects created, init driver states
			// Create a texture that will be used when material textures are NULL
			// 1x1 texture, opaque White.
			u32 data = 0xffffffff;
			IImage* image = this->createImageFromData(ECF_A8R8G8B8, core::dimension2du(1, 1), &data, false);
			NullTexture = static_cast<CD3D11Texture*>(this->addTexture("NullTexture", image));	// DO NOT DROP THIS POINTER (only drop with getTexture)
			NullTexture->grab();
			image->drop();

			// Set render targets
			setRenderTarget(0, true, true, SColor(0, 0, 0, 0), 0);

			// set fog mode
			setFog(FogColor, EFT_FOG_EXP, FogStart, FogEnd, FogDensity, PixelFog, RangeFog);

			ResetRenderStates = true;

			// create materials
			createMaterialRenderers();

			DriverAttributes->setAttribute("MaxTextures", (s32)MaxTextureUnits);
			DriverAttributes->setAttribute("MaxSupportedTextures", (s32)MaxTextureUnits);
			DriverAttributes->setAttribute("MaxLights", (s32)MaxActiveLights);
			DriverAttributes->setAttribute("MaxAnisotropy", (s32)D3D11_MAX_MAXANISOTROPY);
			DriverAttributes->setAttribute("MaxUserClipPlanes", (s32)MaxUserClipPlanes);
			DriverAttributes->setAttribute("MaxMultipleRenderTargets", D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT);
			DriverAttributes->setAttribute("MaxIndices", (s32)getMaximalPrimitiveCount());
			DriverAttributes->setAttribute("MaxTextureSize", (s32)getMaxTextureSize().Width);
			DriverAttributes->setAttribute("MaxTextureLODBias", (s32)SamplerDesc->MipLODBias);
			DriverAttributes->setAttribute("Version", Params.DriverType == EDT_DIRECT3D11 ? 110 : 101);
			DriverAttributes->setAttribute("ShaderLanguageVersion", Params.DriverType == EDT_DIRECT3D11 ? 50 : 40);
			DriverAttributes->setAttribute("ShaderModel", queryFeature(EVDF_PIXEL_SHADER_5_0) ? 50 : (queryFeature(EVDF_PIXEL_SHADER_4_1) ? 41 : 40));
			// The D3D11.x additions, see doc/d3d11-feature-api.md.
			DriverAttributes->setAttribute("LogicOpOnUnorm", queryFeature(EVDF_LOGIC_OP) && formatSupportsLogicOp(D3DColorFormat));
			D3D11_FEATURE_DATA_DOUBLES doubles = {};
			DriverAttributes->setAttribute("ShaderFloat64", SUCCEEDED(Device->CheckFeatureSupport(D3D11_FEATURE_DOUBLES,
				&doubles, sizeof(doubles))) && doubles.DoublePrecisionFloatShaderOps);
			DriverAttributes->setAttribute("TiledResourcesTier", (s32)FeatureOptions2.TiledResourcesTier);
			DriverAttributes->setAttribute("ConservativeRasterizationTier", (s32)FeatureOptions2.ConservativeRasterizationTier);
			DriverAttributes->setAttribute("AntiAlias", BackBufferSamples > 1 ? (s32)BackBufferSamples : 0);

			// clear textures
			disableTextures();
			return  true;
		}

		//! Create occlusion query.
		/** Use node for identification and mesh for occlusion test. */
		void CD3D11Driver::addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, const scene::IMesh* mesh)
		{
			if (!queryFeature(EVDF_OCCLUSION_QUERY))
				return;

			CNullDriver::addOcclusionQuery(node, mesh);

			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if ((index != -1) && (OcclusionQueries[index].PID == NULL))
			{
				D3D11_QUERY_DESC desc;
				desc.Query = D3D11_QUERY_OCCLUSION;
				desc.MiscFlags = 0;
				Device->CreateQuery(&desc, reinterpret_cast<ID3D11Query**>(&OcclusionQueries[index].PID));

				ID3D11Predicate*& predicate = Predicates[node.get()];
				desc.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
				if (!predicate && FAILED(Device->CreatePredicate(&desc, &predicate)))
					predicate = NULL;
			}
		}

		//! Return query result.
		/** Return value is the number of visible pixels/fragments.
		The value is a safe approximation, i.e. can be larger than the
		actual value of pixels. */
		u32 CD3D11Driver::getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const
		{
			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
				return OcclusionQueries[index].Result;
			else
				return ~0;
		}

		//! Remove occlusion query.
		void CD3D11Driver::removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node)
		{
			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
			{
				if (OcclusionQueries[index].PID != 0)
					reinterpret_cast<ID3D11Query*>(OcclusionQueries[index].PID)->Release();
				const auto predicate = Predicates.find(node.get());
				if (predicate != Predicates.end())
				{
					if (CurrentPredicate == predicate->second)
						CurrentPredicate = NULL;
					if (predicate->second)
						predicate->second->Release();
					Predicates.erase(predicate);
				}
				CNullDriver::removeOcclusionQuery(node);
			}
		}

		//! Run occlusion query. Draws mesh stored in query.
		/** If the mesh shall not be rendered visible, use
		overrideMaterial to disable the color and depth buffer. */
		void CD3D11Driver::runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible)
		{
			if (!node)
				return;

			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
			{
				const auto found = Predicates.find(node.get());
				ID3D11Predicate* const predicate = found != Predicates.end() ? found->second : NULL;

				if (OcclusionQueries[index].PID)
					Context->Begin(reinterpret_cast<ID3D11Query*>(OcclusionQueries[index].PID));
				if (predicate)
					Context->Begin(predicate);

				CNullDriver::runOcclusionQuery(node, visible);

				if (predicate)
					Context->End(predicate);
				if (OcclusionQueries[index].PID)
					Context->End(reinterpret_cast<ID3D11Query*>(OcclusionQueries[index].PID));
			}
		}

		//! Update occlusion query. Retrieves results from GPU.
		/** If the query shall not block, set the flag to false.
		Update might not occur in this case, though */
		void CD3D11Driver::updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block)
		{
			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			if (index != -1)
			{
				// not yet started
				if (OcclusionQueries[index].Run == u32(~0))
					return;

				// D3D11_QUERY_OCCLUSION rend un UINT64, mais SOccQuery::Result est un u32 (4 octets)
				// suivi IMMEDIATEMENT de SOccQuery::Run. Ecrire directement dans &Result en annoncant
				// sizeof(u64) faisait deborder GetData() de 4 octets sur Run, ecrasant au passage son
				// sentinelle "jamais lancee" (0xffffffff). On passe donc par un u64 local, puis on
				// convertit -- meme forme que CD3D9Driver, qui lit dans un temporaire avant d'affecter
				// Result.
				bool available = block;
				u64 pixelsVisible = 0;
				const UINT size = sizeof(u64);
				if (!block)
					available = (Context->GetData(reinterpret_cast<ID3D11Query*>(OcclusionQueries[index].PID), &pixelsVisible, size, 0) == S_OK);
				else
				{
					const u64 waitStart = profile::on() ? profile::nowNs() : 0;
					do
					{
						HRESULT hr = Context->GetData(reinterpret_cast<ID3D11Query*>(OcclusionQueries[index].PID), &pixelsVisible, size, 0);
						available = (hr == S_OK);
						if (hr != S_FALSE)
							break;
					} while (!available);
					if (waitStart)
						profile::syncWait(EDSS_OTHER, profile::nowNs() - waitStart);
				}

				if (available)
					OcclusionQueries[index].Result = static_cast<u32>(pixelsVisible);
			}
		}

		//! Create a named GPU timer.
		void CD3D11Driver::addGpuTimer(const core::stringc& name)
		{
			if (!queryFeature(EVDF_GPU_TIMER))
				return;

			CNullDriver::addGpuTimer(name);
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if ((index != -1) && (GpuTimers[index].PID == NULL))
				GpuTimers[index].PID = new SGpuTimerD3D11();
		}

		//! Remove a GPU timer.
		void CD3D11Driver::removeGpuTimer(const core::stringc& name)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index != -1)
			{
				SGpuTimerD3D11* data = reinterpret_cast<SGpuTimerD3D11*>(GpuTimers[index].PID);
				if (data)
				{
					releaseGpuTimerQueries(*data);
					delete data;
				}
				CNullDriver::removeGpuTimer(name);
			}
		}

		void CD3D11Driver::releaseGpuTimerQueries(SGpuTimerD3D11& timer)
		{
			for (SGpuTimerD3D11::Slot& slot : timer.Slots)
			{
				if (slot.Start) slot.Start->Release();
				if (slot.End) slot.End->Release();
				slot = SGpuTimerD3D11::Slot();
			}
		}

		CD3D11Driver::SGpuTimerD3D11* CD3D11Driver::getGpuTimerData(u32 index)
		{
			return index < GpuTimers.size() ? reinterpret_cast<SGpuTimerD3D11*>(GpuTimers[index].PID) :
				&IdTimers[index - GpuTimers.size()];
		}

		void CD3D11Driver::storeGpuTimerResult(u32 index, f64 seconds)
		{
			if (index < GpuTimers.size())
			{
				GpuTimers[index].Result = static_cast<f32>(seconds * 1000.0);
				return;
			}
			IdTimerResults[index - GpuTimers.size()] = static_cast<u64>(seconds * 1000000000.0);
			IdTimerValid[index - GpuTimers.size()] = true;
		}

		//! Remove all GPU timers.
		void CD3D11Driver::removeAllGpuTimers()
		{
			for (s32 i = GpuTimers.size() - 1; i >= 0; --i)
				removeGpuTimer(GpuTimers[i].Name);
		}

		//! Lazily create the disjoint-timestamp ring; needs Device, unavailable at construction.
		void CD3D11Driver::ensureGpuDisjointQueries()
		{
			if (GpuDisjointQueriesCreated || !Device)
				return;
			D3D11_QUERY_DESC desc;
			desc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
			desc.MiscFlags = 0;
			for (u32 i = 0; i < SGpuTimerD3D11::RingSize; ++i)
				Device->CreateQuery(&desc, &GpuDisjointQueries[i]);
			GpuDisjointQueriesCreated = true;
		}

		//! Start timing name. D3D11_QUERY_TIMESTAMP only supports End(), never Begin().
		void CD3D11Driver::beginGpuTimer(const core::stringc& name)
		{
			if (!queryFeature(EVDF_GPU_TIMER))
				return;
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SGpuTimerD3D11* data = reinterpret_cast<SGpuTimerD3D11*>(GpuTimers[index].PID);
			if (!data)
				return;

			// A previous begin was never matched by an end (double-begin) -- drop it rather
			// than let it linger and be mistaken for a fresh one once the ring reuses its slot.
			if (data->OpenSlot != -1)
			{
				SGpuTimerD3D11::Slot& stale = data->Slots[data->OpenSlot];
				stale.BeginIssued = false;
				stale.EndIssued = false;
			}

			stampGpuTimerStart(*data);
		}

		void CD3D11Driver::stampGpuTimerStart(SGpuTimerD3D11& timer)
		{
			SGpuTimerD3D11::Slot& slot = timer.Slots[GpuTimerWriteSlot];
			if (!slot.Start)
			{
				D3D11_QUERY_DESC desc; desc.Query = D3D11_QUERY_TIMESTAMP; desc.MiscFlags = 0;
				if (FAILED(Device->CreateQuery(&desc, &slot.Start)))
					slot.Start = nullptr;
			}
			if (slot.Start)
				Context->End(slot.Start);
			slot.BeginIssued = slot.Start != nullptr;
			slot.EndIssued = false;
			timer.OpenSlot = (s32)GpuTimerWriteSlot;
		}

		void CD3D11Driver::stampGpuTimerEnd(SGpuTimerD3D11& timer)
		{
			SGpuTimerD3D11::Slot& slot = timer.Slots[GpuTimerWriteSlot];
			if (!slot.End)
			{
				D3D11_QUERY_DESC desc; desc.Query = D3D11_QUERY_TIMESTAMP; desc.MiscFlags = 0;
				if (FAILED(Device->CreateQuery(&desc, &slot.End)))
					slot.End = nullptr;
			}
			if (slot.End)
				Context->End(slot.End);
			slot.EndIssued = slot.End != nullptr;
			timer.OpenSlot = -1;
		}

		//! Stop timing name. Drops the sample instead of a mismatched End() -- see OpenSlot.
		void CD3D11Driver::endGpuTimer(const core::stringc& name)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SGpuTimerD3D11* data = reinterpret_cast<SGpuTimerD3D11*>(GpuTimers[index].PID);
			if (!data)
				return;

			// Only close a begin still open in THIS ring slot: a begin from a different scene
			// (ring already advanced), or one already ended, is dropped rather than mismatched.
			if (data->OpenSlot != (s32)GpuTimerWriteSlot)
				return;

			stampGpuTimerEnd(*data);
		}

		//! Drops slot's in-flight samples (disjoint + every timer's pair) instead of waiting on them.
		void CD3D11Driver::invalidateGpuTimerSlot(u32 slot)
		{
			for (u32 i = 0; i < getGpuTimerCount(); ++i)
			{
				SGpuTimerD3D11* data = getGpuTimerData(i);
				if (!data)
					continue;
				if (data->OpenSlot == (s32)slot)
					data->OpenSlot = -1;
				data->Slots[slot].BeginIssued = false;
				data->Slots[slot].EndIssued = false;
			}
			GpuTimerSlotInFlight[slot] = false;
			StatsInFlight[slot] = false;
		}

		//! Resolve every timer's slot against slot's disjoint query, dropping an unpaired begin/end.
		void CD3D11Driver::drainGpuTimerSlot(u32 slot, bool block)
		{
			if (!GpuDisjointQueries[slot])
				return;

			// Bounded even when block==true: occlusion's own updateOcclusionQuery(block=true)
			// spins unbounded on GetData, but a query with no matching End() would spin forever.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);

			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjointData;
			HRESULT hr;
			if (block)
			{
				do { hr = Context->GetData(GpuDisjointQueries[slot], &disjointData, sizeof(disjointData), 0); }
				while (hr == S_FALSE && std::chrono::steady_clock::now() < deadline);
			}
			else
				hr = Context->GetData(GpuDisjointQueries[slot], &disjointData, sizeof(disjointData), D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (hr != S_OK)
				return; // not ready, or gave up: every timer here keeps its previous Result

			// The disjoint query resolves before the GPU reaches late-frame stamps: keep the slot until all are in.
			if (!block)
			{
				for (u32 i = 0; i < getGpuTimerCount(); ++i)
				{
					SGpuTimerD3D11* data = getGpuTimerData(i);
					if (!data || !data->Slots[slot].BeginIssued || !data->Slots[slot].EndIssued)
						continue;
					if (Context->GetData(data->Slots[slot].End, NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
						return;
				}
			}
			if (StatsInFlight[slot])
			{
				D3D11_QUERY_DATA_PIPELINE_STATISTICS stats = {};
				do { hr = Context->GetData(StatsQueries[slot], &stats, sizeof(stats), block ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH); }
				while (block && hr == S_FALSE && std::chrono::steady_clock::now() < deadline);
				if (hr == S_FALSE)
					return;
				if (hr == S_OK)
				{
					LastStats.VerticesIn = stats.IAVertices;
					LastStats.PrimitivesIn = stats.IAPrimitives;
					LastStats.VertexShaderInvocations = stats.VSInvocations;
					LastStats.GeometryShaderInvocations = stats.GSInvocations;
					LastStats.GeometryShaderPrimitives = stats.GSPrimitives;
					LastStats.RasterizedPrimitives = stats.CPrimitives;
					LastStats.PixelShaderInvocations = stats.PSInvocations;
					LastStats.ComputeShaderInvocations = stats.CSInvocations;
					StatsValid = true;
				}
				StatsInFlight[slot] = false;
			}
			GpuTimerSlotInFlight[slot] = false;

			for (u32 i = 0; i < getGpuTimerCount(); ++i)
			{
				SGpuTimerD3D11* data = getGpuTimerData(i);
				if (!data)
					continue;
				SGpuTimerD3D11::Slot& s = data->Slots[slot];
				if (!s.BeginIssued || !s.EndIssued)
					continue;
				s.BeginIssued = false;
				s.EndIssued = false;
				if (disjointData.Disjoint)
					continue;

				UINT64 start = 0, end = 0;
				HRESULT hrS, hrE;
				if (block)
				{
					do { hrS = Context->GetData(s.Start, &start, sizeof(start), 0); }
					while (hrS == S_FALSE && std::chrono::steady_clock::now() < deadline);
					do { hrE = Context->GetData(s.End, &end, sizeof(end), 0); }
					while (hrE == S_FALSE && std::chrono::steady_clock::now() < deadline);
				}
				else
				{
					hrS = Context->GetData(s.Start, &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH);
					hrE = Context->GetData(s.End, &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH);
				}
				if ((hrS == S_OK) && (hrE == S_OK) && (end >= start) && disjointData.Frequency)
					storeGpuTimerResult(i, (end - start) / static_cast<f64>(disjointData.Frequency));
			}
		}

		//! Update timer. Retrieves its result from the GPU.
		void CD3D11Driver::updateGpuTimer(const core::stringc& name, bool block)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SGpuTimerD3D11* data = reinterpret_cast<SGpuTimerD3D11*>(GpuTimers[index].PID);
			if (!data)
				return;
			// Oldest to newest: if two slots resolve in this same call, the newest one's Result
			// is written last and wins, instead of an index-order scan clobbering it with stale data.
			for (u32 n = 0; n < SGpuTimerD3D11::RingSize; ++n)
			{
				const u32 i = (GpuTimerWriteSlot + 1 + n) % SGpuTimerD3D11::RingSize;
				if (data->Slots[i].BeginIssued && data->Slots[i].EndIssued)
					drainGpuTimerSlot(i, block);
			}
		}

		//! Update all GPU timers, retrieving results from GPU.
		void CD3D11Driver::updateAllGpuTimers(bool block)
		{
			// Oldest to newest, same reason as updateGpuTimer.
			for (u32 n = 0; n < SGpuTimerD3D11::RingSize; ++n)
				drainGpuTimerSlot((GpuTimerWriteSlot + 1 + n) % SGpuTimerD3D11::RingSize, block);
		}

		//! Return timer result, in milliseconds of GPU time.
		f32 CD3D11Driver::getGpuTimerResult(const core::stringc& name) const
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			return index != -1 ? GpuTimers[index].Result : 0.f;
		}

		void CD3D11Driver::beginTimer(u32 id)
		{
			// Without an open disjoint query there is no scene, or this is a deferred context.
			if (id >= EMCS_MAX_TIMER_QUERIES || GpuDisjointOpenSlot == -1)
				return;
			if (IdTimers.empty())
				IdTimers.resize(EMCS_MAX_TIMER_QUERIES);
			if (IdTimers[id].Slots[GpuTimerWriteSlot].BeginIssued)
			{
				if (!WarnedTimerReuse)
					os::Printer::log("CD3D11Driver::beginTimer: a timer id was begun twice in one frame, "
						"the second pair is ignored", ELL_WARNING);
				WarnedTimerReuse = true;
				return;
			}
			stampGpuTimerStart(IdTimers[id]);
		}

		void CD3D11Driver::endTimer(u32 id)
		{
			if (id < IdTimers.size() && GpuDisjointOpenSlot != -1 && IdTimers[id].OpenSlot == GpuDisjointOpenSlot)
				stampGpuTimerEnd(IdTimers[id]);
		}

		bool CD3D11Driver::getTimerResult(u32 id, u64& nanoseconds) const
		{
			if (id >= EMCS_MAX_TIMER_QUERIES || !IdTimerValid[id])
				return false;
			nanoseconds = IdTimerResults[id];
			return true;
		}

		bool CD3D11Driver::getPipelineStatistics(SPipelineStatistics& out) const
		{
			StatsArmed = true; // from the next beginScene() on
			if (!StatsValid)
				return false;
			out = LastStats;
			return true;
		}

		void CD3D11Driver::endStatistics()
		{
			if (!StatsOpen)
				return;
			Context->End(StatsQueries[GpuTimerWriteSlot]);
			StatsOpen = false;
		}

		void CD3D11Driver::beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node)
		{
			if (CurrentPredicate || !node || !queryFeature(EVDF_PREDICATION))
				return;
			// A node whose query never ran draws normally: its predicate has no value yet.
			const s32 index = OcclusionQueries.linear_search(SOccQuery(node));
			const auto predicate = Predicates.find(node.get());
			if (index != -1 && OcclusionQueries[index].Run != u32(~0) && predicate != Predicates.end())
				CurrentPredicate = predicate->second;
		}

		void CD3D11Driver::endPredicatedDraws()
		{
			CurrentPredicate = NULL;
		}

		namespace
		{
			//! Skips the draw issued in its lifetime when the predicate's query saw no sample.
			struct SPredicatedDraw
			{
				SPredicatedDraw(ID3D11DeviceContext* context, ID3D11Predicate* predicate)
					: Context(predicate ? context : NULL)
				{
					if (Context)
						Context->SetPredication(predicate, FALSE);
				}
				~SPredicatedDraw()
				{
					if (Context)
						Context->SetPredication(NULL, FALSE);
				}
				ID3D11DeviceContext* const Context;
			};
		}

		void CD3D11Driver::beginDebugEvent(const core::stringc& name)
		{
			// Recording a deferred context swaps Context; the annotation belongs to the immediate one.
			if (!Annotation || SavedImmediateContext)
				return;
			const core::stringw wide(name.c_str());
			Annotation->BeginEvent(wide.c_str());
		}

		void CD3D11Driver::endDebugEvent()
		{
			if (!Annotation || SavedImmediateContext)
				return;
			Annotation->EndEvent();
		}

		bool CD3D11Driver::areDebugEventsActive() const
		{
			return DebugEventsActive && !SavedImmediateContext;
		}

		//! applications must call this method before performing any rendering. returns false if failed.
		bool CD3D11Driver::beginScene(bool backBuffer, bool zBuffer, SColor color,
			const SExposedVideoData& videoData, core::rect<s32>* sourceRect)
		{
			waitForNextFrame();
			CNullDriver::beginScene(backBuffer, zBuffer, color, videoData, sourceRect);

			ensureGpuDisjointQueries();

			if (!Annotation && Context && !SavedImmediateContext)
				Context->QueryInterface(__uuidof(ID3DUserDefinedAnnotation), reinterpret_cast<void**>(&Annotation));
			DebugEventsActive = Annotation && Annotation->GetStatus();

			// Re-entered without endScene() (double beginScene, or back-to-back SceneEnd()+
			// SceneBegin() finding one open) -- close and drop it, never leave it unended.
			if (GpuDisjointOpenSlot != -1)
			{
				endStatistics();
				if (GpuDisjointQueries[GpuDisjointOpenSlot])
					Context->End(GpuDisjointQueries[GpuDisjointOpenSlot]);
				invalidateGpuTimerSlot((u32)GpuDisjointOpenSlot);
				GpuDisjointOpenSlot = -1;
			}

			GpuTimerWriteSlot = (GpuTimerWriteSlot + 1) % SGpuTimerD3D11::RingSize;
			if (GpuTimerSlotInFlight[GpuTimerWriteSlot])
			{
				// Non-blocking: one poll, then drop rather than wait -- a hang here would stall
				// every frame the GPU falls more than RingSize frames behind.
				drainGpuTimerSlot(GpuTimerWriteSlot, false);
				if (GpuTimerSlotInFlight[GpuTimerWriteSlot])
					invalidateGpuTimerSlot(GpuTimerWriteSlot);
			}
			if (GpuDisjointQueries[GpuTimerWriteSlot])
			{
				Context->Begin(GpuDisjointQueries[GpuTimerWriteSlot]);
				GpuTimerSlotInFlight[GpuTimerWriteSlot] = true;
				GpuDisjointOpenSlot = (s32)GpuTimerWriteSlot;
				if (StatsArmed)
				{
					ID3D11Query*& stats = StatsQueries[GpuTimerWriteSlot];
					const D3D11_QUERY_DESC desc = { D3D11_QUERY_PIPELINE_STATISTICS, 0 };
					if (!stats && FAILED(Device->CreateQuery(&desc, &stats)))
						stats = NULL;
					if (stats)
					{
						Context->Begin(stats);
						StatsOpen = StatsInFlight[GpuTimerWriteSlot] = true;
					}
				}
			}
			CurrentPredicate = NULL;
			beginGpuTimer(GPU_TIMER_WHOLE_FRAME);

			// Present() unbinds the back buffer of a flip-model swapchain; every frame starts on it, as on D3D12.
			if (DefaultBackBuffer && !SavedImmediateContext)
				setRenderTarget(static_cast<video::ITexture*>(0), false, false, color, 0);

			if (backBuffer && DefaultBackBuffer)
			{
				SColorf fCol(color);
				FLOAT c[4] = { fCol.r, fCol.g, fCol.b, fCol.a };		// don't swizzle clear color for default back buffer
				Context->ClearRenderTargetView(DefaultBackBuffer, c);
			}

			UINT flags = 0;

			if (zBuffer)
				flags |= D3D11_CLEAR_DEPTH;

			if (Params.Stencilbuffer)
				flags |= D3D11_CLEAR_STENCIL;

			if (flags && DefaultDepthBuffer)
			{
				Context->ClearDepthStencilView(DefaultDepthBuffer->dsView, flags, 0.0f, 0);
			}

			SceneOpen = true;
			return true;
		}

		//! Copies validation-layer output into the log; a no-op unless the debug layer is on.
		static void drainD3D11DebugMessages(ID3D11Device* device)
		{
			if (!device)
				return;
			ID3D11InfoQueue* queue = NULL;
			if (FAILED(device->QueryInterface(__uuidof(ID3D11InfoQueue), reinterpret_cast<void**>(&queue))) || !queue)
				return;
			const UINT64 count = queue->GetNumStoredMessages();
			for (UINT64 i = 0; i < count; ++i)
			{
				SIZE_T len = 0;
				if (FAILED(queue->GetMessage(i, NULL, &len)) || !len)
					continue;
				std::vector<char> storage(len);
				D3D11_MESSAGE* msg = reinterpret_cast<D3D11_MESSAGE*>(storage.data());
				if (SUCCEEDED(queue->GetMessage(i, msg, &len)) && msg->pDescription)
				{
					core::stringc line = "D3D11 validation: ";
					line += msg->pDescription;
					os::Printer::log(line.c_str(),
						msg->Severity <= D3D11_MESSAGE_SEVERITY_ERROR ? ELL_ERROR : ELL_WARNING);
				}
			}
			queue->ClearStoredMessages();
			queue->Release();
		}

		//! Drops expired entries from a hardware buffer list.
		static void compactHardwareBuffers(std::vector<std::weak_ptr<CD3D11HardwareBuffer>>& buffers)
		{
			buffers.erase(std::remove_if(buffers.begin(), buffers.end(),
				[](const std::weak_ptr<CD3D11HardwareBuffer>& b) { return b.expired(); }), buffers.end());
		}

		//! Appends without a free-slot scan; compacts only when the append would reallocate.
		static void appendHardwareBuffer(std::vector<std::weak_ptr<CD3D11HardwareBuffer>>& buffers,
			const std::shared_ptr<CD3D11HardwareBuffer>& buffer)
		{
			if (buffers.size() == buffers.capacity())
			{
				compactHardwareBuffers(buffers);
				// keep at least half the capacity free so compaction stays amortized O(1)
				const size_t grown = buffers.capacity() * 2;
				if (buffers.size() * 2 > buffers.capacity() || grown < 64)
					buffers.reserve(grown < 64 ? 64 : grown);
			}
			buffers.push_back(buffer);
		}

		//! applications must call this method after performing any rendering. returns false if failed.
		bool CD3D11Driver::endScene()
		{
			endGpuTimer(GPU_TIMER_WHOLE_FRAME);
			endStatistics();
			// Only End() a disjoint query this driver knows is open -- never one beginScene()
			// already closed itself (re-entry recovery) or never opened.
			if (GpuDisjointOpenSlot == (s32)GpuTimerWriteSlot && GpuDisjointQueries[GpuTimerWriteSlot])
			{
				Context->End(GpuDisjointQueries[GpuTimerWriteSlot]);
				GpuDisjointOpenSlot = -1;
			}

			// polls updateAllOcclusionQueries(false)/updateAllGpuTimers(false)
			CNullDriver::endScene();

			if (!SwapChain)
				return false;
			HRESULT hr = S_OK;

			if (MultisampledBackBuffer)
			{
				ID3D11Texture2D* buffer = NULL;
				if (SUCCEEDED(SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer))))
				{
					Context->ResolveSubresource(buffer, 0, MultisampledBackBuffer, 0, getSwapchainBufferFormat(SwapchainColorSpace));
					buffer->Release();
				}
			}

			const u64 presentStart = profile::on() ? profile::nowNs() : 0;
			hr = SwapChain->Present(Params.Vsync ? 1 : 0,
				(TearingSupported && !Params.Vsync) ? DXGI_PRESENT_ALLOW_TEARING : 0);
			FrameLatency.presented();
			SceneOpen = false;
			if (presentStart)
			{
				const u64 dt = profile::nowNs() - presentStart;
				profile::add(profile::Counters.PresentCalls, 1);
				profile::add(profile::Counters.PresentNs, dt);
				profile::raiseMax(profile::Counters.PresentMaxNs, dt);
				if (dt > PresentLongNsThreshold)
				{
					profile::add(profile::Counters.PresentLong, 1);
					profile::add(profile::Counters.PresentLongNs, dt);
				}
			}

			revertTempHWBuffers();
			drainD3D11DebugMessages(Device);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not present frame to screen");
				logFormatError(Device->GetDeviceRemovedReason(), "device removed because");
				return false;
			}
			HasPresentedFrame = true;
			compactHardwareBuffers(HardwareBuffer);
			if (ResizePending)
			{
				ResizePending = false;
				applyResize(PendingResize);
			}
			if (ColorSpacePending)
			{
				ColorSpacePending = false;
				setSwapchainColorSpace(PendingColorSpace);
			}
			if (PendingFrameLatency >= 0)
				setMaxFrameLatency(PendingFrameLatency);
			return true;
		}

		bool CD3D11Driver::queryFeature(E_VIDEO_DRIVER_FEATURE feature) const
		{
			if (!FeatureEnabled[feature])
				return false;

			switch (feature)
			{
			case EVDF_MULTIPLE_RENDER_TARGETS:
				return DriverType == D3D_DRIVER_TYPE_HARDWARE;

			case EVDF_MRT_BLEND:
			case EVDF_MRT_COLOR_MASK:
			case EVDF_ALPHA_TO_COVERAGE:
			case EVDF_MRT_BLEND_FUNC:
			case EVDF_TEXTURE_NSQUARE:
			case EVDF_VERTEX_BUFFER_OBJECT:
			case EVDF_COLOR_MASK:
			case EVDF_RENDER_TO_TARGET:
			case EVDF_MULTITEXTURE:
			case EVDF_BILINEAR_FILTER:
			case EVDF_TEXTURE_NPOT:
			case EVDF_HLSL:
			case EVDF_MIP_MAP:
			case EVDF_MIP_MAP_AUTO_UPDATE:
			case EVDF_TEXTURE_MULTISAMPLING:
			case EVDF_TEXTURE_ARRAY:
			case EVDF_TEXTURE_COMPRESSED_DXT:
			case EVDF_FRAMEBUFFER_OBJECT:
			case EVDF_HARDWARE_TL:
			case EVDF_POLYGON_OFFSET:
			case EVDF_STENCIL_STATE:
			case EVDF_BLEND_OPERATIONS:
			case EVDF_BLEND_SEPARATE:
			case EVDF_SCISSOR:
			case EVDF_TEXTURE_REGIONS:
			case EVDF_VIDEO_MEMORY_INFO:
			case EVDF_FENCES:
			case EVDF_RENDER_PASS:
			case EVDF_TEXTURE_VIEWS:
			case EVDF_LAYERED_RENDERING:
			// Vertex and pixel targets below 4.0 are compiled as 5.0.
			case EVDF_VERTEX_SHADER_1_1:
			case EVDF_VERTEX_SHADER_2_0:
			case EVDF_VERTEX_SHADER_3_0:
			case EVDF_PIXEL_SHADER_1_1:
			case EVDF_PIXEL_SHADER_1_2:
			case EVDF_PIXEL_SHADER_1_3:
			case EVDF_PIXEL_SHADER_1_4:
			case EVDF_PIXEL_SHADER_2_0:
			case EVDF_PIXEL_SHADER_3_0:
				return true;

			case EVDF_STENCIL_BUFFER:
				return Params.Stencilbuffer;

			case EVDF_TEXTURE_MATRIX: // read by no renderer
				return false;

			case EVDF_VERTEX_SHADER_4_0:
			case EVDF_PIXEL_SHADER_4_0:
			case EVDF_GEOMETRY_SHADER:
			case EVDF_GEOMETRY_SHADER_4_0:
				return FeatureLevel >= D3D_FEATURE_LEVEL_10_0;

			case EVDF_VERTEX_SHADER_4_1:
			case EVDF_PIXEL_SHADER_4_1:
			case EVDF_GEOMETRY_SHADER_4_1:
			case EVDF_MULTISAMPLE_TEXTURES:
				return FeatureLevel >= D3D_FEATURE_LEVEL_10_1;

			case EVDF_VERTEX_SHADER_5_0:
			case EVDF_PIXEL_SHADER_5_0:
			case EVDF_GEOMETRY_SHADER_5_0:
			case EVDF_COMPUTING_SHADER_5_0:
			case EVDF_BOUND_COMPUTE_PIPELINE:
			case EVDF_GRAPHICS_BUFFERS:
			case EVDF_TYPED_BUFFERS:
			case EVDF_READ_ONLY_DEPTH:
				return FeatureLevel >= D3D_FEATURE_LEVEL_11_0;

			case EVDF_COMPUTING_SHADER_4_0:
			case EVDF_COMPUTING_SHADER_4_1:
			{
				D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS opts;
				if (SUCCEEDED(Device->CheckFeatureSupport(D3D11_FEATURE_D3D10_X_HARDWARE_OPTIONS,
					&opts, sizeof(D3D11_FEATURE_DATA_D3D10_X_HARDWARE_OPTIONS))))
				{
					return opts.ComputeShaders_Plus_RawAndStructuredBuffers_Via_Shader_4_x != 0;
				}
				return false;
			}
			case EVDF_OCCLUSION_QUERY:
				return true;
			case EVDF_GPU_TIMER:
				return true;

			// --- The D3D11.x additions, see doc/d3d11-feature-api.md ---
			case EVDF_DEPTH_CLAMP: // below, DepthClipEnable has to be TRUE
			case EVDF_DUAL_SOURCE_BLEND:
				return FeatureLevel >= D3D_FEATURE_LEVEL_10_0;
			case EVDF_LOGIC_OP:
				return Device1 != NULL && FeatureOptions.OutputMergerLogicOp != 0;
			case EVDF_LAYER_FROM_VERTEX_SHADER:
				return FeatureOptions3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer != FALSE;
			case EVDF_CONSERVATIVE_RASTERIZATION:
				return Device3 != NULL && FeatureOptions2.ConservativeRasterizationTier != D3D11_CONSERVATIVE_RASTERIZATION_NOT_SUPPORTED;
			case EVDF_PIXEL_SHADER_STENCIL_REF:
				return FeatureOptions2.PSSpecifiedStencilRefSupported != 0;
			case EVDF_RASTERIZER_ORDERED_VIEWS:
				return FeatureOptions2.ROVsSupported != 0 && queryFeature(EVDF_PIXEL_SHADER_UAV);
			case EVDF_PIXEL_SHADER_UAV:
				return FeatureLevel >= D3D_FEATURE_LEVEL_11_0;
			case EVDF_PREDICATION:
				return true;
			case EVDF_TIMER_QUERY:
			case EVDF_FRAME_LATENCY:
			case EVDF_HDR_METADATA:
				return SwapChain != NULL; // a deferred context has no scene to time
			case EVDF_SHARED_TEXTURES:
			{
				Microsoft::WRL::ComPtr<ID3D11Device5> device; // fences
				return SwapChain != NULL && getDriverType() == EDT_DIRECT3D11 && SUCCEEDED(Device->QueryInterface(IID_PPV_ARGS(&device)));
			}
			case EVDF_TILED_RESOURCES:
				return Device2 != NULL && FeatureOptions2.TiledResourcesTier != D3D11_TILED_RESOURCES_NOT_SUPPORTED;
			case EVDF_NATIVE_DEFERRED_CONTEXT:
				return Params.DriverMultithreaded;
			case EVDF_MULTIPLE_VIEWPORTS:
				return FeatureLevel >= D3D_FEATURE_LEVEL_10_0; // SV_ViewportArrayIndex from a geometry shader
			case EVDF_MINMAX_FILTER:
				return FeatureOptions1.MinMaxFiltering != 0;
			case EVDF_DRAW_RANGE:
			case EVDF_INSTANCE_STEP_RATE:
				return FeatureLevel >= D3D_FEATURE_LEVEL_10_0;
			case EVDF_TESSELLATION:
			case EVDF_STREAM_OUTPUT_BUFFERS:
			case EVDF_MULTI_DRAW_INDIRECT:
				return FeatureLevel >= D3D_FEATURE_LEVEL_11_0;

			default:
				return false;
			}
		}

		//! sets transformation
		void CD3D11Driver::setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat)
		{
			Transformation3DChanged = true;
			Matrices[state] = mat;
		}

		bool CD3D11Driver::setActiveTexture(u32 stage, video::ITexture* texture)
		{
			if (texture && texture->getDriverType() != EDT_DIRECT3D11)
			{
				os::Printer::log("Fatal Error: Tried to set a texture not owned by this driver.", ELL_ERROR);
				return false;
			}

			// For 1st, 2nd stage, set NullTexture if texture is NULL
			CurrentTexture[stage] = (texture == NULL && stage == 0) ? NullTexture : texture;

			return true;
		}

		//! sets a material
		void CD3D11Driver::setMaterial(const SMaterial& material)
		{
			//os::Printer::log((irr::core::stringc(" set material id: ") += (int)material.MaterialType).c_str(), ELL_ERROR);
			Material = material;
			OverrideMaterial.apply(Material);

			// set textures
			for (u16 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				setActiveTexture(i, Material.getTexture(i));
				if (Material.TextureLayer[i].hasTextureMatrix())
				{

					setTransform((E_TRANSFORMATION_STATE)(ETS_TEXTURE_0 + i), Material.getTextureMatrix(i));
				}
			}
		}

		bool CD3D11Driver::bindMeshBuffer(const scene::IMeshBuffer* mb, CD3D11HardwareBuffer* instances, u32 instanceStride)
		{
			std::array<ID3D11Buffer*, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> vbuffers = {};
			std::array<u32, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> strides = {};
			std::array<UINT, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> offsets = {};

			//we lie to the user we are always using hardware buffers in dx11 it's much faster and avoid stalling the pipeline when writting to a buffer that needs to be used for rendering
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
			{
				if (instances && mb->getVertexDescriptor()->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
				{
					vbuffers[i] = instances->getBuffer();
					strides[i] = instanceStride;
					continue;
				}

				scene::IVertexBuffer* const buffer = mb->getVertexBuffer(i);
				if (!buffer || !buffer->getVertexCount())
					continue; // an indirect draw whose shader makes the vertices
				auto& hwBuff = buffer->getHardwareBuffer();
				if (!hwBuff)
					createHardwareBuffer(buffer);
				else if (hwBuff->isRequiredUpdate())
				{
					((CD3D11HardwareBuffer*)hwBuff.get())->setUploadDriver(this);
					hwBuff->update(buffer->getHardwareMappingHint(), buffer->getVertexCount() * buffer->getVertexSize(), buffer->getVertices());
				}
				strides[i] = buffer->getVertexSize();
				if (hwBuff)
					vbuffers[i] = ((CD3D11HardwareBuffer*)hwBuff.get())->getBuffer();
			}
			if (mb->getVertexBufferCount())
				Context->IASetVertexBuffers(0, mb->getVertexBufferCount(), vbuffers.data(), strides.data(), offsets.data());

			if (isIndexed(mb))
			{
				scene::IIndexBuffer* const indices = mb->getIndexBuffer();
				auto& hwBuff = indices->getHardwareBuffer();
				if (!hwBuff)
					createHardwareBuffer(indices);
				else if (hwBuff->isRequiredUpdate())
				{
					((CD3D11HardwareBuffer*)hwBuff.get())->setUploadDriver(this);
					hwBuff->update(indices->getHardwareMappingHint(), indices->getIndexCount() * indices->getIndexSize(), indices->getIndices());
				}
				if (!hwBuff)
					return false;
				Context->IASetIndexBuffer(((CD3D11HardwareBuffer*)hwBuff.get())->getBuffer(), indices->getType() == video::EIT_16BIT ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
			}
			else
				Context->IASetIndexBuffer(NULL, DXGI_FORMAT_R32_UINT, 0);

			if (!setRenderStates3DMode((CD3D11VertexDescriptor*)mb->getVertexDescriptor()) || Material.MaterialType < 0)
				return false;

			BridgeCalls->setInputLayout(mb->getVertexDescriptor(), getRendererFor(Material.MaterialType));
			return true;
		}

		void CD3D11Driver::unbindVertexBuffers(u32 count)
		{
			std::array<ID3D11Buffer*, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> vbuffers = {};
			std::array<UINT, D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT> zeros = {};
			if (count)
				Context->IASetVertexBuffers(0, count, vbuffers.data(), zeros.data(), zeros.data());
		}

		void CD3D11Driver::drawMeshBuffer(const scene::IMeshBuffer* mb)
		{
			if (!mb)
				return;

			CNullDriver::drawMeshBuffer(mb);

			u32 instanceVertexCount = 0;
			u32 drawVertexCount = 0;
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
			{
				const u32 count = mb->getVertexBuffer(i)->getVertexCount();
				if (count < 1)
					return;
				if (mb->getVertexDescriptor()->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
					instanceVertexCount = count * mb->getVertexDescriptor()->getInstancesPerRecord(i);
				else
					drawVertexCount = count;
			}

			if (!bindMeshBuffer(mb))
				return;
			renderArray(drawVertexCount, isIndexed(mb) ? mb->getIndexBuffer()->getIndexCount() : 0, mb->getPrimitiveType(), instanceVertexCount,
				mb->getVertexBuffer(0)->getBufferType() == scene::EBT_STREAM);
			unbindVertexBuffers(mb->getVertexBufferCount());
		}

		bool CD3D11Driver::drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range)
		{
			SDrawRange draw = range;
			if (!resolveDrawRange(mb, draw))
				return false;

			const bool drawn = bindMeshBuffer(mb) && bindDrawStates(mb->getPrimitiveType());
			if (drawn)
			{
				countPrimitives(mb, draw);
				if (profile::on())
					profile::add(profile::Counters.Draws, 1);
				const SPredicatedDraw predicated(Context, CurrentPredicate);
				if (isIndexed(mb))
					Context->DrawIndexedInstanced(draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.BaseVertex, draw.FirstInstance);
				else
					Context->DrawInstanced(draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.FirstInstance);
			}
			unbindVertexBuffers(mb->getVertexBufferCount());
			return drawn;
		}

		void CD3D11Driver::draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
			const void* indices, u32 primitiveCount,
			E_VERTEX_TYPE vType, scene::E_PRIMITIVE_TYPE pType,
			E_INDEX_TYPE iType)
		{
			if (!checkPrimitiveCount(primitiveCount))
				return;

			CNullDriver::draw2DVertexPrimitiveList(vertices, vertexCount, indices, primitiveCount, vType, pType, iType);

			if (!vertexCount || !primitiveCount)
				return;

			const u32 indexCount = getIndexCount(pType, primitiveCount);
			// copy vertices to dynamic buffers, if needed
			if (vertices || indices)
				uploadVertexData(vertices, vertexCount, indices, indexCount, vType, iType);

			// Bind textures and samplers
			BridgeCalls->setShaderResources(SamplerDesc, CurrentTexture);

			if (!bindRenderStates())
				return;

			// Bind input layout
			BridgeCalls->setInputLayout(getVertexDescriptor(vType), getRendererFor(Material.MaterialType));

			BridgeCalls->setPrimitiveTopology(getTopology(pType));

			if (profile::on())
				profile::add(profile::Counters.Draws, 1);
			const SPredicatedDraw predicated(Context, CurrentPredicate);
			// finally, draw
			if (pType == scene::EPT_POINTS || pType == scene::EPT_POINT_SPRITES)
				Context->Draw(vertexCount, 0);
			else if (vertexCount == 0)
				Context->DrawAuto();
			else
				Context->DrawIndexed(indexCount, 0, 0);
		}

		std::shared_ptr<video::IHardwareBuffer> CD3D11Driver::createHardwareBuffer(scene::IIndexBuffer* indexBuffer)
		{
			if (!indexBuffer)
				return 0;

			auto hardwareBuffer = std::make_shared<CD3D11HardwareBuffer>(indexBuffer, this);
			indexBuffer->setHardwareBuffer(hardwareBuffer);
			appendHardwareBuffer(HardwareBuffer, hardwareBuffer);

			return hardwareBuffer;
		}

		std::shared_ptr<video::IHardwareBuffer> CD3D11Driver::createHardwareBuffer(scene::IVertexBuffer* vertexBuffer)
		{
			if (!vertexBuffer)
				return 0;

			auto hardwareBuffer = std::make_shared<CD3D11HardwareBuffer>(vertexBuffer, this);
			vertexBuffer->setHardwareBuffer(hardwareBuffer);
			appendHardwareBuffer(HardwareBuffer, hardwareBuffer);

			return hardwareBuffer;
		}

		std::shared_ptr<video::IHardwareBuffer> CD3D11Driver::createHardwareBuffer(scene::IComputeBuffer* computeBuffer)
		{
			if (!computeBuffer)
				return 0;

			auto hardwareBuffer = std::make_shared<CD3D11HardwareBuffer>(computeBuffer, this);
			computeBuffer->setHardwareBuffer(hardwareBuffer);
			appendHardwareBuffer(HardwareBuffer, hardwareBuffer);

			return hardwareBuffer;
		}

		void CD3D11Driver::dispatchComputeShader(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst)
		{
			if (!Src || !Dst)
				return;
			if (Src->getStructureCount() == 0 || Dst->getStructureCount() == 0)
				return;
			setComputeState();

			prepareComputeBuffer(Src);
			prepareComputeBuffer(Dst);

			ID3D11ShaderResourceView* ppSRV[1] = { std::static_pointer_cast<CD3D11HardwareBuffer>(Src->getHardwareBuffer())->getShaderResourceView() };
			Context->CSSetShaderResources(0, 1, ppSRV);

			ID3D11UnorderedAccessView* ppUAViewNULL[1] = { std::static_pointer_cast<CD3D11HardwareBuffer>(Dst->getHardwareBuffer())->getUnorderedAccessView() };
			Context->CSSetUnorderedAccessViews(0, 1, ppUAViewNULL,
				NULL);
			// DISPATCH !
			Context->Dispatch(groupCount.X, groupCount.Y, groupCount.Z);

			// Cleanup
			ID3D11UnorderedAccessView* ppUAVNull[1] = { NULL };
			Context->CSSetUnorderedAccessViews(0, 1, ppUAVNull, NULL);
			ID3D11ShaderResourceView* ppSRVNull[1] = { NULL };
			Context->CSSetShaderResources(0, 1, ppSRVNull);
			BridgeCalls->forgetComputeTextures(1);
			restorePixelShaderUAVs();
		}

		void CD3D11Driver::dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount, scene::IComputeBuffer* Src, ITexture* Dst)
		{
			if (!Src || !Dst || !Dst->isUnorderedAccess())
				return;
			if (Src->getStructureCount() == 0)
				return;
			setComputeState();

			prepareComputeBuffer(Src);

			ID3D11ShaderResourceView* ppSRV[1] = { std::static_pointer_cast<CD3D11HardwareBuffer>(Src->getHardwareBuffer())->getShaderResourceView() };
			Context->CSSetShaderResources(0, 1, ppSRV);

			ID3D11UnorderedAccessView* ppUAView[1] = { static_cast<CD3D11Texture*>(Dst)->getUnorderedAccessView() };
			Context->CSSetUnorderedAccessViews(0, 1, ppUAView, NULL);

			Context->Dispatch(groupCount.X, groupCount.Y, groupCount.Z);

			ID3D11UnorderedAccessView* ppUAVNull[1] = { NULL };
			Context->CSSetUnorderedAccessViews(0, 1, ppUAVNull, NULL);
			ID3D11ShaderResourceView* ppSRVNull[1] = { NULL };
			Context->CSSetShaderResources(0, 1, ppSRVNull);
			BridgeCalls->forgetComputeTextures(1);

			// The UAV bind above kicked Dst out of every SRV slot it was in, so drop the cached
			// binding too or the next material set sees no change and never rebinds it.
			BridgeCalls->invalidateTextureBinding(Dst);
			restorePixelShaderUAVs();
		}

		CD3D11HardwareBuffer* CD3D11Driver::prepareComputeBuffer(scene::IComputeBuffer* buffer)
		{
			if (!buffer || buffer->getStructureCount() == 0)
				return NULL;

			// While recording, an upload belongs into the recording and not on the immediate context.
			if (buffer->getHardwareBuffer())
				static_cast<CD3D11HardwareBuffer*>(buffer->getHardwareBuffer().get())->setUploadDriver(this);

			if (!buffer->getHardwareBuffer())
				createHardwareBuffer(buffer);
			else if (buffer->getHardwareBuffer()->isRangedUpdate())
				buffer->getHardwareBuffer()->updateRange(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());
			else if (buffer->getHardwareBuffer()->isRequiredUpdate())
				buffer->getHardwareBuffer()->update(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());

			return std::static_pointer_cast<CD3D11HardwareBuffer>(buffer->getHardwareBuffer()).get();
		}

		ID3D11ShaderResourceView* CD3D11Driver::getGraphicsBufferView(u32 slot, bool typed)
		{
			scene::IComputeBuffer* const buffer = GraphicsBuffers[slot];
			for (u32 i = 0; buffer && PixelUAVBoundCount && i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Buffer == buffer)
					return NULL;
			CD3D11HardwareBuffer* const hw = prepareComputeBuffer(buffer);
			if (!hw)
				return NULL;
			if (hw->isTyped() != typed)
			{
				warnBufferKind(slot);
				return NULL;
			}
			// A dispatch leaves its UAVs on the context, and D3D11 would bind null for one of them. The
			// next dispatch sets them all again.
			if (ComputeUAVBoundCount)
			{
				ID3D11UnorderedAccessView* const none[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
				Context->CSSetUnorderedAccessViews(0, ComputeUAVBoundCount, none, NULL);
				ComputeUAVBoundCount = 0;
			}
			return hw->getShaderResourceView();
		}

		void CD3D11Driver::bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer, E_HARDWARE_BUFFER_TYPE binding)
		{
			const bool asUAV = (binding == EHBT_COMPUTE);
			const u32 maxSlot = asUAV ? EMCS_MAX_COMPUTE_UAV_SLOTS : EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CD3D11Driver::bindComputeBuffer: slot out of range", ELL_ERROR);
				return;
			}

			CD3D11HardwareBuffer* hw = prepareComputeBuffer(buffer);
			(asUAV ? ComputeUAV : ComputeSRV)[slot].set(hw ? buffer : NULL, NULL);

			if (asUAV)
			{
				// Default to "keep the current counter"; resetStructureCount() overrides after bind.
				ComputeUAVInitialCounts[slot] = (u32)-1;
				if (hw && slot >= ComputeUAVCount)
					ComputeUAVCount = slot + 1;
			}
			else if (hw && slot >= ComputeSRVCount)
				ComputeSRVCount = slot + 1;
		}

		void CD3D11Driver::bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice)
		{
			const u32 maxSlot = asUAV ? EMCS_MAX_COMPUTE_UAV_SLOTS : EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CD3D11Driver::bindComputeTexture: slot out of range", ELL_ERROR);
				return;
			}

			if (asUAV)
			{
				if (texture && !texture->isUnorderedAccess())
				{
					os::Printer::log("CD3D11Driver::bindComputeTexture: texture has no UAV - use addUAVTexture()", ELL_ERROR);
					return;
				}
				ComputeUAV[slot].set(NULL, texture, mipSlice);
				if (texture && slot >= ComputeUAVCount)
					ComputeUAVCount = slot + 1;
			}
			else
			{
				ComputeSRV[slot].set(NULL, texture);
				if (texture && slot >= ComputeSRVCount)
					ComputeSRVCount = slot + 1;
			}

			// A UAV bind kicks the texture out of every SRV slot, so the cached binding must go
			// too or the next material set sees no change and never rebinds it.
			if (asUAV && texture)
				BridgeCalls->invalidateTextureBinding(texture);
		}

		void CD3D11Driver::applyComputeBindings()
		{
			// The views are asked for again each time: an update of a buffer may have replaced them.
			ID3D11ShaderResourceView* srvs[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			ID3D11UnorderedAccessView* uavs[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			u32 multisampled = 0;
			for (u32 i = 0; i < ComputeSRVCount; ++i)
			{
				if (CD3D11Texture* texture = static_cast<CD3D11Texture*>(ComputeSRV[i].Texture))
				{
					srvs[i] = texture->getShaderResourceView(Context);
					if (texture->getNumMultiSamples())
						multisampled |= 1u << i;
				}
				else if (CD3D11HardwareBuffer* hw = prepareComputeBuffer(ComputeSRV[i].Buffer))
					srvs[i] = hw->getShaderResourceView();
			}
			for (u32 i = 0; i < ComputeUAVCount; ++i)
			{
				if (ComputeUAV[i].Texture)
					uavs[i] = static_cast<CD3D11Texture*>(ComputeUAV[i].Texture)->getUnorderedAccessView(ComputeUAV[i].Mip);
				else if (CD3D11HardwareBuffer* hw = prepareComputeBuffer(ComputeUAV[i].Buffer))
					uavs[i] = hw->getUnorderedAccessView();
			}

			if (ComputeSRVCount)
			{
				const u32 wrong = BridgeCalls->getMultisampleMismatch(EST_COMPUTE_SHADER, multisampled);
				for (u32 i = 0; wrong && i < ComputeSRVCount; ++i)
					if (srvs[i] && (wrong & (1u << i)))
					{
						warnMultisampleMismatch("in a compute shader");
						srvs[i] = NULL;
					}
				Context->CSSetShaderResources(0, ComputeSRVCount, srvs);
				BridgeCalls->forgetComputeTextures(ComputeSRVCount);
			}
			if (ComputeUAVCount)
				Context->CSSetUnorderedAccessViews(0, ComputeUAVCount, uavs, ComputeUAVInitialCounts);
			ComputeUAVBoundCount = core::max_(ComputeUAVBoundCount, ComputeUAVCount);
		}

		void CD3D11Driver::dispatchComputeShaderBound(const core::vector3d<u32>& groupCount)
		{
			if (!setComputeState())
				return;

			applyComputeBindings();
			Context->Dispatch(groupCount.X, groupCount.Y, groupCount.Z);

			// Counter resets are one-shot: a later dispatch must not silently re-zero.
			for (u32 i = 0; i < ComputeUAVCount; ++i)
				ComputeUAVInitialCounts[i] = (u32)-1;
			restorePixelShaderUAVs();
		}

		void CD3D11Driver::dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!argBuffer)
				return;

			CD3D11HardwareBuffer* args = prepareComputeBuffer(argBuffer);
			if (!args || !args->getBuffer())
			{
				os::Printer::log("CD3D11Driver::dispatchComputeShaderIndirect: args buffer has no D3D buffer", ELL_ERROR);
				return;
			}

			if (!setComputeState())
				return;

			applyComputeBindings();
			Context->DispatchIndirect(args->getBuffer(), byteOffset);

			for (u32 i = 0; i < ComputeUAVCount; ++i)
				ComputeUAVInitialCounts[i] = (u32)-1;
			restorePixelShaderUAVs();
		}

		void CD3D11Driver::copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset, scene::IComputeBuffer* appendBuffer)
		{
			if (!dst || !appendBuffer)
				return;

			CD3D11HardwareBuffer* dstHw = prepareComputeBuffer(dst);
			CD3D11HardwareBuffer* srcHw = prepareComputeBuffer(appendBuffer);
			if (!dstHw || !srcHw || !dstHw->getBuffer() || !srcHw->getUnorderedAccessView())
			{
				os::Printer::log("CD3D11Driver::copyStructureCount: needs a UAV source and a real destination buffer", ELL_ERROR);
				return;
			}

			if (!(appendBuffer->getHardwareBuffer()->getFlags() & (EHBF_COMPUTE_APPEND | EHBF_COMPUTE_CONSUME)))
			{
				os::Printer::log("CD3D11Driver::copyStructureCount: source has no hidden counter - create it with EHBF_COMPUTE_APPEND/CONSUME", ELL_ERROR);
				return;
			}

			Context->CopyStructureCount(dstHw->getBuffer(), dstByteOffset, srcHw->getUnorderedAccessView());
		}

		void CD3D11Driver::resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value)
		{
			if (!appendBuffer)
				return;

			for (u32 i = 0; i < ComputeUAVCount; ++i)
			{
				if (ComputeUAV[i].Buffer == appendBuffer)
				{
					ComputeUAVInitialCounts[i] = value;
					return;
				}
			}

			// The counter of a pixel-stage binding is applied by the bind, so that one is issued again.
			for (SPixelUAV& uav : PixelUAV)
			{
				if (uav.Buffer == appendBuffer)
				{
					uav.InitialCount = value;
					applyPixelShaderUAVs();
					return;
				}
			}

			os::Printer::log("CD3D11Driver::resetStructureCount: buffer is not bound - bind it as a UAV first", ELL_WARNING);
		}

		// ================================ pixel-stage UAVs ================================

		void CD3D11Driver::applyPixelShaderUAVs()
		{
			if (!Context)
				return;
			BridgeCalls->unbindBuffers();
			ID3D11UnorderedAccessView* views[MaxPixelUAVSlots] = {};
			UINT counts[MaxPixelUAVSlots];
			u32 first = MaxPixelUAVSlots, end = 0;
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
			{
				counts[i] = (UINT)-1;
				SPixelUAV& uav = PixelUAV[i];
				if (!uav.Buffer && !uav.Texture)
					continue;
				if (i < CurrentRenderTargetCount)
				{
					// The target count grew past this slot since it was bound; D3D11 refuses the call.
					if (!WarnedPixelUAVSlot)
						os::Printer::log("CD3D11Driver: a pixel-stage UAV slot overlaps the bound render "
							"targets and is left unbound", ELL_WARNING);
					WarnedPixelUAVSlot = true;
					continue;
				}
				// Asked for again each time: an update of the buffer may have replaced its view.
				if (uav.Texture)
					views[i] = static_cast<CD3D11Texture*>(uav.Texture)->getUnorderedAccessView();
				else if (uav.Buffer->getHardwareBuffer())
					views[i] = std::static_pointer_cast<CD3D11HardwareBuffer>(uav.Buffer->getHardwareBuffer())->getUnorderedAccessView();
				if (!views[i])
					continue;
				counts[i] = uav.InitialCount;
				uav.InitialCount = (u32)-1; // one-shot, as on the compute path
				first = core::min_(first, i);
				end = i + 1;
			}
			const u32 bound = end > first ? end - first : 0;
			const u32 boundStart = first;

			// Slots bound before and not any more get a null view.
			if (PixelUAVBoundCount)
			{
				first = core::min_(first, PixelUAVBoundStart);
				end = core::max_(end, PixelUAVBoundStart + PixelUAVBoundCount);
			}
			PixelUAVBoundStart = boundStart;
			PixelUAVBoundCount = bound;
			if (end > first)
				Context->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL,
					NULL, NULL, first, end - first, views + first, counts + first);
		}

		bool CD3D11Driver::setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller)
		{
			if (slot >= MaxPixelUAVSlots)
			{
				os::Printer::log(caller, "slot out of range", ELL_ERROR);
				return false;
			}
			if ((buffer || texture) && !queryFeature(EVDF_PIXEL_SHADER_UAV))
			{
				os::Printer::log(caller, "this device has no pixel shader UAVs", ELL_ERROR);
				return false;
			}
			if ((buffer || texture) && slot < CurrentRenderTargetCount)
			{
				os::Printer::log(caller, "the slot must be at or above the number of bound render targets", ELL_ERROR);
				return false;
			}

			if (buffer)
				buffer->grab();
			if (texture)
				texture->grab();
			SPixelUAV& uav = PixelUAV[slot];
			// The context holds null for the shader views of a bound UAV, which is not what the bridge
			// has cached: neither for the texture coming in nor for the one going out.
			if (texture)
				BridgeCalls->invalidateTextureBinding(texture);
			if (uav.Texture)
			{
				BridgeCalls->invalidateTextureBinding(uav.Texture);
				uav.Texture->drop();
			}
			if (uav.Buffer)
				uav.Buffer->drop();
			uav.Buffer = buffer;
			uav.Texture = texture;
			uav.InitialCount = (u32)-1;
			return true;
		}

		bool CD3D11Driver::bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer)
		{
			const c8* const caller = "CD3D11Driver::bindPixelShaderBuffer";
			if (buffer)
			{
				CD3D11HardwareBuffer* hw = prepareComputeBuffer(buffer);
				if (!hw || !hw->getUnorderedAccessView())
				{
					os::Printer::log(caller, "the buffer has no unordered access view", ELL_ERROR);
					return false;
				}
			}
			if (!setPixelUAV(slot, buffer, NULL, caller))
				return false;
			applyPixelShaderUAVs();
			return true;
		}

		bool CD3D11Driver::bindPixelShaderTexture(u32 slot, ITexture* texture)
		{
			const c8* const caller = "CD3D11Driver::bindPixelShaderTexture";
			if (texture && (texture->getDriverType() != EDT_DIRECT3D11 || !texture->isUnorderedAccess()))
			{
				os::Printer::log(caller, "not an addUAVTexture() texture", ELL_ERROR);
				return false;
			}
			if (!setPixelUAV(slot, NULL, texture, caller))
				return false;
			applyPixelShaderUAVs();
			return true;
		}

		void CD3D11Driver::unbindPixelShaderResources()
		{
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				setPixelUAV(i, NULL, NULL, "");
			applyPixelShaderUAVs();
		}

		bool CD3D11Driver::beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS)
				return false;

			CD3D11HardwareBuffer* hw = prepareComputeBuffer(buffer);
			if (!hw || !hw->getBuffer())
				return false;

			return hw->beginAsyncReadback(slot);
		}

		bool CD3D11Driver::tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst, u32 bytes, bool wait)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS || !buffer->getHardwareBuffer())
				return false;

			// Not prepareComputeBuffer(): a poll must never trigger an upload of a dirty CPU copy.
			CD3D11HardwareBuffer* hw = std::static_pointer_cast<CD3D11HardwareBuffer>(buffer->getHardwareBuffer()).get();
			return hw->tryAsyncReadback(slot, dst, bytes, wait);
		}

		u64 CD3D11Driver::insertFence()
		{
			// The ones nobody asks about.
			while (!TicketQueries.empty() && Context->GetData(TicketQueries.front(), NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_FALSE)
			{
				FreeTicketQueries.push_back(TicketQueries.front());
				TicketQueries.pop_front();
			}
			ID3D11Query* query = NULL;
			if (!FreeTicketQueries.empty())
			{
				query = FreeTicketQueries.back();
				FreeTicketQueries.pop_back();
			}
			else
			{
				const D3D11_QUERY_DESC desc = { D3D11_QUERY_EVENT, 0 };
				if (FAILED(Device->CreateQuery(&desc, &query)))
				{
					os::Printer::log("CD3D11Driver::insertFence: no event query", ELL_ERROR);
					return 0;
				}
			}
			Context->End(query);
			TicketQueries.push_back(query);
			return ++LastTicket;
		}

		bool CD3D11Driver::reachTicket(u64 ticket, bool wait)
		{
			if (ticket > LastTicket)
				return false;
			while (LastTicket - TicketQueries.size() < ticket)
			{
				// Submits what the query is behind. An error is a lost device: nothing runs any more.
				while (Context->GetData(TicketQueries.front(), NULL, 0, 0) == S_FALSE)
				{
					if (!wait)
						return false;
					Sleep(0);
				}
				FreeTicketQueries.push_back(TicketQueries.front());
				TicketQueries.pop_front();
			}
			return true;
		}

		void CD3D11Driver::drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
			scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
			scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!mb || !instanceBuffer || !argBuffer || !instanceStride || !mb->getVertexBufferCount() || !mb->getVertexDescriptor() || !isIndexed(mb))
				return;

			SIndirectDraw draw;
			draw.Arguments = argBuffer;
			draw.ArgumentOffset = byteOffset;
			draw.InstanceBuffer = instanceBuffer;
			draw.InstanceStride = instanceStride;
			drawIndirect(mb, draw);
		}

		bool CD3D11Driver::drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			SIndirectDraw resolved = draw;
			return resolveIndirectDraw(mb, resolved) && drawIndirect(mb, resolved);
		}

		bool CD3D11Driver::drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			CD3D11HardwareBuffer* const instances = draw.InstanceBuffer ? prepareComputeBuffer(draw.InstanceBuffer) : NULL;
			CD3D11HardwareBuffer* const args = prepareComputeBuffer(draw.Arguments);
			if ((draw.InstanceBuffer && (!instances || !instances->getBuffer())) || !args || !args->getBuffer())
				return refuse("drawMeshBufferIndirect", "the instance or argument buffer has no D3D buffer");

			// A buffer still bound as a compute UAV cannot be read by the IA.
			unbindComputeResources();

			const bool drawn = bindMeshBuffer(mb, instances, draw.InstanceStride) && bindDrawStates(mb->getPrimitiveType());
			if (drawn)
			{
				if (profile::on())
					profile::add(profile::Counters.Draws, draw.MaxDrawCount);
				const SPredicatedDraw predicated(Context, CurrentPredicate);
				for (u32 i = 0; i < draw.MaxDrawCount; ++i)
				{
					const u32 offset = draw.ArgumentOffset + i * draw.ArgumentStride;
					if (isIndexed(mb))
						Context->DrawIndexedInstancedIndirect(args->getBuffer(), offset);
					else
						Context->DrawInstancedIndirect(args->getBuffer(), offset);
				}
			}
			unbindVertexBuffers(mb->getVertexBufferCount());
			return drawn;
		}

		void CD3D11Driver::unbindComputeResources()
		{
			if (ComputeUAVCount)
			{
				ID3D11UnorderedAccessView* nullUAV[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
				Context->CSSetUnorderedAccessViews(0, ComputeUAVCount, nullUAV, NULL);
			}
			if (ComputeSRVCount)
			{
				ID3D11ShaderResourceView* nullSRV[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
				Context->CSSetShaderResources(0, ComputeSRVCount, nullSRV);
			}

			for (u32 i = 0; i < ComputeSRVCount; ++i)
				ComputeSRV[i].set(0, 0);
			for (u32 i = 0; i < ComputeUAVCount; ++i)
				ComputeUAV[i].set(0, 0);
			ComputeSRVCount = 0;
			ComputeUAVCount = 0;
		}

		void CD3D11Driver::computeBarrier(scene::IComputeBuffer* buffer)
		{
			// D3D11 orders UAV writes between dispatches on one context by itself, so the only
			// real hazard is a buffer still bound as UAV when the next dispatch reads it as SRV.
			if (!buffer)
				return;

			for (u32 i = 0; i < ComputeUAVCount; ++i)
			{
				if (ComputeUAV[i].Buffer != buffer)
					continue;

				ID3D11UnorderedAccessView* nullUAV[1] = { NULL };
				Context->CSSetUnorderedAccessViews(i, 1, nullUAV, NULL);
				ComputeUAV[i].set(0, 0);
			}
		}

		void CD3D11Driver::computeBarrierAll()
		{
			if (!ComputeUAVCount)
				return;

			ID3D11UnorderedAccessView* nullUAV[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			Context->CSSetUnorderedAccessViews(0, ComputeUAVCount, nullUAV, NULL);
			for (u32 i = 0; i < ComputeUAVCount; ++i)
				ComputeUAV[i].set(0, 0);
			ComputeUAVCount = 0;
		}

		void CD3D11Driver::removeAllHardwareBuffers()
		{
			HardwareBuffer.clear();
		}

		void CD3D11Driver::sendBlendState()
		{
			SD3D11_BLEND_DESC desc = BlendDesc;
			// Blending into integers is an error. A logic op replaces it on every target already.
			const u32 integers = desc.LogicOpEnable ? 0 : IntegerOutputMask;
			if (integers || TargetColorMask != 0xffffffff)
			{
				desc.IndependentBlendEnable |= integers || !sameColorMasks(TargetColorMask);
				for (u32 i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
				{
					desc.RenderTarget[i] = BlendDesc.RenderTarget[BlendDesc.IndependentBlendEnable ? i : 0];
					desc.RenderTarget[i].RenderTargetWriteMask &= (TargetColorMask >> (4 * i)) & 15;
					if (integers & (1u << i))
						desc.RenderTarget[i].BlendEnable = FALSE;
				}
			}
			BridgeCalls->setBlendState(desc, Material.BlendConstant);
		}

		void CD3D11Driver::noteOutputTextures(const SD3D11Pass& pass)
		{
			// D3D11 bound null for each SRV of the previous outputs set while they were current, which is not
			// what the bridge has cached. The new ones are out of the SRV slots since bindPass().
			for (u32 i = 0; i < OutputTextures.size(); ++i)
			{
				BridgeCalls->invalidateTextureBinding(OutputTextures[i]);
				OutputTextures[i]->drop();
			}
			OutputTextures.set_used(0);
			IntegerOutputMask = 0;
			for (u32 i = 0; i <= pass.ColorCount; ++i)
				if (ITexture* output = i < pass.ColorCount ? pass.Color[i].Texture : pass.Depth.Texture)
				{
					output->grab();
					OutputTextures.push_back(output);
					if (i < pass.ColorCount && IImage::isIntegerFormat(output->getColorFormat()))
						IntegerOutputMask |= 1u << i;
				}

			CurrentRenderTargetCount = pass.ColorCount;
			PixelUAVBoundCount = 0;
			applyPixelShaderUAVs();
		}

		bool CD3D11Driver::attachPart(SD3D11Attachment& attachment, ITexture* texture, u32 mip, u32 firstSlice, u32 sliceCount, u32 readOnly)
		{
			attachment.Texture = texture;
			attachment.View = static_cast<CD3D11Texture*>(texture)->getTargetView(mip, firstSlice, sliceCount, readOnly);
			return attachment.View != 0;
		}

		// The depth buffer of a target set: the texture the caller passed, or one of the pool, which has a
		// single slice and so does not go with a layered target. D3D11 wants as many slices as the target has.
		void CD3D11Driver::attachDepth(SD3D11Pass& pass, ITexture* target, u32 slices, ITexture* depthStencil)
		{
			if (!depthStencil && slices == 1)
				depthStencil = checkDepthBuffer(target);
			if (depthStencil && static_cast<CD3D11Texture*>(depthStencil)->getNumberOfArraySlices() >= slices)
				attachPart(pass.Depth, depthStencil, 0, 0, slices);
		}

		void CD3D11Driver::bindPass(const SD3D11Pass& pass)
		{
			ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
			for (u32 i = 0; i < pass.ColorCount; ++i)
				views[i] = static_cast<ID3D11RenderTargetView*>(pass.Color[i].View);
			CurrentBackBuffer = views[0];
			CurrentDepthView = static_cast<ID3D11DepthStencilView*>(pass.Depth.View);
			CurrentRendertargetSize = pass.Size;
			PassColorMask = pass.ColorMask;
			PassForcedSamples = pass.ForcedSamples;
			ReadOnlyDepth = pass.ReadOnlyDepth;
			ReadOnlyStencil = pass.ReadOnlyStencil;

			for (u32 i = 0; i <= pass.ColorCount; ++i)
				if (ITexture* output = i < pass.ColorCount ? pass.Color[i].Texture : pass.Depth.Texture)
					BridgeCalls->unbindTexture(output);
			Context->OMSetRenderTargets(pass.ColorCount, views, CurrentDepthView);
			noteOutputTextures(pass);

			for (u32 i = 0; i < pass.ColorCount; ++i)
				if (pass.Color[i].Clear && views[i])
					Context->ClearRenderTargetView(views[i], pass.Color[i].ClearColor);
			if (CurrentDepthView && pass.ClearDepth)
				Context->ClearDepthStencilView(CurrentDepthView, pass.ClearDepth, 0.0f, 0);

			// Every target follows the material, until setRenderTarget(array) says otherwise. The shaders stay
			// as they are: a cache claiming none never unbinds them.
			BlendDesc.IndependentBlendEnable = FALSE;
			MrtBlendActive = false;
			ResetRenderStates = true;

			const core::dimension2d<u32>& size = getCurrentRenderTargetSize();
			setViewPort(core::rect<s32>(0, 0, size.Width, size.Height));
		}

		CNullDriver::STextureInfo CD3D11Driver::getTextureInfo(const ITexture* texture) const
		{
			STextureInfo shape;
			const CD3D11Texture* const tex = static_cast<const CD3D11Texture*>(texture);
			if (!tex->SRView)
				return shape;
			shape.IsTarget = !tex->getOwner()->TargetViews.empty(); // the first is made with the texture
			shape.MipLevels = tex->NumberOfMipLevels;
			shape.Slices = tex->NumberOfArraySlices;
			if (tex->TextureType == ETT_3D && tex->getOwner() == tex)
			{
				D3D11_TEXTURE3D_DESC desc;
				static_cast<ID3D11Texture3D*>(tex->Texture)->GetDesc(&desc);
				shape.Slices = desc.Depth; // the texture does not count them when it was loaded
			}
			shape.Samples = core::max_(tex->SampleCount, 1u);
			shape.Owner = tex->getOwner();
			shape.FirstMip = tex->FirstMip;
			shape.FirstSlice = tex->FirstSlice;
			return shape;
		}

		ITexture* CD3D11Driver::createTextureView(ITexture* texture, const STextureViewDesc& wanted)
		{
			STextureViewDesc desc = wanted;
			if (!checkTextureView(texture, desc))
				return 0;
			CD3D11Texture* const view = new CD3D11Texture(static_cast<CD3D11Texture*>(texture), desc);
			if (view->SRView)
				return view;
			view->drop();
			return 0;
		}

		bool CD3D11Driver::setRenderPass(const SRenderPassDesc& wanted)
		{
			if (!SceneOpen && !getDeferredContextControl())
			{
				os::Printer::log("CD3D11Driver::setRenderPass: only valid between beginScene() and endScene()", ELL_ERROR);
				return false;
			}
			SRenderPassDesc desc = wanted;
			SD3D11Pass pass;
			u32 samples, slices;
			if (!checkRenderPass(desc, pass.Size, samples, slices))
				return false;
			if (desc.Color.empty() && !desc.DepthStencil.Texture && samples > 1)
			{
				if (!Device3 || !FeatureOptions.UAVOnlyRenderingForcedSampleCount)
				{
					os::Printer::log("CD3D11Driver::setRenderPass: the device can not rasterize at a sample count without a target", ELL_ERROR);
					return false;
				}
				pass.ForcedSamples = samples;
			}

			pass.ColorCount = desc.Color.size();
			pass.ColorMask = packColorMasks(desc.Color);
			for (u32 i = 0; i < pass.ColorCount; ++i)
			{
				const SRenderPassTarget& target = desc.Color[i];
				if (!attachPart(pass.Color[i], target.Texture, target.MipLevel, target.FirstSlice, target.SliceCount))
					return false; // already logged
				if (target.Clear)
					pass.Color[i].clear(target.ClearColor);
			}
			if (desc.DepthStencil.Texture)
			{
				const ECOLOR_FORMAT format = desc.DepthStencil.Texture->getColorFormat();
				pass.ReadOnlyDepth = desc.ReadOnlyDepth;
				pass.ReadOnlyStencil = desc.ReadOnlyStencil && (format == ECF_D24S8 || format == ECF_DF32S8);
				if (!attachPart(pass.Depth, desc.DepthStencil.Texture, desc.DepthStencil.MipLevel, desc.DepthStencil.FirstSlice,
					desc.DepthStencil.SliceCount, (pass.ReadOnlyDepth ? D3D11_DSV_READ_ONLY_DEPTH : 0) | (pass.ReadOnlyStencil ? D3D11_DSV_READ_ONLY_STENCIL : 0)))
					return false;
				if (desc.ClearDepth)
					pass.ClearDepth |= D3D11_CLEAR_DEPTH;
				if (desc.ClearStencil)
					pass.ClearDepth |= D3D11_CLEAR_STENCIL;
			}
			bindPass(pass);
			return true;
		}

		bool CD3D11Driver::setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
			bool clearTarget, SColor color)
		{
			if (!texture || texture->getDriverType() != EDT_DIRECT3D11 || !texture->isRenderTarget())
			{
				os::Printer::log("setRenderTargetSlice: not a D3D11 render target.", ELL_ERROR);
				return false;
			}

			// No depth: slices are written by a full-screen blit, never depth-tested.
			SD3D11Pass pass;
			pass.ColorCount = 1;
			pass.Size = texture->getSize();
			if (arraySlice >= static_cast<CD3D11Texture*>(texture)->getNumberOfArraySlices() ||
				!attachPart(pass.Color[0], texture, 0, arraySlice, 1))
				return false;
			if (clearTarget)
				pass.Color[0].clear(getTargetClearColor(texture, color, false));
			bindPass(pass);
			return true;
		}

		bool CD3D11Driver::setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
			bool clearZBuffer, SColor color, video::ITexture* depthStencil)
		{
			// check for right driver type
			if (texture && texture->getDriverType() != EDT_DIRECT3D11)
			{
				os::Printer::log("Fatal Error: Tried to set a texture not owned by this driver.", ELL_ERROR);
				return false;
			}

			// check for valid render target
			if (texture && !texture->isRenderTarget())
			{
				os::Printer::log("Fatal Error: Tried to set a non render target texture as render target.", ELL_ERROR);
				return false;
			}
			if (depthStencil && !depthStencil->isDeptStencil())
			{
				os::Printer::log("Fatal Error: Tried to set a non depthstencil texture as depth texture.", ELL_ERROR);
				return false;
			}

			SD3D11Pass pass;
			pass.ColorCount = 1;
			if (texture)
			{
				pass.Size = texture->getSize();
				const u32 slices = static_cast<CD3D11Texture*>(texture)->getNumberOfArraySlices();
				attachPart(pass.Color[0], texture, 0, 0, slices);
				attachDepth(pass, texture, slices, depthStencil);
			}
			else
			{
				pass.Color[0].View = DefaultBackBuffer;
				if (depthStencil || DefaultDepthBuffer)
					attachPart(pass.Depth, depthStencil ? depthStencil : DefaultDepthBuffer, 0, 0, 1);
			}
			if (clearBackBuffer)
			{
				// Red and blue change places for a texture, not for the back buffer.
				pass.Color[0].clear(getTargetClearColor(texture, color, texture != 0));
			}
			if (clearZBuffer)
				pass.ClearDepth = D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL;
			bindPass(pass);
			return true;
		}

		//! A color factor is refused in an alpha slot, where its alpha counterpart means the same.
		static D3D11_BLEND getD3D11Blend(E_BLEND_FACTOR factor, bool alpha)
		{
			switch (factor)
			{
			case EBF_ZERO: return D3D11_BLEND_ZERO;
			case EBF_DST_COLOR: return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
			case EBF_ONE_MINUS_DST_COLOR: return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
			case EBF_SRC_COLOR: return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
			case EBF_ONE_MINUS_SRC_COLOR: return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
			case EBF_SRC_ALPHA: return D3D11_BLEND_SRC_ALPHA;
			case EBF_ONE_MINUS_SRC_ALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
			case EBF_DST_ALPHA: return D3D11_BLEND_DEST_ALPHA;
			case EBF_ONE_MINUS_DST_ALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
			case EBF_SRC_ALPHA_SATURATE: return D3D11_BLEND_SRC_ALPHA_SAT;
			case EBF_SRC1_COLOR: return alpha ? D3D11_BLEND_SRC1_ALPHA : D3D11_BLEND_SRC1_COLOR;
			case EBF_ONE_MINUS_SRC1_COLOR: return alpha ? D3D11_BLEND_INV_SRC1_ALPHA : D3D11_BLEND_INV_SRC1_COLOR;
			case EBF_SRC1_ALPHA: return D3D11_BLEND_SRC1_ALPHA;
			case EBF_ONE_MINUS_SRC1_ALPHA: return D3D11_BLEND_INV_SRC1_ALPHA;
			case EBF_CONSTANT: return D3D11_BLEND_BLEND_FACTOR;
			case EBF_ONE_MINUS_CONSTANT: return D3D11_BLEND_INV_BLEND_FACTOR;
			default: return D3D11_BLEND_ONE;
			}
		}

		bool CD3D11Driver::setRenderTarget(const core::array<video::IRenderTarget>& targets,
			const core::array<bool>& clearBackBuffer, bool clearZBuffer, SColor color, video::ITexture* depthStencil)
		{
			u32 i;
			// If no targets, set default render target
			if (!targets.size())
			{
				// set default render target
				return setRenderTarget(NULL, 0, clearZBuffer, color, depthStencil);
			}

			// max number of render targets is 8 for DX11 feature level
			u32 maxMultipleRTTs = core::min_((u32)D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets.size());

			// validation
			for (i = 0; i < maxMultipleRTTs; ++i)
			{
				if (targets[i].TargetType != ERT_RENDER_TEXTURE || !targets[i].RenderTexture)
				{
					maxMultipleRTTs = i;
					os::Printer::log("Missing texture for MRT.", ELL_WARNING);
					break;
				}

				// check for right driver type
				if (targets[i].RenderTexture->getDriverType() != EDT_DIRECT3D11)
				{
					maxMultipleRTTs = i;
					os::Printer::log("Tried to set a texture not owned by this driver.", ELL_WARNING);
					break;
				}

				// check for valid render target
				if (!targets[i].RenderTexture->isRenderTarget())
				{
					maxMultipleRTTs = i;
					os::Printer::log("Tried to set a non render target texture as render target.", ELL_WARNING);
					break;
				}

				// check for valid size
				if (targets[0].RenderTexture->getSize() != targets[i].RenderTexture->getSize())
				{
					maxMultipleRTTs = i;
					os::Printer::log("Render target texture has wrong size.", ELL_WARNING);
					break;
				}
			}
			if (!maxMultipleRTTs)
			{
				os::Printer::log("Fatal Error: No valid MRT found.", ELL_ERROR);
				return false;
			}

			SD3D11Pass pass;
			pass.ColorCount = maxMultipleRTTs;
			pass.Size = targets[0].RenderTexture->getSize();
			// Views that differ in slices do not go together: the ones all targets have.
			u32 slices = ~0u;
			for (i = 0; i < maxMultipleRTTs; ++i)
				slices = core::min_(slices, static_cast<CD3D11Texture*>(targets[i].RenderTexture)->getNumberOfArraySlices());
			for (i = 0; i < maxMultipleRTTs; ++i)
			{
				attachPart(pass.Color[i], targets[i].RenderTexture, 0, 0, slices);
				if (clearBackBuffer.empty() || clearBackBuffer[min(i, clearBackBuffer.size() - 1)])
					pass.Color[i].clear(getTargetClearColor(targets[i].RenderTexture, color, true)); // as for a single texture
			}
			attachDepth(pass, targets[0].RenderTexture, slices, depthStencil);
			if (clearZBuffer)
				pass.ClearDepth = D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL;
			bindPass(pass);

			// reset(), not ZeroMemory: 0 is not a valid D3D11_BLEND (ZERO is 1), and with
			// IndependentBlendEnable all 8 RenderTarget entries are validated -- zeroing the slots
			// this call does not refill makes CreateBlendState fail and the blend state never apply.
			BlendDesc.reset();
			BlendDesc.IndependentBlendEnable = TRUE;

			// set blend based on render target configuration
			// set source blend
			for (i = 0; i < maxMultipleRTTs; ++i)
			{
				// The dual-source factors exist on slot 0 only; any other slot gets ONE and a warning.
				auto slotFactor = [&](E_BLEND_FACTOR factor) -> E_BLEND_FACTOR
				{
					if (!i || !SMaterialBlend::isSecondSource(factor))
						return factor;
					warnSecondSource();
					return EBF_ONE;
				};
				const E_BLEND_FACTOR source = slotFactor(targets[i].BlendFuncSrc), destination = slotFactor(targets[i].BlendFuncDst);
				BlendDesc.RenderTarget[i].SrcBlend = getD3D11Blend(source, false);
				BlendDesc.RenderTarget[i].SrcBlendAlpha = getD3D11Blend(source, true);
				BlendDesc.RenderTarget[i].DestBlend = getD3D11Blend(destination, false);
				BlendDesc.RenderTarget[i].DestBlendAlpha = getD3D11Blend(destination, true);

				// set blend operation
				BlendDesc.RenderTarget[i].BlendOp = D3D11_BLEND_OP_ADD;
				BlendDesc.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				BlendDesc.RenderTarget[i].BlendEnable = targets[i].BlendOp;

				// set blend based on render target information
				//if (targets[i].BlendOp)
				{
					// set color mask
					BlendDesc.RenderTarget[i].RenderTargetWriteMask = getColorWriteEnable(targets[i].ColorMask);
				}
			}

			// Kept for setBasicRenderStates(), which resets BlendDesc whenever the material changes
			// and has to put slots 1..7 back -- only when the application opted in with
			// setPerTargetBlend(): by default the per-target values above last until that reset,
			// after which every target follows the material, as this driver has always behaved.
			MrtBlendDesc = BlendDesc;
			MrtBlendActive = PerTargetBlend && maxMultipleRTTs > 1;

			// BlendDesc was just overwritten from the targets' own blend settings, so the current
			// material's blend state is gone. Force the next draw to re-apply it -- otherwise a
			// material unchanged since the last frame skips OnSetMaterial and draws unblended.
			ResetRenderStates = true;

			return true;
		}

		void CD3D11Driver::setViewPort(const core::rect<s32>& area)
		{
			SViewport viewport;
			viewport.Area = area;
			applyViewPorts(&viewport, 1);
		}

		void CD3D11Driver::applyViewPorts(const SViewport* viewports, u32 count)
		{
			const core::dimension2du size = getCurrentRenderTargetSize();
			const core::rect<s32> bounds(0, 0, (s32)size.Width, (s32)size.Height);
			if (count > 1 && !queryFeature(EVDF_MULTIPLE_VIEWPORTS))
				count = 1;
			D3D11_VIEWPORT applied[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
			u32 used = 0;
			for (u32 i = 0; i < count && used < D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; ++i)
			{
				core::rect<s32> vp = viewports[i].Area;
				vp.clipAgainst(bounds);
				if (!i)
					ViewPort = vp;
				else if (vp.getWidth() <= 0 || vp.getHeight() <= 0)
					continue;
				applied[used++] = { (FLOAT)vp.UpperLeftCorner.X, (FLOAT)vp.UpperLeftCorner.Y, (FLOAT)vp.getWidth(),
					(FLOAT)vp.getHeight(), viewports[i].MinDepth, viewports[i].MaxDepth };
			}
			BridgeCalls->setViewPorts(applied, used);
			BridgeCalls->setScissors(0, 0);
		}

		bool CD3D11Driver::setViewPortRanges(const core::array<SViewport>& viewports)
		{
			if (!queryFeature(EVDF_SCISSOR) || !areViewPortRangesValid(viewports))
				return false;
			applyViewPorts(viewports.const_pointer(), viewports.size());
			return true;
		}

		bool CD3D11Driver::setScissorRects(const core::array<core::rect<s32> >& rects)
		{
			D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
			if (!queryFeature(EVDF_SCISSOR) || rects.size() > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE)
				return false;
			const core::dimension2du size = getCurrentRenderTargetSize();
			// All of them: a viewport without a scissor draws nothing.
			for (u32 i = 0; i < D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; ++i)
			{
				const core::rect<s32> area = getScissor(rects, i, core::rect<s32>(0, 0, (s32)size.Width, (s32)size.Height));
				scissors[i] = { area.UpperLeftCorner.X, area.UpperLeftCorner.Y, area.LowerRightCorner.X, area.LowerRightCorner.Y };
			}
			BridgeCalls->setScissors(scissors, rects.empty() ? 0 : D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
			return true;
		}

		const core::rect<s32>& CD3D11Driver::getViewPort() const
		{
			return ViewPort;
		}

		//! returns a texture array from textures
		video::ITexture* CD3D11Driver::createDeviceDependentTexture(const core::array<ITexture*>& surfaces, const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData)
		{
			return new CD3D11Texture(&surfaces, this, TextureCreationFlags, name, Type, surfaces.size(), mipmapData);
		}

		video::ITexture* CD3D11Driver::createDeviceDependentTexture(const core::array<IImage*>& images, const E_TEXTURE_TYPE Type, const io::path& name)
		{
			if (Type != ETT_2D_ARRAY || !images[0]->isCompressed())
				return CNullDriver::createDeviceDependentTexture(images, Type, name);

			CD3D11Texture* texture = new CD3D11Texture(images, this, name);
			if (!texture->getTextureResource())
			{
				texture->drop();
				return 0;
			}
			return texture;
		}
		bool CD3D11Driver::bindRenderStates()
		{
			if (ReadOnlyDepth || ReadOnlyStencil)
			{
				auto writes = [](const D3D11_DEPTH_STENCILOP_DESC& face)
				{
					return face.StencilFailOp != D3D11_STENCIL_OP_KEEP || face.StencilDepthFailOp != D3D11_STENCIL_OP_KEEP ||
						face.StencilPassOp != D3D11_STENCIL_OP_KEEP;
				};
				const D3D11_DEPTH_STENCIL_DESC& depth = DepthStencilDesc;
				if (!BridgeCalls->hasStreamOutputShader() &&
					writesReadOnly(depth.DepthEnable && depth.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO,
						depth.StencilEnable && depth.StencilWriteMask && (writes(depth.FrontFace) || writes(depth.BackFace))))
					return false;
			}
			BridgeCalls->setDepthStencilState(DepthStencilDesc, Material.Stencil.Ref);
			sendBlendState();
			RasterizerDesc.ForcedSampleCount = PassForcedSamples;
			BridgeCalls->setRasterizerState(RasterizerDesc);
			return true;
		}

		bool CD3D11Driver::bindDrawStates(scene::E_PRIMITIVE_TYPE pType)
		{
			// A bound HS+DS pair requires a patch topology; meshes are authored as EPT_TRIANGLES,
			// so without this the draw is invalid and the tessellator never runs. Mirrors CD3D12Driver.
			const u32 controlPoints = scene::getPatchControlPoints(pType);
			if (pType >= scene::EPT_PATCHES_1 && !BridgeCalls->hasTessellationStages())
				return refuse("draw", "patches need a hull and a domain shader");
			BridgeCalls->setPrimitiveTopology(BridgeCalls->hasTessellationStages()
				? D3D11_PRIMITIVE_TOPOLOGY(D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + (controlPoints ? controlPoints : 3) - 1) : getTopology(pType));

			if (!bindRenderStates())
				return false;

#ifdef _DEBUG
			// Catches what the debug layer would only report as DEVICE_DRAW_VERTEX_SHADER_NOT_SET a
			// call later. Log, don't __debugbreak -- a leftover break here would halt every caller.
			if (!BridgeCalls->hasVertexShader())
				os::Printer::log("drawing with NO vertex shader bound", ELL_ERROR);
#endif
			return true;
		}

		void CD3D11Driver::renderArray(u32 vertexCount, u32 indexCount, scene::E_PRIMITIVE_TYPE pType, u32 numInstances, bool streamOutput)
		{
			if (!bindDrawStates(pType))
				return;

			if (profile::on())
				profile::add(profile::Counters.Draws, 1);
			const SPredicatedDraw predicated(Context, CurrentPredicate);
			// finally, draw
			if (!numInstances)
			{
				if (indexCount == 0)
				{
					// DrawAuto() takes its count from what stream output wrote: on any other buffer it is
					// invalid, and some drivers answer by removing the device.
					if (streamOutput && pType != scene::EPT_POINTS && pType != scene::EPT_POINT_SPRITES)
						Context->DrawAuto();
					else
						Context->Draw(vertexCount, 0);
				}
				else {
					Context->DrawIndexed(indexCount, 0, 0);
				}
			}
			else
			{
				if (indexCount == 0)
					Context->DrawInstanced(vertexCount, numInstances, 0, 0);
				else
					Context->DrawIndexedInstanced(indexCount, numInstances, 0, 0, 0);
			}
		}
		void CD3D11Driver::draw2DImage(const video::ITexture* texture,
			const core::rect<s32>& destRect,
			const core::rect<s32>& sourceRect,
			const core::rect<s32>* clipRect,
			const video::SColor* const colors,
			bool useAlphaChannelOfTexture)
		{
			if (!texture || texture->getDriverType() != EDT_DIRECT3D11)
				return;

			disableTextures(1);

			if (!setActiveTexture(0, const_cast<video::ITexture*>(texture)))
				return;

			const video::SColor temp[4] =
			{
				0xFFFFFFFF,
				0xFFFFFFFF,
				0xFFFFFFFF,
				0xFFFFFFFF
			};

			const video::SColor* const useColor = colors ? colors : temp;

			const core::dimension2d<u32>& ss = texture->getOriginalSize();
			const core::dimension2d<u32>& renderTargetSize = getCurrentRenderTargetSize();

			// clip source and destination rects to prevent draw pixels outside draw area.
			core::rect<f32> tcoords;
			tcoords.UpperLeftCorner.X = (f32)sourceRect.UpperLeftCorner.X / (f32)ss.Width;
			tcoords.UpperLeftCorner.Y = (f32)sourceRect.UpperLeftCorner.Y / (f32)ss.Height;
			tcoords.LowerRightCorner.X = (f32)sourceRect.LowerRightCorner.X / (f32)ss.Width;
			tcoords.LowerRightCorner.Y = (f32)sourceRect.LowerRightCorner.Y / (f32)ss.Height;

			S3DVertex vtx[4]; // clock wise
			vtx[0] = S3DVertex((f32)destRect.UpperLeftCorner.X, (f32)destRect.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, useColor[0],
				tcoords.UpperLeftCorner.X, tcoords.UpperLeftCorner.Y);
			vtx[1] = S3DVertex((f32)destRect.LowerRightCorner.X, (f32)destRect.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, useColor[3],
				tcoords.LowerRightCorner.X, tcoords.UpperLeftCorner.Y);
			vtx[2] = S3DVertex((f32)destRect.LowerRightCorner.X, (f32)destRect.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, useColor[2],
				tcoords.LowerRightCorner.X, tcoords.LowerRightCorner.Y);
			vtx[3] = S3DVertex((f32)destRect.UpperLeftCorner.X, (f32)destRect.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, useColor[1],
				tcoords.UpperLeftCorner.X, tcoords.LowerRightCorner.Y);

			s16 indices[6] = { 0, 1, 2, 0, 2, 3 };

			setRenderStates2DMode(useColor[0].getAlpha() < 255 ||
				useColor[1].getAlpha() < 255 ||
				useColor[2].getAlpha() < 255 ||
				useColor[3].getAlpha() < 255,
				true, useAlphaChannelOfTexture);

			// Draw
			draw2DVertexPrimitiveList(vtx, 4, indices, 2, video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_16BIT);
		}

		void CD3D11Driver::draw2DImage(const video::ITexture* texture,
			const core::position2d<s32>& pos,
			const core::rect<s32>& sourceRect,
			const core::rect<s32>* clipRect,
			SColor color,
			bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			if (!sourceRect.isValid())
				return;

			disableTextures(1);

			if (!setActiveTexture(0, const_cast<video::ITexture*>(texture)))
				return;

			core::position2d<s32> targetPos = pos;
			core::position2d<s32> sourcePos = sourceRect.UpperLeftCorner;
			// This needs to be signed as it may go negative.
			core::dimension2d<s32> sourceSize(sourceRect.getSize());

			if (clipRect)
			{
				if (targetPos.X < clipRect->UpperLeftCorner.X)
				{
					sourceSize.Width += targetPos.X - clipRect->UpperLeftCorner.X;
					if (sourceSize.Width <= 0)
						return;

					sourcePos.X -= targetPos.X - clipRect->UpperLeftCorner.X;
					targetPos.X = clipRect->UpperLeftCorner.X;
				}

				if (targetPos.X + (s32)sourceSize.Width > clipRect->LowerRightCorner.X)
				{
					sourceSize.Width -= (targetPos.X + sourceSize.Width) - clipRect->LowerRightCorner.X;
					if (sourceSize.Width <= 0)
						return;
				}

				if (targetPos.Y < clipRect->UpperLeftCorner.Y)
				{
					sourceSize.Height += targetPos.Y - clipRect->UpperLeftCorner.Y;
					if (sourceSize.Height <= 0)
						return;

					sourcePos.Y -= targetPos.Y - clipRect->UpperLeftCorner.Y;
					targetPos.Y = clipRect->UpperLeftCorner.Y;
				}

				if (targetPos.Y + (s32)sourceSize.Height > clipRect->LowerRightCorner.Y)
				{
					sourceSize.Height -= (targetPos.Y + sourceSize.Height) - clipRect->LowerRightCorner.Y;
					if (sourceSize.Height <= 0)
						return;
				}
			}

			// clip these coordinates

			if (targetPos.X < 0)
			{
				sourceSize.Width += targetPos.X;
				if (sourceSize.Width <= 0)
					return;

				sourcePos.X -= targetPos.X;
				targetPos.X = 0;
			}

			const core::dimension2d<u32>& renderTargetSize = getCurrentRenderTargetSize();

			if (targetPos.X + sourceSize.Width > (s32)renderTargetSize.Width)
			{
				sourceSize.Width -= (targetPos.X + sourceSize.Width) - renderTargetSize.Width;
				if (sourceSize.Width <= 0)
					return;
			}

			if (targetPos.Y < 0)
			{
				sourceSize.Height += targetPos.Y;
				if (sourceSize.Height <= 0)
					return;

				sourcePos.Y -= targetPos.Y;
				targetPos.Y = 0;
			}

			if (targetPos.Y + sourceSize.Height > (s32)renderTargetSize.Height)
			{
				sourceSize.Height -= (targetPos.Y + sourceSize.Height) - renderTargetSize.Height;
				if (sourceSize.Height <= 0)
					return;
			}

			// ok, we've clipped everything.
			// now draw it.
			//
			core::rect<f32> tcoords;
			tcoords.UpperLeftCorner.X = (((f32)sourcePos.X)) / texture->getOriginalSize().Width;
			tcoords.UpperLeftCorner.Y = (((f32)sourcePos.Y)) / texture->getOriginalSize().Height;
			tcoords.LowerRightCorner.X = tcoords.UpperLeftCorner.X + ((f32)(sourceSize.Width) / texture->getOriginalSize().Width);
			tcoords.LowerRightCorner.Y = tcoords.UpperLeftCorner.Y + ((f32)(sourceSize.Height) / texture->getOriginalSize().Height);

			const core::rect<s32> poss(targetPos, sourceSize);

			S3DVertex vtx[4];
			vtx[0] = S3DVertex((f32)poss.UpperLeftCorner.X, (f32)poss.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, color,
				tcoords.UpperLeftCorner.X, tcoords.UpperLeftCorner.Y);
			vtx[1] = S3DVertex((f32)poss.LowerRightCorner.X, (f32)poss.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, color,
				tcoords.LowerRightCorner.X, tcoords.UpperLeftCorner.Y);
			vtx[2] = S3DVertex((f32)poss.LowerRightCorner.X, (f32)poss.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, color,
				tcoords.LowerRightCorner.X, tcoords.LowerRightCorner.Y);
			vtx[3] = S3DVertex((f32)poss.UpperLeftCorner.X, (f32)poss.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, color,
				tcoords.UpperLeftCorner.X, tcoords.LowerRightCorner.Y);

			s16 indices[6] = { 0, 1, 2, 0, 2, 3 };

			setRenderStates2DMode(color.getAlpha() < 255, true, useAlphaChannelOfTexture);

			draw2DVertexPrimitiveList(vtx, 4, indices, 2, EVT_STANDARD, scene::EPT_TRIANGLES, EIT_16BIT);
		}

		void CD3D11Driver::draw2DImageBatch(const video::ITexture* texture,
			const core::array<core::position2d<s32> >& positions,
			const core::array<core::rect<s32> >& sourceRects,
			const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			disableTextures(1);

			if (!setActiveTexture(0, const_cast<video::ITexture*>(texture)))
				return;

			const irr::u32 drawCount = core::min_<u32>(positions.size(), sourceRects.size());
			const core::dimension2d<u32>& renderTargetSize = getCurrentRenderTargetSize();

			core::array<S3DVertex> vtx(drawCount * 4);
			core::array<u16> indices(drawCount * 6);

			for (u32 i = 0; i < drawCount; ++i)
			{
				core::position2d<s32> targetPos = positions[i];
				core::position2d<s32> sourcePos = sourceRects[i].UpperLeftCorner;
				// This needs to be signed as it may go negative.
				core::dimension2d<s32> sourceSize(sourceRects[i].getSize());

				if (clipRect)
				{
					if (targetPos.X < clipRect->UpperLeftCorner.X)
					{
						sourceSize.Width += targetPos.X - clipRect->UpperLeftCorner.X;
						if (sourceSize.Width <= 0)
							continue;

						sourcePos.X -= targetPos.X - clipRect->UpperLeftCorner.X;
						targetPos.X = clipRect->UpperLeftCorner.X;
					}

					if (targetPos.X + (s32)sourceSize.Width > clipRect->LowerRightCorner.X)
					{
						sourceSize.Width -= (targetPos.X + sourceSize.Width) - clipRect->LowerRightCorner.X;
						if (sourceSize.Width <= 0)
							continue;
					}

					if (targetPos.Y < clipRect->UpperLeftCorner.Y)
					{
						sourceSize.Height += targetPos.Y - clipRect->UpperLeftCorner.Y;
						if (sourceSize.Height <= 0)
							continue;

						sourcePos.Y -= targetPos.Y - clipRect->UpperLeftCorner.Y;
						targetPos.Y = clipRect->UpperLeftCorner.Y;
					}

					if (targetPos.Y + (s32)sourceSize.Height > clipRect->LowerRightCorner.Y)
					{
						sourceSize.Height -= (targetPos.Y + sourceSize.Height) - clipRect->LowerRightCorner.Y;
						if (sourceSize.Height <= 0)
							continue;
					}
				}

				// clip these coordinates

				if (targetPos.X < 0)
				{
					sourceSize.Width += targetPos.X;
					if (sourceSize.Width <= 0)
						continue;

					sourcePos.X -= targetPos.X;
					targetPos.X = 0;
				}

				if (targetPos.X + sourceSize.Width > (s32)renderTargetSize.Width)
				{
					sourceSize.Width -= (targetPos.X + sourceSize.Width) - renderTargetSize.Width;
					if (sourceSize.Width <= 0)
						continue;
				}

				if (targetPos.Y < 0)
				{
					sourceSize.Height += targetPos.Y;
					if (sourceSize.Height <= 0)
						continue;

					sourcePos.Y -= targetPos.Y;
					targetPos.Y = 0;
				}

				if (targetPos.Y + sourceSize.Height > (s32)renderTargetSize.Height)
				{
					sourceSize.Height -= (targetPos.Y + sourceSize.Height) - renderTargetSize.Height;
					if (sourceSize.Height <= 0)
						continue;
				}

				// ok, we've clipped everything.
				// now draw it.

				core::rect<f32> tcoords;
				tcoords.UpperLeftCorner.X = (((f32)sourcePos.X)) / texture->getOriginalSize().Width;
				tcoords.UpperLeftCorner.Y = (((f32)sourcePos.Y)) / texture->getOriginalSize().Height;
				tcoords.LowerRightCorner.X = tcoords.UpperLeftCorner.X + ((f32)(sourceSize.Width) / texture->getOriginalSize().Width);
				tcoords.LowerRightCorner.Y = tcoords.UpperLeftCorner.Y + ((f32)(sourceSize.Height) / texture->getOriginalSize().Height);

				const core::rect<s32> poss(targetPos, sourceSize);

				vtx.push_back(S3DVertex((f32)poss.UpperLeftCorner.X, (f32)poss.UpperLeftCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, color,
					tcoords.UpperLeftCorner.X, tcoords.UpperLeftCorner.Y));
				vtx.push_back(S3DVertex((f32)poss.LowerRightCorner.X, (f32)poss.UpperLeftCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, color,
					tcoords.LowerRightCorner.X, tcoords.UpperLeftCorner.Y));
				vtx.push_back(S3DVertex((f32)poss.LowerRightCorner.X, (f32)poss.LowerRightCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, color,
					tcoords.LowerRightCorner.X, tcoords.LowerRightCorner.Y));
				vtx.push_back(S3DVertex((f32)poss.UpperLeftCorner.X, (f32)poss.LowerRightCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, color,
					tcoords.UpperLeftCorner.X, tcoords.LowerRightCorner.Y));

				const u32 curPos = vtx.size() - 4;
				indices.push_back(0 + curPos);
				indices.push_back(1 + curPos);
				indices.push_back(2 + curPos);

				indices.push_back(0 + curPos);
				indices.push_back(2 + curPos);
				indices.push_back(3 + curPos);
			}

			if (vtx.size())
			{
				setRenderStates2DMode(color.getAlpha() < 255, true, useAlphaChannelOfTexture);

				// Draw
				draw2DVertexPrimitiveList(vtx.pointer(), vtx.size(), indices.pointer(), indices.size() / 3, EVT_STANDARD, scene::EPT_TRIANGLES, EIT_16BIT);
			}
		}

		void CD3D11Driver::draw2DRectangle(const core::rect<s32>& position,
			SColor colorLeftUp, SColor colorRightUp, SColor colorLeftDown, SColor colorRightDown,
			const core::rect<s32>* clip)
		{
			core::rect<s32> pos(position);

			if (clip)
				pos.clipAgainst(*clip);

			if (!pos.isValid())
				return;

			S3DVertex vtx[4];
			vtx[0] = S3DVertex((f32)pos.UpperLeftCorner.X, (f32)pos.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, colorLeftUp, 0.0f, 0.0f);
			vtx[1] = S3DVertex((f32)pos.LowerRightCorner.X, (f32)pos.UpperLeftCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, colorRightUp, 0.0f, 1.0f);
			vtx[2] = S3DVertex((f32)pos.LowerRightCorner.X, (f32)pos.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, colorRightDown, 1.0f, 0.0f);
			vtx[3] = S3DVertex((f32)pos.UpperLeftCorner.X, (f32)pos.LowerRightCorner.Y, 0.0f,
				0.0f, 0.0f, 0.0f, colorLeftDown, 1.0f, 1.0f);

			s16 indices[6] = { 0, 1, 2, 0, 2, 3 };

			disableTextures();

			setRenderStates2DMode(
				colorLeftUp.getAlpha() < 255 ||
				colorRightUp.getAlpha() < 255 ||
				colorLeftDown.getAlpha() < 255 ||
				colorRightDown.getAlpha() < 255, false, false);

			// Draw
			draw2DVertexPrimitiveList(vtx, 4, indices, 2, video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_16BIT);
		}
		void CD3D11Driver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
			irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
			const irr::core::array <core::rect<s32>>* clip)
		{
			if (pos.size() != colorLeftUp.size() || pos.size() != colorRightUp.size() || pos.size() != colorLeftDown.size() || pos.size() != colorRightDown.size())
				return;

			core::array<S3DVertex> vtx(pos.size() * 4);
			core::array<u16> indices(pos.size() * 6);

			for (u32 i = 0; i < pos.size(); ++i)
			{
				core::rect<s32> position(pos[i]);

				if (clip)
					position.clipAgainst((*clip)[i]);

				if (!position.isValid())
					continue;

				vtx.push_back(S3DVertex((f32)position.UpperLeftCorner.X, (f32)position.UpperLeftCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, colorLeftUp[i], 0.0f, 0.0f));
				vtx.push_back(S3DVertex((f32)position.LowerRightCorner.X, (f32)position.UpperLeftCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, colorRightUp[i], 0.0f, 1.0f));
				vtx.push_back(S3DVertex((f32)position.LowerRightCorner.X, (f32)position.LowerRightCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, colorRightDown[i], 1.0f, 0.0f));
				vtx.push_back(S3DVertex((f32)position.UpperLeftCorner.X, (f32)position.LowerRightCorner.Y, 0.0f,
					0.0f, 0.0f, 0.0f, colorLeftDown[i], 1.0f, 1.0f));
			}
			for (int j = 0; j < pos.size(); j++)
			{
				const u32 curPos = j * 4;
				indices.push_back(0 + curPos);
				indices.push_back(1 + curPos);
				indices.push_back(2 + curPos);

				indices.push_back(0 + curPos);
				indices.push_back(2 + curPos);
				indices.push_back(3 + curPos);
			}
			disableTextures();

			setRenderStates2DMode(
				colorLeftUp[0].getAlpha() < 255 ||
				colorRightUp[0].getAlpha() < 255 ||
				colorLeftDown[0].getAlpha() < 255 ||
				colorRightDown[0].getAlpha() < 255, false, false);

			// Draw
			draw2DVertexPrimitiveList(vtx.pointer(), vtx.size(), indices.pointer(), indices.size() / 3, video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_16BIT);

		}


		void CD3D11Driver::draw2DLine(const core::position2d<s32>& start,
			const core::position2d<s32>& end, SColor color)
		{
			if (start == end)
				drawPixel(start.X, start.Y, color);
			else
			{
				disableTextures();

				// thanks to Vash TheStampede who sent in his implementation
				S3DVertex vtx[2];
				vtx[0] = S3DVertex((f32)start.X + 0.375f, (f32)start.Y + 0.375f, 0.0f,
					0.0f, 0.0f, 0.0f, // normal
					color, 0.0f, 0.0f); // texture

				vtx[1] = S3DVertex((f32)end.X + 0.375f, (f32)end.Y + 0.375f, 0.0f,
					0.0f, 0.0f, 0.0f,
					color, 0.0f, 0.0f);

				setRenderStates2DMode(color.getAlpha() < 255, false, false);

				const u16 indices[2] = { 0, 1 };
				draw2DVertexPrimitiveList(vtx, 2, indices, 1, EVT_STANDARD, scene::EPT_LINES, EIT_16BIT);
			}
		}

		void CD3D11Driver::drawPixel(u32 x, u32 y, const SColor& color)
		{
			const core::dimension2d<u32>& renderTargetSize = getCurrentRenderTargetSize();

			if (x > (u32)renderTargetSize.Width || y > (u32)renderTargetSize.Height)
				return;

			disableTextures();

			S3DVertex vertex((f32)x + 0.375f, (f32)y + 0.375f, 0.f, 0.f, 0.f, 0.f, color, 0.f, 0.f);

			setRenderStates2DMode(color.getAlpha() < 255, false, false);

			draw2DVertexPrimitiveList(&vertex, 1, 0, 1, EVT_STANDARD, scene::EPT_POINTS, EIT_16BIT);
		}

		void CD3D11Driver::draw3DLine(const core::vector3df& start,
			const core::vector3df& end, SColor color)
		{
			disableTextures();

			video::S3DVertex v[2];
			v[0].Color = color;
			v[1].Color = color;
			v[0].Pos = start;
			v[1].Pos = end;

			s16 indices[2] = { 0, 1 };

			// Bind input layout
			irr::core::matrix4 view = getTransform(ETS_VIEW);



			setRenderStates2DMode(color.getAlpha() < 255, false, false);
			setTransform(video::ETS_VIEW, view);
			//draw2DVertexPrimitiveList(vtx, 2, 0, 1, EVT_STANDARD, scene::EPT_LINES, EIT_16BIT);
			uploadVertexData(v, 2, 0, 1, EVT_STANDARD, EIT_16BIT);
			BridgeCalls->setInputLayout(getVertexDescriptor(EVT_STANDARD), getRendererFor(Material.MaterialType));

			renderArray(2, 0, irr::scene::E_PRIMITIVE_TYPE::EPT_LINES);
		}

		const wchar_t* CD3D11Driver::getName() const
		{
			return Name.c_str();
		}

		void CD3D11Driver::deleteAllDynamicLights()
		{
			RequestedLights.clear();

			CNullDriver::deleteAllDynamicLights();
		}

		s32 CD3D11Driver::addDynamicLight(const SLight& light)
		{
			CNullDriver::addDynamicLight(light);

			RequestedLights.push_back(RequestedLight(light));

			return (s32)(RequestedLights.size() - 1);
		}

		void CD3D11Driver::turnLightOn(s32 lightIndex, bool turnOn)
		{
			if (lightIndex < 0 || lightIndex >= (s32)RequestedLights.size())
				return;

			RequestedLight& requestedLight = RequestedLights[lightIndex];
			requestedLight.DesireToBeOn = turnOn;
		}

		u32 CD3D11Driver::getMaximalDynamicLightAmount() const
		{
			return MaxActiveLights;
		}

		void CD3D11Driver::setAmbientLight(const SColorf& color)
		{
			AmbientLight = color;
		}

		void CD3D11Driver::drawStencilShadowVolume(const core::array<core::vector3df>& triangles, bool zfail, u32 debugDataVisible)
		{
			const u32 count = triangles.size() / 3 * 3;
			if (!Params.Stencilbuffer || !count)
				return;

			core::array<S3DVertex> vertices(count);
			core::array<u32> indices(count);
			for (u32 i = 0; i < count; ++i)
			{
				vertices.push_back(S3DVertex(triangles[i], core::vector3df(), SColor(255, 255, 255, 255), core::vector2df()));
				indices.push_back(i);
			}

			SMaterial volume;
			volume.Lighting = false;
			volume.ZWriteEnable = false;
			volume.ZBuffer = ECFN_GREATER; // reversed depth
			volume.ColorMask = ECP_NONE;
			volume.BackfaceCulling = false;
			volume.Wireframe = (debugDataVisible & scene::EDS_MESH_WIRE_OVERLAY) != 0;
			volume.Stencil.Enable = true;
			if (zfail)
			{
				volume.Stencil.Back.DepthFailOp = ESO_INCR;
				volume.Stencil.Front.DepthFailOp = ESO_DECR;
			}
			else
			{
				volume.Stencil.Front.PassOp = ESO_INCR;
				volume.Stencil.Back.PassOp = ESO_DECR;
			}
			drawWithMaterial(volume, vertices, indices);
		}

		void CD3D11Driver::drawStencilShadow(bool clearStencilBuffer,
			video::SColor leftUpEdge, video::SColor rightUpEdge,
			video::SColor leftDownEdge, video::SColor rightDownEdge)
		{
			if (!Params.Stencilbuffer)
				return;

			core::array<S3DVertex> vertices(4);
			vertices.push_back(S3DVertex(-1.0f, 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, leftUpEdge, 0.0f, 0.0f));
			vertices.push_back(S3DVertex(1.0f, 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, rightUpEdge, 1.0f, 0.0f));
			vertices.push_back(S3DVertex(-1.0f, -1.0f, 0.5f, 0.0f, 0.0f, 0.0f, leftDownEdge, 0.0f, 1.0f));
			vertices.push_back(S3DVertex(1.0f, -1.0f, 0.5f, 0.0f, 0.0f, 0.0f, rightDownEdge, 1.0f, 1.0f));
			const u32 corners[6] = { 0, 1, 2, 2, 1, 3 };
			core::array<u32> indices(6);
			for (u32 corner : corners)
				indices.push_back(corner);

			SMaterial fill;
			fill.MaterialType = EMT_TRANSPARENT_VERTEX_ALPHA; // hands on the alpha of the corners
			fill.Lighting = false;
			fill.ZWriteEnable = false;
			fill.ZBuffer = ECFN_DISABLED;
			fill.BackfaceCulling = false;
			fill.BlendOperation = EBO_ADD;
			fill.BlendFactor = pack_textureBlendFuncSeparate(EBF_SRC_ALPHA, EBF_ONE_MINUS_SRC_ALPHA, EBF_ONE, EBF_ONE_MINUS_SRC_ALPHA);
			// Where the volumes left something: 0 differs from the stored value.
			fill.Stencil.Enable = true;
			fill.Stencil.Front.Func = fill.Stencil.Back.Func = ECFN_NOTEQUAL;

			const core::matrix4 world = getTransform(ETS_WORLD), view = getTransform(ETS_VIEW), projection = getTransform(ETS_PROJECTION);
			setTransform(ETS_WORLD, core::IdentityMatrix);
			setTransform(ETS_VIEW, core::IdentityMatrix);
			setTransform(ETS_PROJECTION, core::IdentityMatrix);
			drawWithMaterial(fill, vertices, indices);
			setTransform(ETS_WORLD, world);
			setTransform(ETS_VIEW, view);
			setTransform(ETS_PROJECTION, projection);

			if (clearStencilBuffer && CurrentDepthView && !writesReadOnly(false, true))
				Context->ClearDepthStencilView(CurrentDepthView, D3D11_CLEAR_STENCIL, 0.0f, 0);
		}

		void CD3D11Driver::drawWithMaterial(const SMaterial& material, const core::array<S3DVertex>& vertices, const core::array<u32>& indices)
		{
			const SMaterial before = Material;
			setMaterial(material);
			if (setRenderStates3DMode((CD3D11VertexDescriptor*)getVertexDescriptor(EVT_STANDARD)))
				draw2DVertexPrimitiveList(vertices.const_pointer(), vertices.size(), indices.const_pointer(), indices.size() / 3,
					EVT_STANDARD, scene::EPT_TRIANGLES, EIT_32BIT);
			setMaterial(before);
		}

		u32 CD3D11Driver::getMaximalPrimitiveCount() const
		{
			return 0x7fffffff;
		}

		void CD3D11Driver::setTextureCreationFlag(E_TEXTURE_CREATION_FLAG flag, bool enabled)
		{
			if (flag == video::ETCF_CREATE_MIP_MAPS && !queryFeature(EVDF_MIP_MAP))
				enabled = false;

			CNullDriver::setTextureCreationFlag(flag, enabled);
		}

		void CD3D11Driver::OnResize(const core::dimension2d<u32>& size)
		{
			if (!Device || !SwapChain)
				return;

			// Reached from IrrlichtDevice::run(), which the application calls with a scene open.
			if (SceneOpen)
			{
				PendingResize = size;
				ResizePending = true;
				return;
			}
			applyResize(size);
		}

		void CD3D11Driver::applyResize(const core::dimension2d<u32>& size)
		{
			if (size == ScreenSize && present.BufferDesc.Width == size.Width && present.BufferDesc.Height == size.Height)
				return;

			CNullDriver::OnResize(size);
			present.BufferDesc.Width = size.Width;
			present.BufferDesc.Height = size.Height;
			ScreenSize = size;

			reset(SwapchainColorSpace);
		}

		bool CD3D11Driver::setComputeState()
		{
			if (!Device)
				return false;

			BridgeCalls->unbindBuffers();

			if (CurrentRenderMode != ERM_COMPUTE)
			{
				Transformation3DChanged = true;
				ResetRenderStates = true;
			}

			takeMaterialRenderers();
			//if (ResetRenderStates || LastMaterial != Material)
			{
				// unset old material
				if (CurrentRenderMode == ERM_COMPUTE &&
					LastMaterial.MaterialType != Material.MaterialType &&
					LastMaterial.MaterialType >= 0 && LastMaterial.MaterialType < (s32)getMaterialRendererCount())
					getRendererFor(LastMaterial.MaterialType)->OnUnsetMaterial();

				// set new material.
				if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
					getRendererFor(Material.MaterialType)->OnSetMaterial(
						Material, LastMaterial, ResetRenderStates, this);
			}

			BridgeCalls->setShaderResources(SamplerDesc, CurrentTexture);

			bool shaderOK = true;
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
				shaderOK = getRendererFor(Material.MaterialType)->OnCompute(this);

			ResetRenderStates = false;

			CurrentRenderMode = ERM_COMPUTE;
			LastMaterial = Material;

			return shaderOK;


		}

		//! sets the needed renderstates
		bool CD3D11Driver::setRenderStates3DMode(CD3D11VertexDescriptor* vType)
		{
			if (!Device)
				return false;

			if (CurrentRenderMode != ERM_3D)
			{
				Transformation3DChanged = true;

				DepthStencilDesc.StencilEnable = FALSE;

				ResetRenderStates = true;
			}

			const bool taken = takeMaterialRenderers();
			if (taken || ResetRenderStates || LastMaterial != Material)
			{
				// unset old material
				if (CurrentRenderMode == ERM_3D &&
					LastMaterial.MaterialType != Material.MaterialType &&
					LastMaterial.MaterialType >= 0 && LastMaterial.MaterialType < (s32)getMaterialRendererCount())
					getRendererFor(LastMaterial.MaterialType)->OnUnsetMaterial();

				// set new material.
				if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
					getRendererFor(Material.MaterialType)->OnSetMaterial(
						Material, LastMaterial, ResetRenderStates, this);
				applyBlendState(Material);
				LastMaterial = Material;
			}

			BridgeCalls->setShaderResources(SamplerDesc, CurrentTexture);

			bool shaderOK = true;
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
				shaderOK = getRendererFor(Material.MaterialType)->OnRender(this, vType);

			ResetRenderStates = false;

			CurrentRenderMode = ERM_3D;

			return shaderOK;
		}

		static void setD3D11Blend(D3D11_RENDER_TARGET_BLEND_DESC& target, const SMaterialBlend& blend)
		{
			auto operation = [](E_BLEND_OPERATION operation) -> D3D11_BLEND_OP
			{
				switch (operation)
				{
				case EBO_SUBTRACT: return D3D11_BLEND_OP_SUBTRACT;
				case EBO_REVSUBTRACT: return D3D11_BLEND_OP_REV_SUBTRACT;
				case EBO_MIN: case EBO_MIN_FACTOR: case EBO_MIN_ALPHA: return D3D11_BLEND_OP_MIN;
				case EBO_MAX: case EBO_MAX_FACTOR: case EBO_MAX_ALPHA: return D3D11_BLEND_OP_MAX;
				default: return D3D11_BLEND_OP_ADD;
				}
			};
			target.BlendEnable = TRUE;
			target.SrcBlend = getD3D11Blend(blend.SrcColor, false);
			target.DestBlend = getD3D11Blend(blend.DstColor, false);
			target.BlendOp = operation(blend.ColorOp);
			target.SrcBlendAlpha = getD3D11Blend(blend.SrcAlpha, true);
			target.DestBlendAlpha = getD3D11Blend(blend.DstAlpha, true);
			target.BlendOpAlpha = operation(blend.AlphaOp);
		}

		void CD3D11Driver::applyBlendState(const SMaterial& material)
		{
			D3D11_RENDER_TARGET_BLEND_DESC& first = BlendDesc.RenderTarget[0];
			SMaterialBlend blend;
			// Without factors the operation alone leaves the blending of the material type.
			if (blend.read(material, 0))
			{
				setD3D11Blend(first, blend);
				// Some material types write every channel whatever ColorMask says.
				first.RenderTargetWriteMask = getColorWriteEnable((E_COLOR_PLANE)material.ColorMask);
			}

			// The logic operation and a second pixel shader output don't go with blending per target.
			if (!material.TargetBlendOperation || BlendDesc.LogicOpEnable || blendsWithSecondSource(first))
				return;
			for (u32 i = 1; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
			{
				if (!blend.read(material, i))
					continue;
				if (!BlendDesc.IndependentBlendEnable)
				{
					BlendDesc.IndependentBlendEnable = TRUE;
					for (u32 other = 1; other < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++other)
						BlendDesc.RenderTarget[other] = first;
				}
				setD3D11Blend(BlendDesc.RenderTarget[i], blend);
				if (blend.BadSource)
					warnSecondSource();
			}
		}

		bool CD3D11Driver::blendsWithSecondSource(const D3D11_RENDER_TARGET_BLEND_DESC& target)
		{
			auto second = [](D3D11_BLEND factor) { return factor >= D3D11_BLEND_SRC1_COLOR; };
			return target.BlendEnable && (second(target.SrcBlend) || second(target.DestBlend) ||
				second(target.SrcBlendAlpha) || second(target.DestBlendAlpha));
		}

		void CD3D11Driver::warnSecondSource()
		{
			if (!WarnedSrc1OnMrtSlot)
				os::Printer::log("CD3D11Driver: EBF_SRC1_* is only valid on render target 0, using EBF_ONE on the "
					"other targets", ELL_WARNING);
			WarnedSrc1OnMrtSlot = true;
		}

		void CD3D11Driver::setRenderStates2DMode(bool alpha, bool texture, bool alphaChannel)
		{
			if (!Device)
				return;

			// The size as well: a resize or another target between two 2D draws changes the projection.
			if (CurrentRenderMode != ERM_2D || Transformation3DChanged || Projection2DSize != getCurrentRenderTargetSize())
			{
				// unset last 3d material
				if (CurrentRenderMode == ERM_3D)
				{
					if (static_cast<u32>(LastMaterial.MaterialType) < getMaterialRendererCount())
						getRendererFor(LastMaterial.MaterialType)->OnUnsetMaterial();
				}

				if (!OverrideMaterial2DEnabled)
				{
					OverrideMaterial2D.Lighting = false;
					Material = OverrideMaterial2D;

					OverrideMaterial2D.ZWriteEnable = false;
					OverrideMaterial2D.ZBuffer = false;

					getRendererFor(OverrideMaterial2D.MaterialType)->OnSetMaterial(
						Material, LastMaterial, true, this);
					LastMaterial = OverrideMaterial2D;
					DepthStencilDesc.StencilEnable = FALSE;
					DepthStencilDesc.DepthEnable = FALSE;
					DepthStencilDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
					OverrideMaterial2DEnabled = true;
				}

				core::matrix4 m;

				// Set world to identity
				setTransform(ETS_WORLD, core::IdentityMatrix);

				// Set view to identity
				setTransform(ETS_VIEW, core::IdentityMatrix);

				// Adjust projection
				const core::dimension2d<u32>& renderTargetSize = getCurrentRenderTargetSize();
				m.buildProjectionMatrixOrthoLH(f32(renderTargetSize.Width), f32(-(s32)(renderTargetSize.Height)), -1.0, 1.0);
				m.setTranslation(core::vector3df(-1, 1, 0));
				setTransform(ETS_PROJECTION, m);
				Projection2DSize = renderTargetSize;

				Transformation3DChanged = false;
			}

			takeMaterialRenderers();
			if (OverrideMaterial2DEnabled)
			{
				OverrideMaterial2D.Lighting = false;

				Material = OverrideMaterial2D;
				getRendererFor(OverrideMaterial2D.MaterialType)->OnSetMaterial(
					Material, LastMaterial, false, this);
				LastMaterial = OverrideMaterial2D;
			}

			// no alphaChannel without texture
			alphaChannel &= texture;

			if (alpha || alphaChannel)
			{
				BlendDesc.RenderTarget[0].BlendEnable = true;
				BlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
				BlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
				// The alpha drawn goes to the target, as without blending and as EMT_TRANSPARENT_ALPHA_CHANNEL.
				BlendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
			}
			else
			{
				BlendDesc.RenderTarget[0].BlendEnable = false;
			}

			if (texture)
			{
				if (!Matrices[ETS_TEXTURE_0].isIdentity())
					setTransform(ETS_TEXTURE_0, core::IdentityMatrix);

				Transformation3DChanged = false;
			}

			BridgeCalls->setShaderResources(SamplerDesc, CurrentTexture);
			getRendererFor(OverrideMaterial2D.MaterialType)->OnRender(this, getVertexDescriptor(video::EVT_STANDARD));
			DepthStencilDesc.DepthEnable = FALSE;
			DepthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;

			CurrentRenderMode = ERM_2D;
		}

		void CD3D11Driver::setBasicRenderStates(const SMaterial& material, const SMaterial& lastMaterial,
			bool resetAllRenderstates)
		{
			// Always from the defaults, whatever the caller asks for: the descriptions are compared as a
			// whole before anything reaches the device, and what a material leaves unset must not depend
			// on the one drawn before it.
			resetAllRenderstates = true;
			{
				// init states description
				BlendDesc.reset();
				// The per-target blend/mask of the bound MRT set survives the reset: the material
				// only owns RenderTarget[0], slots 1..7 belong to setRenderTarget(array).
				if (MrtBlendActive)
				{
					BlendDesc.IndependentBlendEnable = TRUE;
					for (u32 i = 1; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
						BlendDesc.RenderTarget[i] = MrtBlendDesc.RenderTarget[i];
				}
				RasterizerDesc.reset();
				DepthStencilDesc.reset();
				for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
					SamplerDesc[i].reset();
			}

			// material properties (ambient, diffuse, etc, and lighthing)
			// handled in MaterialRenderers (shader)

			// fillmode
			if (material.Wireframe)
				RasterizerDesc.FillMode = D3D11_FILL_WIREFRAME;
			else
				RasterizerDesc.FillMode = D3D11_FILL_SOLID;

			// multisample
			if (FeatureEnabled[EVDF_TEXTURE_MULTISAMPLING])
				RasterizerDesc.MultisampleEnable = true;

			// shademode (Flat or Gouraud)
			// handled in MaterialRenderers (shader)

			// lighting
			// handled in MaterialRenderers (shader)

			// zbuffer
			DepthStencilDesc.DepthEnable = (material.ZBuffer == ECFN_DISABLED) ? false : true;
			DepthStencilDesc.DepthFunc = getDepthFunction((E_COMPARISON_FUNC)material.ZBuffer);

			// zwrite
			if (material.ZWriteEnable && (AllowZWriteOnTransparent || (!material.isTransparent() && !getRendererFor(material.MaterialType)->isTransparent())))
			{
				DepthStencilDesc.DepthWriteMask = material.ZWriteEnable ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
			}
			else
			{
				DepthStencilDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			}

			// back face culling
			if (material.FrontfaceCulling)
				RasterizerDesc.CullMode = D3D11_CULL_FRONT;
			else if (material.BackfaceCulling)
				RasterizerDesc.CullMode = D3D11_CULL_BACK;
			else
				RasterizerDesc.CullMode = D3D11_CULL_NONE;

			// fog
			// handled in MaterialRenderers (shader)

			// specular highlights
			// handled in MaterialRenderers (shader)

			// normalization
			// handled in MaterialRenderers (shader)

			// Color Mask
			// multiple color masks and independent blend will be handled in setRenderTarget
			BlendDesc.RenderTarget[0].RenderTargetWriteMask =
				((material.ColorMask & ECP_RED) ? D3D11_COLOR_WRITE_ENABLE_RED : 0) |
				((material.ColorMask & ECP_GREEN) ? D3D11_COLOR_WRITE_ENABLE_GREEN : 0) |
				((material.ColorMask & ECP_BLUE) ? D3D11_COLOR_WRITE_ENABLE_BLUE : 0) |
				((material.ColorMask & ECP_ALPHA) ? D3D11_COLOR_WRITE_ENABLE_ALPHA : 0);

			// Polygon offset
			if (queryFeature(EVDF_POLYGON_OFFSET))
			{
				const SPolygonOffset offset = getPolygonOffset(material);
				RasterizerDesc.SlopeScaledDepthBias = offset.Slope;
				RasterizerDesc.DepthBias = core::round32(offset.Bias);
				RasterizerDesc.DepthBiasClamp = offset.Clamp;
			}
			RasterizerDesc.DepthClipEnable = !(material.DepthClamp && queryFeature(EVDF_DEPTH_CLAMP));
			// For their warnings: the core API has neither.
			usesDepthBounds(material);
			getShadingRate(material, 0);

			if (material.Stencil.Enable && queryFeature(EVDF_STENCIL_STATE))
			{
				auto face = [this](const SStencilFace& from) -> D3D11_DEPTH_STENCILOP_DESC
				{
					// D3D11_STENCIL_OP lists the E_STENCIL_OP values in the same order, from 1.
					return { static_cast<D3D11_STENCIL_OP>(from.FailOp + 1), static_cast<D3D11_STENCIL_OP>(from.DepthFailOp + 1),
						static_cast<D3D11_STENCIL_OP>(from.PassOp + 1),
						from.Func == ECFN_DISABLED ? D3D11_COMPARISON_ALWAYS : getDepthFunction((E_COMPARISON_FUNC)from.Func) };
				};
				DepthStencilDesc.StencilEnable = TRUE;
				DepthStencilDesc.StencilReadMask = material.Stencil.ReadMask;
				DepthStencilDesc.StencilWriteMask = material.Stencil.WriteMask;
				DepthStencilDesc.FrontFace = face(material.Stencil.Front);
				DepthStencilDesc.BackFace = face(material.Stencil.Back);
			}

			// Anti Aliasing
			if (AlphaToCoverageSupport && (material.AntiAliasing & EAAM_ALPHA_TO_COVERAGE))
				BlendDesc.AlphaToCoverageEnable = TRUE;
			else
				BlendDesc.AlphaToCoverageEnable = FALSE;

			// enable antialiasing
			if (Params.AntiAlias)
			{
				if (material.AntiAliasing & (EAAM_SIMPLE | EAAM_QUALITY))
					RasterizerDesc.MultisampleEnable = TRUE;
				else
					RasterizerDesc.MultisampleEnable = FALSE;

				if (material.AntiAliasing & (EAAM_LINE_SMOOTH))
					RasterizerDesc.AntialiasedLineEnable = TRUE;
				else
					RasterizerDesc.AntialiasedLineEnable = FALSE;
			}

			// Sample mask: OMSetBlendState()'s third argument, carried by the blend description.
			BlendDesc.SampleMask = material.SampleMask;
			TargetColorMask = combineColorMasks(PassColorMask, material.TargetColorMask, CurrentRenderTargetCount);

			// Logic op (11.1): E_LOGIC_OP minus ELO_NONE lists the D3D11_LOGIC_OP values in order.
			// Only on a target format that reports logic-op support (integer formats everywhere,
			// UNORM on some hardware; getDriverAttributes() "LogicOpOnUnorm" says which).
			BlendDesc.LogicOpEnable = FALSE;
			BlendDesc.LogicOp = D3D11_LOGIC_OP_NOOP;
			if (material.LogicOp != ELO_NONE)
			{
				if (!queryFeature(EVDF_LOGIC_OP))
				{
					if (!WarnedNoLogicOp)
						os::Printer::log("CD3D11Driver: SMaterial::LogicOp needs EVDF_LOGIC_OP, ignored", ELL_WARNING);
					WarnedNoLogicOp = true;
				}
				else if (!targetsSupportLogicOp())
				{
					if (!WarnedLogicOpFormat)
						os::Printer::log("CD3D11Driver: SMaterial::LogicOp ignored, it needs render targets of a format "
							"with logic ops (use an integer format), all with one color mask", ELL_WARNING);
					WarnedLogicOpFormat = true;
				}
				else
				{
					BlendDesc.LogicOpEnable = TRUE;
					BlendDesc.LogicOp = static_cast<D3D11_LOGIC_OP>(material.LogicOp - 1);
				}
			}

			// Conservative rasterization (11.3).
			if (material.ConservativeRaster && !queryFeature(EVDF_CONSERVATIVE_RASTERIZATION) && !WarnedNoConservativeRaster)
			{
				os::Printer::log("CD3D11Driver: SMaterial::ConservativeRaster needs EVDF_CONSERVATIVE_RASTERIZATION, ignored", ELL_WARNING);
				WarnedNoConservativeRaster = true;
			}
			RasterizerDesc.ConservativeRaster = (material.ConservativeRaster && queryFeature(EVDF_CONSERVATIVE_RASTERIZATION)) ? TRUE : FALSE;

			// thickness
			// handled in MaterialRenderers (shader)

			// texture address mode
			for (u32 st = 0; st < MaxTextureUnits; ++st)
			{
				if (resetAllRenderstates || lastMaterial.TextureLayer[st].LODBias != material.TextureLayer[st].LODBias)
					SamplerDesc[st].MipLODBias = material.TextureLayer[st].LODBias * 0.125f;

				if (resetAllRenderstates || lastMaterial.TextureLayer[st].TextureWrapU != material.TextureLayer[st].TextureWrapU)
					SamplerDesc[st].AddressU = getTextureWrapMode(material.TextureLayer[st].TextureWrapU);

				if (resetAllRenderstates || lastMaterial.TextureLayer[st].TextureWrapV != material.TextureLayer[st].TextureWrapV)
					SamplerDesc[st].AddressV = getTextureWrapMode(material.TextureLayer[st].TextureWrapV);

				SamplerDesc[st].AddressW = getTextureWrapMode(material.TextureLayer[st].TextureWrapW);

				// Bilinear, trilinear, and anisotropic filter
				if (material.TextureLayer[st].BilinearFilter)
				{
					SamplerDesc[st].Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
					SamplerDesc[st].MaxAnisotropy = 0;
				}
				else if (material.TextureLayer[st].TrilinearFilter)
				{
					SamplerDesc[st].Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
					SamplerDesc[st].MaxAnisotropy = 0;
				}
				else if (material.TextureLayer[st].AnisotropicFilter)
				{
					SamplerDesc[st].Filter = D3D11_FILTER_ANISOTROPIC;
					SamplerDesc[st].MaxAnisotropy = material.TextureLayer[st].AnisotropicFilter;
				}

				// Min/max reduction (11.2): the D3D11_FILTER_MINIMUM_* / MAXIMUM_* values are the base
				// filter with bits 8 (and 7) set, so the reduction is added on top of the choice above.
				SamplerDesc[st].Filter = static_cast<D3D11_FILTER>(SamplerDesc[st].Filter & 0x7F);
				SamplerDesc[st].ComparisonFunc = getDepthFunction((E_COMPARISON_FUNC)material.TextureLayer[st].CompareFunc);
				if (material.TextureLayer[st].CompareFunc)
					SamplerDesc[st].Filter = static_cast<D3D11_FILTER>(SamplerDesc[st].Filter | 0x80); // D3D11_FILTER_COMPARISON_*
				else if (material.TextureLayer[st].MinMaxFilter != ETMINF_AVERAGE)
				{
					if (queryFeature(EVDF_MINMAX_FILTER))
						SamplerDesc[st].Filter = static_cast<D3D11_FILTER>(SamplerDesc[st].Filter |
							(material.TextureLayer[st].MinMaxFilter == ETMINF_MINIMUM ? 0x100 : 0x180));
					else if (!WarnedNoMinMaxFilter)
					{
						os::Printer::log("CD3D11Driver: SMaterialLayer::MinMaxFilter needs EVDF_MINMAX_FILTER, ignored", ELL_WARNING);
						WarnedNoMinMaxFilter = true;
					}
				}
				// SMaterialLayer::MinLod: the finest mip the sampler may reach.
				SamplerDesc[st].MinLOD = material.TextureLayer[st].MinLod;
				SamplerDesc[st].MaxLOD = core::max_(material.TextureLayer[st].MaxLod, material.TextureLayer[st].MinLod);

				const SColorf border(material.TextureLayer[st].BorderColor);
				SamplerDesc[st].BorderColor[0] = border.r;
				SamplerDesc[st].BorderColor[1] = border.g;
				SamplerDesc[st].BorderColor[2] = border.b;
				SamplerDesc[st].BorderColor[3] = border.a;
			}
		}

		void CD3D11Driver::setViewPorts(const core::array<core::rect<s32> >& areas)
		{
			if (areas.empty())
				return;
			core::array<SViewport> viewports;
			for (u32 i = 0; i < areas.size(); ++i)
			{
				viewports.push_back(SViewport());
				viewports[i].Area = areas[i];
			}
			applyViewPorts(viewports.const_pointer(), viewports.size());
		}

		// ---------------- Tiled resources (D3D11.2) ----------------

		//! A D3D11_RESOURCE_MISC_TILE_POOL buffer, grown or shrunk in place by ResizeTilePool.
		class CD3D11TilePool : public CTilePoolBase
		{
		public:
			CD3D11TilePool(ID3D11Device2* device, ID3D11DeviceContext2* context)
				: Buffer(0), Device(device), Context(context)
			{
				Device->AddRef();
				Context->AddRef();
			}

			virtual ~CD3D11TilePool()
			{
				if (Buffer)
					Buffer->Release();
				Context->Release();
				Device->Release();
			}

			bool create(u32 tileCount)
			{
				D3D11_BUFFER_DESC desc;
				ZeroMemory(&desc, sizeof(desc));
				// ByteWidth is 32 bits wide; ResizeTilePool() takes a larger pool the rest of the way.
				const u32 first = core::min_(tileCount, 0x7fffu);
				desc.ByteWidth = first * TILED_RESOURCE_TILE_BYTES;
				desc.Usage = D3D11_USAGE_DEFAULT;
				desc.MiscFlags = D3D11_RESOURCE_MISC_TILE_POOL;
				if (FAILED(Device->CreateBuffer(&desc, NULL, &Buffer)))
				{
					os::Printer::log("CD3D11Driver::createTilePool: CreateBuffer(TILE_POOL) failed", ELL_ERROR);
					Buffer = 0;
					return false;
				}
				TileCount = first;
				MappedCount.assign(first, 0);
				return first == tileCount || resize(tileCount);
			}

			virtual bool resize(u32 tileCount) _IRR_OVERRIDE_
			{
				if (tileCount == 0 || !Buffer)
					return false;
				if (tileCount < TileCount && !canShrinkTo(tileCount))
				{
					os::Printer::log("ITilePool::resize: a tile past the new size is still mapped", ELL_ERROR);
					return false;
				}
				if (FAILED(Context->ResizeTilePool(Buffer, (UINT64)tileCount * TILED_RESOURCE_TILE_BYTES)))
				{
					os::Printer::log("ITilePool::resize: ResizeTilePool failed", ELL_ERROR);
					return false;
				}
				TileCount = tileCount;
				MappedCount.resize(tileCount, 0);
				return true;
			}

			ID3D11Buffer* Buffer;

		private:
			ID3D11Device2* Device;
			ID3D11DeviceContext2* Context;
		};

		ID3D11DeviceContext2* CD3D11Driver::getTiledContext() const
		{
			if (!Device2 || !Device)
				return NULL;
			ID3D11DeviceContext* immediate = NULL;
			Device->GetImmediateContext(&immediate);
			if (!immediate)
				return NULL;
			ID3D11DeviceContext2* context2 = NULL;
			immediate->QueryInterface(__uuidof(ID3D11DeviceContext2), reinterpret_cast<void**>(&context2));
			immediate->Release();
			return context2;
		}

		ITilePool* CD3D11Driver::createTilePool(u32 tileCount)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || tileCount == 0)
			{
				os::Printer::log("CD3D11Driver::createTilePool: tiled resources unavailable or empty pool", ELL_ERROR);
				return 0;
			}
			ID3D11DeviceContext2* context = getTiledContext();
			if (!context)
				return 0;
			CD3D11TilePool* pool = new CD3D11TilePool(Device2, context);
			context->Release();
			if (!pool->create(tileCount))
			{
				pool->drop();
				return 0;
			}
			return pool;
		}

		bool CD3D11Driver::queryTileShape(CD3D11Texture* texture) const
		{
			UINT tileCount = 0;
			D3D11_PACKED_MIP_DESC packed = {};
			D3D11_TILE_SHAPE shape = {};
			UINT subresourceCount = texture->NumberOfMipLevels * texture->NumberOfArraySlices;
			std::vector<D3D11_SUBRESOURCE_TILING> tilings(subresourceCount);
			Device2->GetResourceTiling(texture->Texture, &tileCount, &packed, &shape, &subresourceCount, 0, tilings.data());
			if (tileCount == 0 || shape.WidthInTexels == 0)
			{
				os::Printer::log("CD3D11Driver::addTiledTexture: GetResourceTiling reported no tiles", ELL_ERROR);
				return false;
			}
			STiledTextureRecord& out = *texture->getTiledRecord();
			out.Size = texture->getSize();
			out.MipLevels = texture->NumberOfMipLevels;
			out.ArraySlices = texture->NumberOfArraySlices;
			out.Shape.TexelsWide = shape.WidthInTexels;
			out.Shape.TexelsHigh = shape.HeightInTexels;
			out.Shape.TexelsDeep = shape.DepthInTexels;
			out.Shape.TilesWide = out.tilesWide(0);
			out.Shape.TilesHigh = out.tilesHigh(0);
			out.Shape.TilesDeep = 1;
			out.Shape.MipTailStart = packed.NumStandardMips;
			out.Shape.MipTailTiles = packed.NumTilesForPackedMips;
			out.Shape.TotalTiles = tileCount;
			return true;
		}

		ITexture* CD3D11Driver::addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool isRenderTarget)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || IImage::isDepthFormat(format))
			{
				os::Printer::log("CD3D11Driver::addTiledTexture: no tiled resources, or a depth format", name, ELL_ERROR);
				return 0;
			}
			CD3D11Texture* texture = new CD3D11Texture(this, size, name, format, mipLevels, arraySlices,
				isRenderTarget, STiledTextureTag());
			if (texture->getTiledRecord() && queryTileShape(texture))
				addTexture(texture);
			else
			{
				texture->drop();
				return 0;
			}
			texture->drop();
			return texture;
		}

		STiledTextureRecord* CD3D11Driver::getTiledRecord(const ITexture* texture, const c8* caller) const
		{
			STiledTextureRecord* record = texture && texture->getDriverType() == EDT_DIRECT3D11 ?
				static_cast<const CD3D11Texture*>(texture)->getTiledRecord() : NULL;
			if (!record)
				os::Printer::log(caller, "not a tiled texture of this driver", ELL_ERROR);
			return record;
		}

		bool CD3D11Driver::getTileShape(const ITexture* texture, STileShape& out) const
		{
			const STiledTextureRecord* record = getTiledRecord(texture, "CD3D11Driver::getTileShape");
			if (record)
				out = record->Shape;
			return record != NULL;
		}

		namespace
		{
			//! The D3D11 coordinate + size of one region: a box for a standard mip, a linear tile run
			//! (bUseBox = FALSE, X = the first tile) inside the packed tail.
			void fillTileRegion(const STiledTextureRecord& record, const STileRegion& region,
				D3D11_TILED_RESOURCE_COORDINATE& coordinate, D3D11_TILE_REGION_SIZE& size)
			{
				ZeroMemory(&coordinate, sizeof(coordinate));
				ZeroMemory(&size, sizeof(size));
				coordinate.Subresource = D3D11CalcSubresource(region.MipLevel, region.ArraySlice, record.MipLevels);
				coordinate.X = region.X;
				size.NumTiles = region.getTileCount();
				if (record.isMipTail(region.MipLevel))
					return;
				coordinate.Y = region.Y;
				coordinate.Z = region.Z;
				size.bUseBox = TRUE;
				size.Width = region.Width;
				size.Height = static_cast<UINT16>(region.Height);
				size.Depth = static_cast<UINT16>(region.Depth);
			}
		}

		bool CD3D11Driver::updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
			ITilePool* pool, const u32* poolTileIndices)
		{
			STiledTextureRecord* const found = getTiledRecord(texture, "CD3D11Driver::updateTileMappings");
			if (!found)
				return false;
			STiledTextureRecord& record = *found;
			CD3D11TilePool* d3dPool = static_cast<CD3D11TilePool*>(pool);
			if (!record.validate(regions, regionCount, d3dPool, poolTileIndices, "CD3D11Driver::updateTileMappings"))
				return false;
			// Unmapping names a pool too, one the texture maps into: with a null pTilePool an AMD driver
			// drops every mapping of the resource instead of the NULL ranges. No pool, nothing mapped.
			ID3D11Buffer* poolBuffer = pool ? d3dPool->Buffer : NULL;
			if (!pool)
			{
				if (record.PoolRefs.empty())
					return true;
				poolBuffer = static_cast<CD3D11TilePool*>(record.PoolRefs.begin()->first)->Buffer;
			}
			ID3D11DeviceContext2* context = getTiledContext();
			if (!context)
				return false;

			std::vector<D3D11_TILED_RESOURCE_COORDINATE> coordinates(regionCount);
			std::vector<D3D11_TILE_REGION_SIZE> sizes(regionCount);
			std::vector<UINT> rangeFlags(regionCount), rangeStarts(regionCount), rangeCounts(regionCount);
			for (u32 i = 0; i < regionCount; ++i)
			{
				fillTileRegion(record, regions[i], coordinates[i], sizes[i]);
				rangeFlags[i] = pool ? 0 : D3D11_TILE_RANGE_NULL;
				rangeStarts[i] = pool ? poolTileIndices[i] : 0;
				rangeCounts[i] = regions[i].getTileCount();
			}
			const HRESULT hr = context->UpdateTileMappings(static_cast<CD3D11Texture*>(texture)->getTextureResource(),
				regionCount, coordinates.data(), sizes.data(), poolBuffer,
				regionCount, rangeFlags.data(), rangeStarts.data(), rangeCounts.data(), 0);
			// The pool tiles may have been written through another texture.
			if (pool && SUCCEEDED(hr))
				context->TiledResourceBarrier(NULL, NULL);
			context->Release();
			if (FAILED(hr))
			{
				logFormatError(hr, "CD3D11Driver::updateTileMappings: UpdateTileMappings failed");
				return false;
			}

			for (u32 i = 0; i < regionCount; ++i)
			{
				const STileRegion& r = regions[i];
				u32 n = 0;
				for (u32 z = 0; z < r.Depth; ++z)
					for (u32 y = 0; y < r.Height; ++y)
						for (u32 x = 0; x < r.Width; ++x, ++n)
							record.account(STiledTextureRecord::tileKey(coordinates[i].Subresource, r.X + x, r.Y + y, r.Z + z),
								pool ? d3dPool : 0, pool ? poolTileIndices[i] + n : 0);
			}
			return true;
		}

		bool CD3D11Driver::updateTiles(ITexture* texture, const STileRegion& region, const void* data)
		{
			const STiledTextureRecord* const found = getTiledRecord(texture, "CD3D11Driver::updateTiles");
			if (!found || !data)
				return false;
			const STiledTextureRecord& record = *found;
			if (!record.validate(&region, 1, 0, 0, "CD3D11Driver::updateTiles"))
				return false;
			if (record.isMipTail(region.MipLevel))
			{
				os::Printer::log("CD3D11Driver::updateTiles: packed mips have no per-tile layout; write them through lock()", ELL_ERROR);
				return false;
			}
			ID3D11DeviceContext2* context = getTiledContext();
			if (!context)
				return false;
			D3D11_TILED_RESOURCE_COORDINATE coordinate;
			D3D11_TILE_REGION_SIZE size;
			fillTileRegion(record, region, coordinate, size);
			context->UpdateTiles(static_cast<CD3D11Texture*>(texture)->getTextureResource(), &coordinate, &size, data, 0);
			context->Release();
			return true;
		}

		bool CD3D11Driver::formatSupportsLogicOp(DXGI_FORMAT format)
		{
			std::map<DXGI_FORMAT, bool>::iterator cached = LogicOpFormatSupport.find(format);
			if (cached != LogicOpFormatSupport.end())
				return cached->second;
			D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support = {};
			support.InFormat = format;
			bool ok = false;
			if (Device && SUCCEEDED(Device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &support, sizeof(support))))
				ok = (support.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_OUTPUT_MERGER_LOGIC_OP) != 0;
			LogicOpFormatSupport[format] = ok;
			return ok;
		}

		bool CD3D11Driver::targetsSupportLogicOp()
		{
			ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
			Context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, NULL);
			bool supported = !MrtBlendActive && sameColorMasks(TargetColorMask);
			for (ID3D11RenderTargetView* view : views)
			{
				if (!view)
					continue;
				D3D11_RENDER_TARGET_VIEW_DESC desc = {};
				view->GetDesc(&desc);
				supported = supported && formatSupportsLogicOp(desc.Format);
				view->Release();
			}
			return supported;
		}

		E_DRIVER_TYPE CD3D11Driver::getDriverType() const
		{
			return EDT_DIRECT3D11;
		}

		const core::matrix4& CD3D11Driver::getTransform(E_TRANSFORMATION_STATE state) const
		{
			return Matrices[state];
		}

		ITexture* CD3D11Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			return addRenderTargetTexture(size, name, format, 1, 0, 1);
		}

		ITexture* CD3D11Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format,
			u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type)
		{
			return CD3D11Driver::addRenderTargetTexture(size, name, format, sampleCount, sampleQuality, arraySlices, type, 1);
		}

		ITexture* CD3D11Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format,
			u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type, u32 mipLevels)
		{
			if ((type == ETT_CUBE || type == ETT_CUBE_ARRAY) && sampleCount > 1)
			{
				os::Printer::log("Multisampled cube RTTs are not supported, falling back to 1 sample", ELL_WARNING);
				sampleCount = 1;
				sampleQuality = 0;
			}
			if (type == ETT_3D && (sampleCount > 1 || format == ECF_D16 || format == ECF_D32 || format == ECF_D24S8 || format == ECF_DF32S8))
			{
				os::Printer::log("CD3D11Driver::addRenderTargetTexture: a volume has a color format and one sample", name, ELL_ERROR);
				return 0;
			}
			checkMultisampleArray(sampleCount, arraySlices, name);
			if (!checkRenderTargetFormat(format, sampleCount, mipLevels, name))
				return 0;
			CD3D11Texture* tex = new CD3D11Texture(this, size, name, format, arraySlices, sampleCount,
				sampleCount > 1 ? sampleQuality : 0, false, type, mipLevels);
			if (!tex->getTextureResource())
			{
				tex->drop();
				return 0;
			}
			addTexture(tex);
			tex->drop();
			return tex;
		}

		ITexture* CD3D11Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap)
		{
			if (multiSamples <= 1)
				return addRenderTargetTexture(size, name, format, 1, 0, 1, ETT_2D, mipmap ? 0 : 1);
			if (!checkMultisampleTexture(format, queryMultisampleLevels(format, multiSamples), name))
				return nullptr;
			CD3D11Texture* tex = new CD3D11Texture(this, size, name, format, 1, multiSamples, 0, false, ETT_2D, 1, true);
			if (!tex->getTextureResource())
			{
				tex->drop();
				return 0;
			}
			addTexture(tex);
			tex->drop();
			return tex;
		}

		ITexture* CD3D11Driver::addUAVTexture3D(const core::vector3d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 mipLevels)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CD3D11Texture* tex = new CD3D11Texture(this, size, name, format, mipLevels);
			if (!tex->getTextureResource())
			{
				tex->drop();
				return nullptr;
			}
			addTexture(tex);
			tex->drop();
			return tex;
		}

		ITexture* CD3D11Driver::addUAVTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CD3D11Texture* tex = new CD3D11Texture(this, size, name, format, 1, 1, 0, true);
			if (!tex->getTextureResource())
			{
				tex->drop();
				return nullptr;
			}
			addTexture(tex);
			tex->drop();
			return tex;
		}

		video::ITexture* CD3D11Driver::createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData)
		{
			return new CD3D11Texture(surface, this, TextureCreationFlags, name, 1, mipmapData);
		}

		bool CD3D11Driver::queryTextureFormat(ECOLOR_FORMAT format, u32 usage) const
		{
			if (format >= ECF_UNKNOWN || !Device)
				return false;
			UINT support = 0, view = 0;
			if (IImage::isDepthFormat(format))
			{
				if ((usage & (EFU_BLEND | EFU_UNORDERED_ACCESS)) || FAILED(Device->CheckFormatSupport(getDXGIFormat(format), &support)))
					return false;
				Device->CheckFormatSupport(getDepthViewDXGIFormat(format), &view);
				support = (support & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL ? D3D11_FORMAT_SUPPORT_RENDER_TARGET : 0) |
					(view & (D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE));
			}
			else
			{
				const DXGI_FORMAT dxgi = getDXGIFormat(format);
				const bool written = (usage & (EFU_RENDER_TARGET | EFU_BLEND | EFU_UNORDERED_ACCESS)) != 0;
				if (FAILED(Device->CheckFormatSupport(written ? dxgi : getSampledDXGIFormat(dxgi), &support)))
					return false;
			}
			auto lacks = [&](u32 asked, UINT needed) { return (usage & asked) && (support & needed) != needed; };
			return !(lacks(EFU_SAMPLE, D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_LOAD) ||
				lacks(EFU_FILTER, D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) ||
				lacks(EFU_RENDER_TARGET, D3D11_FORMAT_SUPPORT_RENDER_TARGET) ||
				lacks(EFU_BLEND, D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE) ||
				lacks(EFU_UNORDERED_ACCESS, D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW));
		}

		u32 CD3D11Driver::queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const
		{
			UINT quality = 0;
			if (SUCCEEDED(Device->CheckMultisampleQualityLevels(this->getD3DFormatFromColorFormat(format),
				numSamples, &quality)))
			{
				return quality;
			}

			return 0;
		}

		bool CD3D11Driver::copyTexture(ITexture* dest, ITexture* source, u32 destSlice)
		{
			if (!dest || !source || dest == source)
				return false;

			if (dest->getSize() != source->getSize() ||
				dest->getColorFormat() != source->getColorFormat() || dest->getNumMultiSamples() != source->getNumMultiSamples())
			{
				os::Printer::log("copyTexture needs matching size, format and samples.", ELL_ERROR);
				return false;
			}

			CD3D11Texture* destTex = static_cast<CD3D11Texture*>(dest);
			ID3D11Resource* d = destTex->getTextureResource();
			ID3D11Resource* s = static_cast<CD3D11Texture*>(source)->getTextureResource();
			if (!d || !s)
				return false;
			if (destTex->getOwner() != destTex || static_cast<CD3D11Texture*>(source)->getOwner() != source)
			{
				os::Printer::log("copyTexture: not for a texture view", ELL_ERROR);
				return false;
			}

			if (destSlice >= destTex->getNumberOfArraySlices())
			{
				os::Printer::log("copyTexture: destination slice out of range.", ELL_ERROR);
				return false;
			}

			// getColorFormat() reports ECF_A8R8G8B8 for both B8G8R8A8 (plain textures) and
			// R8G8B8A8 (render targets), but a copy between those two DXGI formats is invalid and
			// silently transfers nothing. Compare what the resources actually are.
			{
				D3D11_TEXTURE2D_DESC destDesc, srcDesc;
				ZeroMemory(&destDesc, sizeof(destDesc));
				ZeroMemory(&srcDesc, sizeof(srcDesc));
				ID3D11Texture2D* dest2D = NULL;
				ID3D11Texture2D* src2D = NULL;
				if (SUCCEEDED(d->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&dest2D)) && dest2D)
				{
					dest2D->GetDesc(&destDesc);
					dest2D->Release();
				}
				if (SUCCEEDED(s->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&src2D)) && src2D)
				{
					src2D->GetDesc(&srcDesc);
					src2D->Release();
				}
				if (destDesc.Format != srcDesc.Format)
				{
					os::Printer::log("copyTexture: DXGI formats differ, refusing.", ELL_ERROR);
					return false;
				}
			}

			// Neither may be bound; the caller unbinds the source depth surface first.
			if (destSlice == 0 && destTex->getNumberOfArraySlices() == 1)
			{
				Context->CopyResource(d, s);
			}
			else
			{
				// Whole mip 0 of the source into one slice of the destination.
				const UINT mipLevels = destTex->NumberOfMipLevels ? destTex->NumberOfMipLevels : 1;
				const UINT subresource = D3D11CalcSubresource(0, destSlice, mipLevels);
				Context->CopySubresourceRegion(d, subresource, 0, 0, 0, s, 0, NULL);
			}
			return true;
		}

		CD3D11Texture* CD3D11Driver::checkRegionTexture(ITexture* texture, const c8* caller)
		{
			CD3D11Texture* const own = (texture && texture->getDriverType() == EDT_DIRECT3D11) ? static_cast<CD3D11Texture*>(texture) : NULL;
			if (own && own->getTextureResource() && own->getOwner() == own)
				return own;
			os::Printer::log(caller, (own && own->getOwner() != own) ? "not for a texture view" : "not a texture of this driver", ELL_ERROR);
			return NULL;
		}

		ID3D11Resource* CD3D11Driver::createRegionTexture(const STextureShape& shape, const STextureRegion& region,
			bool staging)
		{
			ID3D11Resource* texture = NULL;
			HRESULT hr;
			if (shape.IsVolume)
			{
				CD3D11_TEXTURE3D_DESC desc((DXGI_FORMAT)shape.NativeFormat, shape.alignToBlocks(region.Width),
					shape.alignToBlocks(region.Height), region.Depth, 1, staging ? 0 : D3D11_BIND_SHADER_RESOURCE,
					staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT, staging ? D3D11_CPU_ACCESS_READ : 0);
				hr = Device->CreateTexture3D(&desc, NULL, reinterpret_cast<ID3D11Texture3D**>(&texture));
			}
			else
			{
				CD3D11_TEXTURE2D_DESC desc((DXGI_FORMAT)shape.NativeFormat, shape.alignToBlocks(region.Width),
					shape.alignToBlocks(region.Height), 1, 1, staging ? 0 : D3D11_BIND_SHADER_RESOURCE,
					staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT, staging ? D3D11_CPU_ACCESS_READ : 0);
				hr = Device->CreateTexture2D(&desc, NULL, reinterpret_cast<ID3D11Texture2D**>(&texture));
			}
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create a texture for a region");
				return NULL;
			}
			return texture;
		}

		//! The box of a region that resolve() accepted.
		static D3D11_BOX getRegionBox(const STextureShape& shape, const STextureRegion& region)
		{
			return CD3D11_BOX(region.X, region.Y, region.Z, region.X + shape.alignToBlocks(region.Width),
				region.Y + shape.alignToBlocks(region.Height), region.Z + region.Depth);
		}

		bool CD3D11Driver::addsBoxToSource() const
		{
			D3D11_FEATURE_DATA_THREADING threading = {};
			return Context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED &&
				SUCCEEDED(Device->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof(threading))) &&
				!threading.DriverCommandLists;
		}

		bool CD3D11Driver::updateTextureRegion(ITexture* texture, const STextureRegion& where, const void* data,
			u32 rowPitch, u32 slicePitch)
		{
			const c8* const caller = "CD3D11Driver::updateTextureRegion";
			CD3D11Texture* const target = checkRegionTexture(texture, caller);
			if (!target || !data)
				return false;
			const STextureShape shape = target->getShape();
			STextureRegion region = where;
			if (!shape.resolve(region, caller))
				return false;
			const STextureRegionLayout layout = shape.getLayout(region);
			if (!rowPitch)
				rowPitch = layout.RowBytes;
			if (!slicePitch)
				slicePitch = rowPitch * layout.Rows;

			const u8* source = static_cast<const u8*>(data);
			if (addsBoxToSource())
				source -= static_cast<size_t>(region.Z) * slicePitch +
					static_cast<size_t>(region.Y / shape.BlockSize) * rowPitch +
					static_cast<size_t>(region.X / shape.BlockSize) * shape.BlockBytes;
			const D3D11_BOX box = getRegionBox(shape, region);
			Context->UpdateSubresource(target->getTextureResource(),
				D3D11CalcSubresource(region.MipLevel, region.ArraySlice, shape.MipLevels), &box, source, rowPitch, slicePitch);
			if (!region.MipLevel)
				target->LevelZeroWritten = true;
			return true;
		}

		bool CD3D11Driver::copyTextureRegion(ITexture* dst, const STextureRegion& dstWhere, ITexture* src,
			const STextureRegion& srcWhere)
		{
			const c8* const caller = "CD3D11Driver::copyTextureRegion";
			CD3D11Texture* const target = checkRegionTexture(dst, caller);
			CD3D11Texture* const source = checkRegionTexture(src, caller);
			if (!target || !source)
				return false;
			const STextureShape dstShape = target->getShape(), srcShape = source->getShape();
			STextureRegion dstRegion = dstWhere, srcRegion = srcWhere;
			if (!resolveTextureCopy(dstShape, dstRegion, srcShape, srcRegion, caller))
				return false;

			const UINT dstSubresource = D3D11CalcSubresource(dstRegion.MipLevel, dstRegion.ArraySlice, dstShape.MipLevels);
			UINT srcSubresource = D3D11CalcSubresource(srcRegion.MipLevel, srcRegion.ArraySlice, srcShape.MipLevels);
			ID3D11Resource* from = source->getTextureResource();
			D3D11_BOX box = getRegionBox(srcShape, srcRegion);
			ID3D11Resource* between = NULL;
			if (target == source)
			{
				// Not allowed within one subresource, and between two of them AMD's driver loses the order
				// against the copies before and after.
				between = createRegionTexture(srcShape, srcRegion, false);
				if (!between)
					return false;
				Context->CopySubresourceRegion(between, 0, 0, 0, 0, from, srcSubresource, &box);
				from = between;
				srcSubresource = 0;
				box = CD3D11_BOX(0, 0, 0, box.right - box.left, box.bottom - box.top, box.back - box.front);
			}
			Context->CopySubresourceRegion(target->getTextureResource(), dstSubresource, dstRegion.X, dstRegion.Y, dstRegion.Z,
				from, srcSubresource, &box);
			if (between)
				between->Release();
			if (!dstRegion.MipLevel)
				target->LevelZeroWritten = true;
			return true;
		}

		ITexture* CD3D11Driver::addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, SSharedTexture& out)
		{
			const c8* const caller = "CD3D11Driver::addSharedTexture";
			Microsoft::WRL::ComPtr<ID3D11Device5> device;
			if (!queryFeature(EVDF_SHARED_TEXTURES) || !isSharableFormat(format, caller) ||
				FAILED(Device->QueryInterface(IID_PPV_ARGS(&device))))
				return 0;
			CD3D11Texture* const texture = static_cast<CD3D11Texture*>(addRenderTargetTexture(size, name, format, 1, 0, 1));
			if (!texture || !texture->Texture)
				return 0;

			auto shared = std::make_unique<CD3D11Texture::SSharedMemory>();
			D3D11_TEXTURE2D_DESC desc;
			static_cast<ID3D11Texture2D*>(texture->Texture)->GetDesc(&desc);
			desc.Format = (DXGI_FORMAT)texture->getShape().NativeFormat; // the texture may be typeless
			desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
			HRESULT hr = Device->CreateTexture2D(&desc, NULL, &shared->Memory);
			if (SUCCEEDED(hr))
				hr = device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&shared->Fence));
			Microsoft::WRL::ComPtr<IDXGIResource1> resource;
			if (SUCCEEDED(hr))
				hr = shared->Memory.As(&resource);
			if (SUCCEEDED(hr))
				hr = resource->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &shared->Handles.Memory);
			if (SUCCEEDED(hr))
				hr = shared->Fence->CreateSharedHandle(NULL, GENERIC_ALL, NULL, &shared->Handles.Fence);
			if (FAILED(hr))
			{
				logFormatError(hr, caller);
				removeTexture(texture);
				return 0;
			}
			describeSharedTexture(EDT_DIRECT3D11, texture, shared->Handles, out);
			texture->Shared = std::move(shared);
			return texture;
		}

		ITexture* CD3D11Driver::openSharedTexture(const SSharedTexture& source, const io::path& name)
		{
			const c8* const caller = "CD3D11Driver::openSharedTexture";
			Microsoft::WRL::ComPtr<ID3D11Device5> device;
			if ((source.Driver != EDT_DIRECT3D11 && source.Driver != EDT_DIRECT3D12) || !source.Memory || !source.Fence ||
				!queryFeature(EVDF_SHARED_TEXTURES) || FAILED(Device->QueryInterface(IID_PPV_ARGS(&device))))
			{
				os::Printer::log(caller, "not a texture shared by a Direct3D driver", ELL_ERROR);
				return 0;
			}
			auto shared = std::make_unique<CD3D11Texture::SSharedMemory>();
			HRESULT hr = device->OpenSharedResource1(source.Memory, IID_PPV_ARGS(&shared->Memory));
			if (SUCCEEDED(hr))
				hr = device->OpenSharedFence(source.Fence, IID_PPV_ARGS(&shared->Fence));
			if (FAILED(hr))
			{
				logFormatError(hr, caller);
				return 0;
			}
			CD3D11Texture* const texture = static_cast<CD3D11Texture*>(addRenderTargetTexture(source.Size, name, source.Format, 1, 0, 1));
			if (!texture || !texture->Texture)
				return 0;
			D3D11_TEXTURE2D_DESC theirs, ours;
			shared->Memory->GetDesc(&theirs);
			static_cast<ID3D11Texture2D*>(texture->Texture)->GetDesc(&ours);
			ours.Format = (DXGI_FORMAT)texture->getShape().NativeFormat;
			if (theirs.Width != ours.Width || theirs.Height != ours.Height || theirs.Format != ours.Format)
			{
				os::Printer::log(caller, "the memory does not fit the size and format", ELL_ERROR);
				removeTexture(texture);
				return 0;
			}
			texture->Shared = std::move(shared);
			return texture;
		}

		u64 CD3D11Driver::copySharedTexture(ITexture* texture, u64 after, bool send)
		{
			const c8* const caller = send ? "CD3D11Driver::sendSharedTexture" : "CD3D11Driver::receiveSharedTexture";
			CD3D11Texture* const own = checkRegionTexture(texture, caller);
			Microsoft::WRL::ComPtr<ID3D11DeviceContext4> context;
			if (!own || !own->Shared || SceneOpen || FAILED(Context->QueryInterface(IID_PPV_ARGS(&context))))
			{
				os::Printer::log(caller, "needs a shared texture, between two scenes", ELL_ERROR);
				return 0;
			}
			CD3D11Texture::SSharedMemory& shared = *own->Shared;
			if (after)
				context->Wait(shared.Fence.Get(), after);
			if (send)
				Context->CopyResource(shared.Memory.Get(), own->Texture);
			else
				Context->CopyResource(own->Texture, shared.Memory.Get());
			const u64 ticket = nextSharedTicket(shared.Last, after);
			const HRESULT hr = context->Signal(shared.Fence.Get(), ticket);
			// The other device waits for it, so it has to leave now.
			Context->Flush();
			if (FAILED(hr))
			{
				logFormatError(hr, caller);
				return 0;
			}
			return ticket;
		}

		bool CD3D11Driver::beginTextureReadback(ITexture* texture, const STextureRegion& where, u32 slot)
		{
			const c8* const caller = "CD3D11Driver::beginTextureReadback";
			CD3D11Texture* const source = checkRegionTexture(texture, caller);
			if (!source)
				return false;
			const STextureShape shape = source->getShape();
			STextureRegion region = where;
			if (slot >= EMCS_MAX_READBACK_SLOTS || !shape.resolve(region, caller))
				return false;

			CD3D11Texture::SReadbackSlot& readback = source->Readbacks[slot];
			readback.Started = false;
			if (readback.Staging && (readback.Width != region.Width || readback.Height != region.Height || readback.Depth != region.Depth))
			{
				readback.Staging->Release();
				readback.Staging = NULL;
			}
			if (!readback.Staging)
				readback.Staging = createRegionTexture(shape, region, true);
			if (!readback.Staging)
				return false;
			readback.Width = region.Width;
			readback.Height = region.Height;
			readback.Depth = region.Depth;
			readback.Layout = shape.getLayout(region);

			const D3D11_BOX box = getRegionBox(shape, region);
			Context->CopySubresourceRegion(readback.Staging, 0, 0, 0, 0, source->getTextureResource(),
				D3D11CalcSubresource(region.MipLevel, region.ArraySlice, shape.MipLevels), &box);
			readback.Recording = Recording;
			readback.Started = true;
			if (profile::on())
				profile::add(profile::Counters.AsyncReadbacks, 1);
			return true;
		}

		bool CD3D11Driver::tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait)
		{
			const c8* const caller = "CD3D11Driver::tryReadTexture";
			CD3D11Texture* const source = checkRegionTexture(texture, caller);
			if (!source || slot >= EMCS_MAX_READBACK_SLOTS || !dst)
				return false;
			CD3D11Texture::SReadbackSlot& readback = source->Readbacks[slot];
			if (!readback.Started || (readback.Recording && !readback.Recording->load()))
				return false;
			if (bytes < readback.Layout.getTotalBytes())
			{
				os::Printer::log(caller, "the destination is smaller than the region", ELL_ERROR);
				return false;
			}

			D3D11_MAPPED_SUBRESOURCE mapped;
			const u64 start = (wait && profile::on()) ? profile::nowNs() : 0;
			const HRESULT hr = Context->Map(readback.Staging, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
			if (start)
				profile::syncWait(EDSS_ASYNC_WAIT, profile::nowNs() - start);
			if (FAILED(hr))
				return false;
			const STextureRegionLayout& layout = readback.Layout;
			layout.copy(dst, layout.RowBytes, static_cast<size_t>(layout.RowBytes) * layout.Rows,
				mapped.pData, mapped.RowPitch, mapped.DepthPitch);
			Context->Unmap(readback.Staging, 0);
			return true;
		}

		void CD3D11Driver::clearZBuffer()
		{
			const UINT planes = (writesReadOnly(true, false) ? 0 : D3D11_CLEAR_DEPTH) | (writesReadOnly(false, true) ? 0 : D3D11_CLEAR_STENCIL);
			if (CurrentDepthView && planes)
				Context->ClearDepthStencilView(CurrentDepthView, planes, 0.0f, 0);
		}

		IImage* CD3D11Driver::createScreenShot(video::ECOLOR_FORMAT format, video::E_RENDER_TARGET target)
		{
			if (target != video::ERT_FRAME_BUFFER)
				return 0;

			if (format == video::ECF_UNKNOWN)
				format = video::ECF_A8R8G8B8;
			if (!HasPresentedFrame)
			{
				os::Printer::log("createScreenShot: no frame presented yet (call after endScene())", ELL_WARNING);
				return NULL;
			}

			// Present() rotates the buffers: the frame just shown is the last one, and buffer 0 the
			// next to draw into.
			ID3D11Texture2D* backBuffer = 0;
			if (FAILED(SwapChain->GetBuffer(present.BufferCount - 1, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
				return NULL;
			D3D11_TEXTURE2D_DESC desc;
			backBuffer->GetDesc(&desc);

			const bool bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
			const bool rgba = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
			const bool hdrBuffer = isHDRColorSpace(SwapchainColorSpace) && desc.Format == getSwapchainBufferFormat(SwapchainColorSpace);
			if (!bgra && !rgba && !hdrBuffer)
			{
				os::Printer::log("createScreenShot: unsupported back buffer format", ELL_WARNING);
				backBuffer->Release();
				return NULL;
			}

			desc.MipLevels = 1;
			desc.ArraySize = 1;
			desc.SampleDesc.Count = 1;
			desc.SampleDesc.Quality = 0;
			desc.Usage = D3D11_USAGE_STAGING;
			desc.BindFlags = 0;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			desc.MiscFlags = 0;
			ID3D11Texture2D* bufftex = 0;
			HRESULT hr = Device->CreateTexture2D(&desc, NULL, &bufftex);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create texture buffer");
				backBuffer->Release();
				return NULL;
			}
			Context->CopyResource(bufftex, backBuffer);
			backBuffer->Release();

			D3D11_MAPPED_SUBRESOURCE mappedData;
			ZeroMemory(&mappedData, sizeof(D3D11_MAPPED_SUBRESOURCE));
			hr = Context->Map(bufftex, 0, D3D11_MAP_READ, 0, &mappedData);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not map texture buffer");
				bufftex->Release();
				return NULL;
			}

			// Rows are RowPitch apart in the staging copy and getPitch() apart in the image.
			// An HDR back buffer is converted to SDR, except scRGB asked for as 16-bit float: copied raw.
			const core::dimension2du size(desc.Width, desc.Height);
			const bool rawFloat = hdrBuffer && SwapchainColorSpace == ESCS_SCRGB_LINEAR && format == video::ECF_A16B16G16R16F;
			SDisplayColorInfo display;
			if (hdrBuffer && !rawFloat)
				getDisplayColorInfo(display);
			IImage* argb = new CImage(rawFloat ? format : video::ECF_A8R8G8B8, size);
			u8* dst = static_cast<u8*>(argb->lock());
			const u32 dstPitch = argb->getPitch();
			for (u32 y = 0; y < size.Height; ++y)
			{
				const u8* srcRow = static_cast<const u8*>(mappedData.pData) + y * mappedData.RowPitch;
				u8* dstRow = dst + y * dstPitch;
				if (rawFloat)
				{
					memcpy(dstRow, srcRow, size.Width * 8);
					continue;
				}
				if (hdrBuffer)
				{
					hdr::convertRowToA8R8G8B8(srcRow, SwapchainColorSpace, size.Width, display.SdrWhiteLuminance, dstRow);
					continue;
				}
				if (bgra)
				{
					memcpy(dstRow, srcRow, size.Width * 4);
					continue;
				}
				// ECF_A8R8G8B8 is B,G,R,A in memory.
				for (u32 x = 0; x < size.Width; ++x)
				{
					dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
					dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
					dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
					dstRow[x * 4 + 3] = srcRow[x * 4 + 3];
				}
			}
			Context->Unmap(bufftex, 0);
			bufftex->Release();

			if (format == video::ECF_A8R8G8B8 || rawFloat)
			{
				argb->unlock();
				return argb;
			}
			IImage* converted = new CImage(format, size);
			convertColor(dst, video::ECF_A8R8G8B8, size.getArea(), converted->lock(), format);
			converted->unlock();
			argb->unlock();
			argb->drop();
			return converted;
		}

		bool CD3D11Driver::setClipPlane(u32 index, const core::plane3df& plane, bool enable)
		{
			if (index > 2)
				return false;

			ClipPlanes[index] = plane;

			enableClipPlane(index, enable);

			return true;
		}

		void CD3D11Driver::enableClipPlane(u32 index, bool enable)
		{
			ClipPlaneEnabled[index] = enable;
		}

		void CD3D11Driver::getClipPlane(u32 index, core::plane3df& plane, bool& enable)
		{
			plane = ClipPlanes[index];
			enable = ClipPlaneEnabled[index];
		}

		ECOLOR_FORMAT CD3D11Driver::getColorFormat() const
		{
			return ColorFormat;
		}

		DXGI_FORMAT CD3D11Driver::getD3DColorFormat() const
		{
			return D3DColorFormat;
		}

		core::dimension2du CD3D11Driver::getMaxTextureSize() const
		{
			// Maximal value depends of driver type.
			switch (FeatureLevel)
			{
				//case D3D_FEATURE_LEVEL_11_1:
			case D3D_FEATURE_LEVEL_11_0:
				return core::dimension2du(16384, 16384);

			case D3D10_FEATURE_LEVEL_10_1:
			case D3D10_FEATURE_LEVEL_10_0:
				return core::dimension2du(8192, 8192);

			case D3D10_FEATURE_LEVEL_9_3:
				return core::dimension2du(4096, 4096);

			case D3D10_FEATURE_LEVEL_9_2:
			case D3D10_FEATURE_LEVEL_9_1:
				return core::dimension2du(2048, 2048);
			default:
				return core::dimension2du(16384, 16384);
			}
		}

		DXGI_FORMAT CD3D11Driver::getD3DFormatFromColorFormat(ECOLOR_FORMAT format) const
		{
			switch (format)
			{
			// Typeless, for a depth view and a shader view of the same texture.
			case ECF_D16:
				return DXGI_FORMAT_R16_TYPELESS;
			case ECF_D32:
				return DXGI_FORMAT_R32_TYPELESS;
			case ECF_D24S8:
				return DXGI_FORMAT_R24G8_TYPELESS;
			case ECF_DF32S8:
				return DXGI_FORMAT_R32G8X24_TYPELESS;
			default:
				break;
			}
			const DXGI_FORMAT result = getDXGIFormat(format);
			if (result == DXGI_FORMAT_UNKNOWN)
				os::Printer::log("CD3D11Driver: unsupported color format", core::stringc((s32)format).c_str(), ELL_ERROR);
			return result;
		}

		ECOLOR_FORMAT CD3D11Driver::getColorFormatFromD3DFormat(DXGI_FORMAT format) const
		{
			const ECOLOR_FORMAT result = getColorFormatOfDXGI(format);
			return result == ECF_UNKNOWN ? (ECOLOR_FORMAT)0 : result;
		}

		D3D11_PRIMITIVE_TOPOLOGY CD3D11Driver::getTopology(scene::E_PRIMITIVE_TYPE primType) const
		{
			switch (primType)
			{
			case scene::EPT_POINT_SPRITES:
			case scene::EPT_POINTS:
				return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;

			case scene::EPT_LINE_STRIP:
				return  D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;

			case scene::EPT_LINE_LOOP:
			case scene::EPT_LINES:
				return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;

			case scene::EPT_TRIANGLE_STRIP:
				return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;

			case scene::EPT_TRIANGLES:
				return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;

			case scene::EPT_TRIANGLE_FAN:
				return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;

			case scene::EPT_CONTROL_POINT:
				return D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;

			case scene::EPT_LINES_ADJACENCY:
				return D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;

			case scene::EPT_LINE_STRIP_ADJACENCY:
				return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;

			case scene::EPT_TRIANGLES_ADJACENCY:
				return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;

			case scene::EPT_TRIANGLE_STRIP_ADJACENCY:
				return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ;

			default:
				return D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
			}
		}

		u32 CD3D11Driver::getBitsPerPixel(DXGI_FORMAT format) const
		{
			switch (format)
			{
			case DXGI_FORMAT_R32G32B32A32_TYPELESS:
			case DXGI_FORMAT_R32G32B32A32_FLOAT:
			case DXGI_FORMAT_R32G32B32A32_UINT:
			case DXGI_FORMAT_R32G32B32A32_SINT:
				return 128;

			case DXGI_FORMAT_R32G32B32_TYPELESS:
			case DXGI_FORMAT_R32G32B32_FLOAT:
			case DXGI_FORMAT_R32G32B32_UINT:
			case DXGI_FORMAT_R32G32B32_SINT:
				return 96;

			case DXGI_FORMAT_R16G16B16A16_TYPELESS:
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
			case DXGI_FORMAT_R16G16B16A16_UNORM:
			case DXGI_FORMAT_R16G16B16A16_UINT:
			case DXGI_FORMAT_R16G16B16A16_SNORM:
			case DXGI_FORMAT_R16G16B16A16_SINT:
			case DXGI_FORMAT_R32G32_TYPELESS:
			case DXGI_FORMAT_R32G32_FLOAT:
			case DXGI_FORMAT_R32G32_UINT:
			case DXGI_FORMAT_R32G32_SINT:
			case DXGI_FORMAT_R32G8X24_TYPELESS:
			case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
			case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
			case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
				return 64;

			case DXGI_FORMAT_R10G10B10A2_TYPELESS:
			case DXGI_FORMAT_R10G10B10A2_UNORM:
			case DXGI_FORMAT_R10G10B10A2_UINT:
			case DXGI_FORMAT_R11G11B10_FLOAT:
			case DXGI_FORMAT_R8G8B8A8_TYPELESS:
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			case DXGI_FORMAT_R8G8B8A8_UINT:
			case DXGI_FORMAT_R8G8B8A8_SNORM:
			case DXGI_FORMAT_R8G8B8A8_SINT:
			case DXGI_FORMAT_R16G16_TYPELESS:
			case DXGI_FORMAT_R16G16_FLOAT:
			case DXGI_FORMAT_R16G16_UNORM:
			case DXGI_FORMAT_R16G16_UINT:
			case DXGI_FORMAT_R16G16_SNORM:
			case DXGI_FORMAT_R16G16_SINT:
			case DXGI_FORMAT_R32_TYPELESS:
			case DXGI_FORMAT_D32_FLOAT:
			case DXGI_FORMAT_R32_FLOAT:
			case DXGI_FORMAT_R32_UINT:
			case DXGI_FORMAT_R32_SINT:
			case DXGI_FORMAT_R24G8_TYPELESS:
			case DXGI_FORMAT_D24_UNORM_S8_UINT:
			case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
			case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
			case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
			case DXGI_FORMAT_R8G8_B8G8_UNORM:
			case DXGI_FORMAT_G8R8_G8B8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8X8_UNORM:
			case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM:
			case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8X8_TYPELESS:
			case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
				return 32;

			case DXGI_FORMAT_R8G8_TYPELESS:
			case DXGI_FORMAT_R8G8_UNORM:
			case DXGI_FORMAT_R8G8_UINT:
			case DXGI_FORMAT_R8G8_SNORM:
			case DXGI_FORMAT_R8G8_SINT:
			case DXGI_FORMAT_R16_TYPELESS:
			case DXGI_FORMAT_R16_FLOAT:
			case DXGI_FORMAT_D16_UNORM:
			case DXGI_FORMAT_R16_UNORM:
			case DXGI_FORMAT_R16_UINT:
			case DXGI_FORMAT_R16_SNORM:
			case DXGI_FORMAT_R16_SINT:
			case DXGI_FORMAT_B5G6R5_UNORM:
			case DXGI_FORMAT_B5G5R5A1_UNORM:
				return 16;

			case DXGI_FORMAT_R8_TYPELESS:
			case DXGI_FORMAT_R8_UNORM:
			case DXGI_FORMAT_R8_UINT:
			case DXGI_FORMAT_R8_SNORM:
			case DXGI_FORMAT_R8_SINT:
			case DXGI_FORMAT_A8_UNORM:
				return 8;

			case DXGI_FORMAT_R1_UNORM:
				return 1;

			case DXGI_FORMAT_BC1_TYPELESS:
			case DXGI_FORMAT_BC1_UNORM:
			case DXGI_FORMAT_BC1_UNORM_SRGB:
				return 4;

			case DXGI_FORMAT_BC2_TYPELESS:
			case DXGI_FORMAT_BC2_UNORM:
			case DXGI_FORMAT_BC2_UNORM_SRGB:
			case DXGI_FORMAT_BC3_TYPELESS:
			case DXGI_FORMAT_BC3_UNORM:
			case DXGI_FORMAT_BC3_UNORM_SRGB:
			case DXGI_FORMAT_BC4_TYPELESS:
			case DXGI_FORMAT_BC4_UNORM:
			case DXGI_FORMAT_BC4_SNORM:
			case DXGI_FORMAT_BC5_TYPELESS:
			case DXGI_FORMAT_BC5_UNORM:
			case DXGI_FORMAT_BC5_SNORM:
			case DXGI_FORMAT_BC6H_TYPELESS:
			case DXGI_FORMAT_BC6H_UF16:
			case DXGI_FORMAT_BC6H_SF16:
			case DXGI_FORMAT_BC7_TYPELESS:
			case DXGI_FORMAT_BC7_UNORM:
			case DXGI_FORMAT_BC7_UNORM_SRGB:
				return 8;

			default:
				return 0;
			}
		}

		u32 CD3D11Driver::getNumberOfComponents(DXGI_FORMAT format) const
		{
			switch (format)
			{
			case DXGI_FORMAT_R32G32B32A32_TYPELESS:
			case DXGI_FORMAT_R32G32B32A32_FLOAT:
			case DXGI_FORMAT_R32G32B32A32_UINT:
			case DXGI_FORMAT_R32G32B32A32_SINT:
			case DXGI_FORMAT_R16G16B16A16_TYPELESS:
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
			case DXGI_FORMAT_R16G16B16A16_UNORM:
			case DXGI_FORMAT_R16G16B16A16_UINT:
			case DXGI_FORMAT_R16G16B16A16_SNORM:
			case DXGI_FORMAT_R16G16B16A16_SINT:
			case DXGI_FORMAT_R10G10B10A2_TYPELESS:
			case DXGI_FORMAT_R10G10B10A2_UNORM:
			case DXGI_FORMAT_R10G10B10A2_UINT:
			case DXGI_FORMAT_R8G8B8A8_TYPELESS:
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
			case DXGI_FORMAT_R8G8B8A8_UINT:
			case DXGI_FORMAT_R8G8B8A8_SNORM:
			case DXGI_FORMAT_R8G8B8A8_SINT:
			case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
			case DXGI_FORMAT_B8G8R8X8_TYPELESS:
			case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
			case DXGI_FORMAT_BC6H_TYPELESS:
			case DXGI_FORMAT_BC6H_UF16:
			case DXGI_FORMAT_BC6H_SF16:
			case DXGI_FORMAT_BC7_TYPELESS:
			case DXGI_FORMAT_BC7_UNORM:
			case DXGI_FORMAT_BC7_UNORM_SRGB:
				return 4;

			case DXGI_FORMAT_R32G32B32_TYPELESS:
			case DXGI_FORMAT_R32G32B32_FLOAT:
			case DXGI_FORMAT_R32G32B32_UINT:
			case DXGI_FORMAT_R32G32B32_SINT:
			case DXGI_FORMAT_R11G11B10_FLOAT:
				return 3;

			case DXGI_FORMAT_R32G32_TYPELESS:
			case DXGI_FORMAT_R32G32_FLOAT:
			case DXGI_FORMAT_R32G32_UINT:
			case DXGI_FORMAT_R32G32_SINT:
			case DXGI_FORMAT_R16G16_TYPELESS:
			case DXGI_FORMAT_R16G16_FLOAT:
			case DXGI_FORMAT_R16G16_UNORM:
			case DXGI_FORMAT_R16G16_UINT:
			case DXGI_FORMAT_R16G16_SNORM:
			case DXGI_FORMAT_R16G16_SINT:
			case DXGI_FORMAT_R8G8_TYPELESS:
			case DXGI_FORMAT_R8G8_UNORM:
			case DXGI_FORMAT_R8G8_UINT:
			case DXGI_FORMAT_R8G8_SNORM:
			case DXGI_FORMAT_R8G8_SINT:
				return 2;

			case DXGI_FORMAT_R32G8X24_TYPELESS:
			case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
			case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
			case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
			case DXGI_FORMAT_R32_TYPELESS:
			case DXGI_FORMAT_D32_FLOAT:
			case DXGI_FORMAT_R32_FLOAT:
			case DXGI_FORMAT_R32_UINT:
			case DXGI_FORMAT_R32_SINT:
			case DXGI_FORMAT_R16_TYPELESS:
			case DXGI_FORMAT_R16_FLOAT:
			case DXGI_FORMAT_D16_UNORM:
			case DXGI_FORMAT_R16_UNORM:
			case DXGI_FORMAT_R16_UINT:
			case DXGI_FORMAT_R16_SNORM:
			case DXGI_FORMAT_R16_SINT:
			case DXGI_FORMAT_R8_TYPELESS:
			case DXGI_FORMAT_R8_UNORM:
			case DXGI_FORMAT_R8_UINT:
			case DXGI_FORMAT_R8_SNORM:
			case DXGI_FORMAT_R8_SINT:
			case DXGI_FORMAT_A8_UNORM:
			case DXGI_FORMAT_R1_UNORM:
				return 1;

			default:
				return 0;
			}
		}

		u32 CD3D11Driver::getIndexSize(E_INDEX_TYPE iType) const
		{
			return (iType == EIT_16BIT) ? sizeof(u16) : sizeof(u32);
		}

		u32 CD3D11Driver::getIndexCount(scene::E_PRIMITIVE_TYPE primType, u32 primitiveCount) const
		{
			switch (primType)
			{
			case scene::EPT_LINE_STRIP:
				return primitiveCount + 1;

			case scene::EPT_LINE_LOOP:
				return primitiveCount;

			case scene::EPT_LINES:
				return primitiveCount * 2;

			case scene::EPT_TRIANGLE_STRIP:
				return primitiveCount + 2;

			case scene::EPT_TRIANGLES:
				return primitiveCount * 3;

			case scene::EPT_TRIANGLE_FAN:
				return primitiveCount + 2;
				/*
				//case scene::EPT_QUADS:
				//	return primitiveCount * 4;

				//case scene::EPT_QUAD_STRIP:
				return primitiveCount * 2 + 2;
				*/
			case scene::EPT_POINTS:
			case scene::EPT_POINT_SPRITES:
				//case scene::EPT_POLYGON:
				return primitiveCount;

			default:
				os::Printer::log("Primitve type not supported. Type: " + primType, ELL_WARNING);
				return 0;
			}
		}

		D3D11_TEXTURE_ADDRESS_MODE CD3D11Driver::getTextureWrapMode(const u8 clamp)
		{
			switch (clamp)
			{
			case ETC_REPEAT:
				return D3D11_TEXTURE_ADDRESS_WRAP;
			case ETC_CLAMP:
			case ETC_CLAMP_TO_EDGE:
				return D3D11_TEXTURE_ADDRESS_CLAMP;
			case ETC_MIRROR:
				return D3D11_TEXTURE_ADDRESS_MIRROR;
			case ETC_CLAMP_TO_BORDER:
				return D3D11_TEXTURE_ADDRESS_BORDER;
			case ETC_MIRROR_CLAMP:
			case ETC_MIRROR_CLAMP_TO_EDGE:
			case ETC_MIRROR_CLAMP_TO_BORDER:
				return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
			default:
				return D3D11_TEXTURE_ADDRESS_WRAP;
			}
		}

		D3D11_COMPARISON_FUNC CD3D11Driver::getDepthFunction(E_COMPARISON_FUNC func) const
		{
			switch (func)
			{
			case ECFN_LESSEQUAL:
				return D3D11_COMPARISON_LESS_EQUAL;
			case ECFN_EQUAL:
				return D3D11_COMPARISON_EQUAL;
			case ECFN_LESS:
				return D3D11_COMPARISON_LESS;
			case ECFN_NOTEQUAL:
				return D3D11_COMPARISON_NOT_EQUAL;
			case ECFN_GREATEREQUAL:
				return D3D11_COMPARISON_GREATER_EQUAL;
			case ECFN_GREATER:
				return D3D11_COMPARISON_GREATER;
			case ECFN_ALWAYS:
				return D3D11_COMPARISON_ALWAYS;
			case ECFN_DISABLED:
			case ECFN_NEVER:
			default:
				return D3D11_COMPARISON_NEVER;
			}
		}

		D3D11_COLOR_WRITE_ENABLE CD3D11Driver::getColorWriteEnable(E_COLOR_PLANE plane) const
		{
			return (D3D11_COLOR_WRITE_ENABLE)
				(
					((plane & ECP_RED) ? D3D11_COLOR_WRITE_ENABLE_RED : 0) |
					((plane & ECP_GREEN) ? D3D11_COLOR_WRITE_ENABLE_GREEN : 0) |
					((plane & ECP_BLUE) ? D3D11_COLOR_WRITE_ENABLE_BLUE : 0) |
					((plane & ECP_ALPHA) ? D3D11_COLOR_WRITE_ENABLE_ALPHA : 0)
					);
		}

		DXGI_FORMAT CD3D11Driver::getIndexType(E_INDEX_TYPE iType) const
		{
			return (iType == video::EIT_16BIT) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
		}

		bool CD3D11Driver::querySupportForColorFormat(DXGI_FORMAT format, D3D11_FORMAT_SUPPORT support)
		{
			UINT values = 0;
			if (FAILED(Device->CheckFormatSupport(format, &values)))
				return false;

			if (values & support)
				return true;

			return false;
		}

		CD3D11Texture* CD3D11Driver::checkDepthBuffer(ITexture* tex)
		{
			if (!tex)
				return 0;

			const core::dimension2du optSize = tex->getSize().getOptimalSize(
				!queryFeature(EVDF_TEXTURE_NPOT),
				!queryFeature(EVDF_TEXTURE_NSQUARE), true);
			// The pool key is size AND sample count: a multisampled target cannot bind a
			// single-sample depth buffer (OMSetRenderTargets rejects the pair and nothing draws).
			const CD3D11Texture* target = static_cast<const CD3D11Texture*>(tex);
			const u32 sampleCount = target->SampleCount ? target->SampleCount : 1;
			const u32 sampleQuality = target->SampleQuality;
			// The pool owns each buffer's creation reference; callers borrow it.
			for (u32 i = 0; i < DepthBuffers.size(); ++i)
			{
				const u32 depthSamples = DepthBuffers[i]->SampleCount ? DepthBuffers[i]->SampleCount : 1;
				if (tex->getSize() == DepthBuffers[i]->Size && depthSamples == sampleCount)
					return DepthBuffers[i];
			}

			CD3D11Texture* depth = createDepthStencilView(optSize, getColorFormatFromD3DFormat(DepthStencilFormat),
				sampleCount, sampleQuality);

			if (!depth)
			{
				char buffer[128];
				sprintf(buffer, "Could not create DepthBuffer of %ix%i", optSize.Width, optSize.Height);
				os::Printer::log(buffer, ELL_ERROR);
				return 0;
			}

			// A depth texture whose view failed would be bound as a null DSV and crash the next
			// clear; render without depth instead, as the D3D12 driver does when its pool fails.
			if (!depth->dsView)
			{
				os::Printer::log("CD3D11Driver: the pooled depth buffer has no depth stencil view, "
					"rendering this target without depth", ELL_WARNING);
				depth->drop();
				return 0;
			}

			depth->Size.set(optSize.Width, optSize.Height);
			DepthBuffers.push_back(depth);
			return depth;
		}

		void CD3D11Driver::removeDepthSurface(CD3D11Texture* depth)
		{
			const u32 size = DepthBuffers.size();

			for (u32 i = 0; i < size; ++i)
			{
				if (DepthBuffers[i] == depth)
				{
					DepthBuffers.erase(i);
					return;
				}
			}
		}

		bool CD3D11Driver::uploadVertexData(const void* vertices, u32 vertexCount,
			const void* indices, u32 indexCount,
			E_VERTEX_TYPE vType, E_INDEX_TYPE iType)
		{
			// Parse information about buffers
			const u32 vertexStride = getVertexPitchFromType(vType);
			const u32 indexStride = getIndexSize(iType);
			const DXGI_FORMAT indexFormat = getIndexType(iType);
			const UINT offset = 0;

			if (vertices)
			{
				// set vertex buffer
				auto vtxb = (GetTempBuffer(EHBT_VERTEX, vertexCount * vertexStride, 0, vertexStride, vertices)->getBuffer());
				Context->IASetVertexBuffers(0, 1, &vtxb, &vertexStride, &offset);
			}

			if (indices)
			{
				// set index buffer
				Context->IASetIndexBuffer(GetTempBuffer(EHBT_INDEX, indexCount * indexStride, 0, iType == E_INDEX_TYPE::EIT_16BIT ? 2 : 4, indices)->getBuffer(), indexFormat, 0);
			}

			return true;
		}

		bool CD3D11Driver::reallocateDynamicBuffers(u32 vertexBufferSize, u32 indexBufferSize)
		{
			HRESULT hr = S_OK;
			D3D11_BUFFER_DESC desc;
			::ZeroMemory(&desc, sizeof(D3D11_BUFFER_DESC));

			if (!DynVertexBuffer || DynVertexBufferSize < vertexBufferSize)
			{
				// Release old buffer if small
				if (DynVertexBufferSize < vertexBufferSize && DynVertexBuffer)
					DynVertexBuffer->Release();

				desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
				desc.Usage = D3D11_USAGE_DYNAMIC;
				desc.ByteWidth = vertexBufferSize;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
				desc.MiscFlags = 0;
				hr = Device->CreateBuffer(&desc, NULL, &DynVertexBuffer);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create dynamic vertex buffer");

					return false;
				}

				DynVertexBufferSize = vertexBufferSize;
			}

			if (!DynIndexBuffer || DynIndexBufferSize < indexBufferSize)
			{
				// Release old buffer if small
				if (DynIndexBufferSize < indexBufferSize && DynIndexBuffer)
					DynIndexBuffer->Release();

				desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
				desc.Usage = D3D11_USAGE_DYNAMIC;
				desc.ByteWidth = indexBufferSize;
				desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
				desc.MiscFlags = 0;
				hr = Device->CreateBuffer(&desc, NULL, &DynIndexBuffer);
				if (FAILED(hr))
				{
					logFormatError(hr, "Could not create dynamic index buffer");

					return false;
				}

				DynIndexBufferSize = indexBufferSize;
			}

			return true;
		}

		CD3D11Texture* CD3D11Driver::createDepthStencilView(core::dimension2d<u32> size, ECOLOR_FORMAT depthformat,
			u32 sampleCount, u32 sampleQuality)
		{
			irr::core::stringc depthname = "Depth : ";
			depthname += DepthBuffers.size();
			CD3D11Texture* DeptStencil = new CD3D11Texture(this, size, depthname, depthformat, 1,
				sampleCount ? sampleCount : 1, sampleQuality);
			return DeptStencil;
		}

		bool CD3D11Driver::createSwapChain()
		{
			present.Flags = (TearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0) | FrameLatency.getSwapchainFlags();
			HRESULT hr = DXGIFactory->CreateSwapChain(Device, &present, &SwapChain);
			// Try a second time, may fail the first time due to back buffer count
			if (FAILED(hr))
				hr = DXGIFactory->CreateSwapChain(Device, &present, &SwapChain);
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create swap chain");
				return false;
			}
			// The device owns window modes; DXGI's own Alt+Enter would fight it (same as D3D12).
			DXGIFactory->MakeWindowAssociation(present.OutputWindow, DXGI_MWA_NO_ALT_ENTER);
			ExposedData.D3D11.SwapChain = SwapChain;
			FrameLatency.open(SwapChain);
			return true;
		}

		bool CD3D11Driver::setMaxFrameLatency(u32 frames)
		{
			if (!Device || !SwapChain || frames > CDXGIFrameLatency::MaxFrames)
				return false;
			PendingFrameLatency = -1;
			if (frames == FrameLatency.getFrames())
				return true;
			if (SceneOpen)
			{
				PendingFrameLatency = frames;
				return true;
			}
			if (!CDXGIFrameLatency::canReplace(SwapChain))
				return false;
			FrameLatency.setFrames(frames);
			reset(SwapchainColorSpace, true);
			return true;
		}

		void CD3D11Driver::resizeBackBuffers(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space)
		{
			HasPresentedFrame = false;
			const HRESULT hr = resizeSwapchainBuffers(SwapChain, present.BufferCount, size, present.Flags, space, SwapchainColorSpace);
			if (FAILED(hr))
				logFormatError(hr, "Could not resize back buffer");
			present.BufferDesc.Format = getSwapchainBufferFormat(SwapchainColorSpace);
			if (HDRMetadata && isHDRColorSpace(SwapchainColorSpace))
				setSwapchainHDRMetadata(SwapChain, *HDRMetadata);
			DriverAttributes->setAttribute("SwapchainColorSpace", (s32)SwapchainColorSpace);
		}

		bool CD3D11Driver::setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space)
		{
			if (!Device || !SwapChain || space > ESCS_HDR10_ST2084)
				return false;
			if (SceneOpen)
			{
				PendingColorSpace = space;
				ColorSpacePending = true;
				return true;
			}
			if (space != SwapchainColorSpace)
				reset(space);
			return SwapchainColorSpace == space;
		}

		bool CD3D11Driver::setHDRMetadata(const SHDRMetadata& metadata)
		{
			if (!SwapChain || !isHDRColorSpace(SwapchainColorSpace) || !metadata.isValid())
			{
				os::Printer::log("setHDRMetadata: needs a HDR swapchain and values in range", ELL_ERROR);
				return false;
			}
			HDRMetadata = std::make_unique<SHDRMetadata>(metadata);
			return setSwapchainHDRMetadata(SwapChain, metadata);
		}

		bool CD3D11Driver::getVideoMemoryInfo(SVideoMemoryInfo& out) const
		{
			return getDXGIVideoMemoryInfo(Adapter, out);
		}

		bool CD3D11Driver::getDisplayColorInfo(SDisplayColorInfo& out) const
		{
			return DisplayHDRInfo.get(static_cast<HWND>(ExposedData.D3D11.HWnd), out);
		}

		bool CD3D11Driver::createBackBufferView(D3D11_TEXTURE2D_DESC* outDesc)
		{
			ID3D11Texture2D* backBuffer = NULL;
			HRESULT hr = SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not get back buffer");
				return false;
			}
			D3D11_TEXTURE2D_DESC desc;
			backBuffer->GetDesc(&desc);
			if (outDesc)
				*outDesc = desc;

			if (BackBufferSamples > 1)
			{
				desc.Format = getSwapchainResolveSourceFormat(SwapchainColorSpace);
				desc.SampleDesc.Count = BackBufferSamples;
				desc.SampleDesc.Quality = 0;
				desc.Usage = D3D11_USAGE_DEFAULT;
				desc.BindFlags = D3D11_BIND_RENDER_TARGET;
				desc.CPUAccessFlags = 0;
				desc.MiscFlags = 0;
				hr = Device->CreateTexture2D(&desc, NULL, &MultisampledBackBuffer);
				if (SUCCEEDED(hr))
				{
					backBuffer->Release();
					backBuffer = MultisampledBackBuffer;
					backBuffer->AddRef();
				}
				else
				{
					logFormatError(hr, "Could not create the multisampled back buffer");
					MultisampledBackBuffer = NULL;
					BackBufferSamples = 1;
					desc.SampleDesc.Count = 1;
				}
			}

			// The view format differs from the buffer's for ESCS_SRGB_LINEAR.
			D3D11_RENDER_TARGET_VIEW_DESC viewDesc;
			::ZeroMemory(&viewDesc, sizeof(viewDesc));
			viewDesc.Format = getSwapchainViewFormat(SwapchainColorSpace);
			viewDesc.ViewDimension = desc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
			hr = Device->CreateRenderTargetView(backBuffer, &viewDesc, &DefaultBackBuffer);
			backBuffer->Release();
			if (FAILED(hr))
			{
				logFormatError(hr, "Could not create render target view");
				return false;
			}
			return true;
		}

		void CD3D11Driver::reset(E_SWAPCHAIN_COLOR_SPACE space, bool newSwapChain)
		{
			u32 i;
			u32 size;
			os::Printer::log("Resetting D3D11 device.", ELL_INFORMATION);
			// RTTs are not touched: unlike D3D9 they need no release before ResizeBuffers, and the
			// old Release() on each getTextureResource() (never AddRef'd) over-released them.

			size = OcclusionQueries.size();
			for (i = 0; i < size; ++i)
			{
				if (OcclusionQueries[i].PID)
				{
					reinterpret_cast<ID3D11Query*>(OcclusionQueries[i].PID)->Release();
					OcclusionQueries[i].PID = 0;
				}
			}

			// unbind render targets
			ID3D11RenderTargetView* views[] = { NULL };
			Context->OMSetRenderTargets(1, views, NULL);

			if (DefaultBackBuffer)
				DefaultBackBuffer->Release();
			DefaultBackBuffer = NULL;
			if (MultisampledBackBuffer)
				MultisampledBackBuffer->Release();
			MultisampledBackBuffer = NULL;
			if (DefaultDepthBuffer)
				DefaultDepthBuffer->drop();
			DefaultDepthBuffer = NULL;
			// Deferred destruction may still hold the old back buffer; ResizeBuffers needs it gone.
			Context->Flush();

			if (newSwapChain)
			{
				SwapChain->Release();
				SwapChain = NULL;
				Context->Flush();
				if (!createSwapChain())
					return;
			}
			resizeBackBuffers(ScreenSize, space);

			// Get default render target
			D3D11_TEXTURE2D_DESC tdesc;
			if (!createBackBufferView(&tdesc))
				return;
			// create depth buffer

			DefaultDepthBuffer = createDepthStencilView(core::dimension2du(tdesc.Width, tdesc.Height), getColorFormatFromD3DFormat(DepthStencilFormat), BackBufferSamples);
			// Pooled DepthBuffers are sized by their RTTs, not the window, and RTTs hold them by pointer.
			// Set render targets. The cached views were just released; the bridge still holds the pre-resize viewport.
			const core::rect<s32> viewport = ViewPort;
			setRenderTarget(static_cast<video::ITexture*>(0), false, false, SColor(0), 0);
			setViewPort(viewport);

			ResetRenderStates = true;

			disableTextures();

			removeAllOcclusionQueries();
			removeAllHardwareBuffers();

			setFog(FogColor, FogType, FogStart, FogEnd, FogDensity, PixelFog, RangeFog);
			setAmbientLight(AmbientLight);
		}

		// returns the current size of the screen or rendertarget
		const core::dimension2d<u32>& CD3D11Driver::getCurrentRenderTargetSize() const
		{
			if (CurrentRendertargetSize.Width == 0)
				return ScreenSize;
			else
				return CurrentRendertargetSize;
		}

		////////////// IGPUProgrammingServices methods start ////////////////////////////////////////////

		s32 CD3D11Driver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram,
			const c8* vertexShaderEntryPointName,

			E_VERTEX_SHADER_TYPE vsCompileTarget,
			const c8* pixelShaderProgram,
			const c8* pixelShaderEntryPointName,

			E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram,
			const c8* geometryShaderEntryPointName,

			E_GEOMETRY_SHADER_TYPE gsCompileTarget,

			scene::E_PRIMITIVE_TYPE inType,
			scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut,

			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseRenderer, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			s32 id = -1;
			CD3D11MaterialRenderer* rend =
				new CD3D11MaterialRenderer(Device, this, BridgeCalls, id,
					vertexShaderProgram, vertexShaderEntryPointName, vsCompileTarget,
					pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
					geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
					inType, outType, verticesOut, (CD3D11VertexDescriptor*)vertexTypeOut,
					callback, getMaterialRenderer(baseRenderer), userData, FileSystem, shadingLang);
			rend->drop();

			return id;
		}

		s32 CD3D11Driver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
			const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseRenderer, IVertexDescriptor* vertexTypeOut, s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			s32 id = -1;
			CD3D11MaterialRenderer* rend =
				new CD3D11MaterialRenderer(Device, this, BridgeCalls, id,
					vertexShaderProgram, vertexShaderEntryPointName, vsCompileTarget,
					pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
					geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
					hullShaderProgram, hullShaderEntryPointName, hsCompileTarget,
					domainShaderProgram, domainShaderEntryPointName, dsCompileTarget,
					inType, outType, verticesOut, (CD3D11VertexDescriptor*)vertexTypeOut,
					callback, getMaterialRenderer(baseRenderer), userData, FileSystem, shadingLang);
			rend->drop();

			return id;
		}
		s32 CD3D11Driver::addComputeShader(const c8* computeShaderProgram,
			const c8* computeShaderEntryPointName,
			E_COMPUTE_SHADER_TYPE csCompileTarget,
			IShaderConstantSetCallBack* callback,
			s32 userData)
		{
			s32 id = -1;
			CD3D11MaterialRenderer* rend =
				new CD3D11MaterialRenderer(Device, this, BridgeCalls, id,
					computeShaderProgram, computeShaderEntryPointName, csCompileTarget,
					(scene::E_PRIMITIVE_TYPE)0, (scene::E_PRIMITIVE_TYPE)0, 0, 0,
					callback, 0, userData, FileSystem, E_GPU_SHADING_LANGUAGE::EGSL_DEFAULT);
			return id;
		}
		//! Adds a new material renderer to the VideoDriver, using pixel and/or
		//! vertex shaders to render geometry.
		s32 CD3D11Driver::addShaderMaterial(const c8* vertexShaderProgram,
			const c8* pixelShaderProgram,
			IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial,
			s32 userData)
		{
			os::Printer::log("\"addShaderMaterial\" is not supported.", ELL_ERROR);
			return -1;
		}

		////////////// IGPUProgrammingServices methods end ////////////////////////////////////////////

		////////////// IMaterialRenderer methods start ////////////////////////////////////////////

		//! Get a vertex shader constant index.
		s32 CD3D11Driver::getVertexShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_VERTEX_SHADER);
			}

			return -1;
		}
		//! Get a pixel shader constant index.
		s32 CD3D11Driver::getPixelShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_PIXEL_SHADER);
			}

			return -1;
		}
		s32 CD3D11Driver::getGeometryShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_GEOMETRY_SHADER);
			}

			return -1;
		}
		s32 CD3D11Driver::getHullShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_HULL_SHADER);
			}

			return -1;
		}
		s32 CD3D11Driver::getDomainShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_DOMAIN_SHADER);
			}

			return -1;
		}
		s32 CD3D11Driver::getComputeShaderConstantID(const c8* name)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11FixedPipelineRenderer* r = (CD3D11FixedPipelineRenderer*)getRendererFor(Material.MaterialType);
				return r->getVariableID(name, EST_COMPUTE_SHADER);
			}
			return -1;
		}

		void CD3D11Driver::setVertexShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("\"setVertexShaderConstant\" with offset is not supported.", ELL_ERROR);
		}

		void CD3D11Driver::setPixelShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("\"setPixelShaderConstant\" with offset is not supported.", ELL_ERROR);
		}
		void CD3D11Driver::setGeometryShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("\"setGeometryShaderConstant\" with offset is not supported.", ELL_ERROR);
		}

		void CD3D11Driver::setHullShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("\"setHullShaderConstant\" with offset is not supported.", ELL_ERROR);
		}
		void CD3D11Driver::setDomainShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("\"setDomainShaderConstant\" with offset is not supported.", ELL_ERROR);
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_VERTEX_SHADER);
			}

			return false;
		}

		bool CD3D11Driver::setPixelShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_PIXEL_SHADER);
			}

			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_GEOMETRY_SHADER);
			}

			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_HULL_SHADER);
			}

			return false;
		}
		bool CD3D11Driver::setDomainShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_DOMAIN_SHADER);
			}

			return false;
		}
		bool CD3D11Driver::setComputeShaderConstant(s32 index, const f32* floats, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, floats, count, EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_VERTEX_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_VERTEX_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_VERTEX_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_VERTEX_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setPixelShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_PIXEL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setPixelShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_PIXEL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setPixelShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_PIXEL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setPixelShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_PIXEL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_GEOMETRY_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_GEOMETRY_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_GEOMETRY_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_GEOMETRY_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_HULL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_HULL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_HULL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_HULL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setDomainShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_DOMAIN_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setDomainShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_DOMAIN_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setDomainShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_DOMAIN_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setDomainShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_DOMAIN_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setComputeShaderConstant(s32 index, const u32* uints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, uints, (u32)(count * sizeof(u32)), EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setComputeShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, doubles, (u32)(count * sizeof(f64)), EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setComputeShaderConstant(s32 index, const s64* longs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, longs, (u32)(count * sizeof(s64)), EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setComputeShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariableRaw(index, ulongs, (u32)(count * sizeof(u64)), EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setComputeShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_COMPUTE_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setGeometryShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_GEOMETRY_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setHullShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_HULL_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setDomainShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_DOMAIN_SHADER);
			}
			return false;
		}

		bool CD3D11Driver::setVertexShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_VERTEX_SHADER);
			}

			return false;
		}
		//! Int interface for the above.
		bool CD3D11Driver::setPixelShaderConstant(s32 index, const s32* ints, int count)
		{
			if (Material.MaterialType >= 0 && Material.MaterialType < (s32)getMaterialRendererCount())
			{
				CD3D11MaterialRenderer* r = (CD3D11MaterialRenderer*)getRendererFor(Material.MaterialType);
				return r->setVariable(index, ints, count, EST_PIXEL_SHADER);
			}

			return false;
		}

		////////////// IMaterialRenderer methods end ////////////////////////////////////////////

		bool CD3D11Driver::setStreamOutputBuffer(scene::IVertexBuffer* buffer)
		{
			return bindStreamOutput(&buffer, buffer ? 1 : 0);
		}

		bool CD3D11Driver::bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count)
		{
			if (CountingStreamOutput)
			{
				CountingStreamOutput = false;
				for (ID3D11Query* query : StreamCaptures.back().Queries)
					Context->End(query);
			}

			ID3D11Buffer* targets[D3D11_SO_BUFFER_SLOT_COUNT] = {};
			const UINT offsets[D3D11_SO_BUFFER_SLOT_COUNT] = {};
			for (u32 i = 0; i < count; ++i)
			{
				if (!buffers[i]->getHardwareBuffer())
					createHardwareBuffer(buffers[i]);
				const auto hwBuff = buffers[i]->getHardwareBuffer();

				if (!hwBuff || hwBuff->getDriverType() != EDT_DIRECT3D11)
				{
					os::Printer::log("Fatal Error: Tried to set a buffer not owned by this driver.", ELL_ERROR);
					return false;
				}
				if (hwBuff->getType() != EHBT_STREAM_OUTPUT)
				{
					os::Printer::log("Fatal Error: Tried to set a buffer that is not for stream output.", ELL_ERROR);
					return false;
				}
				targets[i] = std::static_pointer_cast<CD3D11HardwareBuffer>(hwBuff)->getBuffer();
			}

			Context->SOSetTargets(count, count ? targets : nullptr, count ? offsets : nullptr);
			return true;
		}

		bool CD3D11Driver::setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers)
		{
			if (!resolveStreamOutput(buffers) || !bindStreamOutput(buffers.const_pointer(), buffers.size()))
			{
				bindStreamOutput(nullptr, 0);
				return false;
			}
			if (buffers.empty() || Context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
				return true;

			readStreamCaptures(false);
			SStreamCapture capture;
			for (u32 i = 0; i < 4; ++i)
			{
				const D3D11_QUERY_DESC desc = { D3D11_QUERY(D3D11_QUERY_SO_STATISTICS_STREAM0 + i * (D3D11_QUERY_SO_STATISTICS_STREAM1 - D3D11_QUERY_SO_STATISTICS_STREAM0)), 0 };
				if (FAILED(Device->CreateQuery(&desc, &capture.Queries[i])))
				{
					capture.release();
					return true;
				}
			}
			for (ID3D11Query* query : capture.Queries)
				Context->Begin(query);
			StreamCaptures.push_back(capture);
			CountingStreamOutput = true;
			return true;
		}

		void CD3D11Driver::readStreamCaptures(bool wait)
		{
			while (StreamCaptures.size() > (CountingStreamOutput ? 1u : 0u))
			{
				SStreamCapture& capture = StreamCaptures.front();
				SStreamOutputResult counted[4];
				for (u32 i = 0; i < 4; ++i)
				{
					D3D11_QUERY_DATA_SO_STATISTICS data;
					HRESULT hr;
					while ((hr = Context->GetData(capture.Queries[i], &data, sizeof(data), 0)) == S_FALSE && wait)
						std::this_thread::yield();
					if (hr == S_FALSE)
						return;
					if (FAILED(hr)) // the device is gone
						continue;
					counted[i].PrimitivesWritten = data.NumPrimitivesWritten;
					counted[i].PrimitivesNeeded = data.PrimitivesStorageNeeded;
				}
				std::copy(counted, counted + 4, StreamCounts);
				HasStreamCounts = true;
				capture.release();
				StreamCaptures.pop_front();
			}
		}

		bool CD3D11Driver::getStreamOutputResult(SStreamOutputResult& out, u32 stream, bool wait)
		{
			const c8* const call = "getStreamOutputResult";
			if (!queryFeature(EVDF_STREAM_OUTPUT_BUFFERS) || stream >= 4)
				return refuse(call, "EVDF_STREAM_OUTPUT_BUFFERS is absent or no such stream");
			if (Context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
				return refuse(call, "a deferred context has no results");

			readStreamCaptures(wait);
			if (HasStreamCounts)
				out = StreamCounts[stream];
			return HasStreamCounts;
		}

		IVideoDriver* CD3D11Driver::getVideoDriver()
		{
			return this;
		}

		SColorf CD3D11Driver::getAmbientLight() const
		{
			return AmbientLight;
		}

		bool CD3D11Driver::disableTextures(u32 fromStage)
		{
			bool result = true;
			for (u32 i = fromStage; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				result &= setActiveTexture(i, 0);
			}
			return result;
		}

		IVertexDescriptor* CD3D11Driver::addVertexDescriptor(const core::stringc& pName)
		{
			concurrency::reader_writer_lock::scoped_lock guard(vertexDescriptorLock);
			for (u32 i = 0; i < VertexDescriptor.size(); ++i)
				if (pName == VertexDescriptor[i]->getName())
					return VertexDescriptor[i];

			CVertexDescriptor* vertexDescriptor = new CD3D11VertexDescriptor(Device, pName, VertexDescriptor.size(), MaterialRenderers.size());
			VertexDescriptor.push_back(vertexDescriptor);

			return vertexDescriptor;
		}
	} // end namespace video
} // end namespace irr

#endif

namespace irr
{
	namespace video
	{
#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_
		//! creates a video driver
		IVideoDriver* createDirectX11Driver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window)
		{
			CD3D11Driver* dx11 = new CD3D11Driver(params, io, window);
			if (!dx11->initDriver(window, false))
			{
				dx11->drop();
				dx11 = 0;
			}

			return dx11;
		}

		// ====================================================================
		// Deferred context support -- added.
		//
		// Design ("Option A", chosen after confirming createMaterialRenderers()
		// binds each renderer to a fixed `this` driver pointer at construction
		// -- a genuinely separate CD3D11Driver instance would call back into
		// the wrong Context. Instead: THIS SAME instance temporarily swaps
		// Context and BridgeCalls to point at a deferred D3D11 context. NOT
		// thread-safe with concurrent immediate-mode rendering on the same
		// instance -- recording and immediate use must be strictly sequential
		// on a given CD3D11Driver.
		// ====================================================================

		IVideoDriver* CD3D11Driver::createDeferredContext()
		{
			// Phase 2: genuinely separate object, safe now that material
			// renderers resolve BridgeCalls/Context via the per-call
			// `services` parameter (Phase 1) instead of a captured member.
			// Supports real concurrent recording (e.g. on a worker thread)
			// while this driver continues immediate-mode rendering --
			// unlike the earlier same-instance swap, which required strict
			// sequencing. SavedImmediateContext/SavedImmediateBridge below
			// are kept for that earlier approach in case there's a reason
			// to revisit it; they stay unused (NULL) on this path.
			CD3D11DeferredContext* deferred = new CD3D11DeferredContext(this);

			// ID3D11Device::CreateDeferredContext fails unconditionally on a
			// device created with D3D11_CREATE_DEVICE_SINGLETHREADED (i.e.
			// Params.DriverMultithreaded == false). Surface that failure here
			// instead of handing back a degenerate object whose Context is
			// NULL -- callers (and tests) should be able to trust a non-null
			// return actually supports recording.
			if (!deferred->getContext())
			{
				deferred->drop();
				return nullptr;
			}

			return deferred;
		}

		IDeferredContext* CD3D11Driver::getDeferredContextControl()
		{
			// Only "is a deferred context control surface" while actively
			// recording. Matches IVideoDriver::getDeferredContextControl()'s
			// documented default-nullptr contract for ordinary drivers.
			return SavedImmediateContext ? this : nullptr;
		}

		void CD3D11Driver::executeDeferredContext(IDeferredContext* context)
		{
			if (!context)
			{
				os::Printer::log("CD3D11Driver::executeDeferredContext: null context", ELL_ERROR);
				return;
			}
			// Phase 2: `context` is a genuinely separate CD3D11DeferredContext
			// (or, in principle, any IDeferredContext implementation) --
			// delegate to its own execute(), passing `this` as the target
			// to submit into. This replaced the earlier Option-A-specific
			// check (`context != this`), which only made sense when
			// createDeferredContext() returned `this` with a swapped
			// Context/BridgeCalls instead of a separate object.
			context->execute(this);
		}

		void CD3D11Driver::execute(IVideoDriver* driver)
		{
			if (!SavedImmediateContext)
			{
				os::Printer::log("CD3D11Driver::execute: not currently recording", ELL_WARNING);
				return;
			}

			ID3D11DeviceContext* deferredContext = Context;
			CD3D11CallBridge* deferredBridge = BridgeCalls;

			ID3D11CommandList* commandList = NULL;
			HRESULT hr = deferredContext->FinishCommandList(FALSE, &commandList);

			// Restore immediate state BEFORE submitting, so that if the
			// caller (or a nested call) touches the driver again right
			// after execute() returns, it's back to acting as the
			// immediate driver, not still in "recording" mode.
			Context = SavedImmediateContext;
			BridgeCalls = SavedImmediateBridge;
			SavedImmediateContext = NULL;
			SavedImmediateBridge = NULL;

			if (FAILED(hr))
			{
				logFormatError(hr, "CD3D11Driver::execute: FinishCommandList failed");
				delete deferredBridge;
				deferredContext->Release();
				return;
			}

			CD3D11Driver* target = driver ? static_cast<CD3D11Driver*>(driver) : this;
			target->Context->ExecuteCommandList(commandList, FALSE);
			commandList->Release();

			// ExecuteCommandList changes target's real state without going through target's own cache.
			target->getBridgeCalls()->invalidateCache();

			createCompletionQuery();
			if (CompletionQuery)
				target->Context->End(CompletionQuery);

			// Deferred context and its dedicated CallBridge were only
			// needed for this one recording -- discard them. A fresh pair
			// is created on the next createDeferredContext() call. (If
			// profiling shows this alloc/dealloc cycle is hot, this is the
			// spot to add a small pool instead.)
			delete deferredBridge;
			deferredContext->Release();
		}

		void CD3D11Driver::beginRecording()
		{
			// FinishCommandList (called from execute()) already resets the
			// deferred D3D11 context to a clean recording state as a side
			// effect -- and execute() discards the deferred context/bridge
			// entirely afterward, so there is nothing to reset here. No-op,
			// present only to satisfy IDeferredContext's contract uniformly.
		}

		void CD3D11Driver::createCompletionQuery()
		{
			if (CompletionQuery)
			{
				CompletionQuery->Release();
				CompletionQuery = NULL;
			}
			if (!Device)
				return;

			D3D11_QUERY_DESC desc = {};
			desc.Query = D3D11_QUERY_EVENT;
			Device->CreateQuery(&desc, &CompletionQuery);
		}

		void CD3D11Driver::waitForCompletion()
		{
			if (!CompletionQuery || !Context)
				return;

			// D3D11 has no manual fence API (unlike D3D12) -- this is the
			// standard idiom: poll an event query until the GPU has reached
			// that point in the command stream.
			while (Context->GetData(CompletionQuery, NULL, 0, 0) != S_OK)
			{
				// Busy-wait. Replace with Sleep(0)/SwitchToThread() between
				// polls if this shows up in profiling.
			}
		}
#endif // _IRR_COMPILE_WITH_DIRECT3D_11_
	} // end namespace video
} // end namespace irr