#pragma once

// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h
//
#ifndef __I_DEFERRED_CONTEXT_H_INCLUDED__
#define __I_DEFERRED_CONTEXT_H_INCLUDED__

#include <cstddef>

#include "dimension2d.h"

namespace irr
{
	namespace video
	{
		class IVideoDriver;
		class ITexture;

		// Control surface for a deferred recording context; does not inherit IVideoDriver (a virtual base breaks static_cast downcasts).
		// Obtained via IVideoDriver::getDeferredContextControl(): nullptr on ordinary drivers, `this` on a deferred context.
		class IDeferredContext
		{
		public:
			virtual ~IDeferredContext() {}

			// Replays recorded commands against `driver`, or against
			// whatever driver this context was created from if none given.
			// This is the underlying mechanism -- callers should normally
			// go through IVideoDriver::executeDeferredContext(context)
			// instead, called on the REAL driver (mirrors D3D11's
			// ImmediateContext->ExecuteCommandList(commandList): the
			// immediate context consumes the recording, the recording
			// doesn't execute itself). execute() stays public here mainly
			// so executeDeferredContext()'s default implementation has
			// something to forward to.
			virtual void execute(IVideoDriver* driver = nullptr) = 0;

			// Clears out any not-yet-executed commands so this context can
			// be reused for the next frame/batch. Only safe to call once
			// execute() has fully drained the previous batch.
			virtual void beginRecording() = 0;

			virtual size_t pendingCommandCount() const = 0;

			// No-op on backends with nothing async to wait on. Meaningful
			// on backends with real GPU/CPU decoupling (e.g. a future
			// native D3D12 path) where it blocks on a fence.
			virtual void waitForCompletion() = 0;

			// Size of this context's own render target (see getRenderTarget()), (0,0) before one
			// has been created.
			virtual core::dimension2d<u32> getRecordingSize() const = 0;

			// The texture this context draws into instead of the immediate driver's back buffer,
			// to be composed into a later frame like any other texture.
			virtual ITexture* getRenderTarget() const = 0;
		};
	}
}
#endif
