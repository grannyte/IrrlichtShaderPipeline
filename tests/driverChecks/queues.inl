// Tickets: insertFence(), isTicketDone(), waitForTicket(). The GPU gets something that takes a while, so that a
// driver that waits where it should not, or says "done" too early, is found out.
// Queues: beginQueue(), endQueue(). A slow job goes in front of what is checked, so that a missing wait shows.
static const char* kBusy =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint v = outp[id.x & 15] + id.x; for (uint i = 0; i < amount; ++i) v = v * 1664525u + 1013904223u; outp[id.x & 15] = v; }\n";

// The first 16 elements of one buffer, plus a constant, into another.
static const char* kMove =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"StructuredBuffer<uint> from : register(t0);\n"
	"RWStructuredBuffer<uint> to : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { to[id.x] = from[id.x] + amount; }\n";
// Appends `amount` elements.
static const char* kAppend =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"AppendStructuredBuffer<uint> list : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { if (id.x < amount) list.Append(id.x); }\n";

typedef scene::ComputeBuffer<u32> U32Buffer;

static u32 busyValue(u32 v, u32 lane, u32 turns)
{
	v += lane;
	for (u32 i = 0; i < turns; ++i)
		v = v * 1664525u + 1013904223u;
	return v;
}

static double msSince(std::chrono::steady_clock::time_point t)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

struct SQueueTest
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	U32Buffer* Work;
	s32 Busy, Add, Move, Append, Sample, Fill, Flat, Textured, Values;
	u32 Turns;

	void busy(U32Buffer* buffer, u32 turns)
	{
		gAmount = turns;
		D->setMaterial(flat(Busy));
		D->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		D->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		D->unbindComputeResources();
	}

	// A readback whose ticket is done. D3D11 may see the end of the copy a moment later than that of the query.
	bool readBehindTicket(U32Buffer* buffer, u32 (&got)[16])
	{
		const auto begin = std::chrono::steady_clock::now();
		bool there = D->tryReadComputeBuffer(buffer, 0, got, sizeof(got), false);
		while (!there && D->getDriverType() == video::EDT_DIRECT3D11 && msSince(begin) < 1000)
			there = D->tryReadComputeBuffer(buffer, 0, got, sizeof(got), false);
		return there;
	}

	void dispatch(s32 type, u32 amount, U32Buffer* out, U32Buffer* in = 0, video::ITexture* sampled = 0)
	{
		gAmount = amount;
		D->setMaterial(flat(type));
		if (in)
			D->bindComputeBuffer(0, in, video::EHBT_SHADER_RESOURCE);
		if (sampled)
			D->bindComputeTexture(0, sampled, false);
		D->bindComputeBuffer(0, out, video::EHBT_COMPUTE);
		D->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		D->unbindComputeResources();
	}

	void fillTexture(video::ITexture* texture, u32 grey)
	{
		gAmount = grey;
		D->setMaterial(flat(Fill));
		D->bindComputeTexture(0, texture, true);
		D->dispatchComputeShaderBound(core::vector3d<u32>(4, 4, 1));
		D->unbindComputeResources();
	}

	void draw(Mesh* quad, s32 type, video::ITexture* texture)
	{
		video::SMaterial m = flat(type);
		m.setTexture(0, texture);
		D->setMaterial(m);
		D->drawMeshBuffer(quad);
	}

	// Something slow of its own at the front of the open queue.
	void slowStart()
	{
		busy(Slow, Turns);
	}
	U32Buffer* Slow;

	long value(U32Buffer* buffer, u32 i)
	{
		buffer->downloadFromGPU();
		return (long)buffer->getElement(i);
	}

	void frame()
	{
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		D->endScene();
	}

	// Asks until done, and gives up after 20 seconds. How often it was not, and the longest the driver took to answer.
	u32 poll(u64 ticket, double& longest)
	{
		u32 early = 0;
		const auto begin = std::chrono::steady_clock::now();
		longest = 0;
		while (true)
		{
			const auto t = std::chrono::steady_clock::now();
			const bool done = D->isTicketDone(ticket);
			longest = core::max_(longest, msSince(t));
			if (done)
				return early;
			if (msSince(begin) > 20000)
				return ~0u;
			++early;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
	}
};

