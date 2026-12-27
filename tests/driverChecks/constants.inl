// SMaterial::Constants: objects with constants of their own and one material type, set and drawn by several threads, with
// and without a callback, on the driver and in a deferred context; and how the matrices of HLSL are filled in.
static const char* kConstantObject =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"cbuffer Object : register(b0) { float4x4 world; };\n"
	"cbuffer Look : register(b1) { float4 tint; float4 extra; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = mul(float4(i.pos, 1.0), world); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tint + extra; }\n";
// Both stages declare all of one buffer, and each reads another part of it.
static const char* kConstantShared =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"cbuffer All : register(b0) { float4 grow; float4 tint; };\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos * grow.xyz, 1.0); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tint; }\n";
static const char* kConstantMatrices =
	"cbuffer Values : register(b0) { float4x4 full; float3x3 turn; float after; float4x3 affine; float4 between; float4x4 bones[3]; uint4 last; };\n"
	"RWStructuredBuffer<float> data : register(u0);\n"
	"void put(uint at, float4 v) { data[at] = v.x; data[at + 1] = v.y; data[at + 2] = v.z; data[at + 3] = v.w; }\n"
	"[numthreads(1, 1, 1)] void main() {\n"
	"	float4 v = float4(1, 2, 3, 4);\n"
	"	put(0, mul(v, full));\n"
	"	put(4, float4(mul(v.xyz, turn), after));\n"
	"	put(8, float4(mul(v, affine), 0));\n"
	"	put(12, between);\n"
	"	for (uint i = 0; i < 3; ++i) put(16 + 4 * i, mul(v, bones[i]));\n"
	"	put(28, (float4)last); }\n";

// Variables outside of any buffer, as in Direct3D 9, beside one that is in a buffer
static const char* kConstantLoose =
	"struct VSIn { float3 pos : POSITION; float3 n : NORMAL; float4 col : COLOR; float2 uv : TEXCOORD0; };\n"
	"struct VSOut { float4 pos : SV_Position; };\n"
	"cbuffer Look : register(b0) { float4 extra; };\n"
	"float4 tint;\n"
	"float4 more[2];\n"
	"VSOut vsMain(VSIn i) { VSOut o; o.pos = float4(i.pos, 1.0); return o; }\n"
	"float4 psMain(VSOut i) : SV_Target { return tint + more[1] + extra; }\n";

struct SConstantCallback : public video::IShaderConstantSetCallBack
{
	std::atomic<long> Calls{ 0 };
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		++Calls;
		s->setVertexShaderConstant(s->getVertexShaderConstantID("world"), s->getVideoDriver()->getTransform(video::ETS_WORLD).pointer(), 16);
	}
};
//! Sets a whole buffer, and tells what the services say about one that is not there.
struct SConstantBufferCallback : public video::IShaderConstantSetCallBack
{
	f32 Look[8] = {};
	bool Missing = true;
	bool ByRegister = false;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("world"), core::IdentityMatrix.pointer(), 16);
		if (ByRegister)
		{
			// The matrix as the shader reads it, which is transposed: the identity is the same.
			s->setVertexShaderConstant(core::IdentityMatrix.pointer(), 0, 4);
			s->setPixelShaderConstant(Look, 0);
			s->setPixelShaderConstant(Look + 4, 1, 1);
			return;
		}
		s->setShaderConstantBuffer(s->getShaderConstantBufferID("Look", video::EST_PIXEL_SHADER), Look, sizeof(Look), video::EST_PIXEL_SHADER);
		Missing = Missing && s->getShaderConstantBufferID("Look", video::EST_GEOMETRY_SHADER) < 0 &&
			!s->setShaderConstantBuffer(-1, Look, sizeof(Look), video::EST_PIXEL_SHADER);
	}
};

//! Everything from the state of the context that draws, so one material can be drawn by two at once.
struct SConstantStateCallback : public video::IShaderConstantSetCallBack
{
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("world"), s->getVideoDriver()->getTransform(video::ETS_WORLD).pointer(), 16);
		const f32 g = s->getVideoDriver()->getTransform(video::ETS_VIEW)[0], tint[4] = { g, g, g, 1 };
		s->setPixelShaderConstant(s->getPixelShaderConstantID("tint"), tint, 4);
	}
};
//! Sets the colour only when it changes, as a callback of a type can that all objects have the same values with
struct SConstantOnceCallback : public video::IShaderConstantSetCallBack
{
	u32 Grey = 0;
	bool Changed = true;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setVertexShaderConstant(s->getVertexShaderConstantID("world"), core::IdentityMatrix.pointer(), 16);
		if (!Changed)
			return;
		Changed = false;
		const f32 tint[4] = { Grey / 255.f, Grey / 255.f, Grey / 255.f, 1 };
		s->setPixelShaderConstant(s->getPixelShaderConstantID("tint"), tint, 4);
	}
};

//! For the dispatches: another amount each time
struct SConstantAmountCallback : public video::IShaderConstantSetCallBack
{
	u32 Amount = 0;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		s->setComputeShaderConstant(s->getComputeShaderConstantID("amount"), &Amount, 1);
	}
};
// As kAdd with a larger buffer, and a thousand times as much
static const char* kConstantAddMore =
	"cbuffer Params : register(b0) { float4x4 unused; uint3 pad; uint amount; };\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { data[id.x] += amount * 1000 + (uint)unused[0][0]; }\n";

