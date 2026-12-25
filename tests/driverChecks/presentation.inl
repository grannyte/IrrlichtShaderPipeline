// What happens to finished frames: how many of them may wait, and what the display is told about them.
static const char* kSlow = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { float x = i.pos.x; for (uint n = 0; n < 6000; ++n) x = sin(x * 1.3 + n); return i.col + x * 0.001; }\n";

struct SPresentation
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	video::ITexture* Target;
	Mesh* Quad;
	s32 SlowMat, FlatMat;

	//! Frames that keep the GPU busy for a while. How many of them found the one `back` frames ago unfinished.
	long unfinished(u32 count, u32 back, bool explicitWait, u32 draws)
	{
		long late = 0;
		for (u32 i = 0; i < count; ++i)
		{
			Device->run();
			if (explicitWait)
				D->waitForNextFrame();
			else
				D->beginScene(true, true, video::SColor(255, 40, 40, 40));
			if (i >= back)
			{
				u8 texel[4];
				// Reported a moment after the GPU is done, and well before the 25 ms of a frame.
				const auto start = std::chrono::steady_clock::now();
				bool there;
				while (!(there = D->tryReadTexture(Target, (i - back) % 4, texel, 4)) &&
					std::chrono::steady_clock::now() - start < std::chrono::milliseconds(8))
					std::this_thread::yield();
				late += !there;
			}
			if (explicitWait)
				D->beginScene(true, true, video::SColor(255, 40, 40, 40));
			D->setRenderTarget(Target, true, true, video::SColor(0));
			D->setMaterial(flat(SlowMat));
			for (u32 n = 0; n < draws; ++n)
				D->drawMeshBuffer(Quad);
			D->beginTextureReadback(Target, video::STextureRegion(5, 5, 1, 1), i % 4);
			D->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
			D->endScene();
		}
		return late;
	}
	//! Milliseconds of GPU time for one frame, roughly.
	f64 frameTime(u32 draws)
	{
		unfinished(1, 1, false, draws);
		u8 texel[4];
		D->tryReadTexture(Target, 0, texel, 4, true);
		const auto start = std::chrono::steady_clock::now();
		unfinished(1, 1, false, draws);
		D->tryReadTexture(Target, 0, texel, 4, true);
		return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
	}
	long screen(u32 grey)
	{
		D->beginScene(true, true, video::SColor(255, grey, grey, grey));
		D->endScene();
		video::IImage* shot = D->createScreenShot();
		const long got = shot ? (long)shot->getPixel(9, 9).getGreen() : -1;
		if (shot)
			shot->drop();
		return got;
	}
};

static void latencyChecks(SPresentation& p, video::E_DRIVER_TYPE type)
{
	video::IVideoDriver* d = p.D;
	const bool dxgi = type != video::EDT_VULKAN;
	auto limitOfDXGI = [&]() -> long
	{
		const video::SExposedVideoData data = d->getExposedVideoData();
		IUnknown* const chain = static_cast<IUnknown*>(type == video::EDT_DIRECT3D11 ? data.D3D11.SwapChain : data.D3D12.SwapChain);
		IDXGISwapChain2* chain2 = 0;
		UINT frames = 0;
		if (FAILED(chain->QueryInterface(__uuidof(IDXGISwapChain2), (void**)&chain2)) || FAILED(chain2->GetMaximumFrameLatency(&frames)))
			frames = 0; // no waitable swapchain
		chain2->Release();
		return (long)frames;
	};
	check(d->queryFeature(video::EVDF_FRAME_LATENCY), "EVDF_FRAME_LATENCY");
	check(!d->setMaxFrameLatency(17), "a limit of 17 frames is refused");
	d->waitForNextFrame(); // nothing to wait for
	check(p.screen(77) == 77, "a frame without a limit", p.screen(77), 77);

	u32 draws = 1;
	p.frameTime(draws); // the first one makes the pipeline
	while (draws < 4096 && p.frameTime(draws) < 25)
		draws *= 2;
	printf("INFO: %u draws, %.1f ms for a frame\n", draws, p.frameTime(draws));
	printf("INFO: without a limit the last frame was unfinished in %ld of 11 frames\n", p.unfinished(12, 1, true, draws));

	for (u32 vsync = 0; vsync < 2; ++vsync)
	{
		d->setVsync(vsync != 0);
		check(d->setMaxFrameLatency(1), vsync ? "a limit of one frame, with vsync" : "a limit of one frame");
		check(!dxgi || limitOfDXGI() == 1, "known to DXGI", dxgi ? limitOfDXGI() : 1, 1);
		long late = p.unfinished(12, 1, true, draws);
		check(late == 0, "the last frame is finished after waitForNextFrame()", late);
		late = p.unfinished(12, 1, false, draws);
		check(late == 0, "or after beginScene() alone", late);
		check(d->setMaxFrameLatency(2), "two frames");
		check(!dxgi || limitOfDXGI() == 2, "known to DXGI", dxgi ? limitOfDXGI() : 2, 2);
		late = p.unfinished(12, 2, true, draws);
		check(late == 0, "the frame before the last one is finished", late);
	}
	d->setVsync(false);

	// The swapchain changes under the limit.
	check(d->setMaxFrameLatency(1) && p.screen(90) == 90, "the picture of a limited frame", p.screen(90), 90);
	d->setSwapchainColorSpace(ESCS_SRGB_LINEAR);
	d->setSwapchainColorSpace(ESCS_SRGB_NONLINEAR);
	d->OnResize(core::dimension2d<u32>(200, 100));
	check(p.screen(91) == 91, "after a change of colour space and size", p.screen(91), 91);
	const long late = p.unfinished(12, 1, true, draws);
	check(late == 0, "the limit still holds", late);
	// Inside a scene.
	d->beginScene(true, true, video::SColor(255, 92, 92, 92));
	check(d->setMaxFrameLatency(3), "a change inside a scene");
	d->endScene();
	check(!dxgi || limitOfDXGI() == 3, "happens in endScene()", dxgi ? limitOfDXGI() : 3, 3);
	check(p.screen(93) == 93, "and a frame after it", p.screen(93), 93);
	if (dxgi)
	{
		const video::SExposedVideoData data = d->getExposedVideoData();
		IUnknown* const chain = static_cast<IUnknown*>(type == video::EDT_DIRECT3D11 ? data.D3D11.SwapChain : data.D3D12.SwapChain);
		chain->AddRef();
		check(!d->setMaxFrameLatency(1) && p.screen(94) == 94, "refused while somebody holds the swapchain", p.screen(94), 94);
		chain->Release();
	}
	if (video::IVideoDriver* context = d->createDeferredContext())
	{
		check(!context->setMaxFrameLatency(1) && !context->queryFeature(video::EVDF_FRAME_LATENCY), "refused on a deferred context");
		context->drop();
	}
	check(d->setMaxFrameLatency(0) && p.screen(95) == 95, "no limit again", p.screen(95), 95);
	for (u32 i = 0; i < 30; ++i) // no wait left over that would run into its timeout
		p.screen(i);
}

