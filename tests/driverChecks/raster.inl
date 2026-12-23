// The rasterizer state of SMaterial that only Direct3D 12 and Vulkan have: the depth bounds test, the shading
// rate and the sample positions. On the driver, across a submission in the middle of a scene, and in a deferred context.
static const char* kRasterFirstSlice = VS_FLAT
	"Texture2DArray slices : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return slices.Load(int4(i.pos.xy, 0, 0)); }\n";
static const char* kRasterCopy = VS_FLAT
	"Texture2D source : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return source.Load(int3(i.pos.xy, 0)); }\n";
// Where the shader ran within 4 x 4 pixels: the column in green, the row in alpha.
static const char* kRasterPosition = VS_FLAT
	"float4 psMain(VSOut i) : SV_Target { float2 at = frac(i.pos.xy / 4) * 200 / 255; return float4(0, at.x, 0, at.y); }\n";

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

// The same picture with x and y swapped, for an edge between two rows.
static const char* kRasterSwapped =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos.yx, i.pos.z, 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
// Of a depth that grows by 1/32 per pixel: how far right in the pixel the sample is that the color names, 0 to 200.
static const char* kRasterDepthOffset = VS_FLAT
	"Texture2DMS<float> depths : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target\n"
	"{ float at = depths.Load(int2(i.pos.xy), int(i.col.g * 255 + 0.5)) * 32 - i.pos.x + 0.5; return at.xxxx * 200 / 255; }\n";

//! The first `inside` samples in the lower left corner of the pixel, the others in the upper right one.
static bool setCorners(video::IVideoDriver* driver, u32 count, u32 inside)
{
	core::vector2df at[16];
	for (u32 i = 0; i < 16; ++i)
		at[i] = i < inside ? core::vector2df(-.4375f, .4375f) : core::vector2df(.4375f, -.4375f);
	return driver->setSamplePositions(at, count);
}

struct SRasterMaterials
{
	s32 Flat, Slice, Copy, Position, Swapped, DepthOffset;
};

static const char* kRasterKeeps = "until that is cleared";

