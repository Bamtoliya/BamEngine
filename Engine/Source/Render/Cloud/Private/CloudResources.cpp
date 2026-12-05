#include "CloudResources.h"
#include "CloudTextureGenerator.h"
#include "Material.h"
#include "PlatformPath.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Texture.h"

namespace
{
    using CloudTextureFactory = Engine::Texture* (*)(Engine::RHI* rhi, const std::wstring& key);

    Engine::ResourceHandle<Engine::Texture> GetOrCreateCloudTexture(const std::wstring& key, CloudTextureFactory create,
        std::filesystem::path& failedPath)
    {
        auto& resources = Engine::ResourceManager::Get();
        auto handle = resources.GetResourceHandle<Engine::Texture>(key);
        if (handle.IsValid())
        {
            failedPath.clear();
            return handle;
        }

        // 성공한 핸들은 프로젝트 전환에서 해제될 수 있다. 같은 경로의 실제 실패만 반복하지 않는다.
        const auto path = Engine::PlatformPath::ResolveUri(key);
        if (!failedPath.empty() && path == failedPath) return {};
        std::error_code error;
        if (std::filesystem::is_regular_file(path, error))
        {
            handle = Engine::ResourceHandle<Engine::Texture>(resources.LoadFile(key));
            if (handle.IsValid())
            {
                failedPath.clear();
                return handle;
            }
        }

        auto* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
        auto* texture = rhi ? create(rhi, key) : nullptr;
        if (!texture)
        {
            failedPath = path;
            ENGINE_LOG_ERROR("Cloud texture could not be created: {} ({})", Engine::Unicode::WideToUtf8(key),
                Engine::Unicode::WideToUtf8(path.wstring()));
            return {};
        }

        // 다음 실행에서 다시 만들지 않도록 저장한다.
        handle = resources.AddResource<Engine::Texture>(key, texture);

        if (handle.IsValid())
        {
            failedPath.clear();
            resources.SaveToBinaryFile(handle.Get(), key);
        }
        else
        {
            failedPath = path;
            ENGINE_LOG_ERROR("Cloud texture could not be registered: {} ({})", Engine::Unicode::WideToUtf8(key),
                Engine::Unicode::WideToUtf8(path.wstring()));
        }

        return handle;
    }
}

bool Engine::CloudResources::Prepare()
{
    if (!ResourceManager::IsCreated()) return false;

    static std::filesystem::path s_BaseShapeFailedPath;
    static std::filesystem::path s_WeatherMapFailedPath;
    const auto baseShape = GetOrCreateCloudTexture(BaseShapeKey,
        [](RHI* rhi, const std::wstring& key) { return CloudTextureGenerator::CreateBaseShapeTexture(rhi, key); }, s_BaseShapeFailedPath);
    const auto weatherMap = GetOrCreateCloudTexture(WeatherMapKey,
        [](RHI* rhi, const std::wstring& key) { return CloudTextureGenerator::CreateWeatherMapTexture(rhi, key); }, s_WeatherMapFailedPath);
    if (!baseShape.IsValid() || !weatherMap.IsValid()) return false;

    auto& resources = ResourceManager::Get();
    auto skyMaterial = resources.GetResourceHandle<Material>(SkyMaterialKey);
    if (!skyMaterial.IsValid())
        skyMaterial = ResourceHandle<Material>(resources.FindHandleByFilePath(SkyMaterialKey));
    auto* material = skyMaterial.Get();
    if (!material) return false;

    // 재질을 다시 불러오면 연결이 지워지므로 호출할 때마다 확인한다.
    if (material->GetTextureHandleBySlot(0).Get() != baseShape.Get())
        material->SetTextureBinding("CloudBaseShape3D", 0, baseShape);
    if (material->GetTextureHandleBySlot(1).Get() != weatherMap.Get())
        material->SetTextureBinding("CloudWeatherMap2D", 1, weatherMap);
    return true;
}
