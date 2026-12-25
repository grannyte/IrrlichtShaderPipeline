// Pipelines kept between two runs, primitive counting and debug events.
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include "CPipelineCacheFile.h"
struct SCacheLog : public IEventReceiver
{
	std::mutex Lock;
	std::string Text;
	virtual bool OnEvent(const SEvent& event)
	{
		if (event.EventType != EET_LOG_TEXT_EVENT)
			return false;
		std::lock_guard<std::mutex> lock(Lock);
		Text += event.LogEvent.Text;
		Text += "\n";
		return true;
	}
	long times(const char* text)
	{
		std::lock_guard<std::mutex> lock(Lock);
		long found = 0;
		for (size_t at = Text.find(text); at != std::string::npos; at = Text.find(text, at + 1))
			++found;
		return found;
	}
	long number(const char* after, const char* before = 0)
	{
		const size_t at = Text.find(after);
		if (at == std::string::npos)
			return -1;
		const std::string line = Text.substr(at + strlen(after), Text.find('\n', at) - at - strlen(after));
		if (!before)
			return atol(line.c_str());
		size_t end = line.find(before);
		if (end == std::string::npos)
			return -1;
		while (end && line[end - 1] == ' ') --end;
		size_t start = end;
		while (start && line[start - 1] >= '0' && line[start - 1] <= '9') --start;
		return atol(line.c_str() + start);
	}
};

//! What was in the folder when a device of cacheRun() started.
enum E_CACHE_RUN { ECR_FIRST, ECR_SECOND, ECR_DAMAGED, ECR_REFUSED };

//! Until the background threads have nothing left to do.
static bool waitForPipelines(video::IVideoDriver* d)
{
	for (u32 i = 0; i < 2000 && d->getPipelineCacheStatistics().Pending; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	return !d->getPipelineCacheStatistics().Pending;
}

static void cacheRun(video::E_DRIVER_TYPE type, const std::string& directory, E_CACHE_RUN run)
{
	const bool pipelines = type != video::EDT_DIRECT3D11;
	SCacheLog log;
	SIrrlichtCreationParameters params;
	params.DriverType = type;
	params.WindowSize = core::dimension2d<u32>(64, 64);
	params.Bits = 32;
	params.LoggingLevel = ELL_INFORMATION;
	params.EventReceiver = &log;
	params.PipelineCacheDirectory = directory.c_str();
	IrrlichtDevice* device = createDeviceEx(params);
	check(device != 0, "device with a pipeline cache");
	if (!device)
		return;
	video::IVideoDriver* d = device->getVideoDriver();
	video::IGPUProgrammingServices* gpu = d->getGPUProgrammingServices();
	SAmount* cb = new SAmount();
	const s32 mat = gpu->addHighLevelShaderMaterial(kFlat, "vsMain", video::EVST_VS_5_0, kFlat, "psMain", video::EPST_PS_5_0,
		(const c8*)0, "main", video::EGST_GS_4_0, scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, 0, video::EMT_SOLID, 0, 0, video::EGSL_DEFAULT);
	const s32 addMat = gpu->addComputeShader(kAdd, "main", video::ECST_CS_5_0, cb);
	cb->drop();
	check(waitForPipelines(d), "the background comes to an end");
	const video::SPipelineCacheStatistics before = d->getPipelineCacheStatistics();
	if (run == ECR_SECOND || run == ECR_REFUSED)
		check(before.Prepared >= 3u * pipelines && before.Prepared == before.Compiled + before.Loaded, "what the first run drew with is ready before the first draw", before.Prepared, 3);
	else
		check(before.Prepared == 1u * pipelines, "a compute shader has its pipeline right away", before.Prepared, 1);
	scene::ComputeBuffer<u32>* buffer = new scene::ComputeBuffer<u32>();
	buffer->setBufferFlags(video::EHBF_COMPUTE_STRUCTURED);
	buffer->setHardwareMappingHint(scene::EHM_DYNAMIC);
	buffer->set_used(16);
	for (u32 i = 0; i < 16; ++i)
		buffer->SetElement(i, 5);
	video::ITexture* target = d->addRenderTargetTexture(core::dimension2d<u32>(32, 32), "cacheOut", video::ECF_A8R8G8B8);
	Mesh *quad = new Mesh(d->getVertexDescriptor(0)), *loose = new Mesh(d->getVertexDescriptor(0));
	fill(quad, 90);
	fill(loose, 90);
	loose->getIndexBuffer()->clear();
	d->beginDebugEvent("outside a scene");
	d->endDebugEvent();
	d->endDebugEvent();
	check(d->beginScene(true, true, video::SColor(255, 0, 0, 0)), "beginScene (debug events)");
	d->beginDebugEvent("frame");
	gAmount = 7;
	d->setMaterial(flat(addMat));
	d->bindComputeBuffer(0, buffer, video::EHBT_COMPUTE);
	d->dispatchComputeShaderBound(core::vector3d<u32>(1, 1, 1));
	d->unbindComputeResources();
	d->setRenderTarget(target, true, true, video::SColor(255, 0, 0, 0));
	d->beginDebugEvent("pass");
	d->setMaterial(flat(mat));
	d->drawMeshBuffer(quad);
	d->drawMeshBuffer(quad);
	d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(255, 0, 0, 0));
	const long grey = texel(target);
	d->setRenderTarget(target, false, true, video::SColor(255, 0, 0, 0));
	d->setMaterial(flat(video::EMT_SOLID));
	if (type != video::EDT_DIRECT3D11) // it takes a mesh without indices for a stream output capture
		d->drawMeshBuffer(loose); // four vertices: one triangle
	d->setRenderTarget((video::ITexture*)0, false, false, video::SColor(255, 0, 0, 0));
	printf("INFO: built-in material without a texture gives %ld\n", texel(target));
	d->endDebugEvent();
	d->endDebugEvent();
	if (type == video::EDT_VULKAN)
	{
		d->endDebugEvent();						// one too many
		d->beginDebugEvent("never closed");
	}
	check(d->endScene(), "endScene (debug events)");
	check(close(grey, 90), "drawn through the pipeline cache", grey, 90);
	const u32 primitives = type == video::EDT_DIRECT3D11 ? 4 : 5;
	check(d->getPrimitiveCountDrawn() == primitives, "primitives of the frame", d->getPrimitiveCountDrawn(), primitives);
	buffer->downloadFromGPU();
	check(buffer->getElement(3) == 12, "dispatched through the pipeline cache", buffer->getElement(3), 12);
	quad->drop();
	loose->drop();
	buffer->drop();
	std::error_code error;
	const auto countFiles = [&]
	{
		u32 files = 0;
		for (const auto& file : std::filesystem::directory_iterator(directory, error))
			files += file.is_regular_file() && file.file_size() > 0;
		return files;
	};
	if (run == ECR_FIRST)
	{
		check(countFiles() == 0, "nothing is written while drawing", countFiles(), 0);
		d->savePipelineCache();
		check(waitForPipelines(d) && countFiles() == (u32)pipelines, "savePipelineCache writes the file", countFiles(), pipelines);
	}
	const video::SPipelineCacheStatistics after = d->getPipelineCacheStatistics();
	printf("INFO: run %u: %u compiled, %u loaded, %u of them in the background\n", run, after.Compiled, after.Loaded, after.Prepared);
	if (!pipelines)
		check(!after.Compiled && !after.Loaded && !after.Prepared, "there are no pipelines on D3D11");
	else if (run == ECR_SECOND)
		check(after.Compiled == 0 && after.Loaded >= 3 && after.Loaded == before.Loaded, "second run compiles none, and draws with those", after.Compiled, 0);
	else
		check(after.Compiled >= 3 && after.Loaded == 0, run == ECR_DAMAGED ? "damaged file is ignored" : run == ECR_REFUSED ? "pipelines of another driver are compiled again" :
			"first run compiles", after.Compiled, 3);
	if (run == ECR_REFUSED)
		check(after.Compiled == before.Compiled, "and are known before the first draw", after.Compiled, before.Compiled);
	device->drop();
	for (const auto& file : std::filesystem::directory_iterator(directory, error))
		if (file.is_regular_file()) // the folder is that of the shaders
			std::filesystem::copy_file(file.path(), std::filesystem::path(directory + "-run" + std::to_string(run)), std::filesystem::copy_options::overwrite_existing, error);
	if (run == ECR_REFUSED)
		check(log.times("are compiled again") == 1, "which is said", log.times("are compiled again"), 1);
}

