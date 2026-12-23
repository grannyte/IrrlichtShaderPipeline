// Video memory as the operating system counts it.
static void memoryChecks(IrrlichtDevice* device)
{
	video::IVideoDriver* d = device->getVideoDriver();
	video::IVideoDriver::SVideoMemoryInfo before, with, after;
	if (!d->queryFeature(video::EVDF_VIDEO_MEMORY_INFO))
	{
		check(!d->getVideoMemoryInfo(before), "no memory info without the feature");
		return;
	}
	auto frames = [&](u32 count)
	{
		for (u32 i = 0; i < count; ++i)
		{
			device->run();
			d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			d->endScene();
		}
	};
	const long MB = 1024 * 1024, large = 4096 / 1024 * (4096 / 1024) * 16; // 256 MB
	if (d->getVendorInfo().find("llvmpipe") >= 0)
	{
		check(d->getVideoMemoryInfo(before) && before.Budget, "memory in use");
		printf("SKIPPED: how the usage changes, this software device counts what the whole machine uses\n");
		return;
	}
	auto make = [&]
	{
		video::ITexture* const texture = d->addRenderTargetTexture(core::dimension2d<u32>(4096, 4096), "memory", video::ECF_A32B32G32R32F);
		d->setRenderTarget(texture, true, false, video::SColor(255, 9, 9, 9));
		d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		frames(4);
		return texture;
	};
	// What the GPU driver sets aside for the first texture of this size stays.
	d->removeTexture(make());
	frames(20);
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	check(d->getVideoMemoryInfo(before) && before.Budget && before.Usage < before.Budget, "memory in use", (long)(before.Usage / MB), (long)(before.Budget / MB));
	video::ITexture* const texture = make();
	d->getVideoMemoryInfo(with);
	const long grown = (long)((s64)(with.Usage - before.Usage) / MB);
	check(grown >= large && grown <= large + large / 4, "a texture of 256 MB", grown, large);
	d->removeTexture(texture);
	long left = grown;
	for (u32 i = 0; i < 50 && left > 16; ++i)
	{
		frames(4);
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		d->getVideoMemoryInfo(after);
		left = (long)((s64)(after.Usage - before.Usage) / MB);
	}
	check(left <= 16, "and it is gone again, MB left", left, 0);
	if (video::IVideoDriver* context = d->createDeferredContext())
	{
		check(context->getVideoMemoryInfo(after) && after.Budget, "asked through a deferred context");
		context->drop();
	}
}

static const char* driverName(video::E_DRIVER_TYPE type)
{
	return type == video::EDT_DIRECT3D11 ? "d3d11" : type == video::EDT_DIRECT3D12 ? "d3d12" : "vulkan";
}

// One of the devices that share a texture.
struct SShareSide
{
	IrrlichtDevice* Device;
	video::IVideoDriver* D;
	video::ITexture* Texture = 0;	// the shared one
	video::ITexture* Seen;			// what a draw samples from it
	s32 Flat, Textured;
	Mesh* Quads;					// whole target, one corner darker
	Mesh* Over;						// what it covers
	bool VulkanBeside;

