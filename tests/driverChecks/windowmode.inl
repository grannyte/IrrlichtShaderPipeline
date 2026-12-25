// IrrlichtDevice::setWindowMode(): windowed, borderless and fullscreen, live. Changes the display mode for a moment.
static void windowModeChecks(video::E_DRIVER_TYPE type)
{
	auto screen = [] { DEVMODEA m = {}; m.dmSize = sizeof(m); EnumDisplaySettingsA(0, ENUM_CURRENT_SETTINGS, &m); return core::dimension2d<u32>(m.dmPelsWidth, m.dmPelsHeight); };
	const core::dimension2d<u32> desktop = screen();
	core::dimension2d<u32> other(0, 0);
	DEVMODEA mode = {};
	mode.dmSize = sizeof(mode);
	for (DWORD i = 0; EnumDisplaySettingsA(0, i, &mode); ++i)
		if (mode.dmBitsPerPel == 32 && mode.dmPelsWidth < desktop.Width && mode.dmPelsWidth > other.Width && mode.dmPelsHeight >= 600)
			other = core::dimension2d<u32>(mode.dmPelsWidth, mode.dmPelsHeight);
	if (!other.Width) // a display with one mode: the request has to be refused cleanly
		other = core::dimension2d<u32>(1280, 720);
	printf("INFO: desktop %ux%u, other mode %ux%u\n", desktop.Width, desktop.Height, other.Width, other.Height);

	for (u32 start = 0; start < 2; ++start) // created windowed, then created borderless
	{
		SIrrlichtCreationParameters params;
		params.DriverType = type;
		params.WindowSize = core::dimension2d<u32>(400, 300);
		params.WindowMode = start ? EWM_BORDERLESS_FULLSCREEN : EWM_WINDOWED;
		params.LoggingLevel = ELL_WARNING;
		IrrlichtDevice* device = createDeviceEx(params);
		check(device != 0, start ? "device created borderless" : "device created windowed");
		if (!device)
			return;
		HWND window = FindWindowA("CIrrDeviceWin32", uniqueCaption(device));
		video::IVideoDriver* d = device->getVideoDriver();
		u32 step = 0;
		auto rect = [&] { RECT r = {}; GetWindowRect(window, &r); return core::rect<s32>(r.left, r.top, r.right, r.bottom); };
		// Frames in the present mode: the back buffer has the size of the client area, and holds the picture.
		auto frames = [&](const char* what, const core::dimension2d<u32>& want)
		{
			bool ok = true;
			for (u32 i = 0; i < 4; ++i)
			{
				device->run();
				ok = d->beginScene(true, true, video::SColor(255, 20, 40, 20)) && ok;
				d->draw2DRectangle(video::SColor(255, 90, 180, 90), core::rect<s32>(0, 0, (s32)want.Width / 2, (s32)want.Height));
				ok = d->endScene() && ok;
			}
			RECT client = {};
			GetClientRect(window, &client);
			check(ok && client.right == (LONG)want.Width && client.bottom == (LONG)want.Height, what, client.right, want.Width);
			check(d->getScreenSize() == want, "  the driver has that size", d->getScreenSize().Width, want.Width);
			video::IImage* shot = d->createScreenShot();
			check(shot && shot->getDimension() == want && close(shot->getPixel(want.Width / 4, want.Height / 2).getGreen(), 180) &&
				close(shot->getPixel(want.Width * 3 / 4, want.Height / 2).getGreen(), 40), "  and draws all of it",
				shot ? shot->getDimension().Width : 0, want.Width);
			if (shot)
			{
				const video::SColor l = shot->getPixel(want.Width / 4, want.Height / 2), r = shot->getPixel(want.Width * 3 / 4, want.Height / 2);
				printf("INFO:   %s: left %08x right %08x\n", what, l.color, r.color);
				shot->drop();
			}
			++step;
		};
		const core::rect<s32> whole(0, 0, desktop.Width, desktop.Height);
		core::rect<s32> placed;
		if (!start)
		{
			frames("windowed", core::dimension2d<u32>(400, 300));
			SetWindowPos(window, 0, 120, 90, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
			placed = rect();
			check(device->setWindowMode(EWM_BORDERLESS_FULLSCREEN, core::dimension2d<u32>(0, 0)), "to borderless");
		}
		check(device->getWindowMode() == EWM_BORDERLESS_FULLSCREEN && rect() == whole, "borderless covers the monitor", rect().getWidth(), desktop.Width);
		check(!(GetWindowLongPtrA(window, GWL_STYLE) & WS_CAPTION), "without a caption");
		frames("borderless", desktop);
		if (!start)
		{
			check(device->setWindowMode(EWM_WINDOWED, core::dimension2d<u32>(0, 0)) && device->getWindowMode() == EWM_WINDOWED, "back to a window");
			const core::rect<s32> now = rect();
			check(now.UpperLeftCorner == placed.UpperLeftCorner, "where it was", now.UpperLeftCorner.X, placed.UpperLeftCorner.X);
			RECT client = {};
			GetClientRect(window, &client);
			frames("windowed again", core::dimension2d<u32>(client.right, client.bottom));
			check(client.right == 400 && client.bottom == 300, "with the size it had", client.right, 400);
		}
		if (other.Width)
		{
			const bool taken = device->setWindowMode(EWM_FULLSCREEN, other);
			printf("INFO: mode change %s\n", taken ? "accepted" : "refused by the display");
			if (taken)
			{
				check(screen() == other && device->getWindowMode() == EWM_FULLSCREEN, "the display changed mode", screen().Width, other.Width);
				frames("fullscreen", other);
			}
			else
			{
				check(device->getWindowMode() == EWM_BORDERLESS_FULLSCREEN && screen() == desktop, "stays borderless at the desktop's mode");
				frames("borderless instead", desktop);
			}
			check(device->setWindowMode(EWM_WINDOWED, core::dimension2d<u32>(500, 350)), "to a window of another size");
			check(screen() == desktop, "the desktop mode is back", screen().Width, desktop.Width);
			frames("windowed, 500x350", core::dimension2d<u32>(500, 350));
			if (taken)
			{
				device->setWindowMode(EWM_FULLSCREEN, other);
				frames("fullscreen, then closed", other);
			}
		}
		validationCheck(d);
		device->drop();
		check(screen() == desktop, "the desktop mode after closing", screen().Width, desktop.Width);
	}
}
