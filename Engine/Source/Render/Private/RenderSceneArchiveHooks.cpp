#include "SceneDomainHooks.h"
#include "ComponentEnable.h"
#include "IBLManager.h"
#include "Logger.h"
#include "SkyAtmosphereComponent.h"
#include "VolumetricCloudComponent.h"
#include <algorithm>
#include <ranges>

BEGIN(Engine)

namespace
{
	bool HasActiveVolumetricCloud(const entt::registry& world)
	{
		for (const auto entity : world.view<const VolumetricCloudComponent>())
		{
			if (IsComponentEnabled<VolumetricCloudComponent>(world, entity))
				return true;
		}
		return false;
	}

	void MigrateLegacySkyCloudsImpl(
		entt::registry& world,
		const std::vector<LegacySkyCloudRecord>& clouds,
		const entt::registry* targetWorld)
	{
		if (clouds.empty() || HasActiveVolumetricCloud(world) || (targetWorld && HasActiveVolumetricCloud(*targetWorld)))
			return;

		for (const auto entity : world.view<SkyAtmosphereComponent>())
		{
			if (!IsComponentEnabled<SkyAtmosphereComponent>(world, entity))
				continue;

			const auto found = std::ranges::find(clouds, entity, &LegacySkyCloudRecord::Entity);
			if (found == clouds.end())
				return;

			auto& cloud = world.get_or_emplace<VolumetricCloudComponent>(entity);
			cloud.IsEnabled = true;
			cloud.CloudCoverage = found->Coverage;
			cloud.CloudDensity = found->Density;
			cloud.LayerBottomAltitude = found->Altitude;
			cloud.WindSpeed = found->Speed * 100.0f;
			detail::SetComponentEnabled<VolumetricCloudComponent>(world, entity, true);
			ENGINE_LOG_INFO("Moved Sky Atmosphere cloud settings to a Volumetric Cloud component. Save the document to keep the change.");
			return;
		}
	}

	void RegisterRenderSceneArchiveHooks()
	{
		SceneRenderArchiveHooks hooks{};
		hooks.IsSkyAtmosphereType = [](const std::type_index& type) -> bool
		{
			return type == std::type_index(typeid(SkyAtmosphereComponent));
		};
		hooks.MigrateLegacySkyClouds = &MigrateLegacySkyCloudsImpl;
		hooks.HasDefaultBRDFLUT = []() -> bool
		{
			return IBLManager::Get().GetDefaultBRDFLUT() != nullptr;
		};
		SceneDomainHooks::SetRenderArchiveHooks(hooks);
	}

	struct RenderSceneArchiveHooksAutoRegister
	{
		RenderSceneArchiveHooksAutoRegister() { RegisterRenderSceneArchiveHooks(); }
	};
	RenderSceneArchiveHooksAutoRegister g_RenderSceneArchiveHooksAutoRegister;
}

END