static void fenceChecks(SQueueTest& test)
{
	video::IVideoDriver* d = test.D;
	check(d->queryFeature(video::EVDF_FENCES), "EVDF_FENCES");
	check(d->isTicketDone(0) && d->waitForTicket(0), "the ticket 0 is done");
	check(!d->isTicketDone(1000000) && !d->waitForTicket(1000000), "a ticket never given out is not");

	U32Buffer* work = test.Work;
	work->SetElement(3, 7);
	work->setDirty();
	test.busy(work, 0);
	d->waitForTicket(d->insertFence());

	// How many turns keep this GPU busy for some 60 ms.
	u32 value = busyValue(7, 3, 0);
	double took = 0;
	for (test.Turns = 1u << 16; test.Turns < (1u << 28); test.Turns *= 2)
	{
		const auto t = std::chrono::steady_clock::now();
		test.busy(work, test.Turns);
		check(d->waitForTicket(d->insertFence()), "waitForTicket");
		value = busyValue(value, 3, test.Turns);
		took = msSince(t);
		if (took > 60)
			break;
	}
	printf("INFO: %u turns take %.1f ms\n", test.Turns, took);
	work->downloadFromGPU();
	check(work->getElement(3) == value, "the work behind the waits", work->getElement(3), value);

	double longest = 0;
	u64 previous = 0;
	for (u32 inScene = 0; inScene < 2; ++inScene)
	{
		const char* where = inScene ? "in a scene" : "outside a scene";
		char name[96];
		// Other work on this machine may stretch a call or finish a wait too late for a round, a driver that
		// waits does so in each.
		bool busyOnce = false, freeOnce = false;
		for (u32 round = 0; round < 10 && !(busyOnce && freeOnce); ++round)
		{
			if (inScene)
				d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			const auto t = std::chrono::steady_clock::now();
			test.busy(work, test.Turns);
			value = busyValue(value, 3, test.Turns);
			const bool readback = d->beginComputeReadback(work, 0);
			const u64 ticket = d->insertFence();
			const u64 later = d->insertFence();
			const double issued = msSince(t);
			check(ticket > previous && later >= ticket, "tickets grow");
			const u32 early = test.poll(ticket, longest);
			const double all = msSince(t);
			printf("INFO: %s: issued in %.1f ms, %u polls before the end after %.1f ms, the longest %.2f ms\n", where, issued, early, all, longest);
			busyOnce = busyOnce || early > 0;
			freeOnce = freeOnce || (longest < took / 2 && issued < took / 2);
			sprintf_s(name, "polled %s: ends", where);
			check(early != ~0u, name);
			u32 got[16] = {};
			sprintf_s(name, "polled %s: the readback in front of the ticket is there", where);
			check(readback && test.readBehindTicket(work, got) && got[3] == value, name, got[3], value);
			check(d->waitForTicket(later) && d->isTicketDone(ticket), "and an earlier ticket stays done");
			previous = later;
			if (inScene)
				check(d->endScene(), "endScene after polling");
			if (gQueue)
				break;
		}
		if (gQueue) // its ExecuteCommandLists() returns when the GPU is through
			printf("SKIP: polled %s: whether the calls wait, the D3D12 debug layer does\n", where);
		else
		{
			sprintf_s(name, "polled %s: not done while the GPU is busy", where);
			check(busyOnce, name);
			sprintf_s(name, "polled %s: no call waits", where);
			check(freeOnce, name);
		}
	}

	// The ticket of a frame, asked for in later ones.
	d->beginScene(true, true, video::SColor(255, 0, 0, 0));
	test.busy(work, test.Turns);
	value = busyValue(value, 3, test.Turns);
	const u64 frameTicket = d->insertFence();
	d->endScene();
	u32 frames = 0;
	for (; frames < 1000 && !d->isTicketDone(frameTicket); ++frames)
		test.frame();
	check(d->isTicketDone(frameTicket), "the ticket of a frame is reached some frames later", frames, 0);

	// Many that nobody asks about, and the last one.
	u64 last = 0;
	for (u32 i = 0; i < 500; ++i)
	{
		if (i % 50 == 0)
			test.frame();
		last = d->insertFence();
	}
	check(d->waitForTicket(last), "the last of 500 tickets");
	work->downloadFromGPU();
	check(work->getElement(3) == value, "and the work was done once", work->getElement(3), value);

	if (video::IVideoDriver* context = d->createDeferredContext())
	{
		check(!context->insertFence() && !context->isTicketDone(last) && !context->waitForTicket(last), "a deferred context refuses");
		context->drop();
	}
}

static U32Buffer* filled(u32 count, u32 value)
{
	U32Buffer* buffer = layoutBuffer<u32>(count);
	for (u32 i = 0; i < count; ++i)
		buffer->SetElement(i, value);
	return buffer;
}

