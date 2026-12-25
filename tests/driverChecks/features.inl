// Pixel-stage UAVs, predication, timers, statistics and tiled resources, where they meet the order of
// commands: most of these run across a readback, which makes a driver submit in the middle of a scene.

static void uavChecks(video::IVideoDriver* d, s32 flatMat, s32 uavMat, s32 addMat)
{
	if (!d->queryFeature(video::EVDF_PIXEL_SHADER_UAV))
	{
		check(uavMat < 0 || !d->bindPixelShaderBuffer(1, 0), "no pixel-stage UAV without the feature");
		return;
	}
	const core::dimension2d<u32> size(32, 32);
	video::ITexture* target[2] = { d->addRenderTargetTexture(size, "uavRt0", video::ECF_A8R8G8B8), d->addRenderTargetTexture(size, "uavRt1", video::ECF_A8R8G8B8) };
	video::ITexture* image = d->addUAVTexture(size, "uavImage", video::ECF_A32B32G32R32F);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 100);
	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* buffers[2];
	for (Buffer*& buffer : buffers)
	{
		buffer = new Buffer();
		buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
		buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
		buffer->set_used(16);
		for (u32 i = 0; i < 16; ++i)
			buffer->SetElement(i, 0);
	}
	auto draw = [&](s32 mat) { d->setMaterial(flat(mat)); d->drawMeshBuffer(quad); };
	auto unset = [&] { d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0)); };
	const long pixels = 32 * 32;

	d->beginScene(true, true, video::SColor(0));
	check(d->bindPixelShaderBuffer(1, buffers[0]) && d->bindPixelShaderTexture(2, image), "bind pixel-stage UAVs");
	// Held by the binding, over a change of target, a readback, a dispatch and draws without them.
	d->setRenderTarget(target[0], true, true, video::SColor(0));
	draw(uavMat);
	d->setRenderTarget(target[1], true, true, video::SColor(0));
	draw(uavMat);
	check(close(texel(target[0]), 100), "a target read back with UAVs still bound", texel(target[0]), 100);
	draw(uavMat);
	gAmount = 3;
	d->setMaterial(flat(addMat));
	d->bindComputeBuffer(0, buffers[1], video::EHBT_COMPUTE);
	d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
	d->unbindComputeResources();
	draw(flatMat);
	draw(uavMat);
	d->unbindPixelShaderResources();
	unset();
	buffers[0]->downloadFromGPU();
	buffers[1]->downloadFromGPU();
	check((long)buffers[0]->getElement(2) == 4 * pixels, "UAVs stay bound over a target, a readback and a dispatch", buffers[0]->getElement(2), 4 * pixels);
	check(buffers[1]->getElement(5) == 3, "the dispatch among them", buffers[1]->getElement(5), 3);
	// Not bound any more: a draw with the material writes nowhere.
	d->setRenderTarget(target[0], true, true, video::SColor(0));
	draw(uavMat);
	unset();
	buffers[0]->downloadFromGPU();
	check((long)buffers[0]->getElement(2) == 4 * pixels, "and not after unbinding", buffers[0]->getElement(2), 4 * pixels);
	// Dropped by the application while bound.
	Buffer* last = buffers[1];
	d->bindPixelShaderBuffer(1, last);
	d->bindPixelShaderTexture(2, image);
	last->drop();
	d->removeTexture(image);
	d->setRenderTarget(target[0], true, true, video::SColor(0));
	draw(uavMat);
	check(close(texel(target[0]), 100), "a draw with UAVs the application dropped", texel(target[0]), 100);
	d->unbindPixelShaderResources();
	d->endScene();
	buffers[0]->drop();
	quad->drop();
}

// Overlapping quads of one draw, each blended over the ones before it by the shader itself.
static const char* kOrdered = VS_FLAT
	"RasterizerOrderedTexture2D<float> sum : register(u1);\n"
	"float4 psMain(VSOut i) : SV_Target { uint2 p = uint2(i.pos.xy); sum[p] = sum[p] * 0.5 + i.col.g; return i.col; }\n";
