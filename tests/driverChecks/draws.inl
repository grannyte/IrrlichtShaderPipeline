// Parts of shared buffers, instance step rates, indirect and multi-draw calls, patches of any size, adjacency and
// stream output into several buffers. The drawing part runs on the driver and again in a deferred context.
#define DRAWS_VS(position, grey) \
	"struct VSIn { float3 pos : POSITION; float value : TEXCOORD0; float2 rec : TEXCOORD1; };\n" \
	"struct VSOut { float4 pos : SV_Position; nointerpolation float grey : TEXCOORD0; };\n" \
	"VSOut vsMain(VSIn i, uint vid : SV_VertexID, uint iid : SV_InstanceID)\n" \
	"{ VSOut o; o.pos = float4(i.pos.xy + " position ", 0.5, 1.0); o.grey = " grey "; return o; }\n" \
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n"
static const char* kDrawValue =
	"struct VSIn { float3 pos : POSITION; float value : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; nointerpolation float grey : TEXCOORD0; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.grey = i.value; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n";
static const char* kDrawInstance = DRAWS_VS("float2(i.rec.x, 0)", "10 + 20 * iid");
static const char* kDrawVertex = DRAWS_VS("float2(i.rec.x, 0)", "10 + 20 * vid");
static const char* kDrawRecord = DRAWS_VS("float2(i.rec.x, 0)", "i.rec.y");
static const char* kDrawStep = DRAWS_VS("float2(iid * 0.25, 0)", "i.rec.y");
// One pixel per seven objects.
static const char* kDrawObject = DRAWS_VS("float2(floor(i.rec.x / 7) % 32, -floor(i.rec.x / 224)) / 16", "i.rec.y");
// No vertex buffer: columns of 4 pixels, 6 vertices each.
static const char* kDrawMade =
	"struct VSOut { float4 pos : SV_Position; nointerpolation float grey : TEXCOORD0; };\n"
	"VSOut vsMain(uint vid : SV_VertexID)\n"
	"{ VSOut o; uint c = vid % 6; bool right = c == 2 || c >= 4, top = c == 1 || c == 2 || c == 4;\n"
	"  o.pos = float4((vid / 6 + (right ? 1 : 0)) * 0.25 - 1, top ? 1 : -1, 0.5, 1); o.grey = 40 + 40 * (vid / 6); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n";
static const char* kDrawArguments =
	"RWByteAddressBuffer args : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { args.Store4(0, uint4(12, 1, 0, 0)); args.Store4(32, uint4(6, 1, 6, 0)); }\n";
static const char* kDrawClear =
	"RWByteAddressBuffer count : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { count.Store(4, 0); }\n";
static const char* kDrawCull =
	"RWByteAddressBuffer args : register(u0);\n"
	"RWByteAddressBuffer count : register(u1);\n"
	"[numthreads(100, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ if (id.x % 7 != 3 || id.x >= 7168) return;\n"
	"  uint at; count.InterlockedAdd(4, 1, at); args.Store4(at * 20, uint4(6, 1, 0, 0)); args.Store(at * 20 + 16, id.x); }\n";
static const char* kDrawBezier =
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float grey : TEXCOORD0; };\n"
	"struct F { float edge[4] : SV_TessFactor; float inside[2] : SV_InsideTessFactor; };\n"
	"V vsMain(V i) { return i; }\n"
	"F factors(InputPatch<V, 16> p) { F f; f.edge[0] = f.edge[1] = f.edge[2] = f.edge[3] = f.inside[0] = f.inside[1] = 32; return f; }\n"
	"[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(16)] [patchconstantfunc(\"factors\")]\n"
	"V hsMain(InputPatch<V, 16> p, uint i : SV_OutputControlPointID) { return p[i]; }\n"
	"float4 basis(float t) { float s = 1 - t; return float4(s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t); }\n"
	"[domain(\"quad\")] VSOut dsMain(F f, float2 uv : SV_DomainLocation, const OutputPatch<V, 16> p)\n"
	"{ float4 u = basis(uv.x), v = basis(uv.y); float4 sum = 0;\n"
	"  for (uint i = 0; i < 16; ++i) sum += u[i % 4] * v[i / 4] * float4(p[i].pos, p[i].value);\n"
	"  VSOut o; o.pos = float4(sum.xyz, 1); o.grey = sum.w; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n";
