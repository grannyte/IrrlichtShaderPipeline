// setRenderPass(): a mip, slice, face or depth slice as the target, the clears and masks per target, layered passes and
// passes without a target. Everything but the refusals runs on the driver and again in a deferred context. The D3D11
// driver prints what its debug layer has to say as "D3D11 validation".
static const char* kPassTargets = VS_FLAT
	"struct Out { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; };\n"
	"Out psMain(VSOut i) { Out o; o.a = o.b = o.c = i.col; return o; }\n";
// The color says what to show: 16 * slice + mip.
#define PASS_SHOW(type, at) VS_FLAT \
	type " tex : register(t0);\n" \
	"float4 psMain(VSOut i) : SV_Target { uint v = (uint)(i.col.r * 255.0 + 0.5); return tex.Load(" at ").rrrr; }\n"
static const char* kPassShow2D = PASS_SHOW("Texture2D", "int3(i.pos.xy, v & 15)");
static const char* kPassShowArray = PASS_SHOW("Texture2DArray", "int4(i.pos.xy, v >> 4, v & 15)");
static const char* kPassShowVolume = PASS_SHOW("Texture3D", "int4(i.pos.xy, v >> 4, v & 15)");
// Every triangle to six layers, in a grey of its own.
static const char* kPassLayers =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct GSIn { float4 pos : SV_Position; };\n"
	"struct GSOut { float4 pos : SV_Position; float4 col : COLOR0; uint layer : SV_RenderTargetArrayIndex; };\n"
	"GSIn vsMain(VSIn i) { GSIn o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"[maxvertexcount(18)]\n"
	"void gsMain(triangle GSIn input[3], inout TriangleStream<GSOut> stream)\n"
	"{ for (uint l = 0; l < 6; ++l) { for (int k = 0; k < 3; ++k) { GSOut o; o.pos = input[k].pos; o.col = ((30.0 + 30.0 * l) / 255.0).xxxx; o.layer = l; stream.Append(o); } stream.RestartStrip(); } }\n"
	"float4 psMain(GSOut i) : SV_Target { return i.col; }\n";
static const char* kPassVertexLayer =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; uint layer : SV_RenderTargetArrayIndex; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; o.layer = (uint)(i.col.r * 255.0 + 0.5) / 50; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kPassTwo = VS_FLAT
	"struct Out { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
	"Out psMain(VSOut i) { Out o; o.a = o.b = i.col; return o; }\n";
static const char* kPassNoColor = VS_FLAT
	"void psMain(VSOut i) { }\n";
static const char* kPassCount = VS_FLAT
	"RWStructuredBuffer<uint> count : register(u1);\n"
	"void psMain(VSOut i, uint covered : SV_Coverage) { InterlockedAdd(count[0], countbits(covered)); InterlockedAdd(count[1], 1); }\n";

struct SPassMaterials
{
	s32 Flat, NoColor, Two, Targets, Show2D, ShowArray, ShowVolume, Layers, VertexLayer, Count;
};

//! A channel of an A8R8G8B8 target: red, green, blue, alpha.
static long passTexel(video::ITexture* t, u32 mips, u32 mip, u32 slice, u32 x, u32 y = 0, u32 channel = 1)
{
	const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY, mip + slice * mips));
	const long value = p ? p[t->getPitch() * y + x * 4 + channel] : -1;
	t->unlock();
	return value;
}

static video::SRenderPassTarget passTarget(video::ITexture* t, u32 mip = 0, u32 slice = 0, long clear = -1)
{
	video::SRenderPassTarget target;
	target.Texture = t;
	target.MipLevel = mip;
	target.FirstSlice = slice;
	target.Clear = clear >= 0;
	target.ClearColor = video::SColorf(clear / 255.f, clear / 255.f, clear / 255.f, 1.f);
	return target;
}

static video::SRenderPassDesc passOf(const video::SRenderPassTarget& target)
{
	video::SRenderPassDesc desc;
	desc.Color.push_back(target);
	return desc;
}

