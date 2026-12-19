#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "AudioEvent.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
	struct ENGINE_API FootstepSurfaceEntry
	{
		std::string surfaceType{};
		std::string audioEventPath{};
		std::optional<AudioEventAsset> audioEvent{};
		std::string vfxPath{};
	};

	struct ENGINE_API FootstepTriggerResult
	{
		bool triggered = false;
		bool usedFallback = false;
		std::string resolvedSurface{};
		std::string audioEventPath{};
		std::string vfxPath{};
		ResolvedAudioEvent resolvedAudio{};
	};

	struct ENGINE_API FootstepPlaybackState
	{
		f32 lastFootstepTime = -1.0e9f;
		std::unordered_map<std::string, AudioEventPlaybackState> eventStates{};
	};

	class ENGINE_API FootstepSurfaceMap
	{
	public:
		FootstepSurfaceMap();
		~FootstepSurfaceMap() = default;

		void SetMinIntervalSeconds(f32 seconds);
		[[nodiscard]] f32 GetMinIntervalSeconds() const noexcept { return m_MinIntervalSeconds; }

		void SetDefaultSurfaceName(std::string_view surfaceName);
		[[nodiscard]] const std::string& GetDefaultSurfaceName() const noexcept { return m_DefaultSurfaceName; }

		void SetAllowedNotifyNames(std::vector<std::string> notifyNames);
		void AddAllowedNotifyName(std::string_view notifyName);
		void ClearAllowedNotifyNames();
		[[nodiscard]] const std::vector<std::string>& GetAllowedNotifyNames() const noexcept { return m_AllowedNotifyNames; }
		[[nodiscard]] bool IsFootstepNotify(std::string_view notifyName) const;

		void RegisterSurface(FootstepSurfaceEntry entry);
		void RegisterSurface(std::string_view surfaceType, std::string_view audioEventPath, std::string_view vfxPath = {});
		bool UnregisterSurface(std::string_view surfaceType);
		void ClearSurfaces();
		[[nodiscard]] size_t GetSurfaceCount() const noexcept { return m_Surfaces.size(); }

		[[nodiscard]] const FootstepSurfaceEntry* FindSurface(std::string_view surfaceType, bool* outUsedFallback = nullptr) const;

		[[nodiscard]] FootstepTriggerResult TryTriggerFootstep(
			std::string_view notifyName, std::string_view surfaceType, f32 currentTimeSeconds,
			FootstepPlaybackState& state, uint64 seed = 0) const;

		[[nodiscard]] bool SaveToFile(const std::filesystem::path& path) const;
		[[nodiscard]] bool LoadFromFile(const std::filesystem::path& path);

	private:
		f32 m_MinIntervalSeconds = 0.15f;
		std::string m_DefaultSurfaceName = "Default";
		std::vector<std::string> m_AllowedNotifyNames{};
		std::unordered_map<std::string, FootstepSurfaceEntry> m_Surfaces{};
	};
}
