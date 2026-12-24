// getBindlessIndex(): textures and buffers that a shader picks itself, from the same source on every driver that has
// them. The drawing part runs on the driver and again in a deferred context.
#define BINDLESS_PARAMS \
	"#include \"IrrBindless.hlsl\"\n" \
	"cbuffer Params : register(b0) { uint4 which; };\n"

// Pixel n reads the texture that stands at place n of the buffer `which.x`.
static const char* kBindlessMany = VS_FLAT BINDLESS_PARAMS
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target\n"
	"{ uint n = (uint)i.pos.y * 32 + (uint)i.pos.x; uint t = IrrBuffers[which.x].Load(n * 4);\n"
	"	if (t == ~0u) return 0;\n"
	"	return IrrTextures2D[NonUniformResourceIndex(t)].SampleLevel(smp, i.pos.xy / 32.0, 0); }\n";
static const char* kBindlessManyCompute = BINDLESS_PARAMS
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint n = id.y * 32 + id.x; uint t = IrrBuffers[which.x].Load(n * 4);\n"
	"	if (t != ~0u) { uint4 c = (uint4)(IrrTextures2D[NonUniformResourceIndex(t)].Load(int3(1, 1, 0)) * 255.0 + 0.5); outp[n] = c.r | c.g << 8 | c.b << 16 | c.a << 24; } }\n";
// The texture `which.y` of the kind `which.x`.
static const char* kBindlessKinds = VS_FLAT BINDLESS_PARAMS
	"float4 psMain(VSOut i) : SV_Target\n"
	"{	if (which.x == 0) return IrrTextures2D[which.y].Load(int3(1, 1, 0));\n"
	"	if (which.x == 1) return IrrTextures2DArray[which.y].Load(int4(1, 1, 1, 0));\n"
	"	if (which.x == 3) return IrrTextures3D[which.y].Load(int4(1, 1, 1, 0));\n"
	"	return IrrTextures2D[which.y].Load(int3(1, 1, 0)).rrrr; }\n";
// The same halved, to go down a chain of mips.
static const char* kBindlessHalf = VS_FLAT BINDLESS_PARAMS
	"float4 psMain(VSOut i) : SV_Target { return IrrTextures2D[which.y].Load(int3(1, 1, 0)) * 0.5; }\n";
static const char* kBindlessCube = VS_FLAT BINDLESS_PARAMS
	"SamplerState smp : register(s0);\n"
	"float4 psMain(VSOut i) : SV_Target { return IrrTexturesCube[which.y].SampleLevel(smp, float3(0.0, -1.0, 0.0), 0); }\n";
// A buffer in the vertex shader, beside a texture and a buffer in the slots of the material.
static const char* kBindlessBeside = BINDLESS_PARAMS
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; nointerpolation uint col : COLOR0; };\n"
	"Texture2D tex : register(t2);\n"
	"StructuredBuffer<uint> values : register(t3);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = IrrBuffers[which.x].Load(12); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(1, 1, 0)) + (i.col + values[3]) / 255.0; }\n";
// Element 3 of a buffer.
static const char* kBindlessValue = VS_FLAT BINDLESS_PARAMS
	"float4 psMain(VSOut i) : SV_Target { return (IrrBuffers[which.x].Load(which.y) / 255.0).xxxx; }\n";
// outp[which.z] = element which.w of a buffer + a texture.
static const char* kBindlessGather = BINDLESS_PARAMS
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(1, 1, 1)] void main()\n"
	"{	uint v = 0;\n"
	"	if (which.x != ~0u) v += IrrBuffers[which.x].Load(which.w * 4);\n"
	"	if (which.y != ~0u) v += (uint)(IrrTextures2D[which.y].Load(int3(5, 5, 0)).g * 255.0 + 0.5);\n"
	"	outp[which.z] = v; }\n";
// The same, slowly.
static const char* kBindlessSlow = BINDLESS_PARAMS
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{	uint v = id.x;\n"
	"	for (uint i = 0; i < which.w; ++i) v = v * 1664525u + 1013904223u + i;\n"
	"	v = v == 77 ? 1 : 0;\n"
	"	if (id.x == 0) outp[which.z] = IrrBuffers[which.x].Load(v * 4 + 12) + (uint)(IrrTextures2D[which.y].Load(int3(5, 5, v)).g * 255.0 + 0.5); }\n";
// Keeps two of three meshes, writes a draw for each and counts them.
static const char* kBindlessCull =
	"RWByteAddressBuffer args : register(u0);\n"
	"RWByteAddressBuffer count : register(u1);\n"
	"[numthreads(256, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{	if (id.x % 3 == 2) return;\n"
	"	uint at; count.InterlockedAdd(4, 1, at);\n"
	"	args.Store4(at * 20, uint4(6, 1, id.x * 6, 0)); args.Store(at * 20 + 16, 0); }\n";
// The mesh stands in the normal, its texture in the buffer `which.x`.
static const char* kBindlessScene = BINDLESS_PARAMS
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; nointerpolation uint tex : TEXCOORD0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.tex = IrrBuffers[which.x].Load((uint)i.n.x * 4); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return IrrTextures2D[NonUniformResourceIndex(i.tex)].Load(int3(1, 1, 0)); }\n";

static u32 gWhich[4];
static void which(u32 x, u32 y = 0, u32 z = 0, u32 w = 0)
{
	const u32 v[4] = { x, y, z, w };
	memcpy(gWhich, v, sizeof(v));
}
struct SWhich : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		if (s->getComputeShaderConstantID("which") >= 0)
			s->setComputeShaderConstant(s->getComputeShaderConstantID("which"), gWhich, 4);
		if (s->getVertexShaderConstantID("which") >= 0)
			s->setVertexShaderConstant(s->getVertexShaderConstantID("which"), gWhich, 4);
		if (s->getPixelShaderConstantID("which") >= 0)
			s->setPixelShaderConstant(s->getPixelShaderConstantID("which"), gWhich, 4);
	}
};

