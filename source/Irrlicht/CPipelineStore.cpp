// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "IrrCompileConfig.h"
#if defined(_IRR_COMPILE_WITH_DIRECT3D_12_) || defined(_IRR_COMPILE_WITH_VULKAN_)
#ifdef _WIN32
#include <windows.h>
#endif
#include "CPipelineStore.h"

namespace irr
{
namespace video
{
	void CPipelineJobs::add(const std::function<void()>& job)
	{
		std::lock_guard<std::mutex> lock(Mutex);
		if (Stopped)
			return;
		Jobs.push_back(job);
		// A quarter of the machine: whoever registers shaders is usually compiling others.
		const size_t quarter = std::thread::hardware_concurrency() / 4;
		const size_t most = quarter < 1 ? 1 : quarter > 4 ? 4 : quarter;
		if (Workers.size() < most && Workers.size() < Jobs.size() + Running)
			Workers.emplace_back(&CPipelineJobs::work, this);
		Added.notify_one();
	}

	void CPipelineJobs::stop()
	{
		{
			std::lock_guard<std::mutex> lock(Mutex);
			Stopped = true;
			Jobs.clear();
		}
		Added.notify_all();
		for (std::thread& worker : Workers)
			worker.join();
		Workers.clear();
	}

	u32 CPipelineJobs::getPending() const
	{
		std::lock_guard<std::mutex> lock(Mutex);
		return (u32)Jobs.size() + Running;
	}

	void CPipelineJobs::work()
	{
#ifdef _WIN32
		::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
		std::unique_lock<std::mutex> lock(Mutex);
		for (;;)
		{
			while (!Stopped && Jobs.empty())
				Added.wait(lock);
			if (Stopped)
				return;
			{
				const std::function<void()> job = std::move(Jobs.front());
				Jobs.pop_front();
				++Running;
				lock.unlock();
				job();
			}
			lock.lock();
			--Running;
		}
	}

} // end namespace video
} // end namespace irr

#endif
