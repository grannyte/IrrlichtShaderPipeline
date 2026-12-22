// Tickets: insertFence(), isTicketDone(), waitForTicket(). The GPU gets something that takes a while, so that a
// driver that waits where it should not, or says "done" too early, is found out.
static const char* kBusy =
	"cbuffer Params : register(b0) { uint amount; uint3 pad; };\n"
	"RWStructuredBuffer<uint> outp : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID)\n"
	"{ uint v = outp[id.x & 15] + id.x; for (uint i = 0; i < amount; ++i) v = v * 1664525u + 1013904223u; outp[id.x & 15] = v; }\n";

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
	s32 Busy, Add, Flat;
	u32 Turns;

	void busy(U32Buffer* buffer, u32 turns)
	{
		gAmount = turns;
		D->setMaterial(flat(Busy));
		D->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
		D->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
		D->unbindComputeResources();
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
		sprintf_s(name, "polled %s: ends", where);
		check(early != ~0u, name);
		if (gQueue) // its ExecuteCommandLists() returns when the GPU is through
			printf("SKIP: polled %s: whether the calls wait, the D3D12 debug layer does\n", where);
		else
		{
			sprintf_s(name, "polled %s: not done while the GPU is busy", where);
			check(early > 0, name, early, 1);
			sprintf_s(name, "polled %s: no call waits", where);
			check(longest < took / 2 && issued < took / 2, name, (long)longest, 0);
		}
		u32 got[16] = {};
		sprintf_s(name, "polled %s: the readback in front of the ticket is there", where);
		check(readback && d->tryReadComputeBuffer(work, 0, got, sizeof(got), false) && got[3] == value, name, got[3], value);
		check(d->waitForTicket(later) && d->isTicketDone(ticket), "and an earlier ticket stays done");
		previous = later;
		if (inScene)
			check(d->endScene(), "endScene after polling");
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
	test.Add = d->getGPUProgrammingServices()->addComputeShader(kAdd, "main", video::ECST_CS_5_0, amount);
	amount->drop();
	check(test.Busy >= 0 && test.Add >= 0, "compute shaders");
	test.Work = layoutBuffer<u32>(16);
	for (u32 i = 0; i < 16; ++i)
		test.Work->SetElement(i, 0);

	fenceChecks(test);

	// The device goes with work and tickets in flight.
	test.busy(test.Work, test.Turns);
	d->insertFence();
	test.Work->drop();
	validationCheck(d);
	if (gQueue)
		gQueue->Release();
	gQueue = 0;
	device->drop();
	check(true, "the driver went with work in flight");
}
