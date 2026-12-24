#pragma once

#include "Model.h"
#include "AnimationEvaluator.h"
#include "TransformSystem.h"
#include "TransformComponent.h"
#include <algorithm>
#include "Logger.h"
#include "ResourceManager.h"
#include <cmath>
#if BAM_EDITOR
#include "ResourceReference.h"
#endif

#pragma region Constructor&Destructor

EResult Model::Initialize(void* arg)
{
    if (const EResult result = Resource::Initialize(arg); result != EResult::Success)
        return result;
    CAST_DESC
    m_Nodes = desc->Nodes;
    m_Meshes = desc->Meshes;
    m_Materials = desc->Materials;
    m_Skeleton = desc->Skeleton;
    m_Animations = desc->Animations;
	m_MeshMaterialIndices = desc->MeshMaterialIndices;
	m_MeshLODs = desc->MeshLODs;
	m_PlacementEulerDegrees = desc->PlacementEulerDegrees;
	m_ImportSourceUri = desc->ImportSourceUri;
	m_UseMeshSubfolder = desc->UseMeshSubfolder;
	m_UseMaterialSubfolder = desc->UseMaterialSubfolder;
	m_UseAnimationSubfolder = desc->UseAnimationSubfolder;
	m_UseTextureSubfolder = desc->UseTextureSubfolder;

    return OnPostLoad();
}

Model* Model::Create(void* arg)
{
    Model* instance = new Model();
    if (IsFailure(instance->Initialize(arg)))
    {
        instance->Free();
        delete instance;
        return nullptr;
    }
    return instance;
}

void Model::Free()
{
	m_PlacementEulerDegrees = vec3(0.0f);
	m_Nodes.clear();
	m_Meshes.clear();
	m_Materials.clear();
	m_Skeleton.Reset();
	m_Animations.clear();
	m_MeshMaterialIndices.clear();
	m_MeshLODs.clear();
	m_ImportSourceUri.clear();
	m_UseMeshSubfolder = false;
	m_UseMaterialSubfolder = false;
	m_UseAnimationSubfolder = false;
	m_UseTextureSubfolder = false;
}

EResult Model::OnPostLoad()
{
	// 빈 배열은 연결 정보가 없던 이전 파일로 취급합니다.
	if (!m_MeshMaterialIndices.empty())
	{
		if (m_MeshMaterialIndices.size() != m_Meshes.size())
		{
			ENGINE_LOG_ERROR("Model mesh/material mapping count mismatch.");
			return EResult::InvalidArgument;
		}

		for (size_t i = 0; i < m_MeshMaterialIndices.size(); ++i)
		{
			if (m_MeshMaterialIndices[i] >= m_Materials.size())
			{
				ENGINE_LOG_ERROR("Invalid model material slot: mesh={}, slot={}", i, m_MeshMaterialIndices[i]);
				return EResult::InvalidArgument;
			}
		}
	}

	std::unordered_set<wstring> sourceNodeKeys;

	for (size_t nodeIndex = 0; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		const auto& node = m_Nodes[nodeIndex];

		// 부모는 없거나, 현재 노드보다 앞에 있어야 합니다.
		if (node.ParentIndex < -1 ||
			(node.ParentIndex >= 0 && static_cast<size_t>(node.ParentIndex) >= nodeIndex))
		{
			ENGINE_LOG_ERROR("Invalid model node parent: node={}, parent={}", nodeIndex, node.ParentIndex);
			return EResult::InvalidArgument;
		}

		if (node.SourceNodeKey.empty())
		{
			if (!node.MeshAttachmentKeys.empty())
				return EResult::InvalidArgument;
		}
		else
		{
			if (!sourceNodeKeys.insert(node.SourceNodeKey).second ||
				node.MeshAttachmentKeys.size() != node.MeshIndices.size())
				return EResult::InvalidArgument;

			std::unordered_set<wstring> attachmentKeys;
			for (const auto& key : node.MeshAttachmentKeys)
			{
				if (!key.empty() && !attachmentKeys.insert(key).second)
					return EResult::InvalidArgument;
			}
		}

#if BAM_EDITOR
		const bool allowMissingMesh = (MissingResourceRecoveryContext::GetActiveContext() != nullptr);
#endif
		for (const uint32 meshIndex : node.MeshIndices)
		{
#if BAM_EDITOR
			if (meshIndex >= m_Meshes.size() || (!allowMissingMesh && !m_Meshes[meshIndex].IsValid()))
#else
			if (meshIndex >= m_Meshes.size() || !m_Meshes[meshIndex].IsValid())
#endif
			{
				ENGINE_LOG_ERROR("Invalid model node mesh: node={}, mesh={}", nodeIndex, meshIndex);
				return EResult::InvalidArgument;
			}
		}

		for (int column = 0; column < 4; ++column)
		{
			for (int row = 0; row < 4; ++row)
			{
				if (!std::isfinite(node.LocalTransform[column][row]))
				{
					ENGINE_LOG_ERROR("Non-finite model node transform: node={}", nodeIndex);
					return EResult::InvalidArgument;
				}
			}
		}
	}

	return EResult::Success;
}

