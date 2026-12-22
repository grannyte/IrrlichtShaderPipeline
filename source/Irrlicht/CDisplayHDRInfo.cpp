// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CDisplayHDRInfo.h"

#ifdef _IRR_WINDOWS_API_

#if defined(_IRR_COMPILE_WITH_DIRECT3D_11_) || defined(_IRR_COMPILE_WITH_DIRECT3D_12_)
#define _IRR_HAS_DXGI_1_6_
#include <dxgi1_6.h>
#endif

#include <vector>
#include <wchar.h>

namespace irr
{
namespace
{
	//! How long a change the system does not announce, such as the SDR white level, can go unnoticed.
	const ULONGLONG RefreshIntervalMs = 1000;

#ifdef _IRR_HAS_DXGI_1_6_
	//! Colour space in use and luminance range, from the DXGI output driving the monitor.
	bool readDXGIOutput(IDXGIFactory1* factory, HMONITOR monitor, video::SDisplayColorInfo& info)
	{
		bool found = false;
		IDXGIAdapter1* adapter = NULL;
		for (UINT a = 0; !found && factory->EnumAdapters1(a, &adapter) == S_OK; ++a)
		{
			IDXGIOutput* output = NULL;
			for (UINT o = 0; !found && adapter->EnumOutputs(o, &output) == S_OK; ++o)
			{
				IDXGIOutput6* output6 = NULL;
				DXGI_OUTPUT_DESC1 desc = {};
				if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))))
				{
					if (SUCCEEDED(output6->GetDesc1(&desc)) && desc.Monitor == monitor)
					{
						found = true;
						info.HdrActive = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
						info.MinLuminance = desc.MinLuminance;
						info.MaxLuminance = desc.MaxLuminance;
						info.MaxFullFrameLuminance = desc.MaxFullFrameLuminance;
					}
					output6->Release();
				}
				output->Release();
			}
			adapter->Release();
		}
		return found;
	}
#endif

	//! HDR capability and SDR white level, from the display configuration path showing the monitor.
	/** \param advancedColor Whether HDR or another advanced colour mode is switched on. */
	bool readDisplayConfig(HMONITOR monitor, video::SDisplayColorInfo& info, bool& advancedColor)
	{
		MONITORINFOEXW monitorInfo = {};
		monitorInfo.cbSize = sizeof(monitorInfo);
		if (!GetMonitorInfoW(monitor, &monitorInfo))
			return false;

		std::vector<DISPLAYCONFIG_PATH_INFO> paths;
		std::vector<DISPLAYCONFIG_MODE_INFO> modes;
		LONG result = ERROR_INSUFFICIENT_BUFFER;
		// The configuration can grow between the two calls.
		for (u32 attempt = 0; attempt < 3 && result == ERROR_INSUFFICIENT_BUFFER; ++attempt)
		{
			UINT32 pathCount = 0, modeCount = 0;
			result = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
			if (result != ERROR_SUCCESS)
				return false;
			paths.resize(pathCount);
			modes.resize(modeCount);
			result = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), NULL);
			if (result == ERROR_SUCCESS)
				paths.resize(pathCount);
		}
		if (result != ERROR_SUCCESS)
			return false;

		for (size_t i = 0; i < paths.size(); ++i)
		{
			DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
			source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
			source.header.size = sizeof(source);
			source.header.adapterId = paths[i].sourceInfo.adapterId;
			source.header.id = paths[i].sourceInfo.id;
			if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
				wcscmp(source.viewGdiDeviceName, monitorInfo.szDevice) != 0)
				continue;

			DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color = {};
			color.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
			color.header.size = sizeof(color);
			color.header.adapterId = paths[i].targetInfo.adapterId;
			color.header.id = paths[i].targetInfo.id;
			if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS)
			{
				info.HdrSupported = color.advancedColorSupported && !color.advancedColorForceDisabled;
				advancedColor = color.advancedColorEnabled != 0;
			}
