// Buffers that a graphics shader reads (bindGraphicsBuffer()) and typed buffers (IComputeBuffer::setElementFormat()).
// The drawing part runs on the driver and again in a deferred context.
#define VS_IN "struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
// The vertex stage takes its instance by the grey of the rectangle, the pixel stage sums a list of lights.
static const char* kBufLights = VS_IN
	"struct Instance { float4 place; float3 tint; uint first; };\n"
	"struct Light { float3 color; float scale; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; nointerpolation uint first : FIRST; };\n"
	"StructuredBuffer<Instance> instances : register(t3);\n"
	"StructuredBuffer<Light> lights : register(t4);\n"
	"VSOut vsMain(VSIn i) { VSOut o; Instance n = instances[(uint)round(i.col.g * 255.0)];\n"
	"	o.pos = float4(i.pos.xy * n.place.zw + n.place.xy, i.pos.z, 1.0); o.col = float4(n.tint, 1.0); o.first = n.first; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { float3 sum = i.col.rgb; for (uint k = i.first; k < 4; ++k) sum += lights[k].color * lights[k].scale;\n"
	"	return float4(sum / 255.0, 1.0); }\n";
// Every stage adds an element of a buffer of its own: 10 + 20 + 30 + 40 + 50.
static const char* kBufStages = VS_IN
	"struct V { float4 pos : SV_Position; float sum : SUM; };\n"
	"struct Patch { float edges[3] : SV_TessFactor; float inner : SV_InsideTessFactor; };\n"
	"StructuredBuffer<uint> a : register(t1);\n"
	"ByteAddressBuffer b : register(t2);\n"
	"StructuredBuffer<uint> c : register(t3);\n"
	"Buffer<float4> d : register(t14);\n"
	"Buffer<float4> e : register(t15);\n"
	"V vsMain(VSIn i) { V o; o.pos = float4(i.pos, 1.0); o.sum = a[1]; return o; }\n"
	"Patch factors(InputPatch<V, 3> p) { Patch o; o.edges[0] = o.edges[1] = o.edges[2] = o.inner = 1.0; return o; }\n"
	"[domain(\"tri\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(3)] [patchconstantfunc(\"factors\")]\n"
	"V hsMain(InputPatch<V, 3> p, uint id : SV_OutputControlPointID) { V o = p[id]; o.sum += b.Load(8); return o; }\n"
	"[domain(\"tri\")] V dsMain(Patch f, float3 w : SV_DomainLocation, const OutputPatch<V, 3> p)\n"
	"{ V o; o.pos = p[0].pos * w.x + p[1].pos * w.y + p[2].pos * w.z; o.sum = p[0].sum + c[1]; return o; }\n"
	"[maxvertexcount(3)] void gsMain(triangle V p[3], inout TriangleStream<V> s)\n"
	"{ for (int k = 0; k < 3; ++k) { V o = p[k]; o.sum += round(d[1].r * 255.0); s.Append(o); } }\n"
	"float4 psMain(V i) : SV_Target { return ((i.sum + round(e[1].g * 255.0)) / 255.0).xxxx; }\n";
#define BUF_PS(resources, body) VS_FLAT resources "\nfloat4 psMain(VSOut i) : SV_Target { " body " }\n"
static const char* kBufOne = BUF_PS("StructuredBuffer<uint> values : register(t2);", "return (values[3] / 255.0).xxxx;");
static const char* kBufTyped = BUF_PS("Buffer<float4> values : register(t2);", "return values[(uint)round(i.col.g * 255.0)];");
// The green channel or, with one channel, the red.
static const char* kBufUnsigned = BUF_PS("Buffer<uint4> values : register(t2);",
	"uint4 v = values[(uint)round(i.col.g * 255.0)]; return (max(v.r, v.g) / 255.0).xxxx;");
static const char* kBufSigned = BUF_PS("Buffer<int4> values : register(t2);",
	"int4 v = values[(uint)round(i.col.g * 255.0)]; return (max(-v.r, -v.g) / 255.0).xxxx;");
static const char* kBufTexture = BUF_PS("Texture2D tex : register(t2);", "return tex.Load(int3(1, 1, 0));");
static const char* kBufMarks = BUF_PS("StructuredBuffer<uint> values : register(t2); RWStructuredBuffer<uint> marks : register(u1);",
	"InterlockedMax(marks[4], 7u); return ((20 + values[3]) / 255.0).xxxx;");
// Stages that disagree about t2, or do not.
#define BUF_VS(resources, value) VS_IN "struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n" resources \
	"\nVSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col + " value "; return o; }\n"
static const char* kBufVsTexture = BUF_VS("Texture2D other : register(t2);", "other.Load(int3(1, 1, 0))");
static const char* kBufVsStructured = BUF_VS("StructuredBuffer<uint> other : register(t2);", "other[3] / 255.0");
static const char* kBufVsUnused = BUF_VS("Texture2D unused : register(t2);", "0.0");
static const char* kBufVsVolume = BUF_VS("Texture3D other : register(t2);", "other.Load(int4(0, 0, 0, 0))");
static const char* kBufIndirect =
	"struct VSIn { float3 pos : POSITION; float4 place : CUSTOM0; uint id : SV_InstanceID; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"ByteAddressBuffer stream : register(t1); ByteAddressBuffer args : register(t2);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos.xy * float2(0.5, 1.0) + i.place.xy, i.pos.z, 1.0);\n"
	"	o.col = (asfloat(stream.Load(i.id * 16 + 8)) + args.Load(4)).xxxx / 255.0; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kBufFillStream =
	"RWByteAddressBuffer stream : register(u0);\n"
	"[numthreads(2, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ stream.Store4(id.x * 16, asuint(float4(id.x ? 0.5 : -0.5, 0.0, 60.0 + 100.0 * id.x, 0.0))); }\n";