// The whole target in the average value of a patch of N points.
#define DRAWS_PATCH(N) \
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float grey : TEXCOORD0; };\n" \
	"struct F { float edge[4] : SV_TessFactor; float inside[2] : SV_InsideTessFactor; };\n" \
	"V vsMain(V i) { return i; }\n" \
	"F factors(InputPatch<V, " N "> p) { F f; f.edge[0] = f.edge[1] = f.edge[2] = f.edge[3] = f.inside[0] = f.inside[1] = 1; return f; }\n" \
	"[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(1)] [patchconstantfunc(\"factors\")]\n" \
	"V hsMain(InputPatch<V, " N "> p, uint c : SV_OutputControlPointID)\n" \
	"{ V o = p[0]; o.value = 0; for (uint i = 0; i < " N "; ++i) o.value += p[i].value / " N "; return o; }\n" \
	"[domain(\"quad\")] VSOut dsMain(F f, float2 uv : SV_DomainLocation, const OutputPatch<V, 1> p)\n" \
	"{ VSOut o; o.pos = float4(uv * 2 - 1, 0.5, 1); o.grey = p[0].value; return o; }\n" \
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n"
// The values of the vertices of a primitive side by side, 4 pixels each; primitives are 8 pixels high.
#define DRAWS_CELLS \
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float grey : TEXCOORD0; };\n" \
	"V vsMain(V i) { return i; }\n" \
	"void cell(inout TriangleStream<VSOut> s, uint x, uint y, float grey)\n" \
	"{ for (uint k = 0; k < 4; ++k) { VSOut o; o.pos = float4((x + k / 2) * 0.25 - 1, 1 - (y + k % 2) * 0.5, 0.5, 1); o.grey = grey; s.Append(o); } s.RestartStrip(); }\n" \
	"float4 psMain(VSOut i) : SV_Target { return (i.grey / 255.0).xxxx; }\n"
static const char* kDrawTriangleAdjacency = DRAWS_CELLS
	"[maxvertexcount(24)] void gsMain(triangleadj V input[6], uint prim : SV_PrimitiveID, inout TriangleStream<VSOut> s)\n"
	"{ for (uint i = 0; i < 6; ++i) cell(s, i, prim, input[i].value); }\n";
static const char* kDrawLineAdjacency = DRAWS_CELLS
	"[maxvertexcount(16)] void gsMain(lineadj V input[4], uint prim : SV_PrimitiveID, inout TriangleStream<VSOut> s)\n"
	"{ for (uint i = 0; i < 4; ++i) cell(s, i, prim, input[i].value); }\n";
// A bright cell for each edge whose neighbour faces away.
static const char* kDrawSilhouette = DRAWS_CELLS
	"bool front(float3 a, float3 b, float3 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) < 0; }\n"
	"[maxvertexcount(12)] void gsMain(triangleadj V input[6], inout TriangleStream<VSOut> s)\n"
	"{ if (!front(input[0].pos, input[2].pos, input[4].pos)) return;\n"
	"  for (uint e = 0; e < 3; ++e) cell(s, e, 0, front(input[2 * e].pos, input[2 * e + 1].pos, input[(2 * e + 2) % 6].pos) ? 100 : 200); }\n";
static const char* kDrawTwoStreams =
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n"
	"struct A { float3 pos : POSITION; float grey : TEXCOORD0; };\n"
	"struct B { float3 pos : NORMAL; float grey : TEXCOORD1; };\n"
	"V vsMain(V i) { return i; }\n"
	"[maxvertexcount(1)] void gsMain(point V input[1], inout PointStream<A> even, inout PointStream<B> odd)\n"
	"{ A a; a.pos = input[0].pos; a.grey = 100 + input[0].value; B b; b.pos = a.pos; b.grey = a.grey;\n"
	"  if ((uint)input[0].value % 2) odd.Append(b); else even.Append(a); }\n"
	"float4 psMain() : SV_Target { return 1; }\n";
static const char* kDrawFourStreams =
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n"
	"struct A { float v : TEXCOORD0; }; struct B { float v : TEXCOORD1; }; struct C { float v : TEXCOORD2; }; struct D { float v : TEXCOORD3; };\n"
	"V vsMain(V i) { return i; }\n"
	"[maxvertexcount(4)] void gsMain(point V input[1], inout PointStream<A> a, inout PointStream<B> b, inout PointStream<C> c, inout PointStream<D> d)\n"
	"{ uint i = (uint)input[0].value; A x; x.v = i; a.Append(x); B y; y.v = i; if (i < 5) b.Append(y); C z; z.v = i; if (i < 3) c.Append(z);\n"
	"  D w; w.v = i; if (i < 1) d.Append(w); }\n"
	"float4 psMain() : SV_Target { return 1; }\n";
static const char* kDrawOneStream =
	"struct V { float3 pos : POSITION; float value : TEXCOORD0; };\n"
	"V vsMain(V i) { return i; }\n"
	"[maxvertexcount(1)] void gsMain(point V input[1], inout PointStream<V> s) { V o = input[0]; o.value += 100; s.Append(o); }\n"
	"float4 psMain() : SV_Target { return 1; }\n";

struct SDrawVertex
{
	f32 X, Y, Z, Value;
	bool operator==(const SDrawVertex& o) const { return !memcmp(this, &o, sizeof(o)); }
	bool operator<(const SDrawVertex& o) const { return memcmp(this, &o, sizeof(o)) < 0; }
};
struct SDrawRecord
{
	f32 X, Grey;
	bool operator==(const SDrawRecord& o) const { return !memcmp(this, &o, sizeof(o)); }
	bool operator<(const SDrawRecord& o) const { return memcmp(this, &o, sizeof(o)) < 0; }
};
typedef scene::CVertexBuffer<SDrawVertex> DrawVertices;
typedef scene::CVertexBuffer<SDrawRecord> DrawRecords;
typedef scene::CMeshBuffer<SDrawVertex> DrawMesh;
typedef scene::ComputeBuffer<u32> DrawBuffer;

static f32 drawX(f32 pixel) { return pixel / 16 - 1; }

//! Columns [x0, x1) in pixels, the whole height: 4 vertices for an index buffer, or 6.
static void drawColumns(scene::IMeshBuffer* mesh, f32 x0, f32 x1, f32 value, bool list = false)
{
	const SDrawVertex v[6] = { { drawX(x0), -1, .5f, value }, { drawX(x0), 1, .5f, value }, { drawX(x1), 1, .5f, value },
		{ drawX(x1), -1, .5f, value }, { drawX(x0), -1, .5f, value }, { drawX(x1), 1, .5f, value } };
	const u32 order[6] = { 0, 1, 2, 4, 5, 3 };
	for (u32 i = 0; i < (list ? 6u : 4u); ++i)
		mesh->getVertexBuffer(0)->addVertex(&v[list ? order[i] : i]);
}

static void drawIndices(scene::IMeshBuffer* mesh, u32 first, u32 count = 6)
{
	const u32 quad[6] = { 0, 1, 2, 0, 2, 3 };
	for (u32 i = 0; i < count; ++i)
		mesh->getIndexBuffer()->addIndex(first + quad[i]);
}

static DrawBuffer* drawBuffer(u32 elements, u32 flags)
{
	DrawBuffer* buffer = new DrawBuffer();
	buffer->setBufferFlags((video::E_HARDWARE_BUFFER_FLAGS)(video::EHBF_COMPUTE_RAW | flags));
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used(elements);
	for (u32 i = 0; i < elements; ++i)
		buffer->SetElement(i, 0);
	return buffer;
}

struct SDrawTest : public SStateTest
{
	video::IGPUProgrammingServices* Gpu;
	video::IVertexDescriptor *Plain, *Instanced, *Stepped, *Split;
	s32 Value, Instance, Vertex, Record, Step, Object, Made;
	s32 Arguments, Clear, Cull;
	s32 Bezier, Patch1, Patch3, Patch32, TriangleAdjacency, LineAdjacency, Silhouette;
	s32 TwoStreams, FourStreams, OneStream;

	void expectTrue(bool ok, const char* what, long got = 0, long want = 1)
	{
		char text[160];
		sprintf_s(text, "%s%s", Prefix, what);
		check(ok, text, got, want);
	}

	s32 material(const char* source, bool geometry = false, bool tessellation = false, video::IVertexDescriptor* out = 0)
	{
		const s32 id = Gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			geometry ? source : 0, "gsMain", video::EGST_GS_5_0, tessellation ? source : 0, "hsMain", video::EHST_HS_5_0,
			tessellation ? source : 0, "dsMain", video::EDST_DS_5_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP,
			geometry ? 24 : 0, 0, video::EMT_SOLID, out);
		check(id >= 0, "shader");
		return id;
	}

	bool range(const scene::IMeshBuffer* mesh, s32 type, u32 count, u32 first = 0, s32 base = 0, u32 instances = 0, u32 firstInstance = 0)
	{
		video::SDrawRange r;
		r.ElementCount = count;
		r.FirstElement = first;
		r.BaseVertex = base;
		r.InstanceCount = instances;
		r.FirstInstance = firstInstance;
		On->setMaterial(flat(type));
		return On->drawMeshBufferRange(mesh, r);
	}

	void compute(s32 type, DrawBuffer* a, DrawBuffer* b = 0, u32 groups = 1)
	{
		On->setMaterial(flat(type));
		On->bindComputeBuffer(0, a, video::EHBT_COMPUTE);
		if (b)
			On->bindComputeBuffer(1, b, video::EHBT_COMPUTE);
		On->dispatchComputeShaderBound(core::vector3d<u32>(groups, 1, 1));
		On->unbindComputeResources();
		On->computeBarrierAll();
	}

	//! The grey of the columns in groups of `width` pixels, from the left. -1: not looked at.
	void columns(std::initializer_list<long> want, const char* what, u32 width = 4, u32 y = 5)
	{
		u32 x = width / 2;
		for (long grey : want)
		{
			char text[120];
			sprintf_s(text, "%s, column %u", what, x / width);
			if (grey >= 0)
				expect(P.at(x, y), grey, text);
			x += width;
		}
	}
};

