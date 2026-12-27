// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_MATERIAL_CONSTANTS_H_INCLUDED__
#define __S_MATERIAL_CONSTANTS_H_INCLUDED__

#include "irrTypes.h"
#include "irrString.h"
#include "matrix4.h"
#include "EShaderTypes.h"
#include <atomic>
#include <memory>
#include <string.h>
#include <vector>

namespace irr
{
namespace video
{
	//! One constant buffer (uniform block) that a shader declares
	struct SShaderConstantBuffer
	{
		//! Space of a push constant block, which is at no register
		static const u32 PUSH_CONSTANTS = ~0u;

		core::stringc Name;
		u32 Register = 0;	//!< b# in HLSL, the binding in GLSL
		u32 Space = 0;		//!< space# in HLSL, the set in GLSL
		u32 Element = 0;	//!< in an array of buffers, each a buffer of its own here
		u32 Size = 0;		//!< in bytes
		u32 Start = 0;		//!< of its values among those of the material, see SMaterialConstants
	};

	//! One variable in a constant buffer
	struct SShaderConstant
	{
		core::stringc Name;
		s32 Buffer = 0;		//!< index among the buffers of its stage
		u32 Offset = 0;		//!< in bytes, from the start of the buffer
		u32 Size = 0;		//!< in bytes
		//! Of a float matrix whose columns are stored one after the other, 4 floats each, or an array of them: 16 for a
		//! float4x4 or float3x4, 12 for a float4x3 or float3x3. 0 for the rest. core::matrix4 has its rows one after the
		//! other, so these are transposed when they are set.
		u8 TransposeFloats = 0;

		bool operator==(const SShaderConstant& other) const
		{
			return Name == other.Name && Buffer == other.Buffer && Offset == other.Offset && Size == other.Size &&
				TransposeFloats == other.TransposeFloats;
		}
	};

	//! Which constants the shaders of a material type have, and where
	/** The driver fills it in when it compiles the shaders; it does not change afterwards, so any number of threads may
	read it. See IMaterialRenderer::getConstantLayout(). */
	class SShaderConstantLayout
	{
	public:
		//! The stage whose constants a shader has
		/** Mesh and amplification shaders are set as vertex and hull shaders, those of a ray tracing material as compute
		shaders, and a geometry shader is the same with and without stream output. */
		static E_SHADER_TYPE getStage(E_SHADER_TYPE stage)
		{
			switch (stage)
			{
			case EST_STREAM_OUTPUT_SHADER:	return EST_GEOMETRY_SHADER;
			case EST_MESH_SHADER:			return EST_VERTEX_SHADER;
			case EST_AMPLIFICATION_SHADER:	return EST_HULL_SHADER;
			case EST_RAY_TRACING_SHADER:	return EST_COMPUTE_SHADER;
			default:						return stage;
			}
		}

		const std::vector<SShaderConstantBuffer>& getBuffers(E_SHADER_TYPE stage) const { return Stages[getIndex(stage)].Buffers; }
		const std::vector<SShaderConstant>& getConstants(E_SHADER_TYPE stage) const { return Stages[getIndex(stage)].Constants; }

		//! Bytes that the values of all the buffers take
		u32 getSize() const { return Size; }

		//! \return Index of a variable among those of its stage, -1 if there is none of this name.
		s32 getID(const c8* name, E_SHADER_TYPE stage) const { return find(getConstants(stage), name); }

		//! \return Index of a buffer among those of its stage, -1 if there is none of this name.
		/** An array of buffers has "name[0]", "name[1]" and so on; its bare name is the first. */
		s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const
		{
			const std::vector<SShaderConstantBuffer>& buffers = getBuffers(stage);
			const s32 id = find(buffers, name);
			if (id >= 0 || !name)
				return id;
			const size_t length = strlen(name);
			for (size_t i = 0; i < buffers.size(); ++i)
				if (!strncmp(buffers[i].Name.c_str(), name, length) && !strcmp(buffers[i].Name.c_str() + length, "[0]"))
					return (s32)i;
			return -1;
		}