static const char* kBufTypedCompute =
	"Buffer<float4> source : register(t0);\n"
	"RWBuffer<float4> target : register(u0);\n"
	"RWStructuredBuffer<uint> seen : register(u1);\n"
	"[numthreads(4, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint n; source.GetDimensions(n); float4 v = source[id.x];\n"
	"	for (uint c = 0; c < 4; ++c) seen[id.x * 4 + c] = (uint)round(v[c] * 255.0);\n"
	"	seen[16] = n; target[id.x + 1] = v.bgra; }\n";
static const char* kBufTypedAdd =
	"RWBuffer<float> target : register(u0);\n"
	"[numthreads(4, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { target[id.x] = target[id.x] + 0.25; }\n";

static const char* kBufIntegers =
	"RWBuffer<uint4> bytes : register(u0); RWBuffer<uint> counter : register(u1); Buffer<int2> source : register(t0);\n"
	"[numthreads(8, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ InterlockedAdd(counter[1], 1 + id.x); if (id.x < 2) bytes[id.x] = uint4(1, 2, 3 + id.x, asuint(-source[id.x].y)); }\n";

// Two element types a register class: SPIR-V has two image types here that differ by their format only.
static const char* kBufTypedPairs =
	"Buffer<float4> a : register(t0); Buffer<float> b : register(t1);\n"
	"RWBuffer<float4> c : register(u0); RWBuffer<float> d : register(u1);\n"
	"float get(Buffer<float> from, uint i) { return from[i]; }\n"
	"[numthreads(2, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { c[id.x] = a[id.x] + get(b, id.x); d[id.x] = a[id.x].g; }\n";

typedef scene::ComputeBuffer<u32> BufU32;
static BufU32* bufMake(std::initializer_list<u32> values, u32 flags = video::EHBF_COMPUTE_STRUCTURED, video::ECOLOR_FORMAT element = video::ECF_UNKNOWN)
{
	BufU32* buffer = new BufU32();
	buffer->setBufferFlags(flags);
	buffer->setElementFormat(element);
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used((u32)values.size());
	u32 i = 0;
	for (const u32 v : values)
		buffer->SetElement(i++, v);
	return buffer;
}

struct SBufferMaterials
{
	s32 Lights, Stages, One, Typed, Unsigned, Signed, Texture, Marks, Add, Integers, TypedCompute, TypedAdd, TypedPairs, FillStream, Indirect, Flat;
	video::ITexture* Image; // grey 90
	video::IVertexDescriptor* Instanced;
};

