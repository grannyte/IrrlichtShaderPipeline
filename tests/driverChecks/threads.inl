// One scene that several threads take turns in, and threads that load meanwhile. A job runs on a
// thread of its own and is waited for, so there is never more than one caller of the driver but the loader.
static void threadChecks(video::E_DRIVER_TYPE type)
{
	using namespace video;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(256, 256);
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "threads: device");
	if (!device)
		return;
	IVideoDriver* d = device->getVideoDriver();
	if (type == EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	auto graphics = [&](const char* source)
	{
		return gpu->addHighLevelShaderMaterial(source, "vsMain", EVST_VS_4_0, source, "psMain", EPST_PS_4_0,
			0, "main", EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, EMT_SOLID, 0, 0, EGSL_DEFAULT);
	};
	SAmount* amount = new SAmount();
	const s32 flatMat = graphics(kFlat), texMat = graphics(kTextured);
	const s32 sampleMat = gpu->addComputeShader(kSample, "main", ECST_CS_5_0, amount);
	const s32 fillMat = gpu->addComputeShader(kFillTexture, "main", ECST_CS_5_0, amount);
	amount->drop();
	check(flatMat >= 0 && texMat >= 0 && sampleMat >= 0 && fillMat >= 0, "threads: materials");

	const core::dimension2d<u32> size(32, 32);
	auto grey = [](u32 g) { return SColor(255, g, g, g); };
	ITexture* a = d->addRenderTargetTexture(size, "threadA", ECF_A8R8G8B8);
	ITexture* b = d->addRenderTargetTexture(size, "threadB", ECF_A8R8G8B8);
	ITexture* c = d->addRenderTargetTexture(size, "threadC", ECF_A8R8G8B8);
	d->setTextureCreationFlag(ETCF_CREATE_MIP_MAPS, false);
	ITexture* cube = d->addRenderTargetTexture(size, "threadCube", ECF_A8R8G8B8, 1, 0, 6, ETT_CUBE, 0); // 0: every mip
	ITexture* loaded = d->addTexture(size, "threadLoaded", ECF_A8R8G8B8);
	ITexture* image = d->addUAVTexture(size, "threadImage", ECF_A32B32G32R32F);
	check(a && b && c && cube && loaded && image, "threads: textures");
	U32Buffer* samples = new U32Buffer();
	samples->setBufferFlags(EHBF_COMPUTE_STRUCTURED);
	samples->setHardwareMappingHint(scene::EHM_DYNAMIC);
	samples->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		samples->SetElement(i, 0);
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);

	auto here = [](const std::function<void()>& work) { work(); };
	auto job = [](const std::function<void()>& work) { std::thread(work).join(); };
	auto target = [&](ITexture* t, u32 g) { d->setRenderTarget(t, true, true, grey(g)); };
	auto back = [&] { d->setRenderTarget((ITexture*)0, false, false, grey(0)); };
	auto draw = [&](s32 material, ITexture* texture)
	{
		SMaterial m = flat(material);
		m.setTexture(0, texture);
		d->setMaterial(m);
		d->drawMeshBuffer(quad);
	};
	auto sample = [&](ITexture* texture, u32 slot)
	{
		gAmount = slot;
		d->setMaterial(flat(sampleMat));
		d->bindComputeTexture(0, texture, false);
		d->bindComputeBuffer(0, samples, EHBT_COMPUTE);
		d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		d->unbindComputeResources();
	};
	auto write = [&](u32 g)
	{
		gAmount = g;
		d->setMaterial(flat(fillMat));
		d->bindComputeTexture(0, image, true);
		d->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
		d->unbindComputeResources();
	};
	auto scene = [&](const std::function<void()>& work)
	{
		device->run();
		check(d->beginScene(true, true, grey(10)), "threads: beginScene()");
		work();
		check(d->endScene(), "threads: endScene()");
	};
	auto expect = [&](long got, long want, const char* what) { check(close(got, want), what, got, want); };
	auto at = [](ITexture* t, u32 x, u32 y, u32 mip = 0, u32 face = 0) -> long
	{
		const u8* p = static_cast<const u8*>(t->lock(ETLM_READ_ONLY, mip, face));
		const long g = p ? p[t->getPitch() * y + x * 4 + 1] : -1;
		if (p)
			t->unlock();
		return g;
	};

	// ---- mips of a face that another thread drew
	for (u32 way = 0; way < 4; ++way)
	{
		const std::function<void(const std::function<void()>&)> drawer = way & 1 ? std::function<void(const std::function<void()>&)>(job) : here;
		const std::function<void(const std::function<void()>&)> maker = way & 2 ? std::function<void(const std::function<void()>&)>(job) : here;
		scene([&]
		{
			drawer([&] { d->setRenderTargetSlice(cube, 3, true, grey(60 + way * 40)); back(); });
			maker([&] { cube->regenerateMipMapLevels(3, 1); });
		});
		static const char* names[] = { "mips made by the thread that drew", "mips of what another thread drew",
			"mips made by another thread", "mips drawn and made by two other threads" };
		expect(at(cube, 2, 2, 1, 3), 60 + way * 40, names[way]);
	}
	scene([&] { job([&] { d->setRenderTargetSlice(cube, 3, true, grey(33)); back(); cube->regenerateMipMapLevels(3, 1); }); });
	expect(at(cube, 2, 2, 1, 3), 33, "drawn and mips made by one other thread");

	// ---- dispatches that read a target; it is drawn again afterwards
	scene([&]
	{
		job([&] { target(a, 40); back(); sample(a, 0); target(a, 200); back(); });
		target(b, 80);
		back();
		job([&] { sample(b, 1); });
		target(b, 210);
		back();
		job([&] { target(c, 120); back(); });
		sample(c, 2);
		job([&] { target(c, 220); back(); });
	});
	samples->downloadFromGPU();
	expect(samples->getElement(0), 40, "another thread draws and dispatches");
	expect(samples->getElement(1), 80, "drawn here, dispatched by another thread");
	expect(samples->getElement(2), 120, "drawn by another thread, dispatched here");
	expect(texel(a), 200, "and what was drawn after the first");
	expect(texel(b), 210, "and after the second");
	expect(texel(c), 220, "and after the third");

	// ---- a dispatch between two draws of what it writes
	write(30);
	scene([&]
	{
		target(a, 0);
		draw(texMat, image);
		job([&] { write(130); });
		target(b, 0);
		draw(texMat, image);
		back();
	});
	expect(texel(a), 30, "the draw before another thread's dispatch");
	expect(texel(b), 130, "the draw after it");

	// ---- a pass that goes on after the turn of another thread
	scene([&]
	{
		target(a, 20);
		d->setViewPort(core::rect<s32>(16, 0, 32, 32));
		job([&] { write(90); });
		draw(flatMat, 0);
		job([&] { d->setViewPort(core::rect<s32>(0, 0, 16, 16)); draw(texMat, image); });
		back();
	});
	expect(at(a, 5, 25), 20, "one pass, three turns: the clear");
	expect(at(a, 25, 5), 200, "one pass, three turns: drawn by the first thread");
	expect(at(a, 5, 5), 90, "one pass, three turns: drawn by the second");

	// ---- copies and readbacks
	bool copied = false, started = false;
	const bool regions = d->queryFeature(EVDF_TEXTURE_REGIONS);
	scene([&]
	{
		target(a, 50);
		back();
		job([&] { copied = d->copyTexture(c, a); });
		job([&] { target(a, 150); back(); });
		started = regions && d->beginTextureReadback(a, STextureRegion(), 0);
		job([&] { target(a, 250); back(); });
	});
	check(copied, "copyTexture() on another thread");
	expect(texel(c), 50, "takes the target as it was");
	if (regions)
	{
		std::vector<u8> bytes(32 * 32 * 4, 0);
		check(started && d->tryReadTexture(a, 0, bytes.data(), (u32)bytes.size(), true), "beginTextureReadback() of what another thread drew");
		expect(bytes[1], 150, "and the target as it was");
	}
	long locked = -1;
	scene([&]
	{
		job([&] { target(b, 70); back(); });
		locked = texel(b);
		job([&] { target(b, 71); back(); });
		sample(b, 3);
		samples->downloadFromGPU();
	});
	expect(locked, 70, "lock() inside the scene, of what another thread drew");
	expect(samples->getElement(3), 71, "downloadFromGPU() inside the scene");

	// ---- vertices, texels and a mesh buffer changed between the draws of two threads
	setTexture(loaded, 45);
	scene([&]
	{
		fill(quad, 65);
		target(a, 0);
		draw(flatMat, 0);
		target(b, 0);
		draw(texMat, loaded);
		job([&]
		{
			target(c, 0);
			fill(quad, 165);
			draw(flatMat, 0);
			back();
			sample(c, 4);
			target(c, 0);
			setTexture(loaded, 145);
			draw(texMat, loaded);
			back();
		});
	});
	samples->downloadFromGPU();
	expect(texel(a), 65, "the draw before another thread changes the vertices");
	expect(samples->getElement(4), 165, "the draw after that");
	expect(texel(b), 45, "the draw before another thread changes the texture");
	expect(texel(c), 145, "the draw after that");

	// ---- tickets and the compute queue
	if (d->queryFeature(EVDF_FENCES))
	{
		bool reached = false, waited = false;
		u64 done = 0;
		scene([&]
		{
			job([&]
			{
				target(a, 100);
				back();
				const u64 ticket = d->insertFence();
				const auto begin = std::chrono::steady_clock::now();
				while (!(reached = d->isTicketDone(ticket)) && msSince(begin) < 3000)
					std::this_thread::yield();
			});
			job([&] { target(a, 101); back(); });
			const u64 ticket = d->insertFence();
			job([&] { waited = d->waitForTicket(ticket); });
			target(b, 55);
			back();
			job([&]
			{
				d->beginQueue(EGQ_COMPUTE);
				sample(b, 5);
				done = d->endQueue();
			});
			target(b, 56);
			back();
		});
		check(reached, "another thread's ticket is reached inside the scene");
		check(waited, "a ticket is waited for by another thread");
		check(done && d->waitForTicket(done), "a job on the compute queue from another thread");
		samples->downloadFromGPU();
		expect(samples->getElement(5), 55, "it reads the target as it was");
		expect(texel(b), 56, "and what was drawn after it");
	}

	// ---- a thread that drew loads while others draw
	{
		const u32 count = 120;
		std::vector<ITexture*> made(count, (ITexture*)0);
		std::atomic<u32> next(0);
		std::atomic<bool> drew(false), ready(false), hold(true);
		std::thread loader([&]
		{
			while (!ready)
				std::this_thread::yield();
			target(a, 77); // the frame is this thread's now
			back();
			drew = true;
			while (hold)
				std::this_thread::yield();
			for (u32 i = 0; i < count; ++i)
			{
				char name[32];
				sprintf_s(name, "threadLoad%u", i);
				IImage* source = d->createImage(ECF_A8R8G8B8, size);
				source->fill(grey(type == EDT_DIRECT3D11 ? 100 + i : 1));
				ITexture* t = d->addTexture(name, source);
				source->drop();
				if (t && type != EDT_DIRECT3D11) // its context takes one caller at a time
					setTexture(t, 100 + i);
				Mesh* mb = new Mesh(d->getVertexDescriptor(0));
				fill(mb, 10);
				d->createHardwareBuffer(mb->getVertexBuffer(0));
				mb->drop();
				made[i] = t;
				next = i + 1;
			}
		});
		bool right = true;
		u32 frames = 0;
		scene([&]
		{
			ready = true;
			while (!drew)
				std::this_thread::yield();
			hold = false;
			for (u32 i = 0; i < 200; ++i)
			{
				target(b, i);
				draw(flatMat, 0);
				sample(b, 6);
				back();
			}
		});
		while (next < count && frames < 5000)
		{
			++frames;
			scene([&]
			{
				job([&] { target(c, 0); draw(flatMat, 0); back(); });
				target(b, frames & 127);
				sample(b, 7);
				back();
			});
			if (frames % 20 == 0)
				right = right && close(texel(b), frames & 127);
		}
		loader.join();
		check(right, "frames beside a loader that drew before");
		expect(texel(a), 77, "what the loader drew");
		u32 good = 0;
		for (u32 i = 0; i < count; ++i)
			good += made[i] && close(texel(made[i]), 100 + i);
		check(good == count, "and what it loaded", good, count);
	}

	quad->drop();
	samples->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
}
