// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_SUBRESOURCE_STATES_H_INCLUDED__
#define __C_SUBRESOURCE_STATES_H_INCLUDED__

#include "irrTypes.h"
#include <vector>

namespace irr
{
	namespace video
	{
		//! Mips, slices and planes of a texture; everything unless told otherwise.
		/** A cube counts its faces as slices. A volume has one slice: no API tracks the depth slices of a mip apart. */
		struct SSubresourceRange
		{
			static const u32 Rest = 0xffffffff;	//!< As a count: up to the last one.

			SSubresourceRange() {}
			SSubresourceRange(u32 firstMip, u32 mipCount, u32 firstSlice, u32 sliceCount,
				u32 firstPlane = 0, u32 planeCount = Rest) :
				FirstMip(firstMip), MipCount(mipCount), FirstSlice(firstSlice), SliceCount(sliceCount),
				FirstPlane(firstPlane), PlaneCount(planeCount) {}

			//! This range counted from the first mip and slice of `part`, and ending where it does.
			SSubresourceRange within(const SSubresourceRange& part) const
			{
				return SSubresourceRange(part.FirstMip + FirstMip, clip(FirstMip, MipCount, part.MipCount),
					part.FirstSlice + FirstSlice, clip(FirstSlice, SliceCount, part.SliceCount), FirstPlane, PlaneCount);
			}

			bool overlaps(const SSubresourceRange& o) const
			{
				return overlap(FirstMip, MipCount, o.FirstMip, o.MipCount) &&
					overlap(FirstSlice, SliceCount, o.FirstSlice, o.SliceCount) &&
					overlap(FirstPlane, PlaneCount, o.FirstPlane, o.PlaneCount);
			}

			u32 FirstMip = 0, MipCount = Rest;
			u32 FirstSlice = 0, SliceCount = Rest;
			u32 FirstPlane = 0, PlaneCount = Rest;	//!< D3D12: depth is plane 0, stencil plane 1.

			//! How many of `count` from `first` on there are when there are `all`.
			static u32 clip(u32 first, u32 count, u32 all)
			{
				if (first >= all)
					return 0;
				return count < all - first ? count : all - first;
			}

		private:
			static bool overlap(u32 a, u32 aCount, u32 b, u32 bCount)
			{
				return a < b ? b - a < aCount : a - b < bCount;
			}
		};

		//! The state (D3D12) or layout (Vulkan) of every subresource of a texture.
		/** One value as long as all agree, which is nearly always: then this costs what a plain variable does. */
		template <class State>
		class CSubresourceStates
		{
		public:
			explicit CSubresourceStates(State state) : All(state) { Whole = SSubresourceRange(0, 1, 0, 1, 0, 1); }

			//! For a new resource.
			void reset(State state, u32 mips, u32 slices, u32 planes = 1)
			{
				All = state;
				Each.clear();
				Whole = SSubresourceRange(0, mips, 0, slices, 0, planes);
			}

			//! Every subresource there is.
			const SSubresourceRange& whole() const { return Whole; }

			bool isWhole(const SSubresourceRange& r) const
			{
				return r.MipCount == Whole.MipCount && r.SliceCount == Whole.SliceCount && r.PlaneCount == Whole.PlaneCount;
			}

			State get(const SSubresourceRange& range = SSubresourceRange()) const
			{
				return Each.empty() ? All : Each[index(range.FirstMip, range.FirstSlice, range.FirstPlane)];
			}

			//! Whether the whole range is in one state.
			bool is(State state, const SSubresourceRange& range = SSubresourceRange()) const
			{
				if (Each.empty())
					return All == state;
				bool same = true;
				forEach(range, [&](State s, const SSubresourceRange&) { same = same && s == state; });
				return same;
			}

			//! Calls f(state, part) for parts that make up the range, as few of them as is cheap to find.
			template <class F>
			void forEach(const SSubresourceRange& range, F f) const
			{
				const SSubresourceRange r = clip(range);
				if (Each.empty() || agree(r))
				{
					if (r.MipCount && r.SliceCount && r.PlaneCount)
						f(get(r), r);
					return;
				}
				for (u32 plane = r.FirstPlane; plane < r.FirstPlane + r.PlaneCount; ++plane)
					for (u32 slice = r.FirstSlice; slice < r.FirstSlice + r.SliceCount; ++slice)
						for (u32 mip = r.FirstMip, end; mip < r.FirstMip + r.MipCount; mip = end)
						{
							const State state = Each[index(mip, slice, plane)];
							for (end = mip + 1; end < r.FirstMip + r.MipCount && Each[index(end, slice, plane)] == state; ++end)
								;
							f(state, SSubresourceRange(mip, end - mip, slice, 1, plane, 1));
						}
			}

			//! Changes a range, and calls changed(state before, part) for the parts that were not in `state`.
			template <class F>
			void set(const SSubresourceRange& range, State state, F changed)
			{
				if (Each.empty() && All == state)
					return;
				forEach(range, [&](State before, const SSubresourceRange& part)
				{
					if (before != state)
						changed(before, part);
				});
				const SSubresourceRange r = clip(range);
				if (!isWhole(r))
				{
					if (Each.empty())
						Each.assign(Whole.MipCount * Whole.SliceCount * Whole.PlaneCount, All);
					for (u32 plane = r.FirstPlane; plane < r.FirstPlane + r.PlaneCount; ++plane)
						for (u32 slice = r.FirstSlice; slice < r.FirstSlice + r.SliceCount; ++slice)
							for (u32 mip = r.FirstMip; mip < r.FirstMip + r.MipCount; ++mip)
								Each[index(mip, slice, plane)] = state;
					if (!agree(Whole))
						return;
					state = Each[0];
				}
				All = state;
				Each.clear();
			}
			void set(const SSubresourceRange& range, State state)
			{
				set(range, state, [](State, const SSubresourceRange&) {});
			}

		private:
			u32 index(u32 mip, u32 slice, u32 plane) const
			{
				return mip + (slice + plane * Whole.SliceCount) * Whole.MipCount;
			}

			SSubresourceRange clip(const SSubresourceRange& r) const
			{
				return SSubresourceRange(r.FirstMip, r.clip(r.FirstMip, r.MipCount, Whole.MipCount),
					r.FirstSlice, r.clip(r.FirstSlice, r.SliceCount, Whole.SliceCount),
					r.FirstPlane, r.clip(r.FirstPlane, r.PlaneCount, Whole.PlaneCount));
			}

			bool agree(const SSubresourceRange& r) const
			{
				for (u32 plane = r.FirstPlane; plane < r.FirstPlane + r.PlaneCount; ++plane)
					for (u32 slice = r.FirstSlice; slice < r.FirstSlice + r.SliceCount; ++slice)
						for (u32 mip = r.FirstMip; mip < r.FirstMip + r.MipCount; ++mip)
							if (Each[index(mip, slice, plane)] != Each[index(r.FirstMip, r.FirstSlice, r.FirstPlane)])
								return false;
				return true;
			}

			State All;					//!< While Each is empty.
			std::vector<State> Each;	//!< mip, then slice, then plane: the subresource index of D3D12.
			SSubresourceRange Whole;
		};

	} // end namespace video
} // end namespace irr

#endif