static void drawRanges(SDrawTest& t)
{
	// ---- three meshes in one pair of buffers, and the first again through indices that are 7 too high
	DrawMesh* packed = new DrawMesh(t.Plain);
	drawColumns(packed, 0, 8, 60);
	const SDrawVertex triangle[3] = { { drawX(8), -1, .5f, 120 }, { drawX(8), 7, .5f, 120 }, { drawX(16), -1, .5f, 120 } };
	for (const SDrawVertex& v : triangle)
		packed->getVertexBuffer(0)->addVertex(&v);
	drawColumns(packed, 16, 24, 180);
	drawIndices(packed, 0);
	drawIndices(packed, 0, 3);
	drawIndices(packed, 0);
	drawIndices(packed, 7);
	bool drawn = false;
	t.frame(20, [&]
	{
		drawn = t.range(packed, t.Value, 6) && t.range(packed, t.Value, 3, 6, 4) && t.range(packed, t.Value, 6, 9, 7);
	});
	t.expectTrue(drawn, "three ranges accepted");
	t.columns({ 60, 120, 180, 20 }, "three meshes in one buffer pair", 8, 28);
	t.frame(20, [&] { t.range(packed, t.Value, 3, 6, 4); });
	t.columns({ 20, 120, 20, 20 }, "the second alone", 8, 28);
	t.frame(20, [&] { t.range(packed, t.Value, 0, 15, -7); });
	t.columns({ 60, 20, 20, 20 }, "a negative base vertex, all indices from the first on", 8);
	t.frame(20, [&] { t.range(packed, t.Value, 6, 15); });
	t.columns({ 20, 20, 180, 20 }, "a first index alone", 8);

	// ---- a second mesh buffer on the same vertices, with 32 bit indices
	DrawMesh* other = new DrawMesh(t.Plain, video::EIT_32BIT);
	other->setVertexBuffer(packed->getVertexBuffer(0), 0);
	drawIndices(other, 0);
	drawIndices(other, 0);
	t.frame(20, [&]
	{
		t.range(other, t.Value, 6, 6, 7);
		t.range(packed, t.Value, 6);
		t.range(other, t.Value, 3, 0, 4);
	});
	t.columns({ 60, 120, 180, 20 }, "two mesh buffers sharing the vertices", 8, 28);

	// ---- what the shader sees. Vertices 4 to 7 are the quad, record n puts it into column n.
	DrawMesh* instanced = new DrawMesh(t.Instanced);
	DrawMesh* list = new DrawMesh(t.Instanced);
	DrawRecords* records = new DrawRecords();
	for (u32 i = 0; i < 8; ++i)
	{
		const SDrawRecord r = { i * .25f, 10.f + 20 * i };
		records->addVertex(&r);
	}
	for (DrawMesh* mesh : { instanced, list })
	{
		drawColumns(mesh, 0, 0, 0, mesh == list);
		drawColumns(mesh, 0, 4, 0, mesh == list);
		mesh->addVertexBuffer(records);
	}
	drawIndices(instanced, 0);
	drawIndices(instanced, 4);
	t.frame(0, [&] { t.range(instanced, t.Instance, 6, 0, 4, 2, 3); });
	t.columns({ 0, 0, 0, 10, 30, 0, 0, 0 }, "SV_InstanceID starts at 0 whatever the first instance");
	t.frame(0, [&] { t.range(instanced, t.Record, 6, 0, 4, 2, 3); });
	t.columns({ 0, 0, 0, 70, 90, 0, 0, 0 }, "the first instance picks the record");
	t.frame(0, [&] { t.range(instanced, t.Record, 6, 0, 4, 0, 5); });
	t.columns({ 0, 0, 0, 0, 0, 110, 130, 150 }, "all instances from the first on");
	t.frame(0, [&] { t.range(instanced, t.Vertex, 6, 0, 4, 1, 0); t.range(instanced, t.Vertex, 6, 6, 0, 1, 1); });
	t.columns({ 10, 90, 0 }, "SV_VertexID is the index without the base vertex");
	t.frame(0, [&] { t.range(list, t.Vertex, 6, 6, 0, 1, 0); t.range(list, t.Instance, 6, 6, 0, 2, 6); });
	t.columns({ 10, 0, 0, 0, 0, 0, 10, 30 }, "without indices both start at 0");
	t.frame(0, [&] { t.On->setMaterial(flat(t.Record)); t.On->drawMeshBuffer(instanced); });
	t.columns({ 10, 30, 50, 70, 90, 110, 130, 150 }, "drawMeshBuffer() of the same mesh");

	// ---- instance step rates
	if (t.D->queryFeature(video::EVDF_INSTANCE_STEP_RATE))
	{
		DrawMesh* stepped = new DrawMesh(t.Stepped);
		drawColumns(stepped, 0, 4, 0);
		drawIndices(stepped, 0);
		DrawRecords* four = new DrawRecords();
		for (u32 i = 0; i < 4; ++i)
		{
			const SDrawRecord r = { 0, 10.f + 20 * i };
			four->addVertex(&r);
		}
		stepped->addVertexBuffer(four);
		auto all = [&] { t.On->setMaterial(flat(t.Step)); t.On->drawMeshBuffer(stepped); };
		t.Stepped->setInstanceDataStepRate(video::EIDSR_PER_INSTANCE, 1, 2);
		t.frame(0, all);
		t.columns({ 10, 10, 30, 30, 50, 50, 70, 70 }, "step rate 2");
		t.frame(0, [&] { t.range(stepped, t.Step, 6, 0, 0, 3, 1); });
		t.columns({ 30, 30, 50, 0, 0, 0, 0, 0 }, "step rate 2 from the second record on");
		t.frame(0, [&] { t.range(stepped, t.Step, 6, 0, 0, 0, 1); });
		t.columns({ 30, 30, 50, 50, 70, 70, 0, 0 }, "step rate 2, all from the second record on");
		t.frame(0, [&] { drawn = t.range(stepped, t.Step, 6, 0, 0, 7, 1); });
		t.expectTrue(!drawn, "step rate 2: more instances than the records give are refused");
		t.Stepped->setInstanceDataStepRate(video::EIDSR_PER_INSTANCE, 1, 4);
		t.frame(0, all);
		t.columns({ 10, 10, 10, 10, 30, 30, 30, 30 }, "step rate 4, the same descriptor");
		t.Stepped->setInstanceDataStepRate(video::EIDSR_PER_INSTANCE, 1);
		t.frame(0, all);
		t.columns({ 10, 30, 50, 70, 0, 0, 0, 0 }, "step rate 1 again");
		four->drop();
		stepped->drop();
	}
	else
		printf("SKIP: instance step rates above 1, no EVDF_INSTANCE_STEP_RATE\n");

	// ---- refused, and nothing drawn
	DrawMesh* empty = new DrawMesh(t.Plain);
	bool any = false;
	t.frame(20, [&]
	{
		any |= t.range(packed, t.Value, 7, 15);
		any |= t.range(packed, t.Value, 0, 21);
		any |= t.range(packed, t.Value, ~0u, 6);
		any |= t.range(packed, t.Value, 6, ~0u);
		any |= t.range(packed, t.Value, 6, 0, 11);
		any |= t.range(instanced, t.Record, 6, 0, 4, 9, 0);
		any |= t.range(instanced, t.Record, 6, 0, 4, 1, 8);
		any |= t.range(instanced, t.Record, 6, 0, 4, ~0u, 7);
		any |= t.range(list, t.Record, 6, 7);
		any |= t.range(list, t.Record, 6, 0, 1);
		any |= t.range(empty, t.Value, 0);
		any |= t.range(0, t.Value, 0);
	});
	t.expectTrue(!any, "ranges past the end are refused");
	t.columns({ 20, 20, 20, 20 }, "refused ranges draw nothing", 8);

	empty->drop();
	records->drop();
	list->drop();
	instanced->drop();
	other->drop();
	packed->drop();
}