#pragma endregion

#pragma region Getter
EResult Model::BuildRenderParts(vector<ModelRenderPart>& outParts) const
{
	return BuildRenderParts(outParts, {});
}

EResult Model::BuildRenderParts(vector<ModelRenderPart>& outParts, std::wstring_view root) const
{
    return BuildRenderParts(outParts, root, false);
}

EResult Model::BuildRenderParts(vector<ModelRenderPart>& outParts, std::wstring_view root, bool includeSkeleton) const
{
	if (!IsResident())
	{
		ENGINE_LOG_ERROR("Model render parts require a resident model.");
		return EResult::Fail;
	}
	if (!includeSkeleton && m_Skeleton.GetRawHandle().IsValid())
	{
		ENGINE_LOG_WARN("Model render parts do not support skeletons.");
		return EResult::NotImplemented;
	}
	if (!m_MeshMaterialIndices.empty())
	{
		if (m_MeshMaterialIndices.size() != m_Meshes.size())
		{
			ENGINE_LOG_ERROR("Model mesh/material mapping count mismatch.");
			return EResult::InvalidArgument;
		}
		for (const auto materialIndex : m_MeshMaterialIndices)
		{
			if (materialIndex >= m_Materials.size())
			{
				ENGINE_LOG_ERROR("Invalid model material slot: slot={}", materialIndex);
				return EResult::InvalidArgument;
			}
		}
	}

	vector<mat4> transforms;
	vector<ModelRenderPart> parts;
	transforms.reserve(m_Nodes.size());
	for (size_t nodeIndex = 0; nodeIndex < m_Nodes.size(); ++nodeIndex)
	{
		const auto& node = m_Nodes[nodeIndex];
		if (node.ParentIndex < -1 ||
			(node.ParentIndex >= 0 && static_cast<size_t>(node.ParentIndex) >= nodeIndex))
		{
			ENGINE_LOG_ERROR("Invalid model node parent: node={}, parent={}", nodeIndex, node.ParentIndex);
			return EResult::InvalidArgument;
		}
		const mat4 transform = node.ParentIndex < 0 ? node.LocalTransform
			: transforms[static_cast<size_t>(node.ParentIndex)] * node.LocalTransform;
		for (int column = 0; column < 4; ++column)
		{
			for (int row = 0; row < 4; ++row)
			{
				if (!std::isfinite(transform[column][row]))
				{
					ENGINE_LOG_ERROR("Non-finite model render part transform: node={}", nodeIndex);
					return EResult::InvalidArgument;
				}
			}
		}
		transforms.push_back(transform);
		for (size_t attachmentIndex = 0; attachmentIndex < node.MeshIndices.size(); ++attachmentIndex)
		{
			const auto meshIndex = node.MeshIndices[attachmentIndex];
			if (meshIndex >= m_Meshes.size() || !m_Meshes[meshIndex].IsValid())
			{
				ENGINE_LOG_ERROR("Invalid model node mesh: node={}, mesh={}", nodeIndex, meshIndex);
				return EResult::InvalidArgument;
			}
			parts.push_back({ nodeIndex, meshIndex, m_Meshes[meshIndex],
				GetMeshMaterial(meshIndex), GetMeshLOD(meshIndex, 1), GetMeshLOD(meshIndex, 2), transform, {}, UINT32_MAX, attachmentIndex });
		}
	}

	// An authored LOD can also appear as a node attachment at the base part's transform.
	vector<bool> lodAttachments(parts.size(), false);
	for (auto& basePart : parts)
	{
		const Handle lod1 = basePart.LOD1Mesh.GetRawHandle();
		const Handle lod2 = basePart.LOD2Mesh.GetRawHandle();
		if (!lod1.IsValid() && !lod2.IsValid())
			continue;
		const ModelRenderPart* authoredLod2 = nullptr;
		bool ambiguousLod2 = false;
		for (size_t i = 0; i < parts.size(); ++i)
		{
			const auto& part = parts[i];
			const Handle mesh = part.MeshHandle.GetRawHandle();
			if (part.MeshIndex != basePart.MeshIndex && (mesh == lod1 || mesh == lod2) &&
				part.ModelLocalTransform == basePart.ModelLocalTransform)
			{
				lodAttachments[i] = true;
				if (mesh == lod2)
				{
					ambiguousLod2 |= authoredLod2 != nullptr;
					authoredLod2 = &part;
				}
			}
		}
		if (authoredLod2 && !ambiguousLod2)
		{
			basePart.LOD2MaterialHandle = authoredLod2->MaterialHandle;
			basePart.LOD2MaterialMeshIndex = authoredLod2->MeshIndex;
		}
	}

	vector<bool> subtree;
	vec3 rootOffset(0.0f);
	if (!root.empty())
	{
		size_t keyIndex = m_Nodes.size();
		size_t nameIndex = m_Nodes.size();
		bool ambiguousName = false;
		for (size_t i = 0; i < m_Nodes.size(); ++i)
		{
			const auto& node = m_Nodes[i];
			if (node.SourceNodeKey == root)
			{
				if (keyIndex != m_Nodes.size()) return EResult::InvalidArgument;
				keyIndex = i;
			}
			if (node.Name == root)
			{
				ambiguousName |= nameIndex != m_Nodes.size();
				nameIndex = i;
			}
		}
		const size_t rootIndex = keyIndex != m_Nodes.size() ? keyIndex : nameIndex;
		if (rootIndex == m_Nodes.size() || (keyIndex == m_Nodes.size() && ambiguousName))
			return EResult::InvalidArgument;

		// 변형 루트를 원점에 두어, 노드를 옆으로 늘어놓은 에셋도 배치 지점에 그려지게 한다. 회전·스케일은 유지한다.
		rootOffset = vec3(transforms[rootIndex][3]);
		subtree.resize(m_Nodes.size(), false);
		for (size_t i = rootIndex; i < m_Nodes.size(); ++i)
		{
			const auto parent = m_Nodes[i].ParentIndex;
			subtree[i] = i == rootIndex || (parent >= 0 && subtree[static_cast<size_t>(parent)]);
		}
	}

	size_t baseCount = 0;
	for (size_t i = 0; i < parts.size(); ++i)
	{
		if (lodAttachments[i] || (!subtree.empty() && !subtree[parts[i].NodeIndex]))
			continue;
		if (baseCount != i)
			parts[baseCount] = std::move(parts[i]);
		parts[baseCount].ModelLocalTransform[3] -= vec4(rootOffset, 0.0f);
		++baseCount;
	}
	if (!root.empty() && baseCount == 0)
		return EResult::InvalidArgument;
	parts.resize(baseCount);
	outParts.swap(parts);
	return EResult::Success;
}