		//! For the drivers: adds a buffer and gives it room.
		/** \param shared Whether one register is the same buffer in all the stages, as in Vulkan. The values are then the
		same as well: what is set for one stage is set for the others.
		\return Its index among those of the stage. */
		s32 addBuffer(E_SHADER_TYPE stage, SShaderConstantBuffer buffer, bool shared)
		{
			u32 room = 0;
			std::vector<SShaderConstantBuffer*> same;
			for (u32 s = 0; shared && s < EST_COUNT; ++s)
				for (SShaderConstantBuffer& other : Stages[s].Buffers)
					if (other.Space == buffer.Space && other.Register == buffer.Register && other.Element == buffer.Element)
					{
						same.push_back(&other);
						room = other.Size > room ? other.Size : room;
					}
			if (room >= buffer.Size && !same.empty())
				buffer.Start = same[0]->Start;
			else
			{
				buffer.Start = Size;
				Size += (buffer.Size + 15) & ~15u;
				for (SShaderConstantBuffer* other : same)
					other->Start = buffer.Start;
			}
			std::vector<SShaderConstantBuffer>& buffers = Stages[getIndex(stage)].Buffers;
			buffers.push_back(buffer);
			return (s32)buffers.size() - 1;
		}

		//! For the drivers: adds a variable of a buffer that is there.
		void addConstant(E_SHADER_TYPE stage, const SShaderConstant& constant) { Stages[getIndex(stage)].Constants.push_back(constant); }

	private:
		struct SStage
		{
			std::vector<SShaderConstantBuffer> Buffers;
			std::vector<SShaderConstant> Constants;
		};
		SStage Stages[EST_COUNT];
		u32 Size = 0;

		static u32 getIndex(E_SHADER_TYPE stage)
		{
			stage = getStage(stage);
			return (u32)stage < (u32)EST_COUNT ? stage : EST_VERTEX_SHADER;
		}

		template <class T> static s32 find(const std::vector<T>& list, const c8* name)
		{
			for (size_t i = 0; name && i < list.size(); ++i)
				if (list[i].Name == name)
					return (s32)i;
			return -1;
		}
	};

	//! The values of all the shader constants of a material, see SMaterial::Constants
	/** A copy has values of its own: setting one does not change the other, and two threads may do so at once. Copying is
	cheap, as the values themselves are only copied when one of the two is set. One object is for one thread at a time,
	like the rest of the material. */
	class SMaterialConstants
	{
	public:
		SMaterialConstants() {}

		//! Room for the constants of a material type, all 0
		explicit SMaterialConstants(const std::shared_ptr<const SShaderConstantLayout>& layout) : Layout(layout)
		{
			if (Layout)
				Values = std::make_shared<std::vector<u8> >(Layout->getSize());
		}

		//! Whether there are no values, as in a new material
		bool empty() const { return !Layout; }

		//! Back to no values
		void clear() { *this = SMaterialConstants(); }

		const std::shared_ptr<const SShaderConstantLayout>& getLayout() const { return Layout; }

		//! \return The id of a variable for set(), -1 if the shader has none of this name.
		/** The same for all materials of a type, so it can be kept. */
		s32 getID(const c8* name, E_SHADER_TYPE stage) const { return Layout ? Layout->getID(name, stage) : -1; }

		//! \return The id of a constant buffer for setBuffer(), -1 if the shader has none of this name.
		s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const { return Layout ? Layout->getBufferID(name, stage) : -1; }

		//! Sets a variable
		/** More than fits in the buffer is left out. A matrix, or each one of an array, takes a whole core::matrix4: 16
		floats, also for a count of 12.
		\param id See getID()
		\param values What to set it to
		\param count How many values, not bytes
		\param stage Which shader
		\return False if there is no such variable. */
		bool set(s32 id, const f32* values, int count, E_SHADER_TYPE stage)
		{
			const SShaderConstant* const constant = getConstant(id, stage);
			if (!constant || !values || count <= 0)
				return false;
			const u32 floats = constant->TransposeFloats;
			if (!floats || count < (int)floats)
				return write(*constant, stage, 0, values, (size_t)count * sizeof(f32));

			const u32 bytes = floats * sizeof(f32), given = count < 16 ? 1 : (u32)count / 16;
			bool done = false;
			// A struct over the variables behind it as well; the matrices of the first one follow.
			if (floats == 16 && (size_t)count * sizeof(f32) > constant->Size)
				write(*constant, stage, 0, values, (size_t)count * sizeof(f32));
			for (u32 i = 0; i < given && i * bytes < constant->Size; ++i)
			{
				core::matrix4 matrix;
				memcpy(matrix.pointer(), values + i * 16, 16 * sizeof(f32));
				// The last column of a float3x3 is 3 floats, and another variable can be behind it.
				const u32 left = constant->Size - i * bytes;
				done = write(*constant, stage, i * bytes, matrix.getTransposed().pointer(), left < bytes ? left : bytes);
			}
			return done;
		}
		bool set(s32 id, const s32* values, int count, E_SHADER_TYPE stage) { return setRaw(id, values, count, stage); }
		bool set(s32 id, const u32* values, int count, E_SHADER_TYPE stage) { return setRaw(id, values, count, stage); }
		bool set(s32 id, const f64* values, int count, E_SHADER_TYPE stage) { return setRaw(id, values, count, stage); }
		bool set(s32 id, const s64* values, int count, E_SHADER_TYPE stage) { return setRaw(id, values, count, stage); }
		bool set(s32 id, const u64* values, int count, E_SHADER_TYPE stage) { return setRaw(id, values, count, stage); }