	SShareSide(video::E_DRIVER_TYPE type, bool vulkanBeside) : VulkanBeside(vulkanBeside)
	{
		SIrrlichtCreationParameters params;
		params.DriverType = type;
		params.WindowSize = core::dimension2d<u32>(160, 120);
		params.Bits = 32;
		params.Vsync = false;
		params.DriverMultithreaded = true;
		params.LoggingLevel = ELL_WARNING;
		Device = createDeviceEx(params);
		D = Device ? Device->getVideoDriver() : 0;
		if (!D)
			return;
		video::IGPUProgrammingServices* const gpu = D->getGPUProgrammingServices();
		video::IVertexDescriptor* const standard = D->getVertexDescriptor(0);
		auto material = [&](const char* source)
		{
			return gpu->addHighLevelShaderMaterial(source, "vsMain", video::EVST_VS_4_0, source, "psMain", video::EPST_PS_4_0,
				(const c8*)0, "gsMain", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
		};
		Flat = material(kFlat);
		Textured = material(kTextured);
		Seen = D->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "seen", video::ECF_A8R8G8B8);
		Quads = new Mesh(standard);
		fill(Quads, 0);
		Over = new Mesh(standard);
		fill(Over, 251);
	}
	~SShareSide()
	{
		if (!D)
			return;
		Quads->drop();
		Over->drop();
		validationCheck(D, VulkanBeside);
		Device->drop();
	}
	//! `count` quads over each other, the last one from `color` to its half; in a scene of its own.
	void draw(video::SColor color, u32 count)
	{
		Device->run();
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		D->setRenderTarget(Texture, true, true, video::SColor(255, 1, 2, 3));
		D->setMaterial(flat(Flat));
		for (u32 i = 1; i < count; ++i)
			D->drawMeshBuffer(Over);
		video::S3DVertex* const v = static_cast<video::S3DVertex*>(Quads->getVertexBuffer(0)->getVertices());
		v[0].Color = v[1].Color = v[2].Color = color;
		v[3].Color.set(255, color.getRed() / 2, color.getGreen() / 2, color.getBlue() / 2);
		Quads->setDirty();
		D->drawMeshBuffer(Quads);
		D->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		D->endScene();
	}
	std::vector<u8> bytes()
	{
		std::vector<u8> out;
		const core::dimension2d<u32> size = Texture->getSize();
		const u32 row = size.Width * video::IImage::getBitsPerPixelFromFormat(Texture->getColorFormat()) / 8;
		if (const u8* const p = static_cast<const u8*>(Texture->lock(video::ETLM_READ_ONLY)))
		{
			for (u32 y = 0; y < size.Height; ++y)
				out.insert(out.end(), p + y * Texture->getPitch(), p + y * Texture->getPitch() + row);
			Texture->unlock();
		}
		return out;
	}
	//! Green of the shared texture, as a draw samples it.
	long sampled()
	{
		D->beginScene(true, true, video::SColor(255, 0, 0, 0));
		D->setRenderTarget(Seen, true, true, video::SColor(255, 1, 2, 3));
		video::SMaterial m = flat(Textured);
		m.setTexture(0, Texture);
		D->setMaterial(m);
		D->drawMeshBuffer(Quads);
		D->setRenderTarget((video::ITexture*)0, false, false, video::SColor(0));
		D->endScene();
		return texel(Seen);
	}
};

static void sharedTextureRefusals(SShareSide& s, const video::IVideoDriver::SSharedTexture& given)
{
	using namespace video;
	IVideoDriver* const d = s.D;
	IVideoDriver::SSharedTexture out;
	const core::dimension2d<u32> size(32, 32);
	check(!d->addSharedTexture(size, "depth", ECF_D32, out) && !d->addSharedTexture(size, "blocks", ECF_DXT1, out) &&
		!d->addSharedTexture(size, "16bit", ECF_R5G6B5, out) && !out.Memory, "no shared depth, block-compressed or 16 bit texture");
	check(!d->sendSharedTexture(0) && !d->receiveSharedTexture(0, 0), "no texture");
	check(!d->sendSharedTexture(s.Seen) && !d->receiveSharedTexture(s.Seen, 0), "an ordinary texture");
	d->beginScene(true, true, SColor(255, 0, 0, 0));
	check(!d->sendSharedTexture(s.Texture) && !d->receiveSharedTexture(s.Texture, 0), "not in a scene");
	d->endScene();
	check(!d->openSharedTexture(out, "nothing"), "nothing to open");
	out = given;
	out.Driver = EDT_OPENGL;
	check(!d->openSharedTexture(out, "opengl"), "a driver that can't share");
	out = given;
	out.Memory = 0;
	check(!d->openSharedTexture(out, "noMemory"), "no memory");
	if (IVideoDriver* const context = d->createDeferredContext())
	{
		check(!context->addSharedTexture(size, "deferred", ECF_A8R8G8B8, out) && !context->openSharedTexture(given, "deferredOpen") &&
			!context->sendSharedTexture(s.Texture) && !context->receiveSharedTexture(s.Texture, 0), "not on a deferred context");
		context->drop();
	}
}

//! Tells whether a handle still is what it was: once closed, its number may soon stand for another object.
struct SHandleWatch
{
	SHandleWatch(HANDLE handle) : Handle(handle)
	{
		DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &Copy, 0, FALSE, DUPLICATE_SAME_ACCESS);
	}
	~SHandleWatch() { CloseHandle(Copy); }
	bool isOpen() const
	{
		typedef BOOL (WINAPI *Compare)(HANDLE, HANDLE);
		static const Compare compare = (Compare)GetProcAddress(GetModuleHandleA("kernelbase.dll"), "CompareObjectHandles");
		DWORD flags = 0;
		return GetHandleInformation(Handle, &flags) && (!compare || compare(Handle, Copy));
	}
	const HANDLE Handle;
	HANDLE Copy = 0;
};

