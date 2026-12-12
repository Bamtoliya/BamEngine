#pragma once

#include "System.h"
#include "ResourceHandle.h"
#include <map>
#include <tuple>

namespace Engine
{
    class MaterialInterface;
    class Texture;
    struct UIElementLayout;
    struct UITextComponent;
    struct UITextInputComponent;
    struct UIDropdownComponent;
    class Renderer;
    class RenderPass;

    class ENGINE_API UIRenderSystem final : public ISystem
    {
    public:
        static UIRenderSystem* Create(void* arg = nullptr);
        void OnSubmit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;

        // UI 이미지가 머티리얼·스프라이트를 지정하지 않았을 때 쓰는 기본 리소스. 로드되지 않았으면 빈 핸들이다.
        static ResourceHandle<MaterialInterface> GetDefaultMaterial();
        static ResourceHandle<Texture> GetDefaultTexture();

    private:
        struct CachedText
        {
            ResourceHandle<Texture> texture;
            bool submitted = false;
        };

        void SubmitText(Renderer& renderer, RenderPass& pass, const entt::registry& world,
            const UIElementLayout& layout, const UITextComponent& text, const glm::vec2& canvasSize,
            const ResourceHandle<MaterialInterface>& material);
        void SubmitTextInput(Renderer& renderer, RenderPass& pass, const entt::registry& world,
            const UIElementLayout& layout, const UITextInputComponent& input, const glm::vec2& canvasSize,
            const ResourceHandle<MaterialInterface>& material, const ResourceHandle<Texture>& white);
        void SubmitDropdown(Renderer& renderer, RenderPass& pass, const entt::registry& world,
            const UIElementLayout& layout, const UIDropdownComponent& dropdown, const glm::vec2& canvasSize,
            const ResourceHandle<MaterialInterface>& material, const ResourceHandle<Texture>& white);
        void SubmitDropdownPopup(Renderer& renderer, RenderPass& pass, const entt::registry& world,
            const UIElementLayout& layout, const UIDropdownComponent& dropdown, const glm::vec2& canvasSize,
            const ResourceHandle<MaterialInterface>& material, const ResourceHandle<Texture>& white);
        // Glyph textures can be shared across elements with different colors and alignment.
        std::map<std::tuple<int, std::string, std::string>, CachedText> m_TextCache;
    };
}
