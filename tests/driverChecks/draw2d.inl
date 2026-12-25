// 2D batches, the 2D primitive list, and occlusion queries beyond one block.
static long pixelAt(video::ITexture* t, u32 x, u32 y)
{
	const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY));
	if (!p)
		return -1;
	const long g = p[t->getPitch() * y + x * 4 + 1];
	t->unlock();
	return g;
}
template <class V> static V corner(f32 x, f32 y, u32 g, u32 a = 255) { V v; v.Pos.set(x, y, 0); v.Normal.set(0, 0, 0); v.Color = video::SColor(a, g, g, g); v.TCoords.set(0, 0); return v; }

static void draw2dChecks(IrrlichtDevice* device, video::IVideoDriver* d)
{
	const bool d3d11 = d->getDriverType() == video::EDT_DIRECT3D11;
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	video::ITexture* out = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "draw2dOut", video::ECF_A8R8G8B8);
	video::ITexture* sheet = d->addTexture(core::dimension2d<u32>(16, 8), "sheet", video::ECF_A8R8G8B8);
	if (u8* p = static_cast<u8*>(sheet->lock(video::ETLM_WRITE_ONLY)))
	{
		for (u32 y = 0; y < 8; ++y)
			for (u32 x = 0; x < 16; ++x)
				memset(p + y * sheet->getPitch() + x * 4, x < 8 ? 100 : 200, 4);
		sheet->unlock();
	}
	auto frame = [&](const std::function<void()>& body)
	{
		device->run();
		d->beginScene(true, true, grey(0));
		d->setRenderTarget(out, true, true, grey(0));
		body();
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->endScene();
	};

	core::array<core::rect<s32> > rects;
	rects.push_back(core::rect<s32>(0, 0, 4, 8));
	rects.push_back(core::rect<s32>(8, 0, 16, 8));
	core::array<s32> indices;
	indices.push_back(0); indices.push_back(1); indices.push_back(7); indices.push_back(0);
	u32 batch = 0;
	frame([&] { d->draw2DImageBatch(sheet, core::position2d<s32>(2, 4), rects, indices, 2); batch = d->getPrimitiveCountDrawn(); });
	check(pixelAt(out, 3, 5) == 100 && pixelAt(out, 7, 5) == 0 && pixelAt(out, 9, 5) == 200 && pixelAt(out, 15, 5) == 200 && pixelAt(out, 19, 11) == 100
		&& pixelAt(out, 23, 5) == 0, "image batch with kerning", pixelAt(out, 9, 5), 200);
	core::array<core::position2d<s32> > positions;
	positions.push_back(core::position2d<s32>(20, 20));
	positions.push_back(core::position2d<s32>(2, 20));
	const core::rect<s32> clip(0, 22, 22, 26);
	frame([&] { d->draw2DImageBatch(sheet, positions, rects, &clip); });
	check(pixelAt(out, 21, 23) == 100 && pixelAt(out, 23, 23) == 0 && pixelAt(out, 5, 23) == 200 && pixelAt(out, 5, 21) == 0 && pixelAt(out, 5, 27) == 0,
		"clipped image batch", pixelAt(out, 5, 23), 200);

	if (!d3d11) // draws with whatever state the last 2D or 3D call left there
	{
		const u16 fan[5] = { 0, 1, 2, 3, 4 };
		const u32 fan32[5] = { 0, 1, 2, 3, 4 };
		#define FAN(V, g) { corner<V>(4, 4, g), corner<V>(20, 4, g), corner<V>(28, 16, g), corner<V>(20, 28, g), corner<V>(4, 28, g) }
		const video::S3DVertex a[5] = FAN(video::S3DVertex, 40);
		const video::S3DVertex2TCoords b[5] = FAN(video::S3DVertex2TCoords, 80);
		const video::S3DVertexTangents t[5] = FAN(video::S3DVertexTangents, 120);
		const video::S3DVertexScolorf c[5] = FAN(video::S3DVertexScolorf, 160);
		const void* data[4] = { a, b, t, c };
		const video::E_VERTEX_TYPE types[4] = { video::EVT_STANDARD, video::EVT_2TCOORDS, video::EVT_TANGENTS, video::EVT_STANDARD_COLORF };
		video::SMaterial plain;
		for (u32 i = 0; i < 4; ++i)
		{
			const long want = 40 * (i + 1);
			u32 drawn = 0;
			frame([&] { d->setMaterial(plain); drawn = d->getPrimitiveCountDrawn();
				d->draw2DVertexPrimitiveList(data[i], 5, i & 1 ? (const void*)fan32 : fan, 3, types[i], scene::EPT_TRIANGLE_FAN, i & 1 ? video::EIT_32BIT : video::EIT_16BIT);
				drawn = d->getPrimitiveCountDrawn(); });
			const long top = pixelAt(out, 18, 6), low = pixelAt(out, 6, 25), side = pixelAt(out, 25, 16);
			check(close(top, want) && close(low, want) && close(side, want) && pixelAt(out, 28, 5) == 0, "2D triangle fan, every vertex type", top, want);
		}
		const video::S3DVertex box[4] = { corner<video::S3DVertex>(4.5f, 4.5f, 90), corner<video::S3DVertex>(20.5f, 4.5f, 90), corner<video::S3DVertex>(20.5f, 20.5f, 90), corner<video::S3DVertex>(4.5f, 20.5f, 90) };
		frame([&] { d->setMaterial(plain); d->draw2DVertexPrimitiveList(box, 4, fan, 4, video::EVT_STANDARD, scene::EPT_LINE_LOOP, video::EIT_16BIT); });
		check(close(pixelAt(out, 12, 4), 90) && close(pixelAt(out, 20, 12), 90) && close(pixelAt(out, 4, 12), 90) && pixelAt(out, 12, 12) == 0, "2D line loop is closed", pixelAt(out, 4, 12), 90);
		frame([&] { d->setMaterial(plain); d->draw2DVertexPrimitiveList(box, 4, 0, 4, video::EVT_STANDARD, scene::EPT_POINTS, video::EIT_16BIT); });
		check(close(pixelAt(out, 4, 4), 90) && close(pixelAt(out, 20, 20), 90) && pixelAt(out, 5, 4) == 0 && pixelAt(out, 4, 5) == 0 && pixelAt(out, 3, 4) == 0, "2D points cover one pixel", pixelAt(out, 4, 4), 90);
		const video::S3DVertex see[4] = { corner<video::S3DVertex>(0, 0, 200, 128), corner<video::S3DVertex>(32, 0, 200, 128), corner<video::S3DVertex>(0, 32, 200, 128), corner<video::S3DVertex>(32, 32, 200, 128) };
		video::SMaterial blend;
		blend.MaterialType = video::EMT_TRANSPARENT_VERTEX_ALPHA;
		frame([&] { d->setMaterial(blend); d->draw2DVertexPrimitiveList(see, 4, 0, 2, video::EVT_STANDARD, scene::EPT_TRIANGLE_STRIP, video::EIT_16BIT); });
		check(close(pixelAt(out, 5, 5), 100), "2D primitive list blends with a transparent material", pixelAt(out, 5, 5), 100);
		const u16 wild[3] = { 0, 1, 900 };
		frame([&] { d->setMaterial(plain); d->draw2DVertexPrimitiveList(see, 4, wild, 1, video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_16BIT); });
		check(pixelAt(out, 5, 5) == 0, "2D index out of range draws nothing", pixelAt(out, 5, 5), 0);
	}

	// ---- more queries than one block holds, over a mesh whose vertices are not S3DVertex
	{
		const u32 count = 600;
		scene::SMesh* mesh = new scene::SMesh();
		typedef scene::CMeshBuffer<video::S3DVertexTangents> TMesh;
		TMesh* wide = new TMesh(d->getVertexDescriptor(2), video::EIT_16BIT);
		const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
		for (u32 i = 0; i < 4; ++i)
		{
			video::S3DVertexTangents v = corner<video::S3DVertexTangents>(x[i], y[i], 90);
			v.Pos.Z = 0.5f;
			wide->getVertexBuffer(0)->addVertex(&v);
		}
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			wide->getIndexBuffer()->addIndex(idx[i]);
		wide->getMaterial() = flat(video::EMT_SOLID);
		wide->getMaterial().BackfaceCulling = false;
		mesh->addMeshBuffer(wide);
		wide->drop();
		std::vector<std::shared_ptr<scene::ISceneNode>> nodes;
		for (u32 i = 0; i < count; ++i)
		{
			nodes.push_back(device->getSceneManager()->addEmptySceneNode());
			nodes[i]->setScale(core::vector3df(i % 2 ? .5f : 1.f, 1.f, 1.f));
			nodes[i]->updateAbsolutePosition();
			d->addOcclusionQuery(nodes[i], mesh);
		}
		check(d->getOcclusionQueryResult(nodes[0]) == ~0u, "no occlusion result before the first run", d->getOcclusionQueryResult(nodes[0]), -1);
		const bool flagged = (nodes[count - 1]->getAutomaticCulling() & scene::EAC_OCC_QUERY) != 0;
		for (u32 pass = 0; pass < 2; ++pass)
		{
			frame([&] { d->setTransform(video::ETS_VIEW, core::IdentityMatrix); d->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
				if (pass) d->setViewPort(core::rect<s32>(0, 0, 32, 16));
				d->runAllOcclusionQueries(false); });
			d->updateAllOcclusionQueries(true);
			u32 bad = 0; long first = -1;
			for (u32 i = 0; i < count; ++i)
			{
				const u32 want = (i % 2 ? 512 : 1024) >> pass, got = d->getOcclusionQueryResult(nodes[i]);
				if (got != want && !bad++)
					first = got;
			}
			check(!bad, "600 occlusion queries", bad ? first : 0, 0);
		}
		long shown = 0;
		frame([&] { d->setTransform(video::ETS_VIEW, core::IdentityMatrix); d->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
			d->runOcclusionQuery(nodes[0], true); });
		shown = texel(out);
		check(close(shown, 90), "visible occlusion query uses the buffer's material", shown, 90);
		check(flagged, "occlusion query flags its node", flagged, 1);
		d->removeAllOcclusionQueries();
		check(d->getOcclusionQueryResult(nodes[0]) == ~0u && !(nodes[0]->getAutomaticCulling() & scene::EAC_OCC_QUERY), "occlusion queries removed", 0, 0);
		for (auto& node : nodes)
			node->remove();
		mesh->drop();
	}
	// 2D drawing alone, on targets of different sizes: positions are pixels of the target at hand.
	video::ITexture* half = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "half2d", video::ECF_A8R8G8B8);
	video::ITexture* big = d->addRenderTargetTexture(core::dimension2d<u32>(128, 128), "big2d", video::ECF_A8R8G8B8);
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	for (u32 i = 0; i < 4; ++i)
	{
		d->setRenderTarget(i % 2 ? big : half, true, true, video::SColor(255, 0, 0, 0));
		d->draw2DRectangle(video::SColor(255, 80, 80, 80), core::rect<s32>(4, 4, 7, 7));
	}
	d->setRenderTarget((video::ITexture*)0, false, false);
	d->endScene();
	auto covered = [](video::ITexture* t)
	{
		const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY));
		long n = 0;
		for (u32 y = 0; p && y < t->getSize().Height; ++y)
			for (u32 x = 0; x < t->getSize().Width; ++x)
				n += p[t->getPitch() * y + x * 4 + 1] > 40;
		t->unlock();
		return n;
	};
	check(covered(half) == 9 && texel(half) > 70, "a 3x3 rectangle on a 32 pixel target", covered(half), 9);
	check(covered(big) == 9 && texel(big) > 70, "and on a 128 pixel one", covered(big), 9);
	d->removeTexture(half);
	d->removeTexture(big);
}