		//! The same by name
		template <class T> bool set(const c8* name, const T* values, int count, E_SHADER_TYPE stage)
		{
			return set(getID(name, stage), values, count, stage);
		}

		//! Sets a whole constant buffer, or a part of it, from a struct that is laid out as in the shader. No matrix is transposed.
		/** \param id See getBufferID()
		\param offset Where in the buffer to start, in bytes. What does not fit behind it is left out.
		\return False if there is no such buffer or it ends before the offset. */
		bool setBuffer(s32 id, const void* data, size_t bytes, E_SHADER_TYPE stage, u32 offset = 0)
		{
			if (!Layout || id < 0 || (size_t)id >= Layout->getBuffers(stage).size() || !data)
				return false;
			const SShaderConstantBuffer& buffer = Layout->getBuffers(stage)[id];
			if (offset >= buffer.Size)
				return false;
			return write(buffer.Start + offset, data, bytes < buffer.Size - offset ? bytes : buffer.Size - offset);
		}

		//! Sets constants by register, as in Direct3D 9: 4 floats each, and no matrix is transposed.
		/** The registers are those of the variables outside of any buffer, or else of the buffer at the first register. For
		a shader whose layout does not change.
		\return False if the stage has no such register. */
		bool setRegisters(const f32* values, u32 startRegister, u32 count, E_SHADER_TYPE stage)
		{
			if (!Layout || startRegister > (~0u >> 5) || !count)
				return false;
			const std::vector<SShaderConstantBuffer>& buffers = Layout->getBuffers(stage);
			s32 first = -1;
			for (size_t i = 0; i < buffers.size(); ++i)
			{
				if (buffers[i].Name == "$Globals")
				{
					first = (s32)i;
					break;
				}
				if (first < 0 || buffers[i].Space < buffers[first].Space ||
					(buffers[i].Space == buffers[first].Space && buffers[i].Register < buffers[first].Register))
					first = (s32)i;
			}
			return setBuffer(first, values, (size_t)count * 16, stage, startRegister * 16);
		}

		//! The values of a buffer of the layout, SShaderConstantBuffer::Size bytes
		const u8* getData(const SShaderConstantBuffer& buffer) const { return Values->data() + buffer.Start; }

		//! Takes the values over at once, into the memory this has already. Only for one with the same layout.
		void copyValues(const SMaterialConstants& other)
		{
			write(0, other.Values->data(), other.Values->size());
		}

		bool operator!=(const SMaterialConstants& other) const
		{
			return Layout != other.Layout || (Values != other.Values && *Values != *other.Values);
		}
		bool operator==(const SMaterialConstants& other) const { return !(*this != other); }

	private:
		std::shared_ptr<const SShaderConstantLayout> Layout;
		//! Never null with a layout. Shared with the copies until one of them is set.
		std::shared_ptr<std::vector<u8> > Values;

		const SShaderConstant* getConstant(s32 id, E_SHADER_TYPE stage) const
		{
			return Layout && id >= 0 && (size_t)id < Layout->getConstants(stage).size() ? &Layout->getConstants(stage)[id] : 0;
		}

		template <class T> bool setRaw(s32 id, const T* values, int count, E_SHADER_TYPE stage)
		{
			const SShaderConstant* const constant = getConstant(id, stage);
			return constant && values && count > 0 && write(*constant, stage, 0, values, (size_t)count * sizeof(T));
		}

		bool write(const SShaderConstant& constant, E_SHADER_TYPE stage, u32 offset, const void* data, size_t bytes)
		{
			const SShaderConstantBuffer& buffer = Layout->getBuffers(stage)[constant.Buffer];
			offset += constant.Offset;
			if (offset >= buffer.Size)
				return false;
			return write(buffer.Start + offset, data, bytes < buffer.Size - offset ? bytes : buffer.Size - offset);
		}

		bool write(size_t start, const void* data, size_t bytes)
		{
			if (Values.use_count() > 1)
				Values = std::make_shared<std::vector<u8> >(*Values);
			else
				// The last other owner may have been a thread that read them until just now.
				std::atomic_thread_fence(std::memory_order_acquire);
			if (bytes)
				memcpy(Values->data() + start, data, bytes);
			return true;
		}
	};

} // end namespace video
} // end namespace irr

#endif
