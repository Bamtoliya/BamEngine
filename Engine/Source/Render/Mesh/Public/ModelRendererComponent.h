#pragma once

#include "ComponentAnnotations.h"
#include "Model.h"
#include "LODGroupComponent.h"
#include "TransformComponent.h"
#include "AnimatorComponent.h"
#include "MorphTarget.h"
#include <algorithm>
#include <cmath>

namespace Engine
{
    STRUCT()
    struct ENGINE_API ModelMaterialSlotOverride
    {
        REFLECT_BODY()

        PROPERTY()
        ResourceHandle<Model> model;
        PROPERTY(ALLOW_MISSING)
        ResourceHandle<MaterialInterface> source;
        // Only needed when multiple slots share the same source, or no material exists.
        PROPERTY(ALLOW_MISSING)
        ResourceHandle<Mesh> anchorMesh;
        PROPERTY(ALLOW_MISSING)
        bool hadSource = false;
        PROPERTY(ALLOW_MISSING)
        bool usesAnchor = false;
        PROPERTY()
        ResourceHandle<MaterialInterface> material;
    };

    STRUCT()
    struct ENGINE_API ModelPartEquipmentOverride
    {
        REFLECT_BODY()
        PROPERTY(EDITABLE)
        ResourceHandle<Model> model;
        PROPERTY(EDITABLE)
        wstring nodeKey;
        PROPERTY(EDITABLE)
        wstring attachmentKey;
        PROPERTY(EDITABLE)
        ResourceHandle<Mesh> mesh;
        PROPERTY(EDITABLE, ALLOW_MISSING)
        ResourceHandle<MaterialInterface> material;
    };

