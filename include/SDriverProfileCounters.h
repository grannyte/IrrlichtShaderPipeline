// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_DRIVER_PROFILE_COUNTERS_H_INCLUDED__
#define __S_DRIVER_PROFILE_COUNTERS_H_INCLUDED__

#include "IrrCompileConfig.h"
#include "irrTypes.h"

namespace irr
{
namespace scene
{
	class ISceneNode;
}
namespace video
{
	//! Profiling only: called after every scene-manager node render with the pass name and its CPU time.
	typedef void (IRRCALLCONV *SceneNodeRenderHook)(const scene::ISceneNode* node, const c8* pass, u64 ns);
	//! Installs the hook for every scene manager; null removes it. Off by default.
	IRRLICHT_API void IRRCALLCONV setSceneNodeRenderHook(SceneNodeRenderHook hook);
	//! Profiling only: called just before every scene-manager node render, on the rendering thread.
	typedef void (IRRCALLCONV *SceneNodeRenderBeginHook)(const scene::ISceneNode* node, const c8* pass);
	IRRLICHT_API void IRRCALLCONV setSceneNodeRenderBeginHook(SceneNodeRenderBeginHook hook);

	//! Callers of a synchronous queue submit (D3D12 upload list or mid-frame flush).
	enum E_DRIVER_SYNC_SITE
	{
		EDSS_OTHER = 0,
		EDSS_BUFFER_CREATE,
		EDSS_BUFFER_CREATE_EMPTY,
		EDSS_BUFFER_RANGE,
		EDSS_BUFFER_READBACK,
		EDSS_BUFFER_UNLOCK,
		EDSS_ASYNC_READBACK,
		EDSS_STRUCTURE_COUNT,
		EDSS_TEXTURE_UPLOAD,
		EDSS_TEXTURE_READBACK,
		EDSS_TEXTURE_UNLOCK,
		EDSS_MIPGEN,
		EDSS_SCREENSHOT,
		EDSS_FRAME_FLUSH,
		EDSS_ASYNC_WAIT,	//!< a waited compute readback that was still in flight, not a queue drain
		EDSS_COUNT
	};

	//! Short names for E_DRIVER_SYNC_SITE, same order.
	const c8* const DriverSyncSiteNames[EDSS_COUNT] =
	{
		"other", "bufCreate", "bufCreateEmpty", "bufRange", "bufReadback", "bufUnlock", "asyncReadback",
		"structCount", "texUpload", "texReadback", "texUnlock", "mipGen", "screenshot", "frameFlush",
		"asyncWait"
	};

	//! Process-wide driver totals since profiling was enabled. Times in nanoseconds.
	struct SDriverProfileCounters
	{
		u64 SyncCount[EDSS_COUNT];	//!< synchronous submits, each one drains the queue
		u64 SyncWaitNs[EDSS_COUNT];	//!< CPU time blocked on their fence
		u64 SyncWaitMaxNs;
		u64 UploadLockWaits;		//!< upload mutex acquisitions that had to block
		u64 UploadLockWaitNs;
		u64 UploadLockWaitMaxNs;
		u64 ComputeFenceWaits;		//!< upload fence waits outside a synchronous submit
		u64 ComputeFenceWaitNs;
		u64 PsoMisses;
		u64 PsoCreateNs;
		u64 PsoCreateMaxNs;
		u64 Barriers;			//!< texture and buffer transitions recorded
		u64 SrvTables;			//!< per-draw shader-visible SRV tables filled
		u64 Draws;
		u64 BindDrawStateNs;
		u64 DynamicUploads;		//!< writes into upload-heap buffers
		u64 DynamicUploadBytes;
		u64 FrameWaits;			//!< beginScene waits on a frame still in flight
		u64 FrameWaitNs;
		u64 PendingFlushes;		//!< pending compute list submits
		u64 AsyncReadbacks;		//!< compute readbacks queued without a wait
		u64 ShadowCopies;		//!< dynamic-stream shadow copies recorded
		u64 ShadowCopyBytes;
		u64 PresentCalls;		//!< swap chain Present calls and their CPU time
		u64 PresentNs;
		u64 PresentMaxNs;
		u64 PresentLong;		//!< Presents over PresentLongNsThreshold
		u64 PresentLongNs;
		u64 PresentLongGpuBehind;	//!< long Presents entered with the previous frame's GPU work unfinished
		u64 PresentLongGpuBehindNs;
		u64 PresentLongGpuDone;	//!< long Presents that returned after all of this frame's GPU work had finished
		u64 PresentLongGpuDoneNs;
		u64 ComputeGpuLists;		//!< pending compute lists timed on the GPU
		u64 ComputeGpuNs;
		u64 ComputeGpuMaxNs;
		u64 ComputeGpuLongLists;	//!< timed lists over PresentLongNsThreshold of GPU time
		u64 ComputeGpuUntimed;	//!< lists submitted while profiling but not timed (no free query pair)
		u64 FrameGpuTimed;		//!< whole-frame GPU timer results, every ring
		u64 FrameGpuNs;
		u64 FrameGpuMaxNs;
	};

	//! Present calls and compute lists above this count as long.
	const u64 PresentLongNsThreshold = 4000000;

	//! Counting on or off for every driver in the process; off by default, free when off.
	IRRLICHT_API void IRRCALLCONV setDriverProfiling(bool enable);
	IRRLICHT_API bool IRRCALLCONV isDriverProfiling();
	//! Copies the current totals.
	IRRLICHT_API void IRRCALLCONV getDriverProfileCounters(SDriverProfileCounters& out);
	//! Nanoseconds the calling thread spent blocked in driver syncs, upload locks and fence waits.
	IRRLICHT_API u64 IRRCALLCONV getThreadDriverBlockedNs();

	//! D3D12: dynamic vertex/index buffers of at least this many bytes get a default-heap copy per frame slot.
	const u32 DynamicStreamShadowMinBytes = 64 * 1024;
	//! On by default; only buffers created while it is on are shadowed. Read once per buffer creation (A/B aid).
	IRRLICHT_API void IRRCALLCONV setDynamicStreamShadow(bool enable);
	IRRLICHT_API bool IRRCALLCONV isDynamicStreamShadow();

} // end namespace video
} // end namespace irr

#endif