static void drawIndirects(SDrawTest& t)
{
	if (!t.D->queryFeature(video::EVDF_MULTI_DRAW_INDIRECT))
	{
		printf("SKIP: indirect draws, no EVDF_MULTI_DRAW_INDIRECT\n");
		return;
	}
	const u32 indirect = video::EHBF_DRAW_INDIRECT_ARGS;

	// ---- arguments from a compute shader, vertices from the vertex shader
	DrawMesh* made = new DrawMesh(t.Plain);
	DrawBuffer* args = drawBuffer(16, indirect);
	video::SIndirectDraw draw;
	draw.Arguments = args;
	bool drawn = false;
	t.frame(20, [&]
	{
		t.compute(t.Arguments, args);
		t.On->setMaterial(flat(t.Made));
		drawn = t.On->drawMeshBufferIndirect(made, draw);
	});
	t.expectTrue(drawn, "indirect draw without buffers accepted");
	t.columns({ 40, 80, 20, 20 }, "indirect draw without buffers");
	draw.ArgumentOffset = 32;
	t.frame(20, [&] { t.On->setMaterial(flat(t.Made)); t.On->drawMeshBufferIndirect(made, draw); });
	t.columns({ 40, 20, 20, 20 }, "SV_VertexID starts at 0 in an indirect draw too");

	// ---- three meshes of one buffer pair by one call: record n belongs to draw n
	DrawMesh* packed = new DrawMesh(t.Instanced);
	drawColumns(packed, 0, 8, 0);
	drawColumns(packed, 8, 16, 0);
	drawColumns(packed, 16, 24, 0);
	drawIndices(packed, 0);
	drawIndices(packed, 0);
	DrawRecords* records = new DrawRecords();
	DrawBuffer* instances = drawBuffer(6, video::EHBF_VERTEX_ADDITIONAL_BIND);
	for (u32 i = 0; i < 3; ++i)
	{
		const SDrawRecord r = { 0, 50.f + 50 * i }, moved = { .5f, 60.f + 50 * i };
		records->addVertex(&r);
		u32 bits[2];
		memcpy(bits, &moved, sizeof(bits));
		instances->SetElement(2 * i, bits[0]);
		instances->SetElement(2 * i + 1, bits[1]);
	}
	packed->addVertexBuffer(records);
	DrawBuffer* three = drawBuffer(18, indirect);
	for (u32 i = 0; i < 3; ++i)
	{
		const u32 record[6] = { 6, 1, 6 * (i % 2), 4 * i, i, 12345 };
		for (u32 k = 0; k < 6; ++k)
			three->SetElement(6 * i + k, record[k]);
	}
	video::SIndirectDraw many;
	many.Arguments = three;
	many.ArgumentStride = 24;
	many.MaxDrawCount = 3;
	t.frame(20, [&] { t.On->setMaterial(flat(t.Record)); drawn = t.On->drawMeshBufferIndirect(packed, many); });
	t.expectTrue(drawn, "three draws of one call accepted");
	t.columns({ 50, 100, 150, 20 }, "three draws of one call, each with its own record", 8);
	many.InstanceBuffer = instances;
	many.InstanceStride = 8;
	t.frame(20, [&] { t.On->setMaterial(flat(t.Record)); t.On->drawMeshBufferIndirect(packed, many); });
	t.columns({ 20, 60, 110, 160 }, "the same with the records of a compute buffer", 8);
	t.frame(20, [&] { t.On->setMaterial(flat(t.Record)); t.On->drawMeshBufferInstancedIndirect(packed, instances, 8, three, 24); });
	t.columns({ 20, 20, 110, 20 }, "drawMeshBufferInstancedIndirect()", 8);

	// ---- 10000 objects, of which a compute shader keeps 1024: one for each pixel
	DrawMesh* objects = new DrawMesh(t.Instanced);
	DrawRecords* ids = new DrawRecords();
	const SDrawVertex corners[4] = { { -1, .9375f, .5f, 0 }, { -1, 1, .5f, 0 }, { -.9375f, 1, .5f, 0 }, { -.9375f, .9375f, .5f, 0 } };
	for (const SDrawVertex& v : corners)
		objects->getVertexBuffer(0)->addVertex(&v);
	drawIndices(objects, 0);
	for (u32 i = 0; i < 10000; ++i)
	{
		const SDrawRecord r = { (f32)i, i % 7 == 3 ? 50.f + i / 7 % 100 : 255.f };
		ids->addVertex(&r);
	}
	objects->addVertexBuffer(ids);
	DrawBuffer *survivors = drawBuffer(5 * 10000, indirect), *count = drawBuffer(4, indirect);
	video::SIndirectDraw culled;
	culled.Arguments = survivors;
	culled.Count = count;
	culled.CountOffset = 4;
	culled.MaxDrawCount = 10000;
	auto cull = [&]
	{
		t.compute(t.Clear, count);
		t.compute(t.Cull, survivors, count, 100);
		t.On->setMaterial(flat(t.Object));
		drawn = t.On->drawMeshBufferIndirect(objects, culled);
	};
	auto painted = [&](bool right)
	{
		long found = 0;
		for (u32 i = 0; i < 1024; ++i)
			found += right ? close(t.P.at(i % 32, i / 32), 50 + i % 100) : t.P.at(i % 32, i / 32) != 0;
		return found;
	};
	t.frame(0, cull);
	if (t.D->queryFeature(video::EVDF_INDIRECT_COUNT))
	{
		t.expectTrue(drawn, "a draw count written by the GPU accepted");
		t.expectTrue(painted(true) == 1024, "the survivors of 10000 objects drawn by one call", painted(true), 1024);
		culled.MaxDrawCount = 100;
		t.frame(0, cull);
		t.expectTrue(painted(false) == 100, "MaxDrawCount limits the count of the GPU", painted(false), 100);
	}
	else
	{
		t.expectTrue(!drawn && painted(false) == 0, "a draw count is refused without EVDF_INDIRECT_COUNT");
		printf("SKIP: draw counts written by the GPU, no EVDF_INDIRECT_COUNT\n");
	}

	// ---- refused
	bool any = false;
	DrawBuffer* noFlag = drawBuffer(64, 0);
	t.frame(20, [&]
	{
		t.On->setMaterial(flat(t.Record));
		auto refused = [&](void (*change)(video::SIndirectDraw&))
		{
			video::SIndirectDraw bad = many;
			change(bad);
			any |= t.On->drawMeshBufferIndirect(packed, bad);
		};
		refused([](video::SIndirectDraw& d) { d.MaxDrawCount = 4; });
		refused([](video::SIndirectDraw& d) { d.MaxDrawCount = ~0u; });
		refused([](video::SIndirectDraw& d) { d.ArgumentOffset = 8; });
		refused([](video::SIndirectDraw& d) { d.ArgumentOffset = 2; d.MaxDrawCount = 1; });
		refused([](video::SIndirectDraw& d) { d.ArgumentStride = 16; });
		refused([](video::SIndirectDraw& d) { d.InstanceStride = 12; });
		refused([](video::SIndirectDraw& d) { d.InstanceBuffer = d.Arguments; });
		refused([](video::SIndirectDraw& d) { d.Arguments = 0; });
		video::SIndirectDraw bad = many;
		bad.Arguments = noFlag;
		any |= t.On->drawMeshBufferIndirect(packed, bad);
		any |= t.On->drawMeshBufferIndirect(0, many);
	});
	t.expectTrue(!any, "wrong indirect draws are refused");
	t.columns({ 20, 20, 20, 20 }, "refused indirect draws draw nothing", 8);

	noFlag->drop();
	count->drop();
	survivors->drop();
	ids->drop();
	objects->drop();
	three->drop();
	instances->drop();
	records->drop();
	packed->drop();
	args->drop();
	made->drop();
}