    // Compact model instance; model nodes are render parts, not scene entities.
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_MODEL_RENDERER"), CATEGORY("CATEGORY_RENDER"))
    struct ModelRendererComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MODEL_HANDLE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
        ResourceHandle<Model> modelHandle;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MODEL_FALLBACK_MATERIAL"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
        ResourceHandle<MaterialInterface> fallbackMaterial;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CAST_SHADOW"), CATEGORY("CATEGORY_RENDER"))
        bool castShadow = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_RECEIVE_DECALS"), CATEGORY("CATEGORY_RENDER"))
        bool receiveDecals = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CUSTOM_DATA"), CATEGORY("CATEGORY_RENDER"))
        vec4 customData{ 0.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CONTRIBUTE_TRANSLUCENT_DEPTH"), CATEGORY("CATEGORY_RENDER"))
        bool contributeTranslucentDepth = true;

        PROPERTY(ALLOW_MISSING, VISIBLE(false))
        std::vector<ModelMaterialSlotOverride> materialOverrides;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MODEL_EQUIPMENT"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
        std::vector<ModelPartEquipmentOverride> partEquipmentOverrides;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MORPH_WEIGHTS"), CATEGORY("CATEGORY_ANIMATION"))
        std::unordered_map<std::string, f32> morphWeights;

        // Each authored part/LOD owns its own mutable morph mesh.
        std::unordered_map<size_t, MorphMeshRuntimeState> morphRuntime;

        // Discover authored morph names even when there are no child ECS mesh entities.
        [[nodiscard]] std::vector<std::string> GetMorphTargetNames() const
        {
            std::vector<std::string> names;
            const auto* model = modelHandle.Get();
            if (!model || !model->IsResident()) return names;
            for (const auto& handle : model->GetMeshHandles())
                if (const auto* mesh = handle.Get(); mesh && mesh->HasMorphTargets())
                    for (const auto& target : mesh->GetMorphTargets()) names.push_back(target.name);
            std::sort(names.begin(), names.end());
            names.erase(std::unique(names.begin(), names.end()), names.end());
            return names;
        }

        void SetMorphWeight(std::string_view name, f32 weight)
        {
            if (name.empty() || !std::isfinite(weight)) return;
            morphWeights[std::string(name)] = weight;
        }

        [[nodiscard]] f32 GetMorphWeight(std::string_view name) const
        {
            const auto it = morphWeights.find(std::string(name));
            return it != morphWeights.end() ? it->second : 0.0f;
        }

        void ClearMorphWeights()
        {
            morphWeights.clear();
            // Keep runtime meshes alive for outstanding render commands; Resolve returns the base mesh.
        }


        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MODEL_AUTO_LOD"), CATEGORY("CATEGORY_DETAIL_LOD"))
        bool autoLOD = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LOD1_SCREEN_COVERAGE"), RANGE(0.01f, 1.0f, 0.01f), CATEGORY("CATEGORY_DETAIL_LOD"))
        float lod1ScreenCoverage = 0.25f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LOD2_SCREEN_COVERAGE"), RANGE(0.01f, 1.0f, 0.01f), CATEGORY("CATEGORY_DETAIL_LOD"))
        float lod2ScreenCoverage = 0.08f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_HYSTERESIS_MARGIN"), RANGE(0.005f, 0.1f, 0.005f), CATEGORY("CATEGORY_DETAIL_LOD"))
        float lodHysteresisMargin = 0.02f;

        // One selected stage per model instance and view; runtime only.
        ViewLODState modelViewLODs;
        ResourceHandle<Model> lodStateModel;
        std::vector<mat4> bindPalette;

        // Resolve by resource identity, not array position. A missing or ambiguous
        // identity after reimport is deliberately ignored rather than retargeted.
        [[nodiscard]] uint32 FindOverrideSlot(const ModelMaterialSlotOverride& value) const
        {
            const auto* model = modelHandle.Get();
            if (!model || value.model != modelHandle || (value.hadSource && !value.source.IsValid()) ||
                (value.usesAnchor && !value.anchorMesh.IsValid())) return UINT32_MAX;
            const auto& materials = model->GetMaterialHandles();
            const auto& mapping = model->GetMeshMaterialIndices();
            const auto& meshes = model->GetMeshHandles();
            uint32 found = UINT32_MAX;
            for (uint32 i = 0; i < materials.size(); ++i)
            {
                if (materials[i] != value.source) continue;
                if (value.usesAnchor)
                {
                    bool matched = false;
                    for (size_t m = 0; m < mapping.size() && m < meshes.size(); ++m)
                        if (mapping[m] == i && meshes[m] == value.anchorMesh) matched = true;
                    if (!matched) continue;
                }
                if (found != UINT32_MAX) return UINT32_MAX;
                found = i;
            }
            return found;
        }

        [[nodiscard]] ResourceHandle<MaterialInterface> GetMaterialOverride(uint32 slot) const
        {
            if (slot == UINT32_MAX) return {};
            for (auto it = materialOverrides.rbegin(); it != materialOverrides.rend(); ++it)
                if (FindOverrideSlot(*it) == slot && it->material.IsValid()) return it->material;
            return {};
        }

        [[nodiscard]] ResourceHandle<MaterialInterface> ResolveMaterialSlot(uint32 slot) const
        {
            if (auto value = GetMaterialOverride(slot); value.IsValid()) return value;
            const auto* model = modelHandle.Get();
            if (model && slot < model->GetMaterialHandles().size())
            {
                const auto& source = model->GetMaterialHandles()[slot];
                if (source.IsValid()) return source;
            }
            return fallbackMaterial;
        }

        bool SetMaterialOverride(uint32 slot, ResourceHandle<MaterialInterface> material)
        {
            const auto* model = modelHandle.Get();
            if (!model || slot >= model->GetMaterialHandles().size()) return false;
            auto sameSlot = [&](const ModelMaterialSlotOverride& value) { return FindOverrideSlot(value) == slot; };
            if (!material.IsValid() || material == model->GetMaterialHandles()[slot])
            {
                std::erase_if(materialOverrides, sameSlot);
                return true;
            }
            ModelMaterialSlotOverride value;
            value.model = modelHandle;
            value.source = model->GetMaterialHandles()[slot];
            value.hadSource = value.source.IsValid();
            value.material = material;
            if (FindOverrideSlot(value) != slot || !value.hadSource)
            {
                value.usesAnchor = true;
                const auto& mapping = model->GetMeshMaterialIndices();
                const auto& meshes = model->GetMeshHandles();
                for (size_t i = 0; i < mapping.size() && i < meshes.size(); ++i)
                {
                    if (mapping[i] != slot || !meshes[i].IsValid()) continue;
                    value.anchorMesh = meshes[i];
                    if (FindOverrideSlot(value) == slot) break;
                    value.anchorMesh.Reset();
                }
                if (!value.anchorMesh.IsValid()) return false;
            }
            std::erase_if(materialOverrides, sameSlot);
            materialOverrides.push_back(std::move(value));
            return true;
        }

        [[nodiscard]] bool BuildModelNodeMatrices(std::vector<mat4>& out, const AnimatorComponent* animator = nullptr) const
        {
            const auto* model = modelHandle.Get();
            if (!model || !model->IsResident()) return false;
            const auto& nodes = model->GetNodes();
            if (animator)
            {
                const auto& state = animator->runtimeState;
                if (state.HasStateMachine())
                {
                    if (AnimationEvaluator::EvaluateBlendedModelNodeMatrices(nodes, state.GetModelCurrentSamples(),
                        state.GetModelTargetSamples(), state.GetModelTransitionAlpha(), out)) return true;
                    if (const auto* clip = state.GetCurrentClip(); clip && clip->IsResident())
                    {
                        const auto* sm = state.GetStateMachine().get();
                        const auto* current = sm ? sm->FindState(state.GetCurrentStateName()) : nullptr;
                        if (AnimationEvaluator::EvaluateModelNodeMatrices(*clip, nodes, state.GetStateTime(),
                            current ? current->isLooping : animator->isLooping, out)) return true;
                    }
                }
                else if (const auto* clip = animator->currentClip.Get(); clip && clip->IsResident())
                {
                    if (AnimationEvaluator::EvaluateModelNodeMatrices(*clip, nodes, animator->currentTime,
                        animator->isLooping, out)) return true;
                }
            }
            std::vector<mat4> rest;
            rest.reserve(nodes.size());
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                const auto& node = nodes[i];
                if (node.ParentIndex < -1 || (node.ParentIndex >= 0 && static_cast<size_t>(node.ParentIndex) >= i)) return false;
                rest.push_back(node.ParentIndex < 0 ? node.LocalTransform : rest[node.ParentIndex] * node.LocalTransform);
            }
            out = std::move(rest);
            return true;
        }

