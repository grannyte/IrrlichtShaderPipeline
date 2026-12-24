// Every EVDF_* flag beside what the driver does: a flag may be neither true for something that fails nor
// false for something that works. Prints the whole table, so that two drivers can be compared.
static const char* const kFeatureNames[] =
{
	"RENDER_TO_TARGET",
	"HARDWARE_TL",
	"MULTITEXTURE",
	"BILINEAR_FILTER",
	"MIP_MAP",
	"MIP_MAP_AUTO_UPDATE",
	"STENCIL_BUFFER",
	"VERTEX_SHADER_1_1",
	"VERTEX_SHADER_2_0",
	"VERTEX_SHADER_3_0",
	"PIXEL_SHADER_1_1",
	"PIXEL_SHADER_1_2",
	"PIXEL_SHADER_1_3",
	"PIXEL_SHADER_1_4",
	"PIXEL_SHADER_2_0",
	"PIXEL_SHADER_3_0",
	"ARB_VERTEX_PROGRAM_1",
	"ARB_FRAGMENT_PROGRAM_1",
	"ARB_GLSL",
	"HLSL",
	"TEXTURE_NSQUARE",
	"TEXTURE_NPOT",
	"TEXTURE_ARRAY",
	"FRAMEBUFFER_OBJECT",
	"VERTEX_BUFFER_OBJECT",
	"ALPHA_TO_COVERAGE",
	"COLOR_MASK",
	"MULTIPLE_RENDER_TARGETS",
	"MRT_BLEND",
	"MRT_COLOR_MASK",
	"MRT_BLEND_FUNC",
	"GEOMETRY_SHADER",
	"OCCLUSION_QUERY",
	"POLYGON_OFFSET",
	"BLEND_OPERATIONS",
	"BLEND_SEPARATE",
	"TEXTURE_MATRIX",
	"TEXTURE_COMPRESSED_DXT",
	"VERTEX_SHADER_4_0",
	"PIXEL_SHADER_4_0",
	"GEOMETRY_SHADER_4_0",
	"COMPUTING_SHADER_4_0",
	"VERTEX_SHADER_4_1",
	"PIXEL_SHADER_4_1",
	"GEOMETRY_SHADER_4_1",
	"COMPUTING_SHADER_4_1",
	"VERTEX_SHADER_5_0",
	"PIXEL_SHADER_5_0",
	"GEOMETRY_SHADER_5_0",
	"COMPUTING_SHADER_5_0",
	"TEXTURE_MULTISAMPLING",
	"BOUND_COMPUTE_PIPELINE",
	"PIXEL_SHADER_UAV",
	"RASTERIZER_ORDERED_VIEWS",
	"DUAL_SOURCE_BLEND",
	"LOGIC_OP",
	"CONSERVATIVE_RASTERIZATION",
	"PIXEL_SHADER_STENCIL_REF",
	"PREDICATION",
	"TIMER_QUERY",
	"SHADER_MODEL_6",
	"MULTIPLE_VIEWPORTS",
	"MINMAX_FILTER",
	"TILED_RESOURCES",
	"NATIVE_DEFERRED_CONTEXT",
	"GPU_TIMER",
	"STENCIL_STATE",
	"DEPTH_CLAMP",
	"SCISSOR",
	"DRAW_RANGE",
	"INSTANCE_STEP_RATE",
	"TESSELLATION",
	"STREAM_OUTPUT_BUFFERS",
	"MULTI_DRAW_INDIRECT",
	"INDIRECT_COUNT",
	"GRAPHICS_BUFFERS",
	"TYPED_BUFFERS",
	"TEXTURE_REGIONS",
	"FRAME_LATENCY",
	"HDR_METADATA",
	"VIDEO_MEMORY_INFO",
	"SHARED_TEXTURES",
	"DEPTH_BOUNDS",
	"VARIABLE_RATE_SHADING",
	"SAMPLE_POSITIONS",
	"SHADER_16BIT_TYPES",
	"FENCES",
	"ASYNC_COMPUTE",
	"RENDER_PASS",
	"LAYERED_RENDERING",
	"LAYER_FROM_VERTEX_SHADER",
	"READ_ONLY_DEPTH",
	"TEXTURE_VIEWS",
	"MULTISAMPLE_TEXTURES",
	"TRANSIENT_TARGETS",
	"MESH_SHADER",
	"MULTIVIEW",
	"SHADING_RATE_IMAGE",
	"BINDLESS",
	"RAY_QUERY",
	"RAY_TRACING_PIPELINE",
};
static_assert(sizeof(kFeatureNames) / sizeof(kFeatureNames[0]) == video::EVDF_COUNT, "a name for every EVDF_* flag");

