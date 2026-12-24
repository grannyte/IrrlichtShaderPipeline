// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_TRANSIENT_TARGET_HELPERS_H_INCLUDED__
#define __C_TRANSIENT_TARGET_HELPERS_H_INCLUDED__

#include "IVideoDriver.h"
#include <atomic>

namespace irr
{
	namespace video
	{
		//! The memory the targets of one IVideoDriver::addTransientTargets() share, as far as the drivers agree on it.
		/** Every target starts at its first byte. */
		struct STransientBlock
		{
			STransientMemory Size;

			void add(u64 bytes)
			{
				Size.Bytes = core::max_(Size.Bytes, bytes);
				Size.SeparateBytes += bytes;
			}

			//! For CNullDriver::checkTransientUse(): the target the immediate driver started last.
			std::atomic<const ITexture*> Started{ 0 };
			//! A deferred context started one, and Started says nothing.
			std::atomic<bool> StartedDeferred{ false };

			void start(const ITexture* target, bool deferred)
			{
				if (deferred)
					StartedDeferred = true;
				else
					Started = target;
			}
		};

	} // end namespace video
} // end namespace irr

#endif