        [[nodiscard]] bool TryGetModelNodeTransform(const wstring& sourceKey, const AnimatorComponent* animator,
            mat4& out) const
        {
            const auto* model = modelHandle.Get();
            if (!model || sourceKey.empty()) return false;
            size_t found = SIZE_MAX;
            const auto& nodes = model->GetNodes();
            for (size_t i = 0; i < nodes.size(); ++i)
            {
                if (nodes[i].SourceNodeKey != sourceKey) continue;
                if (found != SIZE_MAX) return false;
                found = i;
            }
            if (found == SIZE_MAX) return false;
            TransformComponent placement;
            if (!placement.SetEulerRotation(model->GetPlacementEulerDegrees())) return false;
            const mat4 placementMatrix(placement.GetLocalMatrixDouble());
            // A skeletal node follows the final rendered pose (including layers and IK),
            // not the rigid model-node track evaluator.
            const auto skeletonHandle = model->GetSkeleton();
            const auto* skeleton = skeletonHandle.Get();
            if (animator && skeleton && animator->compactPoseSkeleton == skeletonHandle &&
                std::count_if(nodes.begin(), nodes.end(), [&](const auto& n) { return n.Name == nodes[found].Name; }) == 1)
            {
                const auto& bones = skeleton->GetBones();
                const auto bone = skeleton->GetBoneIndex(nodes[found].Name);
                if (bone < bones.size() && bone < animator->finalBoneMatrices.size() &&
                    std::count_if(bones.begin(), bones.end(), [&](const auto& b) { return b.Name == nodes[found].Name; }) == 1)
                {
                    out = placementMatrix * animator->finalBoneMatrices[bone] * glm::inverse(bones[bone].OffsetMatrix);
                    return true;
                }
            }
            std::vector<mat4> matrices;
            if (!BuildModelNodeMatrices(matrices, animator) || found >= matrices.size()) return false;
            out = placementMatrix * matrices[found];
            return true;
        }

