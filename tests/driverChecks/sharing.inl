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
}