static void orderedViewChecks(video::IVideoDriver* d)
{
	if (!d->queryFeature(video::EVDF_RASTERIZER_ORDERED_VIEWS))
		return;
	const s32 mat = d->getGPUProgrammingServices()->addHighLevelShaderMaterial(kOrdered, "vsMain", video::EVST_VS_5_0, kOrdered, "psMain", video::EPST_PS_5_0,
		(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	const core::dimension2d<u32> size(256, 256);
	video::ITexture* target = d->addRenderTargetTexture(size, "orderedRt", video::ECF_A8R8G8B8);
	video::ITexture* sum = d->addUAVTexture(size, "ordered", video::ECF_R32F);
	check(mat >= 0 && sum, "a material with a rasterizer ordered view");
	if (mat < 0 || !sum)
		return;
	Mesh* mesh = new Mesh(d->getVertexDescriptor(0));
	f32 wanted = 0;
	const f32 x[4] = { -1, -1, 1, 1 }, y[4] = { -1, 1, 1, -1 };
	for (u32 q = 0; q < 64; ++q)
	{
		const u32 grey = (q * 37) % 256;
		for (u32 i = 0; i < 4; ++i)
		{
			const video::S3DVertex v(x[i], y[i], 0.5f, 0, 0, 1, video::SColor(255, grey, grey, grey), 0, 0);
			mesh->getVertexBuffer(0)->addVertex(&v);
		}
		const u16 idx[6] = { 0, 1, 2, 0, 2, 3 };
		for (u32 i = 0; i < 6; ++i)
			mesh->getIndexBuffer()->addIndex(q * 4 + idx[i]);
		wanted = wanted * 0.5f + grey / 255.f;
	}
	mesh->setDirty();
	d->beginScene(true, true, video::SColor(0));
	d->setRenderTarget(target, true, true, video::SColor(0));
	d->bindPixelShaderTexture(1, sum);
	d->setMaterial(flat(mat));
	d->drawMeshBuffer(mesh);
	d->unbindPixelShaderResources();
	d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
	d->endScene();
	long wrong = -1;
	if (const u8* p = static_cast<const u8*>(sum->lock(video::ETLM_READ_ONLY)))
	{
		wrong = 0;
		for (u32 row = 0; row < size.Height; ++row)
			for (u32 col = 0; col < size.Width; ++col)
				wrong += fabsf(reinterpret_cast<const f32*>(p + row * sum->getPitch())[col] - wanted) > 0.01f;
		sum->unlock();
	}
	check(!wrong, "64 layers of one draw blended in order through it", wrong, 0);
	d->disableFeature(video::EVDF_PIXEL_SHADER_UAV);
	check(!d->queryFeature(video::EVDF_RASTERIZER_ORDERED_VIEWS), "no ordered views without pixel-stage UAVs");
	d->disableFeature(video::EVDF_PIXEL_SHADER_UAV, false);
	mesh->drop();
}

static void predicationChecks(IrrlichtDevice* device, video::IVideoDriver* d, s32 flatMat, s32 addMat)
{
	if (!d->queryFeature(video::EVDF_PREDICATION))
		return;
	const core::dimension2d<u32> size(32, 32);
	video::ITexture* target = d->addRenderTargetTexture(size, "predicated", video::ECF_A8R8G8B8);
	video::ITexture* other = d->addRenderTargetTexture(size, "beside", video::ECF_A8R8G8B8);
	std::shared_ptr<scene::IMeshSceneNode> nodes[3];
	for (u32 i = 0; i < 3; ++i) // seen, outside of the view, never asked for
	{
		nodes[i] = device->getSceneManager()->addCubeSceneNode(0.5f);
		nodes[i]->setPosition(core::vector3df(i == 1 ? 10.f : 0.f, 0, 0.5f));
		nodes[i]->updateAbsolutePosition();
		d->addOcclusionQuery(nodes[i], nodes[i]->getMesh());
	}
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 100);
	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* data = new Buffer();
	data->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	data->setHardwareMappingHint(scene::EHM_DYNAMIC);
	data->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		data->SetElement(i, 0);
	auto draw = [&] { d->setMaterial(flat(flatMat)); d->drawMeshBuffer(quad); };
	auto unset = [&] { d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0)); };
	long hidden = -1, split = -1, cleared = -1, copied = -1, seen = -1, never = -1, after = -1;
	for (u32 frame = 0; frame < 4; ++frame) // the result of a query may come frames later
	{
		device->run();
		d->beginScene(true, true, video::SColor(0));
		d->setTransform(video::ETS_VIEW, core::IdentityMatrix);
		d->setTransform(video::ETS_PROJECTION, core::IdentityMatrix);
		d->runOcclusionQuery(nodes[0], false);
		d->runOcclusionQuery(nodes[1], false);
		d->setTransform(video::ETS_WORLD, core::IdentityMatrix);

		d->setRenderTarget(target, true, true, video::SColor(255, 20, 20, 20));
		d->beginPredicatedDraws(nodes[1]);
		draw();
		hidden = texel(target); // in the middle of the predicated draws
		draw();
		split = texel(target);
		// Draws alone are skipped.
		d->setRenderTarget(other, true, true, video::SColor(255, 60, 60, 60));
		unset();
		cleared = texel(other);
		d->copyTexture(target, other);
		copied = texel(target);
		gAmount = 1;
		d->setMaterial(flat(addMat));
		d->bindComputeBuffer(0, data, video::EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
		d->endPredicatedDraws();
		d->setRenderTarget(target, true, true, video::SColor(0));
		draw();
		after = texel(target);
		d->setRenderTarget(target, true, true, video::SColor(0));
		d->beginPredicatedDraws(nodes[0]);
		draw();
		d->endPredicatedDraws();
		seen = texel(target);
		d->setRenderTarget(target, true, true, video::SColor(0));
		d->beginPredicatedDraws(nodes[2]);
		draw();
		d->endPredicatedDraws();
		unset();
		never = texel(target);
		d->endScene();
	}
	data->downloadFromGPU();
	check(close(hidden, 20), "a predicated draw of something hidden is skipped", hidden, 20);
	check(close(split, 20), "and the next one after a readback", split, 20);
	check(close(cleared, 60), "a clear between predicated draws is not", cleared, 60);
	check(close(copied, 60), "nor a copy", copied, 60);
	check(data->getElement(4) == 4, "nor a dispatch", data->getElement(4), 4);
	check(close(after, 100), "the predication ends", after, 100);
	check(close(seen, 100), "a predicated draw of something seen", seen, 100);
	check(close(never, 100), "and of something without a query result", never, 100);
	for (std::shared_ptr<scene::IMeshSceneNode>& node : nodes)
	{
		d->removeOcclusionQuery(node);
		node->remove();
	}
	quad->drop();
	data->drop();
}