static const char* kPassGeometry = VS_FLAT
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle VSOut input[3], inout TriangleStream<VSOut> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { VSOut v = input[k]; v.col.rgb *= 0.5; stream.Append(v); } }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kSecondSlice = VS_FLAT
	"Texture2DArray slices : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return slices.Load(int4(0, 0, 1, 0)); }\n";
static const char* kFirstTexel = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(0, 0, 0)); }\n";
static const char* kThirdMip = VS_FLAT
	"Texture2D tex : register(t0);\n"
	"float4 psMain(VSOut i) : SV_Target { return tex.Load(int3(0, 0, 2)); }\n";

static const char* kTypedTexel = VS_FLAT
	"Buffer<float4> texels : register(t2);\n"
	"float4 psMain(VSOut i) : SV_Target { return texels[3]; }\n";

static const char* kBindlessTexel = VS_FLAT
	"#include \"IrrBindless.hlsl\"\n"
	"float4 psMain(VSOut i) : SV_Target { return IrrTextures2D[(uint)(i.col.g * 255.0 + 0.5)].Load(int3(0, 0, 0)); }\n";

// An override changes the fields of its flags and no other.
static void overrideChecks()
{
	video::SOverrideMaterial over;
	over.Enabled = true;
	over.Material.BlendFactor = video::pack_textureBlendFunc(video::EBF_ONE, video::EBF_ONE);
	over.Material.BlendOperation = video::EBO_MAX;
	over.Material.UseMipMaps = false;
	over.Material.ConservativeRaster = true;
	video::SMaterial m, want;
	over.EnableFlags = video::EMF_BLEND_FACTOR;
	over.apply(m);
	want.BlendFactor = over.Material.BlendFactor;
	check(m == want, "an override of the blend factor changes only that");
	over.EnableFlags = video::EMF_CONSERVATIVE_RASTER;
	over.apply(m);
	want.ConservativeRaster = true;
	check(m == want, "an override of conservative rasterization changes only that");
}