static void drawPrimitiveTypes(SDrawTest& t)
{
	auto mesh = [&](scene::E_PRIMITIVE_TYPE type, u32 count, f32 step)
	{
		DrawMesh* m = new DrawMesh(t.Plain);
		m->setPrimitiveType(type);
		for (u32 i = 0; i < count; ++i)
		{
			const SDrawVertex v = { 0, 0, .5f, step * (i + 1) };
			m->getVertexBuffer(0)->addVertex(&v);
		}
		return m;
	};

	if (t.D->queryFeature(video::EVDF_TESSELLATION))
	{
		// Heights 200 at the four inner points: (3 t (1 - t))^2 * 200 on the diagonal.
		DrawMesh* bezier = new DrawMesh(t.Plain);
		bezier->setPrimitiveType(scene::EPT_PATCHES_16);
		for (u32 i = 0; i < 16; ++i)
		{
			const u32 x = i % 4, y = i / 4;
			const SDrawVertex v = { x / 1.5f - 1, y / 1.5f - 1, .5f, x % 3 && y % 3 ? 200.f : 0.f };
			bezier->getVertexBuffer(0)->addVertex(&v);
		}
		t.frame(20, [&] { t.On->setMaterial(flat(t.Bezier)); t.On->drawMeshBuffer(bezier); });
		for (u32 at : { 2u, 8u, 16u, 25u })
		{
			const f64 u = (at + .5) / 32, h = 3 * u * (1 - u);
			char text[80];
			sprintf_s(text, "Bezier patch of 16 points, pixel %u", at);
			t.expect(t.P.at(at, at), (long)(h * h * 200 + .5), text);
		}
		DrawMesh *one = mesh(scene::EPT_PATCHES_1, 4, 40), *three = mesh(scene::EPT_PATCHES_3, 3, 50), *most = mesh(scene::EPT_PATCHES_32, 32, 6);
		t.frame(20, [&] { t.range(one, t.Patch1, 1, 2); });
		t.expect(t.P.at(5, 5), 120, "the third patch of 1 point");
		t.frame(20, [&] { t.On->setMaterial(flat(t.Patch32)); t.On->drawMeshBuffer(most); });
		t.expect(t.P.at(5, 5), 99, "a patch of 32 points");
		for (scene::E_PRIMITIVE_TYPE type : { scene::EPT_PATCHES_3, scene::EPT_CONTROL_POINT, scene::EPT_TRIANGLES })
		{
			three->setPrimitiveType(type);
			t.frame(20, [&] { t.On->setMaterial(flat(t.Patch3)); t.On->drawMeshBuffer(three); });
			t.expect(t.P.at(5, 5), 100, "a patch of 3 points, also as control points and triangles");
		}
		bool drawn = true;
		t.frame(20, [&] { drawn = t.range(most, t.Value, 0); });
		t.expectTrue(!drawn, "patches without a hull shader are refused");
		t.expect(t.P.at(16, 16), 20, "patches without a hull shader draw nothing");
		most->drop();
		three->drop();
		one->drop();
		bezier->drop();
	}
	else
		printf("SKIP: patches, no EVDF_TESSELLATION\n");

	if (!t.D->queryFeature(video::EVDF_GEOMETRY_SHADER_5_0))
	{
		printf("SKIP: primitives with adjacency, no geometry shader\n");
		return;
	}
	DrawMesh *triangles = mesh(scene::EPT_TRIANGLES_ADJACENCY, 12, 10), *lines = mesh(scene::EPT_LINES_ADJACENCY, 8, 10);
	t.frame(0, [&] { t.On->setMaterial(flat(t.TriangleAdjacency)); t.On->drawMeshBuffer(triangles); });
	t.columns({ 10, 20, 30, 40, 50, 60, 0 }, "triangles with adjacency");
	t.columns({ 70, 80, 90, 100, 110, 120, 0 }, "triangles with adjacency, the second", 4, 12);
	t.frame(0, [&] { t.On->setMaterial(flat(t.LineAdjacency)); t.On->drawMeshBuffer(lines); });
	t.columns({ 10, 20, 30, 40, 0 }, "lines with adjacency");
	t.columns({ 50, 60, 70, 80, 0 }, "lines with adjacency, the second", 4, 12);
	DrawMesh *triangleStrip = mesh(scene::EPT_TRIANGLE_STRIP_ADJACENCY, 8, 10), *lineStrip = mesh(scene::EPT_LINE_STRIP_ADJACENCY, 5, 10);
	t.frame(0, [&] { t.On->setMaterial(flat(t.LineAdjacency)); t.On->drawMeshBuffer(lineStrip); });
	t.columns({ 10, 20, 30, 40, 0 }, "line strip with adjacency");
	t.columns({ 20, 30, 40, 50, 0 }, "line strip with adjacency, the second", 4, 12);
	t.frame(0, [&] { t.On->setMaterial(flat(t.TriangleAdjacency)); t.On->drawMeshBuffer(triangleStrip); });
	t.columns({ 10, 20, 30, 70, 50, 40, 0 }, "triangle strip with adjacency");
	t.columns({ 30, 60, 70, 80, 50, 10, 0 }, "triangle strip with adjacency, the second", 4, 12);

	// The neighbour across the second edge is folded back over the triangle.
	DrawMesh* folded = new DrawMesh(t.Plain);
	folded->setPrimitiveType(scene::EPT_TRIANGLES_ADJACENCY);
	const SDrawVertex v[6] = { { -.5f, -.5f, .5f, 0 }, { -.6f, .5f, .5f, 0 }, { 0, .5f, .5f, 0 }, { -.3f, -.4f, .5f, 0 }, { .5f, -.5f, .5f, 0 }, { 0, -.9f, .5f, 0 } };
	for (const SDrawVertex& corner : v)
		folded->getVertexBuffer(0)->addVertex(&corner);
	t.frame(0, [&] { t.On->setMaterial(flat(t.Silhouette)); t.On->drawMeshBuffer(folded); });
	t.columns({ 100, 200, 100, 0 }, "silhouette of a folded triangle");

	// Without a geometry shader the neighbours are skipped.
	DrawMesh* big = new DrawMesh(t.Plain);
	big->setPrimitiveType(scene::EPT_TRIANGLES_ADJACENCY);
	const SDrawVertex w[6] = { { -1, -1, .5f, 90 }, { 9, 9, .5f, 250 }, { -1, 3, .5f, 90 }, { 9, 9, .5f, 250 }, { 3, -1, .5f, 90 }, { 9, 9, .5f, 250 } };
	for (const SDrawVertex& corner : w)
		big->getVertexBuffer(0)->addVertex(&corner);
	t.frame(0, [&] { t.On->setMaterial(flat(t.Value)); t.On->drawMeshBuffer(big); });
	t.columns({ 90, 90, 90, 90 }, "adjacency without a geometry shader", 8);

	big->drop();
	folded->drop();
	lineStrip->drop();
	triangleStrip->drop();
	lines->drop();
	triangles->drop();
}