//! `saidBefore`: how often the log held kRasterKeeps before the first call with this driver.
static void rasterSamplePositions(SStateTest& t, const SRasterMaterials& mats, u32 count, video::ITexture* other, SRasterLog& log, long saidBefore)
{
	using namespace video;
	const core::dimension2d<u32> size(32, 32);
	char name[64];
	sprintf_s(name, "rasterSamples%u%u", count, t.Control ? 1 : 0);
	ITexture* const samples = t.D->addRenderTargetTexture(size, name, ECF_A8R8G8B8, count, 0, 1);
	if (!samples)
	{
		printf("SKIP: sample positions of %u samples, no such target\n", count);
		return;
	}
	// Edges at 10.3 pixels from the left, and 10.7 from the top: of pixel 10 one sample in four of the standard pattern is
	// inside, or one of two.
	const f32 edgeX = 2 * 10.3f / 32 - 1, edgeY = 1 - 2 * 10.7f / 32;
	const long standard = count == 2 ? 100 : 50;
	bool swapped = false;
	auto edge = [&](u32 grey) { t.rect(flat(swapped ? mats.Swapped : mats.Flat), grey, -1, swapped ? edgeY : edgeX); };
	auto show = [&](ITexture* texture, s32 material, u32 grey)
	{
		t.On->setRenderTarget(t.Target, true, true, SColor(0));
		SMaterial copy = flat(material);
		copy.setTexture(0, texture);
		t.rect(copy, grey);
	};
	auto coverage = [&](const auto& set, long want, const char* what)
	{
		for (u32 pass = 0; pass < 2; ++pass)
		{
			swapped = pass != 0;
			t.frame(0, [&] { set(); show(samples, mats.Copy, 0); });
			char text[128];
			sprintf_s(text, "%u sample positions: %s (%s)", count, what, swapped ? "y" : "x");
			t.expect(swapped ? t.P.at(5, 10) : t.P.at(10, 5), want, text);
		}
	};
	auto bind = [&](bool clearDepth) { t.On->setRenderTarget(samples, true, clearDepth, SColor(0)); };

	if (!setCorners(t.On, count, count))
	{
		// Such a device may not even have targets with that many samples.
		printf("SKIP: %u sample positions, which this device refuses\n", count);
		return;
	}
	t.On->setSamplePositions(0, 0);
	coverage([&] { bind(true); edge(200); }, standard, "the standard pattern");
	setCorners(t.On, count, count);
	coverage([&] { bind(true); edge(200); }, 200, "all inside");
	coverage([&] { bind(true); edge(200); }, 200, "still in the next frame");
	setCorners(t.On, count, 0);
	coverage([&] { bind(true); edge(200); }, 0, "all outside");
	setCorners(t.On, count, count / 2);
	coverage([&] { bind(true); edge(200); }, 100, "half of them inside");
	coverage([&] { t.On->setRenderTargetSlice(samples, 0, true, SColor(0)); edge(200); }, 100, "without a depth buffer");
	coverage([&]
	{
		core::array<IRenderTarget> targets;
		targets.push_back(IRenderTarget(samples));
		core::array<bool> clear;
		clear.push_back(true);
		t.On->setRenderTarget(targets, clear, true, SColor(0));
		edge(200);
	}, 100, "an array of targets");
	coverage([&]
	{
		bind(true);
		t.On->draw2DRectangle(SColor(255, 100, 100, 100), core::rect<s32>(0, 0, 32, 32));
		SMaterial hidden = flat(mats.Flat);
		hidden.ZBuffer = ECFN_ALWAYS;
		hidden.ZWriteEnable = true;
		t.rect(hidden, 0, -1, 1, .3f);
		t.On->clearZBuffer();
		SMaterial tested = flat(swapped ? mats.Swapped : mats.Flat);
		tested.ZBuffer = ECFN_GREATER;
		t.rect(tested, 200, -1, swapped ? edgeY : edgeX, .2f);
	}, 100, "after a 2D draw and clearZBuffer()");
	coverage([&]
	{
		setCorners(t.On, count, count);
		bind(true);
		setCorners(t.On, count, 0);
		edge(200);
	}, 200, "a change does not reach the target that is set");
	if (!t.Control)
		coverage([&]
		{
			setCorners(t.On, count, count);
			bind(true);
			texel(other); // submits what is recorded and goes on in another command list
			edge(200);
		}, 200, "after a submission in the middle of the scene");

	// The depth buffer keeps the positions it was cleared with. The driver says so once.
	coverage([&]
	{
		setCorners(t.On, count, count);
		bind(true);
		setCorners(t.On, count, 0);
		t.On->setRenderTarget(other, false, false, SColor(0));
		bind(false);
		edge(200);
	}, 200, "kept with a depth buffer that is not cleared");
	const long says = log.count(kRasterKeeps) - saidBefore;
	check(says == 1, "a depth buffer that keeps its positions: one warning", says, 1);

	sprintf_s(name, "rasterStencil%u%u", count, t.Control ? 1 : 0);
	ITexture* const stencil = t.D->addRenderTargetTexture(size, name, ECF_D24S8, count, 0, 1);
	auto pass = [&](ITexture* depth, bool clearDepth, bool clearStencil, bool readOnly = false)
	{
		SRenderPassDesc desc;
		SRenderPassTarget color;
		color.Texture = samples;
		color.Clear = true;
		desc.Color.push_back(color);
		desc.DepthStencil.Texture = depth;
		desc.ClearDepth = clearDepth;
		desc.ClearStencil = clearStencil;
		desc.ReadOnlyDepth = desc.ReadOnlyStencil = readOnly;
		check(t.On->setRenderPass(desc), "a render pass with sample positions");
	};
	setCorners(t.On, count, count / 2);
	coverage([&] { pass(0, false, false); edge(200); }, 100, "a render pass without a depth buffer");
	if (stencil)
	{
		coverage([&] { pass(stencil, true, true); edge(200); }, 100, "a render pass with one");
		coverage([&]
		{
			setCorners(t.On, count, count);
			pass(stencil, true, true);
			setCorners(t.On, count, 0);
			pass(stencil, true, false);
			edge(200);
		}, 200, "kept with a stencil that is not cleared");
		SMaterial slope = flat(mats.Flat);
		slope.ZBuffer = ECFN_ALWAYS;
		slope.ZWriteEnable = true;
		SMaterial equal = slope;
		equal.ZBuffer = ECFN_EQUAL;
		equal.ZWriteEnable = false;
		for (u32 readOnly = 0; readOnly < (t.D->queryFeature(EVDF_READ_ONLY_DEPTH) ? 2u : 1u); ++readOnly)
		{
			auto again = [&](u32 inside)
			{
				setCorners(t.On, count, inside);
				t.On->setRenderTarget(other, false, false, SColor(0));
				pass(stencil, false, false, readOnly != 0);
			};
			coverage([&]
			{
				setCorners(t.On, count, count);
				pass(stencil, true, true);
				again(0);
				edge(200);
			}, 200, readOnly ? "kept in a pass that only reads its depth" : "kept in a pass that loads its depth");
			coverage([&]
			{
				setCorners(t.On, count, count / 2);
				pass(stencil, true, true);
				t.rect(slope, 100, -1, 1, 0, 1);
				again(count);
				t.rect(equal, 200, -1, 1, 0, 1);
			}, 200, readOnly ? "the depth that a pass only reads is met again" : "the depth that a pass loads is met again");
		}
	}
	else
		printf("SKIP: D24S8 with %u samples\n", count);

	// A depth texture, read sample by sample, copied and drawn on.
	sprintf_s(name, "rasterDepth%u%u", count, t.Control ? 1 : 0);
	ITexture* const depth = t.D->addRenderTargetTexture(size, name, ECF_D32, count, 0, 1);
	sprintf_s(name, "rasterDepthCopy%u%u", count, t.Control ? 1 : 0);
	ITexture* const copy = t.D->addRenderTargetTexture(size, name, ECF_D32, count, 0, 1);
	check(depth && copy, "multisampled depth textures");
	if (depth && copy)
	{
		SMaterial slope = flat(mats.Flat);
		slope.ZBuffer = ECFN_ALWAYS;
		slope.ZWriteEnable = true;
		for (u32 round = 0; round < 3; ++round) // the standard positions, others, and the standard ones again
		{
			if (round == 1)
				setCorners(t.On, count, count / 2);
			else
				t.On->setSamplePositions(0, 0);
			const u32 last = count - 1;
			// Where the first and the last sample are within the pixel, 0 to 200 from left to right.
			const long first = round == 1 ? 12 : count == 2 ? 150 : count == 4 ? 75 : 112;
			const long final = round == 1 ? 187 : count == 2 ? 50 : count == 4 ? 125 : 187;
			for (u32 copied = 0; copied < 2; ++copied)
			{
				for (u32 i = 0; i < 2; ++i)
				{
					t.frame(0, [&]
					{
						t.On->setRenderTarget(samples, true, true, SColor(0), depth);
						t.rect(slope, 200, -1, 1, 0, 1);
						if (copied)
							check(t.On->copyTexture(copy, depth), "a copy of the depth");
						show(copied ? copy : depth, mats.DepthOffset, i ? last : 0);
					});
					char text[128];
					sprintf_s(text, "%u sample positions: the depth of sample %u%s, %s", count, i ? last : 0, copied ? " in a copy" : "",
						round == 1 ? "moved" : "standard");
					t.expect(t.P.at(10, 5), i ? final : first, text);
				}
			}
			// Equal depths only where the samples are the same ones.
			t.frame(0, [&]
			{
				t.On->setRenderTarget(samples, true, true, SColor(0), depth);
				t.rect(slope, 100, -1, 1, 0, 1);
				t.On->setRenderTarget(other, false, false, SColor(0));
				t.On->setRenderTarget(samples, false, false, SColor(0), depth);
				SMaterial equal = slope;
				equal.ZBuffer = ECFN_EQUAL;
				equal.ZWriteEnable = false;
				t.rect(equal, 200, -1, 1, 0, 1);
				show(samples, mats.Copy, 0);
			});
			t.expect(t.P.at(10, 5), 200, "sample positions: a second draw meets the same depth");
		}
	}

	setCorners(t.On, count, count);
	t.frame(0, [&] { edge(200); });
	t.expect(t.P.at(10, 5), 0, "sample positions: not of a target without samples");
	check(t.On->setSamplePositions(0, 0), "back to the standard pattern");
	coverage([&] { bind(true); edge(200); }, standard, "the standard pattern again");
}

