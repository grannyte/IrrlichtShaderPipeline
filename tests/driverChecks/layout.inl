// Memory layout of constant and structured buffers: C++ structs packed as D3D packs them.
#pragma pack(push, 4)
struct SPackedInner { f32 x[2]; f32 y; };
struct SPacked // offsets of the HLSL packing rules: a member may follow in the last array element or struct
{
	f32 a0, p0[3], a1, p1[3], a2; // float a[3]
	f32 b;                        // 36
	f32 p2[2];
	f32 c[3];                     // 48
	f32 d;                        // 60
	SPackedInner s;               // 64
	f32 e;                        // 76
	f32 m[3][4];                  // 80, float3x4 row_major
	f32 n0[4], n1[3];             // 128, column_major float3x2: two columns of three
	f32 f;                        // 156
};
struct SElement { f32 a[2]; f32 b[3]; f32 c; f32 d[3]; };
#pragma pack(pop)
#define LAYOUT_STRUCT \
	"struct Inner { float2 x; float y; };\n" \
	"struct Packed { float a[3]; float b; float3 c; float d; Inner s; float e; row_major float3x4 m; column_major float3x2 n; float f; };\n"
static const char* kLayoutCompute = LAYOUT_STRUCT
	"struct Element { float2 a; float3 b; float c; float3 d; };\n"
	"cbuffer Whole : register(b0) { Packed data; };\n"
	"cbuffer Loose : register(b1) { float la[3]; float lb; float3 lc; float ld; };\n"
	"cbuffer Raw : register(b2) { float ra[3]; float rb; float3 rc; float rd; };\n"
	"StructuredBuffer<Element> list : register(t0);\n"
	"StructuredBuffer<float3> threes : register(t1);\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() {\n"
	"outp[0] = data.a[1]; outp[1] = data.a[2]; outp[2] = data.b; outp[3] = data.c.x; outp[4] = data.c.z; outp[5] = data.d;\n"
	"outp[6] = data.s.y; outp[7] = data.e; outp[8] = data.m[1][2]; outp[9] = data.n[1][1]; outp[10] = data.f;\n"
	"outp[11] = la[2]; outp[12] = lb; outp[13] = lc.y; outp[14] = ld;\n"
	"outp[15] = list[1].a.y; outp[16] = list[1].b.x; outp[17] = list[1].b.z; outp[18] = list[1].c; outp[19] = list[1].d.z; outp[20] = list[2].a.x;\n"
	"outp[21] = threes[3].y; outp[22] = rb; outp[23] = rc.z; }\n";
static const char* kLayoutPixel = VS_FLAT LAYOUT_STRUCT
	"cbuffer Whole : register(b0) { Packed data; };\n"
	"float4 psMain(VSOut i) : SV_Target { return ((data.b + data.e + data.f) / 255.0).xxxx; }\n";

static void fillPacked(SPacked& p)
{
	static_assert(sizeof(SPacked) == 160, "HLSL packing");
	f32* v = (f32*)&p;
	for (u32 i = 0; i < 40; ++i)
		v[i] = (f32)(i + 1); // the value of a float is its position + 1
}
struct SLayout : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		SPacked p;
		fillPacked(p);
		if (Compute)
		{
			s->setComputeShaderConstant(s->getComputeShaderConstantID("data"), (const f32*)&p, sizeof(p) / 4);
			s->setComputeShaderConstant(s->getComputeShaderConstantID("ra"), (const f32*)&p, 16);
			const f32 lb = 72, ld = 74, lc[3] = { 75, 76, 77 }, la[9] = { 1, 0, 0, 0, 2, 0, 0, 0, 71 };
			s->setComputeShaderConstant(s->getComputeShaderConstantID("lb"), &lb, 1);
			s->setComputeShaderConstant(s->getComputeShaderConstantID("ld"), &ld, 1);
			s->setComputeShaderConstant(s->getComputeShaderConstantID("lc"), lc, 3);
			s->setComputeShaderConstant(s->getComputeShaderConstantID("la"), la, 9);
		}
		else
			s->setPixelShaderConstant(s->getPixelShaderConstantID("data"), (const f32*)&p, sizeof(p) / 4);
	}
	bool Compute;
};

template <class T> static scene::ComputeBuffer<T>* layoutBuffer(u32 n)
{
	scene::ComputeBuffer<T>* buffer = new scene::ComputeBuffer<T>();
	buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used(n);
	return buffer;
}

static void layoutChecks(video::IVideoDriver* d)
{
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	SLayout* compute = new SLayout();
	compute->Compute = true;
	SLayout* pixel = new SLayout();
	pixel->Compute = false;
	const s32 kernel = gpu->addComputeShader(kLayoutCompute, "main", video::ECST_CS_5_0, compute);
	const s32 material = gpu->addHighLevelShaderMaterial(kLayoutPixel, "vsMain", video::EVST_VS_5_0, kLayoutPixel, "psMain", video::EPST_PS_5_0,
		(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, pixel, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	compute->drop();
	pixel->drop();
	check(kernel >= 0 && material >= 0, "layout shaders");

	scene::ComputeBuffer<SElement>* list = layoutBuffer<SElement>(4);
	for (u32 i = 0; i < 4; ++i)
	{
		SElement e;
		for (u32 k = 0; k < 9; ++k)
			((f32*)&e)[k] = (f32)(100 + 10 * i + k);
		list->SetElement(i, e);
	}
	struct F3 { f32 v[3]; };
	scene::ComputeBuffer<F3>* threes = layoutBuffer<F3>(4);
	for (u32 i = 0; i < 4; ++i)
	{
		const F3 v = { { 200.f + 3 * i, 201.f + 3 * i, 202.f + 3 * i } };
		threes->SetElement(i, v);
	}
	scene::ComputeBuffer<u32>* out = layoutBuffer<u32>(24);
	for (u32 i = 0; i < 24; ++i)
		out->SetElement(i, 0);
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	d->setMaterial(flat(kernel));
	d->bindComputeBuffer(0, list, video::EHBT_SHADER_RESOURCE);
	d->bindComputeBuffer(1, threes, video::EHBT_SHADER_RESOURCE);
	d->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
	d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
	d->unbindComputeResources();
	video::ITexture* target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "layoutOut", video::ECF_A8R8G8B8);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
	d->setMaterial(flat(material));
	d->drawMeshBuffer(quad);
	d->setRenderTarget((video::ITexture*)0, false, false);
	d->endScene();
	out->downloadFromGPU();
	static const char* names[24] = { "a[1]", "a[2]", "member after an array", "vector", "vector end", "member after a vector", "nested struct",
		"member after a nested struct", "row_major 3x4", "column_major 3x2", "member after a matrix", "named array", "named member after an array",
		"named vector", "named member after a vector", "element float2", "element float3", "element float3 end", "element float", "element second float3",
		"stride of an element", "stride of a float3 buffer", "cbuffer written through its first member", "and its later members" };
	static const u32 want[24] = { 5, 9, 10, 13, 15, 16, 19, 20, 27, 38, 40, 71, 72, 76, 74, 111, 112, 114, 115, 118, 120, 210, 10, 15 };
	for (u32 i = 0; i < 24; ++i)
		check(out->getElement(i) == want[i], names[i], out->getElement(i), want[i]);
	check(close(texel(target), 10 + 20 + 40), "a struct over a whole cbuffer, pixel stage", texel(target), 70);
	quad->drop();
	list->drop();
	threes->drop();
	out->drop();
	d->removeTexture(target);
}