static void drawIndexKinds(SDrawTest& t)
{
	// ---- the highest index cuts a strip. A quad in the columns 0 and 2, the second at the vertices around 0xffff.
	for (bool wide : { false, true })
	{
		DrawMesh *triangles = new DrawMesh(t.Plain, wide ? video::EIT_32BIT : video::EIT_16BIT), *lines = new DrawMesh(t.Plain, wide ? video::EIT_32BIT : video::EIT_16BIT);
		const u32 cut = wide ? 0xffffffff : 0xffff, second = wide ? 0xfffe : 4;
		drawColumns(triangles, 0, 8, 60);
		drawColumns(lines, 0, 8, 60);
		const SDrawVertex away = { 0, 0, .5f, 250 };
		for (u32 i = 4; i < second; ++i)
		{
			triangles->getVertexBuffer(0)->addVertex(&away);
			lines->getVertexBuffer(0)->addVertex(&away);
		}
		drawColumns(triangles, 16, 24, 180);
		drawColumns(lines, 16, 24, 180);
		for (scene::IMeshBuffer* mesh : { triangles, lines })
		{
			for (u32 first : { 0u, second })
			{
				if (first)
					mesh->getIndexBuffer()->addIndex(cut);
				for (u32 corner : { 0u, 1u, 3u, 2u })
					mesh->getIndexBuffer()->addIndex(first + corner);
			}
		}
		triangles->setPrimitiveType(scene::EPT_TRIANGLE_STRIP);
		lines->setPrimitiveType(scene::EPT_LINE_STRIP);
		const std::string kind = wide ? " strip with 32 bit indices" : " strip with 16 bit indices";
		t.frame(20, [&] { t.On->setMaterial(flat(t.Value)); t.On->drawMeshBuffer(triangles); });
		t.columns({ 60, 20, 180, 20 }, ("a cut triangle" + kind).c_str(), 8, 16);
		t.frame(20, [&] { t.range(triangles, t.Value, 5, 4); });
		t.columns({ 20, 20, 180, 20 }, ("from the cut on, a triangle" + kind).c_str(), 8, 16);
		// Up, down to the right, up again: only the diagonals cross the inner columns.
		t.frame(20, [&] { t.On->setMaterial(flat(t.Value)); t.On->drawMeshBuffer(lines); });
		long left = 0, between = 0, right = 0;
		for (u32 y = 0; y < 32; ++y)
			for (u32 x = 1; x < 31; ++x)
				(x < 9 ? left : x < 15 ? between : right) += t.P.at(x, y) != 20;
		t.expectTrue(left > 20 && right > 20, ("both parts of a cut line" + kind).c_str(), left * 1000 + right, 20020);
		t.expectTrue(between == 0, ("nothing between the parts of a cut line" + kind).c_str(), between, 0);
		lines->drop();
		triangles->drop();
	}

	// ---- points through an index buffer
	DrawMesh *points = new DrawMesh(t.Plain), *instanced = new DrawMesh(t.Instanced);
	DrawRecords* records = new DrawRecords();
	for (u32 i = 0; i < 4; ++i)
	{
		const SDrawVertex v = { drawX(4 * i + 2.5f), 1 - 5.5f / 16, .5f, 50.f + 50 * i }, first = { drawX(i ? 1.5f : 2.5f), 1 - 5.5f / 16, .5f, 0 };
		const SDrawRecord r = { i * .25f, 10.f + 20 * i };
		points->getVertexBuffer(0)->addVertex(&v);
		instanced->getVertexBuffer(0)->addVertex(&first);
		records->addVertex(&r);
	}
	instanced->addVertexBuffer(records);
	points->setPrimitiveType(scene::EPT_POINTS);
	instanced->setPrimitiveType(scene::EPT_POINTS);
	t.frame(20, [&] { t.On->setMaterial(flat(t.Value)); t.On->drawMeshBuffer(points); });
	t.columns({ 50, 100, 150, 200, 20 }, "points without indices");
	points->getIndexBuffer()->addIndex(2);
	points->getIndexBuffer()->addIndex(0);
	points->setDirty(scene::EBT_INDEX);
	instanced->getIndexBuffer()->addIndex(0);
	t.frame(20, [&] { t.On->setMaterial(flat(t.Value)); t.On->drawMeshBuffer(points); });
	t.columns({ 50, 20, 150, 20, 20 }, "points by their indices");
	t.frame(20, [&] { t.On->setMaterial(flat(t.Record)); t.On->drawMeshBuffer(instanced); });
	t.columns({ 10, 30, 50, 70, 20 }, "instances of an indexed point");
	t.expect(t.P.at(1, 5), 20, "the vertices that no index names are not drawn");
	records->drop();
	instanced->drop();
	points->drop();
}