static const u32 BindlessTextures = 1000;
struct SBindlessScene
{
	s32 Many, ManyCompute, Kinds, Half, Cube, Beside, Value, Gather, Slow, Flat, Textured, Fill, Add, Cull, Scene;
	std::vector<video::ITexture*> Textures;
	BufU32* List; // the index of texture n at n, ~0 behind them
	video::ITexture *Slices, *Volume, *Faces, *Plain;
	static u32 color(u32 n) { return 0xff000000 | (10 + 40 * (n >> 8)) << 16 | ((n * 7 + 3) & 255) << 8 | (n & 255); }
	//! The same as lock() gives it for a render target, which has red first.
	static u32 drawn(u32 n) { const u32 c = color(n); return (c & 0xff00ff00) | (c & 0xff) << 16 | (c >> 16 & 0xff); }
};

static void setTexels(video::ITexture* texture, u32 color)
{
	u8* p = static_cast<u8*>(texture->lock(video::ETLM_WRITE_ONLY));
	for (u32 y = 0; p && y < texture->getSize().Height; ++y)
		for (u32 x = 0; x < texture->getSize().Width; ++x)
			memcpy(p + y * texture->getPitch() + x * 4, &color, 4);
	texture->unlock();
}

static void bindlessDrawing(SStateTest& t, const SBindlessScene& s)
{
	using namespace video;
	const u32 L = 5, R = 26;
	IVideoDriver* const d = t.D;
	auto index = [&](auto* resource) { return t.On->getBindlessIndex(resource); };
	auto dispatch = [&](s32 type, scene::IComputeBuffer* target, u32 groups = 1)
	{
		t.On->setMaterial(flat(type));
		t.On->bindComputeBuffer(0, target, EHBT_COMPUTE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(groups, groups, 1));
		t.On->unbindComputeResources();
	};
	auto fillTexture = [&](ITexture* texture, u32 grey)
	{
		gAmount = grey;
		t.On->setMaterial(flat(s.Fill));
		t.On->bindComputeTexture(0, texture, true);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
		t.On->unbindComputeResources();
	};
	auto kind = [&](u32 k, u32 i, f32 x0, f32 x1) { which(k, i); t.rect(flat(s.Kinds), 0, x0, x1); };
	auto value = [&](scene::IComputeBuffer* buffer, f32 x0, f32 x1) { which(index(buffer), 12); t.rect(flat(s.Value), 0, x0, x1); };
	auto target = [&](ITexture* texture, u32 grey) { t.On->setRenderTarget(texture, true, true, SColor(255, grey, grey, grey)); };

	// ---- a thousand of them
	t.frame(0, [&] { which(index(s.List)); t.rect(flat(s.Many), 0); });
	u32 wrong = 0;
	for (u32 n = 0; n < BindlessTextures; ++n)
	{
		const u32 want = SBindlessScene::drawn(n);
		wrong += memcmp(t.P.Data[n / 32][n % 32], &want, 4) != 0;
	}
	t.expectTrue(wrong == 0, "one draw reads 1000 textures", wrong, 0);
	t.expect(t.P.at(31, 31), 0, "and nothing where the list ends");

	BufU32* results = new BufU32();
	results->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
	results->setHardwareMappingHint(scene::EHM_DYNAMIC);
	results->set_used(1024);
	for (u32 i = 0; i < 1024; ++i)
		results->SetElement(i, 0);
	t.frame(0, [&] { which(index(s.List)); dispatch(s.ManyCompute, results, 4); });
	results->downloadFromGPU();
	wrong = 0;
	for (u32 n = 0; n < BindlessTextures; ++n)
	{
		wrong += results->getElement(n) != SBindlessScene::drawn(n); // the shader puts red first as well
	}
	t.expectTrue(wrong == 0, "one dispatch reads 1000 textures", wrong, 0);

	// ---- the other kinds
	t.frame(0, [&] { kind(1, index(s.Slices), -1, 0); kind(3, index(s.Volume), 0, 1); });
	t.expect(t.P.at(L, 5), 70, "the second slice of an array");
	t.expect(t.P.at(R, 5), 71, "the second layer of a volume");
	t.frame(0, [&] { which(0, index(s.Faces)); t.rect(flat(s.Cube), 0); });
	t.expect(t.P.at(L, 5), 33, "the fourth face of a cube");

	// ---- beside what a material binds
	BufU32* small = bufMake({ 0, 0, 0, 20, 21, 22 });
	BufU32* bound = bufMake({ 0, 0, 0, 30 });
	SMaterial beside = flat(s.Beside);
	beside.setTexture(2, s.Plain);
	t.frame(0, [&]
	{
		t.On->bindGraphicsBuffer(3, bound);
		which(index(small));
		t.rect(beside, 0, -1, 0);
		t.rect(flat(s.Flat), 200, 0, .5f);
		t.rect(beside, 0, .5f, 1);
		t.On->unbindGraphicsBuffers();
	});
	t.expect(t.P.at(L, 5), 90 + 50, "in the vertex shader, beside a texture and a buffer of the slots");
	t.expect(t.P.at(18, 5), 200, "a material without in between");
	t.expect(t.P.at(29, 5), 90 + 50, "and back");

	// ---- read behind everything that writes, several times in one scene
	ITexture* const drawn = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessDrawn", ECF_A8R8G8B8);
	ITexture* const written = d->addUAVTexture(core::dimension2d<u32>(32, 32), "bindlessWritten", ECF_A32B32G32R32F);
	const u32 drawnIndex = index(drawn), writtenIndex = index(written);
	for (u32 round = 0; round < 2; ++round)
	{
		t.frame(0, [&]
		{
			target(drawn, 50);
			t.rect(flat(s.Flat), 60);
			target(t.Target, 0);
			kind(0, drawnIndex, -1, -.5f);
			target(drawn, 80);
			which(~0u, 0, 0, 0);
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			kind(0, drawnIndex, -.5f, 0);
			fillTexture(written, 100);
			kind(0, writtenIndex, 0, .5f);
			fillTexture(written, 120);
			kind(0, writtenIndex, .5f, 1);
		});
		t.expect(t.P.at(3, 5), 60, "a render target drawn to, then read");
		t.expect(t.P.at(12, 5), 80, "cleared again, then read");
		t.expect(t.P.at(20, 5), 100, "a texture written by a dispatch, then read by a draw");
		t.expect(t.P.at(28, 5), 120, "written again, then read");
	}
	t.frame(0, [&]
	{
		target(drawn, 90);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		which(~0u, drawnIndex, 0);
		dispatch(s.Gather, results);
		target(drawn, 130);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		which(~0u, drawnIndex, 1);
		dispatch(s.Gather, results);
		fillTexture(written, 140);
		which(~0u, writtenIndex, 2);
		dispatch(s.Gather, results);
		kind(0, writtenIndex, -1, 0);
		kind(0, drawnIndex, 0, 1);
	});
	results->downloadFromGPU();
	t.expect(results->getElement(0), 90, "a render target read by a dispatch");
	t.expect(results->getElement(1), 130, "and by the next one, cleared again");
	t.expect(results->getElement(2), 140, "a texture written by a dispatch, then read by one");
	t.expect(t.P.at(L, 5), 140, "and by the draw behind it");
	t.expect(t.P.at(R, 5), 130, "beside the render target");

	// The read comes first, then the texture changes: the draw keeps what it saw.
	t.frame(0, [&]
	{
		kind(0, drawnIndex, -1, 0);
		target(drawn, 20);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		kind(0, drawnIndex, 0, 1);
	});
	t.expect(t.P.at(L, 5), 130, "read, then drawn to: as it was");
	t.expect(t.P.at(R, 5), 20, "and as it is");
	const u32 texel = 0xff989898;
	const STextureRegion one(1, 1, 1, 1);
	t.frame(0, [&]
	{
		kind(0, drawnIndex, -1, 0);
		t.On->updateTextureRegion(drawn, one, &texel);
		kind(0, drawnIndex, 0, 1);
	});
	t.expect(t.P.at(L, 5), 20, "read, then a texel uploaded: as it was");
	t.expect(t.P.at(R, 5), 0x98, "and as it is");
	ITexture* const copied = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessCopied", ECF_A8R8G8B8);
	const u32 copiedIndex = index(copied);
	t.frame(0, [&]
	{
		target(copied, 40);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		kind(0, copiedIndex, -1, 0);
		t.On->copyTextureRegion(copied, one, drawn, one);
		kind(0, copiedIndex, 0, .5f);
		kind(0, drawnIndex, .5f, 1);
	});
	t.expect(t.P.at(L, 5), 40, "read, then copied to: as it was");
	t.expect(t.P.at(18, 5), 0x98, "and as it is");
	t.expect(t.P.at(29, 5), 0x98, "the source of the copy");
	setTexture(copied, 0x98);

	// Bound for output and indexed, but not read by that draw.
	t.frame(0, [&]
	{
		target(drawn, 10);
		kind(0, copiedIndex, -1, 1);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		kind(0, drawnIndex, -1, 1);
	});
	t.expect(t.P.at(L, 5), 0x98, "a bindless draw into a target that has an index itself");

	// ---- multisampled targets and depth
	if (ITexture* const samples = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessSamples", ECF_A8R8G8B8, 4, 0, 1))
	{
		const u32 samplesIndex = index(samples);
		check(samplesIndex != ~0u, "a multisampled target has an index");
		t.frame(0, [&]
		{
			target(samples, 30);
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			kind(0, samplesIndex, -1, 0);
			target(samples, 170);
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			kind(0, samplesIndex, 0, 1);
		});
		t.expect(t.P.at(L, 5), 30, "a multisampled target, averaged");
		t.expect(t.P.at(R, 5), 170, "drawn to and averaged again");
		d->removeTexture(samples);
	}
	ITexture* const depth = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessDepth", ECF_D32);
	const u32 depthIndex = index(depth);
	check(depthIndex != ~0u, "a depth texture has an index");
	t.frame(0, [&]
	{
		t.On->setRenderTarget(drawn, true, true, SColor(255, 0, 0, 0), depth);
		SMaterial m = flat(s.Flat);
		m.ZBuffer = ECFN_ALWAYS;
		m.ZWriteEnable = true;
		t.rect(m, 0, -1, 1, .5f);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		kind(4, depthIndex, -1, 1);
	});
	t.expect(t.P.at(L, 5), 128, "a depth texture drawn to, then read");
	if (d->queryFeature(EVDF_READ_ONLY_DEPTH))
	{
		SRenderPassDesc readOnly = passOf(passTarget(t.Target));
		readOnly.DepthStencil = passTarget(depth);
		readOnly.ReadOnlyDepth = readOnly.ReadOnlyStencil = true;
		t.frame(0, [&]
		{
			t.On->setRenderPass(readOnly);
			kind(0, copiedIndex, -1, 0);
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			kind(4, depthIndex, 0, 1);
		});
		t.expect(t.P.at(L, 5), 0x98, "a bindless draw while a depth texture with an index is bound read only");
		t.expect(t.P.at(R, 5), 128, "which is read behind the pass");
	}
	d->removeTexture(depth);

	// ---- views
	ITexture* const chain = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessChain", ECF_A8R8G8B8, 0u, true);
	ITexture* levels[4];
	u32 levelIndex[5];
	bool apart = true;
	for (u32 mip = 0; mip < 4; ++mip)
	{
		levels[mip] = d->createTextureView(chain, viewOf(ETT_2D, mip, 1));
		levelIndex[mip] = index(levels[mip]);
	}
	for (u32 round = 0; round < 2; ++round)
	{
		const u32 grey = 160 + round * 80;
		if (round)
			levelIndex[4] = index(chain); // the second round with an index for all of it too
		t.frame(0, [&]
		{
			t.On->setRenderPass(passOf(passTarget(chain, 0, 0, grey)));
			for (u32 mip = 1; mip < 4; ++mip)
			{
				t.On->setRenderPass(passOf(passTarget(chain, mip, 0, 7)));
				which(0, levelIndex[mip - 1]);
				t.rect(flat(s.Half), 0);
			}
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			for (u32 mip = 0; mip < 4; ++mip)
				kind(0, levelIndex[mip], mip * .5f - 1, mip * .5f - .5f);
		});
		for (u32 mip = 0; mip < 4; ++mip)
			t.expect(t.P.at(3 + mip * 8, 5), grey >> mip, "a mip drawn from the one above, both by the index of their views");
	}
	for (u32 a = 0; a < 5; ++a)
		for (u32 b = 0; b < a; ++b)
			apart = apart && levelIndex[a] != ~0u && levelIndex[a] != levelIndex[b];
	check(apart, "a texture and its views have an index each");
	t.frame(0, [&] { kind(0, levelIndex[4], -1, 0); which(~0u, levelIndex[1], 7); dispatch(s.Gather, results); });
	t.expect(t.P.at(L, 5), 240, "the texture itself");
	for (ITexture* level : levels)
		level->drop();
	ITexture* const slice = d->createTextureView(s.Slices, viewOf(ETT_2D, 0, 1, 2));
	t.frame(0, [&] { kind(0, index(slice), -1, 0); kind(1, index(s.Slices), 0, 1); });
	t.expect(t.P.at(L, 5), 71, "one slice of an array, as a plain texture");
	t.expect(t.P.at(R, 5), 70, "beside the array itself");
	slice->drop();
	d->removeTexture(chain);

	// ---- buffers
	const u32 smallIndex = index(small);
	t.frame(0, [&]
	{
		gAmount = 40;
		dispatch(s.Add, small);
		value(small, -1, 0);
		dispatch(s.Add, small);
		value(small, 0, 1);
		which(smallIndex, ~0u, 0, 3);
		dispatch(s.Gather, results);
		dispatch(s.Add, small);
	});
	results->downloadFromGPU();
	t.expect(t.P.at(L, 5), 60, "a buffer written by a dispatch, then read by a draw");
	t.expect(t.P.at(R, 5), 100, "written again, then read");
	t.expect(results->getElement(0), 100, "and read by a dispatch");
	small->downloadFromGPU();
	t.expect(small->getElement(3), 140, "written once more");
	small->SetElement(3, 25);
	small->setDirty();
	t.frame(0, [&] { value(small, -1, 0); });
	t.expect(t.P.at(L, 5), 25, "changed on the CPU");

	BufU32* grown = bufMake({ 0, 0, 0, 35 });
	const u32 grownIndex = index(grown);
	t.frame(0, [&]
	{
		value(grown, -1, 0);
		grown->set_used(5000);
		for (u32 i = 0; i < 5000; ++i)
			grown->SetElement(i, i == 3 ? 45 : i == 4500 ? 55 : 0);
		grown->setDirty();
		value(grown, 0, .5f);
		which(index(grown), 4500 * 4);
		t.rect(flat(s.Value), 0, .5f, 1);
	});
	check(t.On->getBindlessIndex(grown) == grownIndex, "a bigger buffer keeps its index", t.On->getBindlessIndex(grown), grownIndex);
	t.expect(t.P.at(L, 5), 35, "a buffer before it got bigger");
	t.expect(t.P.at(20, 5), 45, "and after");
	t.expect(t.P.at(28, 5), 55, "in its new part");
	t.frame(0, [&]
	{
		which(grownIndex, ~0u, 5, 4500);
		dispatch(s.Gather, results);
		which(smallIndex, copiedIndex, 6, 3);
		dispatch(s.Gather, results);
	});
	results->downloadFromGPU();
	t.expect(results->getElement(5), 55, "its new part in a dispatch");
	t.expect(results->getElement(6), 25 + 0x98, "a buffer and a texture in one dispatch");
	t.frame(0, [&]
	{
		which(grownIndex, 4500 * 4);
		t.rect(flat(s.Value), 0, -1, 0);
		grown->SetElement(4500, 75);
		grown->setDirtyRange(4500, 1);
		which(index(grown), 4500 * 4);
		t.rect(flat(s.Value), 0, 0, .5f);
		which(index(grown), 3 * 4);
		t.rect(flat(s.Value), 0, .5f, 1);
	});
	// The update of a buffer goes to the GPU before a recording that is still open.
	t.expect(t.P.at(L, 5), t.On == d ? 55 : 75, "a buffer before a range of it is updated");
	t.expect(t.P.at(20, 5), 75, "and after");
	t.expect(t.P.at(28, 5), 45, "beside the range");

	// ---- the arguments of an indirect draw have an index as well
	BufU32* args = bufMake({ 6, 1, 0, 0, 0, 65 }, EHBF_DRAW_INDIRECT_ARGS);
	index(args);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 0);
	t.frame(0, [&]
	{
		which(index(args), 20);
		t.On->setMaterial(flat(s.Value));
		for (u32 i = 0; i < 2; ++i)
		{
			SIndirectDraw draw;
			draw.Arguments = args;
			draw.MaxDrawCount = 1;
			t.On->drawMeshBufferIndirect(quad, draw);
		}
	});
	t.expect(t.P.at(L, 5), 65, "an indirect draw reads its own arguments by index");
	quad->drop();

	// ---- one call draws the meshes a compute shader has picked, each with its own texture
	if (d->queryFeature(EVDF_INDIRECT_COUNT))
	{
		const u32 meshes = 256;
		Mesh* scene = new Mesh(d->getVertexDescriptor(0));
		for (u32 n = 0; n < meshes; ++n)
		{
			const f32 x = (n % 16) / 8.f - 1, y = 1 - (n / 16) / 8.f, size = 1 / 8.f;
			const S3DVertex corners[4] = { S3DVertex(x, y - size, .5f, (f32)n, 0, 0, SColor(~0u), 0, 1),
				S3DVertex(x, y, .5f, (f32)n, 0, 0, SColor(~0u), 0, 0), S3DVertex(x + size, y, .5f, (f32)n, 0, 0, SColor(~0u), 1, 0),
				S3DVertex(x + size, y - size, .5f, (f32)n, 0, 0, SColor(~0u), 1, 1) };
			for (const S3DVertex& v : corners)
				scene->getVertexBuffer(0)->addVertex(&v);
			for (const u32 corner : { 0, 1, 2, 0, 2, 3 })
				scene->getIndexBuffer()->addIndex(n * 4 + corner);
		}
		const u32 flags = EHBF_COMPUTE_RAW | EHBF_DRAW_INDIRECT_ARGS;
		BufU32 *draws = bufMake({}, flags), *count = bufMake({ 0, 0 }, flags);
		draws->set_used(meshes * 5);
		for (u32 i = 0; i < meshes * 5; ++i)
			draws->SetElement(i, 0);
		bool drawn = false;
		t.frame(0, [&]
		{
			t.On->setMaterial(flat(s.Cull));
			t.On->bindComputeBuffer(0, draws, EHBT_COMPUTE);
			t.On->bindComputeBuffer(1, count, EHBT_COMPUTE);
			t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			t.On->unbindComputeResources();
			which(index(s.List));
			t.On->setMaterial(flat(s.Scene));
			SIndirectDraw draw;
			draw.Arguments = draws;
			draw.Count = count;
			draw.CountOffset = 4;
			draw.MaxDrawCount = meshes;
			drawn = t.On->drawMeshBufferIndirect(scene, draw);
		});
		t.expectTrue(drawn, "a draw count of the GPU with bindless textures accepted");
		u32 differ = 0;
		for (u32 y = 0; y < 32; ++y)
			for (u32 x = 0; x < 32; ++x)
			{
				const u32 n = y / 2 * 16 + x / 2, want = n % 3 == 2 ? 0 : SBindlessScene::drawn(n);
				differ += memcmp(t.P.Data[y][x], &want, 3) != 0;
			}
		t.expectTrue(differ == 0, "one call draws 171 meshes with a texture each, picked and counted by the GPU", differ, 0);
		scene->drop();
		draws->drop();
		count->drop();
	}
	else
		printf("SKIP: many meshes with their own textures in one call, no EVDF_INDIRECT_COUNT\n");

	// ---- an index that comes in the middle, of what was used before
	ITexture* const late = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "bindlessLate", ECF_A8R8G8B8);
	t.frame(0, [&]
	{
		kind(0, copiedIndex, -1, 0);
		target(late, 75);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		kind(0, index(late), 0, 1);
	});
	t.expect(t.P.at(R, 5), 75, "an index asked for between two draws");
	d->removeTexture(late);

	d->removeTexture(drawn);
	d->removeTexture(written);
	d->removeTexture(copied);
	small->drop();
	bound->drop();
	grown->drop();
	args->drop();
	results->drop();
}