static void bufferDrawing(SStateTest& t, const SBufferMaterials& m)
{
	using namespace video;
	const u32 L = 5, R = 26; // columns in the left and in the right half
	const bool typed = t.D->queryFeature(EVDF_TYPED_BUFFERS);
	const bool vulkan = t.D->getDriverType() == EDT_VULKAN;
	const SMaterial one = flat(m.One);
	auto bind = [&](u32 slot, scene::IComputeBuffer* buffer)
	{
		if (!t.On->bindGraphicsBuffer(slot, buffer))
			check(false, "bindGraphicsBuffer()", slot);
	};
	auto compute = [&](s32 type, std::initializer_list<scene::IComputeBuffer*> targets, scene::IComputeBuffer* source = 0)
	{
		t.On->setMaterial(flat(type));
		u32 slot = 0;
		for (scene::IComputeBuffer* target : targets)
			t.On->bindComputeBuffer(slot++, target, EHBT_COMPUTE);
		if (source)
			t.On->bindComputeBuffer(0, source, EHBT_SHADER_RESOURCE);
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		t.On->unbindComputeResources();
	};

	// ---- a vertex and a pixel shader, each with a structured buffer
	struct SInstance { f32 Place[4]; f32 Tint[3]; u32 First; };
	struct SLight { f32 Color[3]; f32 Scale; };
	scene::ComputeBuffer<SInstance>* instances = new scene::ComputeBuffer<SInstance>();
	instances->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
	instances->set_used(3);
	const SInstance places[3] = { { { 9, 9, 1, 1 }, { 1, 1, 1 }, 0 }, { { -.5f, 0, .5f, 1 }, { 10, 10, 10 }, 0 }, { { .5f, 0, .5f, 1 }, { 20, 20, 20 }, 2 } };
	scene::ComputeBuffer<SLight>* lights = new scene::ComputeBuffer<SLight>();
	lights->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
	lights->set_used(4);
	for (u32 i = 0; i < 4; ++i)
	{
		if (i < 3)
			instances->SetElement(i, places[i]);
		const f32 v = (f32)(5 << i);
		const SLight light = { { v, v, v }, 2.f };
		lights->SetElement(i, light);
	}
	t.frame(0, [&]
	{
		bind(3, instances);
		bind(4, lights);
		t.rect(flat(m.Lights), 1);
		t.rect(flat(m.Lights), 2);
	});
	t.expect(t.P.at(L, 5), 10 + 2 * (5 + 10 + 20 + 40), "instances in the vertex shader, lights in the pixel shader (left)");
	t.expect(t.P.at(R, 5), 20 + 2 * (20 + 40), "instances in the vertex shader, lights in the pixel shader (right)");
	t.On->unbindGraphicsBuffers();
	instances->drop();
	lights->drop();

	// ---- every stage
	if (m.Stages >= 0)
	{
		BufU32* parts[5] = { bufMake({ 0, 10 }), bufMake({ 0, 0, 20 }, EHBF_COMPUTE_RAW), bufMake({ 0, 30 }),
			bufMake({ 0, 40 }, 0, ECF_A8R8G8B8), bufMake({ 0, 50 << 8 }, 0, ECF_A8R8G8B8) };
		const u32 slots[5] = { 1, 2, 3, 14, 15 };
		t.frame(0, [&]
		{
			for (u32 i = 0; i < 5; ++i)
				bind(slots[i], parts[i]);
			t.rect(flat(m.Stages), 0);
		});
		t.expect(t.P.at(L, 5), 150, "a buffer in every stage: vertex, hull, domain, geometry and pixel");
		t.frame(0, [&]
		{
			t.On->unbindGraphicsBuffers();
			t.rect(flat(m.Stages), 0, -1, 0);
			for (u32 i = 0; i < 5; ++i)
				bind(slots[i], parts[i]);
			bind(2, 0);
			t.rect(flat(m.Stages), 0, 0, 1);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.at(L, 5), 0, "unbound in every stage: zero");
		t.expect(t.P.at(R, 5), 130, "one of them unbound");
		for (BufU32* part : parts)
			part->drop();
	}
	else
		printf("SKIP: %sa buffer in every stage, no Buffer<T> on this device\n", t.Prefix);

	// ---- written by dispatches between the draws of a scene
	BufU32* values = bufMake({ 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
	for (u32 round = 0; round < 2; ++round)
	{
		values->SetElement(3, 10);
		values->setDirty();
		t.frame(0, [&]
		{
			bind(2, values);
			gAmount = 40;
			compute(m.Add, { values });
			t.rect(one, 0, -1, 0);
			compute(m.Add, { values });
			compute(m.Add, { values });
			t.rect(one, 0, 0, 1);
			compute(m.Add, { values });
		});
		t.expect(t.P.at(L, 5), 50, "dispatch, draw: the draw has the result");
		t.expect(t.P.at(R, 5), 130, "draw, dispatch, dispatch, draw: and the next draw the next one");
		values->downloadFromGPU();
		check(values->getElement(3) == 170, "and the dispatch after the last draw counts", values->getElement(3), 170);
	}

	// ---- changed, resized, replaced and dropped while bound
	t.frame(0, [&]
	{
		values->SetElement(3, 60);
		values->setDirty();
		t.rect(one, 0, -1, 0);
	});
	t.expect(t.P.at(L, 5), 60, "still bound in the next scene, and changed by the CPU");
	t.frame(0, [&]
	{
		values->SetElement(3, 90);
		values->getHardwareBuffer()->requestUpdateRange(3 * sizeof(u32), sizeof(u32));
		t.rect(one, 0, -1, 0);
	});
	t.expect(t.P.at(L, 5), 90, "one element changed by the CPU, and only that one uploaded");
	values->clear();
	values->set_used(4000);
	for (u32 i = 0; i < 4000; ++i)
		values->SetElement(i, 0);
	values->SetElement(3, 70);
	values->setDirty();
	BufU32* other = bufMake({ 0, 0, 0, 100 });
	t.frame(0, [&]
	{
		t.rect(one, 0, -1, 0);
		bind(2, other);
		t.rect(one, 0, 0, 1);
		bind(2, values);
	});
	t.expect(t.P.at(L, 5), 70, "resized while it is bound");
	t.expect(t.P.at(R, 5), 100, "another buffer in the slot, the same material");
	other->drop();
	BufU32* last = bufMake({ 0, 0, 0, 110 });
	t.frame(0, [&]
	{
		bind(2, last);
		last->drop(); // the driver holds the last reference
		t.rect(one, 0, -1, 0);
		bind(2, 0);
		t.rect(one, 0, 0, 1);
	});
	t.expect(t.P.at(L, 5), 110, "dropped by the application while it is bound");
	t.expect(t.P.at(R, 5), 0, "a cleared slot reads zero");
	BufU32* none = bufMake({});
	t.frame(50, [&]
	{
		bind(2, none);
		t.rect(one, 0, -1, 0);
	});
	t.expect(t.P.at(L, 5), 0, "an empty buffer reads zero");
	none->drop();
	t.On->unbindGraphicsBuffers();

	// ---- the same for a dispatch: resized, dropped, and nothing kept afterwards
	BufU32* grown = bufMake({ 1, 2, 3, 4 });
	t.frame(0, [&]
	{
		t.On->bindComputeBuffer(0, grown, EHBT_COMPUTE);
		grown->set_used(5000);
		for (u32 i = 0; i < 5000; ++i)
			grown->SetElement(i, 20);
		grown->setDirty();
		bind(2, grown);
		t.rect(one, 0, -1, 0); // takes the new content
		t.On->unbindGraphicsBuffers();
		gAmount = 3;
		t.On->setMaterial(flat(m.Add));
		t.On->dispatchComputeShaderBound(core::vector3d<u32>(5000 / 16, 1, 1));
		t.On->unbindComputeResources();
	});
	grown->downloadFromGPU();
	t.expect(t.P.at(L, 5), 20, "resized while it is bound for a dispatch, the draw in between");
	check(grown->getElement(4990) == 23, "resized while it is bound for a dispatch", grown->getElement(4990), 23);
	if (!t.Control) // D3D12 and Vulkan upload at once, not where the recording has it
	{
		t.frame(0, [&]
		{
			t.On->bindComputeBuffer(0, grown, EHBT_COMPUTE);
			t.On->setMaterial(flat(m.Add));
			t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			grown->SetElement(3, 40);
			grown->setDirty();
			t.On->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			t.On->unbindComputeResources();
		});
		grown->downloadFromGPU();
		check(grown->getElement(3) == 43, "changed by the CPU between two dispatches", grown->getElement(3), 43);
		t.frame(0, [&]
		{
			compute(m.Add, { grown });
			for (const u32 i : { 3u, 4u })
				grown->SetElement(i, 60);
			grown->getHardwareBuffer()->requestUpdateRange(3 * sizeof(u32), sizeof(u32));
			compute(m.Add, { grown });
		});
		const u32 untouched = grown->getElement(5) + 6;
		grown->downloadFromGPU();
		check(grown->getElement(3) == 63, "one element of a buffer uploaded between two dispatches", grown->getElement(3), 63);
		check(grown->getElement(4) == untouched && grown->getElement(5) == untouched, "and not its neighbours",
			grown->getElement(4) * 100 + grown->getElement(5), untouched * 101);
	}
	check(grown->getReferenceCount() == 1, "unbindComputeResources() releases it", grown->getReferenceCount(), 1);
	const s32 before = m.Image->getReferenceCount();
	t.frame(0, [&]
	{
		t.On->bindComputeBuffer(1, grown, EHBT_COMPUTE);
		t.On->bindComputeBuffer(1, grown, EHBT_COMPUTE);
		t.On->bindComputeBuffer(3, grown, EHBT_SHADER_RESOURCE);
		t.On->bindComputeTexture(4, m.Image, false);
		check(grown->getReferenceCount() == 3 && m.Image->getReferenceCount() == before + 1, "a slot of a dispatch has one reference",
			grown->getReferenceCount() * 10 + m.Image->getReferenceCount() - before, 31);
		t.On->computeBarrier(grown);
		check(grown->getReferenceCount() == 2, "computeBarrier() takes it out of the slot it is written through", grown->getReferenceCount(), 2);
		t.On->bindComputeBuffer(4, grown, EHBT_SHADER_RESOURCE);
		check(m.Image->getReferenceCount() == before, "a buffer takes the slot of a texture", m.Image->getReferenceCount() - before);
		t.On->bindComputeBuffer(4, 0, EHBT_SHADER_RESOURCE);
		check(grown->getReferenceCount() == 2, "a cleared slot keeps nothing", grown->getReferenceCount(), 2);
		t.On->unbindComputeResources();
	});
	check(grown->getReferenceCount() == 1, "unbindComputeResources() clears every slot", grown->getReferenceCount(), 1);
	grown->drop();
	if (typed)
	{
		BufU32* source = bufMake({ 0x01020304, 0, 0, 0 }, 0, ECF_A8R8G8B8);
		BufU32* target = bufMake({ 0, 0, 0, 0, 0 }, 0, ECF_A8R8G8B8);
		BufU32* seen = bufMake({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
		t.frame(0, [&]
		{
			t.On->bindComputeBuffer(0, source, EHBT_SHADER_RESOURCE);
			source->drop(); // the driver holds the last reference
			compute(m.TypedCompute, { target, seen });
		});
		target->downloadFromGPU();
		check(target->getElement(1) == 0x01040302, "dropped by the application while it is bound for a dispatch", target->getElement(1), 0x01040302);
		target->drop();
		seen->drop();
	}

	// ---- beside textures
	SMaterial textured = flat(m.Texture);
	textured.setTexture(2, m.Image);
	SMaterial both = one;
	both.setTexture(2, m.Image);
	t.frame(0, [&]
	{
		bind(2, values);
		t.rect(textured, 0, -1, 0);
		t.rect(both, 0, 0, 1);
	});
	t.expect(t.P.at(L, 5), 90, "buffer and texture in one slot: a shader with a texture gets the texture");
	t.expect(t.P.at(R, 5), 70, "buffer and texture in one slot: a shader with a buffer gets the buffer");
	t.frame(0, [&]
	{
		t.rect(both, 0, -1, 0);
		t.On->unbindGraphicsBuffers();
		t.rect(both, 0, 0, 1);
		t.rect(textured, 0, 0, .5f);
	});
	t.expect(t.P.at(L, 5), 70, "the other way round: buffer first");
	t.expect(t.P.at(17, 5), 90, "the other way round: then the texture");
	t.expect(t.P.at(29, 5), 0, "a shader with a buffer never reads the texture instead");
	BufU32* a = bufMake({ 0, 0, 0, 30 });
	t.frame(0, [&]
	{
		bind(2, a);
		t.rect(one, 0, -1, 0);
		t.rect(flat(m.Flat), 200, 0, .5f);
		t.rect(one, 0, .5f, 1);
	});
	t.expect(t.P.at(L, 5), 30, "bound, and a material without buffers in between (before)");
	t.expect(t.P.at(29, 5), 30, "bound, and a material without buffers in between (after)");
	a->drop();

	// ---- the pixel stage writes it as well
	if (m.Marks >= 0)
	{
		BufU32* marks = bufMake({ 0, 0, 0, 80, 0, 0, 0, 0 });
		t.frame(0, [&]
		{
			bind(2, marks);
			t.On->bindPixelShaderBuffer(1, marks);
			t.rect(flat(m.Marks), 0, -1, 0);
			t.On->unbindPixelShaderResources();
			t.rect(one, 0, 0, 1);
		});
		t.expect(t.P.at(L, 5), 20, "zero while it is also bound for the pixel shader to write");
		t.expect(t.P.at(R, 5), 80, "and its content again afterwards");
		marks->downloadFromGPU();
		check(marks->getElement(4) == 7, "which the pixel shader has written", marks->getElement(4), 7);
		marks->drop();
	}
	else
		printf("SKIP: %sa buffer read and written by one draw, no pixel-stage UAVs\n", t.Prefix);
	t.On->unbindGraphicsBuffers();

	// ---- the instance stream and the arguments of an indirect draw, read by its vertex shader
	if (m.Indirect >= 0)
	{
		BufU32* stream = bufMake({ 0, 0, 0, 0, 0, 0, 0, 0 }, EHBF_VERTEX_ADDITIONAL_BIND | EHBF_COMPUTE_RAW);
		BufU32* args = bufMake({ 6, 2, 0, 0, 0 }, EHBF_DRAW_INDIRECT_ARGS);
		typedef scene::CMeshBuffer<S3DVertex> InstancedMesh;
		InstancedMesh* mesh = new InstancedMesh(m.Instanced);
		fill(mesh, 0);
		scene::CVertexBuffer<S3DVertex>* slot = new scene::CVertexBuffer<S3DVertex>(); // stands for the stream
		mesh->addVertexBuffer(slot);
		slot->drop();
		t.frame(0, [&]
		{
			compute(m.FillStream, { stream });
			bind(1, stream);
			bind(2, args);
			t.On->setMaterial(flat(m.Indirect));
			t.On->drawMeshBufferInstancedIndirect(mesh, stream, 16, args, 0);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.at(L, 5), 62, "indirect draw: the shader reads the instance stream and the arguments (left)");
		t.expect(t.P.at(R, 5), 162, "indirect draw: the shader reads the instance stream and the arguments (right)");
		mesh->drop();
		stream->drop();
		args->drop();
	}

	// ---- typed buffers
	if (typed)
	{
		// Bytes from the lowest up: red, green, blue, alpha.
		BufU32* colors = bufMake({ 0x01020304, 0x10203040, 0xff7f6010, 0x80a0c0e0 }, 0, ECF_A8R8G8B8);
		BufU32* target = bufMake({ 0, 0, 0, 0, 0 }, 0, ECF_A8R8G8B8);
		BufU32* seen = bufMake({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
		t.frame(0, [&]
		{
			bind(2, target);
			compute(m.TypedCompute, { target, seen }, colors);
			t.rect(flat(m.Typed), 3, -1, 0);
			bind(2, colors);
			t.rect(flat(m.Typed), 3, 0, 1);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.at(L, 5), 0x60, "Buffer<float4> of ECF_A8R8G8B8, written by a dispatch: green in the pixel shader");
		t.expect(t.P.at(R, 5), 0xc0, "Buffer<float4> of ECF_A8R8G8B8, from the CPU: green in the pixel shader");
		t.expect(t.P.alpha(R, 5), 0x80, "Buffer<float4> of ECF_A8R8G8B8, from the CPU: alpha in the pixel shader");
		seen->downloadFromGPU();
		target->downloadFromGPU();
		bool right = true;
		for (u32 i = 0; i < 16; ++i)
			right = right && seen->getElement(i) == ((colors->getElement(i / 4) >> (i % 4 * 8)) & 0xff);
		t.expectTrue(right, "Buffer<float4> of ECF_A8R8G8B8: every channel in a compute shader");
		t.expectTrue(seen->getElement(16) == 4, "Buffer<float4>: its number of elements", seen->getElement(16), 4);
		t.expectTrue(target->getElement(3) == 0xff10607f, "RWBuffer<float4> of ECF_A8R8G8B8: packed by the hardware", target->getElement(3), 0xff10607f);
		t.expectTrue(target->getElement(0) == 0, "RWBuffer<float4>: its neighbour is untouched");

		// One element of every size, the shader stays the same: 0.5 in the green channel or, with one channel, in the red.
		const struct { ECOLOR_FORMAT Format; u32 Data[4]; bool Red; const char* What; } formats[] =
		{
			{ ECF_R8, { 0x80 }, true, "ECF_R8" },
			{ ECF_R8G8, { 0x8000 }, false, "ECF_R8G8" },
			{ ECF_R16, { 0x8000 }, true, "ECF_R16" },
			{ ECF_R16G16, { 0x80000000 }, false, "ECF_R16G16" },
			{ ECF_R16F, { 0x3800 }, true, "ECF_R16F" },
			{ ECF_G16R16F, { 0x38000000 }, false, "ECF_G16R16F" },
			{ ECF_A16B16G16R16F, { 0x38000000, 0 }, false, "ECF_A16B16G16R16F" },
			{ ECF_R32F, { 0x3f000000 }, true, "ECF_R32F" },
			{ ECF_G32R32F, { 0, 0x3f000000 }, false, "ECF_G32R32F" },
			{ ECF_A32B32G32R32F, { 0, 0x3f000000, 0, 0 }, false, "ECF_A32B32G32R32F" },
			{ ECF_R16G16B16A16, { 0x80000000, 0 }, false, "ECF_R16G16B16A16" },
			{ ECF_R16G16B16A16S, { 0x40000000, 0 }, false, "ECF_R16G16B16A16S" },
			{ ECF_R10G10B10A2, { 0x200 << 10 }, false, "ECF_R10G10B10A2" },
			{ ECF_R11G11B10F, { 0x380 << 11 }, false, "ECF_R11G11B10F" },
		};
		for (const auto& f : formats)
		{
			BufU32* buffer = bufMake({ f.Data[0], f.Data[1], f.Data[2], f.Data[3] }, 0, f.Format);
			t.frame(0, [&]
			{
				bind(2, buffer);
				t.rect(flat(m.Typed), 0, -1, 0);
				t.On->unbindGraphicsBuffers();
			});
			char what[64];
			sprintf_s(what, "Buffer<float4> of %s", f.What);
			t.expect(f.Red ? t.P.Data[5][L][0] + t.P.Data[5][L][2] : t.P.at(L, 5), 128, what); // red is first or third
			buffer->drop();
		}

		// The second element of every integer format: 200 or -100, sign extended from its own size.
		const struct { ECOLOR_FORMAT Format; u32 Data[8]; const char* What; } integers[] =
		{
			{ ECF_R8_UINT, { 200 << 8 }, "Buffer<uint4> of ECF_R8_UINT" },
			{ ECF_R8G8_UINT, { 200u << 24 }, "Buffer<uint4> of ECF_R8G8_UINT" },
			{ ECF_R8G8B8A8_UINT, { 0, 200 << 8 }, "Buffer<uint4> of ECF_R8G8B8A8_UINT" },
			{ ECF_R16_UINT, { 200 << 16 }, "Buffer<uint4> of ECF_R16_UINT" },
			{ ECF_R16G16_UINT, { 0, 200 << 16 }, "Buffer<uint4> of ECF_R16G16_UINT" },
			{ ECF_R16G16B16A16_UINT, { 0, 0, 200 << 16 }, "Buffer<uint4> of ECF_R16G16B16A16_UINT" },
			{ ECF_R32_UINT, { 0, 200 }, "Buffer<uint4> of ECF_R32_UINT" },
			{ ECF_R32G32_UINT, { 0, 0, 0, 200 }, "Buffer<uint4> of ECF_R32G32_UINT" },
			{ ECF_R32G32B32A32_UINT, { 0, 0, 0, 0, 0, 200 }, "Buffer<uint4> of ECF_R32G32B32A32_UINT" },
			{ ECF_R8_SINT, { 0x9c00 }, "Buffer<int4> of ECF_R8_SINT" },
			{ ECF_R8G8_SINT, { 0x9c000000 }, "Buffer<int4> of ECF_R8G8_SINT" },
			{ ECF_R8G8B8A8_SINT, { 0, 0x9c00 }, "Buffer<int4> of ECF_R8G8B8A8_SINT" },
			{ ECF_R16_SINT, { 0xff9c0000 }, "Buffer<int4> of ECF_R16_SINT" },
			{ ECF_R16G16_SINT, { 0, 0xff9c0000 }, "Buffer<int4> of ECF_R16G16_SINT" },
			{ ECF_R16G16B16A16_SINT, { 0, 0, 0xff9c0000 }, "Buffer<int4> of ECF_R16G16B16A16_SINT" },
			{ ECF_R32_SINT, { 0, 0xffffff9c }, "Buffer<int4> of ECF_R32_SINT" },
			{ ECF_R32G32_SINT, { 0, 0, 0, 0xffffff9c }, "Buffer<int4> of ECF_R32G32_SINT" },
			{ ECF_R32G32B32A32_SINT, { 0, 0, 0, 0, 0, 0xffffff9c }, "Buffer<int4> of ECF_R32G32B32A32_SINT" },
		};
		for (const auto& f : integers)
		{
			const bool negative = IImage::isSignedIntegerFormat(f.Format);
			BufU32* buffer = bufMake({ f.Data[0], f.Data[1], f.Data[2], f.Data[3], f.Data[4], f.Data[5], f.Data[6], f.Data[7] }, 0, f.Format);
			t.frame(0, [&]
			{
				bind(2, buffer);
				t.rect(flat(negative ? m.Signed : m.Unsigned), 1, -1, 0);
				t.On->unbindGraphicsBuffers();
			});
			t.expect(t.P.at(L, 5), negative ? 100 : 200, f.What);
			buffer->drop();
		}

		BufU32* bytes = bufMake({ 0, 0, 0x55555555 }, 0, ECF_R8G8B8A8_UINT);
		BufU32* counter = bufMake({ 5, 5 }, 0, ECF_R32_UINT);
		BufU32* source = bufMake({ 0xfffe0000, 0xfffd0000 }, 0, ECF_R16G16_SINT);
		t.frame(0, [&] { compute(m.Integers, { bytes, counter }, source); });
		bytes->downloadFromGPU();
		counter->downloadFromGPU();
		check(bytes->getElement(1) == 0x03040201 && bytes->getElement(2) == 0x55555555, "RWBuffer<uint4> of ECF_R8G8B8A8_UINT", bytes->getElement(1), 0x03040201);
		check(counter->getElement(1) == 5 + 36 && counter->getElement(0) == 5, "RWBuffer<uint> of ECF_R32_UINT: InterlockedAdd()", counter->getElement(1), 41);
		bytes->drop();
		counter->drop();
		source->drop();

		BufU32* counts = bufMake({ 0, 0x3f000000, 0, 0 }, 0, ECF_R32F);
		t.frame(0, [&]
		{
			bind(2, counts);
			compute(m.TypedAdd, { counts });
			compute(m.TypedAdd, { counts });
			t.rect(flat(m.Typed), 0, -1, 0);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.Data[5][L][0] + t.P.Data[5][L][2], 128, "RWBuffer<float> read and written by two dispatches, then drawn");
		counts->downloadFromGPU();
		f32 value;
		const u32 bits = counts->getElement(1);
		memcpy(&value, &bits, 4);
		check(value == 1.f, "RWBuffer<float>: 0.5 + 0.25 + 0.25", (long)(value * 100), 100);
		counts->drop();

		BufU32* pairs[4] = { bufMake({ 0x10101010, 0x0000ff00 }, 0, ECF_A8R8G8B8), bufMake({ 0x3e4ccccd, 0 }, 0, ECF_R32F),
			bufMake({ 0, 0 }, 0, ECF_A8R8G8B8), bufMake({ 0, 0 }, 0, ECF_R32F) };
		t.frame(0, [&]
		{
			t.On->bindComputeBuffer(1, pairs[1], EHBT_SHADER_RESOURCE);
			compute(m.TypedPairs, { pairs[2], pairs[3] }, pairs[0]);
		});
		pairs[2]->downloadFromGPU();
		pairs[3]->downloadFromGPU();
		check(pairs[2]->getElement(0) == 0x43434343, "Buffer<float4> and Buffer<float>, each in its format", pairs[2]->getElement(0), 0x43434343);
		check(pairs[3]->getElement(1) == 0x3f800000, "RWBuffer<float4> and RWBuffer<float>, each in its format", pairs[3]->getElement(1), 0x3f800000);
		for (BufU32* buffer : pairs)
			buffer->drop();

		// Bigger, while it is bound.
		colors->set_used(300);
		colors->SetElement(200, 0x0000aa00);
		colors->setDirty();
		t.frame(0, [&]
		{
			bind(2, colors);
			t.rect(flat(m.Typed), 200, -1, 0);
			t.On->unbindGraphicsBuffers();
		});
		t.expect(t.P.at(L, 5), 0xaa, "Buffer<float4>: resized");
		colors->drop();
		target->drop();
		seen->drop();
	}
	else
		printf("SKIP: %styped buffers, not on this device\n", t.Prefix);

	// ---- a buffer of the other kind
	BufU32* floats = bufMake({ 0, 0x3f000000, 0, 0 });
	BufU32* packed = bufMake({ 0, 0, 0, 0x55 }, 0, ECF_A8R8G8B8);
	t.frame(30, [&]
	{
		bind(2, floats);
		t.rect(flat(m.Typed), 0, -1, 0);
		bind(2, packed);
		t.rect(one, 0, 0, 1);
		t.On->unbindGraphicsBuffers();
	});
	t.expect(t.P.at(L, 5), vulkan ? 128 : 0, "a structured buffer read as Buffer<float4>: zero, as declared on Vulkan");
	t.expect(t.P.at(R, 5), vulkan ? 0x55 : 0, "a typed buffer read as StructuredBuffer: zero, the data on Vulkan");
	floats->drop();
	packed->drop();
	values->drop();
}

//! D3D11 has a deferred context only when `multithreaded`.
static void bufferChecks(video::E_DRIVER_TYPE type, bool multithreaded)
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
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	check(d->queryFeature(video::EVDF_GRAPHICS_BUFFERS), "EVDF_GRAPHICS_BUFFERS");

	auto material = [&](const char* vertex, const char* pixel)
	{
		return gpu->addHighLevelShaderMaterial(vertex, "vsMain", video::EVST_VS_5_0, pixel, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID,
			0, 0, video::EGSL_DEFAULT);
	};
	auto kernel = [&](const char* source, video::IShaderConstantSetCallBack* callback = 0)
	{
		const s32 id = gpu->addComputeShader(source, "main", video::ECST_CS_5_0, callback);
		check(id >= 0, "compute shader");
		return id;
	};
	const core::dimension2d<u32> size(32, 32);
	SBufferMaterials m;
	SAmount* amount = new SAmount();
	const bool typed = d->queryFeature(video::EVDF_TYPED_BUFFERS);
	m.Lights = material(kBufLights, kBufLights);
	m.One = material(kBufOne, kBufOne);
	m.Typed = material(kBufTyped, kBufTyped);
	m.Unsigned = typed ? material(kBufUnsigned, kBufUnsigned) : -1;
	m.Signed = typed ? material(kBufSigned, kBufSigned) : -1;
	m.Texture = material(kBufTexture, kBufTexture);
	m.Flat = material(kFlat, kFlat);
	m.Marks = d->queryFeature(video::EVDF_PIXEL_SHADER_UAV) ? material(kBufMarks, kBufMarks) : -1;
	m.Stages = typed ? gpu->addHighLevelShaderMaterial(kBufStages, "vsMain", video::EVST_VS_5_0, kBufStages, "psMain", video::EPST_PS_5_0,
		kBufStages, "gsMain", video::EGST_GS_5_0, kBufStages, "hsMain", video::EHST_HS_5_0, kBufStages, "dsMain", video::EDST_DS_5_0,
		scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 3, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT) : -1;
	m.Add = kernel(kAdd, amount);
	m.TypedCompute = kernel(kBufTypedCompute);
	m.TypedAdd = kernel(kBufTypedAdd);
	m.TypedPairs = kernel(kBufTypedPairs);
	m.Integers = kernel(kBufIntegers);
	m.FillStream = kernel(kBufFillStream);
	amount->drop();
	m.Instanced = d->addVertexDescriptor("bufferInstanced");
	m.Instanced->addAttribute("inPosition", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
	m.Instanced->addAttribute("inNormal", 3, video::EVAS_NORMAL, video::EVAT_FLOAT, 0);
	m.Instanced->addAttribute("inColor", 4, video::EVAS_COLOR, video::EVAT_UBYTE, 0);
	m.Instanced->addAttribute("inTexCoord", 2, video::EVAS_TEXCOORD0, video::EVAT_FLOAT, 0);
	m.Instanced->addAttribute("inPlace", 4, video::EVAS_CUSTOM, video::EVAT_FLOAT, 1);
	m.Instanced->setInstanceDataStepRate(video::EIDSR_PER_INSTANCE, 1);
	m.Indirect = material(kBufIndirect, kBufIndirect);
	check(m.Lights >= 0 && m.One >= 0 && m.Typed >= 0 && m.Texture >= 0 && m.Flat >= 0 && m.Indirect >= 0 && (!typed || (m.Stages >= 0 && m.Unsigned >= 0 && m.Signed >= 0 && m.Integers >= 0)), "materials");
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	m.Image = d->addTexture(size, "bufferImage", video::ECF_A8R8G8B8);
	setTexture(m.Image, 90);

	// ---- a register that two stages declare
	const struct { const char* Vertex; const char* Pixel; bool Accepted; const char* What; } pairs[] =
	{
		{ kBufVsTexture, kBufOne, false, "refused: texture in the vertex shader, buffer in the pixel shader" },
		{ kBufVsStructured, kBufTexture, false, "refused: buffer in the vertex shader, texture in the pixel shader" },
		{ kBufVsStructured, kBufTyped, false, "refused: StructuredBuffer and Buffer<T>" },
		{ kBufVsTexture, kBufTexture, true, "accepted: one texture under two names" },
		{ kBufVsStructured, kBufOne, true, "accepted: one buffer under two names" },
		{ kBufVsUnused, kBufOne, true, "accepted: a declaration that nothing uses" },
		{ kBufVsVolume, kBufTexture, true, "accepted: two kinds of texture" },
	};
	s32 unused = -1, twice = -1;
	for (const auto& pair : pairs)
	{
		const s32 id = material(pair.Vertex, pair.Pixel);
		check((id >= 0) == pair.Accepted, pair.What, id);
		if (pair.Vertex == kBufVsUnused)
			unused = id;
		else if (pair.Vertex == kBufVsTexture && pair.Accepted)
			twice = id;
	}

	SStateTest test;
	test.Device = device;
	test.D = test.On = d;
	test.Control = 0;
	test.Target = d->addRenderTargetTexture(size, "buffers", video::ECF_A8R8G8B8);

	BufU32* small = bufMake({ 0, 0, 0, 25 });
	check(!d->bindGraphicsBuffer(video::IVideoDriver::EMCS_MAX_COMPUTE_SRV_SLOTS, small), "refused: a slot out of range");
	check(small->getReferenceCount() == 1, "which holds no reference", small->getReferenceCount(), 1);
	d->bindGraphicsBuffer(2, small);
	d->bindGraphicsBuffer(2, small);
	check(small->getReferenceCount() == 2, "a bound buffer has one reference", small->getReferenceCount(), 2);
	video::SMaterial twoNames = flat(twice);
	twoNames.setTexture(2, m.Image);
	test.frame(0, [&]
	{
		test.rect(flat(unused), 0, -1, 0);
		test.rect(twoNames, 20, 0, 1);
	});
	test.expect(test.P.at(5, 5), 25, "drawn: beside a declaration that nothing uses");
	test.expect(test.P.at(26, 5), 90, "drawn: one texture under two names");
	d->unbindGraphicsBuffers();
	check(small->getReferenceCount() == 1, "unbindGraphicsBuffers() releases it", small->getReferenceCount(), 1);

	// A format that no buffer can have.
	for (const video::ECOLOR_FORMAT format : { video::ECF_R5G6B5, video::ECF_DXT1, video::ECF_D32, video::ECF_A8R8G8B8_SRGB, video::ECF_R9G9B9E5 })
	{
		BufU32* bad = bufMake({ 0xffffffff, 0xffffffff }, video::EHBF_COMPUTE_STRUCTURED, format);
		check(d->createHardwareBuffer(bad) != 0, "an element format no buffer can have: a structured buffer instead", format);
		bad->drop();
	}

	bufferDrawing(test, m);
	d->bindGraphicsBuffer(2, small); // the driver goes with it
	d->bindComputeBuffer(2, small, video::EHBT_COMPUTE);
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		check(ctx->queryFeature(video::EVDF_GRAPHICS_BUFFERS), "deferred: EVDF_GRAPHICS_BUFFERS");
		test.On = ctx;
		test.Control = ctx->getDeferredContextControl();
		test.Prefix = "deferred: ";
		bufferDrawing(test, m);
		ctx->bindGraphicsBuffer(2, small);
		ctx->bindComputeBuffer(2, small, video::EHBT_COMPUTE);
		ctx->drop();
		check(small->getReferenceCount() == 3, "a context that goes leaves no reference", small->getReferenceCount(), 3);
	}

	// What draws without a buffer cost, and draws with one. Of use in a release build only.
#ifdef _DEBUG
	const u32 draws = 100;
#else
	const u32 draws = 3000;
#endif
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 100);
	video::SMaterial tex = flat(m.Texture);
	tex.setTexture(2, m.Image);
	const struct { video::SMaterial M; const char* What; } costs[] =
	{
		{ flat(m.Flat), "without a texture" }, { tex, "with a texture" }, { flat(m.One), "with a buffer" }
	};
	for (const auto& cost : costs)
	{
		double best = 1e9;
		for (u32 round = 0; round < 8; ++round)
		{
			device->run();
			d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			d->setRenderTarget(test.Target, true, true, video::SColor(0));
			const auto start = std::chrono::steady_clock::now();
			for (u32 i = 0; i < draws; ++i)
			{
				d->setMaterial(cost.M);
				d->drawMeshBuffer(quad);
			}
			best = core::min_(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / draws);
			d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
			d->endScene();
		}
		printf("INFO: %.2f us a draw %s\n", best, cost.What);
	}
	quad->drop();

	for (Mesh* mesh : test.Meshes)
		mesh->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	check(small->getReferenceCount() == 1, "nor does the driver", small->getReferenceCount(), 1);
	small->drop();
}

//! The driver that has no buffers for graphics shaders, and its deferred context, which copies the calls.
static void bufferRefusals()
{
	SIrrlichtCreationParameters params;
	params.DriverType = video::EDT_NULL;
	params.LoggingLevel = ELL_NONE;
	IrrlichtDevice* device = createDeviceEx(params);
	video::IVideoDriver* d = device->getVideoDriver();
	BufU32* buffer = bufMake({ 1 });
	check(!d->queryFeature(video::EVDF_GRAPHICS_BUFFERS) && !d->queryFeature(video::EVDF_TYPED_BUFFERS), "null driver: neither flag");
	check(!d->bindGraphicsBuffer(0, buffer), "null driver: refused");
	d->unbindGraphicsBuffers();
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		ctx->getDeferredContextControl()->beginRecording();
		ctx->bindGraphicsBuffer(0, buffer);
		ctx->unbindGraphicsBuffers();
		check(!ctx->bindPixelShaderBuffer(1, buffer) && !ctx->bindPixelShaderTexture(1, 0), "null driver: no pixel stage UAVs in a deferred context");
		ctx->unbindPixelShaderResources();
		ctx->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		check(buffer->getReferenceCount() == 2, "null driver: a recording keeps what it binds", buffer->getReferenceCount(), 2);
		ctx->computeBarrier(buffer);
		ctx->beginComputeReadback(buffer, 0);
		ctx->resetStructureCount(buffer);
		ctx->copyStructureCount(buffer, 0, buffer);
		ctx->dispatchComputeShaderIndirect(buffer, 0);
		ctx->dispatchComputeShader(core::vector3d<u32>(1, 1, 1), buffer, buffer);
		check(buffer->getReferenceCount() == 10, "null driver: and what it computes with", buffer->getReferenceCount(), 10);
		d->executeDeferredContext(ctx->getDeferredContextControl());
		check(buffer->getReferenceCount() == 1, "null driver: until it was executed", buffer->getReferenceCount(), 1);
		ctx->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		ctx->getDeferredContextControl()->beginRecording();
		check(buffer->getReferenceCount() == 1, "null driver: or was discarded", buffer->getReferenceCount(), 1);
		ctx->drop();
	}
	check(buffer->getReferenceCount() == 1, "null driver: a recording releases what it copied", buffer->getReferenceCount(), 1);
	buffer->drop();
	device->drop();
}
