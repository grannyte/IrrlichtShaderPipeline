#include "CD3D11CallBridge.h"

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "os.h"
#include "CD3D11Driver.h"
#include "CD3D11Texture.h"
#include "CD3D11VertexDescriptor.h"

#include <d3d11.h>
#include <mutex>
#include <vector>

namespace
{
	//! In StageTextures: no texture has this address, so the slot is bound again whatever is wanted.
	irr::video::ITexture* const UnknownTexture = reinterpret_cast<irr::video::ITexture*>(~static_cast<size_t>(0));

	// Function-local statics: no init-order dependency, and no member added to any class.
	std::mutex& liveBridgeMutex() { static std::mutex m; return m; }
	std::vector<irr::video::CD3D11CallBridge*>& liveBridges()
	{
		static std::vector<irr::video::CD3D11CallBridge*> v;
		return v;
	}
}

namespace irr
{
	namespace video
	{
		CD3D11CallBridge::CD3D11CallBridge(ID3D11Device* device, CD3D11Driver* driver, ID3D11DeviceContext* explicitContext)
			: Context(NULL), Device(device), Device1(NULL), Device3(NULL), Driver(driver), InputLayout(NULL),
			Topology(D3D_PRIMITIVE_TOPOLOGY_UNDEFINED), VtxDescriptor(NULL), ShaderByteCode(NULL), ShaderByteCodeSize(0)
		{
			if (Device)
			{
				Device->AddRef();
				Device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&Device1));
				Device->QueryInterface(__uuidof(ID3D11Device3), reinterpret_cast<void**>(&Device3));
				if (explicitContext)
				{
					// Used for a deferred recording context: target the
					// caller-supplied (deferred) ID3D11DeviceContext instead
					// of the immediate one, so this bridge's cached state
					// (blend/rasterizer/depthstencil/sampler/shaders/
					// input layout) tracks the deferred context's own
					// history, not the immediate context's. Sharing one
					// CD3D11CallBridge between an immediate and a deferred
					// context would cause it to wrongly skip real D3D11
					// calls it believes are already applied.
					Context = explicitContext;
					Context->AddRef();
				}
				else
				{
					Device->GetImmediateContext(&Context);
				}
			}

			for (int i = 0; i < EST_COUNT; ++i)
				shaders[i] = NULL;
			ZeroMemory(ConstantBuffers, sizeof(ConstantBuffers));

			ZeroMemory(CurrentTextures, sizeof(CurrentTextures[0]) * MATERIAL_MAX_TEXTURES);
			CurrentMultisampled = 0;
			ZeroMemory(SamplerStates, sizeof(SamplerStates[0]) * MATERIAL_MAX_TEXTURES);
			ZeroMemory(StageTextures, sizeof(StageTextures));
			ZeroMemory(StageSamplers, sizeof(StageSamplers));

			applyInitialStates();
			// The same for samplers: the context starts with none, whatever a default description says.
			memset(&SamplerDesc, 0xFF, sizeof(SamplerDesc));