static void computeQueueChecks(SQueueTest& test)
{
	video::IVideoDriver* d = test.D;
	const bool parallel = d->queryFeature(video::EVDF_ASYNC_COMPUTE);
	printf("INFO: the compute queue is %s\n", parallel ? "one of its own" : "the graphics queue");
	const core::vector3d<u32> one(1, 1, 1);
	const core::dimension2d<u32> size(32, 32);
	auto grey = [](u32 g) { return video::SColor(255, g, g, g); };
	auto endAndWait = [&] { return d->waitForTicket(d->endQueue()); };

	// ---- the calls themselves
	check(!d->endQueue(), "endQueue() without beginQueue()");
	check(d->beginQueue(video::EGQ_COMPUTE) && !d->beginQueue(video::EGQ_COMPUTE) && !d->beginQueue(video::EGQ_GRAPHICS), "no queue inside another");
	const u64 empty = d->endQueue();
	check(empty && d->waitForTicket(empty), "a queue without work");
	check(!d->endQueue(), "endQueue() twice");
	check(!d->isTicketDone(1000001) && !d->waitForTicket(1000001), "a ticket never given out is not");
	U32Buffer* counted = filled(16, 0);
	check(d->beginQueue(video::EGQ_GRAPHICS), "the graphics queue by name");
	test.dispatch(test.Add, 5, counted);
	check(endAndWait(), "and its ticket");
	check(test.value(counted, 4) == 5, "and its work", counted->getElement(4), 5);

	// ---- a long job beside frames
	U32Buffer* work = filled(16, 1);
	test.busy(work, 0);
	const u32 longer = test.Turns * 4;
	d->beginQueue(video::EGQ_COMPUTE);
	test.busy(work, longer);
	const u64 job = d->endQueue();
	u32 beside = 0, frames = 0;
	const auto begin = std::chrono::steady_clock::now();
	for (; frames < 10000 && !d->isTicketDone(job); ++frames)
	{
		test.frame();
		if (d->waitForTicket(d->insertFence()) && !d->isTicketDone(job))
			++beside;
	}
	printf("INFO: %u of %u frames came to an end during a job of %.1f ms\n", beside, frames, msSince(begin));
	if (gQueue)
		printf("SKIP: whether frames end during the job, the D3D12 debug layer waits for it\n");
	else
		check(parallel ? beside > 0 : beside == 0, "frames end during the job, if and only if there is a queue for it", beside, parallel);
	check(test.value(work, 3) == (long)busyValue(busyValue(1, 3, 0), 3, longer), "the job's result", work->getElement(3), busyValue(busyValue(1, 3, 0), 3, longer));

	// ---- one buffer, written on both queues in turn; the operation tells their order
	{
		U32Buffer* shared = filled(16, 9);
		u32 want = 9, dice = 12345;
		bool open = false, scene = false;
		for (u32 step = 0; step < 200; ++step)
		{
			dice = dice * 1664525u + 1013904223u;
			const u32 roll = dice >> 24;
			if ((roll & 3) == 0)
			{
				if (open)
					d->endQueue();
				else
					d->beginQueue(video::EGQ_COMPUTE);
				open = !open;
			}
			if ((roll & 0x1c) == 0)
			{
				if (scene)
					d->endScene();
				else
				{
					test.Device->run();
					d->beginScene(true, true, grey(0));
				}
				scene = !scene;
			}
			const u32 turns = 50 + (roll >> 5) * 2000;
			test.busy(shared, turns);
			want = busyValue(want, 6, turns);
		}
		if (open)
			d->endQueue();
		if (scene)
			d->endScene();
		check(test.value(shared, 6) == (long)want, "200 steps on one buffer, from queue to queue, in and out of scenes", shared->getElement(6), want);
		shared->drop();
	}

	// ---- what the job reads is changed, dropped or replaced behind it
	{
		U32Buffer* from = filled(16, 100);
		U32Buffer* to = filled(16, 0);
		U32Buffer* late = filled(16, 0);
		test.dispatch(test.Add, 1, from); // 101, on the graphics queue
		d->beginQueue(video::EGQ_COMPUTE);
		test.slowStart();
		test.dispatch(test.Move, 1000, to, from);
		d->endQueue();
		test.dispatch(test.Add, 1, from); // 102
		test.dispatch(test.Move, 2000, late, from);
		check(test.value(to, 8) == 1101, "the job reads what was there when it was issued", to->getElement(8), 1101);
		check(test.value(late, 8) == 2102, "and the graphics queue what came later", late->getElement(8), 2102);

		// New contents from the CPU, outside the queue and inside.
		for (u32 inside = 0; inside < 2; ++inside)
		{
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			test.dispatch(test.Move, 1, to, from);
			if (!inside)
				d->endQueue();
			for (u32 i = 0; i < 16; ++i)
				from->SetElement(i, 500 + inside);
			from->setDirty();
			test.dispatch(test.Move, 2, late, from);
			if (inside)
				d->endQueue();
			const long before = inside ? 501 : 103;
			check(test.value(to, 2) == before, inside ? "before an update inside the queue" : "before an update behind the queue", to->getElement(2), before);
			check(test.value(late, 2) == 502 + (long)inside, inside ? "after an update inside the queue" : "after an update behind the queue", late->getElement(2), 502 + inside);
		}

		d->beginQueue(video::EGQ_COMPUTE);
		test.slowStart();
		test.dispatch(test.Move, 7, to, from);
		d->endQueue();
		from->drop();
		for (u32 i = 0; i < 8; ++i)
		{
			test.frame();
			U32Buffer* other = filled(16, i); // would take the memory
			test.dispatch(test.Add, 1, other);
			other->drop();
		}
		check(test.value(to, 2) == 508, "a buffer dropped while the job reads it", to->getElement(2), 508);
		to->drop();
		late->drop();
	}

	// ---- textures from queue to queue
	Mesh* quad = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 200);
	d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
	video::ITexture* target = d->addRenderTargetTexture(size, "queueTarget", video::ECF_A8R8G8B8);
	video::ITexture* out = d->addRenderTargetTexture(size, "queueOut", video::ECF_A8R8G8B8);
	video::ITexture* image = d->addUAVTexture(size, "queueImage", video::ECF_A32B32G32R32F);
	video::ITexture* loaded = d->addTexture(size, "queueLoaded", video::ECF_A8R8G8B8);
	U32Buffer* samples = filled(16, 0);
	auto clearTarget = [&](bool inScene, u32 g)
	{
		if (!inScene)
			d->beginScene(true, true, grey(0));
		d->setRenderTarget(target, true, true, grey(g));
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		if (!inScene)
			d->endScene();
	};
	for (u32 inScene = 0; inScene < 2; ++inScene)
	{
		if (inScene)
			d->beginScene(true, true, grey(0));
		setTexture(loaded, 31);
		clearTarget(inScene != 0, 60);
		d->beginQueue(video::EGQ_COMPUTE);
		test.slowStart();
		test.dispatch(test.Sample, 0, samples, 0, target);
		test.dispatch(test.Sample, 1, samples, 0, loaded);
		test.fillTexture(image, 80);
		d->endQueue();
		clearTarget(inScene != 0, 120);
		setTexture(loaded, 93);
		if (!inScene)
			d->beginScene(true, true, grey(0));
		d->setRenderTarget(out, true, true, grey(0));
		test.draw(quad, test.Textured, image);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		if (!inScene)
			d->endScene();
		const long first = texel(out);
		d->beginQueue(video::EGQ_COMPUTE);
		test.slowStart();
		test.fillTexture(image, 160);
		test.dispatch(test.Sample, 2, samples, 0, image);
		test.dispatch(test.Sample, 3, samples, 0, target);
		test.dispatch(test.Sample, 4, samples, 0, loaded);
		d->endQueue();
		if (!inScene)
			d->beginScene(true, true, grey(0));
		d->setRenderTarget(out, true, true, grey(0));
		test.draw(quad, test.Textured, image);
		d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
		d->endScene();
		const char* where = inScene ? "in a scene" : "outside a scene";
		char name[96];
		sprintf_s(name, "a texture written by the job and drawn, %s", where);
		check(close(first, 80), name, first, 80);
		check(close(texel(out), 160), name, texel(out), 160);
		samples->downloadFromGPU();
		const long want[5] = { 60, 31, 160, 120, 93 };
		sprintf_s(name, "textures rendered, loaded and written before the job reads them, %s", where);
		for (u32 i = 0; i < 5; ++i)
			check(close(samples->getElement(i), want[i]), name, samples->getElement(i), want[i]);
	}

	// ---- the same through views: what they wait for is the texture behind them
	if (d->queryFeature(video::EVDF_TEXTURE_VIEWS) && d->queryFeature(video::EVDF_RENDER_PASS))
	{
		video::ITexture* mips = d->addRenderTargetTexture(size, "queueMips", video::ECF_A8R8G8B8, 0, true);
		video::STextureViewDesc all, second;
		second.FirstMip = second.MipCount = 1;
		video::ITexture* imageView = d->createTextureView(image, all);
		video::ITexture* mipView = mips ? d->createTextureView(mips, second) : 0;
		check(imageView && mipView, "views for the queue");
		auto clearMip = [&](u32 mip, u32 g)
		{
			video::SRenderPassDesc pass;
			video::SRenderPassTarget color;
			color.Texture = mips;
			color.MipLevel = mip;
			color.Clear = true;
			color.ClearColor = grey(g);
			pass.Color.push_back(color);
			const bool set = d->setRenderPass(pass);
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			return set;
		};
		for (u32 round = 0; imageView && mipView && round < 2; ++round)
		{
			d->beginScene(true, true, grey(0));
			check(clearMip(0, 5) && clearMip(1, 60 + round), "passes in front of the job");
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			test.fillTexture(image, 70 + round);
			test.dispatch(test.Sample, 8, samples, 0, mipView);
			d->endQueue();
			check(clearMip(1, 120 + round), "a pass behind the job");
			d->setRenderTarget(out, true, true, grey(0));
			test.draw(quad, test.Textured, imageView);
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			test.dispatch(test.Sample, 9, samples, 0, mipView);
			test.dispatch(test.Sample, 10, samples, 0, imageView);
			d->endQueue();
			test.fillTexture(image, 170 + round);
			d->beginQueue(video::EGQ_COMPUTE);
			test.dispatch(test.Sample, 11, samples, 0, imageView);
			d->endQueue();
			d->endScene();
			check(close(texel(out), 70 + round), "a view drawn behind the job that writes its texture", texel(out), 70 + round);
			samples->downloadFromGPU();
			const long want[4] = { 60, 120, 70, 170 };
			const char* what[4] = { "the job reads a view of a mip that a pass wrote, and a later pass waits", "the next job reads what that pass wrote",
				"a write on the graphics queue waits for the job that reads a view", "and the job behind that write sees it" };
			for (u32 i = 0; i < 4; ++i)
				check(close(samples->getElement(8 + i), want[i] + round), what[i], samples->getElement(8 + i), want[i] + round);
		}
	}

	// ---- parts of a texture updated, copied and read back between two jobs
	if (d->queryFeature(video::EVDF_TEXTURE_REGIONS))
	{
		video::ITexture* other = d->addUAVTexture(size, "queueImage2", video::ECF_A32B32G32R32F);
		video::STextureRegion whole, corner;
		corner.Width = corner.Height = 16;
		for (u32 round = 0; round < 6; ++round)
		{
			const bool inScene = round % 2 != 0;
			const f32 value = (100 + round) / 255.f;
			std::vector<f32> texels(16 * 16 * 4, value), got(32 * 32 * 4);
			if (inScene)
				d->beginScene(true, true, grey(0));
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			test.fillTexture(image, 50 + round);
			d->endQueue();
			const bool updated = d->updateTextureRegion(image, corner, texels.data());
			const bool copied = d->copyTextureRegion(other, whole, image, whole);
			d->beginQueue(video::EGQ_COMPUTE);
			test.dispatch(test.Sample, round, samples, 0, image);
			test.slowStart();
			test.fillTexture(other, 150);
			test.dispatch(test.Sample, round + 6, samples, 0, other);
			d->endQueue();
			const bool begun = d->beginTextureReadback(image, whole, 0);
			d->beginQueue(video::EGQ_COMPUTE);
			test.fillTexture(image, 200);
			d->endQueue();
			if (inScene)
				d->endScene();
			check(updated && copied && begun && d->tryReadTexture(image, 0, got.data(), (u32)(got.size() * 4), true), "region calls between two jobs");
			const long in = core::round32(got[(5 * 32 + 5) * 4] * 255), out = core::round32(got[(20 * 32 + 20) * 4] * 255);
			check(in == 100 + (long)round && out == 50 + (long)round, "the readback has the update and the job's texels around it", in, 100 + round);
		}
		samples->downloadFromGPU();
		bool right = true;
		for (u32 round = 0; round < 6; ++round)
			right = right && samples->getElement(round) == 100 + round && samples->getElement(round + 6) == 150;
		check(right, "the jobs behind an update and behind a copy", samples->getElement(5), 105);
	}

	// ---- a buffer that draws read and the job writes, in turn
	if (d->queryFeature(video::EVDF_GRAPHICS_BUFFERS))
	{
		U32Buffer* values = filled(16, 10);
		check(test.Values >= 0 && d->bindGraphicsBuffer(2, values), "bindGraphicsBuffer()");
		for (u32 round = 0; round < 4; ++round)
		{
			const bool inScene = round % 2 != 0;
			long seen[2];
			for (u32 half = 0; half < 2; ++half)
			{
				if (inScene && !half)
					d->beginScene(true, true, grey(0));
				d->beginQueue(video::EGQ_COMPUTE);
				test.slowStart();
				test.dispatch(test.Add, 20, values);
				d->endQueue();
				if (!inScene)
					d->beginScene(true, true, grey(0));
				d->setRenderTarget(half ? target : out, true, true, grey(0));
				test.draw(quad, test.Values, 0);
				d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
				if (!inScene || half)
					d->endScene();
			}
			// Must not be seen by the draws in front of it.
			d->beginQueue(video::EGQ_COMPUTE);
			test.dispatch(test.Add, 10, values);
			d->endQueue();
			seen[0] = texel(out);
			seen[1] = texel(target);
			const long want = 30 + round * 50;
			check(close(seen[0], want) && close(seen[1], want + 20), inScene ? "draws read what the job wrote, in a scene" : "draws read what the job wrote", seen[0], want);
		}
		d->unbindGraphicsBuffers();
		values->drop();
	}

	// ---- the counter of an append buffer, arguments for the graphics queue
	if (d->queryFeature(video::EVDF_MULTI_DRAW_INDIRECT))
	{
		U32Buffer* list = filled(64, 0);
		list->setBufferFlags(video::EHBF_COMPUTE_APPEND);
		U32Buffer* args = filled(5, 0);
		args->setBufferFlags(video::EHBF_DRAW_INDIRECT_ARGS);
		args->SetElement(0, 6);
		U32Buffer* group = filled(3, 1);
		group->setBufferFlags(video::EHBF_DRAW_INDIRECT_ARGS);
		U32Buffer* sum = filled(16, 0);
		for (u32 instances = 0; instances < 2; ++instances)
		{
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			d->resetStructureCount(list, 0);
			if (instances)
				test.dispatch(test.Append, instances, list);
			d->copyStructureCount(args, 4, list);
			d->copyStructureCount(group, 0, list);
			gAmount = 3;
			d->setMaterial(flat(test.Add));
			d->bindComputeBuffer(0, sum, video::EHBT_COMPUTE);
			d->dispatchComputeShaderIndirect(group, 0);
			d->unbindComputeResources();
			d->endQueue();
			d->beginScene(true, true, grey(0));
			d->setRenderTarget(out, true, true, grey(0));
			d->setMaterial(flat(test.Flat));
			video::SIndirectDraw draw;
			draw.Arguments = args;
			check(d->drawMeshBufferIndirect(quad, draw), "indirect draw");
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			d->endScene();
			check(close(texel(out), instances * 200), "a draw with the count the job made", texel(out), instances * 200);
			check(test.value(sum, 1) == 3 * (long)instances, "a dispatch in the queue with it", sum->getElement(1), 3 * instances);
		}
		list->drop();
		args->drop();
		group->drop();
		sum->drop();
	}

	// ---- readbacks in the queue, and into the same slot from the other one
	for (u32 i = 0; i < 12; ++i)
	{
		const bool async = i % 3 != 2;
		if (async)
			d->beginQueue(video::EGQ_COMPUTE);
		if (i % 4 == 0)
			test.slowStart();
		test.dispatch(test.Add, 1, counted);
		const bool begun = d->beginComputeReadback(counted, 0);
		const u64 ticket = async ? d->endQueue() : d->insertFence();
		test.dispatch(test.Add, 0, counted);
		u32 got[16] = {};
		if (i % 2)
		{
			test.frame();
			check(d->waitForTicket(ticket) && begun && test.readBehindTicket(counted, got) && got[9] == 6 + i,
				async ? "a readback in the queue is there with its ticket" : "and one on the graphics queue", got[9], 6 + i);
		}
		else
			check(begun && d->tryReadComputeBuffer(counted, 0, got, sizeof(got), true) && got[9] == 6 + i, "waiting for a readback in the queue", got[9], 6 + i);
	}

	// ---- a deferred context draws and reads what the job made
	if (video::IVideoDriver* context = d->createDeferredContext())
	{
		check(!context->beginQueue(video::EGQ_COMPUTE) && !context->endQueue(), "a deferred context refuses the queue");
		video::IDeferredContext* deferred = context->getDeferredContextControl();
		check(deferred != 0, "deferred context");
		for (u32 round = 0; deferred && round < 3; ++round)
		{
			deferred->beginRecording();
			context->setRenderTarget(out, true, true, grey(0));
			video::SMaterial m = flat(test.Textured);
			m.setTexture(0, image);
			context->setMaterial(m);
			context->drawMeshBuffer(quad);
			d->beginQueue(video::EGQ_COMPUTE);
			test.slowStart();
			test.fillTexture(image, 40 + round * 50);
			d->endQueue();
			d->beginScene(true, true, grey(0));
			d->executeDeferredContext(deferred);
			d->endScene();
			check(close(texel(out), 40 + round * 50), "a deferred context draws what the job wrote", texel(out), 40 + round * 50);
			deferred->waitForCompletion();
		}
		context->drop();
	}

	// ---- another thread loads textures while the queue is open
	{
		std::atomic<u32> good(0);
		std::thread loader([&]
		{
			for (u32 i = 0; i < 20; ++i)
			{
				char name[32];
				sprintf_s(name, "queueLoad%u", i);
				video::IImage* image = d->createImage(video::ECF_A8R8G8B8, size);
				image->fill(grey(20 + i));
				good += d->addTexture(name, image) != 0;
				image->drop();
			}
		});
		u32 before = (u32)test.value(counted, 0);
		for (u32 i = 0; i < 40; ++i)
		{
			if (i % 2)
				d->beginQueue(video::EGQ_COMPUTE);
			test.dispatch(test.Add, 1, counted);
			if (i % 2)
				d->endQueue();
		}
		loader.join();
		check(good == 20 && test.value(counted, 0) == (long)before + 40, "a thread that loads textures meanwhile", counted->getElement(0), before + 40);
		bool right = true;
		for (u32 i = 0; i < 20; ++i)
		{
			char name[32];
			sprintf_s(name, "queueLoad%u", i);
			right = right && close(texel(d->getTexture(name)), 20 + i);
		}
		check(right, "and its textures");
	}

	// ---- large ones, which may go through a queue of their own, drawn as soon as they are there
	{
		const u32 count = 8, top = 2048;
		const core::dimension2d<u32> large(1200, 700);
		core::array<video::IImage*> images;
		for (u32 i = 0; i < count; ++i)
		{
			video::IImage* source;
			if (i % 2)
			{
				// BC1 with a chain of mips, each level in a green of its own.
				std::vector<u32> dds(32, 0);
				const u32 header[6] = { 0x20534444, 124, 0x21007, top, top, 0 };
				memcpy(dds.data(), header, sizeof(header));
				dds[7] = 12;
				dds[19] = 32;
				dds[20] = 4;
				dds[21] = 0x31545844; // "DXT1"
				dds[27] = 0x401008;
				for (u32 level = 0; level < 12; ++level)
				{
					const u32 blocks = core::max_((top >> level) / 4, 1u), green = 20 + i + level;
					for (u32 b = 0; b < blocks * blocks; ++b)
					{
						dds.push_back(green << 5 | green << 21);
						dds.push_back(0);
					}
				}
				io::IReadFile* file = test.Device->getFileSystem()->createMemoryReadFile(dds.data(), (s32)(dds.size() * 4), "queueLarge.dds");
				source = d->createImageFromFile(file);
				file->drop();
			}
			else
			{
				source = d->createImage(video::ECF_A8R8G8B8, large);
				u32* p = (u32*)source->lock();
				for (u32 y = 0; y < large.Height; ++y)
					for (u32 x = 0; x < large.Width; ++x)
						p[y * large.Width + x] = 0xff000000 | (((x / 8 + y / 8 + i) & 0x7f) * 0x010101);
				source->unlock();
			}
			images.push_back(source);
		}
		video::ITexture* made[count] = {};
		std::atomic<u32> there(0);
		d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, true);
		std::thread loader([&]
		{
			for (u32 i = 0; i < count; ++i)
			{
				char name[32];
				sprintf_s(name, "queueLarge%u", i);
				made[i] = images[i] ? d->addTexture(name, images[i]) : 0;
				there = i + 1;
			}
		});
		auto drawn = [&](video::ITexture* texture)
		{
			d->beginScene(true, true, grey(0));
			d->setRenderTarget(out, true, true, grey(0));
			test.draw(quad, test.Textured, texture);
			d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
			d->endScene();
			return texel(out);
		};
		long compressed[count] = {};
		const bool parts = d->queryFeature(video::EVDF_TEXTURE_REGIONS);
		u32 touched = 0;
		for (u32 next = 0; next < count;)
		{
			if (next == there)
				test.frame();
			else
			{
				compressed[next] = drawn(made[next]);
				if (parts && !(next % 2) && made[next])
				{
					// Read back what the loader sent, then change a part, which is read back too.
					video::STextureRegion box;
					box.X = 592;
					box.Y = 8;
					box.Width = 16;
					box.Height = 8;
					const std::vector<u32> texels(16 * 8, 0xffc8c8c8);
					std::vector<u32> before(16 * 8), after(16 * 8);
					const bool asked = d->beginTextureReadback(made[next], box, 0) && d->updateTextureRegion(made[next], box, texels.data()) &&
						d->beginTextureReadback(made[next], box, 1);
					touched += asked && d->tryReadTexture(made[next], 0, before.data(), 512, true) && d->tryReadTexture(made[next], 1, after.data(), 512, true) &&
						(before[0] & 0xff) == ((75 + next) & 0x7f) && (before[15] & 0xff) == ((76 + next) & 0x7f) && after == texels;
				}
				++next;
			}
		}
		loader.join();
		d->setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, false);
		u32 whole = 0, mips = 0, blocks = 0, levels = 0;
		for (u32 i = 0; i < count && made[i]; ++i)
		{
			if (i % 2)
			{
				test.dispatch(test.Sample, 0, samples, 0, made[i]);
				blocks += close(test.value(samples, 0), (20 + i) * 255 / 63);
				levels += close(compressed[i], (20 + i + 6) * 255 / 63); // 2048 texels on 32
				continue;
			}
			bool same = true;
			for (u32 y = 3; y < large.Height; y += 172)
				for (u32 x = 3; x < large.Width; x += 171)
					same = same && texelAt(made[i], x, y) == (long)((x / 8 + y / 8 + i) & 0x7f);
			whole += same;
			mips += texelAt(made[i], 1, 1, 1) == (long)i && texelAt(made[i], 597, 1, 1) == (long)((149 + i) & 0x7f);
		}
		check(whole == count / 2, "large textures of a loader thread", whole, count / 2);
		check(!parts || touched == count / 2, "read back and changed as soon as they are there", touched, count / 2);
		check(mips == count / 2, "and their mips", mips, count / 2);
		check(blocks == count / 2, "large .dds files of a loader thread", blocks, count / 2);
		check(levels == count / 2, "and their mips, drawn at once", levels, count / 2);
		for (u32 i = 0; i < count; ++i)
			if (images[i])
				images[i]->drop();
	}

	// ---- the frame's timers, and a change of size with a job in flight
	d->addGpuTimer("queueTimer");
	f32 timed = -1;
	for (u32 i = 0; i < 40 && timed < 0; ++i)
	{
		test.Device->run();
		d->beginScene(true, true, grey(0));
		d->beginGpuTimer("queueTimer");
		d->beginQueue(video::EGQ_COMPUTE);
		test.dispatch(test.Add, 0, counted);
		d->endQueue();
		test.draw(quad, test.Flat, 0);
		d->endGpuTimer("queueTimer");
		d->endScene();
		timed = d->getGpuTimerResult("queueTimer");
	}
	check(timed >= 0, "a GPU timer around a queue");
	test.fillTexture(image, 10);
	d->beginQueue(video::EGQ_COMPUTE);
	test.slowStart();
	test.fillTexture(image, 210);
	const u64 across = d->endQueue();
	d->OnResize(core::dimension2d<u32>(80, 72));
	test.frame();
	d->OnResize(core::dimension2d<u32>(96, 64));
	test.frame();
	d->beginScene(true, true, grey(0));
	d->setRenderTarget(out, true, true, grey(0));
	test.draw(quad, test.Textured, image);
	d->setRenderTarget((video::ITexture*)0, false, false, grey(0));
	d->endScene();
	check(close(texel(out), 210) && d->waitForTicket(across), "a new window size with a job in flight", texel(out), 210);

	// ---- textures removed while the job uses them
	d->beginQueue(video::EGQ_COMPUTE);
	test.slowStart();
	test.fillTexture(image, 33);
	test.dispatch(test.Sample, 5, samples, 0, image);
	d->endQueue();
	d->removeTexture(image);
	for (u32 i = 0; i < 6; ++i)
		test.frame();
	check(close(test.value(samples, 5), 33), "a texture removed while the job uses it", samples->getElement(5), 33);

	samples->drop();
	counted->drop();
	work->drop();
	quad->drop();
}