//! The refusals, and what a driver without the feature does.
static void rasterSampleRefusals(video::IVideoDriver* driver)
{
	const core::vector2df fine[4] = {};
	const core::vector2df outside[4] = { core::vector2df(0, .5f) };
	const bool has = driver->queryFeature(video::EVDF_SAMPLE_POSITIONS);
	check(driver->setSamplePositions(fine, 4) == has, "setSamplePositions() works when the flag says so");
	check(!driver->setSamplePositions(outside, 4), "a position half a pixel away is refused");
	check(!driver->setSamplePositions(0, 4), "no positions are refused");
	check(!driver->setSamplePositions(fine, 3), "3 samples are refused");
	check(!driver->setSamplePositions(fine, 1), "1 sample is refused");
	check(driver->setSamplePositions(0, 0), "the standard pattern is not");
}

//! A multisampled back buffer.
static void rasterBackBuffer(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.AntiAlias = 4;
	IrrlichtDevice* device = createDeviceEx(params);
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	const s32 mat = d->getGPUProgrammingServices()->addHighLevelShaderMaterial(kState, "vsMain", video::EVST_VS_4_0, kState, "psMain",
		video::EPST_PS_4_0, 0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	SStateTest t;
	t.Device = device;
	t.D = t.On = d;
	auto picture = [&]
	{
		t.Used = 0;
		device->run();
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		t.rect(flat(mat), 200, -1, 2 * 10.3f / d->getScreenSize().Width - 1);
		d->endScene();
		video::IImage* shot = d->createScreenShot();
		check(shot && shot->getDimension() == d->getScreenSize(), "the screen size is that of the back buffer");
		const long green = shot ? (long)shot->getPixel(10, 5).getGreen() : -1;
		if (shot)
			shot->drop();
		return green;
	};
	const long standard = picture();
	check(close(standard, 50), "back buffer with 4 samples: the standard pattern", standard, 50);
	for (u32 inside = 0; inside <= 4; inside += 2)
	{
		check(setCorners(d, 4, inside), "positions for the back buffer");
		const long got = picture();
		check(close(got, inside * 50), "back buffer with 4 samples: other positions", got, inside * 50);
	}
	d->setSamplePositions(0, 0);
	const long again = picture();
	check(close(again, 50), "back buffer with 4 samples: the standard pattern again", again, 50);
	for (Mesh* mesh : t.Meshes)
		mesh->drop();
	validationCheck(d);
	device->drop();
}

//! What E_SHADING_RATE n shades together.
static const u32 kRasterRates[][2] = { { 1, 1 }, { 1, 2 }, { 2, 1 }, { 2, 2 }, { 2, 4 }, { 4, 2 }, { 4, 4 } };

//! With `samples` the picture goes to that multisampled target first, and is averaged when it is drawn into t.Target.
static void rasterShadingRate(SStateTest& t, s32 flatMat, s32 positionMat, s32 copyMat, video::ITexture* other, video::ITexture* samples = 0)
{
	using namespace video;
	auto frame = [&](const auto& draw)
	{
		t.frame(0, [&]
		{
			if (samples)
				t.On->setRenderTarget(samples, true, true, SColor(0));
			draw();
			if (samples)
			{
				t.On->setRenderTarget(t.Target, true, true, SColor(0));
				SMaterial copy = flat(copyMat);
				copy.setTexture(0, samples);
				t.rect(copy, 0);
			}
		});
	};
	const s32 allowed = t.D->getDriverAttributes().getAttributeAsInt("ShadingRates");
	auto rated = [&](u8 rate)
	{
		SMaterial m = flat(positionMat);
		m.ShadingRate = rate;
		return m;
	};
	// Green of pixel (4, 4) is 25, 50 or 100 for 1, 2 or 4 columns together, and alpha the same for the rows.
	auto expectRate = [&](u8 rate, const char* what)
	{
		char text[128];
		sprintf_s(text, "shading rate: %s, %u x %u (columns)", what, kRasterRates[rate][0], kRasterRates[rate][1]);
		t.expect(t.P.at(4, 4), kRasterRates[rate][0] * 25, text);
		sprintf_s(text, "shading rate: %s, %u x %u (rows)", what, kRasterRates[rate][0], kRasterRates[rate][1]);
		t.expect(t.P.alpha(4, 4), kRasterRates[rate][1] * 25, text);
	};
	for (u8 rate = ESR_1X1; rate <= ESR_4X4; ++rate)
	{
		// The largest allowed rate that is neither wider nor taller.
		u8 want = ESR_1X1;
		for (u8 i = 0; i <= rate; ++i)
			if ((allowed & (1 << i)) && kRasterRates[i][0] <= kRasterRates[rate][0] && kRasterRates[i][1] <= kRasterRates[rate][1])
				want = i;
		if (allowed && want != rate && !t.Control)
			printf("SKIP: E_SHADING_RATE %u itself, which this device has not; it draws with %u\n", rate, want);
		frame([&] { t.rect(rated(rate), 0); });
		expectRate(want, "the picture");
		frame([&] { t.rect(rated(rate), 0); t.rect(rated(ESR_1X1), 0); });
		expectRate(ESR_1X1, "gone with the next material");
	}
	frame([&] { t.rect(rated(200), 0); });
	expectRate(ESR_1X1, "a value that is no rate");
	if (!allowed)
		return;

	frame([&] { t.rect(rated(ESR_1X2), 0); t.rect(rated(ESR_2X1), 0); });
	expectRate(ESR_2X1, "a change of the rate alone");
	// Shadows and 2D draws at full rate: a gradient differs between two pixels that would be one.
	frame([&]
	{
		t.rect(rated(ESR_2X2), 0);
		const SColor left(255, 0, 0, 0), right(255, 255, 255, 255);
		t.On->draw2DRectangle(core::rect<s32>(0, 0, 32, 32), left, right, left, right);
	});
	t.expect(t.P.at(5, 4) - t.P.at(4, 4), 8, "shading rate: gone with a 2D draw");
	frame([&]
	{
		SMaterial floor = flat(flatMat);
		floor.ZBuffer = ECFN_ALWAYS;
		floor.ZWriteEnable = true;
		t.rect(floor, 255);
		core::array<core::vector3df> volume;
		const f32 corners[6][2] = { { -1, -1 }, { -1, 1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { 1, -1 } };
		for (const auto& c : corners)
			volume.push_back(core::vector3df(c[0], c[1], .3f));
		for (u32 i = 0; i < 3; ++i)
			t.On->setTransform(i == 0 ? ETS_WORLD : i == 1 ? ETS_VIEW : ETS_PROJECTION, core::IdentityMatrix);
		SMaterial coarse = rated(ESR_2X2);
		coarse.ColorMask = ECP_NONE;
		t.rect(coarse, 0);
		t.On->drawStencilShadowVolume(volume, true);
		t.rect(coarse, 0);
		const SColor left(255, 0, 0, 0), right(0, 0, 0, 0);
		t.On->drawStencilShadow(true, left, right, left, right);
	});
	t.expect(labs(t.P.at(5, 4) - t.P.at(4, 4)), 8, "shading rate: not of a stencil shadow");
	if (!t.Control)
	{
		frame([&]
		{
			t.rect(rated(ESR_2X2), 0);
			texel(other); // submits what is recorded and goes on in another command list
			t.rect(rated(ESR_2X2), 0);
		});
		expectRate(ESR_2X2, "after a submission in the middle of the scene");
		frame([&]
		{
			t.rect(rated(ESR_2X2), 0);
			texel(other);
			t.rect(rated(ESR_1X1), 0);
		});
		expectRate(ESR_1X1, "off after a submission in the middle of the scene");
	}
}

//! Pixel shader runs per rate, as the device counts them.
static void rasterShadingCount(SStateTest& t, s32 flatMat)
{
	using namespace video;
	const s32 allowed = t.D->getDriverAttributes().getAttributeAsInt("ShadingRates");
	ITexture* small = t.Target;
	t.Target = t.D->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "rasterCount", ECF_A8R8G8B8);
	u64 full = 0;
	for (u8 rate = ESR_1X1; rate <= ESR_4X4; ++rate)
	{
		if (!(allowed & (1 << rate)))
			continue;
		IVideoDriver::SPipelineStatistics stats;
		bool counted = false;
		for (u32 i = 0; i < 8; ++i) // a result comes one or two frames late
		{
			t.frame(0, [&]
			{
				SMaterial m = flat(flatMat);
				m.ShadingRate = rate;
				t.rect(m, 200);
			});
			counted = t.D->getPipelineStatistics(stats);
		}
		if (rate == ESR_1X1)
			full = stats.PixelShaderInvocations;
		const long share = full ? (long)(stats.PixelShaderInvocations * 1000 / full) : 0;
		const long want = 1000 / (long)(kRasterRates[rate][0] * kRasterRates[rate][1]);
		printf("rate %u x %u: %llu pixel shader invocations\n", kRasterRates[rate][0], kRasterRates[rate][1], (unsigned long long)stats.PixelShaderInvocations);
		check(counted && full >= 256 * 256 && share >= want && share <= want + 30, "shading rate: its share of the pixel shader invocations, in 1/1000", share, want);
		t.expect(t.P.at(5, 5), 200, "shading rate: the counted picture");
	}
	t.Target = small;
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
	const s32 flatMat = material(kState), sliceMat = material(kRasterFirstSlice), copyMat = material(kRasterCopy),
		positionMat = material(kRasterPosition);
	const SRasterMaterials mats = { flatMat, sliceMat, copyMat, positionMat, material(kRasterSwapped), material(kRasterDepthOffset) };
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
		{ video::EVDF_VARIABLE_RATE_SHADING, "EVDF_VARIABLE_RATE_SHADING" },
		{ video::EVDF_SAMPLE_POSITIONS, "EVDF_SAMPLE_POSITIONS" },
	};
	for (const auto& flag : flags)
	{
		if (!d->queryFeature(flag.Flag))
			printf("SKIP: what needs %s, which this device has not\n", flag.Name);
		check(type != video::EDT_DIRECT3D11 || !d->queryFeature(flag.Flag), "Direct3D 11 has none of this");
	}

	rasterDepthBounds(test, flatMat, sliceMat, slices, other);
	const s32 rates = d->getDriverAttributes().getAttributeAsInt("ShadingRates");
	printf("ShadingRates 0x%x, ShadingRateTileSize %d\n", rates, d->getDriverAttributes().getAttributeAsInt("ShadingRateTileSize"));
	const bool hasRates = d->queryFeature(video::EVDF_VARIABLE_RATE_SHADING);
	check(hasRates ? (rates & 0xf) == 0xf : rates == 0, "the allowed shading rates: at least 1x1, 1x2, 2x1 and 2x2 with the feature", rates);
	rasterShadingRate(test, flatMat, positionMat, copyMat, other);
	if (hasRates)
	{
		rasterShadingCount(test, flatMat);
		test.Prefix = "4 samples: ";
		rasterShadingRate(test, flatMat, positionMat, copyMat, other, d->addRenderTargetTexture(size, "raster4x", video::ECF_A8R8G8B8, 4, 0, 1));
		test.Prefix = "";
	}
	rasterSampleRefusals(d);
	const bool hasPositions = d->queryFeature(video::EVDF_SAMPLE_POSITIONS);
	long said = log.count(kRasterKeeps);
	for (u32 count = 2; hasPositions && count <= 8; count *= 2)
		rasterSamplePositions(test, mats, count, other, log, said);
	for (const auto& flag : flags)
	{
		const std::string line = std::string(flag.Name) + " is absent";
		const long warned = d->queryFeature(flag.Flag) ? 0 : 1;
		check(log.count(line.c_str()) == warned, "without the feature: one warning", log.count(line.c_str()), warned);
	}

	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		rasterDepthBounds(test, flatMat, sliceMat, slices, other);
		rasterShadingRate(test, flatMat, positionMat, copyMat, other);
		said = log.count(kRasterKeeps);
		for (u32 count = 2; hasPositions && count <= 8; count *= 2)
			rasterSamplePositions(test, mats, count, other, log, said);
		ctx->drop();
	}

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	if (hasPositions)
		rasterBackBuffer(type);

	if (type == video::EDT_DIRECT3D12)
	{
		const std::filesystem::path directory = std::filesystem::current_path() / "cache-raster";
		std::error_code error;
		std::filesystem::remove_all(directory, error);
		for (u32 run = 0; run < 2; ++run)
			rasterCacheRun(type, directory.string(), run);
	}
}
