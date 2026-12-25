// Arrays of resources, typed buffers, register spaces, push constants, and slots left empty.
static const char* kEmptySlots =
	"Texture2D tx[3] : register(t1);\n"
	"TextureCube cube : register(t4);\n"
	"Texture3D volume : register(t5);\n"
	"Texture2DArray layers : register(t6);\n"
	"Texture2D none : register(t7);\n"
	"SamplerState smp : register(s1);\n"
	"RWStructuredBuffer<uint> o : register(u0);\n"
	"RWTexture2D<float4> lost : register(u1);\n"
	"RWStructuredBuffer<uint> lostToo : register(u2);\n"
	"[numthreads(1, 1, 1)] void main()\n"
	"{\n"
	"	for (uint i = 0; i < 3; ++i) o[i] = 1 + (uint)round(tx[i].Load(int3(1, 1, 0)).r * 255.0);\n"
	"	o[3] = 1 + (uint)round(cube.SampleLevel(smp, float3(1, 0, 0), 0).r * 255.0);\n"
	"	o[4] = 1 + (uint)round(volume.Load(int4(0, 0, 0, 0)).r * 255.0);\n"
	"	o[5] = 1 + (uint)round(layers.Load(int4(0, 0, 0, 0)).r * 255.0);\n"
	"	o[6] = 1 + (uint)round(none.Load(int3(0, 0, 0)).r * 255.0);\n"
	"	lost[uint2(0, 0)] = 1.0; lostToo[3] = 9;\n"
	"	o[7] = 77;\n"
	"}\n";
static const char* kTyped =
	"Buffer<float4> colours : register(t0);\n"
	"Buffer<uint> ints : register(t1);\n"
	"Buffer<uint> empty : register(t2);\n"
	"StructuredBuffer<uint> spaced : register(t3, space1);\n"
	"RWStructuredBuffer<uint> o : register(u0);\n"
	"RWBuffer<uint> counts : register(u1);\n"
	"RWStructuredBuffer<uint> pair[2] : register(u3, space2);\n"
	"struct Constants { uint4 z; };\n"
	"ConstantBuffer<Constants> cb[2] : register(b3);\n"
	"struct Push { uint4 k; };\n"
	"[[vk::push_constant]] Push push;\n"
	"[numthreads(4, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{\n"
	"	InterlockedAdd(counts[2], ints[id.x]);\n"
	"	if (id.x) return;\n"
	"	o[0] = (uint)round(colours[1].y); o[1] = (uint)round(colours[1].w);\n"
	"	o[2] = 1 + empty[3]; o[3] = spaced[5]; o[4] = cb[0].z.x; o[5] = cb[1].z.y; o[6] = push.k.z;\n"
	"	uint n; ints.GetDimensions(n); o[7] = n;\n"
	"	pair[0][1] = 31; pair[1][1] = 32;\n"
	"}\n";
static const char* kTypedPixel = VS_SHAPES
	"Buffer<float4> colours : register(t1);\n"
	"RWBuffer<uint> marks : register(u1);\n"
	"float4 psMain(VSOut i) : SV_Target { marks[1] = 55; return colours[(uint)sel.x] / 255.0; }\n";
static const char* kEmptyCube = VS_SHAPES
	"TextureCube tex : register(t2); Texture3D volume : register(t3); Texture2DArray layers : register(t4);\n"
	"float4 psMain(VSOut i) : SV_Target { return 50.0 / 255.0 + tex.SampleLevel(smp, float3(0, 1, 0), 0) +\n"
	"	volume.SampleLevel(smp, float3(0, 1, 0), 0) + layers.SampleLevel(smp, float3(0, 0, 0), 0); }\n";
struct STypedConstants : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const u32 a[4] = { 101, 102, 103, 104 }, b[4] = { 201, 202, 203, 204 }, k[4] = { 301, 302, 303, 304 };
		s->setComputeShaderConstant(s->getComputeShaderConstantID("cb[0].z"), a, 4);
		s->setComputeShaderConstant(s->getComputeShaderConstantID("cb[1].z"), b, 4);
		s->setComputeShaderConstant(s->getComputeShaderConstantID("k"), k, 4);
	}
};

