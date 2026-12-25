// Sampler settings and the shader features that need a device feature behind them.
static const char* kUvSample = VS_SHAPES
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, sel.xy, sel.w); }\n";
static const char* kVolumeUv = VS_SHAPES
	"Texture3D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleLevel(smp, sel.xyz, 0); }\n";
static const char* kCompare =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"cbuffer PSParams : register(b0) { float4 sel; };\n"
	"Texture2D tex : register(t0);\n"
	"SamplerComparisonState smp : register(s0);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.SampleCmpLevelZero(smp, sel.xy, sel.z).xxxx; }\n";
static const char* kClip =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float clip : SV_ClipDistance0; float cull : SV_CullDistance0; };\n"
	"cbuffer VSParams : register(b0) { float4 sel; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.clip = dot(float2(i.pos.x, 1.0), sel.xy); o.cull = sel.z; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return 1.0; }\n";
static const char* kSampleIndex =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"float4 psMain(VSOut i, uint s : SV_SampleIndex) : SV_Target { return s == 1 ? 1.0 : 0.0; }\n";
static const char* kDouble =
	"cbuffer Params : register(b0) { double wide; double base; };\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { data[0] = (uint)(float)(wide - base); }\n";
static const char* kInt64 =
	"cbuffer Params : register(b0) { uint64_t wide; };\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(1, 1, 1)] void main() { uint64_t v = wide * 3; data[1] = (uint)(v >> 32); data[2] = (uint)v; }\n";
static const char* kImageAtomic =
	"RWTexture2D<uint> target : register(u0);\n"
	"RWTexture2D<float4> other : register(u1);\n"
	"[numthreads(1, 1, 1)] void main() { uint old; InterlockedAdd(target[uint2(0, 0)], 1, old); other[uint2(0, 0)] = old; }\n";
static const char* kReadModify =
	"RWTexture2D<float4> target : register(u0);\n"
	"[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { target[id.xy] = target[id.xy].grba * 0.5; }\n";

struct SClipSel : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("sel"), gSel, 4);
	}
};
struct SWide : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const f64 wide = 16777217.0, base = 16777210.0; // a float cannot hold the first
		const u64 big = 0x1234567890ull;
		if (s->getComputeShaderConstantID("base") >= 0)
		{
			s->setComputeShaderConstant(s->getComputeShaderConstantID("wide"), &wide, 1);
			s->setComputeShaderConstant(s->getComputeShaderConstantID("base"), &base, 1);
		}
		else
			s->setComputeShaderConstant(s->getComputeShaderConstantID("wide"), &big, 1);
	}
};

