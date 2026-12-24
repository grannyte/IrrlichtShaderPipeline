// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __I_GPU_PROGRAMMING_SERVICES_H_INCLUDED__
#define __I_GPU_PROGRAMMING_SERVICES_H_INCLUDED__

#include "EShaderTypes.h"
#include "EMaterialTypes.h"
#include "EPrimitiveTypes.h"
#include "path.h"
#include "irrArray.h"

#include "IVertexDescriptor.h"
namespace irr
{
	namespace io
	{
		class IReadFile;
	} // end namespace io

	namespace video
	{
		class IVideoDriver;
		class IShaderConstantSetCallBack;

		//! Enumeration for different types of shading languages
		enum E_GPU_SHADING_LANGUAGE
		{
			//! The default language, so HLSL for Direct3D and GLSL for OpenGL.
			EGSL_DEFAULT = 0,

			//! Cg shading language.*/
			EGSL_CG,

			//!Precompiled
			EGSL_PCMP
		};

		//! The HLSL source of one shader stage.
		struct SShaderStage
		{
			//! 0 or empty: the stage is not used.
			const c8* Source = 0;
			const c8* EntryPoint = "main";

			bool isUsed() const { return Source && Source[0]; }
		};

		//! See IGPUProgrammingServices::addMeshShaderMaterial().
		struct SMeshShaderDesc
		{
			//! Decides how many groups of the mesh shader run. Optional.
			SShaderStage Amplification;
			SShaderStage Mesh;
			SShaderStage Pixel;
			IShaderConstantSetCallBack* Callback = 0;
			//! Gives the blending.
			E_MATERIAL_TYPE BaseMaterial = EMT_SOLID;
			//! Passed to the callback.
			s32 UserData = 0;
		};

		//! What runs when a ray hits a triangle, see SRayTracingDesc.
		struct SRayHitGroup
		{
			//! For the nearest hit, once it is known. Optional.
			SShaderStage ClosestHit;
			//! For every hit on the way with an instance whose SRayInstance::Opaque is false, in any order. Optional.
			/** IgnoreHit() makes the ray go on as if nothing was there, for an alpha test. */
			SShaderStage AnyHit;
		};

		//! See IGPUProgrammingServices::addRayTracingMaterial().
		struct SRayTracingDesc
		{
			//! Runs once for each ray of IVideoDriver::dispatchRays(). The only shader that has to be there.
			SShaderStage RayGeneration;
			//! For rays that hit nothing: MissShaderIndex of TraceRay() counts these. An unused one does nothing.
			core::array<SShaderStage> Miss;
			//! SRayInstance::HitGroup tells which of these a hit runs. One without shaders does nothing.
			core::array<SRayHitGroup> HitGroups;
			//! Bytes of the largest payload a shader passes to TraceRay().
			u32 MaxPayloadSize = 32;
			//! How deep TraceRay() is nested. 1: only the ray generation shader calls it.
			/** At most getDriverAttributes() "MaxRayRecursion", which may be 1: a loop in the ray generation shader
			follows a ray over several bounces on every device, and is faster. Tracing deeper than this is
			undefined, and may hang the GPU. */
			u32 MaxRecursion = 1;
			IShaderConstantSetCallBack* Callback = 0;
			//! Passed to the callback.
			s32 UserData = 0;
		};

		//! Interface making it possible to create and use programs running on the GPU.
		class IGPUProgrammingServices
		{
		public:

			//! Destructor
			virtual ~IGPUProgrammingServices() {}