        [[nodiscard]] EResult BuildRenderParts(std::vector<ModelRenderPart>& outParts, const AnimatorComponent* animator = nullptr) const
        {
            const auto* model = modelHandle.Get();
            if (!model || !model->IsResident()) return EResult::Fail;
            std::vector<ModelRenderPart> parts;
            const auto result = model->BuildRenderParts(parts, {}, true);
            if (result != EResult::Success) return result;
            TransformComponent placement;
            if (!placement.SetEulerRotation(model->GetPlacementEulerDegrees())) return EResult::InvalidArgument;
            const mat4 placementMatrix(placement.GetLocalMatrixDouble());
            std::vector<mat4> nodeMatrices;
            if (!BuildModelNodeMatrices(nodeMatrices, animator)) return EResult::Fail;
            const auto& mapping = model->GetMeshMaterialIndices();
            auto effectiveMaterials = model->GetMaterialHandles();
            for (const auto& value : materialOverrides)
            {
                const auto slot = FindOverrideSlot(value);
                if (slot < effectiveMaterials.size() && value.material.IsValid()) effectiveMaterials[slot] = value.material;
            }
            auto resolveMeshMaterial = [&](uint32 meshIndex) -> ResourceHandle<MaterialInterface>
            {
                if (meshIndex < mapping.size() && mapping[meshIndex] < effectiveMaterials.size())
                {
                    const auto& material = effectiveMaterials[mapping[meshIndex]];
                    if (material.IsValid()) return material;
                }
                return fallbackMaterial;
            };
            for (auto& part : parts)
            {
                if (const auto* mesh = part.MeshHandle.Get(); mesh && (mesh->GetSkinBindingSignature() != 0 || (mesh->IsResident() && mesh->IsSkinned())))
                {
                    // Skin palette already contains model-space node transforms.
                    part.ModelLocalTransform = placementMatrix;
                }
                else
                {
                    const mat4& local = part.NodeIndex < nodeMatrices.size() ? nodeMatrices[part.NodeIndex] : part.ModelLocalTransform;
                    part.ModelLocalTransform = placementMatrix * local;
                }
                part.MaterialHandle = resolveMeshMaterial(part.MeshIndex);
                if (part.LOD2MaterialMeshIndex < mapping.size())
                    part.LOD2MaterialHandle = resolveMeshMaterial(part.LOD2MaterialMeshIndex);
                if (partEquipmentOverrides.empty()) continue;
                const auto& node = model->GetNodes()[part.NodeIndex];
                if (part.AttachmentIndex >= node.MeshAttachmentKeys.size() || node.SourceNodeKey.empty()) continue;
                const auto& key = node.MeshAttachmentKeys[part.AttachmentIndex];
                if (key.empty()) continue;
                // Never apply an override to an ambiguous or renamed source attachment.
                if (std::count_if(model->GetNodes().begin(), model->GetNodes().end(),
                    [&](const auto& n) { return n.SourceNodeKey == node.SourceNodeKey; }) != 1 ||
                    std::count(node.MeshAttachmentKeys.begin(), node.MeshAttachmentKeys.end(), key) != 1) continue;
                for (auto it = partEquipmentOverrides.rbegin(); it != partEquipmentOverrides.rend(); ++it)
                {
                    if (it->model != modelHandle || it->nodeKey != node.SourceNodeKey || it->attachmentKey != key) continue;
                    const auto* source = part.MeshHandle.Get();
                    const auto* replacement = it->mesh.Get();
                    if (!source || !replacement || !source->IsResident() || !replacement->IsResident() ||
                        source->IsSkinned() != replacement->IsSkinned()) break;
                    const auto skeleton = model->GetSkeleton();
                    if (replacement->IsSkinned() && (!skeleton.Get() || !replacement->IsSkinCompatibleWith(*skeleton.Get()))) break;
                    part.MeshHandle = it->mesh;
                    if (it->material.IsValid()) part.MaterialHandle = it->material;
                    part.LOD1Mesh.Reset();
                    part.LOD2Mesh.Reset();
                    part.LOD2MaterialHandle.Reset();
                    part.LOD2MaterialMeshIndex = UINT32_MAX;
                    break;
                }
            }
            outParts = std::move(parts);
            return EResult::Success;
        }
    };
}
