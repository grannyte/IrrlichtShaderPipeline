// The rasterizer state of SMaterial that only Direct3D 12 and Vulkan have: the depth bounds test. On the driver, across a
// submission in the middle of a scene, and in a deferred context.
static const char* kRasterFirstSlice = VS_FLAT
	"Texture2DArray slices : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return slices.Load(int4(i.pos.xy, 0, 0)); }\n";

//! Counts the lines of the log that hold a text, and prints them all.
struct SRasterLog : public IEventReceiver
{
	std::mutex Lock;
	std::vector<std::string> Lines;
	virtual bool OnEvent(const SEvent& event)
	{
		if (event.EventType != EET_LOG_TEXT_EVENT)
			return false;
		std::lock_guard<std::mutex> lock(Lock);
		Lines.push_back(event.LogEvent.Text);
		printf("%s\n", event.LogEvent.Text);
		return true;
	}
	long count(const char* text)
	{
		std::lock_guard<std::mutex> lock(Lock);
		return (long)std::count_if(Lines.begin(), Lines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
	}
};

static void rasterDepthBounds(SStateTest& t, s32 flatMat, s32 sliceMat, video::ITexture* slices, video::ITexture* other)
{
	using namespace video;
	const u32 L = 5, R = 26;
	auto writes = [&](f32 left, f32 right)
	{
		SMaterial m = flat(flatMat);
		m.ZBuffer = ECFN_ALWAYS;
		m.ZWriteEnable = true;
		t.rect(m, 30, -1, 0, left);
		t.rect(m, 30, 0, 1, right);
	};
	auto bounded = [&](f32 low, f32 high, u8 test = ECFN_DISABLED)
	{
		SMaterial m = flat(flatMat);
		m.ZBuffer = test;
		m.DepthBoundsMin = low;
		m.DepthBoundsMax = high;
		return m;
	};
	// The left half of the target holds a depth of .25, the right half of .75.
	const struct { f32 Low, High; u8 Test; f32 Z; long Left, Right; const char* What; } cases[] =
	{
		{ .5f, 1, ECFN_DISABLED, .1f, 30, 200, "the near half" },
		{ 0, .5f, ECFN_DISABLED, .1f, 200, 30, "the far half" },
		{ .2f, .8f, ECFN_DISABLED, .1f, 200, 200, "both" },
		{ .4f, .6f, ECFN_DISABLED, .5f, 30, 30, "the depth drawn does not count" },
		{ .25f, .25f, ECFN_DISABLED, .1f, 200, 30, "the limits are included" },
		{ 0, 1, ECFN_DISABLED, .1f, 200, 200, "0 to 1 is off" },
		{ -3, .5f, ECFN_DISABLED, .1f, 200, 30, "below 0" },
		{ .5f, 7, ECFN_DISABLED, .1f, 30, 200, "above 1" },
		{ .8f, .2f, ECFN_DISABLED, .1f, 30, 30, "a minimum above the maximum" },
		{ .1f, .9f, ECFN_GREATER, .5f, 200, 30, "with a depth test, which hides the right half" },
		{ .5f, 1, ECFN_GREATER, .5f, 30, 30, "with a depth test, neither passes both" },
	};
	const bool has = t.D->queryFeature(EVDF_DEPTH_BOUNDS);
	for (const auto& c : cases)
	{
		t.frame(0, [&]
		{
			writes(.25f, .75f);
			t.rect(bounded(c.Low, c.High, c.Test), 200, -1, 1, c.Z);
		});
		char what[96];
		sprintf_s(what, "depth bounds: %s (left)", c.What);
		const bool depth = c.Test == ECFN_GREATER; // without the feature only this test is left
		t.expect(t.P.at(L, 5), has ? c.Left : 200, what);
		sprintf_s(what, "depth bounds: %s (right)", c.What);
		t.expect(t.P.at(R, 5), has ? c.Right : depth ? 30 : 200, what);
	}
	if (!has)
		return;

	t.frame(30, [&] { t.rect(bounded(0, 0), 200, -1, 0); t.rect(bounded(.001f, 1), 200, 0, 1); });
	t.expect(t.P.at(L, 5), 200, "depth bounds: a cleared buffer holds 0");
	t.expect(t.P.at(R, 5), 30, "depth bounds: and nothing nearer");
	t.frame(0, [&]
	{
		writes(.25f, .75f);
		t.rect(bounded(.5f, 1), 100);
		t.rect(bounded(0, .5f), 200);
	});
	t.expect(t.P.at(L, 5), 200, "depth bounds: a change of the limits alone (left)");
	t.expect(t.P.at(R, 5), 100, "depth bounds: a change of the limits alone (right)");
	t.frame(0, [&]
	{
		SMaterial writer = bounded(.5f, 1, ECFN_ALWAYS);
		writer.ZWriteEnable = true;
		writes(.25f, .75f);
		t.rect(writer, 100, -1, 1, .4f);
		t.rect(bounded(.3f, .5f), 200);
	});
	t.expect(t.P.at(L, 5), 30, "depth bounds: no depth is written where they fail");
	t.expect(t.P.at(R, 5), 200, "depth bounds: but where they pass");
	t.frame(0, [&]
	{
		SMaterial mark = bounded(.5f, 1);
		mark.ColorMask = ECP_NONE;
		mark.Stencil.Enable = true;
		mark.Stencil.Front.PassOp = mark.Stencil.Front.DepthFailOp = mark.Stencil.Front.FailOp = ESO_INCR;
		SMaterial marked = flat(flatMat);
		marked.Stencil.Enable = true;
		marked.Stencil.Ref = 1;
		marked.Stencil.Front.Func = ECFN_EQUAL;
		writes(.25f, .75f);
		t.rect(mark, 0);
		t.rect(marked, 200);
	});
	t.expect(t.P.at(L, 5), 30, "depth bounds: no stencil operation where they fail");
	// llvmpipe tests the bounds, but then leaves the stencil alone everywhere.
	if (t.D->getVendorInfo().find("llvmpipe") >= 0)
		printf("SKIP: the stencil where the depth bounds pass, wrong on llvmpipe (got %ld, want 200)\n", t.P.at(R, 5));
	else
		t.expect(t.P.at(R, 5), 200, "depth bounds: but where they pass, with stencil");
	for (u32 kind = 0; kind < 2; ++kind)
	{
		t.frame(0, [&]
		{
			writes(.25f, .75f);
			t.rect(bounded(.5f, 1), 100);
			if (kind)
				t.On->draw2DRectangle(SColor(255, 200, 200, 200), core::rect<s32>(0, 0, 32, 32));
			else
				t.rect(flat(flatMat), 200);
		});
		t.expect(t.P.at(L, 5), 200, kind ? "depth bounds: gone with a 2D draw" : "depth bounds: gone with the next material");
	}
	if (!t.Control)
	{
		t.frame(0, [&]
		{
			writes(.25f, .75f);
			t.rect(bounded(.5f, 1), 100);
			texel(other); // submits what is recorded and goes on in another command list
			t.rect(bounded(.5f, 1), 200);
		});
		t.expect(t.P.at(L, 5), 30, "depth bounds: after a submission in the middle of the scene (left)");
		t.expect(t.P.at(R, 5), 200, "depth bounds: after a submission in the middle of the scene (right)");
	}
	bool bound = false;
	t.frame(0, [&]
	{
		bound = t.On->setRenderTargetSlice(slices, 0, true, SColor(255, 30, 30, 30));
		t.rect(bounded(.5f, .6f), 200);
		t.On->setRenderTarget(t.Target, true, true, SColor(0));
		SMaterial copy = flat(sliceMat);
		copy.setTexture(0, slices);
		t.rect(copy, 0);
	});
	check(bound, "a target without a depth buffer");
	t.expect(t.P.at(L, 5), 200, "depth bounds: pass without a depth buffer");
}

//! Pipelines with this state in the file of the pipeline cache: `run` 1 loads what run 0 compiled.
static void rasterCacheRun(video::E_DRIVER_TYPE type, const std::string& directory, u32 run)
{
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.LoggingLevel = ELL_INFORMATION;
	params.EventReceiver = &log;
	params.PipelineCacheDirectory = directory.c_str();
	IrrlichtDevice* device = createDeviceEx(params);
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	SStateTest t;
	t.Device = device;
	t.D = t.On = d;
	t.Control = 0;
	t.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "rasterCache", video::ECF_A8R8G8B8);
	const s32 mat = d->getGPUProgrammingServices()->addHighLevelShaderMaterial(kState, "vsMain", video::EVST_VS_4_0, kState, "psMain",
		video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	t.frame(30, [&]
	{
		video::SMaterial m = flat(mat);
		m.DepthBoundsMax = .5f;
		t.rect(m, 100);
		m.DepthBoundsMin = m.DepthBoundsMax = 1;
		t.rect(m, 200);
	});
	t.expect(t.P.at(5, 5), 100, run ? "depth bounds: a pipeline of the previous run" : "depth bounds: with a pipeline cache");
	for (Mesh* mesh : t.Meshes)
		mesh->drop();
	device->drop();
	if (run)
		check(log.count("pipelines: 0 compiled") == 1 && !log.count("does not match"), "every pipeline came from the file");
}

static void rasterChecks(video::E_DRIVER_TYPE type)
{
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true; // or Direct3D 11 has no deferred context
	params.Stencilbuffer = true;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);

