// Pipelines kept between two runs, primitive counting and debug events.
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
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

static void cacheRun(video::E_DRIVER_TYPE type, const std::string& directory, u32 run)
{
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
	if (run == 1)
		std::this_thread::sleep_for(std::chrono::milliseconds(400)); // time for the background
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
	device->drop();
	std::error_code error;
	for (const auto& file : std::filesystem::directory_iterator(directory, error))
		if (file.is_regular_file()) // the folder is that of the shaders
			std::filesystem::copy_file(file.path(), std::filesystem::path(directory + "-run" + std::to_string(run)), std::filesystem::copy_options::overwrite_existing, error);
	if (type == video::EDT_DIRECT3D12)
	{
		const long compiled = log.number("pipelines", "compiled"), loaded = log.number("pipelines", "loaded"),
			prepared = log.number("pipelines", "of them");
		printf("INFO: run %u: %ld compiled, %ld loaded, %ld in the background\n", run, compiled, loaded, prepared);
		if (run == 1)
			check(compiled == 0 && loaded >= 3 && prepared >= 3, "second run loads its pipelines in the background", loaded, 3);
		else
			check(compiled >= 3 && loaded == 0, run ? "damaged file is ignored" : "first run compiles", compiled, 3);
	}
	else if (type == video::EDT_VULKAN)
	{
		const long bytes = log.number("bytes loaded: ");
		check(run == 1 ? bytes > 0 : bytes == 0, run == 1 ? "second run loads the pipeline cache" :
			run ? "damaged file is ignored" : "first run has nothing to load", bytes, run == 1);
	}
}

static void cacheChecks(video::E_DRIVER_TYPE type)
{
	namespace fs = std::filesystem;
	const fs::path directory = fs::current_path() / (type == video::EDT_VULKAN ? "cache-vulkan" : type == video::EDT_DIRECT3D12 ? "cache-d3d12" : "cache-d3d11");
	std::error_code error;
	fs::remove_all(directory, error);
	const auto t0 = std::chrono::steady_clock::now();
	cacheRun(type, directory.string(), 0);
	cacheRun(type, directory.string(), 1);
	u32 files = 0;
	for (const fs::directory_entry& file : fs::directory_iterator(directory, error))
	{
		if (!file.is_regular_file())
			continue;
		++files;
		printf("INFO: %s, %lu bytes\n", file.path().filename().string().c_str(), (unsigned long)file.file_size());
		std::fstream stream(file.path(), std::ios::binary | std::ios::in | std::ios::out);
		stream.seekp((std::streamoff)file.file_size() / 2);
		stream.put('\x5a');
		stream.put('\xa5');
	}
	check(files == (type == video::EDT_DIRECT3D11 ? 0 : 1), "one cache file, no temporary left", files, 1);
	if (type != video::EDT_DIRECT3D11)
		cacheRun(type, directory.string(), 2);
	printf("INFO: pipeline cache runs %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}
