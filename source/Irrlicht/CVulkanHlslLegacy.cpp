// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanHlslLegacy.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <algorithm>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace irr
{
	namespace video
	{
		namespace
		{
			// A sampler becomes a Texture/SamplerState pair in a struct; DXC flattens it back into two descriptors.
			const c8* const LegacyPrelude =
				"struct IrrSampler1D { Texture1D t; SamplerState s; };\n"
				"struct IrrSampler2D { Texture2D t; SamplerState s; };\n"
				"struct IrrSampler3D { Texture3D t; SamplerState s; };\n"
				"struct IrrSamplerCUBE { TextureCube t; SamplerState s; };\n"
				"#define sampler1D IrrSampler1D\n"
				"#define sampler2D IrrSampler2D\n"
				"#define sampler3D IrrSampler3D\n"
				"#define samplerCUBE IrrSamplerCUBE\n"
				"#ifdef IRR_VULKAN_PIXEL\n"
				"#define IRR_TEX(o, c) o.t.Sample(o.s, c)\n"
				"#define IRR_TEXBIAS(o, c, b) o.t.SampleBias(o.s, c, b)\n"
				"#else\n"
				"#define IRR_TEX(o, c) o.t.SampleLevel(o.s, c, 0)\n"
				"#define IRR_TEXBIAS(o, c, b) o.t.SampleLevel(o.s, c, b)\n"
				"#endif\n"
				"float4 tex1D(IrrSampler1D o, float c) { return IRR_TEX(o, c); }\n"
				"float4 tex1D(IrrSampler1D o, float c, float dx, float dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex1Dlod(IrrSampler1D o, float4 c) { return o.t.SampleLevel(o.s, c.x, c.w); }\n"
				"float4 tex1Dbias(IrrSampler1D o, float4 c) { return IRR_TEXBIAS(o, c.x, c.w); }\n"
				"float4 tex1Dgrad(IrrSampler1D o, float c, float dx, float dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex1Dproj(IrrSampler1D o, float4 c) { return IRR_TEX(o, c.x / c.w); }\n"
				"float4 tex2D(IrrSampler2D o, float2 c) { return IRR_TEX(o, c); }\n"
				"float4 tex2D(IrrSampler2D o, float2 c, float2 dx, float2 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex2Dlod(IrrSampler2D o, float4 c) { return o.t.SampleLevel(o.s, c.xy, c.w); }\n"
				"float4 tex2Dbias(IrrSampler2D o, float4 c) { return IRR_TEXBIAS(o, c.xy, c.w); }\n"
				"float4 tex2Dgrad(IrrSampler2D o, float2 c, float2 dx, float2 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex2Dproj(IrrSampler2D o, float4 c) { return IRR_TEX(o, c.xy / c.w); }\n"
				"float4 tex3D(IrrSampler3D o, float3 c) { return IRR_TEX(o, c); }\n"
				"float4 tex3D(IrrSampler3D o, float3 c, float3 dx, float3 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex3Dlod(IrrSampler3D o, float4 c) { return o.t.SampleLevel(o.s, c.xyz, c.w); }\n"
				"float4 tex3Dbias(IrrSampler3D o, float4 c) { return IRR_TEXBIAS(o, c.xyz, c.w); }\n"
				"float4 tex3Dgrad(IrrSampler3D o, float3 c, float3 dx, float3 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 tex3Dproj(IrrSampler3D o, float4 c) { return IRR_TEX(o, c.xyz / c.w); }\n"
				"float4 texCUBE(IrrSamplerCUBE o, float3 c) { return IRR_TEX(o, c); }\n"
				"float4 texCUBE(IrrSamplerCUBE o, float3 c, float3 dx, float3 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 texCUBElod(IrrSamplerCUBE o, float4 c) { return o.t.SampleLevel(o.s, c.xyz, c.w); }\n"
				"float4 texCUBEbias(IrrSamplerCUBE o, float4 c) { return IRR_TEXBIAS(o, c.xyz, c.w); }\n"
				"float4 texCUBEgrad(IrrSamplerCUBE o, float3 c, float3 dx, float3 dy) { return o.t.SampleGrad(o.s, c, dx, dy); }\n"
				"float4 texCUBEproj(IrrSamplerCUBE o, float4 c) { return IRR_TEX(o, c.xyz / c.w); }\n";

			//! sampler type, the texture it samples, the prelude struct standing in for it.
			const c8* const SamplerTypes[4][3] =
			{
				{ "sampler1D", "Texture1D", "IrrSampler1D" },
				{ "sampler2D", "Texture2D", "IrrSampler2D" },
				{ "sampler3D", "Texture3D", "IrrSampler3D" },
				{ "samplerCUBE", "TextureCube", "IrrSamplerCUBE" },
			};

			const size_t NoMatch = (size_t)-1;

			struct SToken
			{
				size_t Begin;
				size_t End;
				bool Identifier;
			};

			struct SEdit
			{
				size_t Begin;
				size_t End;
				std::string Text;
			};

			bool isIdentifierStart(c8 c)
			{
				return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
			}

			bool isIdentifierChar(c8 c)
			{
				return isIdentifierStart(c) || (c >= '0' && c <= '9');
			}

			//! Code tokens only: comments, string literals and preprocessor lines never match a declaration.
			void tokenize(const std::string& text, std::vector<SToken>& out)
			{
				out.clear();
				const size_t n = text.size();
				size_t i = 0;
				bool lineStart = true;
				while (i < n)
				{
					const c8 c = text[i];
					if (c == '\n')
					{
						lineStart = true;
						++i;
						continue;
					}
					if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
					{
						++i;
						continue;
					}
					if (c == '/' && i + 1 < n && text[i + 1] == '/')
					{
						while (i < n && text[i] != '\n')
							++i;
						continue;
					}
					if (c == '/' && i + 1 < n && text[i + 1] == '*')
					{
						const size_t close = text.find("*/", i + 2);
						i = (close == std::string::npos) ? n : close + 2;
						continue;
					}
					if (c == '#' && lineStart)
					{
						while (i < n && text[i] != '\n')
						{
							if (text[i] == '\\' && i + 1 < n && (text[i + 1] == '\n' || text[i + 1] == '\r'))
							{
								i += (text[i + 1] == '\r' && i + 2 < n && text[i + 2] == '\n') ? 3 : 2;
								continue;
							}
							++i;
						}
						continue;
					}
					lineStart = false;
					if (c == '"')
					{
						++i;
						while (i < n && text[i] != '"' && text[i] != '\n')
							i += (text[i] == '\\' && i + 1 < n) ? 2 : 1;
						if (i < n && text[i] == '"')
							++i;
						continue;
					}
					SToken token;
					token.Begin = i;
					token.Identifier = isIdentifierStart(c);
					if (token.Identifier || (c >= '0' && c <= '9'))
					{
						while (i < n && (isIdentifierChar(text[i]) || (!token.Identifier && text[i] == '.')))
							++i;
					}
					else
						++i;
					token.End = i;
					out.push_back(token);
				}
			}

			//! The token stream of one file, with bracket pairs and the nesting depth before every token.
			class CTokens
			{
			public:
				CTokens(const std::string& text) : Text(text)
				{
					tokenize(text, Tokens);
					Match.assign(Tokens.size(), NoMatch);
					Depth.assign(Tokens.size(), 0);
					std::vector<size_t> open;
					for (size_t k = 0; k < Tokens.size(); ++k)
					{
						Depth[k] = (u32)open.size();
						if (is(k, "(") || is(k, "[") || is(k, "{"))
							open.push_back(k);
						else if ((is(k, ")") || is(k, "]") || is(k, "}")) && !open.empty())
						{
							Match[open.back()] = k;
							Match[k] = open.back();
							open.pop_back();
						}
					}
				}

				size_t size() const { return Tokens.size(); }
				bool is(size_t k, const c8* word) const
				{
					return k < Tokens.size() && Text.compare(Tokens[k].Begin, Tokens[k].End - Tokens[k].Begin, word) == 0;
				}
				bool identifier(size_t k) const { return k < Tokens.size() && Tokens[k].Identifier; }
				std::string str(size_t k) const
				{
					return k < Tokens.size() ? Text.substr(Tokens[k].Begin, Tokens[k].End - Tokens[k].Begin) : std::string();
				}
				size_t begin(size_t k) const { return Tokens[k].Begin; }
				size_t end(size_t k) const { return Tokens[k].End; }
				size_t match(size_t k) const { return k < Match.size() ? Match[k] : NoMatch; }
				u32 depth(size_t k) const { return Depth[k]; }

			private:
				const std::string& Text;
				std::vector<SToken> Tokens;
				std::vector<size_t> Match;
				std::vector<u32> Depth;
			};

			std::string upper(std::string text)
			{
				for (size_t i = 0; i < text.size(); ++i)
					if (text[i] >= 'a' && text[i] <= 'z')
						text[i] = (c8)(text[i] - 'a' + 'A');
				return text;
			}

			//! "COLOR1" -> ("COLOR", 1), "POSITION" -> ("POSITION", 0).
			void splitSemantic(const std::string& semantic, std::string& outName, u32& outIndex)
			{
				size_t digits = 0;
				while (digits < semantic.size() && semantic[semantic.size() - 1 - digits] >= '0' &&
					semantic[semantic.size() - 1 - digits] <= '9')
					++digits;
				outName = upper(semantic.substr(0, semantic.size() - digits));
				outIndex = (digits && digits < semantic.size()) ? (u32)atoi(semantic.c_str() + semantic.size() - digits) : 0;
			}

			bool isParameterQualifier(const std::string& word)
			{
				static const c8* const qualifiers[] = { "in", "out", "inout", "uniform", "const", "triangle", "point",
					"line", "lineadj", "triangleadj", "nointerpolation", "linear", "centroid", "noperspective", "sample",
					"precise", "row_major", "column_major" };
				for (size_t i = 0; i < sizeof(qualifiers) / sizeof(qualifiers[0]); ++i)
					if (word == qualifiers[i])
						return true;
				return false;
			}

			//! Keeps the edited span's line count, so diagnostics past it still name the right line.
			std::string withSameLines(std::string replacement, const std::string& text, size_t begin, size_t end)
			{
				for (size_t i = begin; i < end; ++i)
					if (text[i] == '\n')
						replacement += '\n';
				return replacement;
			}

			void stripByteOrderMark(std::string& text)
			{
				if (text.size() >= 3 && (u8)text[0] == 0xEF && (u8)text[1] == 0xBB && (u8)text[2] == 0xBF)
					text.erase(0, 3);
			}
		}

		CVulkanHlslLegacyRewriter::CVulkanHlslLegacyRewriter(E_SHADER_TYPE stage, const c8* entryPoint)
			: Stage(stage), EntryPoint((entryPoint && entryPoint[0]) ? entryPoint : "main"), EntryFound(false),
			LegacySamplers(false)
		{
		}

		void CVulkanHlslLegacyRewriter::rewriteMain(std::string& text, const c8* sourceName)
		{
			stripByteOrderMark(text);
			rewrite(text);

			std::string line = "#line 1";
			if (sourceName && sourceName[0])
			{
				line += " \"";
				for (const c8* c = sourceName; *c; ++c)
					line += (*c == '\\') ? '/' : *c;
				line += "\"";
			}
			text = std::string(LegacyPrelude) + line + "\n" + text;
		}

		void CVulkanHlslLegacyRewriter::rewriteInclude(std::string& text)
		{
			stripByteOrderMark(text);
			rewrite(text);
		}

		void CVulkanHlslLegacyRewriter::rewrite(std::string& text)
		{
			const CTokens t(text);
			std::vector<SEdit> edits;

			// Which semantic an interface semantic becomes: FXC's backwards-compatibility reading of the D3D9 names.
			auto mapSemantic = [this](const std::string& semantic, bool output, bool hasPosition) -> std::string
			{
				std::string name;
				u32 index = 0;
				splitSemantic(semantic, name, index);
				if (output && Stage == EST_PIXEL_SHADER)
				{
					if (name == "COLOR")
						return std::string("SV_Target") + std::to_string(index);
					if (name == "DEPTH" && index == 0)
						return "SV_Depth";
					return std::string();
				}
				if (!output && Stage == EST_VERTEX_SHADER)
					return std::string();
				if (name == "POSITION" && index == 0 && !hasPosition)
					return "SV_Position";
				if (!output && Stage == EST_PIXEL_SHADER && name == "VPOS" && !hasPosition)
					return "SV_Position";
				if (!output && Stage == EST_PIXEL_SHADER && name == "VFACE")
					return "SV_IsFrontFace";
				return std::string();
			};

			// SV_Position has four components. A narrower POSITION is ordinary data on its way to a
			// geometry or hull stage, or into a stream-output buffer, and keeps its name.
			auto narrow = [&t](size_t first, size_t last) -> bool
			{
				for (size_t k = first; k < last; ++k)
				{
					const std::string type = t.str(k);
					if (type == "float" || type == "float1" || type == "float2" || type == "float3" ||
						type == "half" || type == "half1" || type == "half2" || type == "half3")
						return true;
				}
				return false;
			};

			auto editSemantic = [&](size_t k, bool output, bool hasPosition)
			{
				const std::string mapped = mapSemantic(t.str(k), output, hasPosition);
				if (!mapped.empty())
					edits.push_back(SEdit{ t.begin(k), t.end(k), mapped });
			};

			if (!EntryFound)
			{
				for (size_t k = 1; k + 1 < t.size(); ++k)
				{
					if (t.depth(k) != 0 || !t.identifier(k) || t.str(k) != EntryPoint || !t.is(k + 1, "(") ||
						!t.identifier(k - 1))
						continue;
					const size_t close = t.match(k + 1);
					if (close == NoMatch)
						continue;
					EntryFound = true;

					if (!t.is(k - 1, "void"))
						OutputStructs.insert(t.str(k - 1));
					if (t.is(close + 1, ":") && t.identifier(close + 2))
						editSemantic(close + 2, true, narrow(k - 1, k));

					// Parameters, split on commas outside any bracket or template argument list.
					size_t first = k + 2;
					while (first < close)
					{
						size_t last = first;
						int nesting = 0;
						while (last < close && !(nesting == 0 && t.is(last, ",")))
						{
							if (t.is(last, "(") || t.is(last, "[") || t.is(last, "<"))
								++nesting;
							else if (t.is(last, ")") || t.is(last, "]") || t.is(last, ">"))
								--nesting;
							++last;
						}

						bool output = false;
						for (size_t p = first; p < last; ++p)
							output = output || t.is(p, "out") || t.is(p, "inout");
						for (size_t p = first; p < last; ++p)
						{
							if (!t.identifier(p) || isParameterQualifier(t.str(p)))
								continue;
							if (t.is(p + 1, "<") && t.identifier(p + 2))
							{
								const std::string templ = t.str(p);
								const bool stream = templ == "TriangleStream" || templ == "LineStream" || templ == "PointStream";
								(stream ? OutputStructs : InputStructs).insert(t.str(p + 2));
							}
							else
								(output ? OutputStructs : InputStructs).insert(t.str(p));
							break;
						}
						for (size_t p = first; p + 1 < last; ++p)
						{
							if (t.is(p, ":") && t.identifier(p + 1) && !t.is(p + 1, "register"))
							{
								editSemantic(p + 1, output, narrow(first, p));
								break;
							}
						}
						first = last + 1;
					}
					break;
				}
			}

			for (size_t k = 0; k < t.size(); ++k)
			{
				if (t.depth(k) != 0 || !t.identifier(k))
					continue;

				// Interface structs: their member semantics, POSITION left alone where SV_Position is already declared.
				if (t.is(k, "struct") && t.identifier(k + 1) && t.is(k + 2, "{"))
				{
					const std::string name = t.str(k + 1);
					const bool output = OutputStructs.count(name) != 0;
					const bool input = InputStructs.count(name) != 0;
					const size_t close = t.match(k + 2);
					if ((!output && !input) || close == NoMatch)
						continue;
					bool hasPosition = false;
					for (size_t m = k + 3; m + 1 < close; ++m)
						if (t.is(m, ":") && t.identifier(m + 1) && upper(t.str(m + 1)) == "SV_POSITION")
							hasPosition = true;
					for (size_t m = k + 3; m + 1 < close; ++m)
					{
						if (t.depth(m) != t.depth(k + 2) + 1 || !t.is(m, ":") || !t.identifier(m + 1))
							continue;
						size_t member = m;
						while (member > k + 3 && !t.is(member - 1, ";"))
							--member;
						const std::string mapped = mapSemantic(t.str(m + 1), output, hasPosition || narrow(member, m));
						if (!mapped.empty())
							edits.push_back(SEdit{ t.begin(m + 1), t.end(m + 1), mapped });
					}
					continue;
				}

				size_t type = 0;
				while (type < 4 && !t.is(k, SamplerTypes[type][0]))
					++type;
				if (type == 4)
					continue;
				LegacySamplers = true;

				// Only a global declaration statement: [uniform|static|extern|const] samplerXX name [N] {: register(..)} ;
				size_t start = k;
				while (start > 0 && (t.is(start - 1, "uniform") || t.is(start - 1, "static") ||
					t.is(start - 1, "extern") || t.is(start - 1, "const")))
					--start;
				if ((start > 0 && !t.is(start - 1, ";") && !t.is(start - 1, "}")) || !t.identifier(k + 1))
					continue;

				const std::string name = t.str(k + 1);
				size_t p = k + 2;
				std::string arrayText;
				if (t.is(p, "["))
				{
					const size_t close = t.match(p);
					if (close == NoMatch)
						continue;
					for (size_t a = p + 1; a < close; ++a)
						arrayText += t.str(a);
					p = close + 1;
				}

				bool hasS = false, hasT = false, malformed = false;
				u32 slotS = 0, slotT = 0;
				std::string space;
				while (t.is(p, ":"))
				{
					if (!t.is(p + 1, "register") || !t.is(p + 2, "("))
					{
						malformed = true;
						break;
					}
					const size_t close = t.match(p + 2);
					if (close == NoMatch)
					{
						malformed = true;
						break;
					}
					for (size_t r = p + 3; r < close; ++r)
					{
						const std::string word = t.str(r);
						const c8 cls = word.empty() ? 0 : (c8)(word[0] | 0x20);
						const bool numbered = word.size() > 1 && word.find_first_not_of("0123456789", 1) == std::string::npos;
						if (cls == 's' && numbered)
						{
							hasS = true;
							slotS = (u32)atoi(word.c_str() + 1);
						}
						else if (cls == 't' && numbered)
						{
							hasT = true;
							slotT = (u32)atoi(word.c_str() + 1);
						}
						else if (word.compare(0, 5, "space") == 0)
							space = word;
					}
					p = close + 1;
				}
				if (malformed || !t.is(p, ";"))
					continue;

				u32 count = 0;
				if (!arrayText.empty())
				{
					if (arrayText == "MAX_TEXTURES")
						count = _IRR_MATERIAL_MAX_TEXTURES_;
					else if (arrayText.find_first_not_of("0123456789") == std::string::npos)
						count = (u32)atoi(arrayText.c_str());
					if (count == 0 || count > 64)
						continue;
				}

				// FXC gives a sampler with one register the same slot in both classes.
				auto registerText = [&space](c8 cls, bool explicitSlot, u32 slot) -> std::string
				{
					if (!explicitSlot)
						return std::string();
					std::string annotation = std::string(" : register(") + cls + std::to_string(slot);
					if (!space.empty())
						annotation += ", " + space;
					return annotation + ")";
				};
				const std::string arraySuffix = count ? "[" + std::to_string(count) + "]" : std::string();
				const std::string textureName = name + "_irrT";
				const std::string samplerName = name + "_irrS";
				std::string replacement = std::string(SamplerTypes[type][1]) + " " + textureName + arraySuffix +
					registerText('t', hasT || hasS, hasT ? slotT : slotS) + "; SamplerState " + samplerName + arraySuffix +
					registerText('s', hasS || hasT, hasS ? slotS : slotT) + "; static const " + SamplerTypes[type][2] + " " +
					name + arraySuffix + " = ";
				if (!count)
					replacement += "{ " + textureName + ", " + samplerName + " };";
				else
				{
					replacement += "{ ";
					for (u32 i = 0; i < count; ++i)
					{
						const std::string index = "[" + std::to_string(i) + "]";
						replacement += (i ? ", { " : "{ ") + textureName + index + ", " + samplerName + index + " }";
					}
					replacement += " };";
				}
				edits.push_back(SEdit{ t.begin(start), t.end(p), withSameLines(replacement, text, t.begin(start), t.end(p)) });
				k = p;
			}

			std::sort(edits.begin(), edits.end(), [](const SEdit& a, const SEdit& b) { return a.Begin > b.Begin; });
			size_t limit = text.size();
			for (size_t e = 0; e < edits.size(); ++e)
			{
				if (edits[e].End > limit)
					continue; // overlaps an edit already applied
				text.replace(edits[e].Begin, edits[e].End - edits[e].Begin, edits[e].Text);
				limit = edits[e].Begin;
			}
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