	const core::dimension2d<u32> size(32, 32);
	auto material = [&](const char* source)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		check(id >= 0, "shader");
		return id;
	};
	const s32 flatMat = material(kState), sliceMat = material(kRasterFirstSlice);
	video::ITexture* slices = d->addRenderTargetTexture(size, "rasterSlices", video::ECF_A8R8G8B8, 1, 0, 2, video::ETT_2D_ARRAY);
	video::ITexture* other = d->addRenderTargetTexture(size, "rasterOther", video::ECF_A8R8G8B8);
	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(size, "raster", video::ECF_A8R8G8B8);

	const struct { video::E_VIDEO_DRIVER_FEATURE Flag; const char* Name; } flags[] =
	{
		{ video::EVDF_DEPTH_BOUNDS, "EVDF_DEPTH_BOUNDS" },
	};
	for (const auto& flag : flags)
	{
		if (!d->queryFeature(flag.Flag))
			printf("SKIP: what needs %s, which this device has not\n", flag.Name);
		check(type != video::EDT_DIRECT3D11 || !d->queryFeature(flag.Flag), "Direct3D 11 has none of this");
	}

	rasterDepthBounds(test, flatMat, sliceMat, slices, other);
	const long warned = d->queryFeature(video::EVDF_DEPTH_BOUNDS) ? 0 : 1;
	check(log.count("EVDF_DEPTH_BOUNDS is absent") == warned, "depth bounds without the feature: one warning", log.count("EVDF_DEPTH_BOUNDS is absent"), warned);

	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		rasterDepthBounds(test, flatMat, sliceMat, slices, other);
		ctx->drop();
	}

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();

	if (type == video::EDT_DIRECT3D12)
	{
		const std::filesystem::path directory = std::filesystem::current_path() / "cache-raster";
		std::error_code error;
		std::filesystem::remove_all(directory, error);
		for (u32 run = 0; run < 2; ++run)
			rasterCacheRun(type, directory.string(), run);
	}
}
