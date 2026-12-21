#include "MeshRenderSystem.h"
#include "ComponentEnable.h"
#include "WorldComponents.h"
#include "StaticMeshRendererComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "AnimatorComponent.h"
#include "SurfaceWetnessReceiverComponent.h"
#include "LODGroupComponent.h"
#include "RenderDomainHooks.h"
#include "RenderCommands.h"
#include "ResourceHandle.h"
#include "Mesh.h"
#include "ResidentMeshLODs.h"
#include "Material.h"
#include "Renderer.h"
#include "RenderPass.h"
#include "PickingManager.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "RHI.h"
#include "RHITexture.h"
#include "Shader.h"
#include "StreamingDemand.h"
#include "FrustumCuller.h"
#include "AnimationSceneQuery.h"
#include "RaytracingSceneManager.h"
#include "MotionHistory.h"

namespace
{
    using namespace Engine;

    // 순서 무관 투명을 쓰는 뷰에서는 알파 반투명 메시를 누적 패스가 받고 일반 반투명 패스는 받지 않는다.
    // 파티클·스프라이트는 이 함수를 쓰지 않으므로 일반 반투명 패스에 그대로 남는다.
    bool AcceptsMeshBlendMode(const RenderPass& pass, bool viewHasOrderIndependent, EBlendMode mode)
    {
        const bool alphaMode = IsDitheredShadowBlendMode(mode); // AlphaBlend·NonPremultiplied
        if (pass.IsOrderIndependent())
            return alphaMode && pass.IsAcceptsBlendMode(mode);
        if (alphaMode && viewHasOrderIndependent && pass.GetPassType() == ERenderPassType::ForwardTransparent)
            return false;
        return pass.IsAcceptsBlendMode(mode);
    }

    // 알파 반투명 재질이 알파 식을 쓰는 섀도 캐스터로 제출될 후보인지. 메시 조건은 Renderer::UsesMaskedShadow가 따로 확인한다.
    // 투과율 패스는 반투명 캐스터를 직접 받고, 불투명 섀도 패스는 투과율 패스가 맡지 않을 때만 디더링 알파 캐스터로 받는다.
    bool IsDitheredShadowCaster(const RenderPass& pass, const MaterialInterface& material)
    {
        const EBlendMode mode = material.GetBlendMode();
        if (pass.GetPassType() != ERenderPassType::Shadow || !IsDitheredShadowBlendMode(mode))
            return false;
        if (pass.IsShadowTransmittance())
            return true;
        return !pass.UsesTransmittanceShadow() && !pass.IsAcceptsBlendMode(mode) && pass.IsAcceptsBlendMode(EBlendMode::Opaque);
    }
}

EResult MeshRenderSystem::Initialize(void* arg)
{
	return EResult::Success;
}

void MeshRenderSystem::Free()
{
}

MeshRenderSystem* MeshRenderSystem::Create(void* arg)
{
	auto* instance = new MeshRenderSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}


void MeshRenderSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
    auto& renderer = Renderer::Get();

    // 1. 활성 뷰포트/패스별 고유 카메라 정보(위치, ProjY) 추출 및 묶음 구성
    m_ScratchTargets.clear();
    m_ScratchViews.clear();
    m_ScratchStreamingViews.clear();
    auto& targets = m_ScratchTargets;
    auto& views = m_ScratchViews;
    auto& streamingViews = m_ScratchStreamingViews; // views와 같은 순서
    const auto* backBuffer = renderer.GetRHI() ? renderer.GetRHI()->GetBackBuffer() : nullptr;

    for (const auto& viewport : renderer.GetActiveViewportCameras())
    {
        if (!viewport.acceptsSceneSubmissions) continue;
        RenderPass* pass = viewport.renderPass;
        if (!pass) continue;

        const ERenderPassType passType = pass->GetPassType();
        const bool isShadowPass = (passType == ERenderPassType::Shadow);

        if (!isShadowPass && !viewport.hasCamera) continue;
        if (passType != ERenderPassType::Geometry && passType != ERenderPassType::Forward &&
            passType != ERenderPassType::ForwardTransparent && passType != ERenderPassType::Distortion && !isShadowPass)
            continue;

        auto it = std::find_if(targets.begin(), targets.end(), [pass](const PassTarget& t) {
            return t.pass == pass;
            });
        if (it == targets.end())
        {
            PassTarget target;
            target.pass = pass;
            target.hasLODCamera = viewport.hasLODCamera;
            if (viewport.hasLODCamera)
            {
                target.cameraPos = viewport.lodCamera.cameraPosition;
                target.projY = glm::max(std::abs(viewport.lodCamera.projMatrix[1][1]), 0.1f);
                target.viewID = viewport.viewID;
            }
            if (target.viewID != INVALID_PASS_ID)
            {
                const auto found = std::find(views.begin(), views.end(), target.viewID);
                target.viewIndex = static_cast<size_t>(found - views.begin());
                if (found == views.end())
                {
                    views.push_back(target.viewID);
                    StreamingView streamingView;
                    streamingView.CameraPosition = target.cameraPos;
                    // 원근 투영의 w 부호로 뷰 공간의 앞 방향(+Z 또는 -Z)을 정한다.
                    const bool forwardIsNegativeZ = viewport.lodCamera.projMatrix[2][3] < 0.0f;
                    streamingView.Forward = vec3(viewport.lodCamera.invViewMatrix[2]) * (forwardIsNegativeZ ? -1.0f : 1.0f);
                    streamingView.ProjectionScaleY = target.projY;
                    // 뷰포트는 창보다 크지 않으므로 창 높이를 쓰면 부족하게 올리지 않는다.
                    if (backBuffer) streamingView.ViewHeight = static_cast<f32>(backBuffer->GetHeight());
                    streamingView.Orthographic = viewport.lodCamera.projMatrix[3][3] == 1.0f;
                    streamingViews.push_back(streamingView);
                }
            }
            targets.push_back(target);
        }
    }

    if (targets.empty()) return;
    for (auto& target : targets)
    {
        if (target.viewID == INVALID_PASS_ID) continue;
        target.viewHasOrderIndependent = std::any_of(targets.begin(), targets.end(), [&target](const PassTarget& other)
            { return other.viewID == target.viewID && other.pass->IsOrderIndependent(); });
    }
    m_ScratchViewLODs.assign(views.size(), -1);
    auto& viewLODs = m_ScratchViewLODs;

    auto* streamer = ResourceStreamer::IsCreated() && ResourceStreamer::Get().HasEntries() ? &ResourceStreamer::Get() : nullptr;
    // UV를 그대로 쓰는 엔진 기본 셰이더인지. 다른 셰이더는 UV를 바꿀 수 있어 가장 자세한 밉을 요청한다.
    m_ScratchPlainUVShaders.clear();
    auto& plainUVShaders = m_ScratchPlainUVShaders;
    const auto usesPlainUV = [&plainUVShaders](const MaterialInterface& material)
        {
            const Shader* shader = material.GetPixelShader(ERenderPassType::Geometry);
            const EBlendMode blendMode = material.GetBlendMode();
            if (!shader || (blendMode != EBlendMode::Opaque && blendMode != EBlendMode::Masked) || !material.GetShaderGraphPath().empty()) return false;
            const auto [found, inserted] = plainUVShaders.try_emplace(shader, false);
            if (inserted) found->second = ToLowerWStr(shader->GetKey()).ends_with(L"gbufferps");
            return found->second;
        };

    // 2. 씬 엔티티 순회 및 패스별 독립 LOD 메시 제출
    for (Scene* scene : activeScenes)
    {
        if (!scene) continue;

        auto& sceneWorld = scene->GetRegistry();
        // 다른 씬의 같은 엔티티 번호와 구분하기 위한 값. 0은 추적하지 않는 물체이므로 피한다.
        const uint32 motionSceneId = static_cast<uint32>(std::hash<const Scene*>{}(scene)) | 1u;
        // TLAS를 빌드할 씬의 캐스터만 섀도맵 제외 후보로 표시한다. 함께 활성화된 다른 씬은 섀도맵에 남는다.
        const auto isRaytraced = [scene](RenderPassID viewID)
            {
                return viewID != INVALID_PASS_ID && RaytracingSceneManager::IsCreated() &&
                    RaytracingSceneManager::Get().IsSceneRequested(scene, viewID);
            };
        const auto& splineHooks = RenderDomainHooks::GetSplineHooks();
        if (splineHooks.PruneSplineMeshes)
            splineHooks.PruneSplineMeshes(sceneWorld);

        std::vector<StaticDrawCommand> splineCommands;
        auto view = sceneWorld.view<StaticMeshRendererComponent, WorldTransformComponent, FlagComponent>();
        for (auto [entity, meshRenderer, worldTransform, flag] : view.each())
        {
            if (!IsComponentEnabled<StaticMeshRendererComponent>(sceneWorld, entity)) continue;
            if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() ||
                HasFlag(flag.effectiveFlags, EEntityFlag::Dead))
            {
                continue;
            }

            Mesh* baseMesh = meshRenderer.meshHandle.Get();
            MaterialInterface* material = meshRenderer.materialHandle.Get();
            if (splineHooks.IsSplineMeshEntity && splineHooks.IsSplineMeshEntity(sceneWorld, entity))
            {
                const uint32 pickingId = (baseMesh && material)
                    ? PickingManager::RegisterPickingEntityIfActive<StaticMeshRendererComponent>(scene, entity)
                    : 0u;
                splineCommands.clear();
                if (splineHooks.TryBuildSplineMeshCommands &&
                    splineHooks.TryBuildSplineMeshCommands(sceneWorld, entity, worldTransform.worldMatrix, baseMesh, material, pickingId, splineCommands) &&
                    material)
                {
                    for (const auto& target : targets)
                    {
                        if (target.pass->GetPassType() == ERenderPassType::Shadow && !meshRenderer.castShadow)
                            continue;
                        // 투과율 섀도 패스는 알파 식을 아는 메시만 받는다. 스플라인 메시는 제외한다.
                        if (target.pass->IsShadowTransmittance())
                            continue;

                        if (!AcceptsMeshBlendMode(*target.pass, target.viewHasOrderIndependent, material->GetBlendMode()))
                            continue;

                        // 배치 인스턴스와 변형 메시도 월드 행렬만 움직이면 모션 벡터를 만든다. 정점이 변하는 변형 메시는
                        // 렌더러가 메시 주소와 GeometryVersion(ownedMesh)으로 형상이 바뀐 프레임을 가려낸다.
                        uint32 instanceIndex = 0;
                        for (StaticDrawCommand command : splineCommands)
                        {
                            command.receiveDecals = meshRenderer.receiveDecals;
                            command.contributeTranslucentDepth = meshRenderer.contributeTranslucentDepth;
                            command.customData = meshRenderer.customData;
                            command.objectId = { motionSceneId, static_cast<uint32>(entt::to_integral(entity)), instanceIndex++ };
                            renderer.SubmitStatic(command, target.pass->GetID());
                        }
                    }
                }

                continue;
            }
            if (!baseMesh || !material) continue;

            auto* lodGroup = TryGetEnabledComponent<LODGroupComponent>(scene->GetRegistry(), entity);
            // 자세한 메시를 읽는 동안에는 준비된 LOD를 대신 그린다.
            const ResidentMeshLODs lodMeshes(baseMesh, lodGroup);
            const Mesh* boundsMesh = lodMeshes.Find(0);
            if (!boundsMesh)
            {
                // 대신 그릴 것이 없는 메시는 크기를 모르므로 가장 먼저 읽는다.
                if (streamer && baseMesh) streamer->RequestMesh(*baseMesh, 1.0f);
                continue;
            }

            const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<StaticMeshRendererComponent>(scene, entity);

            // 정점에 배치가 구워진 메시도 올바르게 판정하도록 엔티티 위치가 아니라 경계 상자 중심에서 거리를 잰다.
            vec3 lodCenter(0.0f);
            float lodRadius = 0.0f;
            LODThresholds lodThresholds;
            if (lodGroup)
            {
                const mat4& worldMatrix = worldTransform.worldMatrix;
                const vec3 boundsMin = boundsMesh->GetMin();
                const vec3 boundsMax = boundsMesh->GetMax();
                const float maxScale = glm::max(glm::length(vec3(worldMatrix[0])),
                    glm::max(glm::length(vec3(worldMatrix[1])), glm::length(vec3(worldMatrix[2]))));
                lodCenter = vec3(worldMatrix * vec4((boundsMin + boundsMax) * 0.5f, 1.0f));
                lodRadius = glm::length(boundsMax - boundsMin) * 0.5f * maxScale;
                lodThresholds.LOD1Coverage = lodGroup->lod1ScreenCoverage;
                lodThresholds.LOD2Coverage = lodGroup->lod2ScreenCoverage;
                lodThresholds.HysteresisMargin = lodGroup->hysteresisMargin;
                lodThresholds.HasLOD1 = lodGroup->lod1Mesh.Get() != nullptr;
                lodThresholds.HasLOD2 = lodGroup->lod2Mesh.Get() != nullptr;
                std::fill(viewLODs.begin(), viewLODs.end(), -1);
            }
            if (streamer)
            {
                BoundingBox worldBounds;
                const bool hasBounds = BoundingBox(boundsMesh->GetMin(), boundsMesh->GetMax()).TryTransformToAABB(worldTransform.worldMatrix, worldBounds);
                const mat4& matrix = worldTransform.worldMatrix;
                const float scale = glm::max(glm::length(vec3(matrix[0])), glm::max(glm::length(vec3(matrix[1])), glm::length(vec3(matrix[2]))));
                const float uvDensity = hasBounds && usesPlainUV(*material) ? boundsMesh->GetUVDensity() : 0.0f;
                for (size_t viewIndex = 0; viewIndex < streamingViews.size(); ++viewIndex)
                {
                    const auto& streamingView = streamingViews[viewIndex];
                    if (!hasBounds)
                    {
                        streamer->RequestMesh(*baseMesh, 1.0f);
                        streamer->RequestMaterial(*material, 0.0f, 1.0f);
                        continue;
                    }
                    const vec3 center = worldBounds.Center();
                    const float coverage = ComputeScreenCoverage(glm::length(worldBounds.Extent()), streamingView.ProjectionScaleY,
                        streamingView.Orthographic ? 1.0f : glm::distance(streamingView.CameraPosition, center));
                    const float priority = ComputeStreamingPriority(streamingView, worldBounds, coverage);
                    // 준비된 LOD로 바꾸기 전의, 화면에 필요한 LOD를 요청한다.
                    const Mesh* wantedMesh = baseMesh;
                    if (lodGroup)
                    {
                        const float lodCoverage = ComputeScreenCoverage(lodRadius, streamingView.ProjectionScaleY, glm::distance(streamingView.CameraPosition, lodCenter));
                        wantedMesh = lodMeshes.Meshes[SelectLODIndex(lodCoverage, lodGroup->viewLODs.Get(views[viewIndex]), lodThresholds)];
                    }
                    streamer->RequestMesh(*wantedMesh, priority);
                    streamer->RequestMaterial(*material, ComputePixelsPerUV(streamingView, worldBounds, scale, uvDensity), priority);
                }
            }
            // 같은 뷰의 GBuffer·포워드·그림자 패스와 TLAS가 같은 LOD를 쓰도록 뷰마다 한 번만 고른다.
            const auto selectLOD = [&](const PassTarget& target) -> int32
                {
                    if (!target.hasLODCamera) return ResolveResidentLOD(0, lodMeshes.Mask);
                    const float coverage = ComputeScreenCoverage(lodRadius, target.projY, glm::distance(target.cameraPos, lodCenter));
                    if (target.viewIndex >= viewLODs.size())
                        return ResolveResidentLOD(SelectLODIndex(coverage, 0, lodThresholds), lodMeshes.Mask);
                    int32& selected = viewLODs[target.viewIndex];
                    if (selected < 0)
                    {
                        selected = ResolveResidentLOD(SelectLODIndex(coverage, lodGroup->viewLODs.Get(target.viewID), lodThresholds), lodMeshes.Mask);
                        lodGroup->viewLODs.Set(target.viewID, selected);
                    }
                    return selected;
                };

            for (const auto& target : targets)
            {
                if (target.pass->GetPassType() == ERenderPassType::Shadow && !meshRenderer.castShadow)
                    continue;

                // 반투명 재질은 불투명을 받는 그림자 패스에도 디더링 알파 캐스터로 제출한다(셰이더 그래프·사용자 그림자 셰이더 재질은 제외).
                const bool dithered = IsDitheredShadowCaster(*target.pass, *material);
                if (!dithered && !AcceptsMeshBlendMode(*target.pass, target.viewHasOrderIndependent, material->GetBlendMode()))
                    continue;

                Mesh* activeMesh = baseMesh;

                if (lodGroup)
                {
                    activeMesh = lodMeshes.Meshes[selectLOD(target)];
                }
                if (dithered && !renderer.UsesMaskedShadow(activeMesh, material))
                    continue;

                StaticDrawCommand command;
                command.mesh = activeMesh;
                command.material = material;
                command.worldMatrix = worldTransform.worldMatrix;

                const BoundingBox localBounds(activeMesh->GetMin(), activeMesh->GetMax());
                BoundingBox worldBounds;
                if (localBounds.IsValid() && localBounds.TryTransformToAABB(command.worldMatrix, worldBounds))
                    command.worldBounds = worldBounds;

                command.pickingId = pickingId;
                command.receiveDecals = meshRenderer.receiveDecals;
                command.contributeTranslucentDepth = meshRenderer.contributeTranslucentDepth;
                command.customData = meshRenderer.customData;
                command.objectId = { motionSceneId, static_cast<uint32>(entt::to_integral(entity)) };
                // 반투명 캐스터는 TLAS에 없으므로 광선 추적 캐스터로 표시하지 않는다(섀도맵에서 빠지면 안 된다).
                if (!dithered && target.pass->GetPassType() == ERenderPassType::Shadow && isRaytraced(target.viewID))
                {
                    command.raytracedScene = scene;
                    command.raytracedViewID = target.viewID;
                    command.raytracedEntityIndex = static_cast<uint32>(entt::to_entity(entity));
                }
                renderer.SubmitStatic(command, target.pass->GetID());
            }
        }

        // 3. 스킨드 메시(SkinnedMeshRendererComponent) 순회 및 렌더러 제출
        auto& world = scene->GetRegistry();

        auto skinnedView = world.view<SkinnedMeshRendererComponent, WorldTransformComponent, FlagComponent>();
        for (auto [entity, skinnedRenderer, worldTransform, flag] : skinnedView.each())
        {
            if (!IsComponentEnabled<SkinnedMeshRendererComponent>(world, entity)) continue;
            if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() ||
                HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

            skinnedRenderer.UpdateTemporaryEffects(dt);

            Mesh* mesh = nullptr;
            MaterialInterface* material = nullptr;
            MaterialConstants constants{};
            skinnedRenderer.ResolveRenderState(mesh, material, constants);
            if (!mesh || !material) continue;

            // 자신 또는 부모(루트) 계층의 AnimatorComponent에서 계산된 본 행렬 목록 참조
            const auto animatorEntity = FindAnimatorEntityInAncestors(world, entity);
            const auto* animator = animatorEntity != entt::null ? TryGetEnabledComponent<AnimatorComponent>(world, animatorEntity) : nullptr;
            const std::vector<mat4>* boneMatrices = (animator && !animator->finalBoneMatrices.empty())
                ? &animator->finalBoneMatrices : nullptr;

            // Pre-skinning Morph Target(Blendshape) 적용 (공유 원본 Mesh 비변조)
            if (mesh->HasMorphTargets())
            {
                const auto* animatedMorphs = (animator && !animator->evaluatedMorphWeights.empty())
                    ? &animator->evaluatedMorphWeights : nullptr;
                mesh = skinnedRenderer.morphRuntime.Resolve(mesh, skinnedRenderer.morphWeights, animatedMorphs);
            }

            SkinnedDrawCommand command;
            command.mesh = mesh;
            command.material = material;
            command.materialConstants = constants;
            // 스킨드 메시 정점은 본 행렬에 의해 스켈레톤/애니메이터 루트 공간으로 변환되므로,
            // DrawCommand의 월드 행렬은 자식 메시 엔티티가 아닌 애니메이터(루트) 엔티티의 월드 행렬을 사용하여 이중 변환(Double Transform)을 방지합니다.
            mat4 renderWorldMatrix = worldTransform.worldMatrix;
            if (animatorEntity != entt::null)
            {
                if (const auto* animWorld = world.try_get<WorldTransformComponent>(animatorEntity))
                    renderWorldMatrix = animWorld->worldMatrix;
            }

            command.worldMatrix = renderWorldMatrix;
            command.boneMatrices = boneMatrices;
			if (const auto* wetness = TryGetEnabledComponent<SurfaceWetnessReceiverComponent>(world, entity))
			{
				const f32 response = wetness->Response == EWetSurfaceResponse::Cloth ? -1.0f : -2.0f;
				command.surfaceWetness = vec4(wetness->AbsorbedWater, wetness->SurfaceWater, wetness->UseVertexAlpha ? 1.0f : 0.0f, response);
			}
            command.pickingId = PickingManager::RegisterPickingEntityIfActive<SkinnedMeshRendererComponent>(scene, entity);
            command.receiveDecals = skinnedRenderer.receiveDecals;
            command.objectId = { motionSceneId, static_cast<uint32>(entt::to_integral(entity)) };

            for (const auto& target : targets)
            {
                if (target.pass->GetPassType() == ERenderPassType::Shadow && !skinnedRenderer.castShadow)
                    continue;
                const bool dithered = IsDitheredShadowCaster(*target.pass, *material) && renderer.UsesMaskedShadow(mesh, material);
                if (!dithered && !AcceptsMeshBlendMode(*target.pass, target.viewHasOrderIndependent, material->GetBlendMode()))
                    continue;
                SkinnedDrawCommand targetCommand = command;
                if (!dithered && target.pass->GetPassType() == ERenderPassType::Shadow && isRaytraced(target.viewID))
                {
                    targetCommand.raytracedScene = scene;
                    targetCommand.raytracedViewID = target.viewID;
                    targetCommand.raytracedEntityIndex = static_cast<uint32>(entt::to_entity(entity));
                }
                renderer.SubmitSkinned(targetCommand, target.pass->GetID());
            }
        }
    }
}

namespace
{
    struct EntitySkeletonResolverAutoRegister
    {
        EntitySkeletonResolverAutoRegister()
        {
            Engine::SetEntitySkeletonResolver(
                [](const entt::registry& world, entt::entity entity, bool enabledOnly) -> const Engine::Skeleton*
                {
                    const auto* skinned = enabledOnly
                        ? Engine::TryGetEnabledComponent<Engine::SkinnedMeshRendererComponent>(world, entity)
                        : world.try_get<Engine::SkinnedMeshRendererComponent>(entity);
                    return skinned ? skinned->skeletonHandle.Get() : nullptr;
                });
        }
    };
    EntitySkeletonResolverAutoRegister g_EntitySkeletonResolverAutoRegister;
}
