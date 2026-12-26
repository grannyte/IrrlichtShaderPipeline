// Compiled shaders kept between two runs, counted by IVideoDriver::getShaderCompileStatistics().
static const char* kTwoEntries =
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(16, 1, 1)] void one(uint3 id : SV_DispatchThreadID) { data[id.x] += 1; }\n"
	"[numthreads(16, 1, 1)] void two(uint3 id : SV_DispatchThreadID) { data[id.x] += 2; }\n";
static const char* kIncludes =
	"#include \"driverChecksCache.hlsli\"\n"
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { data[id.x] += AMOUNT; }\n";
static const char* kThreads =
	"RWStructuredBuffer<uint> data : register(u0);\n"
	"[numthreads(16, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { for (uint i = 0; i < 64; ++i) data[id.x] = data[id.x] * 77 + i; }\n";

static void writeInclude(const std::filesystem::path& path, const char* text)
{
	std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

enum E_SHADER_CACHE_RUN { ESCR_FIRST, ESCR_SAVED, ESCR_VERIFY, ESCR_DAMAGED, ESCR_NO_FOLDER, ESCR_ALONE_FIRST, ESCR_ALONE_SAVED };

static void shaderCacheRun(video::E_DRIVER_TYPE type, const std::filesystem::path& directory, const std::filesystem::path& include,
	E_SHADER_CACHE_RUN run)
{
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.Bits = 32;
	params.LoggingLevel = ELL_WARNING;
	params.VerifyShaderCache = run == ESCR_VERIFY;
	params.CacheShadersOnly = run == ESCR_ALONE_FIRST || run == ESCR_ALONE_SAVED;
	params.PreferShaderModel6 = getenv("IRR_TEST_SM6") != 0;
	const bool refusedTwice = type == video::EDT_DIRECT3D12 && params.PreferShaderModel6; // FXC gets what DXC refuses
	const bool dxc = type == video::EDT_VULKAN || refusedTwice;
	const std::u8string utf8 = directory.u8string();
	if (run != ESCR_NO_FOLDER)
		params.PipelineCacheDirectory = reinterpret_cast<const c8*>(utf8.c_str());
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device with a shader cache");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	video::SShaderCompileStatistics before = d->getShaderCompileStatistics();
	// What the first run is to compile and to load. With all of it saved everything is loaded, and
	// without a folder or with VerifyShaderCache everything is compiled.
	auto expect = [&](const char* what, u32 compiled, u32 loaded, const std::function<void()>& act)
	{
		if (run == ESCR_SAVED || run == ESCR_ALONE_SAVED)
		{
			loaded += compiled;
			compiled = 0;
		}
		else if (run == ESCR_VERIFY || run == ESCR_NO_FOLDER)
		{
			compiled += loaded;
			loaded = 0;
		}
		act();
		const video::SShaderCompileStatistics now = d->getShaderCompileStatistics();
		const u32 newCompiled = now.Compiled - before.Compiled, newLoaded = now.Loaded - before.Loaded;
		check(newCompiled == compiled && newLoaded == loaded, what, newCompiled * 100 + newLoaded, compiled * 100 + loaded);
		before = now;
	};
	auto compute = [&](const char* source, const char* entry = "main", video::E_COMPUTE_SHADER_TYPE profile = video::ECST_CS_5_0)
	{
		const s32 material = gpu->addComputeShader(source, entry, profile, 0);
		check(material >= 0, "shader through the cache", material, 0);
	};

	expect("a compute shader", 1, 0, [&] { compute(kAdd); });
	expect("the same again", 0, 1, [&] { compute(kAdd); });
	expect("two entry points of one source", 2, 0, [&] { compute(kTwoEntries, "one"); compute(kTwoEntries, "two"); });
	expect("two graphics stages", 2, 0, [&]
	{
		check(gpu->addHighLevelShaderMaterial(kFlat, "vsMain", video::EVST_VS_5_0, kFlat, "psMain", video::EPST_PS_5_0,
			(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0,
			video::EGSL_DEFAULT) >= 0, "material through the cache");
	});
	if (!dxc) // which has one profile for both
		expect("another profile of the vertex stage", 1, 1, [&]
		{
			check(gpu->addHighLevelShaderMaterial(kFlat, "vsMain", video::EVST_VS_4_0, kFlat, "psMain", video::EPST_PS_5_0,
				(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0,
				video::EGSL_DEFAULT) >= 0, "material with another profile");
		});

	writeInclude(include, "#define AMOUNT 3\n");
	expect("a shader with an include", 1, 0, [&] { compute(kIncludes); });
	writeInclude(include, "#define AMOUNT 4\n");
	expect("its include changed, the size did not", 1, 0, [&] { compute(kIncludes); });
	writeInclude(include, "#define AMOUNT 3\n");
	expect("and changed back", 0, 1, [&] { compute(kIncludes); });

	std::error_code error;
	std::filesystem::remove(include, error);
	const s32 missing = gpu->addComputeShader(kIncludes, "main", video::ECST_CS_5_0, 0);
	check(missing < 0, "a missing include is an error, saved code or not", missing, -1);
	before = d->getShaderCompileStatistics();

	expect("one source from eight threads", 1, 7, [&]
	{
		std::vector<std::thread> threads;
		std::atomic<u32> failed(0);
		for (u32 i = 0; i < 8; ++i)
			threads.emplace_back([&] { if (gpu->addComputeShader(kThreads, "main", video::ECST_CS_5_0, 0) < 0) ++failed; });
		for (std::thread& thread : threads)
			thread.join();
		check(!failed, "every thread got it", failed, 0);
	});

	const video::SShaderCompileStatistics total = d->getShaderCompileStatistics();
	printf("INFO: shader cache run %d: %u compiled, %u loaded\n", (int)run, total.Compiled, total.Loaded);
	if (run == ESCR_SAVED || run == ESCR_ALONE_SAVED) // built-in shaders included
		check(total.Compiled == (refusedTwice ? 2 : 1), "second run compiles only the shader without its include", total.Compiled, refusedTwice ? 2 : 1);
	check(!total.Mismatched, "the compiler gives what was saved", total.Mismatched, 0);
	device->drop();
}

//! Names, sizes and dates of the pipeline files in a folder.
static std::string listFiles(const std::filesystem::path& directory)
{
	std::vector<std::string> lines;
	std::error_code error;
	for (const std::filesystem::directory_entry& file : std::filesystem::directory_iterator(directory, error))
		if (file.is_regular_file())
			lines.push_back(file.path().filename().string() + ' ' + std::to_string(file.file_size()) + ' '
				+ std::to_string(file.last_write_time().time_since_epoch().count()) + '\n');
	std::sort(lines.begin(), lines.end());
	std::string all;
	for (const std::string& line : lines)
		all += line;
	return all;
}

static void shaderCacheChecks(video::E_DRIVER_TYPE type)
{
	namespace fs = std::filesystem;
	const fs::path directory = fs::current_path() / (std::wstring(L"cache-\u00e9t\u00e9-\u65e5-") + std::to_wstring((int)type));
	const fs::path media = fs::current_path() / "media", include = media / "shaders" / "driverChecksCache.hlsli";
	std::error_code error;
	fs::remove_all(directory, error);
	fs::create_directories(include.parent_path(), error);
	const auto t0 = std::chrono::steady_clock::now();
	shaderCacheRun(type, directory, include, ESCR_FIRST);
	shaderCacheRun(type, directory, include, ESCR_SAVED);
	shaderCacheRun(type, directory, include, ESCR_VERIFY);
	const std::string pipelines = listFiles(directory);
	check(pipelines.empty() == (type == video::EDT_DIRECT3D11), "the pipelines have a file of their own");
	shaderCacheRun(type, directory, include, ESCR_ALONE_SAVED);
	check(listFiles(directory) == pipelines, "a run for shaders only leaves it alone");
	const fs::path alone = directory / "alone";
	shaderCacheRun(type, alone, include, ESCR_ALONE_FIRST);
	shaderCacheRun(type, alone, include, ESCR_ALONE_SAVED);
	check(listFiles(alone).empty(), "and makes none");
	u32 files = 0, others = 0;
	for (const fs::directory_entry& file : fs::directory_iterator(directory / "shaders", error))
	{
		if (file.path().extension() != ".shader")
		{
			++others;
			continue;
		}
		++files;
		std::fstream stream(file.path(), std::ios::binary | std::ios::in | std::ios::out);
		stream.seekp((std::streamoff)file.file_size() / 2);
		stream.put('\x5a');
		stream.put('\xa5');
	}
	check(files >= 7 && !others, "a file for each shader, no temporary left", files, 7);
	shaderCacheRun(type, directory, include, ESCR_DAMAGED);
	shaderCacheRun(type, directory, include, ESCR_NO_FOLDER);
	// Of media only the folders that are empty.
	fs::remove(include, error);
	fs::remove(include.parent_path(), error);
	fs::remove(media, error);
	fs::remove_all(directory, error);
	printf("INFO: shader cache runs %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}
