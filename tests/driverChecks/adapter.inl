// SIrrlichtCreationParameters::DisplayAdapter on the D3D drivers, the software adapter included.
#include <dxgi.h>
#pragma comment(lib, "dxgi.lib")
static void adapterChecks(video::E_DRIVER_TYPE type)
{
	if (type == video::EDT_VULKAN)
		return;
	IDXGIFactory1* factory = 0;
	if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&factory)))
		return;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(96, 64);
	params.AntiAlias = 4;
	bool software = false;
	IDXGIAdapter1* adapter = 0;
	u32 count = 0;
	for (; factory->EnumAdapters1(count, &adapter) == S_OK; ++count)
	{
		DXGI_ADAPTER_DESC1 desc;
		adapter->GetDesc1(&desc);
		adapter->Release();
		printf("INFO: adapter %u: %ls%s\n", count, desc.Description, desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE ? " (software)" : "");
		const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
		if (!count || (count > 1 && !isSoftware) || (software && isSoftware))
			continue;
		software = software || isSoftware;
		params.DisplayAdapter = count;
		IrrlichtDevice* device = createDeviceEx(params);
		check(device != 0, "device on a numbered adapter", count, count);
		if (!device)
			continue;
		video::IVideoDriver* d = device->getVideoDriver();
		device->run();
		d->beginScene(true, true, video::SColor(255, 20, 40, 60));
		d->draw2DRectangle(video::SColor(255, 200, 100, 200), core::rect<s32>(10, 10, 40, 40));
		check(d->endScene(), "frame on a numbered adapter");
		if (video::IImage* shot = d->createScreenShot())
		{
			const video::SColor in = shot->getPixel(20, 20), out = shot->getPixel(60, 20);
			check(close(in.getRed(), 200) && close(in.getGreen(), 100) && close(out.getBlue(), 60), "picture of a numbered adapter", in.getRed(), 200);
			shot->drop();
		}
		else
			check(false, "screenshot on a numbered adapter");
		device->drop();
	}
	factory->Release();
	params.DisplayAdapter = 99;
	IrrlichtDevice* none = createDeviceEx(params);
	check(none == 0, "no device on an adapter that does not exist");
	if (none)
		none->drop();
}

// A multisampled default target through a resize and an sRGB back buffer.
#include <d3d12.h>
#include <d3d12sdklayers.h>
static void validationCheck(video::IVideoDriver* d)
{
	ID3D12InfoQueue* queue = 0;
	if (d->getDriverType() != video::EDT_DIRECT3D12 ||
		FAILED(static_cast<ID3D12Device*>(d->getExposedVideoData().D3D12.D3DDev12)->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&queue)))
		return;
	u32 errors = 0;
	for (UINT64 i = 0; i < queue->GetNumStoredMessages(); ++i)
	{
		SIZE_T bytes = 0;
		queue->GetMessage(i, 0, &bytes);
		std::vector<char> storage(bytes);
		D3D12_MESSAGE* message = (D3D12_MESSAGE*)storage.data();
		if (FAILED(queue->GetMessage(i, message, &bytes)) || message->Severity > D3D12_MESSAGE_SEVERITY_WARNING || strstr(message->pDescription, "Ignoring InitialState"))
			continue;
		if (++errors <= 10)
			printf("D3D12 validation: %s\n", message->pDescription);
	}
	check(!errors, "no D3D12 validation message", errors, 0);
	queue->Release();
}
//! A caption of this process alone: the harnesses of the other drivers run at the same time.
static const char* uniqueCaption(IrrlichtDevice* device)
{
	static char caption[64];
	sprintf_s(caption, "irrlicht check %lu", GetCurrentProcessId());
	device->setWindowCaption(core::stringw(caption).c_str());
	return caption;
}
static void multisampledTargetChecks(video::E_DRIVER_TYPE type)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(200, 100);
	params.AntiAlias = 4;
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device with AntiAlias = 4");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	const video::S3DVertex slope[3] = { corner<video::S3DVertex>(0, 0, 200), corner<video::S3DVertex>(80, 7, 200), corner<video::S3DVertex>(0, 60, 200) };
	const char* const caption = uniqueCaption(device);
	auto window = [&](video::IVideoDriver* driver)
	{
		const video::SExposedVideoData& data = driver->getExposedVideoData();
		return type == video::EDT_DIRECT3D12 ? data.D3D12.HWnd : type == video::EDT_DIRECT3D11 ? data.D3D11.HWnd : (void*)FindWindowA(0, caption);
	};
	RECT client = {}, whole = {};
	GetClientRect((HWND)window(d), &client);
	GetWindowRect((HWND)window(d), &whole);
	const int frameWidth = whole.right - whole.left - client.right, frameHeight = whole.bottom - whole.top - client.bottom;
	video::SMaterial plain;
	for (u32 step = 0; step < 3; ++step)
	{
		core::dimension2d<u32> want(200, 100);
		if (step == 1)
			SetWindowPos((HWND)window(d), 0, 0, 0, 240 + frameWidth, 140 + frameHeight, SWP_NOMOVE | SWP_NOZORDER);
		const bool srgb = step == 2 && d->setSwapchainColorSpace(irr::ESCS_SRGB_LINEAR);
		if (step)
			want = core::dimension2d<u32>(240, 140);
		for (u32 i = 0; i < 3; ++i)
		{
			device->run();
			d->beginScene(true, true, video::SColor(255, 0, 0, 0));
			if (type == video::EDT_DIRECT3D11)
				d->draw2DRectangle(video::SColor(255, 200, 200, 200), core::rect<s32>(0, 0, 40, 40));
			else
			{
				d->setMaterial(plain);
				d->draw2DVertexPrimitiveList(slope, 3, 0, 1, video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_16BIT);
			}
			check(d->endScene(), "endScene with AntiAlias = 4");
		}
		u32 greys = 0;
		long inside = -1;
		core::dimension2d<u32> size;
		if (video::IImage* shot = d->createScreenShot())
		{
			size = shot->getDimension();
			inside = shot->getPixel(10, 20).getGreen();
			for (u32 y = 0; y < size.Height; ++y)
				for (u32 x = 0; x < size.Width; ++x)
				{
					const long g = shot->getPixel(x, y).getGreen();
					greys += g > 5 && g < inside - 5;
				}
			shot->drop();
		}
		const long level = srgb ? 229 : 200; // 200 written as linear light
		check(size == want && close(inside, level), step == 0 ? "multisampled default target" : step == 1 ? "after a resize" : "with an sRGB back buffer", inside, level);
		if (type != video::EDT_DIRECT3D11)
			check(greys > 40, "its edges are smooth", greys, 40);
	}
	validationCheck(d);
	device->drop();
}
