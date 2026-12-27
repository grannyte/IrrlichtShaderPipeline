// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_SHADER_CONSTANT_SERVICES_H_INCLUDED__
#define __C_SHADER_CONSTANT_SERVICES_H_INCLUDED__

#include "IMaterialRendererServices.h"
#include "SMaterial.h"
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace irr
{
	namespace video
	{
		//! Where a constant buffer is on the device
		struct SConstantAddress
		{
			u64 Buffer = 0;			//!< the native buffer
			u64 Address = 0;		//!< in Direct3D 12 on the device, in Vulkan from the start of the buffer
		};

		//! Room for one constant buffer on the device
		struct SConstantMemory : public SConstantAddress
		{
			u8* Mapped = nullptr;	//!< null where it can not be written directly
			u32 Class = 0;			//!< of its size
		};

		//! Copies values to memory that is good for the commands recorded now only
		typedef std::function<bool(const void* data, u32 bytes, SConstantAddress& out)> CConstantStream;

		//! What the commands that use a constant buffer are recorded for. The device is done with each at its own pace.
		enum E_CONSTANT_QUEUE
		{
			ECQ_FRAME = 0,	//!< the frame, or the recording of a deferred context: CShaderConstantRecorder::startRecording()
			ECQ_PENDING,	//!< what the driver submits ahead of the frame
			ECQ_COMPUTE,	//!< the compute queue
			ECQ_COUNT
		};
		//! The last use on each queue, by the number that the device reaches when it is done. 0: none
		struct SConstantUses
		{
			u64 Last[ECQ_COUNT] = {};
		};

		//! The memory of the constant buffers of the materials, for one driver or deferred context
		/** The materials it drew hold on to what they use, on whatever thread they are deleted, also after the driver. */
		class CConstantHeap
		{
		public:
			virtual ~CConstantHeap() {}

			//! Whether writing over memory leaves what was drawn with it before as it is, as Direct3D 11 does.
			/** It is then only good for the recording that it was written in. Else a change takes new memory. */
			virtual bool isRenamed() const { return false; }

			virtual bool write(SConstantMemory& memory, const void* data, u32 bytes);

			//! \return Null when there is none left
			SConstantMemory* take(u32 bytes);

			//! It is not given out again before the device is done with all of these.
			void give(SConstantMemory* memory, const SConstantUses& uses);

			//! The device is done with this recording of ECQ_FRAME and those before it.
			void complete(u64 recording);

			//! Destroys all of it. The device has to be done with it; what materials still hold is never touched again.
			void close();

		protected:
			//! Makes a buffer. \param bytes What it should have, and what it got: at least `minimum`
			virtual bool create(u32& bytes, u32 minimum, SConstantMemory& out) = 0;
			virtual void destroy() = 0;
			//! What the device has reached on a queue other than ECQ_FRAME
			virtual u64 getCompleted(E_CONSTANT_QUEUE queue) const { return 0; }

		private:
			void reclaim();

			std::mutex Mutex;
			std::deque<SConstantMemory> Memory;
			std::vector<SConstantMemory*> Free[32];	//!< by the logarithm of the size
			std::vector<std::pair<SConstantUses, SConstantMemory*> > Used;	//!< with what to wait for
			u64 Completed[ECQ_COUNT] = {};
			u32 PageSize[32] = {};
			bool Closed = false;
		};

		//! The constant buffers of a material in one context
		/** Only what stays the same from one draw to the next gets a buffer of the material. What is new goes through memory
		that all materials share, as most of it changes with every draw: a buffer that is written over each time costs more
		than one for all of them does, with Direct3D 11 a lot more. */
		class CMaterialConstantBuffers : public IMaterialConstantBuffers
		{
		public:
			struct SBuffer
			{
				u64 Version = 0;	//!< SMaterialConstantBlock::getVersion() of the last draw
				u64 Drawn = 0;		//!< the recording of the last draw
				u64 Written = 0;	//!< the recording that Memory was written in, 0: not with these values
				SConstantAddress Address;
				SConstantMemory* Memory = nullptr;
			};

			CMaterialConstantBuffers(const std::shared_ptr<const void>& context, const std::shared_ptr<CConstantHeap>& heap, u32 count);
			virtual ~CMaterialConstantBuffers();
			virtual bool isOrphan() const override { return Alive.expired(); }

			SBuffer& getBuffer(u32 memory) { return More ? More[memory] : Few[memory]; }

			SConstantUses Uses;

			//! For Direct3D 12: a descriptor table with these buffers, good for one recording and one heap
			struct STable
			{
				u64 Recording = 0;
				u64 Heap = 0;
				u64 Table = 0;
				u64 Addresses[8] = {};
			};
			std::vector<STable> Tables;

		private:
			SBuffer Few[4];					//!< side by side with the rest, as this is read for every draw
			std::unique_ptr<SBuffer[]> More;	//!< instead, for more than that
			const u32 Count;
			const std::weak_ptr<const void> Alive;	//!< holds on to the address, so no other context can have it
			const std::shared_ptr<CConstantHeap> Heap;
		};

		//! The shader constants of what one driver or deferred context records
		/** A draw takes those of its material, SMaterial::Constants, and the callback of the material type writes there. A
		material that the application gave none has them from its first draw on (SMaterialConstants::prepare()). Those of
		the built-in types are kept here for each type. */
		class CShaderConstantRecorder
		{
			//! What there is for each material type
			struct SEntry
			{
				struct SShared
				{
					SConstantMemory* Memory = nullptr;
					u64 Written = 0;	//!< the recording
				};
				std::vector<SShared> Shared;	//!< for the values that change, where memory is renamed: by SShaderConstantBuffer::Memory
				std::vector<u8> Values;			//!< what is in there

				SMaterialConstantBlock* Kept = nullptr;	//!< what the last draw of the type had
				bool KeptChanged = false;				//!< without new versions: those are only for a draw of Kept itself
			};
			struct SCurrent
			{
				SMaterialConstantBlock* Written = nullptr;
				SMaterialConstantBlock* Read = nullptr;
				SEntry* Entry = nullptr;
				CMaterialConstantBuffers* Buffers = nullptr;
				bool Searched = false;					//!< Buffers is what there is
				bool Again = false;						//!< it was drawn in this recording already
				bool Settles = false;					//!< takes what the callback leaves out from the last draw of the type
				bool Locked = false;
			};

		public:
			CShaderConstantRecorder() : Context(std::make_shared<char>()) {}
			~CShaderConstantRecorder();
			CShaderConstantRecorder(const CShaderConstantRecorder&) = delete;
			CShaderConstantRecorder& operator=(const CShaderConstantRecorder&) = delete;

			//! One draw or dispatch, from ahead of its callback until its constant buffers are bound
			/** Outside of it the setters do nothing. A callback may draw something else meanwhile. */
			class CScope
			{
			public:
				/** \param layout Null for a material without constants
				\param callback Whether something is going to set constants before the upload. */
				CScope(CShaderConstantRecorder& recorder, const std::shared_ptr<const SShaderConstantLayout>& layout,
					const SMaterial& material, bool callback)
					: Recorder(recorder), Outer(recorder.Current)
				{
					++recorder.Depth;
					recorder.begin(layout, material, callback);
				}
				~CScope()
				{
					Recorder.end();
					Recorder.Current = Outer;
					--Recorder.Depth;
				}
				CScope(const CScope&) = delete;
				CScope& operator=(const CScope&) = delete;

			private:
				CShaderConstantRecorder& Recorder;
				const SCurrent Outer;
			};

			//! What the draw has. Only in a CScope with a layout.
			const SMaterialConstantBlock& get()
			{
				settle();
				return *Current.Read;
			}

			//! What the setters write to: null outside a draw, and in one without a callback.
			SMaterialConstantBlock* getWritten() const { return Current.Written; }

			//! Where a dispatch goes that is not recorded with the draws
			struct STarget
			{
				E_CONSTANT_QUEUE Queue;
				u64 Value;						//!< see SConstantUses
				const CConstantStream& Stream;	//!< for these commands
			};

			//! What to bind for this draw or dispatch, written first if the values have changed
			/** \param target Null: with the draws
			\return False when out of memory */
			bool getAddress(const SShaderConstantBuffer& buffer, SConstantAddress& out, const STarget* target = nullptr);

			//! The table of this draw at an index of its own, null unless the material is drawn more than once in a recording.
			CMaterialConstantBuffers::STable* getTable(size_t index);

			//! Another frame, or another recording of a deferred context
			/** \param slot Of what the device is done with: the number of the recording that was in there, 0 at first. Takes that of
			the new one. */
			void startRecording(u64& slot)
			{
				if (Heap)
					Heap->complete(slot);
				slot = ++Recording;
			}
			u64 getRecording() const { return Recording; }

			//! Only once, before the first draw
			/** \param stream Not where the memory of the heap is renamed */
			void setHeap(const std::shared_ptr<CConstantHeap>& heap, const CConstantStream& stream = CConstantStream())
			{
				Heap = heap;
				Stream = stream;
			}
			//! Once the device is done with all of it
			void closeHeap();

			//! The id of a variable of the material being drawn. Says so once per name if there is none.
			s32 getID(const c8* name, E_SHADER_TYPE stage) const;
			s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const
			{
				return Current.Read ? Current.Read->getLayout()->getBufferID(name, stage) : -1;
			}

		private:
			std::unordered_map<const SShaderConstantLayout*, SEntry> Entries;
			SCurrent Current;
			std::shared_ptr<const void> Context;	//!< who this is, for the materials
			std::shared_ptr<CConstantHeap> Heap;
			CConstantStream Stream;	//!< for the draws
			u64 Recording = 1;
			std::vector<std::vector<u64> > Touched;	//!< of this draw and those around it, see SMaterialConstantBlock::note()
			size_t Depth = 0;
			bool WarnedLayout = false;

			void begin(const std::shared_ptr<const SShaderConstantLayout>& layout, const SMaterial& material, bool callback);
			void end();
			void settle();
			//! Null for the first draw of a material: many are gone after it.
			CMaterialConstantBuffers* getBuffers();
			bool writeShared(const SShaderConstantBuffer& declared, const CConstantStream& stream, SConstantAddress& out);
		};

		//! The material that a driver draws with. It has the constants of the one it was set from, not a copy of them.
		struct SDrawnMaterial : public SMaterial
		{
			SDrawnMaterial() { Constants.setRefers(); }
			SDrawnMaterial(const SMaterial& material) : SDrawnMaterial() { *this = material; }
			SDrawnMaterial(const SDrawnMaterial& other) : SDrawnMaterial() { *this = other; }
			SDrawnMaterial& operator=(const SDrawnMaterial& other) { return *this = static_cast<const SMaterial&>(other); }

			SDrawnMaterial& operator=(const SMaterial& material)
			{
				// The built-in types set theirs themselves.
				if (material.MaterialType > EMT_ONETEXTURE_BLEND)
					material.Constants.prepare();
				SMaterial::operator=(material);
				return *this;
			}
		};

		//! \param constants Null outside a draw
		void setConstantRegisters(SMaterialConstantBlock* constants, const f32* values, s32 startRegister, s32 count, E_SHADER_TYPE stage);

		//! The part of IMaterialRendererServices about constants, the same for Direct3D 11, 12 and Vulkan
		/** \tparam T IMaterialRendererServices or an interface derived from it */
		template <class T> class CShaderConstantServices : public T
		{
		public:
// One stage: the id, a setter for each type, and the one by register.
#define IRR_CONSTANT_SETTER(STAGE, TYPE, VALUE) \
			virtual bool set##STAGE##ShaderConstant(s32 index, const VALUE* values, int count) override \
			{ return ConstantRecorder.getWritten() && ConstantRecorder.getWritten()->set(index, values, count, TYPE); }
#define IRR_CONSTANT_STAGE(STAGE, TYPE) \
			virtual s32 get##STAGE##ShaderConstantID(const c8* name) override { return ConstantRecorder.getID(name, TYPE); } \
			IRR_CONSTANT_SETTER(STAGE, TYPE, f32) \
			IRR_CONSTANT_SETTER(STAGE, TYPE, s32) \
			IRR_CONSTANT_SETTER(STAGE, TYPE, u32) \
			IRR_CONSTANT_SETTER(STAGE, TYPE, f64) \
			IRR_CONSTANT_SETTER(STAGE, TYPE, s64) \
			IRR_CONSTANT_SETTER(STAGE, TYPE, u64) \
			virtual void set##STAGE##ShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) override \
			{ setConstantRegisters(ConstantRecorder.getWritten(), data, startRegister, constantAmount, TYPE); }

			IRR_CONSTANT_STAGE(Vertex, EST_VERTEX_SHADER)
			IRR_CONSTANT_STAGE(Pixel, EST_PIXEL_SHADER)
			IRR_CONSTANT_STAGE(Geometry, EST_GEOMETRY_SHADER)
			IRR_CONSTANT_STAGE(Hull, EST_HULL_SHADER)
			IRR_CONSTANT_STAGE(Domain, EST_DOMAIN_SHADER)
			IRR_CONSTANT_STAGE(Compute, EST_COMPUTE_SHADER)
#undef IRR_CONSTANT_STAGE
#undef IRR_CONSTANT_SETTER

			virtual s32 getShaderConstantBufferID(const c8* name, E_SHADER_TYPE stage) override
			{
				return ConstantRecorder.getBufferID(name, stage);
			}
			virtual bool setShaderConstantBuffer(s32 id, const void* data, u32 bytes, E_SHADER_TYPE stage, u32 offset = 0) override
			{
				return ConstantRecorder.getWritten() && ConstantRecorder.getWritten()->setBuffer(id, data, bytes, stage, offset);
			}

		protected:
			CShaderConstantRecorder ConstantRecorder;
		};
	}
}

#endif
