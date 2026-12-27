// The built-in materials against the fixed-function pipeline of Direct3D 9: what each does with its textures and colors,
// vertex colors, fog, lights, texture coordinates and clip planes, in 3D and 2D, on the driver and in a deferred context.
// The values come from the formulas of Direct3D 9, worked out by hand.
//! What the vertex descriptor "standardcolorf" says; S3DVertexScolorf has another float behind the position.
struct SFloatColorVertex
{
	core::vector3df Pos;
	core::vector3df Normal;
	video::SColorf Color;
	core::vector2df TCoords;
	bool operator==(const SFloatColorVertex& o) const { return !memcmp(this, &o, sizeof(o)); }
	bool operator<(const SFloatColorVertex& o) const { return memcmp(this, &o, sizeof(o)) < 0; }
};

static void fixedFunctionChecks(video::E_DRIVER_TYPE type)
{
	using namespace video;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "fixed function: device");
	if (!device)
		return;
	IVideoDriver* d = device->getVideoDriver();
	if (type == EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	IVideoDriver* ctx = d->createDeferredContext();
	IDeferredContext* control = ctx ? ctx->getDeferredContextControl() : 0;
	check(control != 0, "fixed function: deferred context");
	if (!control)
		return;

	const core::dimension2d<u32> size(32, 32);
	ITexture* target = d->addRenderTargetTexture(size, "fixedTarget", ECF_A8R8G8B8);
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
	//! One color for each quarter: left and right of the upper half, then of the lower one
	auto texture = [&](const c8* name, SColor a, SColor b, SColor c, SColor e)
	{
		ITexture* t = d->addTexture(size, name, ECF_A8R8G8B8);
		if (u8* p = static_cast<u8*>(t->lock(ETLM_WRITE_ONLY)))
		{
			for (u32 y = 0; y < 32; ++y)
				for (u32 x = 0; x < 32; ++x)
				{
					const SColor color = y < 16 ? (x < 16 ? a : b) : (x < 16 ? c : e);
					memcpy(p + y * t->getPitch() + x * 4, &color, 4);
				}
			t->unlock();
		}
		return t;
	};
	auto plain = [&](const c8* name, SColor c) { return texture(name, c, c, c, c); };
	const SColor color(128, 200, 100, 50);
	ITexture* const white = plain("fixedWhite", SColor(255, 255, 255, 255));
	ITexture* const first = plain("fixedFirst", SColor(160, 255, 128, 64));
	ITexture* const second = plain("fixedSecond", SColor(90, 64, 200, 128));
	ITexture* const thin = plain("fixedThin", SColor(100, 255, 128, 64));
	ITexture* const quarters = texture("fixedQuarters", SColor(255, 40, 40, 40), SColor(255, 100, 100, 100), SColor(255, 160, 160, 160), SColor(255, 220, 220, 220));
	ITexture* const up = plain("fixedUp", SColor(128, 128, 128, 255));		// normal straight up, half the height
	ITexture* const slanted = plain("fixedSlanted", SColor(0, 255, 128, 128));	// normal along the tangent

	typedef scene::CMeshBuffer<S3DVertexTangents> Wall;
	typedef scene::CMeshBuffer<S3DVertex2TCoords> Layered;
	typedef scene::CMeshBuffer<SFloatColorVertex> Floats;
	const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
	const core::vector3df toViewer(0, 0, -1);
	auto finish = [&](scene::IMeshBuffer* mesh)
	{
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			mesh->getIndexBuffer()->addIndex(idx[i]);
		mesh->setDirty();
	};
	//! \param uv The same at all four corners
	auto quad = [&](SColor c, core::vector2df uv = core::vector2df(.25f, .25f))
	{
		Mesh* mesh = new Mesh(d->getVertexDescriptor(0));
		for (u32 i = 0; i < 4; ++i)
		{
			const S3DVertex v(core::vector3df(x[i], y[i], .5f), toViewer, c, uv);
			mesh->getVertexBuffer(0)->addVertex(&v);
		}
		finish(mesh);
		return mesh;
	};
	Mesh* const colored = quad(color);
	Mesh* const whiteQuad = quad(SColor(255, 255, 255, 255));
	Layered* const layered = new Layered(d->getVertexDescriptor(1));
	Wall* const wall = new Wall(d->getVertexDescriptor(2));
	Wall* const lowWall = new Wall(d->getVertexDescriptor(2));
	Floats* const floats = new Floats(d->getVertexDescriptor("standardcolorf"));
	for (u32 i = 0; i < 4; ++i)
	{
		const core::vector3df pos(x[i], y[i], .5f);
		const S3DVertex2TCoords l(pos, toViewer, color, core::vector2df(.25f, .25f), core::vector2df(.75f, .75f));
		layered->getVertexBuffer(0)->addVertex(&l);
		const S3DVertexTangents w(pos, toViewer, color, core::vector2df(.4f, .7f), core::vector3df(1, 0, 0), core::vector3df(0, 1, 0));
		wall->getVertexBuffer(0)->addVertex(&w);
		const S3DVertexTangents e(pos, toViewer, SColor(255, 255, 255, 255), core::vector2df(.4f, .7f), core::vector3df(1, 0, 0), core::vector3df(0, 1, 0));
		lowWall->getVertexBuffer(0)->addVertex(&e);
		const SFloatColorVertex f = { pos, toViewer, SColorf(200 / 255.f, 100 / 255.f, 50 / 255.f, 1), core::vector2df(.25f, .25f) };
		floats->getVertexBuffer(0)->addVertex(&f);
	}
	finish(layered);
	finish(wall);
	finish(lowWall);
	finish(floats);

	auto grey = [](u32 g) { return SColor(255, g, g, g); };
	u32 red = 0;	// which byte of a texel
	//! \param draw What to draw, called for the driver and for the deferred context.
	//! \param at The pixel to look at, and four numbers for it: red, green, blue, and alpha if it matters
	struct SWant { u32 X, Y; long Color[4]; };
	auto expect = [&](const std::string& name, const std::function<void(IVideoDriver*)>& draw, const std::vector<SWant>& wants)
	{
		for (IVideoDriver* on : { d, ctx })
		{
			device->run();
			control->beginRecording();
			d->beginScene(true, true, grey(0));
			on->deleteAllDynamicLights();
			on->setAmbientLight(SColorf(0, 0, 0, 0));
			on->setFog();
			for (u32 i = 0; i < 3; ++i)
				on->enableClipPlane(i, false);
			for (E_TRANSFORMATION_STATE state : { ETS_WORLD, ETS_VIEW, ETS_PROJECTION })
				on->setTransform(state, core::IdentityMatrix);
			on->setRenderTarget(target, true, true, grey(20));
			draw(on);
			on->setRenderTarget((ITexture*)0, false, false, grey(0));
			d->executeDeferredContext(control);
			d->endScene();
			control->waitForCompletion();
			const u8* p = static_cast<const u8*>(target->lock(ETLM_READ_ONLY));
			bool ok = p != 0;
			std::string seen;
			for (const SWant& want : wants)
			{
				const u8* const texel = p + want.Y * target->getPitch() + want.X * 4;
				const long got[4] = { p ? texel[red] : -1, p ? texel[1] : -1, p ? texel[2 - red] : -1, p ? texel[3] : -1 };
				for (u32 i = 0; i < 4; ++i)
					ok = ok && (want.Color[i] < 0 || (got[i] >= want.Color[i] - 2 && got[i] <= want.Color[i] + 2));
				char text[160];
				sprintf(text, " (%ld %ld %ld %ld), want (%ld %ld %ld %ld)", got[0], got[1], got[2], got[3], want.Color[0], want.Color[1], want.Color[2], want.Color[3]);
				seen += text;
			}
			if (p)
				target->unlock();
			check(ok, (name + (on == ctx ? ", deferred" : "") + (ok ? "" : ":" + seen)).c_str());
		}
	};
	auto one = [](long r, long g, long b, long a = -1) { return std::vector<SWant>{ { 16, 16, { r, g, b, a } } }; };
	auto material = [&](E_MATERIAL_TYPE t, ITexture* a = 0, ITexture* b = 0)
	{
		SMaterial m = flat(t);
		m.setTexture(0, a);
		m.setTexture(1, b);
		return m;
	};
	auto drawing = [](const SMaterial& m, scene::IMeshBuffer* mesh)
	{
		return [&m, mesh](IVideoDriver* on) { on->setMaterial(m); on->drawMeshBuffer(mesh); };
	};
	auto expectDraw = [&](const std::string& name, const SMaterial& m, scene::IMeshBuffer* mesh, const std::vector<SWant>& wants)
	{
		expect(name, drawing(m, mesh), wants);
	};

	// ---- where red is, from a texture: tests/vulkanParity compares that with a screenshot
	{
		ITexture* const redOnly = plain("fixedRed", SColor(255, 255, 0, 0));
		const SMaterial m = material(EMT_SOLID, redOnly);
		device->run();
		d->beginScene(true, true, grey(0));
		d->setRenderTarget(target, true, true, grey(0));
		d->setMaterial(m);
		for (E_TRANSFORMATION_STATE state : { ETS_WORLD, ETS_VIEW, ETS_PROJECTION })
			d->setTransform(state, core::IdentityMatrix);
		d->drawMeshBuffer(whiteQuad);
		d->setRenderTarget((ITexture*)0, false, false, grey(0));
		d->endScene();
		if (const u8* p = static_cast<const u8*>(target->lock(ETLM_READ_ONLY)))
		{
			red = p[16 * target->getPitch() + 64] > 128 ? 0 : 2;
			check(p[16 * target->getPitch() + 64 + red] > 250, "a red texture is red");
			target->unlock();
		}
	}

	// ---- what the materials do with textures and color
	expectDraw("the color of a vertex", material(EMT_SOLID, white), colored, one(200, 100, 50, 128));
	expectDraw("without a texture", material(EMT_SOLID), colored, one(200, 100, 50, 128));
	expectDraw("a color of floats", material(EMT_SOLID, white), floats, one(200, 100, 50, 255));
	expectDraw("EMT_SOLID", material(EMT_SOLID, first), colored, one(200, 50, 13, 80));
	expectDraw("EMT_SOLID_2_LAYER", material(EMT_SOLID_2_LAYER, first, second), colored, one(159, 164, 96));
	expectDraw("EMT_LIGHTMAP", material(EMT_LIGHTMAP, first, second), colored, one(64, 100, 32));
	expectDraw("EMT_LIGHTMAP_ADD", material(EMT_LIGHTMAP_ADD, first, second), colored, one(255, 255, 192));
	expectDraw("EMT_LIGHTMAP_M2", material(EMT_LIGHTMAP_M2, first, second), colored, one(128, 201, 64));
	expectDraw("EMT_LIGHTMAP_M4", material(EMT_LIGHTMAP_M4, first, second), colored, one(255, 255, 128));
	expectDraw("EMT_LIGHTMAP_LIGHTING", material(EMT_LIGHTMAP_LIGHTING, first, second), colored, one(50, 39, 6));
	expectDraw("EMT_LIGHTMAP_LIGHTING_M2", material(EMT_LIGHTMAP_LIGHTING_M2, first, second), colored, one(100, 79, 13));
	expectDraw("EMT_LIGHTMAP_LIGHTING_M4", material(EMT_LIGHTMAP_LIGHTING_M4, first, second), colored, one(201, 157, 25));
	expectDraw("EMT_DETAIL_MAP", material(EMT_DETAIL_MAP, first, second), colored, one(137, 123, 13));
	expectDraw("EMT_SPHERE_MAP", material(EMT_SPHERE_MAP, first), colored, one(200, 50, 13));
	expectDraw("EMT_REFLECTION_2_LAYER", material(EMT_REFLECTION_2_LAYER, first, second), colored, one(50, 39, 6));
	expectDraw("EMT_TRANSPARENT_ADD_COLOR", material(EMT_TRANSPARENT_ADD_COLOR, first), colored, one(220, 70, 33));
	expectDraw("EMT_TRANSPARENT_ALPHA_CHANNEL", material(EMT_TRANSPARENT_ALPHA_CHANNEL, first), colored, one(77, 30, 18));
	{
		SMaterial m = material(EMT_TRANSPARENT_ALPHA_CHANNEL, first);
		m.MaterialTypeParam = .8f;
		expectDraw("EMT_TRANSPARENT_ALPHA_CHANNEL below its least alpha", m, colored, one(20, 20, 20));
	}
	expectDraw("EMT_TRANSPARENT_ALPHA_CHANNEL_REF", material(EMT_TRANSPARENT_ALPHA_CHANNEL_REF, first), colored, one(200, 50, 13));
	expectDraw("EMT_TRANSPARENT_ALPHA_CHANNEL_REF below 127", material(EMT_TRANSPARENT_ALPHA_CHANNEL_REF, thin), colored, one(20, 20, 20));
	expectDraw("EMT_TRANSPARENT_VERTEX_ALPHA", material(EMT_TRANSPARENT_VERTEX_ALPHA, first), colored, one(110, 35, 16));
	expectDraw("EMT_TRANSPARENT_REFLECTION_2_LAYER", material(EMT_TRANSPARENT_REFLECTION_2_LAYER, first, second), colored, one(35, 30, 13));
	{
		SMaterial m = material(EMT_ONETEXTURE_BLEND, first);
		m.MaterialTypeParam = pack_textureBlendFunc(EBF_SRC_ALPHA, EBF_ONE_MINUS_SRC_ALPHA, EMFN_MODULATE_2X, EAS_TEXTURE);
		expectDraw("EMT_ONETEXTURE_BLEND, doubled, alpha of the texture", m, colored, one(167, 70, 23));
		m.MaterialTypeParam = pack_textureBlendFunc(EBF_SRC_ALPHA, EBF_ONE_MINUS_SRC_ALPHA, EMFN_MODULATE_1X, EAS_VERTEX_COLOR);
		expectDraw("EMT_ONETEXTURE_BLEND, alpha of the vertex", m, colored, one(110, 35, 16));
		m.MaterialTypeParam = pack_textureBlendFunc(EBF_SRC_ALPHA, EBF_ONE_MINUS_SRC_ALPHA, EMFN_MODULATE_1X, EAS_VERTEX_COLOR | EAS_TEXTURE);
		expectDraw("EMT_ONETEXTURE_BLEND, alpha of both", m, colored, one(77, 30, 18));
	}
	expectDraw("a normal map, unlit", material(EMT_NORMAL_MAP_SOLID, first, up), wall, one(200, 50, 13));
	expectDraw("a normal map, added", material(EMT_NORMAL_MAP_TRANSPARENT_ADD_COLOR, first, up), wall, one(220, 70, 33));
	expectDraw("a normal map, blended", material(EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA, first, up), wall, one(110, 35, 16));
	expectDraw("a parallax map, unlit", material(EMT_PARALLAX_MAP_SOLID, first, up), wall, one(200, 50, 13));
	expectDraw("a parallax map, added", material(EMT_PARALLAX_MAP_TRANSPARENT_ADD_COLOR, first, up), wall, one(220, 70, 33));
	expectDraw("a parallax map, blended", material(EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA, first, up), wall, one(110, 35, 16));
	expectDraw("a vertex with tangents and EMT_SOLID", material(EMT_SOLID, first), wall, one(200, 50, 13));

	// ---- texture coordinates
	expectDraw("the first texture coordinates", material(EMT_SOLID, quarters), layered, one(31, 16, 8));
	expectDraw("the second ones for the second texture", material(EMT_LIGHTMAP, white, quarters), layered, one(220, 220, 220));
	expectDraw("the first ones for both with EMT_SOLID_2_LAYER", material(EMT_SOLID_2_LAYER, white, quarters), layered, one(147, 147, 147));
	expectDraw("the first ones for both without second ones", material(EMT_LIGHTMAP, white, quarters), colored, one(40, 40, 40));
	{
		SMaterial m = material(EMT_LIGHTMAP, quarters, white);
		m.getTextureMatrix(0).setTextureTranslate(.5f, 0);
		expectDraw("a texture matrix, to the right", m, whiteQuad, one(100, 100, 100));
		m.getTextureMatrix(0).setTextureTranslate(0, .5f);
		expectDraw("a texture matrix, down", m, whiteQuad, one(160, 160, 160));
		SMaterial l = material(EMT_LIGHTMAP, white, quarters);
		l.getTextureMatrix(1).setTextureScale(1, -1);
		l.getTextureMatrix(1).setTextureTranslate(0, 1);
		expectDraw("a texture matrix of the second layer", l, whiteQuad, one(160, 160, 160));
	}
	// A view that turns, and a projection that undoes it: the quad stays where it is.
	auto turned = [](IVideoDriver* on, const core::matrix4& world, const core::matrix4& view)
	{
		core::matrix4 projection = view * world;
		projection.makeInverse();
		on->setTransform(ETS_WORLD, world);
		on->setTransform(ETS_VIEW, view);
		on->setTransform(ETS_PROJECTION, projection);
	};
	for (u32 i = 0; i < 4; ++i)
	{
		core::matrix4 view;
		view.setRotationDegrees(core::vector3df(i & 2 ? 30.f : -30.f, i & 1 ? 30.f : -30.f, 0));
		core::vector3df n = toViewer;
		view.rotateVect(n);
		const long want = 40 + (n.X > 0 ? 60 : 0) + (n.Y < 0 ? 120 : 0);
		const SMaterial m = material(EMT_SPHERE_MAP, quarters);
		expect("EMT_SPHERE_MAP, turned", [&](IVideoDriver* on) { turned(on, core::IdentityMatrix, view); drawing(m, whiteQuad)(on); }, one(want, want, want));
		// Seen from the side, a mirror shows the other side.
		core::matrix4 side;
		side.setTranslation(core::vector3df(i & 1 ? 10.f : -10.f, i & 2 ? 10.f : -10.f, 10.f));
		const long mirrored = 40 + (i & 1 ? 60 : 0) + (i & 2 ? 0 : 120);
		const SMaterial r = material(EMT_REFLECTION_2_LAYER, white, quarters);
		expect("EMT_REFLECTION_2_LAYER, from the side", [&](IVideoDriver* on) { turned(on, core::IdentityMatrix, side); drawing(r, whiteQuad)(on); }, one(mirrored, mirrored, mirrored));
	}
	{
		// The viewer far above and to the right: what is under a high place shifts to it.
		SMaterial m = material(EMT_PARALLAX_MAP_SOLID, quarters, up);
		m.MaterialTypeParam = .6f;
		core::matrix4 view;
		view.setTranslation(core::vector3df(-100, 0, 0));
		expect("a parallax map from the right", [&](IVideoDriver* on) { turned(on, core::IdentityMatrix, view); drawing(m, lowWall)(on); }, one(220, 220, 220));
		view.setTranslation(core::vector3df(0, -100, 0));
		expect("a parallax map from above", [&](IVideoDriver* on) { turned(on, core::IdentityMatrix, view); drawing(m, lowWall)(on); }, one(40, 40, 40));
	}

	// ---- fog: half way at a depth of 0.5
	{
		SMaterial m = material(EMT_SOLID, white);
		m.FogEnable = true;
		auto fog = [&](E_FOG_TYPE kind, f32 end, f32 density, bool pixel, bool range)
		{
			return [&m, colored, kind, end, density, pixel, range](IVideoDriver* on)
			{
				on->setFog(SColor(0, 0, 0, 255), kind, 0, end, density, pixel, range);
				on->setMaterial(m);
				on->drawMeshBuffer(colored);
			};
		};
		expect("linear fog", fog(EFT_FOG_LINEAR, 1, 0, false, false), one(100, 50, 152, 128));
		expect("linear fog per pixel", fog(EFT_FOG_LINEAR, 1, 0, true, false), one(100, 50, 152, 128));
		expect("exponential fog", fog(EFT_FOG_EXP, 1, 1, false, false), one(121, 61, 131, 128));
		expect("squared exponential fog", fog(EFT_FOG_EXP2, 1, 1, false, false), one(156, 78, 95, 128));
		expect("fog by the distance", fog(EFT_FOG_LINEAR, 3, 0, false, true), one(100, 50, 152, 128));
		m.FogEnable = false;
		expect("fog that the material does not want", fog(EFT_FOG_LINEAR, 1, 0, false, false), one(200, 100, 50, 128));
	}

	// ---- lights
	{
		SMaterial m = material(EMT_SOLID, white);
		m.Lighting = true;
		m.ColorMaterial = ECM_NONE;
		m.AmbientColor.set(255, 255, 255, 255);
		m.DiffuseColor.set(255, 255, 255, 255);
		m.SpecularColor.set(255, 255, 255, 255);
		m.EmissiveColor.set(0, 0, 0, 0);
		m.Shininess = 0;
		SLight sun;
		sun.Type = ELT_DIRECTIONAL;
		sun.Direction.set(0, 0, 1);
		sun.DiffuseColor.set(1, .4f, .6f, .8f);
		sun.Radius = .001f;		// a sun has none
		auto lit = [&](scene::IMeshBuffer* mesh, std::vector<SLight> lights, SColorf ambient = SColorf(0, 0, 0, 0))
		{
			return [&m, mesh, lights, ambient](IVideoDriver* on)
			{
				on->setAmbientLight(ambient);
				for (const SLight& light : lights)
					on->addDynamicLight(light);
				on->setMaterial(m);
				on->drawMeshBuffer(mesh);
			};
		};
		expect("lit without a light", lit(colored, {}), one(0, 0, 0, 255));
		expect("a directional light", lit(colored, { sun }), one(102, 153, 204, 255));
		expect("two of them", lit(colored, { sun, sun }), one(204, 255, 255));
		SLight behind = sun;
		behind.Direction.set(0, 0, -1);
		expect("a directional light from behind", lit(colored, { behind }), one(0, 0, 0));
		SLight point;
		point.Position.set(0, 0, -.5f);
		expect("a point light", lit(colored, { point }), one(147, 147, 147));
		point.Attenuation.set(0, 0, 1);
		expect("a point light that fades", lit(colored, { point }), one(49, 49, 49));
		point.Attenuation.set(1, 0, 0);
		point.Radius = 1.7f;
		expect("a point light out of reach", lit(colored, { point }), one(0, 0, 0));
		SLight spot;
		spot.Type = ELT_SPOT;
		spot.Position.set(0, 0, -.5f);
		spot.Direction.set(0, 0, 1);
		spot.InnerCone = 40;
		spot.OuterCone = 70;
		spot.Falloff = 1;
		expect("a spot light between its cones", lit(colored, { spot }), one(82, 82, 82));
		spot.InnerCone = 60;
		expect("a spot light inside", lit(colored, { spot }), one(147, 147, 147));
		spot.InnerCone = 10;
		spot.OuterCone = 50;
		expect("a spot light outside", lit(colored, { spot }), one(0, 0, 0));
		spot.OuterCone = 70;
		spot.InnerCone = 60;
		spot.Direction.set(0, 0, -1);
		expect("a spot light the other way", lit(colored, { spot }), one(0, 0, 0));

		expect("ambient light", lit(colored, {}, SColorf(.2f, .4f, .1f, 1)), one(51, 102, 26));
		SLight glow = behind;
		glow.AmbientColor.set(1, .1f, .2f, .3f);
		expect("the ambient color of a light", lit(colored, { glow }, SColorf(.2f, .2f, .2f, 1)), one(77, 102, 128));
		m.EmissiveColor.set(255, 10, 20, 30);
		expect("an emissive material, once for all lights", lit(colored, { behind, behind }), one(10, 20, 30));
		m.EmissiveColor.set(0, 0, 0, 0);

		m.ColorMaterial = ECM_DIFFUSE_AND_AMBIENT;
		m.DiffuseColor.set(255, 9, 9, 9);
		m.AmbientColor.set(255, 9, 9, 9);
		expect("the color of the vertex for the diffuse light", lit(colored, { sun }), one(80, 60, 40, 128));
		expect("and for the ambient light", lit(colored, {}, SColorf(.2f, .4f, .1f, 1)), one(40, 40, 5, 128));
		m.ColorMaterial = ECM_EMISSIVE;
		expect("the color of the vertex as the emissive one", lit(colored, {}), one(200, 100, 50, 255));
		m.ColorMaterial = ECM_NONE;
		m.AmbientColor.set(255, 0, 0, 0);
		m.DiffuseColor.set(255, 0, 0, 0);
		m.Shininess = 10;
		SLight shiny = sun;
		shiny.SpecularColor.set(1, 1, 1, 1);
		expect("a highlight", lit(colored, { shiny }), one(34, 34, 34));
		m.ColorMaterial = ECM_SPECULAR;
		expect("a highlight in the color of the vertex", lit(colored, { shiny }), one(26, 13, 7));
		m.Shininess = 0;
		expect("no highlight without shininess", lit(colored, { shiny }), one(0, 0, 0));

		// The world stretched, turned, mirrored; and seen from elsewhere: the light follows the surface.
		m.ColorMaterial = ECM_NONE;
		m.DiffuseColor.set(255, 255, 255, 255);
		for (u32 i = 0; i < 2; ++i)
		{
			core::matrix4 scale, turn, view;
			scale.setScale(core::vector3df(i ? -2.f : 2.f, 3, .5f));
			turn.setRotationDegrees(core::vector3df(20, 70, 40));
			turn.setTranslation(core::vector3df(5, 6, 7));
			const core::matrix4 world = turn * scale;
			view.buildCameraLookAtMatrixLH(core::vector3df(1, 2, -9), core::vector3df(5, 5, 5), core::vector3df(0, 1, 0));
			SLight from = sun;
			from.Direction.set(0, 0, 1);
			turn.rotateVect(from.Direction);
			auto draw = lit(colored, { from });
			expect(i ? "a mirrored object" : "an object that is turned and stretched", [&](IVideoDriver* on) { turned(on, world, view); draw(on); }, one(102, 153, 204));
			SMaterial map = material(EMT_NORMAL_MAP_SOLID, white, up);
			map.Lighting = true;
			map.ColorMaterial = ECM_NONE;
			map.Shininess = 0;
			auto drawMap = [&, map](IVideoDriver* on) { turned(on, world, view); on->addDynamicLight(from); on->setMaterial(map); on->drawMeshBuffer(wall); };
			expect(i ? "a mirrored normal map" : "a normal map that is turned and stretched", drawMap, one(102, 153, 204));
		}
		SMaterial map = material(EMT_NORMAL_MAP_SOLID, white, slanted);
		map.Lighting = true;
		map.ColorMaterial = ECM_NONE;
		map.Shininess = 0;
		SLight left = sun;
		left.Direction.set(-1, 0, 0);
		expect("a normal map with its normals along the tangent", [&](IVideoDriver* on) { on->addDynamicLight(left); on->setMaterial(map); on->drawMeshBuffer(wall); }, one(102, 153, 204));
		expect("and the light from where the surface faces", [&](IVideoDriver* on) { on->addDynamicLight(sun); on->setMaterial(map); on->drawMeshBuffer(wall); }, one(0, 0, 0));
	}

	// ---- clip planes
	{
		const std::vector<SWant> right = { { 8, 16, { 20, 20, 20, -1 } }, { 24, 16, { 200, 100, 50, -1 } } };
		auto clipped = [&](const SMaterial& m, scene::IMeshBuffer* mesh)
		{
			return [&m, mesh](IVideoDriver* on)
			{
				on->setClipPlane(1, core::plane3df(core::vector3df(0, 0, 0), core::vector3df(1, 0, 0)), true);
				on->setMaterial(m);
				on->drawMeshBuffer(mesh);
			};
		};
		const SMaterial solid = material(EMT_SOLID, white), map = material(EMT_NORMAL_MAP_SOLID, white, up);
		expect("a clip plane", clipped(solid, colored), right);
		expect("a clip plane and a normal map", clipped(map, wall), right);
	}

	// ---- 2D, which draws with the same shaders
	expect("draw2DRectangle()", [&](IVideoDriver* on) { on->draw2DRectangle(SColor(255, 200, 100, 50), core::rect<s32>(0, 0, 32, 32)); }, one(200, 100, 50));
	expect("draw2DRectangle(), blended", [&](IVideoDriver* on) { on->draw2DRectangle(color, core::rect<s32>(0, 0, 32, 32)); }, one(110, 60, 35));
	expect("draw2DImage()", [&](IVideoDriver* on) { on->draw2DImage(first, core::position2d<s32>(0, 0)); }, one(255, 128, 64));
	expect("draw2DImage() with a color", [&](IVideoDriver* on) { on->draw2DImage(first, core::position2d<s32>(0, 0), core::rect<s32>(0, 0, 32, 32), 0, SColor(255, 200, 100, 50), true); }, one(133, 39, 15));
	{
		// What the 3D materials leave behind
		SMaterial m = material(EMT_LIGHTMAP_M4, first, second);
		m.FogEnable = m.Lighting = true;
		m.getTextureMatrix(0).setTextureTranslate(.5f, .5f);
		expect("draw2DImage() after a lit and foggy one", [&](IVideoDriver* on)
		{
			on->setFog(SColor(0, 0, 0, 255), EFT_FOG_LINEAR, 0, .1f, 1, false, false);
			on->setMaterial(m);
			on->drawMeshBuffer(layered);
			on->draw2DImage(quarters, core::position2d<s32>(0, 0));
		}, { { 8, 8, { 40, 40, 40, -1 } }, { 24, 8, { 100, 100, 100, -1 } }, { 8, 24, { 160, 160, 160, -1 } }, { 24, 24, { 220, 220, 220, -1 } } });
	}

	// ---- what a draw costs
	{
		const SMaterial a = material(EMT_SOLID, white), b = material(EMT_LIGHTMAP, white, second);
		double best = 1e9;
		for (u32 round = 0; round < 4; ++round)
		{
			device->run();
			d->beginScene(true, true, grey(0));
			d->setRenderTarget(target, true, true, grey(0));
			const auto start = std::chrono::steady_clock::now();
			for (u32 i = 0; i < 1000; ++i)
			{
				d->setMaterial(i & 1 ? a : b);
				d->drawMeshBuffer(colored);
			}
			best = core::min_(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / 1000);
			d->setRenderTarget((ITexture*)0, false, false, grey(0));
			d->endScene();
		}
		printf("     %.2f us per setMaterial() and draw\n", best);
	}

	for (scene::IMeshBuffer* mesh : { (scene::IMeshBuffer*)colored, (scene::IMeshBuffer*)whiteQuad, (scene::IMeshBuffer*)layered, (scene::IMeshBuffer*)wall,
		(scene::IMeshBuffer*)lowWall, (scene::IMeshBuffer*)floats })
		mesh->drop();
	ctx->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
