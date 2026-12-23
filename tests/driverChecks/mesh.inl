// Mesh and amplification shaders: addMeshShaderMaterial(), dispatchMesh() and dispatchMeshIndirect(). The drawing part
// runs on the driver and again in a deferred context.

// Group g fills the columns (4 pixels wide) g.x + 4 * g.y, the upper half for g.z 0 and the lower one for 1.
#define MESH_QUAD \
	"struct VSOut { float4 pos : SV_Position; float grey : TEXCOORD0; };\n" \
	"static const uint3 two[2] = { uint3(0, 1, 2), uint3(0, 2, 3) };\n" \
	"VSOut corner(uint i, float column, float top, float height, float depth, float grey)\n" \
	"{ VSOut o; o.pos = float4((column + (i >= 2 ? 1 : 0)) * 0.25 - 1, i == 1 || i == 2 ? top : top - height, depth, 1); o.grey = grey; return o; }\n"
#define MESH_PIXEL \
	"cbuffer Pixel : register(b0) { float value; };\n" \
	"float4 psMain(VSOut i) : SV_Target { return ((i.grey + value) / 255.0).xxxx; }\n"
static const char* kMeshColumns = MESH_QUAD
	"cbuffer Place : register(b0) { float value; float depth; float flip; float step; };\n"
	"[outputtopology(\"triangle\")] [numthreads(4, 1, 1)]\n"
	"void msMain(uint3 g : SV_GroupID, uint at : SV_GroupIndex, out vertices VSOut v[4], out indices uint3 t[2])\n"
	"{ SetMeshOutputCounts(4, 2); const uint column = g.x + 4 * g.y;\n"
	"  v[at] = corner(at, column, g.z ? 0 : 1, 1, depth, value + step * column);\n"
	"  if (at < 2) t[at] = flip != 0 ? two[at].xzy : two[at]; }\n";
static const char* kMeshPixel = MESH_QUAD MESH_PIXEL;
// Every stage reads a constant, a buffer and a texture of its own; the constants share a name and a register.
#define MESH_PAYLOAD "struct Payload { uint column[8]; float grey; };\n"
static const char* kMeshAmplify = MESH_PAYLOAD
	"cbuffer Amp : register(b0) { uint value; };\n"
	"Texture2D tex : register(t0);\n"
	"StructuredBuffer<uint> extra : register(t2);\n"
	"groupshared Payload p;\n"
	"[numthreads(1, 1, 1)] void asMain(uint3 g : SV_GroupID)\n"
	"{ uint n = 0; for (uint i = 0; i < 8; ++i) if (value & (1u << i)) p.column[n++] = i;\n"
	"  p.grey = extra[0] + tex.Load(int3(1, 1, 0)).g * 255; DispatchMesh(n, 1, 1, p); }\n";
static const char* kMeshAmplified = MESH_QUAD MESH_PAYLOAD
	"cbuffer Place : register(b0) { float value; };\n"
	"Texture2D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"StructuredBuffer<uint> extra : register(t2);\n"
	"[outputtopology(\"triangle\")] [numthreads(4, 1, 1)]\n"
	"void msMain(uint3 g : SV_GroupID, uint at : SV_GroupIndex, in payload Payload p, out vertices VSOut v[4], out indices uint3 t[2])\n"
	"{ SetMeshOutputCounts(4, 2);\n"
	"  v[at] = corner(at, p.column[g.x], 1, 2, 0.5, p.grey + value + extra[1] + tex.SampleLevel(smp, float2(0.5, 0.5), 0).g * 255);\n"
	"  if (at < 2) t[at] = two[at]; }\n";
static const char* kMeshAmplifiedPixel = MESH_QUAD
	"cbuffer Pixel : register(b0) { float value; };\n"
	"Texture2D tex : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"StructuredBuffer<uint> extra : register(t2);\n"
	"float4 psMain(VSOut i) : SV_Target { return ((i.grey + value + extra[2]) / 255.0 + tex.Sample(smp, float2(0.5, 0.5)).g).xxxx; }\n";
// One group of eight columns, each with a grey for the primitive; every third is culled. A single thread, since
// llvmpipe cannot compile an SV_CullPrimitive that differs between the threads.
#define MESH_PRIMITIVE \
	"[outputtopology(\"triangle\")] [numthreads(1, 1, 1)]\n" \
	"void msMain(out vertices VSOut v[32], out primitives Prim p[16], out indices uint3 t[16])\n" \
	"{ SetMeshOutputCounts(32, 16); for (uint i = 0; i < 32; ++i) v[i] = corner(i % 4, i / 4, 1, 2, 0.5, 1);\n" \
	"  for (uint k = 0; k < 16; ++k)\n" \
	"  { t[k] = two[k % 2] + 4 * (k / 2); p[k].tone = 20 * (k / 2) + 10; p[k].shade = 3; p[k].culled = k / 2 % 3 == 2; } }\n"
static const char* kMeshPrimitive = MESH_QUAD
	"struct Prim { nointerpolation uint tone : COLOR1; nointerpolation float shade : TEXCOORD3; bool culled : SV_CullPrimitive; };\n" MESH_PRIMITIVE
	"struct PSIn { float4 pos : SV_Position; float grey : TEXCOORD0; nointerpolation uint tone : COLOR1; nointerpolation float shade : TEXCOORD3; };\n"
	"float4 psMain(PSIn i) : SV_Target { return ((i.tone + i.shade + i.grey) / 255.0).xxxx; }\n"
	"struct PSOther { nointerpolation float shade : TexCoord3; float4 pos : SV_Position; nointerpolation uint tone : COLOR1; float grey : TEXCOORD; };\n"
	"float4 psOther(PSOther i) : SV_Target { return ((i.tone + 2 * i.shade + i.grey) / 255.0).xxxx; }\n"
	"float4 psMissing(float4 pos : SV_Position, float2 what : TEXCOORD5) : SV_Target { return what.xxxx; }\n";
static const char* kMeshSlices = MESH_QUAD
	"struct Prim { uint slice : SV_RenderTargetArrayIndex; };\n"
	"[outputtopology(\"triangle\")] [numthreads(8, 1, 1)]\n"
	"void msMain(uint at : SV_GroupIndex, out vertices VSOut v[8], out primitives Prim p[4], out indices uint3 t[4])\n"
	"{ SetMeshOutputCounts(8, 4); v[at] = corner(at % 4, 4 * (at / 4), 1, 2, 0.5, 60 + 100 * (at / 4));\n"
	"  if (at < 4) { t[at] = two[at % 2] + 4 * (at / 2); p[at].slice = at / 2; } }\n"
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n";
static const char* kMeshSliceRead = VS_FLAT
	"Texture2DArray slices : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return slices.Load(int4(i.pos.xy, i.pos.y < 16 ? 0 : 1, 0)); }\n";