static void drawStreams(SDrawTest& t)
{
	if (!t.D->queryFeature(video::EVDF_STREAM_OUTPUT_BUFFERS))
	{
		printf("SKIP: several stream output buffers, no EVDF_STREAM_OUTPUT_BUFFERS\n");
		return;
	}
	// Ten points in the middle of the pixels 1, 4, 7... of row 8.
	DrawMesh* points = new DrawMesh(t.Plain);
	points->setPrimitiveType(scene::EPT_POINTS);
	for (u32 i = 0; i < 10; ++i)
	{
		const SDrawVertex v = { drawX(3 * i + 1.5f), 1 - 8.5f / 16, .5f, (f32)i };
		points->getVertexBuffer(0)->addVertex(&v);
	}
	auto stream = [&](auto* buffer, u32 capacity, auto zero)
	{
		buffer->setBufferType(scene::EBT_STREAM);
		buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
		for (u32 i = 0; i < capacity; ++i)
			buffer->addVertex(&zero);
		buffer->setDirty();
		return buffer;
	};
	auto target = [&](u32 capacity)
	{
		DrawMesh* m = new DrawMesh(t.Plain);
		m->setPrimitiveType(scene::EPT_POINTS);
		stream(m->getVertexBuffer(0), capacity, SDrawVertex());
		return m;
	};
	auto buffers = [](std::initializer_list<scene::IVertexBuffer*> list)
	{
		core::array<scene::IVertexBuffer*> out;
		for (scene::IVertexBuffer* buffer : list)
			out.push_back(buffer);
		return out;
	};
	const core::array<scene::IVertexBuffer*> none;
	auto counted = [&](u32 index, long written, long needed, const char* what)
	{
		video::SStreamOutputResult result;
		const bool got = t.On->getStreamOutputResult(result, index, true);
		if (t.Control)
			t.expectTrue(!got, "a deferred context has no stream output results");
		else
			t.expectTrue(got && (long)result.PrimitivesWritten == written && (long)result.PrimitivesNeeded == needed, what,
				got ? (long)(result.PrimitivesWritten * 1000 + result.PrimitivesNeeded) : -1, written * 1000 + needed);
	};

	// ---- one input split over two streams, the first buffer too small
	DrawMesh *even = target(3), *odd = target(8);
	bool bound = false, ended = false;
	t.frame(20, [&]
	{
		bound = t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), odd->getVertexBuffer(0) }));
		t.On->setMaterial(flat(t.TwoStreams));
		t.On->drawMeshBuffer(points);
		ended = t.On->setStreamOutputBuffers(none);
		t.On->setMaterial(flat(t.Value));
		t.On->drawMeshBuffer(even);
		t.On->drawMeshBuffer(odd);
	});
	t.expectTrue(bound && ended, "two stream output buffers bound and unbound");
	for (u32 i = 0; i < 10; ++i)
	{
		char text[80];
		sprintf_s(text, "point %u of two streams", i);
		t.expect(t.P.at(3 * i + 1, 8), i % 2 || i < 6 ? 100 + i : 20, text);
	}
	counted(0, 3, 5, "the stream of the buffer that is too small: 3 written, 5 needed");
	counted(1, 5, 5, "the other stream");
	counted(2, 0, 0, "a stream nobody writes");

	// ---- one stream over two buffers, drawn from both
	DrawMesh* split = new DrawMesh(t.Split);
	split->setPrimitiveType(scene::EPT_POINTS);
	auto* positions = stream(new scene::CVertexBuffer<core::vector3df>(), 10, core::vector3df());
	auto* values = stream(new scene::CVertexBuffer<f32>(), 10, 0.f);
	split->setVertexBuffer(positions, 0);
	split->addVertexBuffer(values);
	t.frame(20, [&]
	{
		t.On->setStreamOutputBuffers(buffers({ positions, values }));
		t.On->setMaterial(flat(t.OneStream));
		t.On->drawMeshBuffer(points);
		t.On->setStreamOutputBuffers(none);
		t.On->setMaterial(flat(t.Value));
		t.On->drawMeshBuffer(split);
	});
	t.expect(t.P.at(1, 8), 100, "one stream in two buffers, the first point");
	t.expect(t.P.at(28, 8), 109, "one stream in two buffers, the last point");
	counted(0, 10, 10, "one stream in two buffers");

	// ---- four streams; draws of one capture append, over a submission in between
	scene::CVertexBuffer<f32>* four[4];
	core::array<scene::IVertexBuffer*> all;
	for (u32 i = 0; i < 4; ++i)
	{
		four[i] = stream(new scene::CVertexBuffer<f32>(), 12, 0.f);
		all.push_back(four[i]);
	}
	DrawBuffer* args = drawBuffer(16, video::EHBF_DRAW_INDIRECT_ARGS);
	long read = -1;
	t.frame(20, [&]
	{
		t.On->setStreamOutputBuffers(all);
		t.On->setMaterial(flat(t.FourStreams));
		t.On->drawMeshBuffer(points);
		if (!t.Control)
		{
			t.compute(t.Arguments, args);
			args->downloadFromGPU();
			read = args->getElement(0);
			t.On->setMaterial(flat(t.FourStreams));
		}
		t.On->drawMeshBuffer(points);
		t.On->setStreamOutputBuffers(none);
		if (!t.Control)
			counted(1, 10, 10, "counts read in the scene that captures");
	});
	t.expectTrue(t.Control || read == 12, "a readback in the middle of a capture", read, 12);
	counted(0, 12, 20, "four streams: the first");
	counted(1, 10, 10, "four streams: the second");
	counted(2, 6, 6, "four streams: the third");
	counted(3, 2, 2, "four streams: the fourth");

	// ---- a capture goes on over render passes, and may begin in one and end in another
	static video::ITexture* pass;
	if (!t.Control)
		pass = t.D->addRenderTargetTexture(core::dimension2d<u32>(16, 16), "drawsPass", video::ECF_A8R8G8B8);
	t.frame(20, [&]
	{
		video::SRenderPassDesc desc;
		desc.Color.push_back(video::SRenderPassTarget());
		desc.Color[0].Texture = pass;
		desc.Color[0].Clear = true;
		t.On->setRenderPass(desc);
		t.On->setStreamOutputBuffers(all);
		t.On->setMaterial(flat(t.FourStreams));
		t.On->drawMeshBuffer(points);
		t.On->setRenderTarget(t.Target, false, false, video::SColor(0));
		t.On->drawMeshBuffer(points);
		t.On->setRenderPass(desc);
		t.On->drawMeshBuffer(points);
		t.On->setStreamOutputBuffers(none);
		t.On->setRenderTarget(t.Target, false, false, video::SColor(0));
		t.On->setMaterial(flat(t.Value));
		t.On->drawMeshBuffer(points);
	});
	counted(0, 12, 30, "a capture over three passes: the first stream");
	counted(1, 12, 15, "a capture over three passes: the second");
	counted(2, 9, 9, "a capture over three passes: the third");
	t.expect(t.P.at(4, 8), 1, "a draw after a capture over three passes");

	// ---- the classic call, which replaces a capture
	t.frame(20, [&]
	{
		t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), odd->getVertexBuffer(0) }));
		t.On->setStreamOutputBuffer(odd->getVertexBuffer(0));
		t.On->setMaterial(flat(t.TwoStreams));
		t.On->setStreamOutputBuffer(0);
	});
	counted(0, 0, 0, "a capture without a draw");

	// ---- a material without outputs draws as usual and captures nothing
	DrawMesh* quad = new DrawMesh(t.Plain);
	drawColumns(quad, 0, 8, 70);
	drawIndices(quad, 0);
	t.frame(20, [&]
	{
		t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), odd->getVertexBuffer(0) }));
		t.On->setMaterial(flat(t.Value));
		t.On->drawMeshBuffer(quad);
		t.On->setMaterial(flat(t.TwoStreams));
		t.On->drawMeshBuffer(points);
		t.On->setMaterial(flat(t.Value));
		t.On->drawMeshBuffer(quad);
		t.On->setStreamOutputBuffers(none);
		t.On->drawMeshBuffer(odd);
	});
	t.columns({ 70, 20 }, "a plain material during a capture", 8, 20);
	t.expect(t.P.at(28, 8), 109, "the capture between two plain draws");
	counted(1, 5, 5, "plain draws are not counted");
	quad->drop();

	// ---- refused, and nothing bound afterwards
	bool any = false;
	scene::CVertexBuffer<f32>* more[1] = { stream(new scene::CVertexBuffer<f32>(), 1, 0.f) };
	t.frame(20, [&]
	{
		any |= t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), 0 }));
		any |= t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), even->getVertexBuffer(0) }));
		any |= t.On->setStreamOutputBuffers(buffers({ even->getVertexBuffer(0), points->getVertexBuffer(0) }));
		any |= t.On->setStreamOutputBuffers(buffers({ four[0], four[1], four[2], four[3], more[0] }));
	});
	t.expectTrue(!any, "wrong stream output buffers are refused");

	more[0]->drop();
	args->drop();
	for (scene::IVertexBuffer* buffer : four)
		buffer->drop();
	values->drop();
	positions->drop();
	split->drop();
	odd->drop();
	even->drop();
	points->drop();
}