static void timerChecks(IrrlichtDevice* device, video::IVideoDriver* d, s32 flatMat, s32 addMat)
{
	if (!d->queryFeature(video::EVDF_TIMER_QUERY))
		return;
	video::ITexture* target = d->addRenderTargetTexture(core::dimension2d<u32>(256, 256), "timed", video::ECF_A8R8G8B8);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 100);
	typedef scene::ComputeBuffer<u32> Buffer;
	Buffer* data = new Buffer();
	data->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	data->setHardwareMappingHint(scene::EHM_DYNAMIC);
	data->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		data->SetElement(i, 0);
	u64 outer = 0, inner = 0, refused = 0, unused = 0;
	video::IVideoDriver::SPipelineStatistics stats;
	bool counted = false, nested = false;
	check(!d->getTimerResult(5, unused), "no result of a timer nobody started");
	for (u32 frame = 0; frame < 12; ++frame)
	{
		device->run();
		d->beginScene(true, true, video::SColor(0));
		d->setRenderTarget(target, true, true, video::SColor(0));
		d->beginTimer(3);
		for (u32 i = 0; i < 10; ++i)
		{
			if (i == 4)
				d->beginTimer(7);
			d->setMaterial(flat(flatMat));
			d->drawMeshBuffer(quad);
			if (i == 5)
				texel(target); // splits both timers and the statistics
			if (i == 6)
				d->endTimer(7);
		}
		d->endTimer(3);
		d->beginTimer(3); // the second time in a frame
		d->endTimer(3);
		d->beginTimer(video::IVideoDriver::EMCS_MAX_TIMER_QUERIES);
		d->endTimer(video::IVideoDriver::EMCS_MAX_TIMER_QUERIES);
		for (u32 i = 0; i < 3; ++i)
		{
			gAmount = 1;
			d->setMaterial(flat(addMat));
			d->bindComputeBuffer(0, data, video::EHBT_COMPUTE);
			d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
			d->unbindComputeResources();
		}
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		counted = d->getPipelineStatistics(stats) || counted;
		d->endScene();
		if (d->getTimerResult(3, outer) && d->getTimerResult(7, inner))
			nested = nested || (inner > 0 && outer >= inner);
	}
	check(nested, "a timer inside another one, across a readback", (long)inner, (long)outer);
	check(!d->getTimerResult(video::IVideoDriver::EMCS_MAX_TIMER_QUERIES, refused), "a timer id past the last one is refused");
	check(counted, "pipeline statistics arrive");
	check(stats.VerticesIn >= 60 && stats.VerticesIn < 120, "vertices of a frame in two parts", (long)stats.VerticesIn, 60);
	check(stats.PixelShaderInvocations >= 10 * 256 * 256, "its pixels", (long)stats.PixelShaderInvocations, 10 * 256 * 256);
	check(stats.ComputeShaderInvocations == 3 * 16, "its dispatches", (long)stats.ComputeShaderInvocations, 3 * 16);
	quad->drop();
	data->drop();
}