static const char* kMeshRecords =
	"RWByteAddressBuffer args : register(u0);\n"
	"RWByteAddressBuffer count : register(u1);\n"
	"[numthreads(4, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ args.Store4(16 + 16 * id.x, uint4(id.x + 1, 1, 1, 999)); if (!id.x) { count.Store(0, 77); count.Store(4, 2); count.Store(8, 100); count.Store(12, 0); } }\n";

// The meshlet mesh, and the same triangles with an index buffer.
#define MESH_SURFACE \
	"struct Surface { precise float4 pos : SV_Position; float3 n : NORMAL; float2 uv : TEXCOORD0; };\n" \
	"cbuffer Place : register(b0) { float4x4 place; };\n" \
	"Surface surface(float3 pos, float3 n, float2 uv) { Surface o; o.pos = mul(float4(pos, 1.0), place); o.n = n; o.uv = uv; return o; }\n"
static const char* kMeshIndexed = MESH_SURFACE
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"Surface vsMain(VSIn i) { return surface(i.pos, i.n, i.uv); }\n"
	"float4 psMain(Surface i) : SV_Target { return float4(i.n * 0.4 + 0.5, i.uv.x); }\n";
static const char* kMeshMeshlets = MESH_SURFACE
	"struct Point { float3 pos; float3 n; float2 uv; };\n"
	"struct Meshlet { uint firstPoint; uint points; uint firstTriangle; uint triangles; };\n"
	"StructuredBuffer<Point> vertexBuffer : register(t1);\n"
	"StructuredBuffer<Meshlet> meshlets : register(t2);\n"
	"StructuredBuffer<uint> pointList : register(t3);\n"
	"StructuredBuffer<uint> triangleList : register(t4);\n"
	"ByteAddressBuffer visible : register(t5);\n"
	"[outputtopology(\"triangle\")] [numthreads(64, 1, 1)]\n"
	"void msMain(uint group : SV_GroupID, uint at : SV_GroupIndex, out vertices Surface v[64], out indices uint3 t[124])\n"
	"{ const Meshlet m = meshlets[visible.Load(4 * group)]; SetMeshOutputCounts(m.points, m.triangles);\n"
	"  if (at < m.points) { const Point p = vertexBuffer[pointList[m.firstPoint + at]]; v[at] = surface(p.pos, p.n, p.uv); }\n"
	"  for (uint i = at; i < m.triangles; i += 64)\n"
	"  { const uint c = triangleList[m.firstTriangle + i]; t[i] = uint3(c & 255, (c >> 8) & 255, c >> 16); } }\n";
// Keeps two meshlets of three.
static const char* kMeshChoose =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWByteAddressBuffer args : register(u0);\n"
	"RWByteAddressBuffer visible : register(u1);\n"
	"RWByteAddressBuffer count : register(u2);\n"
	"[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint at; if (id.x < amount && id.x % 3 != 1) { args.InterlockedAdd(12, 1, at); visible.Store(4 * at, id.x); count.InterlockedMax(4, 1, at); }\n"
	"  if (!id.x) args.Store2(16, uint2(1, 1)); }\n";

// The same buffer and texture in every stage, by index.
static const char* kMeshBindless = "#include \"IrrBindless.hlsl\"\n" MESH_QUAD MESH_PAYLOAD
	"uint number(uint at) { return IrrBuffers[BUFFER].Load(4 * at) + round(IrrTextures2D[TEXTURE].Load(int3(1, 1, 0)).g * 255); }\n"
	"groupshared Payload p;\n"
	"[numthreads(1, 1, 1)] void asMain() { p.column[0] = 1; p.column[1] = 2; p.grey = number(0); DispatchMesh(2, 1, 1, p); }\n"
	"[outputtopology(\"triangle\")] [numthreads(4, 1, 1)]\n"
	"void msMain(uint3 g : SV_GroupID, uint at : SV_GroupIndex, in payload Payload p, out vertices VSOut v[4], out indices uint3 t[2])\n"
	"{ SetMeshOutputCounts(4, 2); v[at] = corner(at, p.column[g.x], 1, 2, 0.5, p.grey + number(1)); if (at < 2) t[at] = two[at]; }\n"
	"float4 psMain(VSOut i) : SV_Target { return ((i.grey + number(2)) / 255.0).xxxx; }\n";

struct SMeshPoint { core::vector3df Pos, Normal; core::vector2df Uv; };
struct SMeshlet { u32 FirstPoint, Points, FirstTriangle, Triangles; };

//! The same names for every stage: which value arrives shows whose constant it is.
struct SMeshConstants : public video::IShaderConstantSetCallBack
{
	f32 Value = 0, Depth = .5f, Flip = 0, Step = 0, PixelValue = 0;
	u32 Mask = 0;
	s32 UserData = 0;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32 userData)
	{
		UserData = userData;
		s->setVertexShaderConstant(s->getVertexShaderConstantID("value"), &Value, 1);
		const f32* const more[3] = { &Depth, &Flip, &Step };
		const char* const names[3] = { "depth", "flip", "step" };
		for (u32 i = 0; userData == 7 && i < 3; ++i)
			s->setVertexShaderConstant(s->getVertexShaderConstantID(names[i]), more[i], 1);
		if (userData == 8)
			s->setHullShaderConstant(s->getHullShaderConstantID("value"), &Mask, 1);
		s->setPixelShaderConstant(s->getPixelShaderConstantID("value"), &PixelValue, 1);
	}
};

struct SMeshMaterials
{
	s32 Columns, ColumnsAdd, Amplified, Primitive, PrimitiveOther, Slices, SliceRead, Flat, Textured, Indexed, Meshlets, Records, Choose;
};

struct SMeshTest : public SStateTest
{
	SMeshMaterials M;
	SMeshConstants* Constants;
	SPlace* Place;
	video::ITexture *Image, *Array, *Samples, *Large;
	scene::ComputeBuffer<u32>* Extra;
	SCacheLog* Log;

