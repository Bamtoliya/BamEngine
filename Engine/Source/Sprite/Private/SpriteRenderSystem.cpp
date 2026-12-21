#include "SpriteRenderSystem.h"
#include "ComponentEnable.h"
#include "WorldComponents.h"
#include "SpriteRendererComponent.h"
#include "ResourceHandle.h"
#include "ResourceManager.h" 
#include "Sprite.h"
#include "Mesh.h"
#include "MaterialInterface.h"
#include "Renderer.h"
#include "RenderDomainHooks.h"
#include "RenderPass.h"
#include "Scene.h"
#include "PickingManager.h"
#include "WorldTextComponent.h"
#include "LocalizationManager.h"
#include "Texture.h"
#include <algorithm>

namespace
{
Engine::SpriteRenderSystem::WorldTextTextureFactoryFn s_WorldTextTextureFactory = nullptr;

// 빌보드 모드에 맞게 월드 행렬의 회전을 이 뷰포트 카메라 기준으로 다시 만든다(위치·스케일 유지).
Engine::mat4 ApplyBillboard(Engine::ESpriteBillboardMode mode, const Engine::mat4& world, const CameraBuffer& camera)
{
    using namespace Engine;
    if (mode == ESpriteBillboardMode::None) return world;

    vec3 worldPos = vec3(world[3]);
    vec3 scale = vec3(
        std::max(glm::length(vec3(world[0])), 0.0001f),
        std::max(glm::length(vec3(world[1])), 0.0001f),
        std::max(glm::length(vec3(world[2])), 0.0001f));

    mat4 rotMatrix = mat4(1.0f);

    if (mode == ESpriteBillboardMode::CameraFacing)
    {
        vec3 camRight = glm::normalize(vec3(camera.invViewMatrix[0]));
        vec3 camUp = glm::normalize(vec3(camera.invViewMatrix[1]));
        vec3 camForward = glm::normalize(vec3(camera.invViewMatrix[2]));
        rotMatrix = mat4(
            vec4(camRight, 0.0f),
            vec4(camUp, 0.0f),
            vec4(camForward, 0.0f),
            vec4(0.0f, 0.0f, 0.0f, 1.0f));
    }
    else if (mode == ESpriteBillboardMode::AxialY)
    {
        vec3 lookDir = camera.cameraPosition - worldPos;
        lookDir.y = 0.0f;
        if (glm::dot(lookDir, lookDir) > 0.0001f)
        {
            lookDir = glm::normalize(lookDir);
            vec3 up = vec3(0.0f, 1.0f, 0.0f);
            vec3 right = glm::normalize(glm::cross(lookDir, up));
            vec3 forward = glm::cross(right, up);
            rotMatrix = mat4(
                vec4(right, 0.0f),
                vec4(up, 0.0f),
                vec4(forward, 0.0f),
                vec4(0.0f, 0.0f, 0.0f, 1.0f));
        }
    }

    return glm::translate(mat4(1.0f), worldPos) * rotMatrix * glm::scale(mat4(1.0f), scale);
}
}