static void limitChecks(video::IVideoDriver* d)
{
	const bool vulkan = d->getDriverType() == video::EDT_VULKAN;
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	typedef scene::ComputeBuffer<u32> Buffer;
	auto makeBuffer = [](u32 n)
	{
		Buffer* buffer = new Buffer();
		buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
		buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
		buffer->set_used(n);
		for (u32 i = 0; i < n; ++i)
			buffer->SetElement(i, 0);
		return buffer;
	};
	auto expect = [](Buffer* buffer, u32 index, u32 want, const char* what)
	{
		check(buffer->getElement(index) == want, what, buffer->getElement(index), want);
	};
	video::ITexture* tex[3];
	for (u32 i = 0; i < 3; ++i)
	{
		video::IImage* image = d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(4, 4));
		image->fill(video::SColor(255, 40 * (i + 1), 0, 0));
		tex[i] = d->addTexture(core::stringc("limit") + core::stringc(i), image);
		image->drop();
	}
	SSel* sel = new SSel();
	auto material = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, sel, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	const s32 emptyMat = gpu->addComputeShader(kEmptySlots, "main", video::ECST_CS_5_0, 0);
	const s32 emptyCubeMat = material(kEmptyCube);
	STypedConstants* constants = new STypedConstants();
	const s32 typedMat = vulkan ? gpu->addComputeShader(kTyped, "main", video::ECST_CS_5_0, constants) : 0;
	const s32 typedPixelMat = vulkan ? material(kTypedPixel) : 0;
	check(emptyMat >= 0 && emptyCubeMat >= 0, "shaders with an array and empty slots");
	check(typedMat >= 0 && typedPixelMat >= 0, "shaders with typed buffers, spaces and push constants");

	Buffer *out = makeBuffer(8), *wrong = makeBuffer(8), *typed = makeBuffer(8), *colours = makeBuffer(12), *ints = makeBuffer(6),
		*counts = makeBuffer(4), *pair0 = makeBuffer(4), *pair1 = makeBuffer(4), *marks = makeBuffer(4);
	for (u32 i = 0; i < 12; ++i)
	{
		const f32 value = 10.f * i;
		u32 bits;
		memcpy(&bits, &value, 4);
		colours->SetElement(i, bits);
	}
	for (u32 i = 0; i < 6; ++i)
		ints->SetElement(i, 11 + i);
	video::ITexture* target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "limitOut", video::ECF_A8R8G8B8);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	u32 cubeGrey = 0, typedGrey = 0;
	for (u32 frame = 0; frame < 2; ++frame)
	{
		check(d->beginScene(true, true, video::SColor(255, 10, 10, 10)), "beginScene (limits)");
		d->setMaterial(flat(emptyMat));
		d->unbindComputeResources();
		d->bindComputeTexture(1, tex[0], false);
		if (frame)
			d->bindComputeTexture(2, tex[1], false);
		d->bindComputeTexture(3, tex[2], false);
		d->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		if (vulkan && frame)
		{
			// A texture of another kind than declared.
			for (u32 s = 4; s < 7; ++s)
				d->bindComputeTexture(s, tex[2], false);
			d->bindComputeBuffer(0, wrong, video::EHBT_COMPUTE);
			d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		}
		d->unbindComputeResources();
		if (vulkan)
		{
			d->setMaterial(flat(typedMat));
			d->bindComputeBuffer(0, colours, video::EHBT_SHADER_RESOURCE);
			d->bindComputeBuffer(1, ints, video::EHBT_SHADER_RESOURCE);
			d->bindComputeBuffer(3, ints, video::EHBT_SHADER_RESOURCE);
			d->bindComputeBuffer(0, typed, video::EHBT_COMPUTE);
			d->bindComputeBuffer(1, counts, video::EHBT_COMPUTE);
			d->bindComputeBuffer(3, pair0, video::EHBT_COMPUTE);
			d->bindComputeBuffer(4, pair1, video::EHBT_COMPUTE);
			d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			d->unbindComputeResources();
		}
		d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
		d->setMaterial(flat(emptyCubeMat));
		d->drawMeshBuffer(quad);
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(255, 0, 0, 0));
		cubeGrey = texel(target);
		if (vulkan)
		{
			gSel[0] = 2;
			d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
			d->bindComputeBuffer(1, colours, video::EHBT_SHADER_RESOURCE);
			d->bindPixelShaderBuffer(1, marks);
			d->setMaterial(flat(typedPixelMat));
			d->drawMeshBuffer(quad);
			d->unbindPixelShaderResources();
			d->unbindComputeResources();
			d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(255, 0, 0, 0));
			typedGrey = texel(target);
		}
		check(d->endScene(), "endScene (limits)");
		out->downloadFromGPU();
		expect(out, 0, 41, "first texture of an array");
		expect(out, 1, frame ? 81 : 1, "second one, left empty in the first frame");
		expect(out, 2, 121, "third one");
	}
	expect(out, 3, 1, "empty cube slot reads zero");
	expect(out, 4, 1, "empty volume slot reads zero");
	expect(out, 5, 1, "empty array slot reads zero");
	expect(out, 6, 1, "empty 2D slot reads zero in a compute shader");
	expect(out, 7, 77, "writes into empty UAV slots are dropped");
	check(close(cubeGrey, 50), "empty cube, volume and array layers of a draw read zero", cubeGrey, 50);
	if (vulkan)
	{
		wrong->downloadFromGPU();
		expect(wrong, 0, 41, "dispatch with textures of the wrong kind");
		for (u32 i = 3; i < 6; ++i)
			expect(wrong, i, 1, "texture of the wrong kind reads zero");
		typed->downloadFromGPU();
		counts->downloadFromGPU();
		pair0->downloadFromGPU();
		pair1->downloadFromGPU();
		marks->downloadFromGPU();
		expect(typed, 0, 50, "typed float4 buffer, y");
		expect(typed, 1, 70, "typed float4 buffer, w");
		expect(typed, 2, 1, "empty typed buffer reads zero");
		expect(typed, 3, 16, "buffer in another register space");
		expect(typed, 4, 101, "first constant buffer of an array");
		expect(typed, 5, 202, "second constant buffer of an array");
		expect(typed, 6, 303, "push constant of a compute shader");
		expect(typed, 7, 6, "typed buffer length");
		expect(counts, 2, 2 * (11 + 12 + 13 + 14), "atomic on a typed buffer");
		expect(pair0, 1, 31, "first buffer of a UAV array");
		expect(pair1, 1, 32, "second buffer of a UAV array");
		check(close(typedGrey, 90), "typed buffer read by a pixel shader", typedGrey, 90);
		expect(marks, 1, 55, "typed buffer written by a pixel shader");
	}
	Buffer* all[] = { out, wrong, typed, colours, ints, counts, pair0, pair1, marks };
	for (u32 i = 0; i < 9; ++i)
		all[i]->drop();
	constants->drop();
	sel->drop();
	quad->drop();
}