	void expectTrue(bool ok, const char* what, long got = 0, long want = 1)
	{
		char text[160];
		sprintf_s(text, "%s%s", Prefix, what);
		check(ok, text, got, want);
	}
	//! The grey of the columns from the left.
	void columns(std::initializer_list<long> want, const char* what, u32 y = 5)
	{
		u32 x = 2;
		for (const long grey : want)
		{
			char text[160];
			sprintf_s(text, "%s, column %u", what, x / 4);
			expect(P.at(x, y), grey, text);
			x += 4;
		}
	}
	bool mesh(const video::SMaterial& m, u32 x, u32 y = 1, u32 z = 1, f32 value = 100, f32 depth = .5f, f32 step = 0)
	{
		Constants->Value = value;
		Constants->Depth = depth;
		Constants->Step = step;
		On->setMaterial(m);
		return On->dispatchMesh(core::vector3d<u32>(x, y, z));
	}
	void compute(s32 type, std::initializer_list<DrawBuffer*> buffers)
	{
		On->setMaterial(flat(type));
		u32 slot = 0;
		for (DrawBuffer* buffer : buffers)
			On->bindComputeBuffer(slot++, buffer, video::EHBT_COMPUTE);
		On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		On->unbindComputeResources();
		On->computeBarrierAll();
	}
	//! What a frame leaves in Large.
	template<class T> std::vector<u32> picture(const T& draw)
	{
		const u32 side = Large->getSize().Width;
		std::vector<u32> texels(side * side);
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		if (Control)
			Control->beginRecording();
		On->setRenderTarget(Large, true, true, video::SColor(0));
		draw();
		On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		if (Control)
			D->executeDeferredContext(Control);
		const u8* p = static_cast<const u8*>(Large->lock(video::ETLM_READ_ONLY));
		for (u32 y = 0; p && y < side; ++y)
			memcpy(&texels[y * side], p + y * Large->getPitch(), side * 4);
		Large->unlock();
		D->endScene();
		if (Control)
			Control->waitForCompletion();
		return texels;
	}
};

static void meshColumns(SMeshTest& t)
{
	using namespace video;
	const SMaterial plain = flat(t.M.Columns), other = flat(t.M.Flat);
	bool drawn = false;
	t.frame(20, [&] { drawn = t.mesh(plain, 3, 1, 1, 100, .5f, 10); });
	t.expectTrue(drawn, "dispatchMesh() accepted");
	t.columns({ 100, 110, 120, 20 }, "one group a column");
	t.columns({ 20, 20, 20, 20 }, "the lower half", 26);
	t.expectTrue(t.Constants->UserData == 7, "the callback gets UserData", t.Constants->UserData, 7);
	t.frame(20, [&] { t.mesh(plain, 2, 2, 2, 60, .5f, 10); });
	t.columns({ 60, 70, 20, 20, 100, 110, 20, 20 }, "groups in three directions");
	t.columns({ 60, 70, 20, 20, 100, 110, 20, 20 }, "groups in three directions, below", 26);
	t.frame(20, [&] { drawn = t.mesh(plain, 0) && t.mesh(plain, 4, 0, 1); });
	t.expectTrue(drawn, "no group at all is accepted");
	t.columns({ 20, 20 }, "and draws nothing");

	// ---- beside ordinary draws and a dispatch
	DrawBuffer *args = drawBuffer(20, EHBF_DRAW_INDIRECT_ARGS), *count = drawBuffer(4, EHBF_DRAW_INDIRECT_ARGS);
	t.frame(20, [&]
	{
		t.rect(other, 50, -1, 0);
		t.mesh(plain, 1, 1, 2, 100);
		t.rect(other, 150, 0, .5f);
		t.compute(t.M.Records, { args, count });
		t.mesh(plain, 2, 1, 1, 200);
		t.rect(other, 180, .5f, 1);
	});
	t.columns({ 200, 200, 50, 50, 150, 150, 180, 180 }, "between ordinary draws and a dispatch");
	t.columns({ 100, 50, 50, 50, 150, 150, 180, 180 }, "between ordinary draws and a dispatch, below", 26);

	// ---- counts from a buffer
	SMaterial add = flat(t.M.ColumnsAdd);
	SIndirectDraw draw;
	draw.Arguments = args;
	draw.ArgumentOffset = 16;
	draw.ArgumentStride = 16;
	auto indirect = [&](const char* what)
	{
		t.frame(0, [&]
		{
			t.compute(t.M.Records, { args, count });
			t.Constants->Value = 40;
			t.Constants->Step = 0;
			t.On->setMaterial(add);
			drawn = t.On->dispatchMeshIndirect(draw);
		});
		char text[160];
		sprintf_s(text, "%s accepted", what);
		t.expectTrue(drawn, text);
	};
	draw.ArgumentOffset = 48;
	indirect("group counts from a buffer");
	t.columns({ 40, 40, 40, 0 }, "group counts from a buffer");
	draw.ArgumentOffset = 16;
	draw.MaxDrawCount = 4;
	indirect("four records");
	t.columns({ 160, 120, 80, 40, 0 }, "four records");
	if (!t.Control) // a deferred context belongs to one thread
	{
		auto job = [](const std::function<void()>& work) { std::thread(work).join(); };
		t.frame(0, [&]
		{
			job([&] { t.compute(t.M.Records, { args, count }); });
			job([&]
			{
				t.Constants->Value = 40;
				t.On->setMaterial(add);
				t.On->dispatchMeshIndirect(draw);
			});
			t.mesh(plain, 1, 1, 1, 10);
			job([&] { t.mesh(add, 2, 1, 1, 5); });
		});
		t.columns({ 15, 125, 80, 40, 0 }, "from several threads in turn");
	}
	if (t.D->queryFeature(EVDF_INDIRECT_COUNT))
	{
		draw.Count = count;
		draw.CountOffset = 4;
		indirect("the number of records from a buffer");
		t.columns({ 80, 40, 0, 0 }, "the number of records from a buffer");
		draw.CountOffset = 8;
		draw.MaxDrawCount = 3;
		indirect("a number above MaxDrawCount");
		t.columns({ 120, 80, 40, 0 }, "a number above MaxDrawCount");
		draw.CountOffset = 12;
		indirect("a number of 0");
		t.columns({ 0, 0 }, "a number of 0");
	}
	else
		printf("SKIP: dispatchMeshIndirect() with a count buffer, no EVDF_INDIRECT_COUNT\n");

	// ---- refused
	bool any = false;
	DrawBuffer* noFlag = drawBuffer(64, 0);
	t.frame(20, [&]
	{
		t.On->setMaterial(plain);
		auto refused = [&](void (*change)(SIndirectDraw&), DrawBuffer* arguments = 0)
		{
			SIndirectDraw bad;
			bad.Arguments = arguments ? arguments : args;
			change(bad);
			any |= t.On->dispatchMeshIndirect(bad);
		};
		refused([](SIndirectDraw& d) { d.MaxDrawCount = 7; });
		refused([](SIndirectDraw& d) { d.MaxDrawCount = 0; });
		refused([](SIndirectDraw& d) { d.ArgumentOffset = 72; });
		refused([](SIndirectDraw& d) { d.ArgumentOffset = 2; });
		refused([](SIndirectDraw& d) { d.ArgumentStride = 8; });
		refused([](SIndirectDraw& d) { d.InstanceBuffer = d.Arguments; d.InstanceStride = 8; });
		refused([](SIndirectDraw& d) { d.Arguments = 0; });
		refused([](SIndirectDraw&) {}, noFlag);
		any |= t.mesh(plain, 65536);
		any |= t.mesh(plain, 1, 65536);
		any |= t.mesh(plain, 1, 1, 65536);
		any |= t.mesh(plain, 65535, 65);
		any |= t.mesh(plain, 2048, 2048, 2);
		any |= t.mesh(plain, 65535, 65535, 65535);
		any |= t.mesh(other, 1);
		any |= t.mesh(flat(EMT_SOLID), 1);
		t.rect(plain, 200);
		t.rect(plain, 200);
	});
	t.expectTrue(!any, "wrong calls are refused");
	t.columns({ 20, 20, 20, 20 }, "refused calls draw nothing");
	if (!t.Control)
	{
		t.expectTrue(t.Log->times("the material is not one of addMeshShaderMaterial()") == 1, "one line for the wrong material in dispatchMesh()");
		t.expectTrue(t.Log->times("a material of addMeshShaderMaterial() needs dispatchMesh()") == 1, "one line for a mesh shader material in another draw");
		t.expectTrue(t.Log->times("more than 65535 groups") == 1, "one line for too many groups");
	}
	if (t.D->queryFeature(EVDF_STREAM_OUTPUT_BUFFERS))
	{
		Mesh* capture = new Mesh(t.D->getVertexDescriptor(0));
		fill(capture, 0);
		capture->getVertexBuffer(0)->setBufferType(scene::EBT_STREAM);
		t.frame(20, [&]
		{
			t.On->setStreamOutputBuffer(capture->getVertexBuffer(0));
			drawn = t.mesh(plain, 1);
			t.On->setStreamOutputBuffer(0);
			t.mesh(plain, 2);
		});
		t.expectTrue(!drawn, "refused while setStreamOutputBuffer() is on");
		t.columns({ 100, 100, 20 }, "and not after it");
		capture->drop();
	}
	if (t.D->queryFeature(EVDF_MULTIVIEW))
	{
		static ITexture* slices;
		if (!t.Control)
			slices = t.D->addRenderTargetTexture(core::dimension2d<u32>(16, 16), "meshSlices", ECF_A8R8G8B8, 1, 0, 2);
		check(slices != 0, "two slices");
		bool bound = false;
		t.frame(20, [&]
		{
			SRenderPassTarget target;
			target.Texture = slices;
			target.SliceCount = 2;
			SRenderPassDesc desc;
			desc.Color.push_back(target);
			desc.ViewMask = 3;
			bound = t.On->setRenderPass(desc);
			drawn = t.mesh(plain, 1);
			t.On->setRenderTarget(t.Target, false, false, SColor(0));
			t.mesh(plain, 2);
		});
		t.expectTrue(bound && (t.Control || !drawn), "refused in a pass with a ViewMask");
		t.columns({ 100, 100, 20 }, "and not after it, either");
	}
	noFlag->drop();
	args->drop();
	count->drop();
}

