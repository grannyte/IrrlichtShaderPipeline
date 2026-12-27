// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_SHADER_CONSTANT_SERVICES_H_INCLUDED__
#define __C_SHADER_CONSTANT_SERVICES_H_INCLUDED__

#include "IMaterialRendererServices.h"
#include "SMaterial.h"
#include <unordered_map>

namespace irr
{
	namespace video
	{
		//! The shader constants of what one driver or deferred context records
		/** A material without SMaterial::Constants takes those kept here for its type, which stay from one draw to the
		next. One with them is drawn with its own; the callback of its type, if any, writes over a copy. */
		class CShaderConstantRecorder
		{
		public:
			//! One draw or dispatch, from ahead of its callback until its constants are uploaded
			/** Outside of it the setters do nothing. A callback may draw something else meanwhile. */
			class CScope
			{
			public:
				/** \param layout Null for a material without constants
				\param callback Whether something is going to set constants before the upload. */
				CScope(CShaderConstantRecorder& recorder, const std::shared_ptr<const SShaderConstantLayout>& layout,
					const SMaterial& material, bool callback)
					: Recorder(recorder), Written(recorder.Written), Read(recorder.Read)
				{
					recorder.begin(layout, material, callback);
				}
				~CScope()
				{
					Recorder.Written = Written;
					Recorder.Read = Read;
				}
				CScope(const CScope&) = delete;
				CScope& operator=(const CScope&) = delete;

			private:
				CShaderConstantRecorder& Recorder;
				SMaterialConstants* const Written;
				const SMaterialConstants* const Read;
			};

			//! What to upload. Only in a CScope with a layout.
			const SMaterialConstants& get() const { return *Read; }

			//! What the setters write to: null outside a draw, and while a material is drawn with its own as they are.
			SMaterialConstants* getWritten() const { return Written; }

			//! Whether `material` has constants for the shaders of this layout
			static bool isOwn(const std::shared_ptr<const SShaderConstantLayout>& layout, const SMaterial& material)
			{
				return layout && material.Constants.getLayout() == layout;
			}

			//! The id of a variable of the material being drawn. Says so once per name if there is none.
			s32 getID(const c8* name, E_SHADER_TYPE stage) const;
			s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const { return Read ? Read->getBufferID(name, stage) : -1; }

		private:
			struct SEntry
			{
				SMaterialConstants Kept;	//!< for the materials without their own
				SMaterialConstants Copy;	//!< of those of a material, for the callback to write over
			};
			std::unordered_map<const SShaderConstantLayout*, SEntry> Entries;
			SMaterialConstants* Written = nullptr;
			const SMaterialConstants* Read = nullptr;
			bool WarnedLayout = false;

			void begin(const std::shared_ptr<const SShaderConstantLayout>& layout, const SMaterial& material, bool callback);
		};

		//! \param constants Null outside a draw
		void setConstantRegisters(SMaterialConstants* constants, const f32* values, s32 startRegister, s32 count, E_SHADER_TYPE stage);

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