static void queueChecks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.WindowSize = core::dimension2d<u32>(96, 64);
	params.LoggingLevel = ELL_ERROR;
	params.DriverType = video::EDT_NULL;
	if (IrrlichtDevice* nothing = createDeviceEx(params))
	{
		video::IVideoDriver* d = nothing->getVideoDriver();
		check(!d->queryFeature(video::EVDF_FENCES) && !d->insertFence() && d->isTicketDone(0) && !d->isTicketDone(1), "no tickets without a GPU");
		nothing->drop();
	}

	params.DriverType = type;
	params.LoggingLevel = ELL_WARNING;
	params.DriverMultithreaded = true;
	params.Vsync = false;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	if (type == video::EDT_DIRECT3D12)
		d->getExposedVideoData().D3D12.D3DDev12->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gQueue);
	SAmount* amount = new SAmount();
	SQueueTest test;
	test.Device = device;
	test.D = d;
	test.Busy = d->getGPUProgrammingServices()->addComputeShader(kBusy, "main", video::ECST_CS_5_0, amount);
	auto compute = [&](const char* source) { return d->getGPUProgrammingServices()->addComputeShader(source, "main", video::ECST_CS_5_0, amount); };
	test.Add = compute(kAdd);
	test.Move = compute(kMove);
	test.Append = compute(kAppend);
	test.Sample = compute(kSample);
	test.Fill = compute(kFillTexture);
	amount->drop();
	check(test.Busy >= 0 && test.Add >= 0 && test.Move >= 0 && test.Append >= 0 && test.Sample >= 0 && test.Fill >= 0, "compute shaders");
	auto graphics = [&](const char* source)
	{
		return d->getGPUProgrammingServices()->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_4_0, source, "psMain", video::EPST_PS_4_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	};
	test.Flat = graphics(kFlat);
	test.Textured = graphics(kTextured);
	test.Values = d->queryFeature(video::EVDF_GRAPHICS_BUFFERS) ? graphics(kBufOne) : -1;
	check(test.Flat >= 0 && test.Textured >= 0, "materials");
	test.Work = filled(16, 0);
	test.Slow = filled(16, 0);

	fenceChecks(test);
	computeQueueChecks(test);

	// The device goes with work and tickets in flight, on both queues.
	d->beginQueue(video::EGQ_COMPUTE);
	test.busy(test.Slow, test.Turns);
	d->endQueue();
	test.busy(test.Work, test.Turns);
	d->insertFence();
	d->beginQueue(video::EGQ_COMPUTE);
	test.busy(test.Slow, test.Turns);
	test.Work->drop();
	test.Slow->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	check(true, "the driver went with work in flight and a queue open");
}
