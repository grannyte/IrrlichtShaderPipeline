// setRenderPass(): a mip, slice, face or depth slice as the target, the clears and masks per target, layered passes and
// passes without a target. createTextureView(): each kind, as a texture and as a target. Everything but the refusals runs on the driver and again in a deferred context. The D3D11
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
static const char* kPassIntegers = VS_FLAT
	"struct Out { int4 a : SV_Target0; float4 b : SV_Target1; uint4 c : SV_Target2; };\n"
	"Out psMain(VSOut i) { Out o; int v = (int)(i.col.r * 255.0 + 0.5); o.a = int4(v, -v, v * 100, 3); o.b = i.col; o.c = (uint4)v * 1000; return o; }\n";
// Sample v of a texel, all of them averaged for v 15. PASS_TYPED: what the texture holds, and what the count is.
#define PASS_SAMPLES(type, scale) VS_FLAT \
	"Texture2DMS<" type "> tex : register(t0);\n" \
	"float4 psMain(VSOut i) : SV_Target { uint v = (uint)(i.col.r * 255.0 + 0.5), w, h, n; tex.GetDimensions(w, h, n);\n" \
	"	if (v < 15) return ((float)tex.Load(int2(i.pos.xy), v).x * " scale ").xxxx;\n" \
	"	float sum = 0; for (uint s = 0; s < n; ++s) sum += (float)tex.Load(int2(i.pos.xy), s).x; return (sum / max(n, 1) * " scale ").xxxx; }\n"
static const char* kPassSamples = PASS_SAMPLES("float4", "1.0");
static const char* kPassSamplesUint = PASS_SAMPLES("uint", "(1.0 / 255.0)");
static const char* kPassPerSample = VS_FLAT
	"float4 psMain(VSOut i, uint s : SV_SampleIndex) : SV_Target { return i.col * (s + 1); }\n";
static const char* kPassAverage =
	"Texture2DMS<float4> from : register(t0);\n"
	"RWTexture2D<float4> target : register(u0);\n"
	"[numthreads(16, 16, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ target[id.xy] = (from.Load(id.xy, 0) + from.Load(id.xy, 1) + from.Load(id.xy, 2) + from.Load(id.xy, 3)) * 0.25; }\n";
static const char* kPassNoColor = VS_FLAT
	"void psMain(VSOut i) { }\n";
static const char* kPassCount = VS_FLAT
	"RWStructuredBuffer<uint> count : register(u1);\n"
	"void psMain(VSOut i, uint covered : SV_Coverage) { InterlockedAdd(count[0], countbits(covered)); InterlockedAdd(count[1], 1); }\n";

// A mip from the one above it.
static const char* kPassHalf = VS_FLAT
	"Texture2D above : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { int2 p = int2(i.pos.xy) * 2; return (above.Load(int3(p, 0)) + above.Load(int3(p + int2(1, 0), 0)) +\n"
	"	above.Load(int3(p + int2(0, 1), 0)) + above.Load(int3(p + 1, 0))) * 0.25; }\n";
static const char* kPassHalfDepth = VS_FLAT
	"Texture2D<float> above : register(t0);\n"
	"float psMain(VSOut i) : SV_Depth { int2 p = int2(i.pos.xy) * 2; return min(min(above.Load(int3(p, 0)), above.Load(int3(p + int2(1, 0), 0))),\n"
	"	min(above.Load(int3(p + int2(0, 1), 0)), above.Load(int3(p + 1, 0)))); }\n";
// How far a surface is in front of what it is tested against. The color: 16 * slice + mip.
#define PASS_SOFT(type, at) VS_FLAT \
	type "<float> depth : register(t0);\n" \
	"float4 psMain(VSOut i) : SV_Target { uint v = (uint)(i.col.r * 255.0 + 0.5); return (i.pos.z - depth.Load(" at ")).rrrr; }\n"
static const char* kPassSoft = PASS_SOFT("Texture2D", "int3((uint2)i.pos.xy >> (v & 15), v & 15)");
static const char* kPassSoftArray = PASS_SOFT("Texture2DArray", "int4((uint2)i.pos.xy >> (v & 15), v >> 4, v & 15)");
// One texel of each face: the color says which.
static const char* kPassShowCube = VS_FLAT
	"TextureCube tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target { static const float3 to[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0), float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };\n"
	"	return tex.SampleLevel(smp, to[(uint)(i.col.r * 255.0 + 0.5)], 0).rrrr; }\n";
static const char* kPassFillVolume =
	"RWTexture3D<float4> target : register(u0);\n"
	"[numthreads(4, 4, 4)] void main(uint3 id : SV_DispatchThreadID) { target[id] = (40.0 * (id.z + 1) / 255.0).xxxx; }\n";
static const char* kPassHalfVolume =
	"Texture3D<float4> above : register(t0);\n"
	"RWTexture3D<float4> target : register(u0);\n"
	"[numthreads(1, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ target[id] = (above.Load(int4(id * 2, 0)) + above.Load(int4(id * 2 + 1, 0))) * 0.5; }\n";

