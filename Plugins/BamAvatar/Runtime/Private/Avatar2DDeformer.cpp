#include "Avatar2DDeformer.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <glaze/glaze.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace Engine::Avatar
{
	// MSVC Glaze C7631 방지를 위해 DTO는 외부 링크 네임스페이스에 배치한다.
	namespace Avatar2DDetail
	{
		struct Vec2Dto { f32 x = 0.0f; f32 y = 0.0f; };

		struct ParamDto
		{
			std::string id;
			f32 min_val = 0.0f;
			f32 max_val = 1.0f;
			f32 default_val = 0.0f;
		};

		struct KeyformDto
		{
			f32 param_value = 0.0f;
			std::vector<Vec2Dto> vertex_offsets;
		};

		struct RotDeformerDto
		{
			std::string id;
			std::string parent_deformer_id;
			Vec2Dto pivot{};
			std::string driver_param_id;
			f32 min_angle_rad = -0.5f;
			f32 max_angle_rad = 0.5f;
		};

		struct WarpDeformerDto
		{
			std::string id;
			std::string parent_deformer_id;
			Vec2Dto bounds_min{ -1.0f, -1.0f };
			Vec2Dto bounds_max{ 1.0f, 1.0f };
			std::string driver_param_id;
			std::array<Vec2Dto, 4> corner_deltas{};
		};

		struct PartDto
		{
			std::string id;
			std::string texture_path;
			std::string parent_deformer_id;
			int32 draw_order = 0;
			f32 opacity = 1.0f;
			std::string clipping_mask_part_id;
			bool visible = true;
			std::vector<Vec2Dto> base_vertices;
			std::vector<Vec2Dto> uvs;
			std::vector<uint32> indices;
			std::unordered_map<std::string, std::vector<KeyformDto>> param_keyforms;
		};

		struct TrackingBindingDto
		{
			std::string source_key;
			std::string target_param_id;
			f32 scale = 1.0f;
			f32 offset = 0.0f;
			bool invert = false;
		};

		struct Avatar2DAssetDto
		{
			std::string format;
			std::string name;
			std::vector<ParamDto> parameters;
			std::vector<RotDeformerDto> rotation_deformers;
			std::vector<WarpDeformerDto> warp_deformers;
			std::vector<PartDto> parts;
			std::vector<TrackingBindingDto> tracking_bindings;
		};
	}

	namespace
	{
		using namespace Avatar2DDetail;

		bool IsFiniteVec2(const vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
		Vec2Dto ToDto(const vec2& v) { return { v.x, v.y }; }
		vec2 FromDto(const Vec2Dto& d) { return vec2(d.x, d.y); }

		bool HasDeformerCycle(
			const std::string& startId,
			const std::unordered_map<std::string, std::string>& parentMap)
		{
			std::unordered_set<std::string> visited;
			std::string cur = startId;
			while (!cur.empty())
			{
				if (!visited.insert(cur).second)
					return true;
				const auto it = parentMap.find(cur);
				if (it == parentMap.end()) break;
				cur = it->second;
			}
			return false;
		}
	}

	bool Avatar2DModelAsset::Validate(std::string& outError) const
	{
		outError.clear();
		if (format != "bam_avatar2d_v1")
		{
			outError = "Unsupported 2D avatar format (expected bam_avatar2d_v1).";
			return false;
		}

		std::unordered_set<std::string> paramIds;
		for (const auto& p : parameters)
		{
			if (p.id.empty() || !std::isfinite(p.minVal) || !std::isfinite(p.maxVal) || !std::isfinite(p.defaultVal) || p.minVal > p.maxVal)
			{
				outError = "Invalid 2D avatar parameter definition: " + p.id;
				return false;
			}
			if (!paramIds.insert(p.id).second)
			{
				outError = "Duplicate 2D avatar parameter ID: " + p.id;
				return false;
			}
		}

		std::unordered_map<std::string, std::string> deformerParents;
		for (const auto& rd : rotationDeformers)
		{
			if (rd.id.empty() || !IsFiniteVec2(rd.pivot) || !std::isfinite(rd.minAngleRad) || !std::isfinite(rd.maxAngleRad))
			{
				outError = "Invalid rotation deformer: " + rd.id;
				return false;
			}
			if (!deformerParents.emplace(rd.id, rd.parentDeformerId).second)
			{
				outError = "Duplicate deformer ID: " + rd.id;
				return false;
			}
		}
		for (const auto& wd : warpDeformers)
		{
			if (wd.id.empty() || !IsFiniteVec2(wd.boundsMin) || !IsFiniteVec2(wd.boundsMax) ||
				wd.boundsMax.x <= wd.boundsMin.x || wd.boundsMax.y <= wd.boundsMin.y)
			{
				outError = "Invalid warp deformer: " + wd.id;
				return false;
			}
			if (!deformerParents.emplace(wd.id, wd.parentDeformerId).second)
			{
				outError = "Duplicate deformer ID: " + wd.id;
				return false;
			}
		}
		for (const auto& [id, parentId] : deformerParents)
		{
			if (!parentId.empty() && !deformerParents.contains(parentId))
			{
				outError = "Deformer '" + id + "' references missing parent '" + parentId + "'.";
				return false;
			}
			if (HasDeformerCycle(id, deformerParents))
			{
				outError = "Cyclic deformer hierarchy detected at '" + id + "'.";
				return false;
			}
		}

		for (const auto& part : parts)
		{
			if (part.id.empty() || part.baseVertices.empty() || part.uvs.size() != part.baseVertices.size())
			{
				outError = "Invalid 2D part vertex/UV layout: " + part.id;
				return false;
			}
			for (uint32 idx : part.indices)
			{
				if (idx >= part.baseVertices.size())
				{
					outError = "2D part triangle index out of range: " + part.id;
					return false;
				}
			}
			for (const auto& [paramId, keys] : part.paramKeyforms)
			{
				for (const auto& kf : keys)
				{
					if (!std::isfinite(kf.paramValue) || kf.vertexOffsets.size() != part.baseVertices.size())
					{
						outError = "2D part keyform size mismatch in part '" + part.id + "' for param '" + paramId + "'.";
						return false;
					}
				}
			}
		}

		return true;
	}

	bool Avatar2DModelAsset::SaveToJsonString(std::string& outJson, std::string& outError) const
	{
		if (!Validate(outError)) return false;

		Avatar2DAssetDto dto{};
		dto.format = format;
		dto.name = name;
		for (const auto& p : parameters)
			dto.parameters.push_back({ p.id, p.minVal, p.maxVal, p.defaultVal });
		for (const auto& rd : rotationDeformers)
			dto.rotation_deformers.push_back({ rd.id, rd.parentDeformerId, ToDto(rd.pivot), rd.driverParamId, rd.minAngleRad, rd.maxAngleRad });
		for (const auto& wd : warpDeformers)
		{
			WarpDeformerDto w{};
			w.id = wd.id;
			w.parent_deformer_id = wd.parentDeformerId;
			w.bounds_min = ToDto(wd.boundsMin);
			w.bounds_max = ToDto(wd.boundsMax);
			w.driver_param_id = wd.driverParamId;
			for (std::size_t i = 0; i < 4u; ++i) w.corner_deltas[i] = ToDto(wd.cornerDeltas[i]);
			dto.warp_deformers.push_back(std::move(w));
		}
		for (const auto& part : parts)
		{
			PartDto pd{};
			pd.id = part.id;
			pd.texture_path = part.texturePath;
			pd.parent_deformer_id = part.parentDeformerId;
			pd.draw_order = part.drawOrder;
			pd.opacity = part.opacity;
			pd.clipping_mask_part_id = part.clippingMaskPartId;
			pd.visible = part.visible;
			for (const auto& v : part.baseVertices) pd.base_vertices.push_back(ToDto(v));
			for (const auto& uv : part.uvs) pd.uvs.push_back(ToDto(uv));
			pd.indices = part.indices;
			for (const auto& [paramId, keys] : part.paramKeyforms)
			{
				std::vector<KeyformDto> kList;
				for (const auto& kf : keys)
				{
					KeyformDto kd{};
					kd.param_value = kf.paramValue;
					for (const auto& off : kf.vertexOffsets) kd.vertex_offsets.push_back(ToDto(off));
					kList.push_back(std::move(kd));
				}
				pd.param_keyforms[paramId] = std::move(kList);
			}
			dto.parts.push_back(std::move(pd));
		}
		for (const auto& b : trackingBindings)
			dto.tracking_bindings.push_back({ b.sourceKey, b.targetParamId, b.scale, b.offset, b.invert });

		constexpr glz::opts kWriteOpts{ .prettify = true };
		if (const auto ec = glz::write<kWriteOpts>(dto, outJson); ec)
		{
			outError = "Failed to serialize 2D avatar asset JSON.";
			return false;
		}
		return true;
	}

	bool Avatar2DModelAsset::LoadFromJsonString(std::string_view jsonText, std::string& outError)
	{
		outError.clear();
		Avatar2DAssetDto dto{};
		constexpr glz::opts kReadOpts{ .error_on_unknown_keys = false };
		if (const auto ec = glz::read<kReadOpts>(dto, jsonText); ec)
		{
			outError = "Failed to parse 2D avatar asset JSON.";
			return false;
		}

		Avatar2DModelAsset candidate{};
		candidate.format = std::move(dto.format);
		candidate.name = std::move(dto.name);
		for (const auto& p : dto.parameters)
			candidate.parameters.push_back({ p.id, p.min_val, p.max_val, p.default_val });
		for (const auto& rd : dto.rotation_deformers)
			candidate.rotationDeformers.push_back({ rd.id, rd.parent_deformer_id, FromDto(rd.pivot), rd.driver_param_id, rd.min_angle_rad, rd.max_angle_rad });
		for (const auto& wd : dto.warp_deformers)
		{
			Avatar2DWarpDeformer w{};
			w.id = wd.id;
			w.parentDeformerId = wd.parent_deformer_id;
			w.boundsMin = FromDto(wd.bounds_min);
			w.boundsMax = FromDto(wd.bounds_max);
			w.driverParamId = wd.driver_param_id;
			for (std::size_t i = 0; i < 4u; ++i) w.cornerDeltas[i] = FromDto(wd.corner_deltas[i]);
			candidate.warpDeformers.push_back(std::move(w));
		}
		for (const auto& pd : dto.parts)
		{
			Avatar2DPartDesc part{};
			part.id = pd.id;
			part.texturePath = pd.texture_path;
			part.parentDeformerId = pd.parent_deformer_id;
			part.drawOrder = pd.draw_order;
			part.opacity = pd.opacity;
			part.clippingMaskPartId = pd.clipping_mask_part_id;
			part.visible = pd.visible;
			for (const auto& v : pd.base_vertices) part.baseVertices.push_back(FromDto(v));
			for (const auto& uv : pd.uvs) part.uvs.push_back(FromDto(uv));
			part.indices = pd.indices;
			for (const auto& [paramId, kList] : pd.param_keyforms)
			{
				std::vector<Avatar2DKeyform> keys;
				for (const auto& kd : kList)
				{
					Avatar2DKeyform kf{};
					kf.paramValue = kd.param_value;
					for (const auto& off : kd.vertex_offsets) kf.vertexOffsets.push_back(FromDto(off));
					keys.push_back(std::move(kf));
				}
				part.paramKeyforms[paramId] = std::move(keys);
			}
			candidate.parts.push_back(std::move(part));
		}
		for (const auto& b : dto.tracking_bindings)
			candidate.trackingBindings.push_back({ b.source_key, b.target_param_id, b.scale, b.offset, b.invert });

		if (!candidate.Validate(outError))
			return false;

		*this = std::move(candidate);
		return true;
	}

	bool Avatar2DModelAsset::SaveToFile(std::string_view filePath, std::string& outError) const
	{
		std::string json;
		if (!SaveToJsonString(json, outError)) return false;
		const std::wstring wide = Unicode::Utf8ToWide(filePath);
		const std::filesystem::path p = PlatformPath::IsVirtualUri(wide) ? PlatformPath::ResolveUri(wide) : std::filesystem::path(wide);
		if (p.has_parent_path())
		{
			std::error_code ec;
			std::filesystem::create_directories(p.parent_path(), ec);
		}
		std::ofstream out(p, std::ios::binary | std::ios::trunc);
		if (!out.is_open())
		{
			outError = "Failed to open 2D avatar output file: " + std::string(filePath);
			return false;
		}
		out.write(json.data(), static_cast<std::streamsize>(json.size()));
		return out.good();
	}

	bool Avatar2DModelAsset::LoadFromFile(std::string_view filePath, std::string& outError)
	{
		const std::wstring wide = Unicode::Utf8ToWide(filePath);
		std::filesystem::path resolvedPath = PlatformPath::IsVirtualUri(wide) ? PlatformPath::ResolveUri(wide) : std::filesystem::path(wide);
		std::error_code ec;
		if (!PlatformPath::IsVirtualUri(wide) && !std::filesystem::is_regular_file(resolvedPath, ec))
		{
			const std::filesystem::path projCandidate = PlatformPath::ResolveProjectRelative(resolvedPath);
			if (std::filesystem::is_regular_file(projCandidate, ec))
				resolvedPath = projCandidate;
		}

		std::ifstream in(resolvedPath, std::ios::binary);
		if (!in.is_open())
		{
			outError = "Failed to open 2D avatar file: " + std::string(filePath);
			return false;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		if (!LoadFromJsonString(ss.str(), outError))
			return false;

		// 에셋 폴더 기준 상대 파츠 텍스처 경로(예: "face.png")를 실제 위치(가상 URI 우선)로 자동 해석한다.
		const std::filesystem::path assetDir = resolvedPath.parent_path();
		if (!assetDir.empty())
		{
			for (auto& part : parts)
			{
				if (part.texturePath.empty()) continue;
				const std::wstring texWide = Unicode::Utf8ToWide(part.texturePath);
				if (PlatformPath::IsVirtualUri(texWide)) continue;
				const std::filesystem::path texPath(texWide);
				if (!texPath.is_absolute() && !std::filesystem::is_regular_file(texPath, ec))
				{
					const std::filesystem::path sibling = assetDir / texPath;
					if (std::filesystem::is_regular_file(sibling, ec))
					{
						const std::wstring uri = PlatformPath::ToVirtualUri(sibling);
						part.texturePath = PlatformPath::IsVirtualUri(uri)
							? Unicode::WideToUtf8(uri)
							: Unicode::WideToUtf8(sibling.wstring());
					}
				}
			}
		}
		return true;
	}

	bool Avatar2DRuntime::LoadAsset(const Avatar2DModelAsset& asset, std::string& outError)
	{
		m_Loaded = false;
		if (!asset.Validate(outError)) return false;

		m_Asset = asset;
		m_ParamDescs.clear();
		m_ParamValues.clear();
		m_RotDeformerById.clear();
		m_WarpDeformerById.clear();
		m_PartVisibility.clear();

		for (const auto& p : m_Asset.parameters)
		{
			m_ParamDescs[p.id] = p;
			m_ParamValues[p.id] = std::clamp(p.defaultVal, p.minVal, p.maxVal);
		}
		for (std::size_t i = 0; i < m_Asset.rotationDeformers.size(); ++i)
			m_RotDeformerById[m_Asset.rotationDeformers[i].id] = i;
		for (std::size_t i = 0; i < m_Asset.warpDeformers.size(); ++i)
			m_WarpDeformerById[m_Asset.warpDeformers[i].id] = i;
		for (const auto& part : m_Asset.parts)
			m_PartVisibility[part.id] = part.visible;

		m_Loaded = true;
		return true;
	}

	void Avatar2DRuntime::ResetParametersToDefault()
	{
		for (const auto& [id, desc] : m_ParamDescs)
			m_ParamValues[id] = std::clamp(desc.defaultVal, desc.minVal, desc.maxVal);
	}

	bool Avatar2DRuntime::SetParameter(std::string_view paramId, f32 value)
	{
		if (!std::isfinite(value)) return false;
		const auto it = m_ParamDescs.find(std::string(paramId));
		if (it == m_ParamDescs.end()) return false;
		m_ParamValues[it->first] = std::clamp(value, it->second.minVal, it->second.maxVal);
		return true;
	}

	f32 Avatar2DRuntime::GetParameter(std::string_view paramId) const
	{
		if (const auto it = m_ParamValues.find(std::string(paramId)); it != m_ParamValues.end())
			return it->second;
		return 0.0f;
	}

	bool Avatar2DRuntime::SetPartVisible(std::string_view partId, bool visible)
	{
		const auto it = m_PartVisibility.find(std::string(partId));
		if (it == m_PartVisibility.end()) return false;
		it->second = visible;
		return true;
	}

	void Avatar2DRuntime::ApplyTrackingFrame(const AvatarTrackingFrame& frame)
	{
		if (!m_Loaded || !frame.valid) return;

		vec3 headEuler(0.0f);
		if (const auto itHead = frame.bonePoses.find("Head"); itHead != frame.bonePoses.end() && itHead->second.hasRotation)
		{
			headEuler = glm::eulerAngles(glm::normalize(itHead->second.rotation));
		}

		for (const auto& binding : m_Asset.trackingBindings)
		{
			f32 rawVal = 0.0f;
			bool found = false;
			if (binding.sourceKey == "headPitch") { rawVal = headEuler.x; found = true; }
			else if (binding.sourceKey == "headYaw") { rawVal = headEuler.y; found = true; }
			else if (binding.sourceKey == "headRoll") { rawVal = headEuler.z; found = true; }
			else if (const auto itB = frame.blendshapes.find(binding.sourceKey); itB != frame.blendshapes.end())
			{
				rawVal = itB->second;
				found = true;
			}

			if (!found || !std::isfinite(rawVal)) continue;
			if (binding.invert) rawVal = 1.0f - rawVal;
			(void)SetParameter(binding.targetParamId, rawVal * binding.scale + binding.offset);
		}
	}

	vec2 Avatar2DRuntime::ApplyDeformerChain(vec2 p, const std::string& deformerId) const
	{
		std::string cur = deformerId;
		for (int depth = 0; depth < 32 && !cur.empty(); ++depth)
		{
			if (const auto itR = m_RotDeformerById.find(cur); itR != m_RotDeformerById.end())
			{
				const auto& rd = m_Asset.rotationDeformers[itR->second];
				f32 t = 0.5f;
				if (const auto itD = m_ParamDescs.find(rd.driverParamId); itD != m_ParamDescs.end())
				{
					const f32 span = itD->second.maxVal - itD->second.minVal;
					if (span > 1.0e-6f)
						t = std::clamp((GetParameter(rd.driverParamId) - itD->second.minVal) / span, 0.0f, 1.0f);
				}
				const f32 angle = rd.minAngleRad + (rd.maxAngleRad - rd.minAngleRad) * t;
				const f32 c = std::cos(angle);
				const f32 s = std::sin(angle);
				const vec2 rel = p - rd.pivot;
				p = rd.pivot + vec2(rel.x * c - rel.y * s, rel.x * s + rel.y * c);
				cur = rd.parentDeformerId;
			}
			else if (const auto itW = m_WarpDeformerById.find(cur); itW != m_WarpDeformerById.end())
			{
				const auto& wd = m_Asset.warpDeformers[itW->second];
				f32 w = GetParameter(wd.driverParamId);
				if (const auto itD = m_ParamDescs.find(wd.driverParamId); itD != m_ParamDescs.end())
				{
					const f32 span = itD->second.maxVal - itD->second.minVal;
					if (span > 1.0e-6f)
						w = std::clamp((w - itD->second.minVal) / span, 0.0f, 1.0f);
				}
				const f32 u = std::clamp((p.x - wd.boundsMin.x) / (wd.boundsMax.x - wd.boundsMin.x), 0.0f, 1.0f);
				const f32 v = std::clamp((p.y - wd.boundsMin.y) / (wd.boundsMax.y - wd.boundsMin.y), 0.0f, 1.0f);
				const vec2 bottom = glm::mix(wd.cornerDeltas[0], wd.cornerDeltas[1], u);
				const vec2 top = glm::mix(wd.cornerDeltas[2], wd.cornerDeltas[3], u);
				p += glm::mix(bottom, top, v) * w;
				cur = wd.parentDeformerId;
			}
			else
			{
				break;
			}
		}
		return p;
	}

	void Avatar2DRuntime::Evaluate(std::vector<Avatar2DEvaluatedPart>& outParts) const
	{
		outParts.clear();
		if (!m_Loaded) return;

		std::vector<std::size_t> order;
		order.reserve(m_Asset.parts.size());
		for (std::size_t i = 0; i < m_Asset.parts.size(); ++i)
		{
			const auto& part = m_Asset.parts[i];
			const bool visible = m_PartVisibility.contains(part.id) ? m_PartVisibility.at(part.id) : part.visible;
			if (!visible || part.opacity <= 1.0e-4f)
				continue; // 숨김/투명 파츠 평가 생략 (16절 E)
			order.push_back(i);
		}
		std::stable_sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b)
		{
			return m_Asset.parts[a].drawOrder < m_Asset.parts[b].drawOrder;
		});

		outParts.reserve(order.size());
		for (std::size_t idx : order)
		{
			const auto& part = m_Asset.parts[idx];
			Avatar2DEvaluatedPart eval{};
			eval.id = part.id;
			eval.texturePath = part.texturePath;
			eval.clippingMaskPartId = part.clippingMaskPartId;
			eval.drawOrder = part.drawOrder;
			eval.opacity = part.opacity;
			eval.uvs = part.uvs;
			eval.indices = part.indices;
			eval.deformedVertices = part.baseVertices;

			// 1. 파라미터 키 형태 선형 보간 누적
			for (const auto& [paramId, rawKeys] : part.paramKeyforms)
			{
				if (rawKeys.empty()) continue;
				const f32 pVal = GetParameter(paramId);

				// 정렬 사본으로 구간 탐색
				std::vector<const Avatar2DKeyform*> keys;
				keys.reserve(rawKeys.size());
				for (const auto& k : rawKeys) keys.push_back(&k);
				std::sort(keys.begin(), keys.end(), [](const Avatar2DKeyform* a, const Avatar2DKeyform* b)
				{
					return a->paramValue < b->paramValue;
				});

				const Avatar2DKeyform* kLo = keys.front();
				const Avatar2DKeyform* kHi = keys.back();
				f32 alpha = 0.0f;

				if (pVal <= keys.front()->paramValue)
				{
					kLo = kHi = keys.front();
				}
				else if (pVal >= keys.back()->paramValue)
				{
					kLo = kHi = keys.back();
				}
				else
				{
					for (std::size_t k = 0; k + 1u < keys.size(); ++k)
					{
						if (pVal >= keys[k]->paramValue && pVal <= keys[k + 1u]->paramValue)
						{
							kLo = keys[k];
							kHi = keys[k + 1u];
							const f32 span = kHi->paramValue - kLo->paramValue;
							alpha = (span > 1.0e-6f) ? ((pVal - kLo->paramValue) / span) : 0.0f;
							break;
						}
					}
				}

				for (std::size_t v = 0; v < eval.deformedVertices.size(); ++v)
				{
					eval.deformedVertices[v] += glm::mix(kLo->vertexOffsets[v], kHi->vertexOffsets[v], alpha);
				}
			}

			// 2. 계층형 워프/회전 디포머 체인 적용
			if (!part.parentDeformerId.empty())
			{
				for (auto& v : eval.deformedVertices)
					v = ApplyDeformerChain(v, part.parentDeformerId);
			}

			outParts.push_back(std::move(eval));
		}
	}
}