//! What a screen makes of it can't be seen from here, only that it is taken or refused.
static void hdrMetadataChecks(SPresentation& p)
{
	video::IVideoDriver* d = p.D;
	if (!d->queryFeature(video::EVDF_HDR_METADATA))
	{
		check(!d->setHDRMetadata(video::SHDRMetadata()), "no HDR metadata without the feature");
		return;
	}
	video::SHDRMetadata content;
	content.MaxLuminance = 1200.f;
	content.MaxContentLight = 900.f;
	content.MaxFrameAverageLight = 300.f;
	check(!d->setHDRMetadata(content), "HDR metadata refused on a SDR swapchain");
	const E_SWAPCHAIN_COLOR_SPACE spaces[2] = { ESCS_HDR10_ST2084, ESCS_SCRGB_LINEAR };
	for (E_SWAPCHAIN_COLOR_SPACE space : spaces)
	{
		const char* const name = space == ESCS_HDR10_ST2084 ? "HDR10" : "scRGB";
		if (!d->setSwapchainColorSpace(space))
		{
			printf("SKIPPED: no %s swapchain here, HDR metadata not checked on it\n", name);
			continue;
		}
		check(d->setHDRMetadata(content), name);
		video::SHDRMetadata wrong = content;
		wrong.RedPrimary.X = 1.5f;
		check(!d->setHDRMetadata(wrong), "a primary outside the diagram");
		wrong = content;
		wrong.MinLuminance = 2000.f;
		check(!d->setHDRMetadata(wrong), "a range upside down");
		wrong = content;
		wrong.MaxContentLight = 100000.f;
		check(!d->setHDRMetadata(wrong), "a light level that does not fit");
		d->beginScene(true, true, video::SColor(255, 60, 60, 60));
		check(d->setHDRMetadata(content), "inside a scene");
		check(d->endScene(), "a frame with it");
		d->OnResize(core::dimension2d<u32>(180, 110));
		d->beginScene(true, true, video::SColor(255, 60, 60, 60));
		check(d->endScene(), "a frame after a resize");
		if (video::IVideoDriver* context = d->createDeferredContext())
		{
			check(!context->setHDRMetadata(content), "refused on a deferred context");
			context->drop();
		}
	}
	d->setSwapchainColorSpace(ESCS_SRGB_NONLINEAR);
	check(!d->setHDRMetadata(content) && p.screen(96) == 96, "refused again after the return to SDR", p.screen(96), 96);
}

static void presentationChecks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	auto material = [&](const char* source)
	{
		return d->getGPUProgrammingServices()->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	SPresentation p = { device, d, d->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "slow", video::ECF_A8R8G8B8),
		new Mesh(d->getVertexDescriptor(0)), material(kSlow), material(kFlat) };
	fill(p.Quad, 100);
	latencyChecks(p, type);
	hdrMetadataChecks(p);
	p.Quad->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