static void meshStages(SMeshTest& t)
{
	using namespace video;
	SMaterial m = flat(t.M.Amplified);
	m.setTexture(0, t.Image); // 10 everywhere
	auto draw = [&](u32 mask, u32 groups = 1)
	{
		t.Constants->Mask = mask;
		t.Constants->PixelValue = 4;
		t.On->bindGraphicsBuffer(2, t.Extra); // 1, 2, 3
		const bool drawn = t.mesh(m, groups, 1, 1, 100);
		t.On->unbindGraphicsBuffers();
		t.Constants->PixelValue = 0;
		return drawn;
	};
	bool drawn = false;
	t.frame(20, [&] { drawn = draw(0x2d); });
	const long grey = 100 + 4 + 1 + 2 + 3 + 30;
	t.expectTrue(drawn, "a material with an amplification shader accepted");
	t.columns({ grey, 20, grey, grey, 20, grey, 20, 20 }, "constants, a texture and a buffer in all three stages");
	t.frame(20, [&] { draw(0); });
	t.columns({ 20, 20 }, "an amplification shader that starts nothing");

	t.frame(200, [&] { t.mesh(flat(t.M.Primitive), 1); });
	t.columns({ 14, 34, 200, 74, 94, 200, 134, 154 }, "attributes for a primitive, and SV_CullPrimitive");
	if (t.M.PrimitiveOther >= 0)
	{
		t.frame(200, [&] { t.mesh(flat(t.M.PrimitiveOther), 1); });
		t.columns({ 17, 37, 200, 77 }, "a pixel shader that names them in another order");
	}
}

