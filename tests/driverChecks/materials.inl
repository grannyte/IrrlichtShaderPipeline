// What one material leaves behind for the next: every draw has to look as if it were the only one.
#define VS_MATERIALS \
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n" \
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n" \
	"Texture2D first : register(t0);\n" \
	"Texture2D second : register(t1);\n" \
	"SamplerState smp : register(s0);\n" \
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = i.col; return o; }\n"
static const char* kPlain = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kFirstOnly = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return first.SampleLevel(smp, float2(0.1, 0.5), 0); }\n";
static const char* kBoth = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return first.SampleLevel(smp, float2(0.1, 0.5), 0) + second.SampleLevel(smp, float2(0.1, 0.5), 0); }\n";
static const char* kPastEdge = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return first.SampleLevel(smp, float2(1.2, 0.5), 0); }\n";
static const char* kBetweenTexels = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return first.SampleLevel(smp, float2(0.501, 0.5), 0); }\n";
static const char* kPastEdgeToo = VS_MATERIALS
	"float4 psMain(VSOut i) : SV_Target { return first.SampleLevel(smp, float2(1.2, 0.5), 0) + 1.0 / 255.0; }\n";
// The texture and its sampler are read by the vertex stage only.
static const char* kVertexSample =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"Texture2D first : register(t0);\n"
	"SamplerState smp : register(s0);\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); o.col = first.SampleLevel(smp, float2(1.2, 0.5), 0); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kGeometrySample = VS_MATERIALS
	"[maxvertexcount(3)]\n"
	"void gsMain(triangle VSOut input[3], inout TriangleStream<VSOut> stream)\n"
	"{ for (int k = 0; k < 3; ++k) { VSOut v = input[k]; v.col = first.SampleLevel(smp, float2(0.1, 0.5), 0); stream.Append(v); } }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";
static const char* kMatrix =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"cbuffer VSParams : register(b0) { float4x4 place; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = mul(float4(i.pos, 1.0), place); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";

static const char* kMatrix43 =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; float4 col : COLOR0; };\n"
	"cbuffer VSParams : register(b0) { float4x3 place; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(mul(float4(i.pos, 1.0), place), 1.0); o.col = i.col; return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return i.col; }\n";

struct SPlace : public video::IShaderConstantSetCallBack
{
	core::matrix4 Place;
	int Count = 16;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("place"), Place.pointer(), Count);
	}
};
//! The attributes of S3DVertex in another order.
struct SShuffled
{
	core::vector2df Uv;
	f32 Color[4];
	core::vector3df Normal;
	core::vector3df Pos;
	bool operator==(const SShuffled& o) const { return !memcmp(this, &o, sizeof(o)); }
	bool operator<(const SShuffled& o) const { return memcmp(this, &o, sizeof(o)) < 0; }
};

//! Hands SMaterial::MaterialTypeParam of the material last announced to it to the shader.
struct SParam : public video::IShaderConstantSetCallBack
{
	f32 Value = 0;
	virtual void OnSetMaterial(const video::SMaterial& m) { Value = m.MaterialTypeParam; }
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const f32 v[4] = { Value, Value, Value, 1.f };
		s->setPixelShaderConstant(s->getPixelShaderConstantID("tint"), v, 4);
	}
};