ResourceHandle<MaterialInterface> Model::GetMeshMaterial(uint32 meshIndex) const
{
	if (meshIndex >= m_MeshMaterialIndices.size())
		return {};
	const uint32 materialIndex = m_MeshMaterialIndices[meshIndex];
	if (materialIndex >= m_Materials.size())
		return {};
	return m_Materials[materialIndex];
}
#pragma endregion
#pragma region Setter
EResult Model::SetMaterial(uint32 slotIndex, const ResourceHandle<MaterialInterface>& material)
{
	if (slotIndex >= m_Materials.size())
		return EResult::InvalidArgument;
	const Handle handle = material.GetRawHandle();
	if (handle.IsValid() && dynamic_cast<MaterialInterface*>(ResourceManager::Get().GetResource(handle)) == nullptr)
		return EResult::InvalidArgument;
	if (m_Materials[slotIndex] == material)
		return EResult::Success;
	m_Materials[slotIndex] = material;
	IncreaseVersion();
	return EResult::Success;
}
#pragma endregion
#pragma region Save&Load
archive::ArchiveResult Model::ReadArchive(const archive::IArchive& ar)
{
	Model candidate;
	const auto result = candidate.Resource::ReadArchive(ar);
	if (!result)
		return result;

	if (!IsManagerOwned())
	{
		m_Key = std::move(candidate.m_Key);
		m_Path = std::move(candidate.m_Path);
	}
	m_Nodes = std::move(candidate.m_Nodes);
	m_Meshes = std::move(candidate.m_Meshes);
	m_Materials = std::move(candidate.m_Materials);
	m_MeshMaterialIndices = std::move(candidate.m_MeshMaterialIndices);
	m_Skeleton = std::move(candidate.m_Skeleton);
	m_Animations = std::move(candidate.m_Animations);
	m_MeshLODs = std::move(candidate.m_MeshLODs);
	m_PlacementEulerDegrees = candidate.m_PlacementEulerDegrees;
	m_ImportSourceUri = std::move(candidate.m_ImportSourceUri);
	m_UseMeshSubfolder = candidate.m_UseMeshSubfolder;
	m_UseMaterialSubfolder = candidate.m_UseMaterialSubfolder;
	m_UseAnimationSubfolder = candidate.m_UseAnimationSubfolder;
	m_UseTextureSubfolder = candidate.m_UseTextureSubfolder;
	if (candidate.HasBundleReferences())
		MarkBundleReferences();
	return result;
}
#pragma endregion