static void meshState(SMeshTest& t)
{
	using namespace video;
	const SMaterial plain = flat(t.M.Columns), other = flat(t.M.Flat);
	SMaterial depth = plain, otherDepth = other;
	depth.ZBuffer = otherDepth.ZBuffer = ECFN_GREATER;
	depth.ZWriteEnable = otherDepth.ZWriteEnable = true;
	t.frame(20, [&]
	{
		t.mesh(depth, 2, 1, 2, 100, .8f);
		t.rect(otherDepth, 200, -1, 1, .5f);
		t.mesh(depth, 4, 1, 1, 50, .3f);
		t.mesh(depth, 1, 1, 1, 150, .9f);
	});
	t.columns({ 150, 100, 200, 200 }, "depth test and depth writes");
	t.frame(20, [&] { t.mesh(flat(t.M.ColumnsAdd), 2, 1, 1, 100); });
	t.columns({ 120, 120, 20 }, "the blending of the base material");
	SMaterial blend = plain;
	blend.BlendOperation = EBO_ADD;
	blend.BlendFactor = pack_textureBlendFunc(EBF_ONE, EBF_ONE);
	t.frame(20, [&] { t.mesh(blend, 1, 1, 1, 100); });
	t.columns({ 120, 20 }, "the blending of the material");
	SMaterial marker = plain, marked = other;
	marker.Stencil.Enable = marked.Stencil.Enable = true;
	marker.Stencil.Ref = marked.Stencil.Ref = 5;
	marker.Stencil.Front.Func = marker.Stencil.Back.Func = ECFN_ALWAYS;
	marker.Stencil.Front.PassOp = marker.Stencil.Back.PassOp = ESO_REPLACE;
	marker.ColorMask = ECP_NONE;
	marked.Stencil.Front.Func = marked.Stencil.Back.Func = ECFN_EQUAL;
	t.frame(20, [&] { t.mesh(marker, 2); t.rect(marked, 200); });
	t.columns({ 200, 200, 20, 20 }, "stencil and color mask");
	SMaterial masked = plain;
	t.frame(20, [&]
	{
		masked.setTargetColorMask(0, ECP_ALL & ~ECP_GREEN);
		t.mesh(masked, 2, 1, 1, 100);
		masked.setTargetColorMask(0, ECP_GREEN);
		t.mesh(masked, 1, 1, 1, 100);
	});
	t.columns({ 100, 20, 20 }, "color mask of a target");
	SMaterial culled = plain;
	culled.BackfaceCulling = true;
	t.frame(20, [&]
	{
		t.mesh(culled, 1, 1, 1, 100);
		t.Constants->Flip = 1;
		t.mesh(culled, 1, 1, 2, 200);
		culled.BackfaceCulling = false;
		culled.FrontfaceCulling = true;
		t.mesh(culled, 2, 1, 1, 150);
		t.Constants->Flip = 0;
	});
	t.columns({ 150, 150, 20 }, "culling by the side that faces the viewer");
	t.columns({ 20, 20, 20 }, "culling, below", 26);
	t.frame(20, [&]
	{
		core::array<core::rect<s32> > rects;
		rects.push_back(core::rect<s32>(4, 0, 12, 10));
		t.On->setScissorRects(rects);
		t.mesh(plain, 4, 1, 2, 100);
		rects.clear();
		t.On->setScissorRects(rects);
		t.On->setViewPort(core::rect<s32>(16, 0, 32, 32));
		t.mesh(plain, 2, 1, 2, 200);
		t.On->setViewPort(core::rect<s32>(0, 0, 32, 32));
	});
	t.columns({ 20, 100, 100, 20, 200, 20 }, "scissor and viewport");
	t.columns({ 20, 20, 20, 20, 200, 20 }, "scissor and viewport, below", 26);

	// ---- other targets
	SMaterial resolved = flat(t.M.Textured);
	resolved.setTexture(0, t.Samples);
	t.frame(20, [&]
	{
		t.On->setRenderTarget(t.Samples, true, true, SColor(0));
		t.mesh(depth, 2, 1, 1, 100, .8f);
		t.rect(otherDepth, 200, -1, 0, .5f);
		t.On->setRenderTarget(t.Target, false, true, SColor(0));
		t.rect(resolved, 0);
	});
	t.columns({ 100, 100, 200, 200, 0 }, "4 samples", 26); // upside down
	if (t.M.Slices < 0)
		return;
	SMaterial read = flat(t.M.SliceRead);
	read.setTexture(0, t.Array);
	t.frame(20, [&]
	{
		t.On->setRenderTarget(t.Array, true, false, SColor(0));
		t.mesh(flat(t.M.Slices), 1);
		t.On->setRenderTarget(t.Target, false, false, SColor(0));
		t.rect(read, 0);
	});
	t.columns({ 60, 0, 0, 0, 0 }, "SV_RenderTargetArrayIndex for a primitive, the first slice of 16 bit floats");
	t.columns({ 0, 0, 0, 0, 160 }, "the second slice", 26);
}

