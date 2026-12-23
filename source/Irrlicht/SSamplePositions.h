// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_SAMPLE_POSITIONS_H_INCLUDED__
#define __S_SAMPLE_POSITIONS_H_INCLUDED__

#include "irrTypes.h"

namespace irr
{
namespace video
{

//! What IVideoDriver::setSamplePositions() was given, or the standard pattern while Count is 0.
struct SSamplePositions
{
	u32 Count = 0;
	//! x and y of each sample in 1/16 pixel from the center, -8 to 7. 0 past Count.
	s8 At[16][2] = {};

	bool operator==(const SSamplePositions& other) const
	{
		for (u32 i = 0; i < 16; ++i)
			if (At[i][0] != other.At[i][0] || At[i][1] != other.At[i][1])
				return false;
		return Count == other.Count;
	}
	bool operator!=(const SSamplePositions& other) const { return !(*this == other); }
};

} // end namespace video
} // end namespace irr

#endif