			//! Adds a new high-level shading material renderer to the VideoDriver.
			/** Currently only HLSL/D3D9 and GLSL/OpenGL are supported.
			\param vertexShaderProgram String containing the source of the vertex
			shader program. This can be 0 if no vertex program shall be used.
			\param vertexShaderEntryPointName Name of the entry function of the
			vertexShaderProgram (p.e. "main")
			\param vsCompileTarget Vertex shader version the high level shader
			shall be compiled to.
			\param pixelShaderProgram String containing the source of the pixel
			shader program. This can be 0 if no pixel shader shall be used.
			\param pixelShaderEntryPointName Entry name of the function of the
			pixelShaderProgram (p.e. "main")
			\param psCompileTarget Pixel shader version the high level shader
			shall be compiled to.
			\param geometryShaderProgram String containing the source of the
			geometry shader program. This can be 0 if no geometry shader shall be
			used.
			\param geometryShaderEntryPointName Entry name of the function of the
			geometryShaderProgram (p.e. "main")
			\param gsCompileTarget Geometry shader version the high level shader
			shall be compiled to.
			\param inType Type of vertices passed to geometry shader
			\param outType Type of vertices created by geometry shader
			\param verticesOut Maximal number of vertices created by geometry
			shader. If 0, maximal number supported is assumed.
			\param callback Pointer to an implementation of
			IShaderConstantSetCallBack in which you can set the needed vertex,
			pixel, and geometry shader program constants. Set this to 0 if you
			don't need this.
			\param baseMaterial Base material which renderstates will be used to
			shade the material.
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\param shaderLang a type of shading language used in current shader.
			\return Number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an error
			occured, e.g. if a shader program could not be compiled or a compile
			target is not reachable. The error strings are then printed to the
			error log and can be catched with a custom event receiver. */
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,

				const c8* vertexShaderEntryPointName,

				E_VERTEX_SHADER_TYPE vsCompileTarget,

				const c8* pixelShaderProgram,

				const c8* pixelShaderEntryPointName,

				E_PIXEL_SHADER_TYPE psCompileTarget,

				const c8* geometryShaderProgram,

				const c8* geometryShaderEntryPointName = "main",

				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,

				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,

				u32 verticesOut = 0,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = 0,
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const c8* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = 0,
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const c8* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				const c8* hullShaderProgram = 0,
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				const c8* domainShaderProgram = 0,
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			//! convenience function for use without geometry shaders
			s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,

				const c8* vertexShaderEntryPointName = "main",

				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,

				const c8* pixelShaderProgram = 0,

				const c8* pixelShaderEntryPointName = "main",

				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0,
				E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT)
			{
				return addHighLevelShaderMaterial(
					vertexShaderProgram, vertexShaderEntryPointName,
					vsCompileTarget, pixelShaderProgram,
					pixelShaderEntryPointName, psCompileTarget,
					0, "main", EGST_GS_4_0,
					scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0,
					callback, baseMaterial, NULL, userData, shadingLang);
			}

			//! convenience function for use with many defaults, without geometry shader
			/** All shader names are set to "main" and compile targets are shader
			type 1.1.
			*/
			s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,

				const c8* pixelShaderProgram = 0,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0)
			{
				return addHighLevelShaderMaterial(
					vertexShaderProgram, "main",
					EVST_VS_1_1, pixelShaderProgram,
					"main", EPST_PS_1_1,
					0, "main", EGST_GS_4_0,
					scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0,
					callback, baseMaterial, NULL, userData);
			}

			//! convenience function for use with many defaults, with geometry shader
			/** All shader names are set to "main" and compile targets are shader
			type 1.1 and geometry shader 4.0.
			*/
			s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram,

				const c8* pixelShaderProgram = 0,

				const c8* geometryShaderProgram = 0,

				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,

				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,