//! Vertices that change with every frame, or several times in one: a draw keeps those of its call, also while the
//! GPU is behind.
static void drawUpdates(SDrawTest& t)
{
	// Large enough for the memory of the drivers to go round many times.
	const u32 counts[2] = { 2 * 1024 * 1024 / sizeof(SDrawVertex), 512 };
	DrawMesh* meshes[2] = { new DrawMesh(t.Plain, video::EIT_16BIT), new DrawMesh(t.Plain, video::EIT_16BIT) };
	for (DrawMesh* mesh : meshes)
	{
		mesh->setHardwareMappingHint(scene::EHM_DYNAMIC, scene::EBT_VERTEX);
		mesh->getVertexBuffer(0)->set_used(counts[mesh == meshes[1]]);
		memset(mesh->getVertexBuffer(0)->getVertices(), 0, mesh->getVertexBuffer(0)->getVertexCount() * sizeof(SDrawVertex));
	}
	auto column = [&](video::IVideoDriver* on, DrawMesh* mesh, u32 x)
	{
		const f32 l = drawX((f32)x), r = drawX(x + 1.f), grey = 40.f + 6 * x;
		const SDrawVertex quad[6] = { { l, -1, .5f, grey }, { l, 1, .5f, grey }, { r, 1, .5f, grey },
			{ l, -1, .5f, grey }, { r, 1, .5f, grey }, { r, -1, .5f, grey } };
		memcpy(mesh->getVertexBuffer(0)->getVertices(), quad, sizeof(quad));
		mesh->getVertexBuffer(0)->setDirty();
		on->setMaterial(flat(t.Value));
		on->drawMeshBuffer(mesh);
	};
	auto expectColumns = [&](const char* what)
	{
		const u8* p = static_cast<const u8*>(t.Target->lock(video::ETLM_READ_ONLY));
		for (u32 x = 0; p && x < 32; ++x)
		{
			char text[120];
			sprintf_s(text, "%s, column %u", what, x);
			t.expect(p[5 * t.Target->getPitch() + 4 * x], 40 + 6 * x, text);
		}
		t.Target->unlock();
	};

	for (u32 perFrame : { 1u, 8u })
	{
		DrawMesh* mesh = meshes[perFrame > 1];
		std::vector<double> times;
		for (u32 x = 0; x < 32; x += perFrame)
		{
			t.Device->run();
			t.D->beginScene(true, true, video::SColor(255, 0, 0, 0));
			if (t.Control)
				t.Control->beginRecording();
			t.On->setRenderTarget(t.Target, x == 0, true, video::SColor(255, 30, 30, 30));
			for (u32 i = 0; i < perFrame; ++i)
			{
				const auto start = std::chrono::steady_clock::now();
				column(t.On, mesh, x + i);
				times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
			}
			t.On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
			if (t.Control)
				t.D->executeDeferredContext(t.Control);
			t.D->endScene();
		}
		std::sort(times.begin(), times.end());
		if (perFrame == 1)
			printf("INFO: %s2 MB of vertices per frame: %.2f ms in the median, %.2f ms in the slowest quarter\n",
				t.Prefix, times[16], times[24]);
		expectColumns(perFrame > 1 ? "8 updates a frame" : "an update per frame");
	}

	if (t.Control)
	{
		// The recording stays open over frames that go on updating what it draws.
		t.Control->beginRecording();
		t.On->setRenderTarget(t.Target, true, true, video::SColor(255, 30, 30, 30));
		for (u32 x = 0; x < 32; ++x)
		{
			t.D->beginScene(true, true, video::SColor(255, 0, 0, 0));
			column(t.On, meshes[1], x);
			column(t.D, meshes[1], 0);
			if (x == 31)
			{
				t.On->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
				t.D->executeDeferredContext(t.Control);
			}
			t.D->endScene();
		}
		expectColumns("a recording over 32 frames");
	}
	for (DrawMesh* mesh : meshes)
		mesh->drop();
}

static void drawAll(SDrawTest& t)
{
	drawRanges(t);
	drawIndirects(t);
	drawPrimitiveTypes(t);
	drawIndexKinds(t);
	drawStreams(t);
	drawUpdates(t);
}

static void drawChecks(video::E_DRIVER_TYPE type, bool multithreaded)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = multithreaded;
	params.LoggingLevel = ELL_WARNING;
	params.PreferShaderModel6 = getenv("IRR_TEST_SM6") != 0;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, multithreaded ? "device, multithreaded" : "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	check(d->queryFeature(video::EVDF_INDIRECT_COUNT) == (type != video::EDT_DIRECT3D11), "draw counts of the GPU on all but D3D11");
	if (!d->queryFeature(video::EVDF_DRAW_RANGE))
	{
		check(false, "every driver here has EVDF_DRAW_RANGE");
		device->drop();
		return;
	}

	SDrawTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Gpu = d->getGPUProgrammingServices();
	test.Target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "draws", video::ECF_A8R8G8B8);
	auto descriptor = [&](const char* name, bool records, u32 valueBuffer = 0)
	{
		video::IVertexDescriptor* v = d->addVertexDescriptor(name);
		v->addAttribute("inPos", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		v->addAttribute("inValue", 1, video::EVAS_TEXCOORD0, video::EVAT_FLOAT, valueBuffer);
		if (records)
		{
			v->addAttribute("inRecord", 2, video::EVAS_TEXCOORD1, video::EVAT_FLOAT, 1);
			v->setInstanceDataStepRate(video::EIDSR_PER_INSTANCE, 1);
		}
		return v;
	};
	test.Plain = descriptor("drawsPlain", false);
	test.Instanced = descriptor("drawsInstanced", true);
	test.Stepped = descriptor("drawsStepped", true);
	test.Split = descriptor("drawsSplit", false, 1);
	check(test.Stepped->getInstancesPerRecord(1) == 1 && test.Stepped->getInstancesPerRecord(0) == 1, "one instance per record by default");

	test.Value = test.material(kDrawValue);
	test.Instance = test.material(kDrawInstance);
	test.Vertex = test.material(kDrawVertex);
	test.Record = test.material(kDrawRecord);
	test.Step = test.material(kDrawStep);
	test.Object = test.material(kDrawObject);
	test.Made = test.material(kDrawMade);
	test.Arguments = test.Gpu->addComputeShader(kDrawArguments);
	test.Clear = test.Gpu->addComputeShader(kDrawClear);
	test.Cull = test.Gpu->addComputeShader(kDrawCull);
	check(test.Arguments >= 0 && test.Clear >= 0 && test.Cull >= 0, "compute shaders");
	if (d->queryFeature(video::EVDF_TESSELLATION))
	{
		test.Bezier = test.material(kDrawBezier, false, true);
		test.Patch1 = test.material(DRAWS_PATCH("1"), false, true);
		test.Patch3 = test.material(DRAWS_PATCH("3"), false, true);
		test.Patch32 = test.material(DRAWS_PATCH("32"), false, true);
	}
	if (d->queryFeature(video::EVDF_GEOMETRY_SHADER_5_0))
	{
		test.TriangleAdjacency = test.material(kDrawTriangleAdjacency, true);
		test.LineAdjacency = test.material(kDrawLineAdjacency, true);
		test.Silhouette = test.material(kDrawSilhouette, true);
	}
	if (d->queryFeature(video::EVDF_STREAM_OUTPUT_BUFFERS))
	{
		video::IVertexDescriptor* two = d->addVertexDescriptor("drawsTwoStreams");
		two->addAttribute("evenPos", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		two->addAttribute("evenGrey", 1, video::EVAS_TEXCOORD0, video::EVAT_FLOAT, 0);
		two->addAttribute("oddPos", 3, video::EVAS_NORMAL, video::EVAT_FLOAT, 1);
		two->addAttribute("oddGrey", 1, video::EVAS_TEXCOORD1, video::EVAT_FLOAT, 1);
		two->setOutputStream(1, 1);
		check(two->getOutputStream(0) == 0 && two->getOutputStream(1) == 1, "output streams of a descriptor");
		test.TwoStreams = test.material(kDrawTwoStreams, true, false, two);
		video::IVertexDescriptor* four = d->addVertexDescriptor("drawsFourStreams");
		for (u32 i = 0; i < 4; ++i)
		{
			four->addAttribute(core::stringc("value") + core::stringc(i), 1, (video::E_VERTEX_ATTRIBUTE_SEMANTIC)(video::EVAS_TEXCOORD0 + i), video::EVAT_FLOAT, i);
			four->setOutputStream(i, i);
		}
		test.FourStreams = test.material(kDrawFourStreams, true, false, four);
		test.OneStream = test.material(kDrawOneStream, true, false, test.Split);
	}

	drawAll(test);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		drawAll(test);
		ctx->drop();
	}

	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