EResult Model::Bind(uint32 slot)
{
    return EResult();
}

// Model-dependent evaluation lives here, outside the isolated AnimationCore target.
bool Engine::AnimationEvaluator::EvaluateModelLocalMatrices(const Animation& animation, const std::vector<ModelNode>& nodes,
    f32 timeInSeconds, bool isLooping, std::vector<mat4>& outLocals)
{
    if (!std::isfinite(timeInSeconds)) return false;
    const auto duration = animation.GetDuration();
    const auto tps = animation.GetTicksPerSecond() > 0.0 ? animation.GetTicksPerSecond() : 25.0;
    if (!std::isfinite(duration) || !std::isfinite(tps)) return false;
    f64 ticks = static_cast<f64>(timeInSeconds) * tps;
    if (duration > 0.0)
    {
        ticks = isLooping ? std::fmod(ticks, duration) : std::clamp(ticks, 0.0, duration);
        if (isLooping && ticks < 0.0) ticks += duration;
    }
    std::unordered_map<wstring, const AnimationTrack*> tracks;
    for (const auto& track : animation.GetTracks())
    {
        const auto [it, inserted] = tracks.emplace(track.TargetBoneName, &track);
        if (!inserted) it->second = nullptr; // duplicate channel: never guess
    }
    std::unordered_map<wstring, size_t> nameCounts;
    for (const auto& node : nodes) ++nameCounts[node.Name];

    std::vector<mat4> matrices;
    matrices.reserve(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        const auto& node = nodes[i];
        mat4 local = node.LocalTransform;
        const auto it = tracks.find(node.Name);
        if (!node.Name.empty() && nameCounts[node.Name] == 1 && it != tracks.end() && it->second)
        {
            const auto& track = *it->second;
            if (!track.RotationKeyframes.empty() || !track.ScaleKeyframes.empty())
            {
                TransformComponent trs;
                if (!TransformSystem::TryAssignLocalMatrix(trs, glm::dmat4(local))) return false;
                if (!track.RotationKeyframes.empty())
                    trs.rotation = InterpolateRotation(track.RotationKeyframes, ticks, duration, isLooping);
                if (!track.ScaleKeyframes.empty())
                    trs.scale = InterpolateScale(track.ScaleKeyframes, ticks, duration, isLooping);
                local = mat4(trs.GetLocalMatrixDouble());
            }
            if (!track.PositionKeyframes.empty())
                local[3] = vec4(InterpolatePosition(track.PositionKeyframes, ticks, duration, isLooping), 1.f);
        }
        if (node.ParentIndex < -1 || (node.ParentIndex >= 0 && static_cast<size_t>(node.ParentIndex) >= i)) return false;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(local[c][r])) return false;
        matrices.push_back(local);
    }
    outLocals = std::move(matrices);
    return true;
}