struct SPassMaterials
{
	s32 Flat, NoColor, Two, Targets, Show2D, ShowArray, ShowVolume, Layers, VertexLayer, Count, Half, HalfDepth, ShowCube, FillVolume, HalfVolume,
		Soft, SoftArray, Integers, Samples, SamplesUint, PerSample, Average;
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
	static ITexture *array, *cube, *volume, *other, *second, *ints, *uints;
	if (!t.Control)
	{
		array = t.D->addRenderTargetTexture(size, "passArray", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 4);
		cube = t.D->addRenderTargetTexture(size, "passCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE);
		volume = t.D->addRenderTargetTexture(size, "passVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D, 3);
		other = t.D->addRenderTargetTexture(size, "passOther", ECF_A8R8G8B8);
		second = t.D->addRenderTargetTexture(size, "passSecond", ECF_A8R8G8B8);
		ints = t.D->addRenderTargetTexture(size, "passInts", ECF_R16G16B16A16_SINT);
		uints = t.D->addRenderTargetTexture(size, "passUints", ECF_R32_UINT);
	}
	check(array && cube && volume && other && second && ints && uints, "pass: textures");
	if (!array || !cube || !volume || !other || !second || !ints || !uints)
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

	// ---- integers beside a color: cleared to numbers, never blended
	t.frame(0, [&]
	{
		SRenderPassDesc desc;
		desc.Color.push_back(passTarget(ints, 0, 0, 0));
		desc.Color.push_back(passTarget(other, 0, 0, 100));
		desc.Color.push_back(passTarget(uints, 0, 0, 0));
		desc.Color[0].ClearColor = SColorf(-5.f, 300.f, 7.f, -9.f);
		desc.Color[2].ClearColor = SColorf(70000.f, 0.f, 0.f, 0.f);
		pass(desc);
		SMaterial m = flat(mat.Integers);
		m.setTargetBlend(0, EBO_ADD, pack_textureBlendFunc(EBF_ONE, EBF_ONE));
		t.rect(m, 40, -1, 0);
		t.rect(m, 40, -1, 0);
		desc.Color[0].Clear = desc.Color[1].Clear = desc.Color[2].Clear = false;
		desc.Color[0].ColorMask = ECP_GREEN;
		pass(desc);
		t.rect(m, 30, .5f, 1);
	});
	const s16* numbers = static_cast<const s16*>(ints->lock(ETLM_READ_ONLY));
	const s16 want[3][4] = { { 40, -40, 4000, 3 }, { -5, 300, 7, -9 }, { -5, -30, 7, -9 } };
	for (u32 i = 0; numbers && i < 3; ++i)
		for (u32 channel = 0; channel < 4; ++channel)
			t.expect(numbers[(i * 6 + 2) * 4 + channel], want[i][channel], "pass, integers: drawn, cleared, and masked");
	check(numbers != 0, "pass, integers: read back");
	ints->unlock();
	const u32* single = static_cast<const u32*>(uints->lock(ETLM_READ_ONLY));
	t.expect(single ? single[2] : -1, 40000, "pass, integers: unsigned, drawn");
	t.expect(single ? single[9] : -1, 70000, "pass, integers: unsigned, cleared");
	uints->unlock();
	t.expect(passTexel(other, 1, 0, 0, 2), 180, "pass, integers: the color beside them is blended");
	t.expect(passTexel(other, 1, 0, 0, 9), 100, "pass, integers: and cleared");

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
	for (u32 order = 0; order < 2; ++order)
	{
		targets[order].RenderTexture = array; // four slices
		targets[1 - order].RenderTexture = other;
		t.frame(0, [&]
		{
			core::array<bool> clear;
			clear.push_back(true);
			t.On->setRenderTarget(targets, clear, true, SColor(100, 80, 80, 80));
			t.rect(flat(mat.Two), 65 + order, -1, 0);
		});
		t.expect(passTexel(array, 4, 0, 0, 2), 65 + order, "pass, after it: a target of several slices beside one of a single slice");
		t.expect(passTexel(other, 1, 0, 0, 2), 65 + order, "pass, after it: and the single one");
		t.expect(passTexel(array, 4, 0, 0, 12), 80, "pass, after it: the first slice cleared");
		t.expect(passTexel(other, 1, 0, 0, 12), 80, "pass, after it: and the single one");
	}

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

static void passReadOnly(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(32, 32);
	static ITexture *depth, *stencil, *array;
	if (!t.Control)
	{
		depth = t.D->addRenderTargetTexture(size, "passReadDepth", ECF_D32, 1, 0, 1, ETT_2D, 2);
		stencil = t.D->addRenderTargetTexture(size, "passReadStencil", ECF_D24S8);
		array = t.D->addRenderTargetTexture(size, "passReadArray", ECF_D32, 1, 0, 2, ETT_2D_ARRAY);
	}
	check(depth && stencil && array, "pass, read only: textures");
	if (!depth || !stencil || !array)
		return;
	const long back = 10;
	SMaterial write = flat(mat.NoColor);
	write.ZBuffer = ECFN_ALWAYS;
	write.ZWriteEnable = true;
	SMaterial deep = flat(mat.Flat);
	deep.ZBuffer = ECFN_GREATER;
	deep.ZWriteEnable = true;
	SMaterial test = deep;
	test.ZWriteEnable = false;
	SMaterial mark = test;
	mark.ZBuffer = ECFN_ALWAYS;
	mark.Stencil.Enable = true;
	mark.Stencil.Ref = 3;
	mark.Stencil.Front.PassOp = mark.Stencil.Back.PassOp = ESO_REPLACE;
	SMaterial marked = test;
	marked.Stencil.Enable = true;
	marked.Stencil.Ref = 3;
	marked.Stencil.Front.Func = marked.Stencil.Back.Func = ECFN_EQUAL;
	auto soft = [&](s32 type, ITexture* texture)
	{
		SMaterial m = test;
		m.MaterialType = (E_MATERIAL_TYPE)type;
		m.setTexture(0, texture);
		return m;
	};
	// .2 in the left half, .6 in the right one.
	auto scene = [&](ITexture* texture, u32 mip = 0, u32 slice = 0, f32 more = 0)
	{
		SRenderPassDesc desc;
		desc.DepthStencil = passTarget(texture, mip, slice);
		desc.ClearDepth = desc.ClearStencil = true;
		t.On->setRenderPass(desc);
		t.rect(write, 0, -1, 0, .2f + more);
		t.rect(write, 0, 0, 1, .6f + more);
	};
	auto onto = [&](ITexture* texture, bool readDepth, bool readStencil, long clear = -1)
	{
		SRenderPassDesc desc = passOf(passTarget(t.Target, 0, 0, clear));
		desc.DepthStencil.Texture = texture;
		desc.ReadOnlyDepth = readDepth;
		desc.ReadOnlyStencil = readStencil;
		check(t.On->setRenderPass(desc), "pass, read only: bound");
	};

	for (u32 kind = 0; kind < 2; ++kind)
	{
		ITexture* const texture = kind ? stencil : depth;
		t.frame(0, [&]
		{
			scene(texture);
			onto(texture, true, false, back);
			t.rect(soft(mat.Soft, texture), 0, -1, 1, .4f);
			t.rect(deep, 200, -1, 1, .9f); // would write
			t.On->clearZBuffer();
			t.rect(soft(mat.Soft, texture), 0, .5f, 1, .8f);
		});
		t.expect(t.P.at(5, 5), 51, "pass, read only: the depth it is tested against, sampled");
		t.expect(t.P.at(18, 5), back, "pass, read only: hidden");
		t.expect(t.P.at(29, 5), 51, "pass, read only: and once more, after what was left out");
	}

	// Written, read, written again.
	t.frame(0, [&]
	{
		scene(depth);
		onto(depth, true, false, back);
		t.rect(soft(mat.Soft, depth), 0, -1, 0, .3f);
		onto(depth, false, false);
		t.rect(deep, 100, 0, 1, .7f);
		t.rect(soft(mat.Soft, depth), 0, -1, -.5f, .4f); // written meanwhile, so it reads zero
		onto(depth, true, true);
		t.rect(soft(mat.Soft, depth), 0, .5f, 1, .9f);
	});
	t.expect(t.P.at(12, 5), 26, "pass, read only: before it is written again");
	t.expect(t.P.at(2, 5), 102, "pass, read only: zero while it is written");
	t.expect(t.P.at(18, 5), 100, "pass, read only: written again");
	t.expect(t.P.at(29, 5), 51, "pass, read only: and read again");

	// ---- the stencil plane, marked while the depth is read and the other way round
	t.frame(0, [&]
	{
		scene(stencil);
		onto(stencil, true, false, back);
		SMaterial both = soft(mat.Soft, stencil);
		both.Stencil = mark.Stencil;
		t.rect(both, 0, -1, -.5f, .4f);
		onto(stencil, true, true);
		t.rect(marked, 100, -1, 0, .3f);
		both.Stencil = marked.Stencil;
		t.rect(both, 0, -1, -.75f, .4f);
		t.rect(mark, 200, 0, 1, .9f); // would write
	});
	t.expect(t.P.at(1, 5), 51, "pass, read only: depth and stencil, both read");
	t.expect(t.P.at(6, 5), 100, "pass, read only: the stencil written while the depth is sampled");
	t.expect(t.P.at(12, 5), back, "pass, read only: beside it");
	t.expect(t.P.at(20, 5), back, "pass, read only: a draw that writes the stencil is left out");
	t.frame(0, [&]
	{
		scene(stencil);
		onto(stencil, false, true, back);
		t.rect(mark, 200, -1, 0, .9f); // would write
		t.rect(deep, 100, -1, 0, .4f);
		t.On->clearZBuffer(); // the depth alone
		t.rect(deep, 120, 0, 1, .1f);
		t.rect(soft(mat.Soft, stencil), 0, .5f, 1, .5f);
	});
	t.expect(t.P.at(5, 5), 100, "pass, read only: the stencil alone, the depth is written");
	t.expect(t.P.at(18, 5), 120, "pass, read only: the stencil alone, the depth is cleared");
	t.expect(t.P.at(29, 5), 128, "pass, read only: the stencil alone, the depth reads zero");

	// ---- other mips and slices of the texture, through one view with the one that is tested
	t.frame(0, [&]
	{
		scene(depth, 1, 0, .1f);
		scene(depth);
		onto(depth, true, false, back);
		t.rect(soft(mat.Soft, depth), 0, -1, -.5f, .4f);
		t.rect(soft(mat.Soft, depth), 1, -.5f, 0, .4f);
		scene(array, 0, 1, .1f);
		scene(array);
		onto(array, true, false);
		t.rect(soft(mat.SoftArray, array), 0, 0, .5f, .8f);
		t.rect(soft(mat.SoftArray, array), 16, .5f, 1, .8f);
	});
	t.expect(t.P.at(2, 5), 51, "pass, read only: the mip that is tested");
	t.expect(t.P.at(12, 5), 26, "pass, read only: the mip below");
	t.expect(t.P.at(18, 5), 51, "pass, read only: the slice that is tested");
	t.expect(t.P.at(29, 5), 26, "pass, read only: the slice behind");

	// Sampled as ever afterwards.
	t.frame(0, [&]
	{
		SMaterial show = flat(mat.Show2D);
		show.setTexture(0, stencil);
		t.rect(show, 0, -1, 0);
		show.setTexture(0, depth);
		t.rect(show, 0, 0, 1);
	});
	t.expect(t.P.at(5, 5), 0, "pass, read only: sampled afterwards, cleared");
	t.expect(t.P.at(20, 5), 153, "pass, read only: sampled afterwards");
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
		t.expectTrue(buffer->getElement(1) == c.Pixels, "no target: pixels the shader ran for", buffer->getElement(1), c.Pixels);
		t.expectTrue(buffer->getElement(0) == c.Covered, "no target: samples covered", buffer->getElement(0), c.Covered);
		t.expect(t.P.at(5, 5), 90, "no target: a target again");
		t.expect(t.P.at(26, 5), 40, "no target: which kept what it had");
		buffer->drop();
	}
}

static video::STextureViewDesc viewOf(video::E_TEXTURE_TYPE type, u32 mip = 0, u32 mips = 0, u32 slice = 0, u32 slices = 0)
{
	video::STextureViewDesc desc;
	desc.Type = type;
	desc.FirstMip = mip;
	desc.MipCount = mips;
	desc.FirstSlice = slice;
	desc.SliceCount = slices;
	return desc;
}

static void passViews(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	static ITexture *array, *depth, *cubes, *volume, *written, *bc1, *plain, *stored, *upload;
	if (!t.Control)
	{
		array = t.D->addRenderTargetTexture(size, "viewArray", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 4);
		depth = t.D->addRenderTargetTexture(size, "viewDepth", ECF_D32, 1, 0, 1, ETT_2D, 3);
		cubes = t.D->addRenderTargetTexture(size, "viewCubes", ECF_A8R8G8B8, 1, 0, 12, ETT_CUBE_ARRAY);
		volume = t.D->addRenderTargetTexture(size, "viewVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D, 3);
		plain = t.D->addRenderTargetTexture(size, "viewPlain", ECF_A8R8G8B8);
		stored = t.D->addRenderTargetTexture(size, "viewStored", ECF_A8R8G8B8_SRGB);
		upload = t.D->addTexture(core::dimension2d<u32>(32, 32), "viewUpload", ECF_A8R8G8B8);
		if (u32* p = upload ? static_cast<u32*>(upload->lock(ETLM_WRITE_ONLY)) : 0)
			for (u32 i = 0; i < upload->getPitch() / 4 * 32; ++i)
				p[i] = 0xff7c1fff; // red 124, green 31
		if (upload)
			upload->unlock();
		written = t.D->addUAVTexture3D(core::vector3d<u32>(4, 4, 4), "viewWritten", ECF_A8R8G8B8, 3);
		u32 dds[32 + 8] = { 0x20534444, 124, 0x81007, 8, 8, 32 }; // 8x8, four BC1 blocks
		dds[19] = 32; // size and flags of the pixel format
		dds[20] = 4;
		dds[21] = 0x31545844; // "DXT1"
		dds[27] = 0x1000;
		for (u32 i = 0; i < 4; ++i)
			dds[32 + i * 2] = 0x84108410; // both ends of the block: green 130, red and blue 132
		io::IReadFile* file = t.Device->getFileSystem()->createMemoryReadFile(dds, sizeof(dds), "viewBC1.dds");
		bc1 = t.D->getTexture(file);
		file->drop();
	}
	check(array && depth && cubes && volume && written && bc1 && plain && stored && upload, "view: textures");
	if (!array || !depth || !cubes || !volume || !written || !bc1 || !plain || !stored || !upload)
		return;
	std::vector<ITexture*> views;
	auto view = [&](ITexture* texture, const STextureViewDesc& desc)
	{
		views.push_back(t.On->createTextureView(texture, desc));
		check(views.back() != 0, "view: created");
		return views.back();
	};
	auto show = [&](s32 type, ITexture* texture, u32 what, f32 x0 = -1, f32 x1 = 1)
	{
		SMaterial m = flat(type);
		m.setTexture(0, texture);
		t.rect(m, what, x0, x1);
	};
	auto back = [&] { t.On->setRenderTarget(t.Target, false, false, SColor(0)); };

	// ---- a bloom chain in one slice: each mip from the one above it, all in one scene and twice
	ITexture* mips[4];
	for (u32 mip = 0; mip < 4; ++mip)
		mips[mip] = view(array, viewOf(ETT_2D, mip, 1, 1));
	check(mips[1]->getSize() == core::dimension2d<u32>(8, 8) && !mips[1]->hasMipMaps() && mips[1]->getTextureType() == ETT_2D, "view: size and type of a mip");
	for (u32 round = 0; round < 2; ++round)
	{
		t.frame(0, [&]
		{
			for (u32 slice = 0; slice < 4; ++slice)
				for (u32 mip = 0; mip < 4; ++mip)
					t.On->setRenderPass(passOf(passTarget(array, mip, slice, 10 + slice * 20 + mip)));
			t.On->setRenderPass(passOf(passTarget(array, 0, 1, 40)));
			t.rect(flat(mat.Flat), 200, -1, .125f); // 9 of 16 columns
			for (u32 mip = 1; mip < 4; ++mip)
			{
				check(t.On->setRenderPass(passOf(passTarget(array, mip, 1))), "view: a mip as the target");
				show(mat.Half, mips[mip - 1], 0);
			}
			back();
			show(mat.ShowArray, array, 16 + 3, -1, 0);
			show(mat.Show2D, mips[2], 0, 0, 1);
		});
		const u32 want[4][3] = { { 200, 200, 40 }, { 200, 120, 40 }, { 200, 80, 40 }, { 200, 200, 60 } };
		for (u32 mip = 0; mip < 4; ++mip)
		{
			t.expect(passTexel(array, 4, mip, 1, 0), want[mip][0], "view, chain: the left of a mip");
			t.expect(passTexel(array, 4, mip, 1, (16u >> mip) / 2 - (mip == 3)), want[mip][1], "view, chain: the edge, averaged");
			t.expect(passTexel(array, 4, mip, 1, (16u >> mip) - 1), want[mip][2], "view, chain: the right");
			t.expect(passTexel(array, 4, mip, 2, 1), 50 + mip, "view, chain: the next slice is untouched");
		}
		t.expect(t.P.at(0, 0), 200, "view, chain: the last mip through the texture itself");
	}
	t.expect(passTexel(mips[2], 1, 0, 0, 2), 80, "view: lock() starts at the mip and slice of the view");

	// ---- a depth pyramid of the farthest depths
	ITexture* depths[3];
	for (u32 mip = 0; mip < 3; ++mip)
		depths[mip] = view(depth, viewOf(ETT_2D, mip, 1));
	t.frame(0, [&]
	{
		SRenderPassDesc desc;
		desc.DepthStencil = passTarget(depth);
		desc.ClearDepth = true;
		t.On->setRenderPass(desc);
		SMaterial closer = flat(mat.NoColor);
		closer.ZBuffer = ECFN_ALWAYS;
		closer.ZWriteEnable = true;
		t.rect(closer, 0, -1, 1, .3f);
		t.rect(closer, 0, -1, -.375f, .8f); // 5 of 16 columns
		for (u32 mip = 1; mip < 3; ++mip)
		{
			desc.DepthStencil.MipLevel = mip;
			check(t.On->setRenderPass(desc), "view: a mip of a depth texture as the target");
			SMaterial half = closer;
			half.MaterialType = (E_MATERIAL_TYPE)mat.HalfDepth;
			half.setTexture(0, depths[mip - 1]);
			t.rect(half, 0);
		}
		back();
		show(mat.Show2D, depth, 2);
	});
	t.expect(t.P.at(0, 1), 204, "view, depth pyramid: the closer part");
	t.expect(t.P.at(1, 1), 77, "view, depth pyramid: where any texel above is far");
	t.frame(0, [&] { show(mat.Show2D, depths[1], 0); });
	t.expect(t.P.at(1, 1), 204, "view, depth pyramid: the mip above it, near");
	t.expect(t.P.at(2, 1), 77, "view, depth pyramid: and far");

	// ---- parts of an array, a view of a view, more than one mip
	ITexture* part = view(array, viewOf(ETT_2D_ARRAY, 1, 2, 1, 3));
	ITexture* inner = view(part, viewOf(ETT_2D_ARRAY, 1, 0, 1));
	const struct { ITexture* Texture; u32 What; long Want; const char* Text; } shown[] = {
		{ part, 0 * 16 + 1, 200, "view, array: its second mip" }, { part, 1 * 16 + 0, 51, "view, array: its first mip, second slice" },
		{ part, 2 * 16 + 1, 72, "view, array: its last slice" }, { inner, 0, 52, "view, array: of a view" }, { inner, 16, 72, "view, array: of a view, the slice after" } };
	for (const auto& s : shown)
	{
		t.frame(0, [&] { show(mat.ShowArray, s.Texture, s.What); });
		t.expect(t.P.at(1, 1), s.Want, s.Text);
	}
	ITexture* lone = view(mips[0], viewOf(ETT_2D_ARRAY));
	t.frame(0, [&] { show(mat.ShowArray, lone, 0); });
	t.expect(t.P.at(14, 1), 40, "view, array: one slice of an array as an array");

	// ---- what a pass draws to and a view of it
	t.frame(0, [&]
	{
		check(t.On->setRenderPass(passOf(passTarget(part, 0, 0, 90))), "view: as the target of a pass");
		show(mat.Show2D, mips[1], 0, -1, 0);
		back();
	});
	t.expect(passTexel(array, 4, 1, 1, 2), 0, "view: reads zero where it is drawn to");
	t.expect(passTexel(array, 4, 1, 1, 6), 90, "view: the first mip and slice of the view is what was cleared");
	t.expect(passTexel(array, 4, 0, 1, 6), 200, "view: the mip above stays");
	t.frame(0, [&]
	{
		t.On->setRenderTarget(mips[1], true, true, SColor(255, 30, 30, 30));
		show(mat.Show2D, mips[0], 0, 0, 1);
	});
	t.expect(passTexel(array, 4, 1, 1, 2), 30, "view: setRenderTarget() to one");
	t.expect(passTexel(array, 4, 1, 1, 6), 200, "view: sampling another");
	t.expect(passTexel(array, 4, 1, 0, 6), 11, "view: and nothing else is touched");

	// ---- cubes and faces
	ITexture* cube = view(cubes, viewOf(ETT_CUBE, 0, 0, 6));
	ITexture* face = view(cubes, viewOf(ETT_2D, 0, 0, 8));
	ITexture* faces = view(cube, viewOf(ETT_2D_ARRAY));
	ITexture* firstCube = view(cubes, viewOf(ETT_CUBE));
	t.frame(0, [&]
	{
		for (u32 slice = 0; slice < 12; ++slice)
			t.On->setRenderPass(passOf(passTarget(cubes, 0, slice, 10 + slice * 20)));
		back();
		show(mat.ShowCube, cube, 3, -1, 0);
		show(mat.ShowCube, firstCube, 3, 0, 1);
	});
	t.expect(t.P.at(1, 1), 190, "view, cube: the second of an array");
	t.expect(t.P.at(30, 1), 70, "view, cube: the first");
	t.frame(0, [&]
	{
		show(mat.Show2D, face, 0, -1, 0);
	});
	t.expect(t.P.at(1, 1), 170, "view, cube: a face");
	t.frame(0, [&] { show(mat.ShowArray, faces, 5 * 16); });
	t.expect(t.P.at(1, 1), 230, "view, cube: its faces as an array");

	// ---- a mip of a volume, drawn to and written by a compute shader
	ITexture* smaller = view(volume, viewOf(ETT_3D, 1, 1));
	t.frame(0, [&]
	{
		for (u32 mip = 0; mip < 3; ++mip)
			for (u32 slice = 0; slice < (8u >> mip); ++slice)
				t.On->setRenderPass(passOf(passTarget(volume, mip, slice, 10 + mip * 80 + slice * 10)));
		t.On->setRenderPass(passOf(passTarget(volume, 0, 7)));
		show(mat.ShowVolume, smaller, 3 * 16, -1, 0);
		back();
		show(mat.ShowVolume, volume, 7 * 16);
	});
	t.expect(t.P.at(2, 2), 120, "view, volume: a mip sampled while another is drawn to");
	t.expect(t.P.at(12, 2), 80, "view, volume: which keeps the rest");
	const auto computeMips = [&](ITexture* written)
	{
		ITexture* above[2] = { view(written, viewOf(ETT_3D, 0, 1)), view(written, viewOf(ETT_3D, 1, 1)) };
		t.On->setMaterial(flat(mat.FillVolume));
		t.On->bindComputeTexture(0, written, true, 0);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		for (u32 mip = 1; mip < 3; ++mip)
		{
			t.On->unbindComputeResources();
			t.On->setMaterial(flat(mat.HalfVolume));
			t.On->bindComputeTexture(0, above[mip - 1], false);
			t.On->bindComputeTexture(0, written, true, mip);
			t.On->dispatchComputeShaderBound(core::vector3d<u32>(4 >> mip, 4 >> mip, 4 >> mip));
		}
		t.On->unbindComputeResources();
	};
	t.frame(0, [&]
	{
		computeMips(written);
		show(mat.ShowVolume, written, 2);
	});
	t.expect(t.P.at(0, 0), 100, "view, volume: each mip computed from the one above it");
	t.frame(0, [&] { show(mat.ShowVolume, written, 16 + 1); });
	t.expect(t.P.at(1, 1), 140, "view, volume: the mip in between");
	if (ITexture* queued = t.Control ? 0 : t.D->addUAVTexture3D(core::vector3d<u32>(4, 4, 4), "viewQueued", ECF_A8R8G8B8, 3))
	{
		for (u32 round = 0; round < 2; ++round) // the second one finds the mips as the draws left them
		{
			t.frame(0, [&]
			{
				check(t.D->beginQueue(EGQ_COMPUTE), "view, volume: a compute queue");
				computeMips(queued);
				check(t.D->endQueue() != 0, "view, volume: its ticket");
				show(mat.ShowVolume, queued, 2);
				show(mat.ShowVolume, queued, 16 + 1, -.9375f, 1); // all but the first column
			});
			t.expect(t.P.at(0, 0), 100, "view, volume: each mip computed on the compute queue");
			t.expect(t.P.at(1, 1), 140, "view, volume: the mip in between, on the compute queue");
		}
	}

	// ---- the same bits as sRGB
	STextureViewDesc encoded = viewOf(ETT_2D);
	encoded.Format = IImage::getOtherEncoding(bc1->getColorFormat());
	ITexture* srgb = view(bc1, encoded);
	encoded.Format = bc1->getColorFormat();
	ITexture* linear = srgb ? view(srgb, encoded) : 0;
	if (srgb && linear)
	{
		check(srgb->getColorFormat() == ECF_DXT1_SRGB, "view: the format asked for");
		t.frame(0, [&] { show(mat.Show2D, srgb, 0); });
		t.expect(t.P.at(3, 3), 59, "view, sRGB: decoded to linear");
		t.frame(0, [&] { show(mat.Show2D, linear, 0); });
		t.expect(t.P.at(3, 3), 132, "view, sRGB: and back");
		t.frame(0, [&] { show(mat.Show2D, bc1, 0); });
		t.expect(t.P.at(3, 3), 132, "view, sRGB: the texture as before");
	}

	encoded.Format = ECF_A8R8G8B8_SRGB;
	ITexture* gamma = view(plain, encoded);
	ITexture* texels = view(upload, encoded);
	encoded.Format = ECF_A8R8G8B8;
	ITexture* bits = view(stored, encoded);
	if (gamma && texels && bits)
	{
		t.frame(0, [&]
		{
			t.On->setRenderPass(passOf(passTarget(plain, 0, 0, 188)));
			back();
			show(mat.Show2D, gamma, 0, -1, 0);
			show(mat.Show2D, texels, 0, 0, 1);
		});
		t.expect(t.P.at(3, 3), 128, "view, sRGB: of a render target");
		t.expect(t.P.at(20, 3), 51, "view, sRGB: of a texture, its red");
		t.frame(0, [&]
		{
			check(t.On->setRenderPass(passOf(passTarget(gamma, 0, 0, 51))), "view, sRGB: as the target");
			t.rect(flat(mat.Flat), 128, -1, 0);
			t.On->setRenderPass(passOf(passTarget(stored, 0, 0, 51)));
			t.rect(flat(mat.Flat), 128, -1, 0);
			back();
			show(mat.Show2D, bits, 0, -1, 0);
			show(mat.Show2D, stored, 0, 0, 1);
		});
		t.expect(passTexel(plain, 1, 0, 0, 3), 188, "view, sRGB: encoded what is drawn");
		t.expect(passTexel(plain, 1, 0, 0, 13), 124, "view, sRGB: and the clear color");
		t.expect(t.P.at(3, 3), 188, "view, sRGB: the bits of an sRGB target");
		t.expect(t.P.at(20, 3), 0, "view, sRGB: nothing past the texture");
		t.frame(0, [&] { show(mat.Show2D, stored, 0); });
		t.expect(t.P.at(3, 3), 128, "view, sRGB: which decodes them itself");
	}

	// ---- the texture gone, a view of it left; then the view gone while a draw uses it
	ITexture* shortLived = t.D->addRenderTargetTexture(size, "viewShort", ECF_A8R8G8B8, 1, 0, 2, ETT_2D_ARRAY);
	ITexture* last = t.On->createTextureView(shortLived, viewOf(ETT_2D, 0, 0, 1));
	t.frame(0, [&]
	{
		t.On->setRenderPass(passOf(passTarget(shortLived, 0, 1, 140)));
		back();
		t.D->removeTexture(shortLived);
		show(mat.Show2D, last, 0);
	});
	t.expect(t.P.at(3, 3), 140, "view: keeps its texture alive");
	check(last->getReferenceCount() == 1 || t.Control, "view: only the caller holds it", last->getReferenceCount(), 1);
	t.frame(0, [&]
	{
		show(mat.Show2D, last, 0, -1, 0);
		t.On->setRenderPass(passOf(passTarget(last, 0, 0, 60)));
		last->drop(); // the pass holds it on
		t.rect(flat(mat.Flat), 70);
		back();
		t.rect(flat(mat.Flat), 80, 0, 1);
	});
	t.expect(t.P.at(3, 3), 140, "view: dropped after a draw with it");
	t.expect(t.P.at(20, 3), 80, "view: and while it was a target");
	for (ITexture* v : views)
		if (v)
			v->drop();
	t.frame(0, [&] { show(mat.ShowArray, array, 3 * 16); });
	t.expect(t.P.at(3, 3), 70, "view: the texture outlives its views");
}

static void passSamples(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	static ITexture *color, *averaged, *depth, *depthToo, *slices, *ints, *plain, *written;
	if (!t.Control)
	{
		color = t.D->addRenderTargetTexture(size, "samplesColor", ECF_A8R8G8B8, 4);
		averaged = t.D->addRenderTargetTexture(size, "samplesAveraged", ECF_A8R8G8B8, 4, 0, 1);
		depth = t.D->addRenderTargetTexture(size, "samplesDepth", ECF_D32, 4);
		depthToo = t.D->addRenderTargetTexture(size, "samplesDepthToo", ECF_D24S8, 4, 0, 1);
		slices = t.D->addRenderTargetTexture(size, "samplesSlices", ECF_A8R8G8B8, 4, 0, 2);
		ints = t.D->addRenderTargetTexture(size, "samplesInts", ECF_R32_UINT, 4);
		plain = t.D->addRenderTargetTexture(size, "samplesPlain", ECF_A8R8G8B8, 0);
		written = t.D->addUAVTexture(size, "samplesWritten", ECF_A8R8G8B8);
		check(color && averaged && depth && depthToo && slices && plain && written, "samples: textures");
		if (!ints)
			printf("SKIP: a multisampled integer texture, the device has none\n");
	}
	if (!color || !averaged || !depth || !depthToo || !slices || !plain || !written)
		return;
	check(color->getNumMultiSamples() == 4 && depth->getNumMultiSamples() == 4 && depthToo->getNumMultiSamples() == 4, "samples: their number");
	check(!averaged->getNumMultiSamples() && !slices->getNumMultiSamples() && !plain->getNumMultiSamples(), "samples: 0 for what is averaged or has none");
	check(color->isRenderTarget() && !color->hasMipMaps(), "samples: a render target without mips");
	auto show = [&](s32 type, ITexture* texture, u32 what, f32 x0 = -1, f32 x1 = 1)
	{
		SMaterial m = flat(type);
		m.setTexture(0, texture);
		t.rect(m, what, x0, x1);
	};
	auto back = [&] { t.On->setRenderTarget(t.Target, false, false, SColor(0)); };
	const f32 halfColumn = 1.f / 16; // half of column 8 is covered, by two of the four samples

	// ---- what each sample got, and the average by hand and by the driver
	t.frame(0, [&]
	{
		for (ITexture* target : { color, averaged })
		{
			check(t.On->setRenderPass(passOf(passTarget(target, 0, 0, 20))), "samples: as the target");
			t.rect(flat(mat.PerSample), 40, -1, -.5f);
			t.rect(flat(mat.Flat), 200, -.5f, halfColumn);
		}
		back();
		show(mat.Samples, color, 15, -1, 0);
	});
	t.expect(t.P.at(1, 3), 100, "samples: the average of four different ones");
	t.expect(t.P.at(6, 3), 200, "samples: of four equal ones");
	t.expect(t.P.at(8, 3), 110, "samples: at an edge through the texels");
	t.expect(t.P.at(12, 3), 20, "samples: of the clear color");
	const SStatePixels byHand = t.P;
	t.frame(0, [&] { show(mat.Show2D, averaged, 0, -1, 0); });
	u32 different = 0;
	for (u32 x = 0; x < 16; ++x)
		different += byHand.at(x, 5) > t.P.at(x, 5) + 1 || t.P.at(x, 5) > byHand.at(x, 5) + 1;
	t.expectTrue(different == 0, "samples: the same as the texture that the driver averages", different, 0);
	different = 0;
	const u8* const texels = static_cast<const u8*>(averaged->lock(ETLM_READ_ONLY));
	check(texels != 0, "samples: lock() of that texture");
	for (u32 x = 0; texels && x < 16; ++x)
	{
		const u32 got = texels[5 * averaged->getPitch() + x * 4];
		different += byHand.at(x, 5) > got + 1 || got > byHand.at(x, 5) + 1;
	}
	if (texels)
		averaged->unlock();
	t.expectTrue(different == 0, "samples: and lock() reads the average", different, 0);
	check(!color->lock(ETLM_READ_ONLY), "samples: no lock() without an average");
	t.frame(0, [&] { show(mat.Show2D, averaged, 0, -1, 0); });
	t.expect(t.P.at(1, 3), 100, "samples: drawn with after lock()");
	for (u32 sample = 0; sample < 4; ++sample)
	{
		t.frame(0, [&] { show(mat.Samples, color, sample, -1, 0); });
		t.expect(t.P.at(1, 3), 40 * (sample + 1), "samples: one of them");
		t.expect(t.P.at(12, 3), 20, "samples: and where nothing was drawn");
	}

	// ---- depth, tested with it and then read
	for (ITexture* tested : { depth, depthToo })
	{
		t.frame(0, [&]
		{
			SRenderPassDesc desc = passOf(passTarget(color, 0, 0, 20));
			desc.DepthStencil = passTarget(tested);
			desc.ClearDepth = desc.ClearStencil = true;
			check(t.On->setRenderPass(desc), "samples, depth: with a color");
			SMaterial deep = flat(mat.Flat);
			deep.ZBuffer = ECFN_GREATER;
			deep.ZWriteEnable = true;
			t.rect(deep, 180, -1, halfColumn, .4f);
			t.rect(deep, 90, -1, 1, .2f);
			back();
			show(mat.Samples, tested, 15, -1, 0);
			show(mat.Samples, color, 15, 0, 1);
		});
		t.expect(t.P.at(3, 3), 102, "samples, depth: the near part");
		t.expect(t.P.at(12, 3), 51, "samples, depth: the far part");
		t.expect(close(t.P.at(8, 3), 77) ? 77 : t.P.at(8, 3), 77, "samples, depth: two samples of each at the edge");
		t.frame(0, [&] { show(mat.Samples, color, 15); });
		t.expect(t.P.at(8, 3), 135, "samples, depth: tested for each of them");
	}

	// ---- setRenderTarget(), with the depth buffer of the driver, and a compute shader that averages
	t.frame(0, [&]
	{
		check(t.On->setRenderTarget(color, true, true, SColor(255, 60, 60, 60)), "samples: setRenderTarget()");
		SMaterial deep = flat(mat.Flat);
		deep.ZBuffer = ECFN_GREATER;
		deep.ZWriteEnable = true;
		t.rect(deep, 240, -1, halfColumn, .8f);
		t.rect(deep, 100, -1, -.5f, .5f);
		back();
		t.On->setMaterial(flat(mat.Average));
		t.On->bindComputeTexture(0, color, false);
		t.On->bindComputeTexture(0, written, true, 0);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		t.On->unbindComputeResources();
		show(mat.Show2D, written, 0, -1, 0);
	});
	t.expect(t.P.at(2, 3), 240, "samples: in front in its depth buffer");
	t.expect(t.P.at(8, 3), 150, "samples: averaged by a compute shader");
	t.expect(t.P.at(12, 3), 60, "samples: cleared by setRenderTarget()");

	// ---- the wrong declaration reads zero, the right one right after it the texture
	t.frame(0, [&]
	{
		t.On->setRenderPass(passOf(passTarget(color, 0, 0, 120)));
		t.On->setRenderPass(passOf(passTarget(plain, 0, 0, 130)));
		back();
		t.On->clearZBuffer();
		show(mat.Samples, color, 0, -1, -.875f);
		show(mat.Show2D, color, 0, -.875f, -.75f);
		show(mat.Samples, color, 1, -.75f, -.625f);
		show(mat.Samples, plain, 0, -.625f, -.5f);
		show(mat.Show2D, plain, 0, -.5f, -.375f);
		show(mat.Samples, depth, 0, -.375f, -.25f);
		show(mat.Show2D, depth, 0, -.25f, -.125f);
	});
	const u32 wanted[7] = { 120, 0, 120, 0, 130, 102, 0 };
	for (u32 i = 0; i < 7; ++i)
		if (i != 5)
			t.expect(t.P.at(i * 2, 3), wanted[i], "samples: declared one way and the other");
	t.frame(0, [&]
	{
		t.On->setMaterial(flat(mat.Average));
		t.On->bindComputeTexture(0, plain, false);
		t.On->bindComputeTexture(0, written, true, 0);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		t.On->unbindComputeResources();
		show(mat.Show2D, written, 0, -1, 0);
	});
	t.expect(t.P.at(2, 3), 0, "samples: declared by a compute shader for a texture without");

	// ---- a texture bound as the target reads zero, as every other
	t.frame(0, [&]
	{
		t.On->setRenderPass(passOf(passTarget(color, 0, 0, 120)));
		show(mat.Samples, color, 0, -1, 0);
		back();
		show(mat.Samples, color, 2, -1, 0);
	});
	t.expect(t.P.at(2, 3), 0, "samples: read while drawn to");
	t.expect(t.P.at(12, 3), 120, "samples: beside it");

	// ---- integers
	if (ints)
	{
		t.frame(0, [&]
		{
			SRenderPassDesc desc = passOf(passTarget(ints, 0, 0, 0));
			desc.Color[0].ClearColor = SColorf(77.f, 0.f, 0.f, 0.f);
			check(t.On->setRenderPass(desc), "samples: an integer target");
			back();
			show(mat.SamplesUint, ints, 3, -1, 0);
		});
		t.expect(t.P.at(2, 3), 77, "samples: of an integer format");
	}

	// ---- an array asked for with samples: single ones, the same on every driver
	t.frame(0, [&]
	{
		t.On->setRenderPass(passOf(passTarget(slices, 0, 0, 30)));
		t.On->setRenderPass(passOf(passTarget(slices, 0, 1, 70)));
		t.rect(flat(mat.Flat), 200, -1, halfColumn);
		back();
		show(mat.ShowArray, slices, 0, -1, 0);
		show(mat.ShowArray, slices, 16, 0, 1);
	});
	check(slices->getTextureType() == ETT_2D_ARRAY, "samples: the array stays an array");
	t.expect(t.P.at(3, 3), 30, "samples, array: the first slice");
	t.expect(passTexel(slices, 1, 0, 1, 7), 200, "samples, array: the second");
	t.expect(passTexel(slices, 1, 0, 1, 9), 70, "samples, array: beside what was drawn");

	// ---- other numbers
	for (u32 count = 2; count <= 8; count *= 4)
	{
		ITexture* other = t.D->addRenderTargetTexture(size, "samplesOther", ECF_A8R8G8B8, count);
		if (!other)
		{
			printf("SKIP: %u samples, the device does not have them\n", count);
			continue;
		}
		check(other->getNumMultiSamples() == count, "samples: another number of them", count);
		t.frame(0, [&]
		{
			t.On->setRenderPass(passOf(passTarget(other, 0, 0, 20)));
			t.rect(flat(mat.PerSample), 10, -1, 0);
			back();
			show(mat.Samples, other, count - 1, -1, -.75f);
			show(mat.Samples, other, 15, -.75f, 0);
			t.D->removeTexture(other); // the draws hold it on
		});
		t.expect(t.P.at(1, 3), 10 * count, "samples: the last one");
		t.expect(t.P.at(4, 3), 5 * (count + 1), "samples: the average");
	}
}

// A region of one mip and slice moved while another one of the same texture is being drawn to.
static void passTransfers(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const SMaterial plain = flat(mat.Flat);
	const core::dimension2d<u32> size(16, 16);
	static ITexture *array, *volume;
	if (!t.Control)
	{
		array = t.D->addRenderTargetTexture(size, "moveArray", ECF_A8R8G8B8, 1, 0, 4, ETT_2D_ARRAY, 4);
		volume = t.D->addRenderTargetTexture(size, "moveVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D, 2);
	}
	check(array && volume && t.D->queryFeature(EVDF_TEXTURE_REGIONS), "regions: textures");
	if (!array || !volume)
		return;
	auto region = [](u32 mip, u32 slice, u32 at, u32 side) { return STextureRegion(at, at, side, side, mip, slice); };
	//! The green byte of a texel of a readback of `side` texels a row.
	auto read = [&](ITexture* texture, u32 slot, u32 side, u32 x, u32 y, u32 z = 0, u32 depth = 1) -> long
	{
		std::vector<u8> texels(side * side * depth * 4);
		return t.D->tryReadTexture(texture, slot, texels.data(), (u32)texels.size(), true) ? texels[((z * side + y) * side + x) * 4 + 1] : -1;
	};
	const std::vector<u32> fives(16, 0xFF050505);

	bool done = true;
	t.frame(0, [&]
	{
		for (u32 slice = 0; slice < 4; ++slice)
			for (u32 mip = 0; mip < 4; ++mip)
				done &= t.On->setRenderPass(passOf(passTarget(array, mip, slice, 20 + slice * 40 + mip * 10)));
		done &= t.On->setRenderPass(passOf(passTarget(array, 1, 2)));
		t.rect(plain, 200, -1, 0);
		// The target itself, then parts beside it.
		done &= t.On->copyTextureRegion(array, region(1, 0, 0, 0), array, region(1, 2, 0, 0));
		done &= t.On->copyTextureRegion(array, region(0, 3, 4, 0), array, region(2, 1, 0, 0));
		done &= t.On->updateTextureRegion(array, region(0, 1, 2, 4), fives.data());
		done &= t.On->beginTextureReadback(array, region(1, 2, 0, 0), 0);
		done &= t.On->beginTextureReadback(array, region(0, 1, 0, 0), 1);
		t.rect(plain, 90, .5f, 1); // the pass goes on
		done &= t.On->beginTextureReadback(array, region(1, 2, 0, 0), 2);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		SMaterial show = flat(mat.ShowArray);
		show.setTexture(0, array);
		t.rect(show, 0 * 16 + 1, -1, 0);
		t.rect(show, 3 * 16 + 0, 0, 1);
	});
	check(done, "regions: every call");
	t.expect(read(array, 0, 8, 3, 3), 200, "regions: the target read back between two draws");
	t.expect(read(array, 0, 8, 7, 3), 110, "regions: without what is drawn later");
	t.expect(read(array, 2, 8, 7, 3), 90, "regions: which the next readback has");
	t.expect(read(array, 1, 16, 5, 5), 5, "regions: a box updated beside the target");
	t.expect(read(array, 1, 16, 6, 6), 60, "regions: and not around it");
	t.expect(t.P.at(3, 3), 200, "regions: copied from the target to another slice, sampled in the same scene");
	t.expect(t.P.at(7, 3), 110, "regions: the rest of it too");
	t.expect(passTexel(array, 4, 0, 3, 4, 4), 80, "regions: a small mip into a large one");
	t.expect(passTexel(array, 4, 0, 3, 7, 7), 80, "regions: all of it");
	t.expect(passTexel(array, 4, 0, 3, 8, 8), 140, "regions: and no more");
	t.expect(passTexel(array, 4, 1, 2, 7, 3), 90, "regions: the target afterwards");
	t.expect(passTexel(array, 4, 2, 2, 1, 1), 120, "regions: a mip that nobody touched");
	t.expect(passTexel(array, 4, 2, 1, 1, 1), 80, "regions: the source of a copy");

	// The mips of a volume are apart, its slices are not.
	done = true;
	t.frame(0, [&]
	{
		done &= t.On->setRenderPass(passOf(passTarget(volume, 0, 3, 40)));
		for (u32 slice = 0; slice < 4; ++slice)
			done &= t.On->setRenderPass(passOf(passTarget(volume, 1, slice, 100 + slice * 10)));
		done &= t.On->setRenderPass(passOf(passTarget(volume, 1, 2)));
		t.rect(plain, 250);
		STextureRegion to(0, 0, 0, 0, 1), from(4, 4, 8, 8, 0), all(0, 0, 0, 0, 1);
		to.Z = 1;
		from.Z = 3;
		all.Depth = 0;
		done &= t.On->copyTextureRegion(volume, to, volume, from);
		t.rect(plain, 60, 0, 1);
		done &= t.On->beginTextureReadback(volume, all, 0);
	});
	check(done, "regions: every call for a volume");
	const u32 want[4] = { 100, 40, 250, 130 };
	for (u32 z = 0; z < 4; ++z)
		t.expect(read(volume, 0, 8, 1, 1, z, 4), want[z], "regions: a slice of a volume");
	t.expect(read(volume, 0, 8, 6, 6, 2, 4), 60, "regions: drawn to after the copy");
}

static void sampleRefusals(SStateTest& t, const SPassMaterials& mat)
{
	using namespace video;
	const core::dimension2d<u32> size(16, 16);
	IVideoDriver* d = t.D;
	printf("The refusals below log an error each.\n");
	check(!d->addRenderTargetTexture(size, "samples3", ECF_A8R8G8B8, 3), "samples refused: three");
	check(!d->addRenderTargetTexture(size, "samples128", ECF_A8R8G8B8, 128), "samples refused: 128");
	check(!d->addRenderTargetTexture(size, "samplesBC", ECF_DXT1, 4), "samples refused: a compressed format");
	ITexture* one = d->addRenderTargetTexture(size, "samplesOne", ECF_A8R8G8B8, 1, true);
	ITexture* none = d->addRenderTargetTexture(size, "samplesNone", ECF_A8R8G8B8, 0, false);
	check(one && !one->getNumMultiSamples() && one->hasMipMaps(), "samples: one is an ordinary target, with the mips asked for");
	check(none && !none->getNumMultiSamples() && !none->hasMipMaps(), "samples: and so is 0");
	ITexture* color = d->addRenderTargetTexture(size, "samplesKept", ECF_A8R8G8B8, 4);
	ITexture* depth = d->addRenderTargetTexture(size, "samplesKeptDepth", ECF_D32, 4);
	if (!one || !none || !color || !depth)
		return;
	check(!color->lock(ETLM_READ_ONLY) && !depth->lock(ETLM_READ_ONLY), "samples: not to be locked");
	check(!d->createTextureView(color, viewOf(ETT_2D)), "samples: no views");
	check(!d->copyTexture(none, color) && !d->copyTexture(color, none), "samples: copyTexture() with a texture without");
	const STextureRegion texel(0, 0, 1, 1);
	check(!d->beginTextureReadback(color, texel, 0) && !d->copyTextureRegion(none, texel, color, texel), "samples: no regions");
	// Two targets of a pass have the same number, and the depth as well.
	d->beginScene(true, true, SColor(0));
	SRenderPassDesc desc = passOf(passTarget(color));
	desc.Color.push_back(passTarget(none));
	check(!d->setRenderPass(desc), "samples: a pass with different numbers");
	desc = passOf(passTarget(none));
	desc.DepthStencil = passTarget(depth);
	check(!d->setRenderPass(desc), "samples: with a depth of another number");
	d->endScene();
}

static void viewRefusals(SStateTest& t)
{
	using namespace video;
	const core::dimension2d<u32> size(32, 32);
	ITexture* array = t.D->addRenderTargetTexture(size, "noViewArray", ECF_A8R8G8B8, 1, 0, 12, ETT_2D_ARRAY, 2);
	ITexture* cubes = t.D->addRenderTargetTexture(size, "noViewCubes", ECF_A8R8G8B8, 1, 0, 12, ETT_CUBE_ARRAY);
	ITexture* volume = t.D->addRenderTargetTexture(size, "noViewVolume", ECF_A8R8G8B8, 1, 0, 8, ETT_3D);
	ITexture* averaged = t.D->addRenderTargetTexture(size, "noViewAveraged", ECF_A8R8G8B8, 4, 0, 1);
	STextureViewDesc other = viewOf(ETT_2D);
	other.Format = ECF_R32F;
	STextureViewDesc encoded = viewOf(ETT_2D);
	encoded.Format = ECF_DXT1_SRGB;
	const struct { ITexture* Texture; STextureViewDesc Desc; } wrong[] = {
		{ 0, viewOf(ETT_2D) }, { averaged, viewOf(ETT_2D) }, { array, viewOf(ETT_2D, 2) }, { array, viewOf(ETT_2D, 0, 3) },
		{ array, viewOf(ETT_2D, 0, 0, 12) }, { array, viewOf(ETT_2D_ARRAY, 0, 0, 6, 7) }, { array, viewOf(ETT_2D, 0, 0, 0, 2) },
		{ array, viewOf(ETT_CUBE) }, { array, viewOf(ETT_3D) }, { cubes, viewOf(ETT_CUBE, 0, 0, 0, 5) }, { cubes, viewOf(ETT_CUBE, 0, 0, 8) },
		{ cubes, viewOf(ETT_CUBE_ARRAY, 0, 0, 0, 8) }, { volume, viewOf(ETT_2D) }, { volume, viewOf(ETT_3D, 0, 0, 1) },
		{ volume, viewOf(ETT_3D, 0, 0, 0, 4) }, { array, viewOf(ETT_1D) }, { array, viewOf(ETT_3D_ARRAY) }, { array, other }, { array, encoded } };
	printf("The refusals below log an error each.\n");
	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i)
		check(!t.D->createTextureView(wrong[i].Texture, wrong[i].Desc), "view refused", (long)i);
	ITexture* view = t.D->createTextureView(array, viewOf(ETT_2D, 0, 1));
	ITexture* same = t.D->addRenderTargetTexture(size, "noViewSame", ECF_A8R8G8B8);
	check(!t.D->copyTexture(view, same) && !t.D->copyTexture(same, view), "view: copyTexture() refused");
	view->regenerateMipMapLevels();
	view->regenerateMipMapLevels(0, 1);
	const u32 texel = 0;
	const STextureRegion one(0, 0, 1, 1);
	check(!t.D->updateTextureRegion(view, one, &texel) && !t.D->beginTextureReadback(view, one, 0), "view: no regions");
	check(!t.D->copyTextureRegion(view, one, same, one) && !t.D->copyTextureRegion(same, one, view, one), "view: nor copies of one");
	ITexture* srgb = t.D->addRenderTargetTexture(size, "noViewEncoded", ECF_A8R8G8B8_SRGB);
	check(srgb && !t.D->copyTextureRegion(srgb, one, same, one), "a region of a linear texture is not copied to a sRGB one");
	check(!view->lock(ETLM_READ_ONLY, 1), "view: no mip past its last");
	// Both show slice 0 of mip 0.
	t.D->beginScene(true, true, SColor(0));
	SRenderPassDesc desc = passOf(passTarget(array));
	desc.Color.push_back(passTarget(view));
	check(!t.D->setRenderPass(desc), "view: a pass with the same part twice");
	t.D->endScene();
	view->drop();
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
	with([&](SRenderPassDesc& d) { d.DepthStencil.Texture = depth; d.ClearDepth = d.ReadOnlyDepth = true; });
	with([&](SRenderPassDesc& d) { d.DepthStencil.Texture = depth; d.ClearStencil = d.ReadOnlyStencil = true; });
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
	mat.Integers = material(kPassIntegers);
	const bool samples = d->queryFeature(video::EVDF_MULTISAMPLE_TEXTURES);
	mat.Samples = samples ? material(kPassSamples) : -1;
	mat.SamplesUint = samples ? material(kPassSamplesUint) : -1;
	mat.PerSample = samples ? material(kPassPerSample) : -1;
	mat.Average = samples ? gpu->addComputeShader(kPassAverage, "main", video::ECST_CS_5_0, 0) : -1;
	mat.Show2D = material(kPassShow2D);
	mat.ShowArray = material(kPassShowArray);
	mat.ShowVolume = material(kPassShowVolume);
	mat.Half = material(kPassHalf);
	mat.HalfDepth = material(kPassHalfDepth);
	mat.ShowCube = material(kPassShowCube);
	mat.Soft = material(kPassSoft);
	mat.SoftArray = material(kPassSoftArray);
	mat.FillVolume = gpu->addComputeShader(kPassFillVolume, "main", video::ECST_CS_5_0, 0);
	mat.HalfVolume = gpu->addComputeShader(kPassHalfVolume, "main", video::ECST_CS_5_0, 0);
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
		if (d->queryFeature(video::EVDF_READ_ONLY_DEPTH))
			passReadOnly(test, mat);
		else
			printf("SKIP: read-only depth, no EVDF_READ_ONLY_DEPTH\n");
		passLayered(test, mat);
		passNoTarget(test, mat);
		passViews(test, mat);
		passTransfers(test, mat);
		if (samples)
			passSamples(test, mat);
		else
			printf("SKIP: multisampled textures, no EVDF_MULTISAMPLE_TEXTURES\n");
	};
	all();
	passRefusals(test, mat);
	viewRefusals(test);
	if (samples)
		sampleRefusals(test, mat);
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