//! Textures and buffers that come and go while the GPU is some frames behind.
static void bindlessReuse(SStateTest& t, const SBindlessScene& s)
{
	video::IVideoDriver* const d = t.D;
	const core::dimension2d<u32> size(32, 32);
	const u32 frames = 40;
	std::vector<video::ITexture*> targets;
	std::vector<u32> indices;
	u32 highest = 0;
	bool all = true;
	for (u32 i = 0; i < frames; ++i)
	{
		targets.push_back(d->addRenderTargetTexture(size, "bindlessReuse", video::ECF_A8R8G8B8));
		video::ITexture* const texture = d->addTexture(core::dimension2d<u32>(4, 4), "bindlessShort", video::ECF_A8R8G8B8);
		setTexture(texture, 100 + i);
		const u32 index = d->getBindlessIndex(texture);
		all = all && index != ~0u;
		indices.push_back(index);
		highest = core::max_(highest, index);
		t.Used = 0;
		t.Device->run();
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		d->setRenderTarget(targets[i], true, true, video::SColor(0));
		which(0, index);
		for (u32 k = 0; k < 20; ++k)
			t.rect(flat(s.Kinds), 0);
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		d->endScene();
		d->removeTexture(texture);
	}
	check(all, "an index for each");
	bool again = false;
	for (u32 i = 0; i < frames; ++i)
	{
		for (u32 k = 0; k < i; ++k)
			again = again || indices[k] == indices[i];
		const long got = texel(targets[i]);
		if (!close(got, 100 + i))
			check(false, "a texture destroyed after the frame that read it", got, 100 + i);
		d->removeTexture(targets[i]);
	}
	check(again && highest < BindlessTextures + frames, "their indices come back once the GPU is done", highest);
}