static void materialChecks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device (materials)");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	SAmount* amount = new SAmount();
	const s32 addMat = d->getGPUProgrammingServices()->addComputeShader(kAdd, "main", video::ECST_CS_5_0, amount);
	amount->drop();
	device->run();
	check(d->beginScene(true, true, video::SColor(255, 0, 0, 0)), "beginScene (materials)");
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	auto user = [&](const char* source, s32 base = video::EMT_SOLID, video::IShaderConstantSetCallBack* callback = 0, const char* geometry = 0)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_5_0, source, "psMain", video::EPST_PS_5_0,
			geometry, geometry ? "gsMain" : "main", video::EGST_GS_5_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, geometry ? 3 : 0,
			callback, (video::E_MATERIAL_TYPE)base, 0, 0, video::EGSL_DEFAULT);
	};
	SPlace* place = new SPlace();
	SParam* param = new SParam();
	const s32 betweenTexels = user(kBetweenTexels), tinted = user(kTint, video::EMT_SOLID, param);
	const s32 plain = user(kPlain), firstOnly = user(kFirstOnly), both = user(kBoth), pastEdge = user(kPastEdge), pastEdgeToo = user(kPastEdgeToo),
		vertexSample = user(kVertexSample), geometrySample = user(kGeometrySample, video::EMT_SOLID, 0, kGeometrySample),
		matrix = user(kMatrix, video::EMT_SOLID, place), additive = user(kPlain, video::EMT_TRANSPARENT_ADD_COLOR);
	check(plain >= 0 && firstOnly >= 0 && both >= 0 && pastEdge >= 0 && pastEdgeToo >= 0 && vertexSample >= 0 && geometrySample >= 0 &&
		matrix >= 0 && additive >= 0, "materials for the switching checks");

	const core::dimension2d<u32> size(32, 32);
	video::ITexture* out = d->addRenderTargetTexture(size, "materialOut", video::ECF_A8R8G8B8);
	video::ITexture* side = d->addRenderTargetTexture(size, "materialSide", video::ECF_A8R8G8B8);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::ITexture* tex[3];
	for (u32 i = 0; i < 3; ++i)
	{
		tex[i] = d->addTexture(size, i == 0 ? "materialT0" : i == 1 ? "materialT1" : "materialT2", video::ECF_A8R8G8B8);
		setTexture(tex[i], 20 + 40 * i); // 20, 60, 100
	}
	video::ITexture* halves = d->addTexture(size, "materialHalves", video::ECF_A8R8G8B8); // 40 left, 200 right
	if (u8* p = static_cast<u8*>(halves->lock(video::ETLM_WRITE_ONLY)))
	{
		for (u32 y = 0; y < 32; ++y)
			for (u32 x = 0; x < 32; ++x)
				memset(p + y * halves->getPitch() + x * 4, x < 16 ? 40 : 200, 4);
		halves->unlock();
	}

	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 90);
	auto begin = [&](u32 g) { d->setRenderTarget(out, true, true, grey(g)); };
	auto result = [&]
	{
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		return texel(out);
	};
	auto draw = [&](const video::SMaterial& m)
	{
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
	};
	auto textured = [&](s32 type, video::ITexture* t0, video::ITexture* t1)
	{
		video::SMaterial m = flat(type);
		m.setTexture(0, t0);
		m.setTexture(1, t1);
		return m;
	};
	auto wrapped = [&](s32 type, video::E_TEXTURE_CLAMP wrap)
	{
		video::SMaterial m = textured(type, halves, 0);
		m.TextureLayer[0].TextureWrapU = m.TextureLayer[0].TextureWrapV = wrap;
		return m;
	};
	auto identity = [&] { for (u32 i = 0; i < 3; ++i)
		d->setTransform(i == 0 ? video::ETS_WORLD : i == 1 ? video::ETS_VIEW : video::ETS_PROJECTION, core::IdentityMatrix); };
	identity();
	long got;

	// ---- textures
	begin(0);
	draw(textured(both, tex[0], tex[1]));
	draw(textured(firstOnly, tex[2], tex[1]));
	draw(textured(both, tex[2], tex[1]));
	got = result();
	check(close(got, 160), "a layer the material in between does not read stays bound", got, 160);

	scene::ComputeBuffer<u32>* data = new scene::ComputeBuffer<u32>();
	data->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	data->setHardwareMappingHint(scene::EHM_DYNAMIC);
	data->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		data->SetElement(i, 0);
	auto dispatch = [&](video::ITexture* t0)
	{
		gAmount = 1;
		d->setMaterial(textured(addMat, t0, 0));
		d->bindComputeBuffer(0, data, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	begin(0);
	draw(textured(firstOnly, tex[0], 0));
	dispatch(tex[2]);
	draw(textured(firstOnly, tex[2], 0));
	got = result();
	check(close(got, 100), "a texture first set by a compute material", got, 100);

	begin(0);
	draw(textured(plain, tex[1], 0));
	draw(textured(geometrySample, tex[1], 0));
	got = result();
	check(close(got, 60), "a texture set before the geometry shader that reads it", got, 60);
	begin(0);
	draw(textured(geometrySample, tex[0], 0));
	draw(textured(plain, tex[2], 0));
	draw(textured(geometrySample, tex[2], 0));
	got = result();
	check(close(got, 100), "a texture changed while no geometry shader was set", got, 100);

	// ---- samplers
	begin(0);
	draw(wrapped(pastEdge, video::ETC_REPEAT));
	got = result();
	check(close(got, 40), "repeat", got, 40);
	begin(0);
	draw(wrapped(pastEdge, video::ETC_REPEAT));
	draw(wrapped(pastEdgeToo, video::ETC_CLAMP_TO_EDGE));
	got = result();
	check(close(got, 201), "clamp in another material after repeat", got, 201);
	begin(0);
	draw(wrapped(pastEdgeToo, video::ETC_CLAMP_TO_EDGE));
	draw(wrapped(pastEdge, video::ETC_REPEAT));
	got = result();
	check(close(got, 40), "repeat in another material after clamp", got, 40);
	begin(0);
	draw(wrapped(pastEdge, video::ETC_REPEAT));
	draw(wrapped(pastEdge, video::ETC_CLAMP_TO_EDGE));
	got = result();
	check(close(got, 200), "clamp in the same material after repeat", got, 200);
	begin(0);
	draw(wrapped(vertexSample, video::ETC_CLAMP_TO_EDGE));
	draw(wrapped(plain, video::ETC_REPEAT));
	draw(wrapped(vertexSample, video::ETC_REPEAT));
	got = result();
	check(close(got, 40), "a sampler changed while the vertex stage did not use it", got, 40);

	{
		// The first draw after a change of target against the same draw after another material.
		auto unfiltered = [&](s32 type)
		{
			video::SMaterial m = textured(type, halves, 0);
			m.TextureLayer[0].BilinearFilter = m.TextureLayer[0].TrilinearFilter = false;
			m.TextureLayer[0].AnisotropicFilter = 0;
			return m;
		};
		begin(0);
		draw(unfiltered(betweenTexels));
		const long alone = result();
		begin(0);
		draw(textured(firstOnly, halves, 0));
		draw(unfiltered(betweenTexels));
		got = result();
		printf("INFO: between two texels without a filter: %ld\n", alone);
		check(close(got, alone), "no filter after a bilinear material, as on its own", got, alone);
	}

	// ---- vertex layouts
	{
		video::IVertexDescriptor* layout = d->addVertexDescriptor("materialShuffledVertex");
		layout->addAttribute("inTexCoord0", 2, video::EVAS_TEXCOORD0, video::EVAT_FLOAT, 0);
		layout->addAttribute("inColor", 4, video::EVAS_COLOR, video::EVAT_FLOAT, 0);
		layout->addAttribute("inNormal", 3, video::EVAS_NORMAL, video::EVAT_FLOAT, 0);
		layout->addAttribute("inPosition", 3, video::EVAS_POSITION, video::EVAT_FLOAT, 0);
		scene::CMeshBuffer<SShuffled>* shuffled = new scene::CMeshBuffer<SShuffled>(layout);
		const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
		for (u32 i = 0; i < 4; ++i)
		{
			const f32 c = 150 / 255.f;
			const SShuffled v = { core::vector2df(0, 0), { c, c, c, 1 }, core::vector3df(0, 0, 1), core::vector3df(x[i], y[i], .5f) };
			shuffled->getVertexBuffer(0)->addVertex(&v);
		}
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			shuffled->getIndexBuffer()->addIndex(idx[i]);
		shuffled->setDirty();
		begin(0);
		draw(flat(plain));
		d->drawMeshBuffer(shuffled);
		got = result();
		check(close(got, 150), "one material, a second vertex layout", got, 150);
		begin(0);
		d->drawMeshBuffer(shuffled);
		d->drawMeshBuffer(quad);
		got = result();
		check(close(got, 90), "and back to the first", got, 90);
		shuffled->drop();

		Mesh* list = new Mesh(d->getVertexDescriptor(0)); // two triangles, no index
		const u32 corner[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
		{
			const video::S3DVertex v(x[corner[i]], y[corner[i]], .5f, 0, 0, 1, grey(130), 0, 0);
			list->getVertexBuffer(0)->addVertex(&v);
		}
		list->setDirty();
		begin(0);
		d->drawMeshBuffer(list);
		got = result();
		check(close(got, 130), "triangles without indices", got, 130);
		list->drop();
	}

	// ---- blending
	begin(50);
	draw(flat(video::EMT_TRANSPARENT_ADD_COLOR));
	got = result();
	check(close(got, 140), "additive", got, 140);
	begin(50);
	draw(flat(plain));
	draw(flat(additive));
	draw(flat(plain));
	got = result();
	check(close(got, 90), "opaque after additive, user materials", got, 90);
	begin(50);
	draw(flat(video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF));
	const long alone = result();
	begin(50);
	draw(flat(video::EMT_TRANSPARENT_ADD_COLOR));
	d->setRenderTarget(side, true, true, grey(0));
	d->setRenderTarget(out, false, false, grey(0));
	d->setRenderTarget(out, true, true, grey(50));
	draw(flat(video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF));
	got = result();
	check(close(got, alone), "alpha tested after additive, as on its own", got, alone);

	// The alpha a blended draw leaves in the target, after materials that blend alpha in other ways.
	{
		auto alphaOf = [&]
		{
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			const u8* p = static_cast<const u8*>(out->lock(video::ETLM_READ_ONLY));
			const long a = p ? p[out->getPitch() * 5 + 5 * 4 + 3] : -1;
			out->unlock();
			return a;
		};
		const s32 types[4] = { video::EMT_TRANSPARENT_VERTEX_ALPHA, video::EMT_TRANSPARENT_ADD_COLOR, video::EMT_TRANSPARENT_ALPHA_CHANNEL, -1 };
		const char* names[4] = { "vertex alpha", "additive", "alpha channel", "2D rectangle" };
		s32 premultiplied = -1;
		for (u32 i = 0; i < d->getMaterialRendererCount(); ++i)
			if (d->getMaterialRendererName(i) && strstr(d->getMaterialRendererName(i), "premultiplied"))
				premultiplied = i;
		for (u32 i = 0; i < 4; ++i)
		{
			long alpha[3];
			for (u32 k = 0; k < 3; ++k)
			{
				begin(50);
				identity(); // 2D drawing sets its own
				if (k)
					draw(flat(k == 1 ? (s32)video::EMT_TRANSPARENT_ALPHA_CHANNEL : premultiplied >= 0 ? premultiplied : (s32)video::EMT_TRANSPARENT_VERTEX_ALPHA));
				if (types[i] >= 0)
					draw(flat(types[i]));
				else
					d->draw2DRectangle(video::SColor(100, 80, 80, 80), core::rect<s32>(0, 0, 32, 32));
				alpha[k] = alphaOf();
			}
			char what[96];
			sprintf_s(what, "target alpha after %s, whatever came before", names[i]);
			printf("INFO: %s: %ld %ld %ld\n", what, alpha[0], alpha[1], alpha[2]);
			check(alpha[0] == alpha[1] && alpha[0] == alpha[2], what, alpha[1] * 1000 + alpha[2], alpha[0] * 1001);
		}
	}

	identity();
	// ---- the state of one material type changed between two draws, for a built-in and a user material
	for (u32 i = 0; i < 2; ++i)
	{
		const s32 type = i ? plain : video::EMT_SOLID;
		const char* kind = i ? "user material" : "built-in material";
		char what[96];
		auto pair = [&](const char* name, u32 clear, const video::SMaterial& one, const video::SMaterial& two, long want)
		{
			begin(clear);
			d->setMaterial(one);
			d->drawMeshBuffer(quad);
			d->setRenderTarget(side, false, false, grey(0));
			d->setMaterial(one);
			d->drawMeshBuffer(quad);
			d->setRenderTarget(out, true, true, grey(clear));
			d->setMaterial(two);
			d->drawMeshBuffer(quad);
			const long value = result();
			sprintf_s(what, "%s changed in one %s", name, kind);
			check(close(value, want), what, value, want);
		};
		const video::SMaterial base = flat(type);
		video::SMaterial m = base;
		m.ColorMask = video::ECP_NONE;
		pair("colour mask off", 50, base, m, 50);
		pair("colour mask on", 50, m, base, 90);
		m = base;
		m.FrontfaceCulling = true;
		video::SMaterial n = base;
		n.BackfaceCulling = true;
		begin(50);
		draw(m);
		draw(n);
		got = result();
		sprintf_s(what, "front then back faces culled in one %s", kind);
		check(close(got, 90), what, got, 90);
		m = base;
		m.Wireframe = true;
		pair("wireframe on", 50, base, m, 50);
		pair("wireframe off", 50, m, base, 90);
		m = base;
		m.ZBuffer = video::ECFN_NEVER;
		pair("depth test on", 50, base, m, 50);
		pair("depth test off", 50, m, base, 90);
	}

	// ---- constants
	place->Place = core::matrix4();
	place->Place[12] = 1.f; // the right half
	const core::matrix4 before = place->Place;
	begin(0);
	draw(flat(matrix));
	got = result();
	check(got == 0, "a translation given as a constant", got, 0);
	check(before == place->Place, "the caller's matrix is not changed");
	begin(0);
	draw(flat(matrix));
	got = result();
	check(got == 0, "the same matrix given again", got, 0);
	place->Count = 12;
	const s32 matrix43 = user(kMatrix43, video::EMT_SOLID, place);
	begin(0);
	draw(flat(matrix43));
	got = result();
	place->Place = core::matrix4();
	begin(0);
	draw(flat(matrix43));
	const long centred = result();
	check(got == 0 && close(centred, 90), "a float4x3 out of a matrix4", got * 1000 + centred, 90);
	place->Count = 16;

	// ---- a second context drawing with the same built-in material
	video::IVideoDriver* ctx = d->createDeferredContext();
	video::IDeferredContext* control = ctx ? ctx->getDeferredContextControl() : 0;
	if (control)
	{
		for (u32 i = 0; i < 3; ++i)
			ctx->setTransform(i == 0 ? video::ETS_WORLD : i == 1 ? video::ETS_VIEW : video::ETS_PROJECTION, core::IdentityMatrix);
		control->beginRecording();
		begin(0);
		draw(flat(video::EMT_SOLID));
		got = result();
		check(close(got, 90), "solid", got, 90);
		ctx->setRenderTarget(side, true, true, grey(0));
		video::SMaterial lit = flat(plain);
		lit.Lighting = true; // the default of SMaterial; without a light, black in a built-in material
		begin(0);
		draw(flat(video::EMT_SOLID));
		d->setViewPort(core::rect<s32>(0, 0, 32, 16));
		ctx->setMaterial(lit);
		ctx->drawMeshBuffer(quad);
		draw(flat(video::EMT_SOLID));
		got = result();
		check(close(got, 90), "solid, after a deferred context used a material based on it", got, 90);

		ctx->setRenderTarget(side, true, true, grey(0));
		ctx->setMaterial(flat(video::EMT_SOLID));
		ctx->drawMeshBuffer(quad);
		begin(0);
		draw(flat(plain));
		result();
		ctx->setRenderTarget(side, true, true, grey(0));
		ctx->setMaterial(flat(video::EMT_SOLID));
		ctx->drawMeshBuffer(quad);
		ctx->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->executeDeferredContext(control);
		got = texel(side);
		check(close(got, 90), "solid in a deferred context, after the immediate one used a material based on it", got, 90);
		control->waitForCompletion();
		control->beginRecording();

		video::SMaterial one = flat(tinted), two = flat(tinted);
		one.MaterialTypeParam = 80 / 255.f;
		two.MaterialTypeParam = 180 / 255.f;
		begin(0);
		draw(one);
		got = result();
		check(close(got, 80), "a callback told of its material", got, 80);
		ctx->setRenderTarget(side, true, true, grey(0));
		begin(0);
		draw(one);
		d->setViewPort(core::rect<s32>(0, 0, 32, 16));
		ctx->setMaterial(two);
		ctx->drawMeshBuffer(quad);
		draw(one);
		got = result();
		check(close(got, 80), "and told again after a deferred context used it", got, 80);
		ctx->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->executeDeferredContext(control);
		got = texel(side);
		check(close(got, 180), "the draw the deferred context recorded", got, 180);
		control->waitForCompletion();
		ctx->drop();
	}
	{
		// The cost of a change of material: a new texture each draw, one material type.
		const video::SMaterial one = textured(firstOnly, tex[0], 0), two = textured(firstOnly, tex[1], 0);
		double best = 1e9;
		begin(0);
		for (u32 round = 0; round < 5; ++round)
		{
			const auto t0 = std::chrono::steady_clock::now();
			for (u32 i = 0; i < 1000; ++i)
				draw(i & 1 ? one : two);
			best = core::min_(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 1000);
		}
		result();
		printf("INFO: a draw with a change of texture: %.2f us\n", best);
	}
	check(d->endScene(), "endScene (materials)");
	data->drop();
	place->drop();
	param->drop();
	quad->drop();
	device->drop();
}