static void samplerChecks(video::IVideoDriver* d)
{
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	const bool vulkan = d->getDriverType() == video::EDT_VULKAN, d3d12 = d->getDriverType() == video::EDT_DIRECT3D12;
	SSel* sel = new SSel();
	SClipSel* clip = new SClipSel();
	auto material = [&](const char* source, video::IShaderConstantSetCallBack* callback)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	const s32 uvMat = material(kUvSample, sel), volumeMat = material(kVolumeUv, sel), compareMat = material(kCompare, sel),
		clipMat = material(kClip, clip), sampleMat = material(kSampleIndex, 0), flatMat = material(kFlat, 0);
	check(uvMat >= 0 && volumeMat >= 0 && compareMat >= 0 && clipMat >= 0 && sampleMat >= 0 && flatMat >= 0, "sampler and feature materials");

	const core::dimension2d<u32> size(32, 32);
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	video::ITexture* out = d->addRenderTargetTexture(size, "samplerOut", video::ECF_A8R8G8B8);
	video::ITexture* depth = d->addRenderTargetTexture(size, "samplerDepth", video::ECF_D32);
	video::ITexture* msaa = d->addRenderTargetTexture(size, "samplerMsaa", video::ECF_A8R8G8B8, 4, 0, 1);
	video::ITexture* mips = d->addRenderTargetTexture(size, "samplerMips", video::ECF_A8R8G8B8, 1, 0, 1, video::ETT_2D, 0);
	video::ITexture* small = d->addUAVTexture(size, "smallUav", video::ECF_A8R8G8B8);
	const bool flag = d->getTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::IImage* image = d->createImage(video::ECF_A8R8G8B8, size);
	for (u32 y = 0; y < 32; ++y)
		for (u32 x = 0; x < 32; ++x)
			image->setPixel(x, y, grey(x < 16 ? 50 : 200));
	video::ITexture* halves = d->addTexture("samplerHalves", image);
	image->drop();
	core::array<video::IImage*> images;
	for (u32 i = 0; i < 5; ++i)
	{
		images.push_back(d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8)));
		images[i]->fill(grey(40 + 30 * i));
	}
	video::ITexture* stack = d->addTextureArray(images, video::ETT_3D, "samplerVolume");
	for (u32 i = 0; i < images.size(); ++i)
		images[i]->drop();
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, flag);
	check(out && depth && msaa && mips && small && halves && stack, "sampler textures");

	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	auto layered = [&](s32 type, video::ITexture* texture, const video::SMaterialLayer& layer, f32 x, f32 y, f32 z, f32 w)
	{
		gSel[0] = x; gSel[1] = y; gSel[2] = z; gSel[3] = w;
		d->setRenderTarget(out, true, true, grey(0));
		// D3D11 refreshes every state of a shader material only when it comes back from 2D.
		d->draw2DRectangle(grey(200), core::rect<s32>(0, 0, 32, 32));
		video::SMaterial m = flat(type);
		m.TextureLayer[0] = layer;
		m.setTexture(0, texture);
		m.UseMipMaps = true;
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		return texel(out);
	};
	auto layer = [](bool bilinear, bool trilinear, u8 anisotropic, u8 wrap)
	{
		video::SMaterialLayer l;
		l.BilinearFilter = bilinear; l.TrilinearFilter = trilinear; l.AnisotropicFilter = anisotropic;
		l.TextureWrapU = l.TextureWrapV = wrap;
		return l;
	};
	const video::SMaterialLayer repeat = layer(true, false, 0, video::ETC_REPEAT);

	check(d->beginScene(true, true, grey(10)), "beginScene (samplers)");
	long got;
	// Border colours.
	video::SMaterialLayer border = layer(true, false, 0, video::ETC_CLAMP_TO_BORDER);
	got = layered(uvMat, halves, border, -.5f, .5f, 0, 0);
	check(got == 0, "border: transparent black by default", got, 0);
	border.BorderColor = video::SColor(255, 10, 90, 30);
	got = layered(uvMat, halves, border, -.5f, .5f, 0, 0);
	check(close(got, 90), "border: own colour", got, 90);
	border.BorderColor = video::SColor(255, 255, 255, 255);
	got = layered(uvMat, halves, border, -.5f, .5f, 0, 0);
	check(got == 255, "border: white", got, 255);
	got = layered(uvMat, halves, border, .25f, .5f, 0, 0);
	check(close(got, 50), "border: not inside the texture", got, 50);
	// Address modes.
	got = layered(uvMat, halves, layer(true, false, 0, video::ETC_MIRROR_CLAMP), -.9f, .5f, 0, 0);
	check(close(got, 200), "mirrored once", got, 200);
	got = layered(uvMat, halves, layer(true, false, 0, video::ETC_MIRROR_CLAMP), -1.9f, .5f, 0, 0);
	check(close(got, 200), "then clamped", got, 200);
	got = layered(volumeMat, stack, layer(true, false, 0, video::ETC_CLAMP), .5f, .5f, 1.1f, 0);
	check(close(got, 40), "the W axis repeats", got, 40);
	// Filters.
	got = layered(uvMat, halves, repeat, .5f, .5f, 0, 0);
	check(close(got, 125), "bilinear between two texels", got, 125);
	got = layered(uvMat, halves, layer(false, false, 0, video::ETC_REPEAT), .5f, .5f, 0, 0);
	if (d3d12)
		check(got == 50 || got == 200, "no filter asked for: point sampling", got, 200);
	else
		check(close(got, 125), "no filter asked for: linear", got, 125);
	d->setRenderTarget(mips, true, true, grey(150));
	d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
	mips->regenerateMipMapLevels();
	d->setRenderTarget(mips, true, true, grey(30));
	d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
	got = layered(uvMat, mips, layer(true, true, 0, video::ETC_REPEAT), .5f, .5f, 0, .25f);
	check(close(got, 30), "bilinear wins over trilinear", got, 30);
	got = layered(uvMat, mips, layer(false, true, 0, video::ETC_REPEAT), .5f, .5f, 0, .25f);
	check(got >= 45 && got <= 63, "trilinear between two levels", got, 60);
	d->setAnisotropyLimit(1);
	got = layered(uvMat, mips, layer(false, false, 16, video::ETC_REPEAT), .5f, .5f, 0, .25f);
	check(got >= 45 && got <= 63, "anisotropic under a limit of 1 is trilinear", got, 60);
	d->setAnisotropyLimit(16);

	// Shadow map lookups against a depth of 0.5.
	d->setRenderTarget(out, true, true, grey(0), depth);
	{
		video::SMaterial m = flat(flatMat);
		m.ZBuffer = video::ECFN_ALWAYS;
		m.ZWriteEnable = true;
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
	}
	d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
	const struct { u8 func; f32 reference; long want; } compares[] = {
		{ video::ECFN_LESS, .4f, 255 }, { video::ECFN_LESS, .6f, 0 }, { video::ECFN_GREATEREQUAL, .4f, 0 },
		{ video::ECFN_GREATEREQUAL, .5f, 255 }, { video::ECFN_ALWAYS, .1f, 255 }, { video::ECFN_NEVER, .1f, 0 } };
	for (const auto& c : compares)
	{
		video::SMaterialLayer shadow = layer(true, false, 0, video::ETC_CLAMP);
		shadow.CompareFunc = c.func;
		got = layered(compareMat, depth, shadow, .5f, .5f, c.reference, 0);
		check(got == c.want, "comparison sampler", got, c.want);
	}

	// Clip distances cut at x > 0, cull distances drop the whole triangle.
	got = layered(clipMat, 0, repeat, 1, 0, 1, 0);
	check(close(got, 200), "clip distance: clipped half", got, 200);
	got = layered(clipMat, 0, repeat, -1, 0, 1, 0);
	check(got == 255, "clip distance: kept half", got, 255);
	got = layered(clipMat, 0, repeat, -1, 0, -1, 0);
	check(close(got, 200), "cull distance", got, 200);

	// One sample in four lit.
	d->setRenderTarget(msaa, true, true, grey(0));
	d->setMaterial(flat(sampleMat));
	d->drawMeshBuffer(quad);
	d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
	got = layered(uvMat, msaa, repeat, .5f, .5f, 0, 0);
	check(got >= 63 && got <= 65, "shading per sample", got, 64);

	// Storage images without a format of their own, 64 bit types.
	SAmount* amount = new SAmount();
	const s32 fillMat = gpu->addComputeShader(kFillTexture, "main", video::ECST_CS_5_0, amount);
	amount->drop();
	gAmount = 120;
	d->setMaterial(flat(fillMat));
	d->bindComputeTexture(0, small, true);
	d->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
	if (vulkan)
	{
		const s32 modifyMat = gpu->addComputeShader(kReadModify, "main", video::ECST_CS_5_0, 0);
		check(modifyMat >= 0, "shader reading a storage image it writes");
		d->setMaterial(flat(modifyMat));
		d->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
		check(gpu->addComputeShader(kImageAtomic, "main", video::ECST_CS_5_0, 0) >= 0, "shader with an atomic on a storage image");
	}
	d->unbindComputeResources();
	got = layered(uvMat, small, repeat, .5f, .5f, 0, 0);
	check(close(got, vulkan ? 60 : 120), "8 bit UAV texture written as float4", got, vulkan ? 60 : 120);

	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* buffer = new Buffer();
	buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		buffer->SetElement(i, 0);
	io::IAttributes& attributes = const_cast<io::IAttributes&>(d->getDriverAttributes());
	SWide* wide = new SWide();
	auto run = [&](const char* source, const char* what)
	{
		const s32 type = gpu->addComputeShader(source, "main", video::ECST_CS_5_0, wide);
		check(type >= 0, what);
		d->setMaterial(flat(type));
		d->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	const bool doubles = attributes.getAttributeAsBool("ShaderFloat64"), longs = attributes.getAttributeAsBool("ShaderInt64");
	printf("INFO: float64=%d int64=%d\n", (int)doubles, (int)longs);
	if (doubles)
		run(kDouble, "shader with doubles");
	if (longs)
		run(kInt64, "shader with 64 bit integers");
	check(d->endScene(), "endScene (samplers)");
	buffer->downloadFromGPU();
	if (doubles)
		check(buffer->getElement(0) == 7, "double constants keep their precision", buffer->getElement(0), 7);
	if (longs)
		check(buffer->getElement(1) == 0x36 && buffer->getElement(2) == 0x9D0369B0u, "64 bit integer constant", buffer->getElement(1), 0x36);
	buffer->drop();
	wide->drop();
	sel->drop();
	clip->drop();
	quad->drop();
}