//! Draws another object of the type in the middle of its own constants
struct SConstantNestedCallback : public video::IShaderConstantSetCallBack
{
	u32 Grey = 0;
	video::SMaterial* Outer = 0;
	const video::SMaterial* Inner = 0;
	Mesh* Quad = 0;
	bool Inside = false;
	virtual void OnSetConstants(video::IMaterialRendererServices* s, s32)
	{
		const f32 g = (Inside ? 255 - Grey : Grey) / 255.f, tint[4] = { g, g, g, 1 };
		s->setPixelShaderConstant(s->getPixelShaderConstantID("tint"), tint, 4);
		if (!Inside)
		{
			Inside = true;
			// Then only the driver has the constants of the outer one, until it is given the inner one.
			if (Grey & 1)
				Outer->Constants.clear();
			s->getVideoDriver()->setMaterial(*Inner);
			s->getVideoDriver()->drawMeshBuffer(Quad);
			Inside = false;
		}
		s->setVertexShaderConstant(s->getVertexShaderConstantID("world"), core::IdentityMatrix.pointer(), 16);
	}
};

static void constantChecks(video::E_DRIVER_TYPE type)
{
	using namespace video;
	SMaterial survivor; // of the driver
	SRasterLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	params.EventReceiver = &log;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "constants: device");
	if (!device)
		return;
	IVideoDriver* d = device->getVideoDriver();
	if (type == EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	auto graphics = [&](const char* source, IShaderConstantSetCallBack* callback)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", EVST_VS_4_0, source, "psMain", EPST_PS_4_0,
			0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	};
	SConstantCallback* callback = new SConstantCallback();
	SConstantBufferCallback* wholeCallback = new SConstantBufferCallback();
	const s32 alone = graphics(kConstantObject, 0), called = graphics(kConstantObject, callback);
	const s32 whole = graphics(kConstantObject, wholeCallback), shared = graphics(kConstantShared, 0), loose = graphics(kConstantLoose, 0);
	SConstantStateCallback* stateCallback = new SConstantStateCallback();
	SConstantOnceCallback* onceCallback = new SConstantOnceCallback();
	SConstantNestedCallback* nestedCallback = new SConstantNestedCallback();
	const s32 state = graphics(kConstantObject, stateCallback), once = graphics(kConstantObject, onceCallback);
	const s32 nested = graphics(kConstantObject, nestedCallback);
	const s32 matrices = gpu->addComputeShader(kConstantMatrices, "main", ECST_CS_5_0, 0);
	const s32 adds = gpu->addComputeShader(kAdd, "main", ECST_CS_5_0, 0);
	check(alone >= 0 && called >= 0 && state >= 0 && once >= 0 && nested >= 0 && whole >= 0 && shared >= 0 && loose >= 0 && matrices >= 0 && adds >= 0, "constants: materials");

	auto grey = [](u32 g) { return SColor(255, g, g, g); };
	const core::dimension2d<u32> size(32, 32);
	ITexture* t[2] = { d->addRenderTargetTexture(size, "constants0", ECF_A8R8G8B8), d->addRenderTargetTexture(size, "constants1", ECF_A8R8G8B8) };
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	d->createHardwareBuffer(quad->getVertexBuffer(0));
	d->createHardwareBuffer(quad->getIndexBuffer());
	IVideoDriver* ctx = d->createDeferredContext();
	IDeferredContext* control = ctx ? ctx->getDeferredContextControl() : 0;
	check(control != 0, "constants: deferred context");
	if (!control)
		return;

	auto make = [&](s32 materialType)
	{
		SMaterial m = flat(materialType);
		d->createMaterialConstants(m);
		return m;
	};
	auto tint = [](SMaterial& m, u32 g, const c8* name = "tint")
	{
		const f32 v[4] = { g / 255.f, g / 255.f, g / 255.f, 1 };
		return m.Constants.set(name, v, 4, EST_PIXEL_SHADER);
	};
	auto place = [](SMaterial& m) { return m.Constants.set("world", core::IdentityMatrix.pointer(), 16, EST_VERTEX_SHADER); };
	auto back = [&](IVideoDriver* on) { on->setRenderTarget((ITexture*)0, false, false, grey(0)); };
	// 256 cells of 2 x 2 pixels, one draw each
	auto cells = [&](IVideoDriver* on, ITexture* target, const std::function<const SMaterial&(u32)>& material)
	{
		on->setRenderTarget(target, true, true, grey(0));
		for (u32 i = 0; i < 256; ++i)
		{
			const s32 x = (i % 16) * 2, y = (i / 16) * 2;
			on->setViewPort(core::rect<s32>(x, y, x + 2, y + 2));
			on->setMaterial(material(i));
			on->drawMeshBuffer(quad);
		}
		back(on);
	};
	auto wrong = [&](ITexture* target, const std::function<u32(u32)>& want)
	{
		const u8* p = static_cast<const u8*>(target->lock(ETLM_READ_ONLY));
		long bad = p ? 0 : 256;
		for (u32 i = 0; p && i < 256; ++i)
		{
			const u8 got = p[(i / 16) * 2 * target->getPitch() + (i % 16) * 2 * 4 + 1];
			if (!close(got, want(i)) && ++bad <= 3)
				printf("     cell %u is %u, not %u\n", i, (unsigned)got, want(i));
		}
		if (p)
			target->unlock();
		return bad;
	};
	auto frame = [&](const std::function<void()>& work)
	{
		device->run();
		control->beginRecording();
		d->beginScene(true, true, grey(0));
		work();
		d->executeDeferredContext(control);
		d->endScene();
		control->waitForCompletion();
	};

	// ---- the values, without the GPU
	{
		SMaterial solid = flat(EMT_SOLID), a = flat(alone);
		check(a.Constants.empty() && !d->createMaterialConstants(solid) && solid.Constants.empty(), "no constants for a built-in material");
		solid.MaterialType = (E_MATERIAL_TYPE)100000;
		check(!d->createMaterialConstants(solid), "none for a type that is not there");
		check(d->createMaterialConstants(a) && !a.Constants.empty(), "constants of a material");
		check(place(a) && tint(a, 10) && tint(a, 0, "extra"), "each one set by name");
		SMaterial b = a;
		check(a == b && !(a != b), "a copy is equal");
		tint(b, 20);
		check(a != b, "and different after one constant changes");
		const SShaderConstantLayout& layout = *a.Constants.getLayout();
		const s32 look = a.Constants.getBufferID("Look", EST_PIXEL_SHADER);
		auto value = [&](const SMaterial& m) { f32 v; memcpy(&v, m.Constants.getData(layout.getBuffers(EST_PIXEL_SHADER)[look]), 4); return (long)(v * 255 + .5f); };
		check(look >= 0 && value(a) == 10 && value(b) == 20, "each with its own value", look >= 0 ? value(a) * 1000 + value(b) : -1, 10020);
		tint(b, 10);
		check(a == b, "equal again when the values are");
		const f32 v[16] = {};
		check(!a.Constants.set("tint", v, 4, EST_GEOMETRY_SHADER) && !a.Constants.set("nothing", v, 4, EST_PIXEL_SHADER) &&
			!a.Constants.set(-1, v, 4, EST_PIXEL_SHADER) && !a.Constants.set(99, v, 4, EST_PIXEL_SHADER) &&
			!a.Constants.set("tint", (const f32*)0, 4, EST_PIXEL_SHADER) && !a.Constants.set("tint", v, 0, EST_PIXEL_SHADER) &&
			!a.Constants.setBuffer(-1, v, 16, EST_PIXEL_SHADER) && !SMaterial().Constants.set("tint", v, 4, EST_PIXEL_SHADER), "what is not there is refused");
		const f32 many[64] = { 40 / 255.f };
		check(a.Constants.set("tint", many, 64, EST_PIXEL_SHADER) && value(a) == 40, "more than fits is cut off", value(a), 40);
		const f32 some[4] = { 50 / 255.f };
		auto extra = [&](const SMaterial& m) { f32 v; memcpy(&v, m.Constants.getData(layout.getBuffers(EST_PIXEL_SHADER)[look]) + 16, 4); return (long)(v * 255 + .5f); };
		check(a.Constants.setBuffer(look, some, 8, EST_PIXEL_SHADER, 16) && extra(a) == 50 && value(a) == 40, "a part of a buffer", extra(a), 50);
		check(!a.Constants.setBuffer(look, some, 8, EST_PIXEL_SHADER, 32) && a.Constants.setBuffer(look, many, 256, EST_PIXEL_SHADER, 16) && extra(a) == 40,
			"none behind its end", extra(a), 40);
		check(!a.Constants.setRegisters(many, 2, 1, EST_PIXEL_SHADER) && !a.Constants.setRegisters(many, 0, 1, EST_GEOMETRY_SHADER) &&
			!a.Constants.setRegisters(many, ~0u, 1, EST_PIXEL_SHADER) && a.Constants.setRegisters(some, 1, 1, EST_PIXEL_SHADER) && extra(a) == 50,
			"by register", extra(a), 50);
		a.Constants.clear();
		check(a.Constants.empty() && a != b, "cleared");
	}

	// ---- an object each, one type, no callback
	std::vector<SMaterial> objects(256, make(alone));
	const s32 tintID = objects[0].Constants.getID("tint", EST_PIXEL_SHADER);
	{
		// Copies of one material until here, set by four threads at once.
		std::vector<std::thread> threads;
		for (u32 thread = 0; thread < 4; ++thread)
			threads.emplace_back([&, thread]
			{
				for (u32 i = thread; i < 256; i += 4)
				{
					const f32 g[4] = { i / 255.f, i / 255.f, i / 255.f, 1 };
					place(objects[i]);
					objects[i].Constants.set(tintID, g, 4, EST_PIXEL_SHADER);
				}
			});
		for (std::thread& thread : threads)
			thread.join();
	}
	long bad = 0;
	for (u32 round = 0; round < 6; ++round)
	{
		frame([&]
		{
			// The same materials, read by both.
			std::thread worker([&] { cells(ctx, t[0], [&](u32 i) -> const SMaterial& { return objects[255 - i]; }); });
			cells(d, t[1], [&](u32 i) -> const SMaterial& { return objects[i]; });
			worker.join();
		});
		bad += wrong(t[0], [](u32 i) { return 255 - i; }) + wrong(t[1], [](u32 i) { return i; });
	}
	check(bad == 0, "256 objects with their own constants, drawn by two threads at once: wrong cells", bad, 0);

	// ---- one object again and again, only its constants different: the material counts as changed
	{
		SMaterial one = objects[0];
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
				cells(pass ? ctx : d, t[pass], [&](u32 i) -> const SMaterial& { tint(one, (i * 7) & 255); return one; });
		});
		bad = wrong(t[0], [](u32 i) { return (i * 7) & 255; }) + wrong(t[1], [](u32 i) { return (i * 7) & 255; });
		check(bad == 0, "one object with other constants for each draw: wrong cells", bad, 0);
	}

	// ---- with a callback, which adds the transformation
	{
		std::vector<SMaterial> own(256, make(called));
		for (u32 i = 0; i < 256; ++i)
			tint(own[i], i);
		callback->Calls = 0;
		frame([&]
		{
			auto moved = [&](IVideoDriver* on, ITexture* target, bool inverse)
			{
				on->setRenderTarget(target, true, true, grey(0));
				for (u32 i = 0; i < 256; ++i)
				{
					core::matrix4 world;
					world.setScale(core::vector3df(1 / 16.f, 1 / 16.f, 1));
					world.setTranslation(core::vector3df(((i % 16) * 2 + 1) / 16.f - 1, 1 - ((i / 16) * 2 + 1) / 16.f, 0));
					on->setTransform(ETS_WORLD, world);
					on->setMaterial(own[inverse ? 255 - i : i]);
					on->drawMeshBuffer(quad);
				}
				on->setTransform(ETS_WORLD, core::IdentityMatrix);
				back(on);
			};
			std::thread worker([&] { moved(ctx, t[0], true); });
			moved(d, t[1], false);
			worker.join();
		});
		bad = wrong(t[0], [](u32 i) { return 255 - i; }) + wrong(t[1], [](u32 i) { return i; });
		check(bad == 0, "constants of the object under those of a callback, two threads: wrong cells", bad, 0);
		check(callback->Calls == 512, "one call per draw", callback->Calls, 512);
	}

	// What the shaders of a material have for a constant, transposed for a matrix
	auto value = [](const SMaterial& m, const c8* buffer, u32 at, E_SHADER_TYPE stage)
	{
		const s32 id = m.Constants.getBufferID(buffer, stage);
		f32 v = -1;
		if (id >= 0)
			memcpy(&v, m.Constants.getData(m.Constants.getLayout()->getBuffers(stage)[id]) + at * 4, 4);
		return v;
	};
	auto moveX = [](IVideoDriver* on, f32 x)
	{
		core::matrix4 world;
		world.setTranslation(core::vector3df(x, 0, 0));
		on->setTransform(ETS_WORLD, world);
	};

	// ---- what the callback sets is in the material that the application drew, also in one that had no constants
	{
		SMaterial own = make(called), none = flat(called), untouched = flat(called);
		tint(own, 45);
		const SMaterial fresh = none;
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
			{
				IVideoDriver* const on = pass ? ctx : d;
				on->setRenderTarget(t[pass], true, true, grey(0));
				moveX(on, 3 + 10.f * pass);
				on->setMaterial(own);
				on->drawMeshBuffer(quad);
				moveX(on, 4 + 10.f * pass);
				on->setMaterial(none);
				on->drawMeshBuffer(quad);
				check(value(own, "Object", 3, EST_VERTEX_SHADER) == 3 + 10.f * pass && value(none, "Object", 3, EST_VERTEX_SHADER) == 4 + 10.f * pass,
					pass ? "the callback sets the constants of the material, deferred" : "the callback sets the constants of the material",
					(long)value(own, "Object", 3, EST_VERTEX_SHADER), (long)(3 + 10 * pass));
				on->setTransform(ETS_WORLD, core::IdentityMatrix);
				back(on);
			}
		});
		check(fabsf(value(own, "Look", 0, EST_PIXEL_SHADER) - 45 / 255.f) < .001f && untouched.Constants.empty(), "and no other one");
		check(none == fresh && fresh.Constants.empty() && !none.Constants.empty(), "constants from drawing do not make a material another one");
		SMaterial copy = none;
		check(value(copy, "Object", 3, EST_VERTEX_SHADER) == 14 && tint(copy, 70) && value(none, "Look", 0, EST_PIXEL_SHADER) == 0,
			"a copy of it has its own");
		// From here on the application's: the next draw keeps the colour.
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
				cells(pass ? ctx : d, t[pass], [&](u32 i) -> const SMaterial& { return i & 1 ? copy : none; });
		});
		bad = wrong(t[0], [](u32 i) { return i & 1 ? 70 : 0; }) + wrong(t[1], [](u32 i) { return i & 1 ? 70 : 0; });
		check(bad == 0, "changed by the application after a draw: wrong cells", bad, 0);
	}

	// ---- a buffer is written when its values change, and else only bound. The first draws write it more than once: only what
	// ---- stays the same gets a buffer of the material.
	{
		SMaterial still = make(alone), moving = make(called);
		place(still);
		tint(still, 80);
		tint(moving, 80);
		auto draws = [&](IVideoDriver* on, ITexture* target, SMaterial& m)
		{
			const u32 before = m.Constants.getUploadCount();
			for (u32 i = 0; i < 5; ++i)
				frame([&] { cells(on, target, [&](u32) -> const SMaterial& { return m; }); });
			return (long)(m.Constants.getUploadCount() - before);
		};
		long got = draws(d, t[0], still);
		check(got >= 2 && got <= 6, "5 * 256 draws of an unchanged material write its two buffers at first", got, 6);
		got = draws(d, t[0], still);
		check(got == 0, "and then never again", got, 0);
		tint(still, 81);
		got = draws(d, t[0], still);
		check(got >= 1 && got <= 2, "a change of one buffer writes that one", got, 2);
		tint(still, 81);
		got = draws(d, t[0], still);
		check(got == 0, "setting the same value again none", got, 0);
		got = draws(d, t[1], moving);
		check(got <= 6, "nor does a callback that sets the same values", got, 6);
		got = draws(d, t[1], moving);
		check(got == 0, "none any more in the end", got, 0);
		bad = wrong(t[0], [](u32) { return 81; }) + wrong(t[1], [](u32) { return 80; });
		check(bad == 0, "and what they draw: wrong cells", bad, 0);
		got = draws(ctx, t[0], still);
		check(got <= (type == EDT_DIRECT3D11 ? 20 : 4), "deferred: at first, on Direct3D 11 in each recording", got, type == EDT_DIRECT3D11 ? 20 : 4);
		SMaterial same = still;
		got = draws(d, t[0], same);
		same = still;
		same = moving;
		check(got <= 6, "a copy has buffers of its own", got, 6);
		SMaterial one = make(alone);
		place(one);
		tint(one, 5);
		const u32 before = one.Constants.getUploadCount();
		frame([&] { cells(d, t[0], [&](u32 i) -> const SMaterial& { tint(one, i); return one; }); });
		got = (long)(one.Constants.getUploadCount() - before);
		check(got <= 256 + 3 && got >= 255, "one buffer of two changes for each draw: only that one is written", got, 259);
		bad = wrong(t[0], [](u32 i) { return i; });
		check(bad == 0, "and what that draws: wrong cells", bad, 0);
	}

	// ---- the callback of a type sets what all its objects share, once
	{
		SMaterial objects[2] = { flat(once), flat(once) };
		bad = 0;
		for (u32 g : { 60u, 120u, 180u })
		{
			onceCallback->Grey = g;
			onceCallback->Changed = true;
			frame([&] { cells(d, t[0], [&](u32 i) -> const SMaterial& { return objects[i & 1]; }); });
			bad += wrong(t[0], [g](u32) { return g; });
		}
		check(bad == 0, "a callback that only sets what changes: wrong cells", bad, 0);
	}

	// ---- a callback that draws another object of the type before it is done
	{
		SMaterial outer = flat(nested), inner = flat(nested);
		nestedCallback->Outer = &outer;
		nestedCallback->Inner = &inner;
		nestedCallback->Quad = quad;
		bad = 0;
		for (u32 round = 0; round < 3; ++round)
		{
			frame([&]
			{
				for (u32 pass = 0; pass < 2; ++pass)
					cells(pass ? ctx : d, t[pass], [&](u32 i) -> const SMaterial& { nestedCallback->Grey = i; return outer; });
			});
			bad += wrong(t[0], [](u32 i) { return i; }) + wrong(t[1], [](u32 i) { return i; });
		}
		check(bad == 0, "a callback that draws in the middle of its constants: wrong cells", bad, 0);
	}

	// ---- one material, drawn by two threads at once with other values for each draw
	{
		SMaterial none = flat(state), own = make(state);
		tint(own, 0, "extra");
		for (SMaterial* m : { &none, &own })
		{
			bad = 0;
			for (u32 round = 0; round < 6; ++round)
			{
				frame([&]
				{
					auto draw = [&](IVideoDriver* on, ITexture* target, u32 flip)
					{
						cells(on, target, [&](u32 i) -> const SMaterial&
						{
							core::matrix4 view;
							view[0] = (i ^ flip) / 255.f;
							on->setTransform(ETS_VIEW, view);
							return *m;
						});
						on->setTransform(ETS_VIEW, core::IdentityMatrix);
					};
					std::thread worker([&] { draw(ctx, t[0], 255); });
					draw(d, t[1], 0);
					worker.join();
				});
				bad += wrong(t[0], [](u32 i) { return i ^ 255; }) + wrong(t[1], [](u32 i) { return i; });
			}
			check(bad == 0, m == &own ? "one material with its own constants, drawn by two threads at once: wrong cells" :
				"one material without, drawn by two threads at once: wrong cells", bad, 0);
		}
	}

	// ---- recorded first and executed last: the recording keeps what it was given
	{
		SMaterial m = make(alone);
		place(m);
		bad = 0;
		for (u32 round = 0; round < 6; ++round)
		{
			const u32 first = 20 + round, second = 120 + round;
			frame([&]
			{
				tint(m, first);
				cells(ctx, t[0], [&](u32) -> const SMaterial& { return m; });
				tint(m, second);
				cells(d, t[1], [&](u32) -> const SMaterial& { return m; });
			});
			bad += wrong(t[0], [=](u32) { return first; }) + wrong(t[1], [=](u32) { return second; });
			// Not changed since the recording that is executed second
			frame([&]
			{
				cells(ctx, t[0], [&](u32) -> const SMaterial& { return m; });
				cells(d, t[1], [&](u32) -> const SMaterial& { return m; });
			});
			bad += wrong(t[0], [=](u32) { return second; }) + wrong(t[1], [=](u32) { return second; });
		}
		check(bad == 0, "changed between a recording and its execution: wrong cells", bad, 0);
	}

	// ---- gone before the device draws it
	{
		bad = 0;
		for (u32 round = 0; round < 4; ++round)
		{
			std::unique_ptr<SMaterial> gone[2];
			auto draw = [&](IVideoDriver* on, ITexture* target, u32 which)
			{
				cells(on, target, [&](u32 i) -> const SMaterial&
				{
					gone[which].reset(new SMaterial(objects[(i + round) & 255]));
					return *gone[which];
				});
				gone[which].reset();
			};
			frame([&]
			{
				std::thread worker([&] { draw(ctx, t[0], 0); });
				draw(d, t[1], 1);
				worker.join();
			});
			bad += wrong(t[0], [=](u32 i) { return (i + round) & 255; }) + wrong(t[1], [=](u32 i) { return (i + round) & 255; });
		}
		check(bad == 0, "materials deleted right after they are drawn: wrong cells", bad, 0);
	}

	// ---- between a material with its own and one without: neither sees the values of the other
	{
		SMaterial own = make(called), without = flat(called);
		tint(own, 90);
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
				cells(pass ? ctx : d, t[pass], [&](u32 i) -> const SMaterial& { return i & 1 ? own : without; });
		});
		bad = wrong(t[0], [](u32 i) { return i & 1 ? 90 : 0; }) + wrong(t[1], [](u32 i) { return i & 1 ? 90 : 0; });
		check(bad == 0, "a material without its own beside one with: wrong cells", bad, 0);
	}

	// ---- whole buffers
	{
		wholeCallback->Look[1] = 100 / 255.f;
		wholeCallback->Look[5] = 20 / 255.f;
		SMaterial own = make(alone);
		place(own);
		const f32 look[8] = { 0, 50 / 255.f, 0, 0, 0, 25 / 255.f, 0, 0 };
		check(own.Constants.setBuffer(own.Constants.getBufferID("Look", EST_PIXEL_SHADER), look, sizeof(look), EST_PIXEL_SHADER), "a whole buffer set");
		const SMaterial set = flat(whole);
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
				cells(pass ? ctx : d, t[pass], [&](u32 i) -> const SMaterial& { return i & 1 ? own : set; });
		});
		bad = wrong(t[0], [](u32 i) { return i & 1 ? 75 : 120; }) + wrong(t[1], [](u32 i) { return i & 1 ? 75 : 120; });
		check(bad == 0, "whole buffers, of a material and by a callback: wrong cells", bad, 0);
		check(wholeCallback->Missing, "a buffer that the stage does not have is refused");
		wholeCallback->ByRegister = true;
		wholeCallback->Look[1] = 90 / 255.f;
		wholeCallback->Look[5] = 40 / 255.f;
		frame([&]
		{
			for (u32 pass = 0; pass < 2; ++pass)
				cells(pass ? ctx : d, t[pass], [&](u32) -> const SMaterial& { return set; });
		});
		bad = wrong(t[0], [](u32) { return 130; }) + wrong(t[1], [](u32) { return 130; });
		check(bad == 0, "constants by register, by a callback: wrong cells", bad, 0);

		SMaterial free = make(loose);
		const f32 registers[12] = { 0, 60 / 255.f, 0, 0, 1, 1, 1, 1, 0, 30 / 255.f, 0, 0 };
		check(free.Constants.setRegisters(registers, 0, 3, EST_PIXEL_SHADER) && tint(free, 5, "extra"), "registers of variables outside of a buffer");
		frame([&] { cells(d, t[0], [&](u32) -> const SMaterial& { return free; }); });
		bad = wrong(t[0], [](u32) { return 95; });
		check(bad == 0, "and what they draw: wrong cells", bad, 0);
	}

	// ---- one buffer that both stages declare
	{
		SMaterial m = make(shared);
		const f32 grow[4] = { 1, 1, 1, 1 };
		m.Constants.set("grow", grow, 4, EST_VERTEX_SHADER);
		tint(m, 65);
		frame([&] { cells(d, t[0], [&](u32) -> const SMaterial& { return m; }); });
		bad = wrong(t[0], [](u32) { return 65; });
		check(bad == 0, "a buffer that two stages share: wrong cells", bad, 0);
	}

	// ---- another type with the old constants: they are for other shaders
	{
		SMaterial m = objects[77];
		m.MaterialType = (E_MATERIAL_TYPE)called;
		const long said = log.count("for another material type");
		frame([&] { for (u32 i = 0; i < 2; ++i) cells(d, t[0], [&](u32) -> const SMaterial& { return m; }); });
		bad = wrong(t[0], [](u32) { return 0; });
		check(bad == 0 && log.count("for another material type") == said + 1, "constants of another type are left alone, and said once", bad, 0);
		d->createMaterialConstants(m);
		tint(m, 33);
		frame([&] { cells(d, t[0], [&](u32) -> const SMaterial& { return m; }); });
		bad = wrong(t[0], [](u32) { return 33; });
		check(bad == 0, "new ones after the change of type: wrong cells", bad, 0);
	}

	// ---- dispatches
	typedef scene::ComputeBuffer<u32> Buffer;
	auto buffer = [&]
	{
		Buffer* b = new Buffer();
		b->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
		b->setHardwareMappingHint(scene::EHM_DYNAMIC);
		b->set_used(32);
		for (u32 i = 0; i < 32; ++i)
			b->SetElement(i, 0);
		return b;
	};
	auto dispatch = [&](IVideoDriver* on, const SMaterial& m, Buffer* data)
	{
		on->setMaterial(m);
		on->bindComputeBuffer(0, data, EHBT_COMPUTE);
		on->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		on->unbindComputeResources();
	};
	{
		Buffer* sums[2] = { buffer(), buffer() };
		std::vector<SMaterial> jobs(50, make(adds));
		for (u32 i = 0; i < 50; ++i)
		{
			const u32 amount = i + 1;
			jobs[i].Constants.set("amount", &amount, 1, EST_COMPUTE_SHADER);
		}
		frame([&]
		{
			for (const SMaterial& job : jobs)
			{
				dispatch(ctx, job, sums[0]);
				dispatch(d, job, sums[1]);
			}
		});
		for (u32 i = 0; i < 2; ++i)
		{
			sums[i]->downloadFromGPU();
			check(sums[i]->getElement(3) == 1275, i ? "50 dispatches with their own constants" : "50 dispatches with their own constants, deferred", sums[i]->getElement(3), 1275);
			sums[i]->drop();
		}
	}

	// ---- a compute material keeps its buffers as well, wherever the dispatch goes: beside a frame, in it, in a deferred
	// ---- context, on the compute queue
	{
		enum { ALONE, IN_FRAME, DEFERRED, QUEUE, PLACES };
		static const char* const places[PLACES] = { "outside of a frame", "in a frame", "in a deferred context", "on the compute queue" };
		auto amount = [](SMaterial& m, u32 v) { m.Constants.set("amount", &v, 1, EST_COMPUTE_SHADER); };
		auto at = [&](u32 place, const std::function<void(IVideoDriver*)>& work)
		{
			if (place == IN_FRAME || place == DEFERRED)
				frame([&] { work(place == DEFERRED ? ctx : d); });
			else
			{
				if (place == QUEUE)
					d->beginQueue(EGQ_COMPUTE);
				work(d);
				if (place == QUEUE)
					d->waitForTicket(d->endQueue());
			}
		};
		for (u32 place = 0; place < PLACES; ++place)
		{
			SMaterial m = make(adds);
			Buffer* sum = buffer();
			auto uploads = [&](u32 rounds)
			{
				const u32 before = m.Constants.getUploadCount();
				for (u32 round = 0; round < rounds; ++round)
					at(place, [&](IVideoDriver* on) { for (u32 i = 0; i < 10; ++i) dispatch(on, m, sum); });
				return (long)(m.Constants.getUploadCount() - before);
			};
			amount(m, 3);
			// A deferred context of Direct3D 11 writes them again in each recording.
			const bool again = type == EDT_DIRECT3D11 && place == DEFERRED;
			const long first = uploads(3), later = uploads(3);
			amount(m, 4);
			const long changed = uploads(1);
			core::stringc what = "an unchanged compute material is only bound ";
			what += places[place];
			check(first >= 1 && first <= (again ? 6 : 3) && later <= (again ? 6 : 0) && changed >= 1 && changed <= 2, what.c_str(),
				first * 10000 + later * 100 + changed, again ? 60602 : 30002);
			sum->downloadFromGPU();
			what = "and what it adds up to ";
			what += places[place];
			check(sum->getElement(3) == 60 * 3 + 10 * 4, what.c_str(), sum->getElement(3), 60 * 3 + 10 * 4);
			sum->drop();
		}

		// Each value is used twice, so it gets a buffer of the material, which the next value then replaces while the
		// device can still be reading it. One material in all the places in turn; nothing waits.
		SMaterial m = make(adds);
		Buffer* sum = buffer();
		u32 want = 0, value = 1;
		for (u32 round = 0; round < 60; ++round)
			for (u32 place = 0; place < PLACES; ++place)
			{
				auto work = [&](IVideoDriver* on)
				{
					for (u32 i = 0; i < 5; ++i, value = value * 7 % 1009)
					{
						amount(m, value);
						for (u32 k = 0; k < 3; ++k, want += value)
							dispatch(on, m, sum);
					}
				};
				if (place == QUEUE)
				{
					d->beginQueue(EGQ_COMPUTE);
					work(d);
					d->endQueue();
				}
				else
					at(place, work);
			}
		sum->downloadFromGPU();
		check(sum->getElement(3) == want, "one compute material in all of these places, with new values all the time", sum->getElement(3), want);

		// With a callback: a material for each dispatch that is gone at once, and one that changes its type each time
		SConstantAmountCallback* amounts = new SConstantAmountCallback();
		const s32 types[2] = { gpu->addComputeShader(kAdd, "main", ECST_CS_5_0, amounts), gpu->addComputeShader(kConstantAddMore, "main", ECST_CS_5_0, amounts) };
		SMaterial switched;
		for (u32 place = 0; place < PLACES; ++place)
			at(place, [&](IVideoDriver* on)
			{
				for (u32 i = 0; i < 20; ++i)
				{
					amounts->Amount = i + 1;
					switched.MaterialType = (E_MATERIAL_TYPE)types[i & 1];
					dispatch(on, switched, sum);
					SMaterial brief;
					brief.MaterialType = switched.MaterialType;
					dispatch(on, brief, sum);
					want += 2 * (i + 1) * (i & 1 ? 1000 : 1);
				}
			});
		sum->downloadFromGPU();
		check(types[0] >= 0 && types[1] >= 0 && sum->getElement(3) == want, "a callback, with materials that are gone at once and one that changes its type", sum->getElement(3), want);
		amounts->drop();

		// The material and the context go away before the device has run what they were used for.
		{
			// What a context is given between two recordings goes to the driver, except on Direct3D 11.
			const bool passes = type != EDT_DIRECT3D11;
			IVideoDriver* gone = d->createDeferredContext();
			frame([&] { d->executeDeferredContext(gone->getDeferredContextControl()); });
			SMaterial* brief = new SMaterial(make(adds));
			amount(*brief, 9);
			d->beginQueue(EGQ_COMPUTE);
			for (u32 i = 0; i < 4; ++i, want += passes ? 18 : 9)
			{
				if (passes)
					dispatch(gone, *brief, sum);
				dispatch(d, *brief, sum);
			}
			delete brief;
			gone->drop();
			std::vector<SMaterial> next(64, make(adds));
			for (SMaterial& other : next)
			{
				amount(other, 1);
				for (u32 k = 0; k < 2; ++k, ++want)
					dispatch(d, other, sum);
			}
			d->endQueue();
			sum->downloadFromGPU();
			check(sum->getElement(3) == want, "a material and a context that go away before the work is done", sum->getElement(3), want);
		}
		sum->drop();
	}

	// ---- matrices: v * M as in core::matrix4, for every kind that HLSL has
	{
		SMaterial m = make(matrices);
		f32 source[5][16], expected[32] = {};
		for (u32 k = 0; k < 5; ++k)
			for (u32 i = 0; i < 16; ++i)
				source[k][i] = (f32)(100 * k + i * i + 1);
		auto product = [&](u32 k, u32 rows, u32 column) { f32 sum = 0; for (u32 r = 0; r < rows; ++r) sum += (r + 1) * source[k][r * 4 + column]; return sum; };
		for (u32 c = 0; c < 4; ++c)
		{
			expected[c] = product(0, 4, c);
			expected[4 + c] = c < 3 ? product(1, 3, c) : 7;
			expected[8 + c] = c < 3 ? product(1, 4, c) : 0;
			expected[12 + c] = 11.f + c;
			for (u32 k = 0; k < 3; ++k)
				expected[16 + 4 * k + c] = product(2 + k, 4, c);
			expected[28 + c] = 21.f + c;
		}
		const f32 after = 7, between[4] = { 11, 12, 13, 14 };
		const u32 last[4] = { 21, 22, 23, 24 };
		// Those behind a matrix first: it must not reach over its end.
		SMaterialConstants& c = m.Constants;
		const bool set = c.set("after", &after, 1, EST_COMPUTE_SHADER) && c.set("between", between, 4, EST_COMPUTE_SHADER) && c.set("last", last, 4, EST_COMPUTE_SHADER) &&
			c.set("full", source[0], 16, EST_COMPUTE_SHADER) && c.set("turn", source[1], 16, EST_COMPUTE_SHADER) &&
			c.set("affine", source[1], 12, EST_COMPUTE_SHADER) && c.set("bones", source[2], 48, EST_COMPUTE_SHADER);
		check(set, "matrices set");
		Buffer* out = buffer();
		frame([&] { dispatch(d, m, out); });
		out->downloadFromGPU();
		static const char* names[8] = { "float4x4", "float3x3, and the float behind it", "float4x3", "the float4 behind that",
			"float4x4 [0]", "float4x4 [1]", "float4x4 [2]", "the uint4 behind the array" };
		for (u32 i = 0; i < 8; ++i)
		{
			long got = 0, want = 0;
			for (u32 k = 0; k < 4; ++k)
			{
				const u32 bits = out->getElement(i * 4 + k);
				f32 value;
				memcpy(&value, &bits, 4);
				if (value != expected[i * 4 + k] && got == want)
				{
					got = (long)value;
					want = (long)expected[i * 4 + k];
				}
			}
			check(got == want, names[i], got, want);
		}
		out->drop();
	}

	// ---- built-in materials whose constants the driver sets
	{
		ITexture* target = d->addRenderTargetTexture(size, "constantsLit", ECF_A8R8G8B8);
		d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
		ITexture* white = d->addTexture(core::dimension2d<u32>(4, 4), "constantsWhite", ECF_A8R8G8B8);
		ITexture* up = d->addTexture(core::dimension2d<u32>(4, 4), "constantsUp", ECF_A8R8G8B8);
		setTexture(white, 255);
		if (u32* p = static_cast<u32*>(up->lock(ETLM_WRITE_ONLY)))
		{
			for (u32 i = 0; i < 4 * up->getPitch() / 4; ++i)
				p[i] = 0x808080ff; // straight up, at height 0
			up->unlock();
		}
		scene::CMeshBuffer<S3DVertexTangents>* wall = new scene::CMeshBuffer<S3DVertexTangents>(d->getVertexDescriptor(2));
		const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
		for (u32 i = 0; i < 4; ++i)
		{
			const S3DVertexTangents v(core::vector3df(x[i], y[i], .5f), core::vector3df(0, 0, -1), grey(255), core::vector2df(.5f, .5f),
				core::vector3df(1, 0, 0), core::vector3df(0, 1, 0));
			wall->getVertexBuffer(0)->addVertex(&v);
		}
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			wall->getIndexBuffer()->addIndex(idx[i]);
		wall->setDirty();
		SLight light;
		light.Position.set(0, 0, -.5f);
		light.DiffuseColor.set(1, 1, 1, 1);
		const struct { E_MATERIAL_TYPE Type; const char* Name; } lit[] = { { EMT_NORMAL_MAP_SOLID, "a normal map" }, { EMT_PARALLAX_MAP_SOLID, "a parallax map" } };
		for (const auto& l : lit)
		{
			long got = 0;
			frame([&]
			{
				d->deleteAllDynamicLights();
				d->addDynamicLight(light);
				for (E_TRANSFORMATION_STATE state : { ETS_WORLD, ETS_VIEW, ETS_PROJECTION })
					d->setTransform(state, core::IdentityMatrix);
				SMaterial m = flat(l.Type);
				m.setTexture(0, white);
				m.setTexture(1, up);
				d->setRenderTarget(target, true, true, grey(0));
				d->setMaterial(m);
				d->drawMeshBuffer(wall);
				back(d);
			});
			if (const u8* p = static_cast<const u8*>(target->lock(ETLM_READ_ONLY)))
			{
				got = p[target->getPitch() * 16 + 16 * 4 + 1];
				target->unlock();
			}
			check(got >= 253, l.Name, got, 255);
		}
		// Two threads, and another vertex type for each draw. Both meshes were drawn before: the first draw makes their buffers.
		SMaterial solid = flat(EMT_SOLID);
		solid.setTexture(0, white);
		bad = 0;
		for (u32 round = 0; round < 6; ++round)
		{
			frame([&]
			{
				auto mixed = [&](IVideoDriver* on, ITexture* to, u32 first)
				{
					for (E_TRANSFORMATION_STATE state : { ETS_WORLD, ETS_VIEW, ETS_PROJECTION })
						on->setTransform(state, core::IdentityMatrix);
					on->setRenderTarget(to, true, true, grey(0));
					for (u32 i = 0; i < 256; ++i)
					{
						const s32 x = (i % 16) * 2, y = (i / 16) * 2;
						on->setViewPort(core::rect<s32>(x, y, x + 2, y + 2));
						on->setMaterial(solid);
						if ((i + first) & 1)
							on->drawMeshBuffer(wall);
						else
							on->drawMeshBuffer(quad);
					}
					back(on);
				};
				std::thread worker([&] { mixed(ctx, t[0], 1); });
				mixed(d, t[1], 0);
				worker.join();
			});
			bad += wrong(t[0], [](u32 i) { return i & 1 ? 200 : 255; }) + wrong(t[1], [](u32 i) { return i & 1 ? 255 : 200; });
		}
		check(bad == 0, "a built-in material with two vertex types, drawn by two threads at once: wrong cells", bad, 0);
		wall->drop();
	}

	// ---- what a draw costs
	{
		SMaterial without = flat(called), under = make(called);
		const char* names[3] = { "callback", "own constants", "own constants and callback" };
		for (u32 kind = 0; kind < 3; ++kind)
		{
			double best = 1e9;
			for (u32 round = 0; round < 4; ++round)
				frame([&]
				{
					d->setRenderTarget(t[0], true, true, grey(0));
					const auto start = std::chrono::steady_clock::now();
					for (u32 i = 0; i < 1000; ++i)
					{
						SMaterial& m = kind == 0 ? without : kind == 1 ? objects[i & 255] : under;
						if (kind == 2)
							tint(m, i & 255);
						d->setMaterial(m);
						d->drawMeshBuffer(quad);
					}
					best = core::min_(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / 1000);
					back(d);
				});
			printf("     %s: %.2f us per setMaterial() and draw\n", names[kind], best);
		}
	}

	survivor = objects[0];
	frame([&] { for (IVideoDriver* on : { d, ctx }) cells(on, t[0], [&](u32) -> const SMaterial& { return survivor; }); });
	callback->drop();
	wholeCallback->drop();
	stateCallback->drop();
	onceCallback->drop();
	nestedCallback->drop();
	quad->drop();
	objects.clear();
	ctx->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	check(survivor.Constants.getID("tint", EST_PIXEL_SHADER) == tintID && tint(survivor, 5), "a material that outlives its driver");
}