//! Bindless dispatches on the compute queue, beside graphics work with the same textures and buffers.
static void bindlessQueue(SStateTest& t, const SBindlessScene& s, bool drawnTo)
{
	using namespace video;
	IVideoDriver* const d = t.D;
	const core::dimension2d<u32> size(32, 32);
	ITexture* const texture = drawnTo ? d->addRenderTargetTexture(size, "bindlessQueue", ECF_A8R8G8B8) :
		d->addUAVTexture(size, "bindlessQueue", ECF_A32B32G32R32F);
	BufU32* out = bufMake({ 0, 0, 0, 0, 0, 0, 0, 0 });
	BufU32* in = bufMake({ 0, 0, 0, 1 });
	const u32 textureIndex = d->getBindlessIndex(texture), inIndex = d->getBindlessIndex(in), outIndex = d->getBindlessIndex(out);
#ifdef _DEBUG
	const u32 turns = 200000;
#else
	const u32 turns = 1000000;
#endif
	auto dispatch = [&](s32 type, scene::IComputeBuffer* target)
	{
		d->setMaterial(flat(type));
		d->bindComputeBuffer(0, target, EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	auto clear = [&](u32 grey)
	{
		if (!drawnTo)
		{
			gAmount = grey;
			d->setMaterial(flat(s.Fill));
			d->bindComputeTexture(0, texture, true);
			d->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
			d->unbindComputeResources();
			return;
		}
		d->setRenderTarget(texture, true, true, SColor(255, grey, grey, grey));
		d->setRenderTarget(t.Target, false, false, SColor(0));
	};
	u64 ticket = 0;
	t.frame(0, [&]
	{
		clear(50);
		check(d->beginQueue(EGQ_COMPUTE), "beginQueue()");
		which(inIndex, textureIndex, 0, turns);
		dispatch(s.Slow, out);
		ticket = d->endQueue();
		// Both change while the job is still reading.
		clear(90);
		gAmount = 5;
		dispatch(s.Add, in);
		which(0, textureIndex);
		t.rect(flat(s.Kinds), 0, -1, 0);
		// And the job writes what this draw reads by index.
		which(outIndex, 0);
		t.rect(flat(s.Value), 0, 0, 1);
	});
	check(ticket != 0 && d->waitForTicket(ticket), "a ticket for it");
	check(t.P.at(5, 5) == 90, "the draw behind has the new texture", t.P.at(5, 5), 90);
	check(close(t.P.at(26, 5), 51), "and the result of the job", t.P.at(26, 5), 51);
	out->downloadFromGPU();
	check(out->getElement(0) == 51, "the job had both as they were when it was issued", out->getElement(0), 51);
	t.frame(0, [&]
	{
		d->beginQueue(EGQ_COMPUTE);
		which(inIndex, textureIndex, 1, 3);
		dispatch(s.Gather, out);
		gAmount = 7;
		dispatch(s.Add, in);
		which(inIndex, ~0u, 2, 3);
		dispatch(s.Gather, out);
		ticket = d->endQueue();
		which(outIndex, 8);
		t.rect(flat(s.Value), 0, -1, 0);
	});
	check(close(t.P.at(5, 5), 13), "written and read by index within the queue, then drawn", t.P.at(5, 5), 13);
	out->downloadFromGPU();
	check(out->getElement(1) == 96, "a buffer and a texture on the compute queue", out->getElement(1), 96);
	check(out->getElement(2) == 13, "a buffer the queue has written itself", out->getElement(2), 13);
	d->removeTexture(texture);
	out->drop();
	in->drop();
}

//! Threads that take turns in a scene, and one that loads what another one draws.
static void bindlessThreads(SStateTest& t, const SBindlessScene& s)
{
	using namespace video;
	IVideoDriver* const d = t.D;
	const core::dimension2d<u32> size(32, 32);
	auto job = [](const std::function<void()>& work) { std::thread(work).join(); };
	auto drawTexture = [&](u32 index, f32 x) { which(0, index); t.rect(flat(s.Kinds), 0, x, x + .5f); };
	auto drawBuffer = [&](u32 index, f32 x) { which(index, 12); t.rect(flat(s.Value), 0, x, x + .5f); };
	ITexture* const texture = d->addTexture(size, "bindlessTurns", ECF_A8R8G8B8);
	BufU32* const buffer = bufMake({ 0, 0, 0, 35 });
	setTexture(texture, 25);
	const u32 textureIndex = d->getBindlessIndex(texture), bufferIndex = d->getBindlessIndex(buffer);

	// Nothing but the arrays tells that these draws use them.
	t.frame(0, [&]
	{
		job([&]
		{
			drawTexture(textureIndex, -1);
			drawBuffer(bufferIndex, 0);
			setTexture(texture, 125);
			buffer->SetElement(3, 135);
			buffer->setDirty();
			d->getBindlessIndex(buffer);
			drawTexture(textureIndex, -.5f);
			drawBuffer(bufferIndex, .5f);
		});
	});
	t.expect(t.P.at(4, 5), 25, "another thread's turn: a texture before it is changed");
	t.expect(t.P.at(12, 5), 125, "and after");
	t.expect(t.P.at(20, 5), 35, "a buffer before it is changed");
	t.expect(t.P.at(28, 5), 135, "and after");

	// Asking for an index is no turn: the thread that draws keeps its place.
	ITexture* loaded = 0;
	BufU32* numbers = 0;
	u32 loadedIndex = ~0u, numbersIndex = ~0u;
	setTexture(texture, 25);
	t.frame(0, [&]
	{
		drawTexture(textureIndex, -1);
		job([&]
		{
			loaded = d->addTexture(size, "bindlessLoaded", ECF_A8R8G8B8);
			setTexture(loaded, 145);
			loadedIndex = d->getBindlessIndex(loaded);
			numbers = bufMake({ 0, 0, 0, 155 });
			numbersIndex = d->getBindlessIndex(numbers);
		});
		setTexture(texture, 125);
		drawTexture(textureIndex, -.5f);
		drawTexture(loadedIndex, 0);
		drawBuffer(numbersIndex, .5f);
	});
	t.expect(t.P.at(4, 5), 25, "a texture is changed after a loader has asked for an index: before");
	t.expect(t.P.at(12, 5), 125, "and after");
	t.expect(t.P.at(20, 5), 145, "the texture of the loader");
	t.expect(t.P.at(28, 5), 155, "and its buffer");

	// A thread that drew goes on loading beside those that draw.
	const u32 count = 60;
	std::vector<ITexture*> textures(count, (ITexture*)0);
	std::vector<BufU32*> buffers(count, (BufU32*)0);
	std::vector<u32> indices(count * 2, ~0u);
	std::atomic<u32> made(0);
	std::atomic<bool> begin(false), drew(false), hold(true);
	std::thread loader([&]
	{
		while (!begin)
			std::this_thread::yield();
		drawTexture(textureIndex, -1);
		drew = true;
		while (hold)
			std::this_thread::yield();
		for (u32 i = 0; i < count; ++i)
		{
			textures[i] = d->addTexture(size, "bindlessBeside", ECF_A8R8G8B8);
			setTexture(textures[i], 100 + i);
			indices[i * 2] = d->getBindlessIndex(textures[i]);
			buffers[i] = bufMake({ 0, 0, 0, 180 - i });
			indices[i * 2 + 1] = d->getBindlessIndex(buffers[i]);
			made = i + 1;
		}
	});
	u32 wrong = 0, frames = 0;
	while (made < count && frames < 5000)
	{
		++frames;
		u32 last = 0;
		t.frame(0, [&]
		{
			if (!begin)
			{
				begin = true;
				while (!drew)
					std::this_thread::yield();
				d->setRenderTarget(t.Target, false, false, SColor(0));
				hold = false;
			}
			for (u32 i = 0; i < 8; ++i)
			{
				last = made;
				drawTexture(last ? indices[last * 2 - 2] : textureIndex, -.5f);
				if (last)
					drawBuffer(indices[last * 2 - 1], 0);
			}
		});
		if (last)
			wrong += !close(t.P.at(12, 5), 99 + last) || !close(t.P.at(20, 5), 181 - last);
	}
	loader.join();
	check(wrong == 0, "what a loader makes is read by index at once", wrong);
	t.frame(0, [&]
	{
		for (u32 i = 0; i < 32; ++i)
		{
			const u32 n = i + count - 32;
			which(i & 1 ? indices[n * 2 + 1] : 0, i & 1 ? 12 : indices[n * 2]);
			t.rect(flat(i & 1 ? s.Value : s.Kinds), 0, i / 16.f - 1, (i + 1) / 16.f - 1);
		}
	});
	for (u32 i = 0; i < 32; ++i)
		wrong += !close(t.P.at(i, 5), i & 1 ? 180 - (i + count - 32) : 100 + i + count - 32);
	check(wrong == 0, "and in the frames after that", wrong);

	for (u32 i = 0; i < count; ++i)
	{
		d->removeTexture(textures[i]);
		buffers[i]->drop();
	}
	d->removeTexture(texture);
	d->removeTexture(loaded);
	buffer->drop();
	numbers->drop();
}

static void bindlessChecks(video::E_DRIVER_TYPE type, bool shaderModel6)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	params.PreferShaderModel6 = shaderModel6;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, shaderModel6 ? "device, shader model 6" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);

	SWhich* callback = new SWhich();
	auto material = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, video::EMT_SOLID,
			0, 0, video::EGSL_DEFAULT);
	};
	const core::dimension2d<u32> size(32, 32);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::ITexture* const plain = d->addTexture(size, "bindlessPlain", video::ECF_A8R8G8B8);
	setTexture(plain, 90);
	BufU32* small = bufMake({ 1, 2, 3, 4 });

	if (!d->queryFeature(video::EVDF_BINDLESS))
	{
		check(type == video::EDT_DIRECT3D11 || type == video::EDT_VULKAN, "Direct3D 12 has EVDF_BINDLESS");
		check(d->getBindlessIndex(plain) == ~0u, "without EVDF_BINDLESS: no index for a texture");
		check(d->getBindlessIndex(small) == ~0u, "without EVDF_BINDLESS: nor for a buffer");
		if (video::IVideoDriver* ctx = d->createDeferredContext())
		{
			check(!ctx->queryFeature(video::EVDF_BINDLESS) && ctx->getBindlessIndex(plain) == ~0u, "nor in a deferred context");
			ctx->drop();
		}
		check(material(kBindlessKinds) < 0, "a shader with the include is refused");
		if (type != video::EDT_DIRECT3D11)
			printf("SKIP: everything else, no EVDF_BINDLESS on this device\n");
		callback->drop();
		small->drop();
		validationCheck(d);
		device->drop();
		return;
	}

	SBindlessScene s;
	s.Many = material(kBindlessMany);
	s.Kinds = material(kBindlessKinds);
	s.Half = material(kBindlessHalf);
	s.Cube = material(kBindlessCube);
	s.Beside = material(kBindlessBeside);
	s.Value = material(kBindlessValue);
	s.Flat = material(kFlat);
	s.Textured = material(kTextured);
	s.ManyCompute = gpu->addComputeShader(kBindlessManyCompute, "main", video::ECST_CS_5_0, callback);
	s.Gather = gpu->addComputeShader(kBindlessGather, "main", video::ECST_CS_5_0, callback);
	s.Scene = material(kBindlessScene);
	s.Cull = gpu->addComputeShader(kBindlessCull);
	s.Slow = gpu->addComputeShader(kBindlessSlow, "main", video::ECST_CS_5_0, callback);
	SAmount* amount = new SAmount();
	s.Fill = gpu->addComputeShader(kFillTexture, "main", video::ECST_CS_5_0, amount);
	s.Add = gpu->addComputeShader(kAdd, "main", video::ECST_CS_5_0, amount);
	amount->drop();
	callback->drop();
	const bool made = s.Many >= 0 && s.Kinds >= 0 && s.Half >= 0 && s.Cube >= 0 && s.Beside >= 0 && s.Value >= 0 && s.ManyCompute >= 0 &&
		s.Gather >= 0 && s.Slow >= 0 && s.Fill >= 0 && s.Add >= 0;
	check(made, "materials and kernels");
	if (!made)
	{
		device->drop();
		return;
	}
	s.Plain = plain;

	auto images = [&](u32 count, u32 grey)
	{
		core::array<video::IImage*> result;
		for (u32 i = 0; i < count; ++i)
		{
			result.push_back(d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8)));
			result[i]->fill(video::SColor(255, grey + i, grey + i, grey + i));
		}
		return result;
	};
	auto array = [&](u32 count, u32 grey, video::E_TEXTURE_TYPE kind, const char* name)
	{
		core::array<video::IImage*> parts = images(count, grey);
		video::ITexture* const texture = d->addTextureArray(parts, kind, name);
		for (u32 i = 0; i < count; ++i)
			parts[i]->drop();
		return texture;
	};
	s.Slices = array(3, 69, video::ETT_2D_ARRAY, "bindlessSlices");
	s.Volume = array(3, 70, video::ETT_3D, "bindlessVolume");
	s.Faces = array(6, 30, video::ETT_CUBE, "bindlessFaces");

	s.List = new BufU32();
	s.List->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	s.List->setHardwareMappingHint(scene::EHM_DYNAMIC);
	s.List->set_used(1024);
	bool all = true;
	std::vector<bool> taken(4096);
	for (u32 n = 0; n < 1024; ++n)
	{
		if (n >= BindlessTextures)
		{
			s.List->SetElement(n, ~0u);
			continue;
		}
		video::ITexture* const texture = d->addTexture(core::dimension2d<u32>(4, 4), "bindlessOne", video::ECF_A8R8G8B8);
		setTexels(texture, SBindlessScene::color(n));
		const u32 index = d->getBindlessIndex(texture);
		all = all && index < taken.size() && !taken[index];
		if (all)
			taken[index] = true;
		s.List->SetElement(n, index);
		s.Textures.push_back(texture);
	}
	check(all, "1000 textures, each with an index of its own");
	check(d->getBindlessIndex(s.Textures[7]) == s.List->getElement(7), "the same index when asked again");

	// ---- refusals
	check(d->getBindlessIndex((video::ITexture*)0) == ~0u, "refused: no texture");
	check(d->getBindlessIndex((scene::IComputeBuffer*)0) == ~0u, "refused: no buffer");
	BufU32* none = bufMake({});
	check(d->getBindlessIndex(none) == ~0u, "refused: an empty buffer");
	none->drop();
	if (video::ITexture* const cubes = array(12, 30, video::ETT_CUBE_ARRAY, "bindlessCubes"))
		check(d->getBindlessIndex(cubes) == ~0u, "refused: a cube array");
	if (d->queryTextureFormat(video::ECF_R32_UINT, video::EFU_UNORDERED_ACCESS))
		check(d->getBindlessIndex(d->addUAVTexture(size, "bindlessInteger", video::ECF_R32_UINT)) == ~0u, "refused: an integer format");
	if (video::ITexture* const depth = d->addRenderTargetTexture(size, "bindlessDepthSamples", video::ECF_D32, 4, 0, 1))
		check(d->getBindlessIndex(depth) == ~0u, "refused: a multisampled depth texture");
	if (d->queryFeature(video::EVDF_TRANSIENT_TARGETS))
	{
		core::array<video::STransientTarget> wanted;
		core::array<video::ITexture*> sharing;
		wanted.push_back(video::STransientTarget());
		wanted[0].Size = size;
		wanted.push_back(wanted[0]);
		check(d->addTransientTargets(wanted, sharing) && d->getBindlessIndex(sharing[0]) == ~0u, "refused: a target that shares its memory");
	}
	video::ITexture* const samples = d->addRenderTargetTexture(size, "bindlessSamplesApart", video::ECF_A8R8G8B8, 4u);
	check(samples && samples->getNumMultiSamples() == 4, "a texture with samples");
	check(samples && d->getBindlessIndex(samples) == ~0u, "refused: a texture whose samples are read one by one");

	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(size, "bindless", video::ECF_A8R8G8B8);
	bindlessDrawing(test, s);
	bindlessReuse(test, s);
	bindlessThreads(test, s);
	bindlessQueue(test, s, true);
	bindlessQueue(test, s, false);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		check(ctx->queryFeature(video::EVDF_BINDLESS), "deferred: EVDF_BINDLESS");
		check(ctx->getBindlessIndex(s.Textures[7]) == s.List->getElement(7), "deferred: the same indices");
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		bindlessDrawing(test, s);

		// Recorded first, changed afterwards, executed last.
		video::ITexture* const later = d->addRenderTargetTexture(size, "bindlessLater", video::ECF_A8R8G8B8);
		const u32 laterIndex = d->getBindlessIndex(later);
		test.Control->beginRecording();
		ctx->setRenderTarget(test.Target, true, true, video::SColor(0));
		which(0, laterIndex);
		test.Used = 0;
		test.rect(flat(s.Kinds), 0);
		ctx->setRenderTarget(later, true, true, video::SColor(255, 160, 160, 160));
		ctx->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		device->run();
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		d->setRenderTarget(later, true, true, video::SColor(255, 110, 110, 110));
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		d->executeDeferredContext(test.Control);
		const long got = texel(test.Target), after = texel(later);
		d->endScene();
		test.Control->waitForCompletion();
		check(close(got, 110), "a recording sees what was drawn before it is executed", got, 110);
		check(close(after, 160), "and draws to it itself afterwards", after, 160);

		// Bound by the driver all along while the recording reads it.
		test.Control->beginRecording();
		ctx->setRenderTarget(test.Target, true, true, video::SColor(0));
		which(0, laterIndex);
		test.rect(flat(s.Kinds), 0);
		ctx->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		device->run();
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		d->setRenderTarget(later, true, true, video::SColor(255, 60, 60, 60));
		d->executeDeferredContext(test.Control);
		test.On = d;
		test.rect(flat(s.Flat), 200, 0, 1);
		test.On = ctx;
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		const long read = texel(test.Target), left = texel(later), right = texel(later, 26);
		d->endScene();
		test.Control->waitForCompletion();
		check(close(read, 60), "a recording reads what is bound for output outside of it", read, 60);
		check(close(left, 60) && close(right, 200), "which is drawn to afterwards", right, 200);
		ctx->drop();
		test.On = d;
		test.Control = 0;
	}

	// What it costs, of use in a release build only.