//! Green of texel (x, y) of a subresource.
static long texelAt(video::ITexture* t, u32 x, u32 y, u32 subresource = 0)
{
	const u8* p = static_cast<const u8*>(t->lock(video::ETLM_READ_ONLY, subresource));
	const long g = p ? p[t->getPitch() * y + x * 4 + 1] : -1;
	if (p)
		t->unlock();
	return g;
}

static void tiledChecks(IrrlichtDevice* device, video::IVideoDriver* d, s32 texMat)
{
	video::ITexture* target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "tileRt", video::ECF_A8R8G8B8);
	video::STileShape shape;
	check(!d->getTileShape(target, shape), "a render target has no tiles");
	if (!d->queryFeature(video::EVDF_TILED_RESOURCES))
	{
		check(!d->createTilePool(4) && !d->addTiledTexture(core::dimension2d<u32>(256, 256), "tiles", video::ECF_A8R8G8B8), "no tiled resources without the feature");
		return;
	}
	check(!d->createTilePool(0), "no empty pool");
	check(!d->addTiledTexture(core::dimension2d<u32>(256, 256), "tileDepth", video::ECF_D32), "no tiled depth texture");

	// Tiles of a 32 bit format are 128 x 128 texels.
	auto tile = [](u32 x, u32 y, u32 mip = 0, u32 slice = 0) { video::STileRegion r; r.X = x; r.Y = y; r.MipLevel = mip; r.ArraySlice = slice; return r; };
	auto upload = [&](video::IVideoDriver* on, video::ITexture* t, const video::STileRegion& region, u32 grey)
	{
		std::vector<u8> data(region.getTileCount() * 65536);
		for (size_t i = 0; i < data.size(); ++i)
			data[i] = (u8)(grey + i / 65536 * 10); // ten more per tile
		return on->updateTiles(t, region, data.data());
	};
	video::ITilePool* pool = d->createTilePool(8);
	video::ITexture* big = d->addTiledTexture(core::dimension2d<u32>(512, 512), "tiled", video::ECF_A8R8G8B8);
	video::ITexture* odd = d->addTiledTexture(core::dimension2d<u32>(200, 300), "tiledOdd", video::ECF_A8R8G8B8, 1);
	check(pool && big && odd, "a pool and two tiled textures");
	if (!pool || !big || !odd)
		return;
	check(d->getTileShape(big, shape) && shape.TilesWide == 4 && shape.TilesHigh == 4 && shape.TexelsWide == 128, "tiles across", shape.TilesWide, 4);
	long tiles = shape.MipTailTiles;
	for (u32 mip = 0; mip < shape.MipTailStart; ++mip)
		tiles += core::max_(1u, 4u >> mip) * core::max_(1u, 4u >> mip);
	check((long)shape.TotalTiles == tiles, "tiles of the whole chain", shape.TotalTiles, tiles);

	// ---- refused, and nothing changes
	const u32 pool0 = 0, pool1 = 1, pool6 = 6, pool7 = 7;
	video::STileRegion bad = tile(3, 0);
	bad.Width = 2;
	check(!d->updateTileMappings(big, &bad, 1, pool, &pool0), "a region past the edge is refused");
	video::STileRegion row = tile(0, 0);
	row.Width = 3;
	check(!d->updateTileMappings(big, &row, 1, pool, &pool6), "a run past the end of the pool is refused");
	check(!d->updateTileMappings(target, &row, 1, pool, &pool0), "a texture without tiles is refused");

	// ---- a run of tiles, and the texels of each
	check(d->updateTileMappings(big, &row, 1, pool, &pool0) && upload(d, big, row, 50), "three tiles at once");
	check(close(texelAt(big, 5, 5), 50) && close(texelAt(big, 133, 120), 60) && close(texelAt(big, 383, 0), 70), "each has its own texels", texelAt(big, 133, 120), 60);
	video::STileRegion corner[2] = { tile(1, 2), tile(0, 1) };
	const u32 cornerPool[2] = { 3, 4 };
	check(d->updateTileMappings(odd, corner, 2, pool, cornerPool) && upload(d, odd, corner[0], 90) && upload(d, odd, corner[1], 110), "tiles cut by the edge of the texture");
	check(close(texelAt(odd, 199, 299), 90), "the last texel", texelAt(odd, 199, 299), 90);
	check(close(texelAt(odd, 3, 255), 110), "and a tile beside it", texelAt(odd, 3, 255), 110);

	// ---- the packed mips
	if (shape.MipTailTiles)
	{
		video::STileRegion tail = tile(0, 0, shape.MipTailStart);
		tail.Width = shape.MipTailTiles;
		check(d->updateTileMappings(big, &tail, 1, pool, &pool7), "the mip tail");
		check(!upload(d, big, tail, 10), "updateTiles refuses packed mips");
		for (u32 mip = shape.MipTailStart; mip < shape.MipTailStart + 2; ++mip)
			if (u8* p = static_cast<u8*>(big->lock(video::ETLM_WRITE_ONLY, mip)))
			{
				memset(p, 30 + mip, big->getPitch() * (512 >> mip));
				big->unlock();
			}
		check(close(texelAt(big, 2, 2, shape.MipTailStart + 1), 31 + shape.MipTailStart), "a packed mip through lock()", texelAt(big, 2, 2, shape.MipTailStart + 1), 31 + shape.MipTailStart);
	}

	// ---- between the draws of a scene
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 255);
	for (u32 i = 0; i < 4; ++i) // tile (0, 0) all over the target
		static_cast<video::S3DVertex*>(quad->getVertexBuffer(0)->getVertices())[i].TCoords.set(0.05f, 0.05f);
	quad->setDirty();
	auto draw = [&](video::IVideoDriver* on, video::ITexture* t)
	{
		on->setRenderTarget(target, true, true, video::SColor(0));
		video::SMaterial m = flat(texMat);
		m.setTexture(0, t);
		on->setMaterial(m);
		on->drawMeshBuffer(quad);
	};
	video::ITexture* seen[4];
	for (video::ITexture*& s : seen)
		s = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "tileSeen", video::ECF_A8R8G8B8);
	const video::STileRegion first = tile(0, 0);
	const u32 pool5 = 5;
	d->beginScene(true, true, video::SColor(0));
	draw(d, big);
	d->copyTexture(seen[0], target);
	check(upload(d, big, first, 120), "updateTiles in a scene");
	draw(d, big);
	d->copyTexture(seen[1], target);
	d->updateTileMappings(big, &first, 1, pool, &pool5);
	upload(d, big, first, 150);
	draw(d, big);
	d->copyTexture(seen[2], target);
	d->updateTileMappings(big, &first, 1, pool, &pool0);
	draw(d, big);
	d->copyTexture(seen[3], target);
	d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
	const long wanted[4] = { 50, 120, 150, 120 };
	const char* what[4] = { "a draw before an update of its tile", "after it", "after another mapping", "and back at the first one" };
	for (u32 i = 0; i < 4; ++i)
		check(close(texel(seen[i]), wanted[i]), what[i], texel(seen[i]), wanted[i]);
	d->endScene();

	// ---- one tile of the pool in two textures
	video::ITexture* twin = d->addTiledTexture(core::dimension2d<u32>(512, 512), "tiledTwin", video::ECF_A8R8G8B8);
	check(twin && d->updateTileMappings(twin, &first, 1, pool, &pool1) && close(texelAt(twin, 5, 5), 60), "a tile of the pool shared by two textures", twin ? texelAt(twin, 5, 5) : -1, 60);

	// ---- a render target and an array
	if (video::ITexture* drawn = d->addTiledTexture(core::dimension2d<u32>(128, 128), "tiledRt", video::ECF_A8R8G8B8, 1, 1, true))
	{
		video::ITilePool* own = d->createTilePool(1);
		check(d->updateTileMappings(drawn, &first, 1, own, &pool0), "tiles of a render target");
		own->drop(); // the texture holds it
		d->beginScene(true, true, video::SColor(0));
		d->setRenderTarget(drawn, true, true, video::SColor(255, 80, 80, 80));
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		check(close(texelAt(drawn, 100, 100), 80), "a clear of it", texelAt(drawn, 100, 100), 80);
		d->endScene();
	}
	else
		printf("INFO: no tiled render target on this device\n");
	if (video::ITexture* layers = d->addTiledTexture(core::dimension2d<u32>(256, 256), "tiledArray", video::ECF_A8R8G8B8, 1, 3))
	{
		const video::STileRegion last = tile(1, 1, 0, 2);
		check(d->updateTileMappings(layers, &last, 1, pool, &pool6) && upload(d, layers, last, 95) && close(texelAt(layers, 200, 200, 2), 95),
			"a tile of the last slice", texelAt(layers, 200, 200, 2), 95);
		check(!d->updateTileMappings(layers, &(bad = tile(0, 0, 0, 3)), 1, pool, &pool6), "no slice past it");
		d->removeTexture(layers);
	}
	else
		printf("INFO: no tiled texture array on this device\n");

	// ---- the size of the pool
	check(!pool->resize(4) && pool->getTileCount() == 8, "no shrinking under a mapped tile", pool->getTileCount(), 8);
	const u32 pool11 = 11, pool7Run = 7;
	video::STileRegion pair = tile(2, 2);
	pair.Width = 2;
	check(pool->resize(12) && d->updateTileMappings(big, &(bad = tile(3, 3)), 1, pool, &pool11) && upload(d, big, bad, 170) && close(texelAt(big, 500, 500), 170), "a tile of the grown part", texelAt(big, 500, 500), 170);
	if (shape.MipTailTiles)
	{
		video::STileRegion tail = tile(0, 0, shape.MipTailStart);
		tail.Width = shape.MipTailTiles;
		d->updateTileMappings(big, &tail, 1, 0, 0);
	}
	check(d->updateTileMappings(big, &pair, 1, pool, &pool7Run) && upload(d, big, pair, 180) && close(texelAt(big, 300, 300), 180) && close(texelAt(big, 400, 300), 190),
		"a run across the old end", texelAt(big, 400, 300), 190);
	check(close(texelAt(big, 133, 5), 60), "the others keep their texels", texelAt(big, 133, 5), 60);
	d->updateTileMappings(big, &bad, 1, 0, 0);
	check(pool->resize(9) && pool->getTileCount() == 9, "shrinking once it is unmapped", pool->getTileCount(), 9);
	check(!pool->resize(0), "not to nothing");

	// ---- deferred contexts
	if (video::IVideoDriver* ctx = d->createDeferredContext())
	{
		video::IDeferredContext* control = ctx->getDeferredContextControl();
		control->beginRecording();
		check(ctx->updateTileMappings(big, &first, 1, pool, &pool5) && upload(ctx, big, first, 140), "tiles changed through a deferred context");
		draw(ctx, big);
		d->beginScene(true, true, video::SColor(0));
		d->executeDeferredContext(control);
		check(close(texel(target), 140), "and drawn by it", texel(target), 140);
		d->endScene();
		control->waitForCompletion();
		ctx->drop();
	}

	// ---- what a removed texture gives back
	d->removeTexture(big);
	d->removeTexture(twin);
	d->removeTexture(odd);
	device->run();
	check(pool->resize(1), "a pool shrinks once its textures are gone");
	pool->drop();
	quad->drop();
}