static void sharedTextureChecks(video::E_DRIVER_TYPE makerType, video::E_DRIVER_TYPE userType)
{
	using namespace video;
	printf("-- %s makes the texture, %s opens it\n", driverName(makerType), driverName(userType));
	const bool vulkan = makerType == EDT_VULKAN || userType == EDT_VULKAN;
	auto maker = std::make_unique<SShareSide>(makerType, vulkan);
	SShareSide user(userType, vulkan);
	check(maker->D && user.D, "two devices");
	if (!maker->D || !user.D)
		return;
	const core::dimension2d<u32> size(1024, 600);
	IVideoDriver::SSharedTexture shared;
	if (!maker->D->queryFeature(EVDF_SHARED_TEXTURES))
	{
		check(!maker->D->addSharedTexture(size, "shared", ECF_A8R8G8B8, shared) && !shared.Memory, "no shared texture without the feature");
		printf("SKIPPED: %s can't share textures on this device\n", driverName(makerType));
		return;
	}
	maker->Texture = maker->D->addSharedTexture(size, "shared", ECF_A8R8G8B8, shared);
	check(maker->Texture && shared.Memory && shared.Fence && shared.Driver == makerType && shared.Size == size && shared.Format == ECF_A8R8G8B8, "addSharedTexture()");
	if (!maker->Texture)
		return;
	if (makerType == EDT_VULKAN && userType != EDT_VULKAN)
	{
		check(!user.D->openSharedTexture(shared, "shared"), "Direct3D does not open what Vulkan made");
		return;
	}
	if (!user.D->queryFeature(EVDF_SHARED_TEXTURES))
	{
		check(!user.D->openSharedTexture(shared, "shared"), "nothing is opened without the feature");
		printf("SKIPPED: %s can't share textures on this device\n", driverName(userType));
		return;
	}
	user.Texture = user.D->openSharedTexture(shared, "shared");
	check(user.Texture && user.Texture->getSize() == size && user.Texture->getColorFormat() == ECF_A8R8G8B8, "openSharedTexture()");
	if (!user.Texture)
		return;
	sharedTextureRefusals(*maker, shared);
	sharedTextureRefusals(user, shared);

	// Back and forth, each side drawing slowly enough that a copy which does not wait gets an old picture.
	const u32 heavy = 1500, rounds = 4;
	u64 ticket = 0;
	u32 wrongThere = 0, wrongSampled = 0, wrongBack = 0;
	for (u32 i = 0; i < rounds; ++i)
	{
		const u32 green = 60 + i * 10;
		maker->draw(SColor(255, 200, green, 30), heavy);
		ticket = maker->D->sendSharedTexture(maker->Texture, ticket);
		ticket = user.D->receiveSharedTexture(user.Texture, ticket);
		const long seen = user.sampled();
		wrongSampled += seen < (long)green / 2 || seen > (long)green + 1 || seen == 2;
		const std::vector<u8> there = user.bytes(), here = maker->bytes();
		wrongThere += there.empty() || there != here;

		user.draw(SColor(255, 20, green + 5, 220), heavy);
		ticket = user.D->sendSharedTexture(user.Texture, ticket);
		ticket = maker->D->receiveSharedTexture(maker->Texture, ticket);
		const std::vector<u8> back = maker->bytes();
		wrongBack += back.empty() || back != user.bytes() || back == here;
	}
	check(!wrongThere, "what one draws the other gets", wrongThere, 0);
	check(!wrongSampled, "and samples in its draws", wrongSampled, 0);
	check(!wrongBack, "and the way back", wrongBack, 0);
	check(ticket == rounds * 4, "a new ticket for every copy", (long)ticket, rounds * 4);

	// Blue is the first byte of ECF_A8R8G8B8 on every driver.
	{
		const std::vector<u8> bytes = user.bytes();
		const u8* const first = bytes.data() + 4 * (size.Width * 300 + 200);
		check(bytes.size() == size.getArea() * 4 && first[0] > 100 && first[2] < 40, "blue and red in their places", first[0], first[2]);
	}

	// The sender goes on with other pictures without waiting for anyone.
	for (u32 i = 0; i < 5; ++i)
	{
		maker->draw(SColor(255, 10, 100 + i, 30), 1);
		ticket = maker->D->sendSharedTexture(maker->Texture, ticket);
	}
	ticket = user.D->receiveSharedTexture(user.Texture, ticket);
	check(user.bytes() == maker->bytes(), "the last of several");

	// Other formats, two textures at once, one of them sent while the other is on its way.
	const struct { ECOLOR_FORMAT Format; const char* Name; bool Always; } formats[] =
	{
		{ ECF_A8R8G8B8_SRGB, "sRGB", false }, { ECF_R32_UINT, "one integer", false }, { ECF_R10G10B10A2, "10:10:10:2", false },
		{ ECF_R11G11B10F, "11:11:10", false }, { ECF_R16G16B16A16, "four times 16 bit", false },
		{ ECF_A16B16G16R16F, "four halves", true }, { ECF_R32F, "one float", true }, { ECF_R8, "one byte", false },
		{ ECF_G16R16F, "two halves", false }, { ECF_A32B32G32R32F, "four floats", false },
	};
	ITexture* const firstMade = maker->Texture;
	ITexture* const firstOpened = user.Texture;
	for (const auto& f : formats)
	{
		IVideoDriver::SSharedTexture other;
		maker->Texture = maker->D->addSharedTexture(core::dimension2d<u32>(65, 33), f.Name, f.Format, other);
		user.Texture = maker->Texture ? user.D->openSharedTexture(other, f.Name) : 0;
		if (!user.Texture)
		{
			check(!f.Always, f.Name);
			printf("SKIPPED: %s is not shared between %s and %s\n", f.Name, driverName(makerType), driverName(userType));
		}
		else
		{
			std::vector<u8> texels(65 * 33 * IImage::getBitsPerPixelFromFormat(f.Format) / 8);
			for (size_t i = 0; i < texels.size(); ++i)
				texels[i] = (u8)(i % 50 + 1);
			STextureRegion all(0, 0, 65, 33);
			check(maker->D->updateTextureRegion(maker->Texture, all, texels.data()), "filled");
			ticket = maker->D->sendSharedTexture(firstMade, ticket);
			const u64 mine = maker->D->sendSharedTexture(maker->Texture);
			user.D->receiveSharedTexture(user.Texture, mine);
			ticket = user.D->receiveSharedTexture(firstOpened, ticket);
			const std::vector<u8> got = user.bytes();
			check(got == texels && got == maker->bytes(), f.Name);
			user.D->removeTexture(user.Texture);
		}
		if (maker->Texture)
			maker->D->removeTexture(maker->Texture);
	}
	maker->Texture = firstMade;
	user.Texture = firstOpened;

	// The memory outlives the texture that made it, and its device. What is on its way arrives.
	maker->draw(SColor(255, 77, 88, 99), heavy);
	const std::vector<u8> last = maker->bytes();
	maker->draw(SColor(255, 77, 88, 99), heavy);
	ticket = maker->D->sendSharedTexture(maker->Texture, ticket);
	{
		const SHandleWatch memory(shared.Memory), fence(shared.Fence);
		check(memory.isOpen() && fence.isOpen(), "the handles are open while there is the texture");
		maker->D->removeTexture(maker->Texture);
		ticket = user.D->receiveSharedTexture(user.Texture, ticket);
		check(user.bytes() == last, "the texture was removed right after it was sent");
		check(!memory.isOpen() && !fence.isOpen(), "which closed its handles");
	}
	maker.reset();
	user.draw(SColor(255, 5, 6, 7), 3);
	ticket = user.D->receiveSharedTexture(user.Texture, ticket);
	check(ticket && user.bytes() == last, "and the memory is still there without the first device");
	user.D->removeTexture(user.Texture);
	user.Texture = 0;
	user.draw(SColor(255, 1, 1, 1), 1);
}

static void sharingChecks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(160, 120);
	params.Bits = 32;
	params.Vsync = false;
	params.DriverMultithreaded = true;
	params.LoggingLevel = ELL_WARNING;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	memoryChecks(device);
	validationCheck(d);
	device->drop();

	const video::E_DRIVER_TYPE all[3] = { video::EDT_DIRECT3D11, video::EDT_DIRECT3D12, video::EDT_VULKAN };
	for (const video::E_DRIVER_TYPE other : all)
	{
		sharedTextureChecks(type, other);
		if (other != type)
			sharedTextureChecks(other, type);
	}
}