namespace
{
    bool ComposeModelPose(const std::vector<Engine::ModelNode>& nodes, std::vector<Engine::mat4>& local)
    {
        if (nodes.size() != local.size()) return false;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const auto parent = nodes[i].ParentIndex;
            if (parent < -1 || (parent >= 0 && static_cast<size_t>(parent) >= i)) return false;
            if (parent >= 0) local[i] = local[parent] * local[i];
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    if (!std::isfinite(local[i][c][r])) return false;
        }
        return true;
    }

    Engine::mat4 BlendModelLocal(const Engine::mat4& a, const Engine::mat4& b, float alpha)
    {
        if (alpha <= 0.f || a == b) return a;
        if (alpha >= 1.f) return b;
        Engine::TransformComponent first, second;
        if (!Engine::TransformSystem::TryAssignLocalMatrix(first, glm::dmat4(a)) ||
            !Engine::TransformSystem::TryAssignLocalMatrix(second, glm::dmat4(b)))
            return alpha < .5f ? a : b;
        Engine::BoneLocalPose from{first.position, first.rotation, first.scale};
        Engine::BoneLocalPose to{second.position, second.rotation, second.scale};
        const auto mixed = Engine::AnimationEvaluator::BlendBoneLocalPose(from, to, alpha);
        first.position = mixed.Position; first.rotation = mixed.Rotation; first.scale = mixed.Scale;
        return Engine::mat4(first.GetLocalMatrixDouble());
    }
}

bool Engine::AnimationEvaluator::EvaluateModelNodeMatrices(const Animation& animation, const std::vector<ModelNode>& nodes,
    f32 timeInSeconds, bool isLooping, std::vector<mat4>& outModelMatrices)
{
    std::vector<mat4> pose;
    if (!EvaluateModelLocalMatrices(animation, nodes, timeInSeconds, isLooping, pose) || !ComposeModelPose(nodes, pose)) return false;
    outModelMatrices = std::move(pose);
    return true;
}

bool Engine::AnimationEvaluator::EvaluateBlendedModelNodeMatrices(const std::vector<ModelNode>& nodes,
    const std::vector<ModelMotionSample>& current, const std::vector<ModelMotionSample>& target,
    f32 transitionAlpha, std::vector<mat4>& outModelMatrices)
{
    const auto sampleMotion = [&](const std::vector<ModelMotionSample>& samples, std::vector<mat4>& pose)
    {
        float totalWeight = 0.f;
        std::vector<mat4> samplePose;
        for (const auto& sample : samples)
        {
            const auto* clip = sample.Clip.Get();
            if (!clip || !clip->IsResident() || !std::isfinite(sample.Weight) || sample.Weight <= 0.f) continue;
            if (!EvaluateModelLocalMatrices(*clip, nodes, sample.Time, sample.Looping, samplePose)) return false;
            if (totalWeight <= 0.f) pose = samplePose;
            else for (size_t i = 0; i < pose.size(); ++i)
                pose[i] = BlendModelLocal(pose[i], samplePose[i], sample.Weight / (totalWeight + sample.Weight));
            totalWeight += sample.Weight;
        }
        return totalWeight > 0.f;
    };
    std::vector<mat4> pose, next;
    if (!sampleMotion(current, pose)) return false;
    if (!target.empty() && transitionAlpha > 0.f && sampleMotion(target, next))
        for (size_t i = 0; i < pose.size(); ++i)
            pose[i] = BlendModelLocal(pose[i], next[i], transitionAlpha);
    if (!ComposeModelPose(nodes, pose)) return false;
    outModelMatrices = std::move(pose);
    return true;
}
