// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CShaderConstantServices.h"
#include "os.h"
#include <mutex>
#include <set>

namespace irr
{
	namespace video
	{
		void CShaderConstantRecorder::begin(const std::shared_ptr<const SShaderConstantLayout>& layout,
			const SMaterial& material, bool callback)
		{
			Written = nullptr;
			Read = nullptr;
			if (!layout)
				return;
			const bool own = isOwn(layout, material);
			if (own && !callback)
			{
				Read = &material.Constants;
				return;
			}
			if (!own && !material.Constants.empty() && !WarnedLayout)
			{
				WarnedLayout = true;
				os::Printer::log("SMaterial::Constants are for another material type and are not used. Call "
					"IVideoDriver::createMaterialConstants() after setting SMaterial::MaterialType", ELL_WARNING);
			}

			SEntry& entry = Entries[layout.get()];
			SMaterialConstants& written = own ? entry.Copy : entry.Kept;
			if (written.empty())
				written = SMaterialConstants(layout);
			if (own)
				written.copyValues(material.Constants);
			Written = &written;
			Read = &written;
		}

		s32 CShaderConstantRecorder::getID(const c8* name, E_SHADER_TYPE stage) const
		{
			if (!Read || !name)
				return -1;
			const s32 id = Read->getID(name, stage);
			if (id >= 0)
				return id;

			static std::mutex mutex;
			static std::set<core::stringc> said;
			std::lock_guard<std::mutex> lock(mutex);
			static const c8* const stages[EST_COUNT] = { "vertex", "geometry", "pixel", "hull", "domain", "compute" };
			core::stringc message = "No constant of this name in the ";
			message += stages[SShaderConstantLayout::getStage(stage)];
			message += " shader, or nothing there reads it: ";
			message += name;
			if (said.insert(message).second)
				os::Printer::log(message.c_str(), ELL_WARNING);
			return -1;
		}

		void setConstantRegisters(SMaterialConstants* constants, const f32* values, s32 startRegister, s32 count, E_SHADER_TYPE stage)
		{
			static std::atomic<bool> said(false);
			if (constants && (startRegister < 0 || count <= 0 || !constants->setRegisters(values, startRegister, count, stage)) &&
				!said.exchange(true))
				os::Printer::log("Setting shader constants by register: the shader has none at this register", ELL_WARNING);
		}
	}
}