//! A torus cut into meshlets of up to 64 vertices and 124 triangles.
static void meshSurface(SMeshTest& t)
{
	using namespace video;
	const u32 around = 48, across = 24;
	std::vector<S3DVertex> vertices;
	std::vector<u32> corners;
	for (u32 i = 0; i < around; ++i)
		for (u32 k = 0; k < across; ++k)
		{
			const f32 a = 2 * core::PI * i / around, b = 2 * core::PI * k / across;
			const core::vector3df out(cosf(a), sinf(a), 0), n = out * cosf(b) + core::vector3df(0, 0, sinf(b));
			const core::vector3df p = out * .6f + n * .25f;
			vertices.push_back(S3DVertex(p, n, SColor(0xffffffff), core::vector2df(i / f32(around), k / f32(across))));
			const u32 right = (i + 1) % around * across, down = (k + 1) % across;
			for (const u32 corner : { i * across + k, right + k, right + down, i * across + k, right + down, i * across + down })
				corners.push_back(corner);
		}
	std::vector<SMeshlet> cut(1, SMeshlet());
	std::vector<u32> points, triangles;
	for (size_t c = 0; c < corners.size(); c += 3)
	{
		u32 place[3];
		for (u32 round = 0; round < 2; ++round)
		{
			SMeshlet& m = cut.back();
			const size_t before = points.size();
			for (u32 e = 0; e < 3; ++e)
			{
				u32 at = 0;
				while (m.FirstPoint + at < points.size() && points[m.FirstPoint + at] != corners[c + e])
					++at;
				if (m.FirstPoint + at == points.size())
					points.push_back(corners[c + e]);
				place[e] = at;
			}
			if (points.size() - m.FirstPoint <= 64 && m.Triangles < 124)
				break;
			points.resize(before);
			const SMeshlet next = { (u32)points.size(), 0, (u32)triangles.size(), 0 };
			cut.push_back(next);
		}
		triangles.push_back(place[0] | (place[1] << 8) | (place[2] << 16));
		cut.back().Points = (u32)points.size() - cut.back().FirstPoint;
		++cut.back().Triangles;
	}

	scene::ComputeBuffer<SMeshPoint>* pointData = layoutBuffer<SMeshPoint>((u32)vertices.size());
	scene::ComputeBuffer<SMeshlet>* meshletData = layoutBuffer<SMeshlet>((u32)cut.size());
	scene::ComputeBuffer<u32> *pointList = layoutBuffer<u32>((u32)points.size()), *triangleList = layoutBuffer<u32>((u32)triangles.size());
	DrawBuffer *visible = drawBuffer((u32)cut.size(), 0), *args = drawBuffer(8, EHBF_DRAW_INDIRECT_ARGS), *count = drawBuffer(4, EHBF_DRAW_INDIRECT_ARGS);
	Mesh *whole = new Mesh(t.D->getVertexDescriptor(0)), *kept = new Mesh(t.D->getVertexDescriptor(0));
	for (u32 i = 0; i < vertices.size(); ++i)
	{
		const SMeshPoint p = { vertices[i].Pos, vertices[i].Normal, vertices[i].TCoords };
		pointData->SetElement(i, p);
		whole->getVertexBuffer(0)->addVertex(&vertices[i]);
		kept->getVertexBuffer(0)->addVertex(&vertices[i]);
	}
	u32 most = 0;
	for (u32 i = 0; i < cut.size(); ++i)
	{
		meshletData->SetElement(i, cut[i]);
		visible->SetElement(i, i);
		most = core::max_(most, cut[i].Triangles);
		for (u32 c = cut[i].FirstTriangle * 3; c < (cut[i].FirstTriangle + cut[i].Triangles) * 3; ++c)
		{
			whole->getIndexBuffer()->addIndex((u16)corners[c]);
			if (i % 3 != 1)
				kept->getIndexBuffer()->addIndex((u16)corners[c]);
		}
	}
	for (u32 i = 0; i < points.size(); ++i)
		pointList->SetElement(i, points[i]);
	for (u32 i = 0; i < triangles.size(); ++i)
		triangleList->SetElement(i, triangles[i]);
	printf("INFO: %u triangles in %u meshlets, at most %u in one\n", (u32)triangles.size(), (u32)cut.size(), most);

	core::matrix4 turn, size;
	turn.setRotationDegrees(core::vector3df(50, 30, 10));
	size.setScale(core::vector3df(1, 1, .4f));
	t.Place->Place = size * turn;
	t.Place->Place.setTranslation(core::vector3df(0, 0, .5f));
	auto material = [&](s32 type)
	{
		SMaterial m = flat(type);
		m.ZBuffer = ECFN_GREATER;
		m.ZWriteEnable = true;
		m.BackfaceCulling = true;
		return m;
	};
	auto indexed = [&](Mesh* mesh)
	{
		return t.picture([&] { t.On->setMaterial(material(t.M.Indexed)); t.On->drawMeshBuffer(mesh); });
	};
	bool drawn = false;
	auto meshlets = [&](const SIndirectDraw* draw)
	{
		return t.picture([&]
		{
			if (draw)
			{
				gAmount = (u32)cut.size();
				t.compute(t.M.Choose, { args, visible, count });
			}
			scene::IComputeBuffer* const buffers[5] = { pointData, meshletData, pointList, triangleList, visible };
			for (u32 i = 0; i < 5; ++i)
				t.On->bindGraphicsBuffer(1 + i, buffers[i]);
			t.On->setMaterial(material(t.M.Meshlets));
			drawn = draw ? t.On->dispatchMeshIndirect(*draw) : t.On->dispatchMesh(core::vector3d<u32>((u32)cut.size(), 1, 1));
			t.On->unbindGraphicsBuffers();
		});
	};
	auto compare = [&](const std::vector<u32>& want, const std::vector<u32>& got, const char* what)
	{
		long covered = 0, other = 0;
		for (size_t i = 0; i < want.size(); ++i)
		{
			covered += want[i] != 0;
			bool same = true;
			for (u32 shift = 0; shift < 32; shift += 8)
				same = same && close((want[i] >> shift) & 255, (got[i] >> shift) & 255);
			other += !same;
		}
		printf("INFO: %ld texels covered, %ld differ\n", covered, other);
		t.expectTrue(covered > 5000 && other == 0, what, other, 0);
	};
	const std::vector<u32> all = indexed(whole), some = indexed(kept);
	t.expectTrue(all != some, "the two indexed pictures differ");
	compare(all, meshlets(0), "the meshlets give the picture of the index buffer");
	t.expectTrue(drawn, "all meshlets accepted");
	SIndirectDraw draw;
	draw.Arguments = args;
	draw.ArgumentOffset = 12;
	if (t.D->queryFeature(EVDF_INDIRECT_COUNT))
	{
		draw.Count = count;
		draw.CountOffset = 4;
	}
	else
		printf("SKIP: the count buffer for the meshlets, no EVDF_INDIRECT_COUNT\n");
	compare(some, meshlets(&draw), "the meshlets that a compute shader keeps");
	t.expectTrue(drawn, "the meshlets that a compute shader keeps accepted");

	whole->drop();
	kept->drop();
	pointData->drop();
	meshletData->drop();
	pointList->drop();
	triangleList->drop();
	visible->drop();
	args->drop();
	count->drop();
}

//! The statistics of a frame go on beside mesh shader draws.
static void meshStatistics(SMeshTest& t)
{
	video::IVideoDriver::SPipelineStatistics stats;
	bool counted = false;
	for (u32 i = 0; i < 12; ++i)
	{
		t.frame(20, [&]
		{
			t.rect(flat(t.M.Flat), 50, -1, 0);
			t.mesh(flat(t.M.Columns), 2);
			t.mesh(flat(t.M.Columns), 1, 1, 1, 150);
			t.rect(flat(t.M.Flat), 200, 0, 1);
			counted |= t.D->getPipelineStatistics(stats);
		});
	}
	t.columns({ 150, 100, 50, 50, 200 }, "a frame with statistics");
	check(counted && stats.VerticesIn == 12, "the vertices of the ordinary draws are counted", (long)stats.VerticesIn, 12);
	printf("INFO: %llu pixel shader invocations, of them 1024 in ordinary draws\n", (unsigned long long)stats.PixelShaderInvocations);
}