static void featureChecks(IrrlichtDevice* device, s32 flatMat, s32 texMat, s32 addMat, s32 uavMat)
{
	video::IVideoDriver* d = device->getVideoDriver();
	uavChecks(d, flatMat, uavMat, addMat);
	orderedViewChecks(d);
	predicationChecks(device, d, flatMat, addMat);
	timerChecks(device, d, flatMat, addMat);
	tiledChecks(device, d, texMat);
}

// A pool and a tiled texture dropped after their driver, in either order.
static void tiledLifetimeChecks(video::E_DRIVER_TYPE type)
{
	for (u32 order = 0; order < 2; ++order)
	{
		SIrrlichtCreationParameters params;
		params.DriverType = type;
		params.WindowSize = core::dimension2d<u32>(64, 64);
		IrrlichtDevice* device = createDeviceEx(params);
		video::IVideoDriver* d = device ? device->getVideoDriver() : 0;
		if (!d || !d->queryFeature(video::EVDF_TILED_RESOURCES))
		{
			if (device)
				device->drop();
			return;
		}
		video::ITilePool* pool = d->createTilePool(4);
		video::ITexture* texture = d->addTiledTexture(core::dimension2d<u32>(256, 256), "kept", video::ECF_A8R8G8B8);
		const video::STileRegion region;
		const u32 poolTile = 2;
		check(pool && texture && d->updateTileMappings(texture, &region, 1, pool, &poolTile), "a tile to outlive its driver");
		texture->grab();
		device->drop();
		if (order)
			pool->drop();
		texture->drop();
		if (!order)
		{
			check(pool->getTileCount() == 4, "a pool past the end of its driver", pool->getTileCount(), 4);
			pool->drop();
		}
	}
}