#if defined(NTDDI_WIN11_GE) && NTDDI_VERSION >= NTDDI_WIN11_GE
			// "Advanced colour" above includes wide gamut SDR displays; Windows 11 24H2 tells them apart.
			DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 color2 = {};
			color2.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
			color2.header.size = sizeof(color2);
			color2.header.adapterId = paths[i].targetInfo.adapterId;
			color2.header.id = paths[i].targetInfo.id;
			if (DisplayConfigGetDeviceInfo(&color2.header) == ERROR_SUCCESS)
				info.HdrSupported = color2.highDynamicRangeSupported != 0;
#endif

			DISPLAYCONFIG_SDR_WHITE_LEVEL white = {};
			white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
			white.header.size = sizeof(white);
			white.header.adapterId = paths[i].targetInfo.adapterId;
			white.header.id = paths[i].targetInfo.id;
			// In thousandths of 80 nits.
			if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel)
				info.SdrWhiteLuminance = white.SDRWhiteLevel / 1000.f * 80.f;
			return true;
		}
		return false;
	}
} // end anonymous namespace

	CDisplayHDRInfo::~CDisplayHDRInfo()
	{
#ifdef _IRR_HAS_DXGI_1_6_
		if (Factory)
			Factory->Release();
#endif
		if (Library)
			FreeLibrary(Library);
	}

	bool CDisplayHDRInfo::isFactoryCurrent() const
	{
#ifdef _IRR_HAS_DXGI_1_6_
		// Without a factory only the refresh interval is left, there is nothing to ask.
		return !Factory || Factory->IsCurrent();
#else
		return true;
#endif
	}

	void CDisplayHDRInfo::recreateFactory()
	{
#ifdef _IRR_HAS_DXGI_1_6_
		if (Factory)
			Factory->Release();
		Factory = NULL;

		if (!Library)
			Library = LoadLibraryW(L"dxgi.dll");
		if (!Library)
			return;
		typedef HRESULT(WINAPI * CreateFactoryFunc)(REFIID, void**);
		const CreateFactoryFunc createFactory =
			reinterpret_cast<CreateFactoryFunc>(GetProcAddress(Library, "CreateDXGIFactory1"));
		if (!createFactory || FAILED(createFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&Factory))))
			Factory = NULL;
#endif
	}

	void CDisplayHDRInfo::refresh(HMONITOR monitor)
	{
		Info = video::SDisplayColorInfo();
		bool advancedColor = false;
		Known = readDisplayConfig(monitor, Info, advancedColor);

#ifdef _IRR_HAS_DXGI_1_6_
		// The display configuration can show HDR being switched when that did not outdate the factory.
		const bool switched = monitor == Monitor && advancedColor != AdvancedColor;
		const bool outdated = !Factory || !Factory->IsCurrent() || switched;
		if (outdated)
			recreateFactory();
		if (outdated || monitor != Monitor)
		{
			Output = video::SDisplayColorInfo();
			OutputKnown = Factory && readDXGIOutput(Factory, monitor, Output);
		}
#endif
		if (OutputKnown)
		{
			Info.HdrActive = Output.HdrActive;
			Info.MinLuminance = Output.MinLuminance;
			Info.MaxLuminance = Output.MaxLuminance;
			Info.MaxFullFrameLuminance = Output.MaxFullFrameLuminance;
			Known = true;
		}
		if (Info.HdrActive)
			Info.HdrSupported = true;
		else
			Info.SdrWhiteLuminance = 80.f; // the compositor maps scRGB 1.0 to SDR white

		Monitor = monitor;
		AdvancedColor = advancedColor;
		RefreshTime = GetTickCount64();
	}

	bool CDisplayHDRInfo::get(HWND window, video::SDisplayColorInfo& info)
	{
		info = video::SDisplayColorInfo();
		const HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : NULL;
		if (!monitor)
			return false;

		std::lock_guard<std::mutex> lock(Mutex);
		if (monitor != Monitor || !isFactoryCurrent() || GetTickCount64() - RefreshTime >= RefreshIntervalMs)
			refresh(monitor);
		info = Info;
		return Known;
	}

} // end namespace irr

#endif // _IRR_WINDOWS_API_