namespace Engine
{

EResult SpriteRenderSystem::Initialize(void* arg)
{
	return EResult::Success;
}

void SpriteRenderSystem::Free()
{
}

SpriteRenderSystem* SpriteRenderSystem::Create(void* arg)
{
	auto* instance = new SpriteRenderSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

void SpriteRenderSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
    auto& renderer = Renderer::Get();

    // 바뀐 글자 텍스처는 이미 제출한 그리기 명령이 끝날 때까지 몇 프레임 더 들고 있다가 놓는다.
    ++m_Frame;
    while (!m_RetiredTexts.empty() && m_Frame - m_RetiredTexts.front().first > 3) m_RetiredTexts.pop_front();

    // Geometry 및 ForwardTransparent 패스 카메라를 함께 수집하여 Masked와 AlphaBlend 스프라이트를 모두 지원한다.
    const auto geometryTargets = renderer.CollectSpriteViewportCameras();
    if (geometryTargets.empty()) return;

    m_Batcher.Begin();

    for (Scene* scene : activeScenes)
    {
        if (!scene) continue;

        auto view = scene->GetRegistry().view<SpriteRendererComponent, WorldTransformComponent, FlagComponent>();

        for (auto [entity, spriteRenderer, worldTransform, flag] : view.each())
        {
            if (!IsComponentEnabled<SpriteRendererComponent>(scene->GetRegistry(), entity)) continue;
            if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

            Sprite* sprite = spriteRenderer.spriteHandle.Get();
            if (!sprite) continue;

            Mesh* mesh = spriteRenderer.meshHandle.Get();
            if (!mesh)
            {
                static ResourceHandle<Mesh> defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"Engine://Mesh/Quad");
                if (!defaultMesh.IsValid())
                    defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"Resources/Mesh/Quad.bammesh");
                mesh = defaultMesh.Get();
            }

            MaterialInterface* material = spriteRenderer.materialHandle.Get();
            if (!material)
            {
                static ResourceHandle<MaterialInterface> defaultMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/SpriteMaterial.bammat.json");
                if (!defaultMat.IsValid())
                    defaultMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Resources/Material/SpriteMaterial.bammat.json");
                material = defaultMat.Get();
            }

            if (!mesh || !material) continue;

            Texture* texture = sprite->GetTexture();
            if (!texture || !texture->GetRHITexture()) continue;

            RHITexture* rhiTex = texture->GetRHITexture();
            const f32 texW = static_cast<f32>(rhiTex->GetWidth());
            const f32 texH = static_cast<f32>(rhiTex->GetHeight());
            if (texW <= 0.0f || texH <= 0.0f) continue;

            const Rect region = sprite->GetRegion();
            const f32 regionW = (region.width > 0.0f) ? region.width : texW;
            const f32 regionH = (region.height > 0.0f) ? region.height : texH;
            const f32 ppu = (sprite->GetPixelPerUnit() > 0.0f) ? sprite->GetPixelPerUnit() : 100.0f;
            const vec2 spriteBaseSize = vec2(regionW, regionH) / ppu;

            vec4 baseUV = sprite->GetUVTransform();
            if (baseUV.z <= 0.f || baseUV.w <= 0.f) continue;

            baseUV.x += spriteRenderer.offset.x * baseUV.z;
            baseUV.y += spriteRenderer.offset.y * baseUV.w;
            baseUV.z *= spriteRenderer.tiling.x;
            baseUV.w *= spriteRenderer.tiling.y;

            if (spriteRenderer.flipX)
            {
                baseUV.x += baseUV.z;
                baseUV.z = -baseUV.z;
            }

            if (spriteRenderer.flipY)
            {
                baseUV.y += baseUV.w;
                baseUV.w = -baseUV.w;
            }

            const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<SpriteRendererComponent>(scene, entity);

            for (const auto& target : geometryTargets)
            {
                if (!target.renderPass->IsAcceptsBlendMode(material->GetBlendMode())) continue;

                const mat4 finalWorldMatrix = ApplyBillboard(spriteRenderer.billboardMode, worldTransform.worldMatrix, target.cameraBuffer);

                // ── 렌더 모드별 드로우 분기 ──
                if (spriteRenderer.drawMode == ESpriteDrawMode::Simple)
                {
                    // [Simple 모드] 기존 단일 쿼드
                    SpriteDrawCommand command;
                    mat4 quadMatrix;
                    if (!sprite->TryGetQuadMatrix(quadMatrix)) continue;

                    command.mesh = mesh;
                    command.texture = texture;
                    command.material = material;
                    command.color = spriteRenderer.color;
                    command.uvTransform = baseUV;
                    command.pickingId = pickingId;
                    command.sortingLayerID = spriteRenderer.sortingLayerID;
                    command.orderInLayer = spriteRenderer.orderInLayer;
                    command.worldMatrix = finalWorldMatrix * quadMatrix;
                    m_Batcher.DrawSprite(command, target.renderPass->GetID());
                }
                else if (spriteRenderer.drawMode == ESpriteDrawMode::Sliced)
                {
                    // [Sliced 모드 (9-Slice)]
                    const vec4 border = sprite->GetBorder(); // Left, Right, Top, Bottom (픽셀)
                    const vec2 targetSize = vec2(
                        (spriteRenderer.size.x > 0.0f) ? spriteRenderer.size.x : spriteBaseSize.x,
                        (spriteRenderer.size.y > 0.0f) ? spriteRenderer.size.y : spriteBaseSize.y);

                    const f32 bL = border.x / ppu;
                    const f32 bR = border.y / ppu;
                    const f32 bT = border.z / ppu;
                    const f32 bB = border.w / ppu;

                    const f32 centerW = (std::max)(0.0f, targetSize.x - bL - bR);
                    const f32 centerH = (std::max)(0.0f, targetSize.y - bT - bB);

                    // UV 분할 계산
                    const f32 u0 = region.left / texW;
                    const f32 u1 = (region.left + border.x) / texW;
                    const f32 u2 = (region.left + regionW - border.y) / texW;
                    const f32 u3 = (region.left + regionW) / texW;

                    const f32 v0 = region.top / texH;
                    const f32 v1 = (region.top + border.z) / texH;
                    const f32 v2 = (region.top + regionH - border.w) / texH;
                    const f32 v3 = (region.top + regionH) / texH;

                    const f32 xSizes[3] = { bL, centerW, bR };
                    const f32 ySizes[3] = { bB, centerH, bT };
                    const f32 uCoords[4] = { u0, u1, u2, u3 };
                    const f32 vCoords[4] = { v3, v2, v1, v0 }; // V좌표는 하단부터 상단으로

                    const vec2 pivot = sprite->GetPivot();
                    const vec2 origin = -pivot * targetSize;

                    f32 currY = origin.y;
                    for (int y = 0; y < 3; ++y)
                    {
                        const f32 curH = ySizes[y];
                        if (curH <= 0.0001f) { continue; }

                        f32 currX = origin.x;
                        for (int x = 0; x < 3; ++x)
                        {
                            const f32 curW = xSizes[x];
                            if (curW <= 0.0001f) { continue; }

                            const vec2 patchCenter = vec2(currX + curW * 0.5f, currY + curH * 0.5f);
                            const mat4 patchMatrix = glm::translate(mat4(1.0f), vec3(patchCenter, 0.0f)) *
                                                     glm::scale(mat4(1.0f), vec3(curW * 0.5f, curH * 0.5f, 1.0f));

                            SpriteDrawCommand command;
                            command.mesh = mesh;
                            command.texture = texture;
                            command.material = material;
                            command.color = spriteRenderer.color;
                            command.uvTransform = vec4(uCoords[x], vCoords[y + 1], uCoords[x + 1] - uCoords[x], vCoords[y] - vCoords[y + 1]);
                            command.pickingId = pickingId;
                            command.sortingLayerID = spriteRenderer.sortingLayerID;
                            command.orderInLayer = spriteRenderer.orderInLayer;
                            command.worldMatrix = finalWorldMatrix * patchMatrix;
                            m_Batcher.DrawSprite(command, target.renderPass->GetID());

                            currX += curW;
                        }
                        currY += curH;
                    }
                }
                else if (spriteRenderer.drawMode == ESpriteDrawMode::Tiled)
                {
                    // [Tiled 모드] 바둑판식 타일 반복
                    const vec2 targetSize = vec2(
                        (spriteRenderer.size.x > 0.0f) ? spriteRenderer.size.x : spriteBaseSize.x,
                        (spriteRenderer.size.y > 0.0f) ? spriteRenderer.size.y : spriteBaseSize.y);

                    const vec2 unitSize = spriteBaseSize;
                    if (unitSize.x <= 0.0001f || unitSize.y <= 0.0001f) continue;

                    const vec2 pivot = sprite->GetPivot();
                    const vec2 origin = -pivot * targetSize;

                    for (f32 y = 0.0f; y < targetSize.y; y += unitSize.y)
                    {
                        const f32 curH = (std::min)(unitSize.y, targetSize.y - y);
                        const f32 fracY = curH / unitSize.y;

                        for (f32 x = 0.0f; x < targetSize.x; x += unitSize.x)
                        {
                            const f32 curW = (std::min)(unitSize.x, targetSize.x - x);
                            const f32 fracX = curW / unitSize.x;

                            const vec2 patchCenter = origin + vec2(x + curW * 0.5f, y + curH * 0.5f);
                            const mat4 patchMatrix = glm::translate(mat4(1.0f), vec3(patchCenter, 0.0f)) *
                                                     glm::scale(mat4(1.0f), vec3(curW * 0.5f, curH * 0.5f, 1.0f));

                            SpriteDrawCommand command;
                            command.mesh = mesh;
                            command.texture = texture;
                            command.material = material;
                            command.color = spriteRenderer.color;
                            command.uvTransform = vec4(baseUV.x, baseUV.y, baseUV.z * fracX, baseUV.w * fracY);
                            command.pickingId = pickingId;
                            command.sortingLayerID = spriteRenderer.sortingLayerID;
                            command.orderInLayer = spriteRenderer.orderInLayer;
                            command.worldMatrix = finalWorldMatrix * patchMatrix;
                            m_Batcher.DrawSprite(command, target.renderPass->GetID());
                        }
                    }
                }
                else if (spriteRenderer.drawMode == ESpriteDrawMode::Filled)
                {
                    // [Filled 모드] 게이지 채우기
                    const f32 amount = std::clamp(spriteRenderer.fillAmount, 0.0f, 1.0f);
                    if (amount <= 0.0001f) continue;

                    vec2 filledSize = spriteBaseSize;
                    vec4 filledUV = baseUV;
                    vec2 pivotOffset = (vec2(0.5f) - sprite->GetPivot()) * spriteBaseSize;

                    if (spriteRenderer.fillMethod == ESpriteFillMethod::Horizontal)
                    {
                        filledSize.x *= amount;
                        filledUV.z *= amount;
                        // 좌측 기준 정렬
                        pivotOffset.x = (-sprite->GetPivot().x + amount * 0.5f) * spriteBaseSize.x;
                    }
                    else if (spriteRenderer.fillMethod == ESpriteFillMethod::Vertical)
                    {
                        filledSize.y *= amount;
                        filledUV.w *= amount;
                        // 하단 기준 정렬
                        pivotOffset.y = (-sprite->GetPivot().y + amount * 0.5f) * spriteBaseSize.y;
                    }

                    const mat4 quadMatrix = glm::translate(mat4(1.0f), vec3(pivotOffset, 0.0f)) *
                                            glm::scale(mat4(1.0f), vec3(filledSize * 0.5f, 1.0f));

                    SpriteDrawCommand command;
                    command.mesh = mesh;
                    command.texture = texture;
                    command.material = material;
                    command.color = spriteRenderer.color;
                    command.uvTransform = filledUV;
                    command.pickingId = pickingId;
                    command.sortingLayerID = spriteRenderer.sortingLayerID;
                    command.orderInLayer = spriteRenderer.orderInLayer;
                    command.worldMatrix = finalWorldMatrix * quadMatrix;
                    m_Batcher.DrawSprite(command, target.renderPass->GetID());
                }
            }
        }
    }

    SubmitWorldText(activeScenes, geometryTargets);

    m_Batcher.Flush();
}

