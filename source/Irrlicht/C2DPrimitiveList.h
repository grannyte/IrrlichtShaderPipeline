// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_2D_PRIMITIVE_LIST_H_INCLUDED__
#define __C_2D_PRIMITIVE_LIST_H_INCLUDED__

#include "S3DVertex.h"
#include "EPrimitiveTypes.h"
#include "IIndexBuffer.h"
#include "irrArray.h"
#include "os.h"

namespace irr
{
	namespace video
	{
		//! Turns the arguments of IVideoDriver::draw2DVertexPrimitiveList() into one non-indexed stream.
		/** Any built-in vertex type is accepted. Fans and closed lines, which neither D3D12 nor every Vulkan
		device can draw, become a triangle list and a line strip.
		\param outType Receives EPT_POINTS, EPT_LINE_STRIP, EPT_LINES, EPT_TRIANGLE_STRIP or EPT_TRIANGLES.
		\param pointsAsQuads Points become two triangles covering one pixel, for an API without a fixed point size.
		\return False when there is nothing to draw. */
		inline bool build2DPrimitiveList(core::array<S3DVertex>& out, scene::E_PRIMITIVE_TYPE& outType,
			const void* vertices, u32 vertexCount, const void* indexList, u32 primitiveCount,
			E_VERTEX_TYPE vType, scene::E_PRIMITIVE_TYPE pType, E_INDEX_TYPE iType, bool pointsAsQuads)
		{
			out.set_used(0);
			if (!vertices || !vertexCount || !primitiveCount)
				return false;

			u32 stride = 0;
			switch (vType)
			{
			case EVT_STANDARD:        stride = sizeof(S3DVertex); break;
			case EVT_2TCOORDS:        stride = sizeof(S3DVertex2TCoords); break;
			case EVT_TANGENTS:        stride = sizeof(S3DVertexTangents); break;
			case EVT_STANDARD_COLORF: stride = sizeof(S3DVertexScolorf); break;
			default:
				os::Printer::log("draw2DVertexPrimitiveList: unknown vertex type", ELL_WARNING);
				return false;
			}

			outType = pType;
			u64 count = primitiveCount;
			switch (pType)
			{
			case scene::EPT_POINTS:
			case scene::EPT_POINT_SPRITES:  outType = scene::EPT_POINTS; break;
			case scene::EPT_LINE_STRIP:     count += 1; break;
			case scene::EPT_LINE_LOOP:      outType = scene::EPT_LINE_STRIP; break;
			case scene::EPT_LINES:          count *= 2; break;
			case scene::EPT_TRIANGLE_STRIP: count += 2; break;
			case scene::EPT_TRIANGLE_FAN:   count += 2; outType = scene::EPT_TRIANGLES; break;
			case scene::EPT_TRIANGLES:      count *= 3; break;
			default:
				os::Printer::log("draw2DVertexPrimitiveList: unsupported primitive type", ELL_WARNING);
				return false;
			}
			// Without an index list the primitive count is only as good as the array behind it.
			if (!indexList && count > vertexCount)
				count = vertexCount;

			bool inRange = true;
			auto fetch = [&](u32 i) -> S3DVertex
			{
				u32 index = i;
				if (indexList)
					index = (iType == EIT_32BIT) ? static_cast<const u32*>(indexList)[i] : static_cast<const u16*>(indexList)[i];
				if (index >= vertexCount)
				{
					inRange = false;
					return S3DVertex();
				}
				const u8* source = static_cast<const u8*>(vertices) + static_cast<size_t>(index) * stride;
				if (vType == EVT_STANDARD_COLORF)
				{
					const S3DVertexScolorf& v = *reinterpret_cast<const S3DVertexScolorf*>(source);
					return S3DVertex(v.Pos, v.Normal, v.Color.toSColor(), v.TCoords);
				}
				return *reinterpret_cast<const S3DVertex*>(source); // the base of the two larger types
			};

			const u32 total = static_cast<u32>(count);
			if (pType == scene::EPT_TRIANGLE_FAN)
			{
				for (u32 i = 2; i < total && inRange; ++i)
				{
					out.push_back(fetch(0));
					out.push_back(fetch(i - 1));
					out.push_back(fetch(i));
				}
			}
			else if (outType == scene::EPT_POINTS && pointsAsQuads)
			{
				outType = scene::EPT_TRIANGLES;
				static const f32 x[6] = { -.5f, .5f, -.5f, .5f, .5f, -.5f }, y[6] = { -.5f, -.5f, .5f, -.5f, .5f, .5f };
				for (u32 i = 0; i < total && inRange; ++i)
				{
					const S3DVertex center = fetch(i);
					for (u32 corner = 0; corner < 6; ++corner)
					{
						S3DVertex v = center;
						v.Pos.X += x[corner];
						v.Pos.Y += y[corner];
						out.push_back(v);
					}
				}
			}
			else
			{
				for (u32 i = 0; i < total && inRange; ++i)
					out.push_back(fetch(i));
				if (pType == scene::EPT_LINE_LOOP && total > 1)
					out.push_back(fetch(0));
			}

			if (!inRange)
			{
				os::Printer::log("draw2DVertexPrimitiveList: index out of range, nothing drawn", ELL_WARNING);
				out.set_used(0);
			}
			return out.size() != 0;
		}

		//! Whether 2D geometry drawn with this material type blends, the rule draw2DVertexPrimitiveList() follows.
		inline bool is2DBlendMaterial(E_MATERIAL_TYPE type)
		{
			return type == EMT_TRANSPARENT_ALPHA_CHANNEL || type == EMT_TRANSPARENT_VERTEX_ALPHA;
		}
	}
}

#endif