//! Leaves a file that is whole, but with pipelines the driver has to refuse.
static bool spoilNative(video::E_DRIVER_TYPE type, const std::filesystem::path& path)
{
	u32 header[2] = {}; // magic and format
	std::ifstream(path, std::ios::binary).read(reinterpret_cast<char*>(header), sizeof(header));
	video::CPipelineCacheFile file;
	file.init(path, header[1]);
	std::vector<u8> content;
	if (!file.read(content))
		return false;
	if (type == video::EDT_DIRECT3D12)
		std::fill(content.begin() + content.size() / 2, content.end(), (u8)0); // the recipes are far smaller than the library
	else
	{
		// VkPipelineCacheHeaderVersionOne: its size, version 1, vendor, device, and the UUID to change.
		size_t at = 0;
		u32 start[2] = {};
		for (; at + 32 <= content.size() && (start[0] != 32 || start[1] != 1); ++at)
			memcpy(start, &content[at], sizeof(start));
		if (at + 32 > content.size())
			return false;
		content[at - 1 + 16] ^= 0xff;
	}
	return file.write(content.data(), content.size());
}

static void cacheChecks(video::E_DRIVER_TYPE type)
{
	namespace fs = std::filesystem;
	const fs::path directory = fs::current_path() / (type == video::EDT_VULKAN ? "cache-vulkan" : type == video::EDT_DIRECT3D12 ? "cache-d3d12" : "cache-d3d11");
	std::error_code error;
	fs::remove_all(directory, error);
	const auto t0 = std::chrono::steady_clock::now();
	cacheRun(type, directory.string(), ECR_FIRST);
	cacheRun(type, directory.string(), ECR_SECOND);
	std::vector<fs::path> files;
	for (const fs::directory_entry& file : fs::directory_iterator(directory, error))
		if (file.is_regular_file())
		{
			files.push_back(file.path());
			printf("INFO: %s, %lu bytes\n", file.path().filename().string().c_str(), (unsigned long)file.file_size());
		}
	const u32 expected = type != video::EDT_DIRECT3D11;
	check(files.size() == expected, "one cache file, no temporary left", (long)files.size(), expected);
	if (files.size() == 1)
	{
		check(spoilNative(type, files[0]), "a file with pipelines of another driver");
		cacheRun(type, directory.string(), ECR_REFUSED);
		cacheRun(type, directory.string(), ECR_SECOND);
		{
			std::fstream stream(files[0], std::ios::binary | std::ios::in | std::ios::out);
			stream.seekp((std::streamoff)fs::file_size(files[0]) / 2);
			stream.put('\x5a');
			stream.put('\xa5');
		}
		cacheRun(type, directory.string(), ECR_DAMAGED);
	}
	printf("INFO: pipeline cache runs %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}
