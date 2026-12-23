// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __E_PRIMITIVE_TYPES_H_INCLUDED__
#define __E_PRIMITIVE_TYPES_H_INCLUDED__

#include "irrTypes.h"

namespace irr
{
namespace scene
{

	//! Enumeration for all primitive types there are.
	enum E_PRIMITIVE_TYPE
	{
		//! All vertices are non-connected points.
		EPT_POINTS=0,

		//! All vertices form a single connected line.
		/** The highest index, 0xFFFF or 0xFFFFFFFF, ends a strip of any type and starts the next one
		(D3D11, D3D12 and Vulkan). */
		EPT_LINE_STRIP,

		//! Just as LINE_STRIP, but the last and the first vertex is also connected.
		EPT_LINE_LOOP,

		//! Every two vertices are connected creating n/2 lines.
		EPT_LINES,

		//! After the first two vertices each vertex defines a new triangle.
		//! Always the two last and the new one form a new triangle.
		EPT_TRIANGLE_STRIP,

		//! After the first two vertices each vertex defines a new triangle.
		//! All around the common first vertex.
		EPT_TRIANGLE_FAN,

		//! Explicitly set all vertices for each triangle.
		EPT_TRIANGLES,

		//! The single vertices are expanded to quad billboards on the GPU.
		EPT_POINT_SPRITES,

		//! Tesselation control point: patches of 3, the same as EPT_PATCHES_3
		EPT_CONTROL_POINT,

		//! Lists and strips with the neighbours of each primitive, for a geometry shader that declares
		//! lineadj or triangleadj. Without one the neighbours are skipped. EVDF_GEOMETRY_SHADER.
		/** Four indices per line, of which the 2nd and 3rd are the line. Six per triangle, of which
		the 1st, 3rd and 5th are the triangle and the others lie across the edge that starts before them. */
		EPT_LINES_ADJACENCY,
		EPT_LINE_STRIP_ADJACENCY,
		EPT_TRIANGLES_ADJACENCY,
		EPT_TRIANGLE_STRIP_ADJACENCY,

		//! Patches of 1 to 32 control points. EVDF_TESSELLATION.
		/** The number has to be that of the hull shader's InputPatch. Any type but these is drawn as
		patches of 3 by a material with a hull and a domain shader. */
		EPT_PATCHES_1, EPT_PATCHES_2, EPT_PATCHES_3, EPT_PATCHES_4,
		EPT_PATCHES_5, EPT_PATCHES_6, EPT_PATCHES_7, EPT_PATCHES_8,
		EPT_PATCHES_9, EPT_PATCHES_10, EPT_PATCHES_11, EPT_PATCHES_12,
		EPT_PATCHES_13, EPT_PATCHES_14, EPT_PATCHES_15, EPT_PATCHES_16,
		EPT_PATCHES_17, EPT_PATCHES_18, EPT_PATCHES_19, EPT_PATCHES_20,
		EPT_PATCHES_21, EPT_PATCHES_22, EPT_PATCHES_23, EPT_PATCHES_24,
		EPT_PATCHES_25, EPT_PATCHES_26, EPT_PATCHES_27, EPT_PATCHES_28,
		EPT_PATCHES_29, EPT_PATCHES_30, EPT_PATCHES_31, EPT_PATCHES_32
	};

	//! Control points per patch, 0 for a type that is not a patch.
	inline u32 getPatchControlPoints(E_PRIMITIVE_TYPE type)
	{
		if (type == EPT_CONTROL_POINT)
			return 3;
		return type >= EPT_PATCHES_1 && type <= EPT_PATCHES_32 ? type - EPT_PATCHES_1 + 1 : 0;
	}

} // end namespace scene
} // end namespace irr

#endif