static void capabilityChecks(video::E_DRIVER_TYPE type)
{
	overrideChecks();
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.Stencilbuffer = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);

	const core::dimension2d<u32> size(32, 32);
	video::ITexture* target = d->addRenderTargetTexture(size, "capability", video::ECF_A8R8G8B8);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	auto material = [&](const char* source, video::E_VERTEX_SHADER_TYPE vs, video::E_PIXEL_SHADER_TYPE ps, bool geometry = false)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", vs, source, "psMain", ps, geometry ? source : (const c8*)0,
			"gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	// One draw of `grey` over a target cleared to `background`, with a coplanar quad of 50 drawn first when asked for.
	auto drawn = [&](const video::SMaterial& m, u32 grey, u32 background, bool under = false)
	{
		device->run();
		d->beginScene(true, true, video::SColor(255, 0, 0, 0));
		d->setRenderTarget(target, true, true, video::SColor(100, background, background, background));
		if (under)
		{
			video::SMaterial first = flat(m.MaterialType);
			first.ZBuffer = video::ECFN_ALWAYS;
			first.ZWriteEnable = true;
			fill(quad, 50);
			d->setMaterial(first);
			d->drawMeshBuffer(quad);
		}
		fill(quad, grey);
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		const long result = texel(target);
		d->endScene();
		return result;
	};
	auto targetAlpha = [&]
	{
		const u8* p = static_cast<const u8*>(target->lock(video::ETLM_READ_ONLY));
		const long alpha = p ? p[target->getPitch() * 5 + 5 * 4 + 3] : -1;
		target->unlock();
		return alpha;
	};

	s32 works[video::EVDF_COUNT]; // -1: no probe here
	for (s32& w : works)
		w = -1;
	const s32 flatMat = material(kFlat, video::EVST_VS_4_0, video::EPST_PS_4_0);
	works[video::EVDF_HLSL] = flatMat >= 0 && close(drawn(flat(flatMat), 200, 0), 200);
	works[video::EVDF_RENDER_TO_TARGET] = works[video::EVDF_HLSL];

	// Old targets are compiled as 5.0 where the API has nothing older.
	const struct { video::E_VERTEX_SHADER_TYPE Vs; video::E_PIXEL_SHADER_TYPE Ps; video::E_VIDEO_DRIVER_FEATURE VsFlag, PsFlag; } models[] =
	{
		{ video::EVST_VS_1_1, video::EPST_PS_1_1, video::EVDF_VERTEX_SHADER_1_1, video::EVDF_PIXEL_SHADER_1_1 },
		{ video::EVST_VS_1_1, video::EPST_PS_1_2, video::EVDF_VERTEX_SHADER_1_1, video::EVDF_PIXEL_SHADER_1_2 },
		{ video::EVST_VS_1_1, video::EPST_PS_1_3, video::EVDF_VERTEX_SHADER_1_1, video::EVDF_PIXEL_SHADER_1_3 },
		{ video::EVST_VS_1_1, video::EPST_PS_1_4, video::EVDF_VERTEX_SHADER_1_1, video::EVDF_PIXEL_SHADER_1_4 },
		{ video::EVST_VS_2_0, video::EPST_PS_2_0, video::EVDF_VERTEX_SHADER_2_0, video::EVDF_PIXEL_SHADER_2_0 },
		{ video::EVST_VS_3_0, video::EPST_PS_3_0, video::EVDF_VERTEX_SHADER_3_0, video::EVDF_PIXEL_SHADER_3_0 },
		{ video::EVST_VS_4_0, video::EPST_PS_4_0, video::EVDF_VERTEX_SHADER_4_0, video::EVDF_PIXEL_SHADER_4_0 },
		{ video::EVST_VS_4_1, video::EPST_PS_4_1, video::EVDF_VERTEX_SHADER_4_1, video::EVDF_PIXEL_SHADER_4_1 },
		{ video::EVST_VS_5_0, video::EPST_PS_5_0, video::EVDF_VERTEX_SHADER_5_0, video::EVDF_PIXEL_SHADER_5_0 },
	};
	for (const auto& model : models)
	{
		const s32 id = material(kFlat, model.Vs, model.Ps);
		works[model.VsFlag] = works[model.PsFlag] = id >= 0 && close(drawn(flat(id), 200, 0), 200);
	}
	const s32 geometryMat = material(kPassGeometry, video::EVST_VS_4_0, video::EPST_PS_4_0, true);
	works[video::EVDF_GEOMETRY_SHADER] = works[video::EVDF_GEOMETRY_SHADER_4_0] = geometryMat >= 0 && close(drawn(flat(geometryMat), 200, 0), 100);

	const struct { video::E_COMPUTE_SHADER_TYPE Cs; video::E_VIDEO_DRIVER_FEATURE Flag; } computes[] =
	{
		{ video::ECST_CS_4_0, video::EVDF_COMPUTING_SHADER_4_0 },
		{ video::ECST_CS_4_1, video::EVDF_COMPUTING_SHADER_4_1 },
		{ video::ECST_CS_5_0, video::EVDF_COMPUTING_SHADER_5_0 },
	};
	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* buffer = new Buffer();
	buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		buffer->SetElement(i, 0);
	SAmount* amount = new SAmount();
	u32 total = 0;
	for (const auto& compute : computes)
	{
		const s32 id = gpu->addComputeShader(kAdd, "main", compute.Cs, amount);
		gAmount = 7;
		if (id >= 0)
		{
			d->setMaterial(flat(id));
			d->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
			d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			d->unbindComputeResources();
			buffer->downloadFromGPU();
		}
		works[compute.Flag] = id >= 0 && buffer->getElement(3) == total + 7;
		total = buffer->getElement(3);
	}
	amount->drop();
	works[video::EVDF_BOUND_COMPUTE_PIPELINE] = works[video::EVDF_COMPUTING_SHADER_5_0];
	works[video::EVDF_PIXEL_SHADER_UAV] = d->bindPixelShaderBuffer(1, buffer);
	d->unbindPixelShaderResources();
	buffer->SetElement(3, 180);
	buffer->setDirty();
	works[video::EVDF_GRAPHICS_BUFFERS] = d->bindGraphicsBuffer(2, buffer) &&
		close(drawn(flat(material(kBufferRead, video::EVST_VS_5_0, video::EPST_PS_5_0)), 0, 0), 180);
	buffer->drop();
	buffer = new Buffer();
	buffer->setElementFormat(video::ECF_A8R8G8B8);
	buffer->set_used(4);
	buffer->SetElement(3, 0xff00b400);
	works[video::EVDF_TYPED_BUFFERS] = d->bindGraphicsBuffer(2, buffer) &&
		close(drawn(flat(material(kTypedTexel, video::EVST_VS_5_0, video::EPST_PS_5_0)), 0, 0), 180);
	d->unbindGraphicsBuffers();
	buffer->drop();

	// Textures.
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::ITexture* odd = d->addTexture(core::dimension2d<u32>(20, 10), "odd", video::ECF_A8R8G8B8);
	works[video::EVDF_TEXTURE_NPOT] = works[video::EVDF_TEXTURE_NSQUARE] = odd && odd->getSize() == core::dimension2d<u32>(20, 10);
	const s32 textured = material(kTextured, video::EVST_VS_4_0, video::EPST_PS_4_0);
	auto sampled = [&](s32 type, video::ITexture* texture)
	{
		video::SMaterial m = flat(type);
		m.setTexture(0, texture);
		return drawn(m, 0, 0);
	};
	u32 dds[32 + 8] = { 0x20534444, 124, 0x81007, 8, 8, 32 }; // an 8x8 .dds file of four BC1 blocks
	dds[19] = 32; // size and flags of the pixel format
	dds[20] = 4;
	dds[21] = 0x31545844; // "DXT1"
	dds[27] = 0x1000;
	for (u32 i = 0; i < 4; ++i)
		dds[32 + i * 2] = 0x84108410; // both ends of the block: green 130
	io::IReadFile* file = device->getFileSystem()->createMemoryReadFile(dds, sizeof(dds), "bc1.dds");
	video::ITexture* bc1 = d->getTexture(file);
	works[video::EVDF_TEXTURE_COMPRESSED_DXT] = bc1 && close(sampled(textured, bc1), 130);
	file->drop();
	core::array<video::IImage*> images;
	for (u32 i = 0; i < 2; ++i)
	{
		images.push_back(d->createImage(video::ECF_A8R8G8B8, core::dimension2d<u32>(8, 8)));
		images[i]->fill(video::SColor(255, 60 + 60 * i, 60 + 60 * i, 60 + 60 * i));
	}
	video::ITexture* slices = d->addTextureArray(images, video::ETT_2D_ARRAY, "slices");
	works[video::EVDF_TEXTURE_ARRAY] = slices && close(sampled(material(kSecondSlice, video::EVST_VS_4_0, video::EPST_PS_4_0), slices), 120);
	for (u32 i = 0; i < 2; ++i)
		images[i]->drop();
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, true);
	const s32 thirdMip = material(kThirdMip, video::EVST_VS_4_0, video::EPST_PS_4_0);
	video::IImage* plain = d->createImage(video::ECF_A8R8G8B8, size);
	plain->fill(video::SColor(255, 140, 140, 140));
	video::ITexture* mipped = d->addTexture("mipped", plain);
	plain->drop();
	works[video::EVDF_MIP_MAP] = close(sampled(thirdMip, mipped), 140);
	video::ITexture* mippedTarget = d->addRenderTargetTexture(size, "mippedTarget", video::ECF_A8R8G8B8, 1, 0, 1, video::ETT_2D, 0);
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	d->setRenderTarget(mippedTarget, true, true, video::SColor(255, 90, 90, 90));
	d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
	mippedTarget->regenerateMipMapLevels();
	d->endScene();
	works[video::EVDF_MIP_MAP_AUTO_UPDATE] = close(sampled(thirdMip, mippedTarget), 90);
	setTexture(mipped, 40);
	mipped->regenerateMipMapLevels();
	long mip = sampled(thirdMip, mipped);
	check(close(mip, 40), "regenerateMipMapLevels() after a lock", mip, 40);
	setTexture(mipped, 240);
	mipped->regenerateMipMapLevels();
	mip = sampled(thirdMip, mipped);
	check(close(mip, 240), "and after another", mip, 240);
	mip = sampled(textured, mipped);
	check(close(mip, 240), "level 0 stays as written", mip, 240);

	const u32 regionTexel = 0xFF6E6E6E;
	works[video::EVDF_TEXTURE_REGIONS] = d->updateTextureRegion(odd, video::STextureRegion(0, 0, 1, 1), &regionTexel) &&
		close(sampled(material(kFirstTexel, video::EVST_VS_4_0, video::EPST_PS_4_0), odd), 110);

	const u32 oddIndex = d->getBindlessIndex(odd);
	works[video::EVDF_BINDLESS] = oddIndex < 256 &&
		close(drawn(flat(material(kBindlessTexel, video::EVST_VS_5_0, video::EPST_PS_5_0)), oddIndex, 0), 110);

	// Blending by SMaterial::BlendOperation and BlendFactor.
	video::SMaterial blend = flat(flatMat);
	blend.BlendOperation = video::EBO_REVSUBTRACT;
	blend.BlendFactor = video::pack_textureBlendFunc(video::EBF_ONE, video::EBF_ONE);
	works[video::EVDF_BLEND_OPERATIONS] = close(drawn(blend, 50, 200), 150);
	blend.BlendOperation = video::EBO_ADD;
	blend.BlendFactor = video::pack_textureBlendFuncSeparate(video::EBF_ONE, video::EBF_ZERO, video::EBF_ZERO, video::EBF_ONE);
	works[video::EVDF_BLEND_SEPARATE] = close(drawn(blend, 50, 200), 50) && close(targetAlpha(), 100);
	// An operation without factors leaves the blending of the material type.
	video::SMaterial add = flat(gpu->addHighLevelShaderMaterial(kFlat, "vsMain", video::EVST_VS_4_0, kFlat, "psMain", video::EPST_PS_4_0,
		(const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_TRANSPARENT_ADD_COLOR,
		0, 0, video::EGSL_DEFAULT));
	add.setFlag(video::EMF_BLEND_OPERATION, true);
	long sum = drawn(add, 50, 100);
	check(close(sum, 150), "EBO_ADD without factors on an additive material", sum, 150);
	video::SMaterial solid = flat(flatMat);
	solid.setFlag(video::EMF_BLEND_OPERATION, true);
	sum = drawn(solid, 50, 100);
	check(close(sum, 50), "and on a solid one", sum, 50);

	// Polygon offset against a coplanar quad of 50, which writes its depth first. The comparison says which way is
	// near: the depth of the engine is reversed, a material that tests with less is of an application that isn't.
	const struct { u32 Test; u32 Factor; video::E_POLYGON_OFFSET Direction; long Want; const char* What; } offsets[] =
	{
		{ video::ECFN_GREATER, 0, video::EPO_FRONT, 50, "coplanar, greater, no offset: hidden" },
		{ video::ECFN_GREATER, 1, video::EPO_FRONT, 200, "coplanar, greater, EPO_FRONT: in front" },
		{ video::ECFN_GREATER, 7, video::EPO_FRONT, 200, "coplanar, greater, EPO_FRONT with factor 7: in front" },
		{ video::ECFN_GREATEREQUAL, 0, video::EPO_FRONT, 200, "coplanar, greater or equal, no offset: visible" },
		{ video::ECFN_GREATEREQUAL, 1, video::EPO_BACK, 50, "coplanar, greater or equal, EPO_BACK: behind" },
		{ video::ECFN_LESS, 1, video::EPO_FRONT, 200, "coplanar, less, EPO_FRONT: in front" },
		{ video::ECFN_LESSEQUAL, 1, video::EPO_BACK, 50, "coplanar, less or equal, EPO_BACK: behind" },
		{ video::ECFN_GREATER, 0, video::EPO_FRONT, 50, "coplanar, no offset after one with it: hidden" },
	};
	works[video::EVDF_POLYGON_OFFSET] = 1;
	for (const auto& offset : offsets)
	{
		video::SMaterial m = flat(flatMat);
		m.ZBuffer = (u8)offset.Test;
		m.ZWriteEnable = true;
		m.PolygonOffsetFactor = offset.Factor;
		m.PolygonOffsetDirection = offset.Direction;
		const long got = drawn(m, 200, 0, true);
		check(close(got, offset.Want), offset.What, got, offset.Want);
		if (!close(got, offset.Want))
			works[video::EVDF_POLYGON_OFFSET] = 0;
	}

	// Outside the range of the 0 a cleared depth buffer holds.
	video::SMaterial bounds = flat(flatMat);
	bounds.DepthBoundsMin = .5f;
	works[video::EVDF_DEPTH_BOUNDS] = close(drawn(bounds, 200, 30), 30);

	video::ITilePool* pool = d->createTilePool(4);
	works[video::EVDF_TILED_RESOURCES] = pool && pool->getTileCount() == 4;
	if (pool)
		pool->drop();

	core::array<video::STransientTarget> transient;
	transient.push_back(video::STransientTarget());
	transient[0].Size.set(64, 64);
	transient.push_back(transient[0]);
	core::array<video::ITexture*> transientTargets;
	video::STransientMemory transientMemory;
	works[video::EVDF_TRANSIENT_TARGETS] = d->addTransientTargets(transient, transientTargets, &transientMemory) &&
		transientMemory.Bytes && transientMemory.Bytes < transientMemory.SeparateBytes;

	for (u32 i = 0; i < video::EVDF_COUNT; ++i)
	{
		const bool flag = d->queryFeature((video::E_VIDEO_DRIVER_FEATURE)i);
		printf("FLAG %-28s %-3s  %s\n", kFeatureNames[i], flag ? "yes" : "no", works[i] < 0 ? "-" : works[i] ? "works" : "does not work");
		if (works[i] >= 0 && flag != (works[i] != 0))
		{
			char what[96];
			sprintf_s(what, "EVDF_%s says what the driver does", kFeatureNames[i]);
			check(false, what, flag, works[i]);
		}
	}
	check(!d->queryFeature(video::EVDF_RASTERIZER_ORDERED_VIEWS) || d->queryFeature(video::EVDF_PIXEL_SHADER_UAV),
		"rasterizer ordered views only with pixel-stage UAVs");
	d->disableFeature(video::EVDF_TEXTURE_ARRAY);
	check(!d->queryFeature(video::EVDF_TEXTURE_ARRAY), "disableFeature() wins");
	d->disableFeature(video::EVDF_TEXTURE_ARRAY, false);

	quad->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