#ifdef _DEBUG
	const u32 draws = 100;
#else
	const u32 draws = 3000;
#endif
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 100);
	video::SMaterial tex = flat(s.Textured);
	tex.setTexture(0, plain);
	which(0, d->getBindlessIndex(plain));
	const struct { video::SMaterial M; const char* What; } costs[] =
	{
		{ flat(s.Flat), "without a texture" }, { tex, "with a texture of the material" }, { flat(s.Kinds), "with a texture by index" }
	};
	for (const auto& cost : costs)
		for (const u32 count : { 1u, draws })
		{
			double best = 1e9;
			for (u32 round = 0; round < 8; ++round)
			{
				device->run();
				d->beginScene(true, true, video::SColor(255, 0, 0, 0));
				d->setRenderTarget(test.Target, true, true, video::SColor(0));
				const auto start = std::chrono::steady_clock::now();
				for (u32 i = 0; i < count; ++i)
				{
					d->setMaterial(cost.M);
					d->drawMeshBuffer(quad);
				}
				best = core::min_(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / count);
				d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
				d->endScene();
			}
			printf("INFO: %.2f us %s %s\n", best, count == 1 ? "the first draw of a frame" : "a draw", cost.What);
		}
	quad->drop();

	d->disableFeature(video::EVDF_BINDLESS);
	check(d->getBindlessIndex(plain) == ~0u && material(kBindlessKinds) < 0, "disableFeature(): refused");
	d->disableFeature(video::EVDF_BINDLESS, false);

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	s.List->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	small->drop(); // its index went with the driver
}

//! A deferred context that copies the calls, of a driver that has no indices.
static void bindlessRefusals()
{
	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_NULL;
	params.LoggingLevel = ELL_NONE;
	IrrlichtDevice* device = createDeviceEx(params);
	video::IVideoDriver* d = device->getVideoDriver();
	BufU32* buffer = bufMake({ 1 });
	check(!d->queryFeature(video::EVDF_BINDLESS) && d->getBindlessIndex(buffer) == ~0u, "null driver: refused");
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		check(ctx->getBindlessIndex(buffer) == ~0u, "null driver: refused in a deferred context");
		ctx->drop();
	}
	buffer->drop();
	device->drop();
}