void SpriteRenderSystem::SetWorldTextTextureFactory(WorldTextTextureFactoryFn fn) noexcept
{
    s_WorldTextTextureFactory = fn;
}

void SpriteRenderSystem::SubmitWorldText(const vector<Scene*>& activeScenes, const vector<ViewportCameraInfo>& targets)
{
    auto* rhi = Renderer::Get().GetRHI();
    if (!rhi) return;

    static ResourceHandle<Mesh> defaultMesh;
    static ResourceHandle<MaterialInterface> defaultMaterial;
    if (!defaultMesh.IsValid()) defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"QuadMesh");
    if (!defaultMesh.IsValid()) defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"Engine://Mesh/Quad");
    if (!defaultMaterial.IsValid())
        defaultMaterial = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/SpriteMaterial.bammat.json");
    Mesh* mesh = defaultMesh.Get();
    MaterialInterface* material = defaultMaterial.Get();
    if (!mesh || !material) return;

    for (Scene* scene : activeScenes)
    {
        if (!scene) continue;
        auto& world = scene->GetRegistry();
        for (auto [entity, text, worldTransform, flag] : world.view<WorldTextComponent, WorldTransformComponent, FlagComponent>().each())
        {
            if (!IsComponentEnabled(world, entity, text)) continue;
            if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

            const bool useTranslation = text.useLocalization && !text.localizationKey.empty() && LocalizationManager::IsCreated();
            const std::string resolved = useTranslation ? LocalizationManager::Get().GetText(text.localizationKey, text.text) : text.text;
            if (resolved.empty() || resolved.size() > WorldTextComponent::MaxTextBytes ||
                resolved.find_first_of("\r\n") != std::string::npos || !(text.worldHeight > 0.0f)) continue;

            // 글자·글꼴·색·배경 중 하나라도 바뀌면 비트맵을 다시 만든다(실패해도 같은 입력으로는 다시 시도하지 않는다).
            const vec3 textRgb = vec3(text.color);
            const std::string signature = resolved + '\n' + text.fontFamily + '\n' + std::to_string(text.fontPixels) + '\n' +
                (text.background ? "1" : "0") + std::to_string(textRgb.r) + ',' + std::to_string(textRgb.g) + ',' +
                std::to_string(textRgb.b) + ',' + std::to_string(text.backgroundColor.r) + ',' +
                std::to_string(text.backgroundColor.g) + ',' + std::to_string(text.backgroundColor.b);
            if (signature != text.runtimeSignature)
            {
                if (text.runtimeTexture.IsValid()) m_RetiredTexts.emplace_back(m_Frame, std::move(text.runtimeTexture));
                WorldTextBitmapStyle style;
                style.plate = text.background;
                style.textColor = textRgb;
                style.plateColor = text.backgroundColor;
                style.padding = text.background ? std::max(text.fontPixels / 4, 4) : 2;
                text.runtimeTexture = s_WorldTextTextureFactory
                    ? s_WorldTextTextureFactory(*rhi, resolved, text.fontFamily, text.fontPixels, style)
                    : ResourceHandle<Texture>{};
                text.runtimeSignature = signature;
            }

            Texture* texture = text.runtimeTexture.Get();
            RHITexture* rhiTexture = texture ? texture->GetRHITexture() : nullptr;
            if (!rhiTexture || rhiTexture->GetWidth() == 0 || rhiTexture->GetHeight() == 0) continue;

            const f32 halfHeight = text.worldHeight * 0.5f;
            const f32 halfWidth = halfHeight * static_cast<f32>(rhiTexture->GetWidth()) / static_cast<f32>(rhiTexture->GetHeight());
            const mat4 quadMatrix = glm::scale(mat4(1.0f), vec3(halfWidth, halfHeight, 1.0f));

            for (const auto& target : targets)
            {
                if (!target.renderPass->IsAcceptsBlendMode(material->GetBlendMode())) continue;

                SpriteDrawCommand command;
                command.mesh = mesh;
                command.texture = texture;
                command.material = material;
                // 배경 판이 켜지면 색이 비트맵에 구워져 있으므로 흰색으로 곱한다. 꺼지면 글자 색을 곱한다.
                command.color = text.background ? vec4(1.0f) : text.color;
                command.worldMatrix = ApplyBillboard(text.billboardMode, worldTransform.worldMatrix, target.cameraBuffer) * quadMatrix;
                m_Batcher.DrawSprite(command, target.renderPass->GetID());
            }
        }
    }
}

} // namespace Engine