static bool meshMaterials(video::IVideoDriver* d, SMeshConstants* constants, SPlace* place, SMeshMaterials& m)
{
	using namespace video;
	IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	auto mesh = [&](const char* source, const char* pixel, const char* pixelEntry, IShaderConstantSetCallBack* callback, s32 userData,
		const char* amplification = 0, E_MATERIAL_TYPE base = EMT_SOLID)
	{
		SMeshShaderDesc desc;
		desc.Amplification.Source = amplification;
		desc.Amplification.EntryPoint = "asMain";
		desc.Mesh.Source = source;
		desc.Mesh.EntryPoint = "msMain";
		desc.Pixel.Source = pixel;
		desc.Pixel.EntryPoint = pixelEntry;
		desc.Callback = callback;
		desc.BaseMaterial = base;
		desc.UserData = userData;
		return gpu->addMeshShaderMaterial(desc);
	};
	auto graphics = [&](const char* source, IShaderConstantSetCallBack* callback = 0)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", EVST_VS_5_0, source, "psMain", EPST_PS_5_0,
			(const c8*)0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	};
	SAmount* amount = new SAmount();
	m.Columns = mesh(kMeshColumns, kMeshPixel, "psMain", constants, 7);
	m.ColumnsAdd = mesh(kMeshColumns, kMeshPixel, "psMain", constants, 7, 0, EMT_TRANSPARENT_ADD_COLOR);
	m.Amplified = mesh(kMeshAmplified, kMeshAmplifiedPixel, "psMain", constants, 8, kMeshAmplify);
	m.Primitive = mesh(kMeshPrimitive, kMeshPrimitive, "psMain", 0, 0);
	// Direct3D 12 wants the signatures in the same order, as between any two stages.
	m.PrimitiveOther = d->getDriverType() == EDT_VULKAN ? mesh(kMeshPrimitive, kMeshPrimitive, "psOther", 0, 0) : -1;
	// Its compiler crashes on any mesh shader that writes the slice.
	const bool amd = d->getDriverType() == EDT_VULKAN && d->getVendorInfo().find("AMD") >= 0;
	m.Slices = amd ? -1 : mesh(kMeshSlices, kMeshSlices, "psMain", 0, 0);
	if (amd)
		printf("SKIP: SV_RenderTargetArrayIndex in a mesh shader, which crashes the Vulkan driver of AMD\n");
	m.Meshlets = mesh(kMeshMeshlets, kMeshIndexed, "psMain", place, 0);
	m.SliceRead = graphics(kMeshSliceRead);
	m.Flat = graphics(kState);
	m.Textured = graphics(kTextured);
	m.Indexed = graphics(kMeshIndexed, place);
	m.Records = gpu->addComputeShader(kMeshRecords, "main", ECST_CS_5_0, amount);
	m.Choose = gpu->addComputeShader(kMeshChoose, "main", ECST_CS_5_0, amount);
	amount->drop();
	const s32 all[] = { m.Columns, m.ColumnsAdd, m.Amplified, m.Primitive, m.Meshlets, m.SliceRead, m.Flat, m.Textured, m.Indexed, m.Records, m.Choose };
	bool ok = true;
	for (u32 i = 0; i < sizeof(all) / sizeof(all[0]); ++i)
	{
		check(all[i] >= 0, "a material of the mesh shader checks", (long)i, all[i]);
		ok = ok && all[i] >= 0;
	}
	check(amd || m.Slices >= 0, "a mesh shader that picks a slice");
	check(d->getDriverType() != EDT_VULKAN || m.PrimitiveOther >= 0, "a pixel shader with its inputs in another order");

	const s32 before = (s32)d->getMaterialRendererCount();
	check(mesh(0, kMeshPixel, "psMain", 0, 0) == -1 && mesh("", kMeshPixel, "psMain", 0, 0) == -1, "no material without a mesh shader");
	check(mesh(kMeshColumns, 0, "psMain", 0, 0) == -1, "nor without a pixel shader");
	check(mesh("[numthreads(1, 1, 1)] void msMain() { what }", kMeshPixel, "psMain", 0, 0) == -1, "nor from a source that does not compile");
	if (d->getDriverType() == EDT_VULKAN)
		check(mesh(kMeshPrimitive, kMeshPrimitive, "psMissing", 0, 0) == -1, "nor with a pixel shader that reads what is not written");
	check((s32)d->getMaterialRendererCount() == before, "a refused material leaves nothing behind", d->getMaterialRendererCount(), before);
	return ok;
}

//! No mesh shaders on this device: one line, and nothing else happens.
static void meshAbsent(video::IVideoDriver* d, SCacheLog& log, const char* what)
{
	video::SMeshShaderDesc desc;
	desc.Mesh.Source = kMeshColumns;
	desc.Mesh.EntryPoint = "msMain";
	desc.Pixel.Source = kMeshPixel;
	desc.Pixel.EntryPoint = "psMain";
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	DrawBuffer* args = drawBuffer(3, video::EHBF_DRAW_INDIRECT_ARGS);
	video::SIndirectDraw draw;
	draw.Arguments = args;
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	const bool any = d->dispatchMesh(core::vector3d<u32>(1, 1, 1)) || d->dispatchMeshIndirect(draw) || (gpu && gpu->addMeshShaderMaterial(desc) != -1) ||
		d->dispatchMesh(core::vector3d<u32>(1, 1, 1));
	check(!any && !d->queryFeature(video::EVDF_MESH_SHADER), what);
	const long lines = log.times("EVDF_MESH_SHADER is absent");
	check(lines == 1, "and says so once", lines, 1);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		video::IDeferredContext* control = ctx->getDeferredContextControl();
		control->beginRecording();
		check(!ctx->dispatchMesh(core::vector3d<u32>(1, 1, 1)) && !ctx->dispatchMeshIndirect(draw) && !ctx->queryFeature(video::EVDF_MESH_SHADER),
			"nor in a deferred context");
		d->executeDeferredContext(control);
		ctx->drop();
	}
	d->endScene();
	check(args->getReferenceCount() == 1, "the argument buffer is released", args->getReferenceCount(), 1);
	args->drop();
}

