#include "SpringBoneAutoBuilder.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <glaze/glaze.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Engine::Avatar
{
	// MSVC Glaze C7631 방지를 위해 VRM/glTF DTO는 외부 링크 네임스페이스에 정의한다.
	namespace VrmSpringDetail
	{
		struct Vec3ObjDto
		{
			f32 x = 0.0f;
			f32 y = 0.0f;
			f32 z = 0.0f;
		};

		struct GltfNodeDto
		{
			std::string name;
			std::vector<int32> children;
		};

		// VRM 0.x: extensions.VRM.secondaryAnimation
		struct Vrm0ColliderDto
		{
			Vec3ObjDto offset{};
			f32 radius = 0.05f;
		};

		struct Vrm0ColliderGroupDto
		{
			int32 node = -1;
			std::vector<Vrm0ColliderDto> colliders;
		};

		struct Vrm0BoneGroupDto
		{
			std::string comment;
			f32 stiffiness = -1.0f; // VRM 0.x 공식 스펙 오타 표기
			f32 stiffness = -1.0f;  // 일부 툴 보정 표기 폴백
			f32 gravityPower = 0.0f;
			Vec3ObjDto gravityDir{ 0.0f, -1.0f, 0.0f };
			f32 dragForce = 0.4f;
			f32 hitRadius = 0.02f;
			std::vector<int32> bones;
			std::optional<std::vector<int32>> colliderGroups;
		};

		struct Vrm0SecondaryAnimDto
		{
			std::vector<Vrm0BoneGroupDto> boneGroups;
			std::vector<Vrm0ColliderGroupDto> colliderGroups;
		};

		struct Vrm0ExtDto
		{
			std::optional<Vrm0SecondaryAnimDto> secondaryAnimation;
		};

		// VRM 1.0: extensions.VRMC_springBone
		struct Vrm1SphereShapeDto
		{
			std::vector<f32> offset;
			f32 radius = 0.05f;
		};

		struct Vrm1CapsuleShapeDto
		{
			std::vector<f32> offset;
			std::vector<f32> tail;
			f32 radius = 0.05f;
		};

		struct Vrm1ColliderShapeDto
		{
			std::optional<Vrm1SphereShapeDto> sphere;
			std::optional<Vrm1CapsuleShapeDto> capsule;
		};

		struct Vrm1ColliderDto
		{
			int32 node = -1;
			Vrm1ColliderShapeDto shape{};
		};

		struct Vrm1ColliderGroupDto
		{
			std::string name;
			std::vector<int32> colliders;
		};

		struct Vrm1JointDto
		{
			int32 node = -1;
			f32 hitRadius = 0.02f;
			f32 stiffness = 1.0f;
			f32 gravityPower = 0.0f;
			std::vector<f32> gravityDir;
			f32 dragForce = 0.5f;
		};

		struct Vrm1SpringDto
		{
			std::string name;
			std::vector<Vrm1JointDto> joints;
			std::optional<std::vector<int32>> colliderGroups;
		};

		struct Vrm1SpringBoneExtDto
		{
			std::vector<Vrm1ColliderDto> colliders;
			std::vector<Vrm1ColliderGroupDto> colliderGroups;
			std::vector<Vrm1SpringDto> springs;
		};

		struct GltfExtensionsDto
		{
			std::optional<Vrm0ExtDto> VRM;
			std::optional<Vrm1SpringBoneExtDto> VRMC_springBone;
		};

		struct GltfRootDto
		{
			std::vector<GltfNodeDto> nodes;
			std::optional<GltfExtensionsDto> extensions;
		};
	}

	namespace
	{
		std::string ToLowerAscii(std::string_view s)
		{
			std::string out;
			out.reserve(s.size());
			for (char ch : s)
				out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
			return out;
		}

		bool ContainsAny(std::string_view lower, std::initializer_list<std::string_view> needles)
		{
			for (std::string_view n : needles)
				if (lower.find(n) != std::string_view::npos) return true;
			return false;
		}

		bool IsExcludedCoreBoneName(std::string_view lower)
		{
			if (lower.starts_with("j_sec_") || lower.starts_with("spring_") || lower.starts_with("dyn_"))
				return false;
			return ContainsAny(lower, {
				"hips", "pelvis", "spine", "chest", "neck", "head",
				"eye", "jaw", "shoulder", "clavicle", "upperarm", "lowerarm", "forearm", "hand",
				"thumb", "index", "middle", "ring", "little", "pinky", "finger",
				"upperleg", "lowerleg", "thigh", "calf", "shin", "foot", "ankle", "toe",
				"j_bip_", "root", "armature", "face", "body"
			});
		}

		enum class ESecondaryCategory : uint8
		{
			None = 0,
			Hair,
			SkirtCloth,
			BustAccessory,
			RibbonTail
		};

		ESecondaryCategory ClassifySecondaryBone(std::string_view lower)
		{
			if (IsExcludedCoreBoneName(lower))
				return ESecondaryCategory::None;

			if (ContainsAny(lower, { "hair", "bang", "ponytail", "braid", "ahoge", "twin", "sidehair", "backhair", "fronthair", "hairjoint" }))
				return ESecondaryCategory::Hair;
			if (ContainsAny(lower, { "skirt", "coat", "cape", "cloth", "mantle", "apron", "dress", "sleeve", "tops", "bottoms" }))
				return ESecondaryCategory::SkirtCloth;
			if (ContainsAny(lower, { "bust", "breast", "earring", "catear", "accessory" }))
				return ESecondaryCategory::BustAccessory;
			if (ContainsAny(lower, { "ribbon", "tie", "tail", "scarf", "tassel", "j_sec_", "spring_", "dyn_", "pendulum" }))
				return ESecondaryCategory::RibbonTail;
			return ESecondaryCategory::None;
		}

		void ComputeBindBoneWorldPositions(const Skeleton& skeleton, std::vector<vec3>& outPos)
		{
			const auto& bones = skeleton.GetBones();
			std::vector<mat4> worlds(bones.size(), mat4(1.0f));
			outPos.resize(bones.size(), vec3(0.0f));
			for (std::size_t i = 0; i < bones.size(); ++i)
			{
				const int32 parent = bones[i].ParentIndex;
				if (parent >= 0 && static_cast<std::size_t>(parent) < i)
					worlds[i] = worlds[static_cast<std::size_t>(parent)] * bones[i].LocalTransform;
				else
					worlds[i] = bones[i].LocalTransform;
				outPos[i] = vec3(worlds[i][3]);
			}
		}

		f32 EstimateCharacterHeightScale(const HumanoidBoneMap& humanoidMap, const std::vector<vec3>& bindWorldPos)
		{
			const uint32 hipsIdx = humanoidMap.GetBoneIndex(EHumanoidBone::Hips);
			const uint32 headIdx = humanoidMap.GetBoneIndex(EHumanoidBone::Head);
			if (hipsIdx < bindWorldPos.size() && headIdx < bindWorldPos.size())
			{
				const f32 dist = glm::length(bindWorldPos[headIdx] - bindWorldPos[hipsIdx]);
				if (std::isfinite(dist) && dist > 0.05f)
					return std::clamp(dist / 0.62f, 0.1f, 5.0f);
			}
			return 1.0f;
		}

		vec3 ReadGltfVec3ToEngineLH(const std::vector<f32>& arr, const vec3& fallback)
		{
			if (arr.size() < 3u) return fallback;
			vec3 v(arr[0], arr[1], -arr[2]); // glTF RH (+Z forward) -> BamEngine LH
			if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
				return fallback;
			return v;
		}

		vec3 ReadVrm0Vec3ToEngineLH(const VrmSpringDetail::Vec3ObjDto& obj)
		{
			vec3 v(obj.x, obj.y, -obj.z);
			if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
				return vec3(0.0f);
			return v;
		}

		std::filesystem::path ResolveVrmFilesystemPath(const std::string& utf8Path)
		{
			const std::wstring wide = Unicode::Utf8ToWide(utf8Path);
			if (PlatformPath::IsVirtualUri(wide))
				return PlatformPath::ResolveUri(wide);
			const std::filesystem::path rawPath(wide);
			std::error_code ec;
			if (std::filesystem::is_regular_file(rawPath, ec))
				return rawPath;
			const std::filesystem::path projResolved = PlatformPath::ResolveProjectRelative(rawPath);
			if (std::filesystem::is_regular_file(projResolved, ec))
				return projResolved;
			return rawPath;
		}

		bool ExtractGlbJsonChunk(const std::string& filePath, std::string& outJson, std::string& outError)
		{
			const std::filesystem::path fsPath = ResolveVrmFilesystemPath(filePath);
			std::ifstream file(fsPath, std::ios::binary);
			if (!file.is_open())
			{
				outError = "Failed to open VRM file: " + filePath;
				return false;
			}

			uint32 header[3] = {};
			file.read(reinterpret_cast<char*>(header), sizeof(header));
			constexpr uint32 kGlbMagic = 0x46546C67u; // "glTF"
			constexpr uint32 kChunkJson = 0x4E4F534Au; // "JSON"
			if (!file.good() || header[0] != kGlbMagic)
			{
				// 단독 VRM SpringBone 메타데이터(.bamvrmspring.json / .vrmspring.json / .gltf) 텍스트 JSON 지원
				file.clear();
				file.seekg(0, std::ios::end);
				const std::streamoff totalBytes = file.tellg();
				if (totalBytes > 0 && totalBytes <= static_cast<std::streamoff>(64u * 1024u * 1024u))
				{
					file.seekg(0, std::ios::beg);
					std::string text(static_cast<std::size_t>(totalBytes), '\0');
					file.read(text.data(), totalBytes);
					if (file.good())
					{
						std::size_t pos = 0u;
						if (text.size() >= 3u && static_cast<unsigned char>(text[0]) == 0xEFu &&
							static_cast<unsigned char>(text[1]) == 0xBBu && static_cast<unsigned char>(text[2]) == 0xBFu)
						{
							pos = 3u;
						}
						while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
							++pos;
						if (pos < text.size() && text[pos] == '{')
						{
							outJson = (pos == 0u) ? std::move(text) : text.substr(pos);
							return true;
						}
					}
				}
				outError = "File is not a valid glTF 2.0 / VRM binary (.vrm/.glb) or VRM JSON metadata.";
				return false;
			}

			if (header[1] < 2u)
			{
				outError = "Unsupported GLB version in VRM file.";
				return false;
			}

			uint32 chunkHeader[2] = {};
			file.read(reinterpret_cast<char*>(chunkHeader), sizeof(chunkHeader));
			if (!file.good() || chunkHeader[1] != kChunkJson || chunkHeader[0] == 0u || chunkHeader[0] > 64u * 1024u * 1024u)
			{
				outError = "Invalid JSON chunk header in VRM file.";
				return false;
			}

			outJson.resize(chunkHeader[0]);
			file.read(outJson.data(), static_cast<std::streamsize>(chunkHeader[0]));
			if (!file.good())
			{
				outError = "Failed to read JSON chunk bytes from VRM file.";
				return false;
			}
			return true;
		}
	}

	std::string SpringBoneAutoBuilder::TryFindCompanionVrmPath(const Skeleton& skeleton)
	{
		const std::wstring& rawResPath = !skeleton.GetPath().empty() ? skeleton.GetPath() : skeleton.GetKey();
		if (rawResPath.empty()) return {};

		std::error_code ec;
		std::filesystem::path skelPath(rawResPath);
		if (!std::filesystem::exists(skelPath, ec))
			skelPath = PlatformPath::ResolveProjectRelative(skelPath);

		std::filesystem::path stemPath = skelPath.stem();
		if (ToLowerAscii(Unicode::WideToUtf8(skelPath.extension().wstring())) == ".json")
			stemPath = stemPath.stem();

		const std::wstring stemW = stemPath.wstring();
		if (stemW.empty()) return {};

		std::vector<std::wstring> stems{ stemW };
		constexpr std::wstring_view kSkelSuffix = L"_Skeleton";
		if (stemW.size() > kSkelSuffix.size())
		{
			const std::wstring tail = stemW.substr(stemW.size() - kSkelSuffix.size());
			if (ToLowerAscii(Unicode::WideToUtf8(tail)) == "_skeleton")
				stems.insert(stems.begin(), stemW.substr(0u, stemW.size() - kSkelSuffix.size()));
		}

		const std::filesystem::path dir = skelPath.parent_path();
		if (dir.empty()) return {};

		std::vector<std::filesystem::path> searchDirs{ dir };
		if (dir.has_parent_path() && dir.parent_path() != dir)
			searchDirs.push_back(dir.parent_path());

		for (const auto& d : searchDirs)
		{
			for (const auto& s : stems)
			{
				const std::filesystem::path candidate = d / (s + L".vrm");
				if (std::filesystem::is_regular_file(candidate, ec))
					return Unicode::WideToUtf8(candidate.wstring());
			}
		}
		return {};
	}

	void SpringBoneAutoBuilder::BuildFromSkeleton(const Skeleton& skeleton, const HumanoidBoneMap& humanoidMap, std::vector<SpringBoneJointDesc>& outJoints, std::vector<SpringBoneCollider>& outColliders)
	{
		outJoints.clear();
		outColliders.clear();

		const auto& bones = skeleton.GetBones();
		if (bones.empty()) return;

		std::unordered_set<uint32> humanoidSet;
		for (uint8 r = 0u; r < static_cast<uint8>(EHumanoidBone::Count); ++r)
		{
			const uint32 bi = humanoidMap.GetBoneIndex(static_cast<EHumanoidBone>(r));
			if (bi < bones.size()) humanoidSet.insert(bi);
		}

		std::vector<std::vector<int32>> children(bones.size());
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			const int32 p = bones[i].ParentIndex;
			if (p >= 0 && static_cast<std::size_t>(p) < bones.size())
				children[static_cast<std::size_t>(p)].push_back(static_cast<int32>(i));
		}

		std::vector<vec3> bindWorldPos;
		ComputeBindBoneWorldPositions(skeleton, bindWorldPos);
		const f32 hScale = EstimateCharacterHeightScale(humanoidMap, bindWorldPos);

		// 1단계: 본 이름 + 부모 전파로 보조 본 분류
		std::vector<ESecondaryCategory> categories(bones.size(), ESecondaryCategory::None);
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			if (humanoidSet.contains(static_cast<uint32>(i)))
				continue;

			const std::string lower = ToLowerAscii(Unicode::WideToUtf8(bones[i].Name));
			ESecondaryCategory cat = ClassifySecondaryBone(lower);
			if (cat == ESecondaryCategory::None)
			{
				const int32 p = bones[i].ParentIndex;
				if (p >= 0 && static_cast<std::size_t>(p) < i && categories[static_cast<std::size_t>(p)] != ESecondaryCategory::None)
					cat = categories[static_cast<std::size_t>(p)];
			}
			categories[i] = cat;
		}

		// 2단계: SpringBoneJointDesc 생성
		std::vector<std::size_t> bustJointIndices;
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			const ESecondaryCategory cat = categories[i];
			if (cat == ESecondaryCategory::None) continue;

			SpringBoneJointDesc desc{};
			desc.boneIndex = static_cast<int32>(i);
			if (!children[i].empty())
			{
				desc.childBoneIndex = children[i].front();
			}
			else
			{
				desc.childBoneIndex = -1;
				const vec3 fromParent = vec3(bones[i].LocalTransform[3]);
				const f32 pLen = glm::length(fromParent);
				if (std::isfinite(pLen) && pLen > 1.0e-3f)
					desc.tailLocalOffset = (fromParent / pLen) * std::clamp(pLen, 0.03f * hScale, 0.16f * hScale);
				else
					desc.tailLocalOffset = vec3(0.0f, -0.08f * hScale, 0.0f);
			}

			switch (cat)
			{
			case ESecondaryCategory::Hair:
				desc.stiffness = 1.4f;
				desc.dragForce = 0.42f;
				desc.gravityPower = 0.25f;
				desc.hitRadius = 0.02f * hScale;
				break;
			case ESecondaryCategory::SkirtCloth:
				desc.stiffness = 1.0f;
				desc.dragForce = 0.45f;
				desc.gravityPower = 0.45f;
				desc.hitRadius = 0.035f * hScale;
				break;
			case ESecondaryCategory::BustAccessory:
				desc.stiffness = 2.4f;
				desc.dragForce = 0.55f;
				desc.gravityPower = 0.10f;
				desc.hitRadius = 0.02f * hScale;
				break;
			case ESecondaryCategory::RibbonTail:
			default:
				desc.stiffness = 1.1f;
				desc.dragForce = 0.40f;
				desc.gravityPower = 0.35f;
				desc.hitRadius = 0.025f * hScale;
				break;
			}
			desc.gravityDir = vec3(0.0f, -1.0f, 0.0f);
			outJoints.push_back(desc);
			if (cat == ESecondaryCategory::BustAccessory)
				bustJointIndices.push_back(outJoints.size() - 1u);
		}

		// 3단계: 휴머노이드 핵심 본에 비례 신체 충돌체 자동 배치
		auto addSphere = [&](EHumanoidBone role, const vec3& offset, f32 radius)
		{
			const uint32 bi = humanoidMap.GetBoneIndex(role);
			if (bi >= bones.size()) return;
			SpringBoneCollider col{};
			col.shape = ESpringBoneColliderShape::Sphere;
			col.attachBoneIndex = static_cast<int32>(bi);
			col.localOffset = offset * hScale;
			col.radius = radius * hScale;
			outColliders.push_back(col);
		};

		auto addLimbCapsule = [&](EHumanoidBone startRole, EHumanoidBone endRole, f32 radius)
		{
			const uint32 sIdx = humanoidMap.GetBoneIndex(startRole);
			const uint32 eIdx = humanoidMap.GetBoneIndex(endRole);
			if (sIdx >= bones.size() || eIdx >= bones.size()) return;
			const vec3 localTail = vec3(bones[eIdx].LocalTransform[3]);
			if (glm::length(localTail) <= 1.0e-3f) return;
			SpringBoneCollider col{};
			col.shape = ESpringBoneColliderShape::Capsule;
			col.attachBoneIndex = static_cast<int32>(sIdx);
			col.localOffset = vec3(0.0f);
			col.localTail = localTail;
			col.radius = radius * hScale;
			outColliders.push_back(col);
		};

		addSphere(EHumanoidBone::Head, vec3(0.0f, 0.055f, 0.01f), 0.105f);
		addSphere(EHumanoidBone::Neck, vec3(0.0f, 0.02f, 0.0f), 0.055f);
		const std::size_t chestColliderIdx = outColliders.size();
		if (humanoidMap.HasBone(EHumanoidBone::UpperChest))
			addSphere(EHumanoidBone::UpperChest, vec3(0.0f, 0.04f, 0.0f), 0.115f);
		else
			addSphere(EHumanoidBone::Chest, vec3(0.0f, 0.05f, 0.0f), 0.115f);

		// 가슴 보조본(BustAccessory)이 가슴 구 충돌체 내부에서 바깥으로 튕겨 나가지 않도록 가슴 충돌체 비트를 제외한다.
		if (chestColliderIdx < outColliders.size() && chestColliderIdx < 64u)
		{
			const uint64 chestBit = (1ull << chestColliderIdx);
			for (std::size_t ji : bustJointIndices)
				outJoints[ji].colliderMask &= ~chestBit;
		}

		addSphere(EHumanoidBone::Hips, vec3(0.0f, 0.0f, 0.0f), 0.105f);
		addLimbCapsule(EHumanoidBone::LeftUpperArm, EHumanoidBone::LeftLowerArm, 0.045f);
		addLimbCapsule(EHumanoidBone::RightUpperArm, EHumanoidBone::RightLowerArm, 0.045f);
		addLimbCapsule(EHumanoidBone::LeftUpperLeg, EHumanoidBone::LeftLowerLeg, 0.075f);
		addLimbCapsule(EHumanoidBone::RightUpperLeg, EHumanoidBone::RightLowerLeg, 0.075f);
	}

	bool SpringBoneAutoBuilder::LoadFromVrmFile(const std::string& vrmPath, const Skeleton& skeleton, std::vector<SpringBoneJointDesc>& outJoints, std::vector<SpringBoneCollider>& outColliders, std::string& outError)
	{
		outJoints.clear();
		outColliders.clear();
		outError.clear();

		std::string jsonText;
		if (!ExtractGlbJsonChunk(vrmPath, jsonText, outError))
			return false;

		VrmSpringDetail::GltfRootDto root{};
		constexpr glz::opts kReadOpts{ .error_on_unknown_keys = false };
		const auto ec = glz::read<kReadOpts>(root, jsonText);
		if (ec)
		{
			outError = "Failed to parse VRM JSON chunk: " + glz::format_error(ec, jsonText);
			return false;
		}

		if (!root.extensions.has_value())
		{
			outError = "VRM file contains no glTF extensions.";
			return false;
		}

		const auto& bones = skeleton.GetBones();
		std::unordered_map<std::string, int32> exactNameToBone;
		std::unordered_map<std::string, int32> lowerNameToBone;
		exactNameToBone.reserve(bones.size());
		lowerNameToBone.reserve(bones.size());
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			const std::string utf8 = Unicode::WideToUtf8(bones[i].Name);
			exactNameToBone[utf8] = static_cast<int32>(i);
			lowerNameToBone[ToLowerAscii(utf8)] = static_cast<int32>(i);
		}

		auto resolveNodeToBone = [&](int32 nodeIdx) -> int32
		{
			if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= root.nodes.size())
				return -1;
			const std::string& nodeName = root.nodes[static_cast<std::size_t>(nodeIdx)].name;
			if (nodeName.empty()) return -1;
			if (const auto it = exactNameToBone.find(nodeName); it != exactNameToBone.end())
				return it->second;
			if (const auto it = lowerNameToBone.find(ToLowerAscii(nodeName)); it != lowerNameToBone.end())
				return it->second;
			return -1;
		};

		std::vector<std::vector<int32>> skelChildren(bones.size());
		for (std::size_t i = 0; i < bones.size(); ++i)
		{
			const int32 p = bones[i].ParentIndex;
			if (p >= 0 && static_cast<std::size_t>(p) < bones.size())
				skelChildren[static_cast<std::size_t>(p)].push_back(static_cast<int32>(i));
		}

		std::unordered_set<int32> addedJointBones;

		// 1) VRM 1.0 (VRMC_springBone) 우선 파싱
		if (root.extensions->VRMC_springBone.has_value())
		{
			const auto& vrm1 = *root.extensions->VRMC_springBone;
			std::vector<int32> vrmColToOutIdx(vrm1.colliders.size(), -1);
			for (std::size_t ci = 0; ci < vrm1.colliders.size(); ++ci)
			{
				const auto& colDto = vrm1.colliders[ci];
				const int32 attachBone = resolveNodeToBone(colDto.node);
				if (attachBone < 0) continue;
				if (colDto.shape.sphere.has_value())
				{
					SpringBoneCollider col{};
					col.shape = ESpringBoneColliderShape::Sphere;
					col.attachBoneIndex = attachBone;
					col.localOffset = ReadGltfVec3ToEngineLH(colDto.shape.sphere->offset, vec3(0.0f));
					col.radius = std::max(colDto.shape.sphere->radius, 0.0f);
					vrmColToOutIdx[ci] = static_cast<int32>(outColliders.size());
					outColliders.push_back(col);
				}
				else if (colDto.shape.capsule.has_value())
				{
					SpringBoneCollider col{};
					col.shape = ESpringBoneColliderShape::Capsule;
					col.attachBoneIndex = attachBone;
					col.localOffset = ReadGltfVec3ToEngineLH(colDto.shape.capsule->offset, vec3(0.0f));
					col.localTail = ReadGltfVec3ToEngineLH(colDto.shape.capsule->tail, vec3(0.0f, 0.1f, 0.0f));
					col.radius = std::max(colDto.shape.capsule->radius, 0.0f);
					vrmColToOutIdx[ci] = static_cast<int32>(outColliders.size());
					outColliders.push_back(col);
				}
			}

			std::vector<uint64> groupMasks(vrm1.colliderGroups.size(), 0ull);
			for (std::size_t gi = 0; gi < vrm1.colliderGroups.size(); ++gi)
			{
				uint64 mask = 0ull;
				for (int32 rawColIdx : vrm1.colliderGroups[gi].colliders)
				{
					if (rawColIdx < 0 || static_cast<std::size_t>(rawColIdx) >= vrmColToOutIdx.size()) continue;
					const int32 outIdx = vrmColToOutIdx[static_cast<std::size_t>(rawColIdx)];
					if (outIdx >= 0 && outIdx < 64)
						mask |= (1ull << static_cast<uint32>(outIdx));
				}
				groupMasks[gi] = mask;
			}

			for (const auto& spring : vrm1.springs)
			{
				uint64 springMask = ~0ull;
				if (spring.colliderGroups.has_value())
				{
					springMask = 0ull;
					for (int32 gi : *spring.colliderGroups)
					{
						if (gi >= 0 && static_cast<std::size_t>(gi) < groupMasks.size())
							springMask |= groupMasks[static_cast<std::size_t>(gi)];
					}
				}

				for (std::size_t ji = 0; ji < spring.joints.size(); ++ji)
				{
					const auto& jDto = spring.joints[ji];
					const int32 bi = resolveNodeToBone(jDto.node);
					if (bi < 0 || addedJointBones.contains(bi)) continue;
					addedJointBones.insert(bi);

					SpringBoneJointDesc desc{};
					desc.boneIndex = bi;
					if (ji + 1u < spring.joints.size())
						desc.childBoneIndex = resolveNodeToBone(spring.joints[ji + 1u].node);
					else if (!skelChildren[static_cast<std::size_t>(bi)].empty())
						desc.childBoneIndex = skelChildren[static_cast<std::size_t>(bi)].front();
					else
						desc.tailLocalOffset = vec3(0.0f);

					desc.stiffness = std::clamp(jDto.stiffness, 0.0f, 10.0f);
					desc.dragForce = std::clamp(jDto.dragForce, 0.0f, 1.0f);
					desc.gravityPower = std::clamp(jDto.gravityPower, 0.0f, 10.0f);
					desc.gravityDir = ReadGltfVec3ToEngineLH(jDto.gravityDir, vec3(0.0f, -1.0f, 0.0f));
					desc.hitRadius = std::max(jDto.hitRadius, 0.0f);
					desc.colliderMask = springMask;
					outJoints.push_back(desc);
				}
			}

			if (!outJoints.empty())
				return true;
		}

		// 2) VRM 0.x (VRM.secondaryAnimation) 파싱
		if (root.extensions->VRM.has_value() && root.extensions->VRM->secondaryAnimation.has_value())
		{
			const auto& sec = *root.extensions->VRM->secondaryAnimation;
			std::vector<uint64> groupMasks(sec.colliderGroups.size(), 0ull);
			for (std::size_t gi = 0; gi < sec.colliderGroups.size(); ++gi)
			{
				const auto& cg = sec.colliderGroups[gi];
				const int32 attachBone = resolveNodeToBone(cg.node);
				if (attachBone < 0) continue;
				uint64 mask = 0ull;
				for (const auto& cDto : cg.colliders)
				{
					const std::size_t outIdx = outColliders.size();
					SpringBoneCollider col{};
					col.shape = ESpringBoneColliderShape::Sphere;
					col.attachBoneIndex = attachBone;
					col.localOffset = ReadVrm0Vec3ToEngineLH(cDto.offset);
					col.radius = std::max(cDto.radius, 0.0f);
					outColliders.push_back(col);
					if (outIdx < 64u)
						mask |= (1ull << outIdx);
				}
				groupMasks[gi] = mask;
			}

			auto addSubtree = [&](auto& self, int32 boneIdx, const VrmSpringDetail::Vrm0BoneGroupDto& bg, uint64 bgMask) -> void
			{
				if (boneIdx < 0 || static_cast<std::size_t>(boneIdx) >= bones.size()) return;
				if (addedJointBones.contains(boneIdx)) return;
				addedJointBones.insert(boneIdx);

				const auto& kids = skelChildren[static_cast<std::size_t>(boneIdx)];
				SpringBoneJointDesc desc{};
				desc.boneIndex = boneIdx;
				desc.childBoneIndex = kids.empty() ? -1 : kids.front();
				desc.tailLocalOffset = vec3(0.0f);
				const f32 rawStiff = (bg.stiffiness >= 0.0f) ? bg.stiffiness : ((bg.stiffness >= 0.0f) ? bg.stiffness : 1.0f);
				desc.stiffness = std::clamp(rawStiff, 0.0f, 10.0f);
				desc.dragForce = std::clamp(bg.dragForce, 0.0f, 1.0f);
				desc.gravityPower = std::clamp(bg.gravityPower, 0.0f, 10.0f);
				const vec3 gDir = ReadVrm0Vec3ToEngineLH(bg.gravityDir);
				desc.gravityDir = (glm::dot(gDir, gDir) > 1.0e-6f) ? gDir : vec3(0.0f, -1.0f, 0.0f);
				desc.hitRadius = std::max(bg.hitRadius, 0.0f);
				desc.colliderMask = bgMask;
				outJoints.push_back(desc);

				for (int32 childIdx : kids)
					self(self, childIdx, bg, bgMask);
			};

			for (const auto& bg : sec.boneGroups)
			{
				uint64 bgMask = ~0ull;
				if (bg.colliderGroups.has_value())
				{
					bgMask = 0ull;
					for (int32 gi : *bg.colliderGroups)
					{
						if (gi >= 0 && static_cast<std::size_t>(gi) < groupMasks.size())
							bgMask |= groupMasks[static_cast<std::size_t>(gi)];
					}
				}
				for (int32 rootNode : bg.bones)
				{
					const int32 rootBone = resolveNodeToBone(rootNode);
					if (rootBone >= 0)
						addSubtree(addSubtree, rootBone, bg, bgMask);
				}
			}

			if (!outJoints.empty())
				return true;
		}

		outError = "No SpringBone definitions matched the target Skeleton in VRM file.";
		return false;
	}
}