static void passParts(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const SMaterial plain = flat(mat.Flat);
	const core::dimension2d<u32> size(16, 16);
	static ITexture *array, *cube, *volume, *other, *second;
	if (!t.Control)
	{
		array = t.D->addRenderTargetTexture(size, "passArray", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 4);
		cube = t.D->addRenderTargetTexture(size, "passCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE);
		volume = t.D->addRenderTargetTexture(size, "passVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D, 3);
		other = t.D->addRenderTargetTexture(size, "passOther", ECF_A8R8G8B8);
		second = t.D->addRenderTargetTexture(size, "passSecond", ECF_A8R8G8B8);
	}
	check(array && cube && volume && other, "pass: textures");
	if (!array || !cube || !volume || !other)
		return;
	auto pass = [&](const SRenderPassDesc& desc) { check(t.On->setRenderPass(desc), "pass: set"); };
	auto back = [&] { t.On->setRenderTarget(t.Target, false, false, SColor(0)); };

	// ---- every mip and slice on its own
	t.frame(0, [&]
	{
		for (u32 slice = 0; slice < 4; ++slice)
			for (u32 mip = 0; mip < 4; ++mip)
			{
				t.On->setRenderPass(passOf(passTarget(array, mip, slice, 20 + slice * 40 + mip * 10)));
				if (slice == 2 && mip == 1)
					t.rect(plain, 200, -1, 0);
			}
	});
	for (u32 slice = 0; slice < 4; ++slice)
		for (u32 mip = 0; mip < 4; ++mip)
			t.expect(passTexel(array, 4, mip, slice, (16 >> mip) - 1), 20 + slice * 40 + mip * 10, "pass: a mip of a slice cleared");
	t.expect(passTexel(array, 4, 1, 2, 3, 7), 200, "pass: drawn into half of it");
	t.expect(passTexel(array, 4, 1, 2, 4, 7), 110, "pass: and not into the other half");
	t.frame(0, [&]
	{
		pass(passOf(passTarget(array, 1, 2)));
		check(t.On->getCurrentRenderTargetSize() == core::dimension2d<u32>(8, 8), "pass: the size of the mip");
		t.rect(plain, 90, 0, .5f);
		back();
		SMaterial show = flat(mat.ShowArray);
		show.setTexture(0, array);
		t.rect(show, 2 * 16 + 1, -1, 0);
		t.rect(show, 3 * 16 + 0, 0, 1);
	});
	t.expect(t.P.at(3, 7), 200, "pass: without a clear it keeps what was there, sampled in the same scene");
	t.expect(t.P.at(5, 7), 90, "pass: and gets what is drawn");
	t.expect(t.P.at(7, 7), 110, "pass: the rest too");
	t.expect(passTexel(array, 4, 1, 1, 5), 70, "pass: the slice beside it is untouched");
	t.expect(passTexel(array, 4, 2, 2, 2), 120, "pass: the mip below it as well");

	// ---- the channels of the clear color, as a shader would write them
	t.frame(0, [&]
	{
		SRenderPassTarget target = passTarget(other, 0, 0, 0);
		target.ClearColor = SColorf(.2f, .4f, .6f, .8f);
		pass(passOf(target));
	});
	for (u32 channel = 0; channel < 4; ++channel)
		t.expect(passTexel(other, 1, 0, 0, 3, 3, channel), 51 * (channel + 1), "pass: a channel of the clear color");

	// ---- faces of a cube, slices of a volume
	t.frame(0, [&]
	{
		for (u32 face = 0; face < 6; ++face)
			t.On->setRenderPass(passOf(passTarget(cube, 0, face, 100 + face * 20)));
		pass(passOf(passTarget(cube, 0, 4)));
		t.rect(plain, 50, 0, 1);
	});
	for (u32 face = 0; face < 6; ++face)
		t.expect(passTexel(cube, 1, 0, face, 2), 100 + face * 20, "pass: a face of a cube");
	t.expect(passTexel(cube, 1, 0, 4, 12), 50, "pass: drawn to a face");
	t.expect(passTexel(cube, 1, 0, 5, 12), 200, "pass: and not to the next one");
	t.frame(0, [&]
	{
		for (u32 mip = 0; mip < 3; ++mip)
			for (u32 slice = 0; slice < (8u >> mip); ++slice)
				t.On->setRenderPass(passOf(passTarget(volume, mip, slice, 10 + mip * 80 + slice * 10)));
		pass(passOf(passTarget(volume, 1, 2)));
		t.rect(plain, 250, -1, 0);
		back();
		SMaterial show = flat(mat.ShowVolume);
		show.setTexture(0, volume);
		t.rect(show, 7 * 16 + 0, -1, 0);
	});
	t.expect(t.P.at(3, 3), 80, "pass: the last slice of a volume");
	const u32 at[][3] = { { 0, 0, 10 }, { 0, 3, 40 }, { 1, 1, 100 }, { 1, 2, 250 }, { 1, 3, 120 }, { 2, 1, 180 } };
	for (const auto& a : at)
	{
		t.frame(0, [&]
		{
			SMaterial show = flat(mat.ShowVolume);
			show.setTexture(0, volume);
			t.rect(show, a[1] * 16 + a[0]);
		});
		t.expect(t.P.at(0, 0), a[2], "pass: a slice of a mip of a volume");
	}

	// ---- several targets: clears and masks of their own, two slices of one texture among them
	for (u32 round = 0; round < 2; ++round) // the second time, every pipeline has been built once
	{
		t.frame(0, [&]
		{
			t.On->setRenderPass(passOf(passTarget(array, 0, 1, 33)));
			SRenderPassDesc desc;
			desc.Color.push_back(passTarget(array, 0, 0, 60));
			desc.Color.push_back(passTarget(array, 0, 1));
			desc.Color.push_back(passTarget(other, 0, 0, 100));
			desc.Color[1].ColorMask = ECP_GREEN | ECP_ALPHA;
			desc.Color[2].ColorMask = ECP_NONE;
			pass(desc);
			SMaterial mrt = flat(mat.Targets);
			mrt.setTargetBlend(0, EBO_ADD, pack_textureBlendFunc(EBF_ONE, EBF_ONE));
			t.rect(mrt, 40, -1, 0);
			mrt.setTargetBlend(1, EBO_REVSUBTRACT, pack_textureBlendFunc(EBF_ONE, EBF_ONE));
			mrt.ColorMask = ECP_RGB;
			t.rect(mrt, 13, .5f, 1);
			// The same material on other targets, then on these again.
			SRenderPassDesc others = passOf(passTarget(array, 0, 3, 10));
			others.Color.push_back(passTarget(second, 0, 0, 100));
			others.Color.push_back(passTarget(array, 0, 2, 20));
			pass(others);
			t.rect(mrt, 13);
			desc.Color[0].Clear = desc.Color[2].Clear = false;
			desc.Color[2].ColorMask = ECP_ALL;
			pass(desc);
			t.rect(mrt, 13, .5f, 1);
		});
		t.expect(passTexel(array, 4, 0, 0, 2), 100, "pass, targets: the first adds");
		t.expect(passTexel(array, 4, 0, 0, 9), 60, "pass, targets: the clear color of the first");
		t.expect(passTexel(array, 4, 0, 1, 2), 73, "pass, targets: the second adds as well, green is in its mask");
		t.expect(passTexel(array, 4, 0, 1, 2, 0, 0), 33, "pass, targets: red is not");
		t.expect(passTexel(array, 4, 0, 1, 9), 33, "pass, targets: the second was not cleared");
		t.expect(passTexel(other, 1, 0, 0, 2), 100, "pass, targets: the third is masked");
		t.expect(passTexel(array, 4, 0, 0, 14), 86, "pass, targets: setTargetBlend(), the first, twice");
		t.expect(passTexel(array, 4, 0, 1, 14), 7, "pass, targets: setTargetBlend(), the second, twice");
		t.expect(passTexel(array, 4, 0, 1, 14, 0, 2), 33, "pass, targets: and both masks count");
		t.expect(passTexel(other, 1, 0, 0, 14), 113, "pass, targets: the third once, its mask gone with the next pass");
		t.expect(passTexel(array, 4, 0, 3, 14), 23, "pass, targets: another pass in between");
		t.expect(passTexel(second, 1, 0, 0, 14), 87, "pass, targets: with the same blending");
	}

	// ---- back to the older calls, with their depth buffer, viewport and blending
	t.frame(0, [&]
	{
		SRenderPassDesc desc = passOf(passTarget(array, 2, 3, 10));
		pass(desc);
		core::array<core::rect<s32> > scissor;
		scissor.push_back(core::rect<s32>(0, 0, 1, 1));
		t.On->setScissorRects(scissor);
		t.On->setRenderTargetSlice(array, 2, true, SColor(255, 77, 77, 77));
		t.rect(plain, 99, 0, 1);
		pass(desc);
		t.On->setRenderTarget(t.Target, true, true, SColor(100, 50, 50, 50));
		SMaterial deep = plain;
		deep.ZBuffer = ECFN_GREATER;
		deep.ZWriteEnable = true;
		t.rect(deep, 200, -1, 0, .8f);
		t.rect(deep, 90, -1, 1, .5f);
	});
	t.expect(passTexel(array, 4, 0, 2, 3), 77, "pass, after it: setRenderTargetSlice() clears");
	t.expect(passTexel(array, 4, 0, 2, 12, 12), 99, "pass, after it: and draws, over the whole slice");
	t.expect(t.P.at(5, 30), 200, "pass, after it: a target with its depth buffer again");
	t.expect(t.P.at(26, 30), 90, "pass, after it: over all of it");
	core::array<IRenderTarget> targets;
	targets.push_back(IRenderTarget(other));
	targets.push_back(IRenderTarget(second));
	t.frame(0, [&]
	{
		pass(passOf(passTarget(other, 0, 0, 10)));
		core::array<bool> clear;
		clear.push_back(true);
		t.On->setRenderTarget(targets, clear, true, SColor(100, 100, 100, 100));
		t.rect(flat(mat.Two), 55, -1, 0);
	});
	t.expect(passTexel(other, 1, 0, 0, 2), 55, "pass, after it: setRenderTarget() with several targets");
	t.expect(passTexel(other, 1, 0, 0, 12), 100, "pass, after it: cleared");

	// ---- a texture gone while it is the target
	t.frame(0, [&]
	{
		ITexture* shortLived = t.D->addRenderTargetTexture(size, "passShort", ECF_A8R8G8B8);
		pass(passOf(passTarget(shortLived, 0, 0, 10)));
		t.D->removeTexture(shortLived);
		t.rect(plain, 60, -1, 0);
		t.rect(flat(mat.Flat), 70, 0, 1);
		back();
		t.rect(plain, 80, -1, 0);
	});
	t.expect(t.P.at(5, 5), 80, "pass: a target dropped while bound");
}

static void passDepth(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	static ITexture *depth, *color, *chain, *stencil;
	if (!t.Control)
	{
		depth = t.D->addRenderTargetTexture(size, "passDepth", ECF_D32, 1, 0, 3, ETT_2D_ARRAY);
		color = t.D->addRenderTargetTexture(size, "passDepthColor", ECF_A8R8G8B8, 1, 0, 3, ETT_2D_ARRAY);
		chain = t.D->addRenderTargetTexture(size, "passDepthChain", ECF_D32, 1, 0, 1, ETT_2D, 3);
		stencil = t.D->addRenderTargetTexture(size, "passStencil", ECF_D24S8);
	}
	check(depth && color && chain && stencil, "pass, depth: textures");
	if (!depth || !color || !chain || !stencil)
		return;
	SMaterial deep = flat(mat.Flat);
	deep.ZBuffer = ECFN_GREATER;
	deep.ZWriteEnable = true;
	SMaterial noColor = deep;
	noColor.MaterialType = (E_MATERIAL_TYPE)mat.NoColor;
	auto depthOnly = [&](ITexture* texture, u32 mip, u32 slice)
	{
		SRenderPassDesc desc;
		desc.DepthStencil = passTarget(texture, mip, slice);
		desc.ClearDepth = true;
		return desc;
	};
	t.frame(0, [&]
	{
		for (u32 slice = 0; slice < 3; ++slice)
		{
			check(t.On->setRenderPass(depthOnly(depth, 0, slice)), "pass, depth: without a color target");
			t.rect(noColor, 0, -1, 0, .2f + .3f * slice);
		}
		// Color slice 0 against depth slice 1.
		SRenderPassDesc desc = passOf(passTarget(color, 0, 0, 10));
		desc.DepthStencil = passTarget(depth, 0, 1);
		check(t.On->setRenderPass(desc), "pass, depth: another slice than the color");
		t.rect(deep, 100, -1, 1, .4f);
		desc.Color[0] = passTarget(color, 0, 1, 10);
		desc.DepthStencil.FirstSlice = 0;
		t.On->setRenderPass(desc);
		t.rect(deep, 100, -1, 1, .4f);
		// Without one nothing is tested.
		t.On->setRenderPass(passOf(passTarget(color, 0, 2, 10)));
		t.rect(deep, 100, -1, 1, .1f);
		t.rect(deep, 120, 0, 1, .05f);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		SMaterial show = flat(mat.ShowArray);
		show.setTexture(0, depth);
		t.rect(show, 16);
	});
	t.expect(passTexel(color, 1, 0, 0, 2), 10, "pass, depth: hidden behind slice 1");
	t.expect(passTexel(color, 1, 0, 0, 12), 100, "pass, depth: seen beside it");
	t.expect(passTexel(color, 1, 0, 1, 2), 100, "pass, depth: in front of slice 0");
	t.expect(passTexel(color, 1, 0, 2, 2), 100, "pass, depth: none given, none tested");
	t.expect(passTexel(color, 1, 0, 2, 12), 120, "pass, depth: nor written");
	t.expect(t.P.at(3, 3), 128, "pass, depth: slice 1 sampled, where it was the nearer one");
	t.expect(t.P.at(12, 3), 102, "pass, depth: and where the second pass wrote it");

	t.frame(0, [&]
	{
		for (u32 mip = 0; mip < 3; ++mip)
		{
			t.On->setRenderPass(depthOnly(chain, mip, 0));
			t.rect(noColor, 0, -1, 0, .2f + .2f * mip);
		}
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		SMaterial show = flat(mat.Show2D);
		show.setTexture(0, chain);
		for (u32 mip = 0; mip < 3; ++mip)
			t.rect(show, mip, -1 + mip * .5f, -.5f + mip * .5f);
	});
	t.expect(t.P.at(2, 2), 51, "pass, depth: mip 0 of a chain");
	SStatePixels first = t.P;
	t.frame(0, [&]
	{
		SMaterial show = flat(mat.Show2D);
		show.setTexture(0, chain);
		t.rect(show, 1);
	});
	t.expect(t.P.at(1, 1), 102, "pass, depth: mip 1");
	t.expect(t.P.at(5, 1), 0, "pass, depth: its other half is cleared");

	// ---- the planes are cleared one by one
	SMaterial mark = flat(mat.Flat);
	mark.Stencil.Enable = true;
	mark.Stencil.Ref = 3;
	mark.Stencil.Front.PassOp = mark.Stencil.Back.PassOp = ESO_REPLACE;
	mark.ZBuffer = ECFN_ALWAYS;
	mark.ZWriteEnable = true;
	SMaterial marked = deep;
	marked.Stencil.Enable = true;
	marked.Stencil.Ref = 3;
	marked.Stencil.Front.Func = marked.Stencil.Back.Func = ECFN_EQUAL;
	for (u32 plane = 0; plane < 2; ++plane)
	{
		t.frame(0, [&]
		{
			SRenderPassDesc desc = passOf(passTarget(color, 0, 0, 10));
			desc.DepthStencil = passTarget(stencil);
			desc.ClearDepth = desc.ClearStencil = true;
			check(t.On->setRenderPass(desc), "pass, depth: with a stencil plane");
			t.rect(mark, 0, -1, 0, .9f);
			desc.ClearDepth = plane == 0;
			desc.ClearStencil = plane == 1;
			t.On->setRenderPass(desc);
			t.rect(marked, 100, -1, 1, .5f);
			t.rect(deep, 150, 0, 1, .5f);
		});
		t.expect(passTexel(color, 1, 0, 0, 2), plane ? 10 : 100, plane ? "pass, depth: the stencil cleared alone" : "pass, depth: cleared alone, the stencil is still there");
		t.expect(passTexel(color, 1, 0, 0, 12), 150, "pass, depth: beside it");
	}
}

static void passLayered(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	if (!t.D->queryFeature(EVDF_LAYERED_RENDERING))
	{
		printf("not run: layered rendering, the device has none\n");
		return;
	}
	static ITexture *cube, *depth, *volume;
	if (!t.Control)
	{
		cube = t.D->addRenderTargetTexture(size, "layerCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE);
		depth = t.D->addRenderTargetTexture(size, "layerDepth", ECF_D32, 1, 0, 8, ETT_2D_ARRAY);
		volume = t.D->addRenderTargetTexture(size, "layerVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D);
	}
	SMaterial layers = flat(mat.Layers);
	t.frame(0, [&]
	{
		SRenderPassDesc desc = passOf(passTarget(cube, 0, 0, 10));
		desc.Color[0].SliceCount = 0;
		check(t.On->setRenderPass(desc), "layered: a whole cube");
		t.rect(layers, 0, -1, 0);
	});
	for (u32 face = 0; face < 6; ++face)
	{
		t.expect(passTexel(cube, 1, 0, face, 2), 30 + 30 * face, "layered: a face drawn by the geometry shader");
		t.expect(passTexel(cube, 1, 0, face, 12), 10, "layered: every face cleared");
	}
	// setRenderTarget() binds every layer as well.
	t.frame(0, [&]
	{
		t.On->setRenderTarget(cube, true, true, SColor(255, 20, 20, 20));
		t.rect(layers, 0, 0, 1);
	});
	t.expect(passTexel(cube, 1, 0, 5, 12), 180, "layered: by setRenderTarget() too");
	t.expect(passTexel(cube, 1, 0, 5, 2), 20, "layered: which clears all of them");
	// Depth per layer, some of the slices alone.
	t.frame(0, [&]
	{
		SMaterial deep = flat(mat.NoColor);
		deep.ZBuffer = ECFN_GREATER;
		deep.ZWriteEnable = true;
		for (u32 slice = 0; slice < 8; ++slice)
		{
			SRenderPassDesc clear;
			clear.DepthStencil = passTarget(depth, 0, slice);
			clear.ClearDepth = true;
			t.On->setRenderPass(clear);
			if (slice == 3)
				t.rect(deep, 0, -1, 1, .9f);
		}
		SRenderPassDesc desc = passOf(passTarget(cube, 0, 2, 10));
		desc.Color[0].SliceCount = 3;
		desc.DepthStencil = passTarget(depth, 0, 2);
		desc.DepthStencil.SliceCount = 3;
		check(t.On->setRenderPass(desc), "layered: three slices with their depth");
		SMaterial tested = layers;
		tested.ZBuffer = ECFN_GREATER;
		tested.ZWriteEnable = true;
		t.rect(tested, 0);
	});
	const long want[6] = { 20, 20, 30, 10, 90, 20 };
	for (u32 face = 0; face < 6; ++face)
		t.expect(passTexel(cube, 1, 0, face, 2), want[face], "layered: from the first slice of the pass on, hidden by its own depth");
	t.frame(0, [&]
	{
		SRenderPassDesc desc = passOf(passTarget(volume, 0, 0, 10));
		desc.Color[0].SliceCount = 0;
		t.On->setRenderPass(desc);
		t.rect(layers, 0);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		SMaterial show = flat(mat.ShowVolume);
		show.setTexture(0, volume);
		t.rect(show, 4 * 16, -1, 0);
	});
	t.expect(t.P.at(3, 3), 150, "layered: slices of a volume");

	if (mat.VertexLayer < 0)
	{
		printf("not run: the layer from a vertex shader, the device has no such option\n");
		return;
	}
	t.frame(0, [&]
	{
		SRenderPassDesc desc = passOf(passTarget(cube, 0, 0, 10));
		desc.Color[0].SliceCount = 0;
		t.On->setRenderPass(desc);
		t.rect(flat(mat.VertexLayer), 150);
		t.rect(flat(mat.VertexLayer), 50, -1, 0);
	});
	t.expect(passTexel(cube, 1, 0, 3, 2), 150, "layered: the layer from the vertex shader");
	t.expect(passTexel(cube, 1, 0, 1, 2), 50, "layered: and another");
	t.expect(passTexel(cube, 1, 0, 0, 2), 10, "layered: and none to the first");
}

static void passNoTarget(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	if (mat.Count < 0)
	{
		printf("not run: a pass without a target, the device has no pixel-stage UAVs\n");
		return;
	}
	typedef scene::ComputeBuffer<u32> Buffer;
	// With four samples the pixels on the diagonal, which has 22 of them, run once for each triangle.
	const struct { u32 Samples; long Pixels, Covered; } cases[] = { { 1, 256, 256 }, { 4, 288 + 22, 1056 }, { 1, 256, 256 } };
	for (const auto& c : cases)
	{
		Buffer* buffer = new Buffer();
		buffer->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
		buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
		buffer->set_used(4);
		for (u32 i = 0; i < 4; ++i)
			buffer->SetElement(i, 0);
		t.frame(40, [&]
		{
			SRenderPassDesc desc;
			desc.Size.set(64, 32);
			desc.SampleCount = c.Samples;
			check(t.On->setRenderPass(desc), "no target: set");
			check(t.On->bindPixelShaderBuffer(1, buffer), "no target: a buffer for the pixel shader");
			check(t.On->getCurrentRenderTargetSize() == desc.Size, "no target: the size asked for");
			// 8.25 columns of 64: a fourth of the last pixel, which holds one sample of four.
			t.rect(flat(mat.Count), 0, -1, -1 + 8.25f / 32);
			t.On->unbindPixelShaderResources();
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			t.rect(flat(mat.Flat), 90, -1, 0);
		});
		buffer->downloadFromGPU();
		t.expect(buffer->getElement(1), c.Pixels, "no target: pixels the shader ran for");
		t.expect(buffer->getElement(0), c.Covered, "no target: samples covered");
		t.expect(t.P.at(5, 5), 90, "no target: a target again");
		t.expect(t.P.at(26, 5), 40, "no target: which kept what it had");
		buffer->drop();
	}
}

static void passRefusals(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(32, 32);
	ITexture* array = t.D->addRenderTargetTexture(size, "refuseArray", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 2);
	ITexture* small = t.D->addRenderTargetTexture(core::dimension2d<u32>(16, 16), "refuseSmall", ECF_A8R8G8B8);
	ITexture* depth = t.D->addRenderTargetTexture(size, "refuseDepth", ECF_D32);
	ITexture* upload = t.D->addTexture(size, "refuseUpload", ECF_A8R8G8B8);
	std::vector<SRenderPassDesc> wrong;
	auto with = [&](const std::function<void(SRenderPassDesc&)>& change)
	{
		SRenderPassDesc desc = passOf(passTarget(array, 0, 0, 200));
		change(desc);
		wrong.push_back(desc);
	};
	with([&](SRenderPassDesc& d) { d.Color[0].Texture = 0; });
	with([&](SRenderPassDesc& d) { d.Color[0].Texture = upload; });
	with([&](SRenderPassDesc& d) { d.Color[0].Texture = depth; });
	with([&](SRenderPassDesc& d) { d.DepthStencil.Texture = small; });
	with([&](SRenderPassDesc& d) { d.Color[0].MipLevel = 2; });
	with([&](SRenderPassDesc& d) { d.Color[0].FirstSlice = 4; });
	with([&](SRenderPassDesc& d) { d.Color[0].FirstSlice = 2; d.Color[0].SliceCount = 3; });
	with([&](SRenderPassDesc& d) { d.Color.push_back(passTarget(small)); });
	with([&](SRenderPassDesc& d) { d.Color.push_back(passTarget(array)); });
	with([&](SRenderPassDesc& d) { d.Color.push_back(passTarget(array, 0, 1)); d.Color[1].SliceCount = 2; });
	with([&](SRenderPassDesc& d) { d.Color[0].SliceCount = 2; d.DepthStencil.Texture = depth; });
	with([&](SRenderPassDesc& d) { for (u32 i = 0; i < 8; ++i) d.Color.push_back(passTarget(array, 0, 1)); });
	with([&](SRenderPassDesc& d) { d.ViewMask = 3; });
	with([&](SRenderPassDesc& d) { d.ShadingRateImage = small; });
	with([&](SRenderPassDesc& d) { d.Color.clear(); });
	with([&](SRenderPassDesc& d) { d.Color.clear(); d.Size = size; d.SampleCount = 3; });
	printf("The refusals below log an error each.\n");
	t.frame(30, [&]
	{
		for (size_t i = 0; i < wrong.size(); ++i)
			check(!t.On->setRenderPass(wrong[i]), "refused", (long)i);
		t.rect(flat(mat.Flat), 90, -1, 0);
	});
	t.expect(t.P.at(5, 5), 90, "refused: the targets from before stay");
	t.expect(t.P.at(26, 5), 30, "refused: and what they hold");
	check(passTexel(array, 2, 0, 0, 5) == 0, "refused: nothing was cleared");
	check(!t.D->setRenderPass(passOf(passTarget(array))), "refused outside a scene");
}

static void renderPassChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.Stencilbuffer = true;
	params.DriverMultithreaded = multithreaded;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, multithreaded ? "device, multithreaded" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	check(d->queryFeature(video::EVDF_RENDER_PASS), "a feature every driver here has");

	auto material = [&](const char* source, bool geometry = false)
	{
		const s32 id = gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			geometry ? source : (const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP,
			geometry ? 18 : 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		check(id >= 0, "shader");
		return id;
	};
	SPassMaterials mat;
	mat.Flat = material(kState);
	mat.NoColor = material(kPassNoColor);
	mat.Two = material(kPassTwo);
	mat.Targets = material(kPassTargets);
	mat.Show2D = material(kPassShow2D);
	mat.ShowArray = material(kPassShowArray);
	mat.ShowVolume = material(kPassShowVolume);
	mat.Layers = d->queryFeature(video::EVDF_LAYERED_RENDERING) ? material(kPassLayers, true) : -1;
	mat.VertexLayer = d->queryFeature(video::EVDF_LAYER_FROM_VERTEX_SHADER) ? material(kPassVertexLayer) : -1;
	mat.Count = d->queryFeature(video::EVDF_PIXEL_SHADER_UAV) ? material(kPassCount) : -1;

	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "passTarget", video::ECF_A8R8G8B8);
	auto all = [&]
	{
		passParts(test, mat);
		passDepth(test, mat);
		passLayered(test, mat);
		passNoTarget(test, mat);
	};
	all();
	passRefusals(test, mat);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		all();
		ctx->drop();
	}

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
