// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DRIVER_PROFILE_H_INCLUDED__
#define __C_DRIVER_PROFILE_H_INCLUDED__

#include "SDriverProfileCounters.h"
#include <atomic>
#include <chrono>
#include <mutex>

namespace irr
{
namespace video
{
namespace profile
{
	struct SAtomicCounters
	{
		std::atomic<u64> SyncCount[EDSS_COUNT];
		std::atomic<u64> SyncWaitNs[EDSS_COUNT];
		std::atomic<u64> SyncWaitMaxNs;
		std::atomic<u64> UploadLockWaits, UploadLockWaitNs, UploadLockWaitMaxNs;
		std::atomic<u64> ComputeFenceWaits, ComputeFenceWaitNs;
		std::atomic<u64> FrameWaits, FrameWaitNs;
		std::atomic<u64> PsoMisses, PsoCreateNs, PsoCreateMaxNs;
		std::atomic<u64> Barriers, SrvTables, Draws, BindDrawStateNs;
		std::atomic<u64> DynamicUploads, DynamicUploadBytes;
		std::atomic<u64> PendingFlushes, AsyncReadbacks, ShadowCopies, ShadowCopyBytes;
		std::atomic<u64> PresentCalls, PresentNs, PresentMaxNs, PresentLong, PresentLongNs;
		std::atomic<u64> PresentLongGpuBehind, PresentLongGpuBehindNs, PresentLongGpuDone, PresentLongGpuDoneNs;
		std::atomic<u64> ComputeGpuLists, ComputeGpuNs, ComputeGpuMaxNs, ComputeGpuLongLists, ComputeGpuUntimed;
		std::atomic<u64> FrameGpuTimed, FrameGpuNs, FrameGpuMaxNs;
	};

	extern std::atomic<bool> Enabled;
	extern SAtomicCounters Counters;

	inline bool on() { return Enabled.load(std::memory_order_relaxed); }

	inline u64 nowNs()
	{
		return (u64)std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	inline void add(std::atomic<u64>& c, u64 v) { c.fetch_add(v, std::memory_order_relaxed); }

	inline void raiseMax(std::atomic<u64>& m, u64 v)
	{
		u64 seen = m.load(std::memory_order_relaxed);
		while (v > seen && !m.compare_exchange_weak(seen, v, std::memory_order_relaxed)) {}
	}

	//! Adds to the calling thread's blocked time.
	void addThreadBlocked(u64 ns);

	//! Blocking lock that records the wait when profiling and the mutex was taken.
	template <class TLock>
	inline void lockTimed(TLock& lock)
	{
		if (!on() || lock.try_lock())
		{
			if (!lock.owns_lock())
				lock.lock();
			return;
		}
		const u64 t0 = nowNs();
		lock.lock();
		const u64 dt = nowNs() - t0;
		add(Counters.UploadLockWaits, 1);
		add(Counters.UploadLockWaitNs, dt);
		raiseMax(Counters.UploadLockWaitMaxNs, dt);
		addThreadBlocked(dt);
	}

	//! Adds the scope's duration to total and bumps count by one, when profiling.
	struct SScopedNs
	{
		SScopedNs(std::atomic<u64>& total, std::atomic<u64>& count) : Total(total), T0(0)
		{
			if (on())
			{
				T0 = nowNs();
				add(count, 1);
			}
		}
		~SScopedNs()
		{
			if (T0)
				add(Total, nowNs() - T0);
		}
		std::atomic<u64>& Total;
		u64 T0;
	};

	//! Records one finished fence wait of a synchronous submit.
	inline void syncWait(u32 site, u64 dt)
	{
		if (site >= EDSS_COUNT)
			site = EDSS_OTHER;
		add(Counters.SyncCount[site], 1);
		add(Counters.SyncWaitNs[site], dt);
		raiseMax(Counters.SyncWaitMaxNs, dt);
		addThreadBlocked(dt);
	}

} // end namespace profile
} // end namespace video
} // end namespace irr

#endif