namespace
{
    struct RenderSpriteHooksAutoRegister
    {
        RenderSpriteHooksAutoRegister()
        {
            Engine::RenderSpriteHooks hooks{};
            hooks.TryGetSpritePickingMesh = [](const entt::registry& world, entt::entity entity, Engine::Mesh*& outMesh, Engine::mat4& outLocalMatrix) -> bool
            {
                const auto* renderer = Engine::TryGetEnabledComponent<Engine::SpriteRendererComponent>(world, entity);
                if (!renderer || !renderer->spriteHandle.Get()) return false;
                Engine::Sprite* sprite = renderer->spriteHandle.Get();
                Engine::Mesh* mesh = renderer->meshHandle.Get();
                if (!mesh)
                {
                    static Engine::ResourceHandle<Engine::Mesh> fallbackMesh = Engine::ResourceManager::Get().GetResourceHandle<Engine::Mesh>(L"QuadMesh");
                    if (!fallbackMesh.IsValid()) fallbackMesh = Engine::ResourceManager::Get().GetResourceHandle<Engine::Mesh>(L"Engine://Mesh/Quad");
                    mesh = fallbackMesh.Get();
                }
                if (!mesh) return false;
                if (renderer->drawMode == Engine::ESpriteDrawMode::Simple)
                {
                    if (!sprite->TryGetQuadMatrix(outLocalMatrix)) return false;
                    outMesh = mesh;
                    return true;
                }
                const Engine::Texture* tex = sprite->GetTexture();
                const Engine::RHITexture* rhiTex = tex ? tex->GetRHITexture() : nullptr;
                if (!rhiTex || rhiTex->GetWidth() == 0 || rhiTex->GetHeight() == 0) return false;
                const Engine::Rect region = sprite->GetRegion();
                const Engine::f32 regionW = (region.width > 0.0f) ? region.width : static_cast<Engine::f32>(rhiTex->GetWidth());
                const Engine::f32 regionH = (region.height > 0.0f) ? region.height : static_cast<Engine::f32>(rhiTex->GetHeight());
                const Engine::f32 ppu = (sprite->GetPixelPerUnit() > 0.0f) ? sprite->GetPixelPerUnit() : 100.0f;
                const Engine::vec2 baseSize = Engine::vec2(regionW, regionH) / ppu;
                if (renderer->drawMode == Engine::ESpriteDrawMode::Sliced || renderer->drawMode == Engine::ESpriteDrawMode::Tiled)
                {
                    const Engine::vec2 targetSize((renderer->size.x > 0.0f) ? renderer->size.x : baseSize.x, (renderer->size.y > 0.0f) ? renderer->size.y : baseSize.y);
                    if (targetSize.x <= 0.0f || targetSize.y <= 0.0f) return false;
                    const Engine::vec2 offset = (Engine::vec2(0.5f) - sprite->GetPivot()) * targetSize;
                    outLocalMatrix = glm::translate(Engine::mat4(1.0f), Engine::vec3(offset, 0.0f)) * glm::scale(Engine::mat4(1.0f), Engine::vec3(targetSize * 0.5f, 1.0f));
                    outMesh = mesh;
                    return true;
                }
                if (renderer->drawMode == Engine::ESpriteDrawMode::Filled)
                {
                    const Engine::f32 amount = std::clamp(renderer->fillAmount, 0.0f, 1.0f);
                    if (amount <= 0.0001f) return false;
                    Engine::vec2 filledSize = baseSize;
                    Engine::vec2 pivotOffset = (Engine::vec2(0.5f) - sprite->GetPivot()) * baseSize;
                    if (renderer->fillMethod == Engine::ESpriteFillMethod::Horizontal)
                    {
                        filledSize.x *= amount;
                        pivotOffset.x = (-sprite->GetPivot().x + amount * 0.5f) * baseSize.x;
                    }
                    else if (renderer->fillMethod == Engine::ESpriteFillMethod::Vertical)
                    {
                        filledSize.y *= amount;
                        pivotOffset.y = (-sprite->GetPivot().y + amount * 0.5f) * baseSize.y;
                    }
                    outLocalMatrix = glm::translate(Engine::mat4(1.0f), Engine::vec3(pivotOffset, 0.0f)) * glm::scale(Engine::mat4(1.0f), Engine::vec3(filledSize * 0.5f, 1.0f));
                    outMesh = mesh;
                    return true;
                }
                return false;
            };
            Engine::RenderDomainHooks::SetSpriteHooks(hooks);
        }
    };
    RenderSpriteHooksAutoRegister g_RenderSpriteHooksAutoRegister;
}