			// Self-registration rather than a registry on the driver: no creation site can forget it.
			{
				std::lock_guard<std::mutex> lock(liveBridgeMutex());
				liveBridges().push_back(this);
			}
		}

		//! Pousse une premiere fois les etats caches vers le device.
		//!
		//! Le cache de ce bridge (DepthStencilDesc/BlendDesc/RasterizerDesc) demarre sur les valeurs
		//! de reset(), alors que le DEVICE, lui, demarre sur les valeurs par defaut de D3D11
		//! (DepthFunc = LESS, DepthWriteMask = ALL...). Sans cette premiere application, le cache
		//! MENT : les setters comparent le desc demande a une valeur que le device n'a jamais recue,
		//! concluent "deja applique" et sautent l'appel D3D11. Tout draw dont le materiau tombe pile
		//! sur les valeurs de reset() s'execute alors avec l'etat PAR DEFAUT du device.
		//!
		//! C'est exactement ce qui cassait les occlusion queries : le materiau de requete
		//! (profondeur activee, GREATER_EQUAL, ecriture desactivee) produit EXACTEMENT le desc de
		//! reset(), donc OMSetDepthStencilState n'etait jamais appele et la requete tournait avec le
		//! test LESS par defaut de D3D11 -- qui, en Z inverse (depth efface a 0.0), rejette tous les
		//! fragments : 0 pixel visible, quelle que soit la geometrie.
		void CD3D11CallBridge::applyInitialStates()
		{
			if (!Device || !Context)
				return;

			const SD3D11_DEPTH_STENCIL_DESC depthStencil;	// valeurs de reset()
			const SD3D11_BLEND_DESC blend;
			const SD3D11_RASTERIZER_DESC rasterizer;

			// Les setters court-circuitent quand le desc demande est egal au cache. On rend donc le
			// cache different de tout desc legitime, le temps de ces trois appels : ils passeront et
			// laisseront cache et device d'accord.
			memset(&DepthStencilDesc, 0xFF, sizeof(DepthStencilDesc));
			memset(&BlendDesc, 0xFF, sizeof(BlendDesc));
			memset(&RasterizerDesc, 0xFF, sizeof(RasterizerDesc));

			setDepthStencilState(depthStencil, 0);
			setBlendState(blend, SColorf());
			setRasterizerState(rasterizer);
		}

		CD3D11CallBridge::~CD3D11CallBridge()
		{
			{
				std::lock_guard<std::mutex> lock(liveBridgeMutex());
				std::vector<CD3D11CallBridge*>& live = liveBridges();
				for (size_t i = 0; i < live.size(); ++i)
				{
					if (live[i] == this)
					{
						live.erase(live.begin() + i);
						break;
					}
				}
			}

			// release blend states
			core::map<SD3D11_BLEND_DESC, ID3D11BlendState*>::Iterator bldIt = BlendMap.getIterator();
			while (!bldIt.atEnd())
			{
				if (bldIt->getValue())
					bldIt->getValue()->Release();
				bldIt++;
			}
			BlendMap.clear();

			// release rasterizer states
			core::map<SD3D11_RASTERIZER_DESC, ID3D11RasterizerState*>::Iterator rasIt = RasterizerMap.getIterator();
			while (!rasIt.atEnd())
			{
				if (rasIt->getValue())
					rasIt->getValue()->Release();
				rasIt++;
			}
			RasterizerMap.clear();

			// release depth stencil states
			core::map<SD3D11_DEPTH_STENCIL_DESC, ID3D11DepthStencilState*>::Iterator dsIt = DepthStencilMap.getIterator();
			while (!dsIt.atEnd())
			{
				if (dsIt->getValue())
					dsIt->getValue()->Release();
				dsIt++;
			}
			DepthStencilMap.clear();

			// release sampler states
			core::map<SD3D11_SAMPLER_DESC, ID3D11SamplerState*>::Iterator samIt = SamplerMap.getIterator();
			while (!samIt.atEnd())
			{
				if (samIt->getValue())
					samIt->getValue()->Release();
				samIt++;
			}
			SamplerMap.clear();

			// release input states
			for (auto& layout : LayoutMap)
			{
				if (layout.second)
					layout.second->Release();
			}
			LayoutMap.clear();

			if (Context)
				Context->Release();

			if (Device3)
				Device3->Release();
			if (Device1)
				Device1->Release();
			if (Device)
				Device->Release();
		}

		//! By E_SHADER_TYPE.
		typedef void (STDMETHODCALLTYPE ID3D11DeviceContext::*SetTextures)(UINT, UINT, ID3D11ShaderResourceView* const*);
		static const SetTextures setTextures[] = { &ID3D11DeviceContext::VSSetShaderResources,
			&ID3D11DeviceContext::GSSetShaderResources, &ID3D11DeviceContext::PSSetShaderResources,
			&ID3D11DeviceContext::HSSetShaderResources, &ID3D11DeviceContext::DSSetShaderResources,
			&ID3D11DeviceContext::CSSetShaderResources };

		void CD3D11CallBridge::bindBuffers(E_SHADER_TYPE stage, const SShader* shader)
		{
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				if (!(shader->buffersUsed & (1u << i)))
					continue;
				ID3D11ShaderResourceView* view = NULL;
				// A dispatch sets its own buffers afterwards; only a texture must not stay there.
				if (stage != EST_COMPUTE_SHADER)
					view = Driver->getGraphicsBufferView(i, (shader->typedBuffersUsed & (1u << i)) != 0);
				else if (StageTextures[stage][i] == UnknownTexture)
					continue;
				if (!view && !StageTextures[stage][i])
					continue;
				(Context->*setTextures[stage])(i, 1, &view);
				StageTextures[stage][i] = view ? UnknownTexture : NULL;
				HoldsBuffers = HoldsBuffers || view;
			}
		}

		void CD3D11CallBridge::unbindBuffers()
		{
			if (!HoldsBuffers)
				return;
			HoldsBuffers = false;
			ID3D11ShaderResourceView* const none = NULL;
			for (u32 stage = 0; stage < EST_COMPUTE_SHADER; ++stage)
				for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
					if (StageTextures[stage][i] == UnknownTexture)
					{
						(Context->*setTextures[stage])(i, 1, &none);
						StageTextures[stage][i] = NULL;
					}
		}

		void CD3D11CallBridge::bindResources(E_SHADER_TYPE stage, const SShader* shader, u32 textures, u32 samplers)
		{
			if (shader->buffersUsed)
			{
				bindBuffers(stage, shader);
				textures &= ~shader->buffersUsed;
			}

			typedef void (STDMETHODCALLTYPE ID3D11DeviceContext::*SetSamplers)(UINT, UINT, ID3D11SamplerState* const*);
			static const SetSamplers setSamplers[] = { &ID3D11DeviceContext::VSSetSamplers,
				&ID3D11DeviceContext::GSSetSamplers, &ID3D11DeviceContext::PSSetSamplers,
				&ID3D11DeviceContext::HSSetSamplers, &ID3D11DeviceContext::DSSetSamplers,
				&ID3D11DeviceContext::CSSetSamplers };

			// The runtime does not compare the kind of a texture with its declaration, and what is read then is anybody's guess.
			const u32 wrong = (CurrentMultisampled ^ shader->multisampledUsed) & textures;
			ITexture* current[MATERIAL_MAX_TEXTURES];
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				current[i] = CurrentTextures[i];
				if (current[i] && (wrong & (1u << i)))
				{
					if (shader->texturesUsed & (1u << i))
						Driver->warnMultisampleMismatch(current[i]->getName().getPath());
					current[i] = NULL;
				}
			}
			ID3D11ShaderResourceView* views[MATERIAL_MAX_TEXTURES];
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				// One call for each run of slots that differ.
				const u32 first = i;
				for (; i < MATERIAL_MAX_TEXTURES && (textures & (1u << i)) && StageTextures[stage][i] != current[i]; ++i)
				{
					views[i] = current[i] ? static_cast<CD3D11Texture*>(current[i])->getShaderResourceView(Context) : NULL;
					StageTextures[stage][i] = current[i];
				}
				if (i > first)
					(Context->*setTextures[stage])(first, i - first, &views[first]);
			}
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				const u32 first = i;
				for (; i < MATERIAL_MAX_TEXTURES && (samplers & (1u << i)) && StageSamplers[stage][i] != SamplerStates[i]; ++i)
					StageSamplers[stage][i] = SamplerStates[i];
				if (i > first)
					(Context->*setSamplers[stage])(first, i - first, &SamplerStates[first]);
			}
		}

		void CD3D11CallBridge::forgetComputeTextures(u32 count)
		{
			for (u32 i = 0; i < count && i < MATERIAL_MAX_TEXTURES; ++i)
				StageTextures[EST_COMPUTE_SHADER][i] = UnknownTexture;
		}

		void CD3D11CallBridge::setConstantBuffers(E_SHADER_TYPE stage, ID3D11Buffer* const* buffers, u32 count)
		{
			ID3D11Buffer** const bound = ConstantBuffers[stage];
			// From the first to the last one that changes; what is behind the count is read by no shader of now.
			while (count && bound[count - 1] == buffers[count - 1])
				--count;
			u32 first = 0;
			while (first < count && bound[first] == buffers[first])
				++first;
			if (first == count)
				return;
			memcpy(bound + first, buffers + first, (count - first) * sizeof(*buffers));
			buffers += first;
			count -= first;
			switch (stage)
			{
			case EST_VERTEX_SHADER: Context->VSSetConstantBuffers(first, count, buffers); break;
			case EST_PIXEL_SHADER: Context->PSSetConstantBuffers(first, count, buffers); break;
			case EST_GEOMETRY_SHADER: Context->GSSetConstantBuffers(first, count, buffers); break;
			case EST_HULL_SHADER: Context->HSSetConstantBuffers(first, count, buffers); break;
			case EST_DOMAIN_SHADER: Context->DSSetConstantBuffers(first, count, buffers); break;
			case EST_COMPUTE_SHADER: Context->CSSetConstantBuffers(first, count, buffers); break;
			default: break;
			}
		}

		void CD3D11CallBridge::setVertexShader(SShader* shader)
		{
			if (shaders[EST_VERTEX_SHADER] != shader)
			{
				shaders[EST_VERTEX_SHADER] = shader;

				if (shader)
				{
					//os::Printer::log((irr::core::stringc("Setting VertexShader : ") += shader->Name).c_str(), irr::ELL_DEBUG);
					Context->VSSetShader((ID3D11VertexShader*)shader->shader, NULL, 0);
				}
				else
				{
					Context->VSSetShader(NULL, NULL, 0);

					//os::Printer::log((irr::core::stringc("Setting VertexShader : NULL ")).c_str(), irr::ELL_DEBUG);
				}
			}
			if (shader)
				bindResources(EST_VERTEX_SHADER, shader, ~0u, shader->samplersUsed);
		}

		void CD3D11CallBridge::setPixelShader(SShader* shader)
		{
			if (shaders[EST_PIXEL_SHADER] != shader)
			{
				shaders[EST_PIXEL_SHADER] = shader;

				if (shader)
				{
					//os::Printer::log((irr::core::stringc("Setting PixelShader : ") += shader->Name).c_str(), irr::ELL_DEBUG);
					Context->PSSetShader((ID3D11PixelShader*)shader->shader, NULL, 0);
				}
				else {
					Context->PSSetShader(NULL, NULL, 0);
					//os::Printer::log((irr::core::stringc("Setting Pixel : NULL ")).c_str(), irr::ELL_DEBUG);
				}
			}

			if (shader)
				bindResources(EST_PIXEL_SHADER, shader, ~0u, ~0u);
		}

		void CD3D11CallBridge::setGeometryShader(SShader* shader)
		{
			if (shaders[EST_GEOMETRY_SHADER] != shader)
			{
				shaders[EST_GEOMETRY_SHADER] = shader;

				if (shader)
				{
					//os::Printer::log((irr::core::stringc("Setting PixelShader : ") += shader->Name).c_str(), irr::ELL_DEBUG);
					Context->GSSetShader((ID3D11GeometryShader*)shader->shader, NULL, 0);
				}
				else
				{
					Context->GSSetShader(NULL, NULL, 0);

					//os::Printer::log((irr::core::stringc("Setting Pixel : NULL ")).c_str(), irr::ELL_DEBUG);
				}
			}

			if (shader)
				bindResources(EST_GEOMETRY_SHADER, shader, shader->texturesUsed, shader->samplersUsed);
		}

		void CD3D11CallBridge::setHullShader(SShader* shader)
		{
			if (shaders[EST_HULL_SHADER] != shader)
			{
				shaders[EST_HULL_SHADER] = shader;

				if (shader)
				{
					Context->HSSetShader((ID3D11HullShader*)shader->shader, NULL, 0);
				}
				else
					Context->HSSetShader(NULL, NULL, 0);
			}

			if (shader)
				bindResources(EST_HULL_SHADER, shader, shader->texturesUsed, shader->samplersUsed);
		}

		void CD3D11CallBridge::setDomainShader(SShader* shader)
		{
			if (shaders[EST_DOMAIN_SHADER] != shader)
			{
				shaders[EST_DOMAIN_SHADER] = shader;

				if (shader)
				{
					Context->DSSetShader((ID3D11DomainShader*)shader->shader, NULL, 0);
				}
				else
					Context->DSSetShader(NULL, NULL, 0);
			}

			if (shader)
				bindResources(EST_DOMAIN_SHADER, shader, shader->texturesUsed, shader->samplersUsed);
		}

		void CD3D11CallBridge::setComputeShader(SShader* shader)
		{
			if (shaders[EST_COMPUTE_SHADER] != shader)
			{
				shaders[EST_COMPUTE_SHADER] = shader;

				if (shader)
				{
					Context->CSSetShader((ID3D11ComputeShader*)shader->shader, NULL, 0);
				}
				else
					Context->CSSetShader(NULL, NULL, 0);
			}

			if (shader)
				bindResources(EST_COMPUTE_SHADER, shader, shader->texturesUsed, shader->samplersUsed);
		}

		void CD3D11CallBridge::setDepthStencilState(const SD3D11_DEPTH_STENCIL_DESC& depthStencilDesc, u8 stencilRef)
		{
			if (DepthStencilDesc != depthStencilDesc || StencilRef != stencilRef)
			{
				DepthStencilDesc = depthStencilDesc;
				StencilRef = stencilRef;
				ID3D11DepthStencilState* state = NULL;
				core::map<SD3D11_DEPTH_STENCIL_DESC, ID3D11DepthStencilState*>::Node* dsIt = DepthStencilMap.find(DepthStencilDesc);

				if (dsIt)
				{
					state = dsIt->getValue();
				}
				else	// if not found, create and insert into map
				{
					HRESULT hr;
					if (SUCCEEDED(hr = Device->CreateDepthStencilState(&DepthStencilDesc, &state)))
					{
						DepthStencilMap.insert(DepthStencilDesc, state);
					}
					else
					{
						logFormatError(hr, "Could not create depth stencil state");

						return;
					}
				}
				Context->OMSetDepthStencilState(state, StencilRef);
			}
		}

		void CD3D11CallBridge::setRasterizerState(const SD3D11_RASTERIZER_DESC& rasterizerDesc)
		{
			SD3D11_RASTERIZER_DESC wanted = rasterizerDesc;
			wanted.ScissorEnable = ScissorCount != 0;
			if (RasterizerDesc != wanted)
			{
				RasterizerDesc = wanted;

				// Rasterizer state
				ID3D11RasterizerState* state = 0;
				core::map<SD3D11_RASTERIZER_DESC, ID3D11RasterizerState*>::Node* rasIt = RasterizerMap.find(RasterizerDesc);
				if (rasIt)
				{
					state = rasIt->getValue();
				}
				else	// if not found, create and insert into map
				{
					HRESULT hr;
					if ((RasterizerDesc.ConservativeRaster || RasterizerDesc.ForcedSampleCount) && Device3)
					{
						// The 11.3 description carries both; an ID3D11RasterizerState2 is an
						// ID3D11RasterizerState, so the map stores it like any other.
						D3D11_RASTERIZER_DESC2 desc2 = {};
						desc2.FillMode = RasterizerDesc.FillMode;
						desc2.CullMode = RasterizerDesc.CullMode;
						desc2.FrontCounterClockwise = RasterizerDesc.FrontCounterClockwise;
						desc2.DepthBias = RasterizerDesc.DepthBias;
						desc2.DepthBiasClamp = RasterizerDesc.DepthBiasClamp;
						desc2.SlopeScaledDepthBias = RasterizerDesc.SlopeScaledDepthBias;
						desc2.DepthClipEnable = RasterizerDesc.DepthClipEnable;
						desc2.ScissorEnable = RasterizerDesc.ScissorEnable;
						desc2.MultisampleEnable = RasterizerDesc.MultisampleEnable;
						desc2.AntialiasedLineEnable = RasterizerDesc.AntialiasedLineEnable;
						desc2.ForcedSampleCount = RasterizerDesc.ForcedSampleCount;
						desc2.ConservativeRaster = RasterizerDesc.ConservativeRaster ?
							D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON : D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF;
						ID3D11RasterizerState2* state2 = NULL;
						hr = Device3->CreateRasterizerState2(&desc2, &state2);
						state = state2;
					}
					else
						hr = Device->CreateRasterizerState(&RasterizerDesc, &state);
					if (SUCCEEDED(hr))
					{
						RasterizerMap.insert(RasterizerDesc, state);
					}
					else
					{
						logFormatError(hr, "Could not create rasterizer state");

						return;
					}
				}

				Context->RSSetState(state);
			}
		}

		void CD3D11CallBridge::setBlendState(const SD3D11_BLEND_DESC& blendDesc, const SColorf& constant)
		{
			if (BlendDesc != blendDesc || !(BlendConstant == constant))
			{
				BlendDesc = blendDesc;
				BlendConstant = constant;

				ID3D11BlendState* state = 0;
				core::map<SD3D11_BLEND_DESC, ID3D11BlendState*>::Node* bldIt = BlendMap.find(BlendDesc);

				if (bldIt)
				{
					state = bldIt->getValue();
				}
				else	// if not found, create and insert into map
				{
					HRESULT hr;
					if (BlendDesc.LogicOpEnable && Device1)
					{
						// A logic op replaces blending on every target (the two are exclusive per
						// slot), through the 11.1 description. ID3D11BlendState1 is an ID3D11BlendState.
						D3D11_BLEND_DESC1 desc1 = {};
						desc1.AlphaToCoverageEnable = BlendDesc.AlphaToCoverageEnable;
						desc1.IndependentBlendEnable = BlendDesc.IndependentBlendEnable;
						for (u32 i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
						{
							const D3D11_RENDER_TARGET_BLEND_DESC& src = BlendDesc.RenderTarget[i];
							D3D11_RENDER_TARGET_BLEND_DESC1& dst = desc1.RenderTarget[i];
							dst.BlendEnable = FALSE;
							dst.LogicOpEnable = TRUE;
							dst.LogicOp = BlendDesc.LogicOp;
							dst.SrcBlend = src.SrcBlend;
							dst.DestBlend = src.DestBlend;
							dst.BlendOp = src.BlendOp;
							dst.SrcBlendAlpha = src.SrcBlendAlpha;
							dst.DestBlendAlpha = src.DestBlendAlpha;
							dst.BlendOpAlpha = src.BlendOpAlpha;
							dst.RenderTargetWriteMask = src.RenderTargetWriteMask;
						}
						ID3D11BlendState1* state1 = NULL;
						hr = Device1->CreateBlendState1(&desc1, &state1);
						state = state1;
					}
					else
						hr = Device->CreateBlendState(&BlendDesc, &state);
					if (SUCCEEDED(hr))
					{
						BlendMap.insert(BlendDesc, state);
					}
					else
					{
						logFormatError(hr, "Could not create blend state");

						return;
					}
				}

				const FLOAT factor[4] = { constant.r, constant.g, constant.b, constant.a };
				Context->OMSetBlendState(state, factor, BlendDesc.SampleMask);
			}
		}

		void CD3D11CallBridge::setShaderResources(SD3D11_SAMPLER_DESC samplerDesc[MATERIAL_MAX_TEXTURES], ITexture* currentTextures[MATERIAL_MAX_TEXTURES])
		{
			const UINT anisotropyLimit = Driver->getAnisotropyLimit();

			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				const SD3D11_SAMPLER_DESC* wanted = &samplerDesc[i];
				SD3D11_SAMPLER_DESC limited;
				if (wanted->MaxAnisotropy > anisotropyLimit && D3D11_DECODE_IS_ANISOTROPIC_FILTER(wanted->Filter))
				{
					limited = *wanted;
					limited.MaxAnisotropy = anisotropyLimit;
					// Clearing the bit leaves min/mag/mip linear and keeps the reduction type.
					if (anisotropyLimit <= 1)
					{
						limited.Filter = static_cast<D3D11_FILTER>(limited.Filter & ~D3D11_ANISOTROPIC_FILTERING_BIT);
						limited.MaxAnisotropy = 0;
					}
					wanted = &limited;
				}

				if (SamplerDesc[i] != *wanted)
				{
					SamplerDesc[i] = *wanted;

					SamplerStates[i] = getSamplerState(i);
				}

				CurrentTextures[i] = currentTextures[i];
				CurrentMultisampled &= ~(1u << i);
				if (CurrentTextures[i] && CurrentTextures[i]->getNumMultiSamples())
					CurrentMultisampled |= 1u << i;
			}
		}

		//! Whether what a slot has is `texture`, or both are views of one texture.
		static bool sharesMemory(ITexture* bound, ITexture* texture)
		{
			return bound && bound != UnknownTexture &&
				static_cast<CD3D11Texture*>(bound)->getOwner() == static_cast<CD3D11Texture*>(texture)->getOwner();
		}

		void CD3D11CallBridge::unbindTexture(ITexture* texture)
		{
			ID3D11ShaderResourceView* const none = NULL;
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				if (sharesMemory(CurrentTextures[i], texture))
					CurrentTextures[i] = NULL;
				for (u32 stage = 0; stage < EST_COUNT; ++stage)
				{
					if (!sharesMemory(StageTextures[stage][i], texture))
						continue;
					(Context->*setTextures[stage])(i, 1, &none);
					StageTextures[stage][i] = NULL;
				}
			}
		}

		void CD3D11CallBridge::invalidateTextureBinding(ITexture* texture)
		{
			if (!texture)
				return;

			// Binding a texture as a UAV makes D3D11 unbind it from every SRV slot, so the cached
			// binding here no longer matches the context and would suppress the next rebind.
			for (u32 i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				if (sharesMemory(CurrentTextures[i], texture))
					CurrentTextures[i] = NULL;
				for (u32 stage = 0; stage < EST_COUNT; ++stage)
				{
					if (sharesMemory(StageTextures[stage][i], texture))
						StageTextures[stage][i] = UnknownTexture;
				}
			}
		}

		void CD3D11CallBridge::invalidateTextureBindingEverywhere(ITexture* texture)
		{
			if (!texture)
				return;

			std::lock_guard<std::mutex> lock(liveBridgeMutex());
			std::vector<CD3D11CallBridge*>& live = liveBridges();
			for (size_t i = 0; i < live.size(); ++i)
				live[i]->invalidateTextureBinding(texture);
		}

		void CD3D11CallBridge::setPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY topology)
		{
			if (Topology != topology)
			{
				Topology = topology;

				Context->IASetPrimitiveTopology(Topology);
			}
		}

		void CD3D11CallBridge::setInputLayout(IVertexDescriptor* vtxDescriptor, IMaterialRenderer* r)
		{
			ID3D10Blob* const code = static_cast<CD3D11MaterialRenderer*>(r)->getSignature(vtxDescriptor);
			void* const shaderByteCode = code ? code->GetBufferPointer() : NULL;
			const u32 shaderByteCodeSize = code ? (u32)code->GetBufferSize() : 0;

			const size_t stepRates = vtxDescriptor ? static_cast<CD3D11VertexDescriptor*>(vtxDescriptor)->getStepRateHash() : 0;
			if (VtxDescriptor != vtxDescriptor || StepRateHash != stepRates || shaderByteCode != ShaderByteCode || shaderByteCodeSize != ShaderByteCodeSize)
			{
				VtxDescriptor = vtxDescriptor;
				StepRateHash = stepRates;
				ShaderByteCode = shaderByteCode;
				ShaderByteCodeSize = shaderByteCodeSize;

				ID3D11InputLayout* state = NULL;

				const std::tuple<IVertexDescriptor*, size_t, void*> signature(vtxDescriptor, stepRates, ShaderByteCode);
				auto layIt = LayoutMap.find(signature);
				if (layIt != LayoutMap.end())
				{
					state = layIt->second;
				}
				else	// if not found, create and insert into layout
				{
					core::array<D3D11_INPUT_ELEMENT_DESC> inputLayoutDesc = ((CD3D11VertexDescriptor*)VtxDescriptor)->getInputLayoutDescription();
					// SColor is B, G, R, A in memory. The shaders of an application get it as R, G, B, A and know that.
					if (static_cast<CD3D11MaterialRenderer*>(r)->isBuiltIn())
						for (u32 i = 0; i < inputLayoutDesc.size(); ++i)
							if (inputLayoutDesc[i].Format == DXGI_FORMAT_R8G8B8A8_UNORM && !strcmp(inputLayoutDesc[i].SemanticName, "COLOR"))
								inputLayoutDesc[i].Format = DXGI_FORMAT_B8G8R8A8_UNORM;

					HRESULT hr;
					if (SUCCEEDED(hr = Device->CreateInputLayout(inputLayoutDesc.pointer(), inputLayoutDesc.size(),
						shaderByteCode, shaderByteCodeSize, &state)))
					{
						LayoutMap[signature] = state;
					}
					else
					{
						logFormatError(hr, "Could not create input layout");

						return;
					}
				}

				Context->IASetInputLayout(state);
			}
		}

		ID3D11SamplerState* CD3D11CallBridge::getSamplerState(u32 idx)
		{
			// Depth stencil state
			ID3D11SamplerState* state = NULL;
			core::map<SD3D11_SAMPLER_DESC, ID3D11SamplerState*>::Node* samIt = SamplerMap.find(SamplerDesc[idx]);
			if (samIt)
			{
				state = samIt->getValue();
			}
			else	// if not found, create and insert into map
			{
				HRESULT hr;
				if (SUCCEEDED(hr = Device->CreateSamplerState(&SamplerDesc[idx], &state)))
				{
					SamplerMap.insert(SamplerDesc[idx], state);
				}
				else
				{
					logFormatError(hr, "Could not create sampler state");

					return NULL;
				}
			}

			return state;
		}

		void CD3D11CallBridge::setViewPorts(const D3D11_VIEWPORT* viewports, u32 count)
		{
			if (ViewportCount != count || memcmp(Viewports, viewports, count * sizeof(*viewports)) != 0)
			{
				Context->RSSetViewports(count, viewports);
				memcpy(Viewports, viewports, count * sizeof(*viewports));
				ViewportCount = count;
			}
		}

		void CD3D11CallBridge::setScissors(const D3D11_RECT* scissors, u32 count)
		{
			if (count)
			{
				Context->RSSetScissorRects(count, scissors);
				memcpy(Scissors, scissors, count * sizeof(*scissors));
			}
			ScissorCount = count;
		}

		void CD3D11CallBridge::invalidateCache()
		{
			// Forget everything, so the next setter for each category actually issues its D3D call.
			// Required after FinishCommandList/ExecuteCommandList, which change the real context
			// state without going through any setter here -- a cache that still claims those values
			// makes the next set a no-op and the draw runs with nothing bound.
			for (int i = 0; i < EST_COUNT; ++i)
				shaders[i] = NULL;
			ZeroMemory(ConstantBuffers, sizeof(ConstantBuffers));

			memset(&DepthStencilDesc, 0xFF, sizeof(DepthStencilDesc));
			memset(&BlendDesc, 0xFF, sizeof(BlendDesc));
			memset(&RasterizerDesc, 0xFF, sizeof(RasterizerDesc));
			memset(&SamplerDesc, 0xFF, sizeof(SamplerDesc));

			ZeroMemory(CurrentTextures, sizeof(CurrentTextures[0]) * MATERIAL_MAX_TEXTURES);
			CurrentMultisampled = 0;
			ZeroMemory(SamplerStates, sizeof(SamplerStates[0]) * MATERIAL_MAX_TEXTURES);
			ZeroMemory(StageTextures, sizeof(StageTextures));
			ZeroMemory(StageSamplers, sizeof(StageSamplers));
			HoldsBuffers = false;

			InputLayout = NULL;
			VtxDescriptor = NULL;
			ShaderByteCode = NULL;
			ShaderByteCodeSize = 0;
			Topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
			ViewportCount = 0;
			ScissorCount = 0;
		}

		void CD3D11CallBridge::forceReapplyAll()
		{
			if (!Device || !Context)
				return;

			// Same invalidate-then-set trick as applyInitialStates(), reapplying our own cache instead of defaults.
			{
				const SD3D11_DEPTH_STENCIL_DESC depthStencil = DepthStencilDesc;
				const SD3D11_BLEND_DESC blend = BlendDesc;
				const SD3D11_RASTERIZER_DESC rasterizer = RasterizerDesc;

				memset(&DepthStencilDesc, 0xFF, sizeof(DepthStencilDesc));
				memset(&BlendDesc, 0xFF, sizeof(BlendDesc));
				memset(&RasterizerDesc, 0xFF, sizeof(RasterizerDesc));

				setDepthStencilState(depthStencil, StencilRef);
				setBlendState(blend, SColorf(BlendConstant));
				setRasterizerState(rasterizer);
			}

			if (ViewportCount)
				Context->RSSetViewports(ViewportCount, Viewports);
			if (ScissorCount)
				Context->RSSetScissorRects(ScissorCount, Scissors);

			// Topology -- unconditional, no cached device call to skip re-issuing.
			Context->IASetPrimitiveTopology(Topology);

			// Re-derive setInputLayout()'s signature -- no IMaterialRenderer* here.
			if (ShaderByteCode)
			{
				auto layIt = LayoutMap.find(std::make_tuple(VtxDescriptor, StepRateHash, ShaderByteCode));
				if (layIt != LayoutMap.end())
					Context->IASetInputLayout(layIt->second);
			}

			// Shaders/textures/samplers deliberately NOT force-reapplied here (tried, reverted --
			// caused a real device-removal regression, root cause not yet pinned down). Every real
			// draw already calls setXShader(theShaderItWants) explicitly, and the existing cache
			// check only wrongly skips when a NEW draw wants the exact same pointer already
			// cached -- a much narrower, non-crashing gap than what force-reapplying introduced.
		}
	}
}

#endif