				u32 verticesOut = 0,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0)
			{
				return addHighLevelShaderMaterial(
					vertexShaderProgram, "main",
					EVST_VS_1_1, pixelShaderProgram,
					"main", EPST_PS_1_1,
					geometryShaderProgram, "main", EGST_GS_4_0,
					inType, outType, verticesOut,
					callback, baseMaterial, NULL, userData);
			}

			//! Like IGPUProgrammingServices::addShaderMaterial(), but loads from files.
			/** \param vertexShaderProgramFileName Text file containing the source
			of the vertex shader program. Set to empty string if no vertex shader
			shall be created.
			\param vertexShaderEntryPointName Name of the entry function of the
			vertexShaderProgram  (p.e. "main")
			\param vsCompileTarget Vertex shader version the high level shader
			shall be compiled to.
			\param pixelShaderProgramFileName Text file containing the source of
			the pixel shader program. Set to empty string if no pixel shader shall
			be created.
			\param pixelShaderEntryPointName Entry name of the function of the
			pixelShaderProgram (p.e. "main")
			\param psCompileTarget Pixel shader version the high level shader
			shall be compiled to.
			\param geometryShaderProgramFileName Name of the source of
			the geometry shader program. Set to empty string if no geometry shader
			shall be created.
			\param geometryShaderEntryPointName Entry name of the function of the
			geometryShaderProgram (p.e. "main")
			\param gsCompileTarget Geometry shader version the high level shader
			shall be compiled to.
			\param inType Type of vertices passed to geometry shader
			\param outType Type of vertices created by geometry shader
			\param verticesOut Maximal number of vertices created by geometry
			shader. If 0, maximal number supported is assumed.
			\param callback Pointer to an implementation of
			IShaderConstantSetCallBack in which you can set the needed vertex,
			pixel, and geometry shader program constants. Set this to 0 if you
			don't need this.
			\param baseMaterial Base material which renderstates will be used to
			shade the material.
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\param shaderLang a type of shading language used in current shader.
			\return Number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an error
			occured, e.g. if a shader program could not be compiled or a compile
			target is not reachable. The error strings are then printed to the
			error log and can be catched with a custom event receiver. */
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName,

				const c8* vertexShaderEntryPointName,

				E_VERTEX_SHADER_TYPE vsCompileTarget,

				const io::path& pixelShaderProgramFileName,

				const c8* pixelShaderEntryPointName,

				E_PIXEL_SHADER_TYPE psCompileTarget,

				const io::path& geometryShaderProgramFileName,

				const c8* geometryShaderEntryPointName = "main",

				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,

				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,

				u32 verticesOut = 0,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			//! Now with hull and domain Shader
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFile,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				const io::path& pixelShaderProgramFile = "",
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const io::path& geometryShaderProgramFileName = "",
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				const io::path& hullShaderProgram = "",
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				const io::path& domainShaderProgram = "",
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			//! convenience function for use without geometry shaders
			s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName,

				const c8* vertexShaderEntryPointName = "main",

				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,

				const io::path& pixelShaderProgramFileName = "",

				const c8* pixelShaderEntryPointName = "main",

				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,

				s32 userData = 0,
				E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT)
			{
				return addHighLevelShaderMaterialFromFiles(
					vertexShaderProgramFileName, vertexShaderEntryPointName,
					vsCompileTarget, pixelShaderProgramFileName,
					pixelShaderEntryPointName, psCompileTarget,
					"", "main", EGST_GS_4_0,
					scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0,
					callback, baseMaterial, NULL, userData, shadingLang);
			}

			//! convenience function for use with many defaults, without geometry shader
			/** All shader names are set to "main" and compile targets are shader
			type 1.1.
			*/
			s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName,

				const io::path& pixelShaderProgramFileName = "",

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0)
			{
				return addHighLevelShaderMaterialFromFiles(
					vertexShaderProgramFileName, "main", EVST_VS_1_1,
					pixelShaderProgramFileName, "main", EPST_PS_1_1,
					"", "main", EGST_GS_4_0,
					scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0,
					callback, baseMaterial, NULL, userData);
			}

			//! convenience function for use with many defaults, with geometry shader
			/** All shader names are set to "main" and compile targets are shader
			type 1.1 and geometry shader 4.0.
			*/
			s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName,

				const io::path& pixelShaderProgramFileName = "",

				const io::path& geometryShaderProgramFileName = "",

				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,

				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,

				u32 verticesOut = 0,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,

				IVertexDescriptor* vertexTypeOut = NULL,

				s32 userData = 0)
			{
				return addHighLevelShaderMaterialFromFiles(
					vertexShaderProgramFileName, "main",
					EVST_VS_1_1, pixelShaderProgramFileName,
					"main", EPST_PS_1_1,
					geometryShaderProgramFileName, "main", EGST_GS_4_0,
					inType, outType, verticesOut,
					callback, baseMaterial, vertexTypeOut, userData);
			}

			//! Like IGPUProgrammingServices::addShaderMaterial(), but loads from files.
			/** \param vertexShaderProgram Text file handle containing the source
			of the vertex shader program. Set to 0 if no vertex shader shall be
			created.
			\param vertexShaderEntryPointName Name of the entry function of the
			vertexShaderProgram
			\param vsCompileTarget Vertex shader version the high level shader
			shall be compiled to.
			\param pixelShaderProgram Text file handle containing the source of
			the pixel shader program. Set to 0 if no pixel shader shall be created.
			\param pixelShaderEntryPointName Entry name of the function of the
			pixelShaderProgram (p.e. "main")
			\param psCompileTarget Pixel shader version the high level shader
			shall be compiled to.
			\param geometryShaderProgram Text file handle containing the source of
			the geometry shader program. Set to 0 if no geometry shader shall be
			created.
			\param geometryShaderEntryPointName Entry name of the function of the
			geometryShaderProgram (p.e. "main")
			\param gsCompileTarget Geometry shader version the high level shader
			shall be compiled to.
			\param inType Type of vertices passed to geometry shader
			\param outType Type of vertices created by geometry shader
			\param verticesOut Maximal number of vertices created by geometry
			shader. If 0, maximal number supported is assumed.
			\param callback Pointer to an implementation of
			IShaderConstantSetCallBack in which you can set the needed vertex and
			pixel shader program constants. Set this to 0 if you don't need this.
			\param baseMaterial Base material which renderstates will be used to
			shade the material.
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\param shaderLang a type of shading language used in current shader.
			\return Number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an
			error occured, e.g. if a shader program could not be compiled or a
			compile target is not reachable. The error strings are then printed to
			the error log and can be catched with a custom event receiver. */
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram,
				const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget,
				io::IReadFile* pixelShaderProgram,
				const c8* pixelShaderEntryPointName,
				E_PIXEL_SHADER_TYPE psCompileTarget,
				io::IReadFile* geometryShaderProgram,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0,
				E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram,
				const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,
				io::IReadFile* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = "main",
				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				io::IReadFile* geometryShaderProgram = 0,
				const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,

				io::IReadFile* hullShaderProgram = 0,
				const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,

				io::IReadFile* domainShaderProgram = 0,
				const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) = 0;

			//! convenience function for use without geometry shaders
			s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram,

				const c8* vertexShaderEntryPointName = "main",

				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1,

				io::IReadFile* pixelShaderProgram = 0,

				const c8* pixelShaderEntryPointName = "main",

				E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,

				IShaderConstantSetCallBack* callback = 0,

				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,

				s32 userData = 0,
				E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT)
			{
				return addHighLevelShaderMaterialFromFiles(
					vertexShaderProgram, vertexShaderEntryPointName,
					vsCompileTarget, pixelShaderProgram,
					pixelShaderEntryPointName, psCompileTarget,
					0, "main", EGST_GS_4_0,
					scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0,
					callback, baseMaterial, NULL, userData, shadingLang);
			}

			//! Adds a new ASM shader material renderer to the VideoDriver
			/** Note that it is a good idea to call IVideoDriver::queryFeature() in
			advance to check if the IVideoDriver supports the vertex and/or pixel
			shader version your are using.

			The material is added to the VideoDriver like with
			IVideoDriver::addMaterialRenderer() and can be used like it had been
			added with that method.
			\param vertexShaderProgram String containing the source of the vertex
			shader program. This can be 0 if no vertex program shall be used.

			For DX8 programs, the will always input registers look like this: v0:
			position, v1: normal, v2: color, v3: texture cooridnates, v4: texture
			coordinates 2 if available.

			For DX9 programs, you can manually set the registers using the dcl_
			statements.
			\param pixelShaderProgram String containing the source of the pixel
			shader program. This can be 0 if you don't want to use a pixel shader.
			\param callback Pointer to an implementation of
			IShaderConstantSetCallBack in which you can set the needed vertex and
			pixel shader program constants. Set this to 0 if you don't need this.
			\param baseMaterial Base material which renderstates will be used to
			shade the material.
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\return Returns the number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an
			error occured. -1 is returned for example if a vertex or pixel shader
			program could not be compiled, the error strings are then printed out
			into the error log, and can be catched with a custom event receiver. */
			virtual s32 addShaderMaterial(const c8* vertexShaderProgram = 0,
				const c8* pixelShaderProgram = 0,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) = 0;

			//! Like IGPUProgrammingServices::addShaderMaterial(), but loads from files.
			/** \param vertexShaderProgram Text file containing the source of the
			vertex shader program. Set to 0 if no shader shall be created.
			\param pixelShaderProgram Text file containing the source of the pixel
			shader program. Set to 0 if no shader shall be created.
			\param callback Pointer to an IShaderConstantSetCallback object to
			which the OnSetConstants function is called.
			\param baseMaterial baseMaterial
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\return Returns the number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an
			error occured. -1 is returned for example if a vertex or pixel shader
			program could not be compiled, the error strings are then printed out
			into the error log, and can be catched with a custom event receiver. */
			virtual s32 addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram,
				io::IReadFile* pixelShaderProgram,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) = 0;

			//! Like IGPUProgrammingServices::addShaderMaterial(), but loads from files.
			/** \param vertexShaderProgramFileName Text file name containing the
			source of the vertex shader program. Set to 0 if no shader shall be
			created.
			\param pixelShaderProgramFileName Text file name containing the source
			of the pixel shader program. Set to 0 if no shader shall be created.
			\param callback Pointer to an IShaderConstantSetCallback object on
			which the OnSetConstants function is called.
			\param baseMaterial baseMaterial
			\param userData a user data int. This int can be set to any value and
			will be set as parameter in the callback method when calling
			OnSetConstants(). In this way it is easily possible to use the same
			callback method for multiple materials and distinguish between them
			during the call.
			\return Returns the number of the material type which can be set in
			SMaterial::MaterialType to use the renderer. -1 is returned if an
			error occured. -1 is returned for example if a vertex or pixel shader
			program could not be compiled, the error strings are then printed out
			into the error log, and can be catched with a custom event receiver. */
			virtual s32 addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName,
				const io::path& pixelShaderProgramFileName,
				IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID,
				s32 userData = 0) = 0;


			virtual s32 addComputeShader(const c8* computeShaderProgram,
												const c8* computeShaderEntryPointName = "main",
												E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
												IShaderConstantSetCallBack* callback = 0,
												s32 userData = 0) = 0;

			virtual s32 addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
								const c8* computeShaderEntryPointName = "main",
								E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
								IShaderConstantSetCallBack* callback = 0,
								s32 userData = 0) = 0;

			//! Adds a material whose vertices and primitives come from a mesh shader. EVDF_MESH_SHADER: D3D12 and Vulkan.
			/** The mesh and the pixel stage have to be there. All are compiled as shader model 6.5 at least.
			Only IVideoDriver::dispatchMesh() and dispatchMeshIndirect() draw with it, and they take no other
			material.

			Textures, samplers and the buffers of bindGraphicsBuffer() have the registers they have in every
			stage. The callback sets the constants of the mesh shader with the calls for the vertex shader
			(setVertexShaderConstant()...) and those of the amplification shader with the calls for the hull
			shader. Stages may have a constant buffer at the same b# register: each has its own.
			\return The number for SMaterial::MaterialType, or -1. The reason is in the log. */
			virtual s32 addMeshShaderMaterial(const SMeshShaderDesc& desc) { return -1; }

			//! Adds a material for IVideoDriver::dispatchRays(). EVDF_RAY_TRACING_PIPELINE: D3D12 and Vulkan.
			/** For scenes whose hits need many different shaders: TraceRay() finds and runs the one of the triangle. With a
			few, a compute shader with RayQuery is simpler and often faster.

			Each function is marked with its stage, [shader("raygeneration")], "miss", "closesthit" or "anyhit". Several
			stages may name the same source with different entry points: it is compiled once.

			All the shaders have the registers and constants of a compute shader, and share them: what one declares at t3
			is t3 in the others too, and a constant buffer has to be the same in each that declares it. The
			callback sets constants with the calls for the compute shader (setComputeShaderConstant()...). With several
			sources give every resource its register: a compiler that chooses one knows its own source only.
			What differs between objects is read from buffers with InstanceID(), InstanceIndex() and GeometryIndex(), textures
			with IVideoDriver::getBindlessIndex(). Intersection and callable shaders are not supported.
			\return The number for SMaterial::MaterialType, or -1. The reason is in the log. */
			virtual s32 addRayTracingMaterial(const SRayTracingDesc& desc) { return -1; }
		};
	} // end namespace video
} // end namespace irr

#endif