//! `run` 1 loads what run 0 compiled.
static void meshCacheRun(video::E_DRIVER_TYPE type, const std::string& directory, u32 run)
{
	SCacheLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.LoggingLevel = ELL_INFORMATION;
	params.EventReceiver = &log;
	params.PreferShaderModel6 = true;
	params.PipelineCacheDirectory = directory.c_str();
	IrrlichtDevice* device = createDeviceEx(params);
	if (!device)
		return;
	SMeshTest t;
	t.Device = device;
	t.D = t.On = device->getVideoDriver();
	t.Control = 0;
	t.Constants = new SMeshConstants();
	t.Place = new SPlace();
	t.Target = t.D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "meshCache", video::ECF_A8R8G8B8);
	t.D->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	t.Image = t.D->addTexture(core::dimension2d<u32>(8, 8), "meshCacheImage", video::ECF_A8R8G8B8);
	setTexture(t.Image, 10);
	t.Extra = layoutBuffer<u32>(4);
	for (u32 i = 0; i < 4; ++i)
		t.Extra->SetElement(i, i + 1);
	if (meshMaterials(t.D, t.Constants, t.Place, t.M))
	{
		if (run)
			std::this_thread::sleep_for(std::chrono::milliseconds(400)); // time for the background
		meshStages(t);
		t.frame(20, [&]
		{
			video::SMaterial bounds = flat(t.M.Columns);
			bounds.DepthBoundsMax = .5f;
			t.mesh(bounds, 2);
		});
		t.columns({ 100, 100, 20 }, run ? "a pipeline of the previous run" : "with a pipeline cache");
	}
	t.Extra->drop();
	t.Constants->drop();
	t.Place->drop();
	validationCheck(t.D);
	device->drop();
	printf("INFO: run %u: %ld compiled, %ld loaded\n", run, log.number("pipelines", "compiled"), log.number("pipelines", "loaded"));
	if (type == video::EDT_DIRECT3D12 && run)
		check(log.number("pipelines", "compiled") == 0 && log.number("pipelines", "loaded") >= 3 && !log.times("does not match"),
			"every pipeline came from the file", log.number("pipelines", "compiled"));
}

static void meshBindless(SMeshTest& t)
{
	using namespace video;
	if (!t.D->queryFeature(EVDF_BINDLESS))
	{
		printf("SKIP: mesh shaders that read by index, no EVDF_BINDLESS\n");
		return;
	}
	static s32 type;
	if (!t.Control)
	{
		char source[4096];
		sprintf_s(source, "#define BUFFER %u\n#define TEXTURE %u\n%s", t.D->getBindlessIndex(t.Extra), t.D->getBindlessIndex(t.Image), kMeshBindless);
		SMeshShaderDesc desc;
		desc.Amplification = { source, "asMain" };
		desc.Mesh = { source, "msMain" };
		desc.Pixel = { source, "psMain" };
		type = t.D->getGPUProgrammingServices()->addMeshShaderMaterial(desc);
	}
	t.expectTrue(type >= 0, "a material that reads by index");
	if (type < 0)
		return;
	bool drawn = false;
	t.frame(20, [&] { drawn = t.mesh(flat(type), 1); });
	t.expectTrue(drawn, "and dispatchMesh() with it");
	t.columns({ 20, 36, 36, 20 }, "a buffer and a texture by index in three stages");
}

static void meshChecks(video::E_DRIVER_TYPE type)
{
	SCacheLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_NULL;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	meshAbsent(device->getVideoDriver(), log, "null driver: no mesh shaders");
	device->drop();

	log.Text.clear();
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.Stencilbuffer = true;
	device = createDeviceEx(params);
	check(device != 0, "device without PreferShaderModel6");
	if (!device)
		return;
	meshAbsent(device->getVideoDriver(), log, "no mesh shaders without shader model 6");
	device->drop();

	log.Text.clear();
	params.PreferShaderModel6 = true;
	device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	const bool present = d->queryFeature(video::EVDF_MESH_SHADER);
	check(!present || (type != video::EDT_DIRECT3D11 && d->queryFeature(video::EVDF_SHADER_MODEL_6)), "EVDF_MESH_SHADER only with shader model 6");
	if (!present)
	{
		printf("SKIP: what needs EVDF_MESH_SHADER, which this device has not\n");
		meshAbsent(d, log, "no mesh shaders on this device");
	}
	else
	{
		const core::dimension2d<u32> size(32, 32);
		SMeshTest t;
		t.Device = device;
		t.D = t.On = d;
		t.Control = 0;
		t.Log = &log;
		t.Constants = new SMeshConstants();
		t.Place = new SPlace();
		t.Target = d->addRenderTargetTexture(size, "mesh", video::ECF_A8R8G8B8);
		t.Large = d->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "meshLarge", video::ECF_A8R8G8B8);
		t.Samples = d->addRenderTargetTexture(size, "mesh4x", video::ECF_A8R8G8B8, 4, 0, 1);
		t.Array = d->addRenderTargetTexture(size, "meshSlices", video::ECF_A16B16G16R16F, 1, 0, 2, video::ETT_2D_ARRAY);
		d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
		t.Image = d->addTexture(core::dimension2d<u32>(8, 8), "meshImage", video::ECF_A8R8G8B8);
		setTexture(t.Image, 10);
		t.Extra = layoutBuffer<u32>(4);
		for (u32 i = 0; i < 4; ++i)
			t.Extra->SetElement(i, i + 1);
		if (meshMaterials(d, t.Constants, t.Place, t.M))
		{
			auto drawing = [&]
			{
				meshColumns(t);
				meshStages(t);
				meshState(t);
				meshSurface(t);
				meshBindless(t);
			};
			// The counters of an AMD GPU read too little, mostly 0, once an amplification shader has run on the
			// device, on Direct3D 12 and on Vulkan and also in frames without mesh shaders.
			meshStatistics(t);
			drawing();
			if (video::IVideoDriver* ctx = d->createDeferredContext())
			{
				check(ctx->queryFeature(video::EVDF_MESH_SHADER), "deferred: EVDF_MESH_SHADER");
				t.On = ctx;
				t.Control = ctx->getDeferredContextControl();
				t.Prefix = "deferred: ";
				drawing();
				ctx->drop();
			}
		}
		for (Mesh* mesh : t.Meshes)
			mesh->drop();
		t.Extra->drop();
		check(t.Constants->getReferenceCount() > 1, "the materials hold their callback", t.Constants->getReferenceCount());
		t.Constants->drop();
		t.Place->drop();
	}
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	printf("%s", log.Text.c_str());

	if (present)
	{
		const std::filesystem::path directory = std::filesystem::current_path() / "cache-mesh";
		std::error_code error;
		std::filesystem::remove_all(directory, error);
		for (u32 run = 0; run < 2; ++run)
			meshCacheRun(type, directory.string(), run);
	}
}
