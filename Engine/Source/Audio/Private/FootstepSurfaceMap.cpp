#include "FootstepSurfaceMap.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <utility>

namespace Engine
{
	FootstepSurfaceMap::FootstepSurfaceMap()
		: m_AllowedNotifyNames{ "Footstep", "Footstep_L", "Footstep_R" }
	{
	}

	void FootstepSurfaceMap::SetMinIntervalSeconds(f32 seconds)
	{
		m_MinIntervalSeconds = std::max(0.0f, seconds);
	}

	void FootstepSurfaceMap::SetDefaultSurfaceName(std::string_view surfaceName)
	{
		if (!surfaceName.empty())
		{
			m_DefaultSurfaceName = std::string(surfaceName);
		}
	}

	void FootstepSurfaceMap::SetAllowedNotifyNames(std::vector<std::string> notifyNames)
	{
		m_AllowedNotifyNames = std::move(notifyNames);
	}

	void FootstepSurfaceMap::AddAllowedNotifyName(std::string_view notifyName)
	{
		if (notifyName.empty()) return;
		if (!IsFootstepNotify(notifyName))
		{
			m_AllowedNotifyNames.emplace_back(notifyName);
		}
	}

	void FootstepSurfaceMap::ClearAllowedNotifyNames()
	{
		m_AllowedNotifyNames.clear();
	}

	bool FootstepSurfaceMap::IsFootstepNotify(std::string_view notifyName) const
	{
		if (notifyName.empty()) return false;
		for (const auto& allowed : m_AllowedNotifyNames)
		{
			if (allowed == notifyName) return true;
		}
		return false;
	}

	void FootstepSurfaceMap::RegisterSurface(FootstepSurfaceEntry entry)
	{
		if (entry.surfaceType.empty()) return;
		std::string key = entry.surfaceType;
		m_Surfaces.insert_or_assign(std::move(key), std::move(entry));
	}

	void FootstepSurfaceMap::RegisterSurface(std::string_view surfaceType, std::string_view audioEventPath, std::string_view vfxPath)
	{
		if (surfaceType.empty()) return;

		FootstepSurfaceEntry entry{};
		entry.surfaceType = std::string(surfaceType);
		entry.audioEventPath = std::string(audioEventPath);
		entry.vfxPath = std::string(vfxPath);
		RegisterSurface(std::move(entry));
	}

	bool FootstepSurfaceMap::UnregisterSurface(std::string_view surfaceType)
	{
		return m_Surfaces.erase(std::string(surfaceType)) > 0;
	}

	void FootstepSurfaceMap::ClearSurfaces()
	{
		m_Surfaces.clear();
	}

	const FootstepSurfaceEntry* FootstepSurfaceMap::FindSurface(std::string_view surfaceType, bool* outUsedFallback) const
	{
		if (outUsedFallback) *outUsedFallback = false;

		if (!surfaceType.empty())
		{
			const auto it = m_Surfaces.find(std::string(surfaceType));
			if (it != m_Surfaces.end())
			{
				return &it->second;
			}
		}

		const auto fallbackIt = m_Surfaces.find(m_DefaultSurfaceName);
		if (fallbackIt != m_Surfaces.end())
		{
			if (outUsedFallback) *outUsedFallback = true;
			return &fallbackIt->second;
		}

		return nullptr;
	}

	FootstepTriggerResult FootstepSurfaceMap::TryTriggerFootstep(
		std::string_view notifyName, std::string_view surfaceType, f32 currentTimeSeconds,
		FootstepPlaybackState& state, uint64 seed) const
	{
		FootstepTriggerResult result{};

		if (!IsFootstepNotify(notifyName))
		{
			return result;
		}

		if (m_MinIntervalSeconds > 0.0f && (currentTimeSeconds - state.lastFootstepTime) < m_MinIntervalSeconds)
		{
			return result;
		}

		bool usedFallback = false;
		const FootstepSurfaceEntry* entry = FindSurface(surfaceType, &usedFallback);
		if (!entry)
		{
			return result;
		}

		if (entry->audioEvent.has_value())
		{
			auto& eventState = state.eventStates[entry->surfaceType];
			const ResolvedAudioEvent resolved = entry->audioEvent->ResolveVariation(eventState, currentTimeSeconds, seed);
			if (!resolved.valid)
			{
				return result;
			}
			result.resolvedAudio = resolved;
		}
		else if (entry->audioEventPath.empty())
		{
			return result;
		}

		state.lastFootstepTime = currentTimeSeconds;
		result.triggered = true;
		result.usedFallback = usedFallback;
		result.resolvedSurface = entry->surfaceType;
		result.audioEventPath = entry->audioEventPath;
		result.vfxPath = entry->vfxPath;
		return result;
	}

	bool FootstepSurfaceMap::SaveToFile(const std::filesystem::path& path) const
	{
		archive::JsonArchive writer;
		if (!writer.Write("MinIntervalSeconds", m_MinIntervalSeconds)) return false;
		if (!writer.Write("DefaultSurfaceName", m_DefaultSurfaceName)) return false;
		if (!writer.WriteArray("AllowedNotifyNames", m_AllowedNotifyNames)) return false;

		std::vector<FootstepSurfaceEntry> ordered;
		ordered.reserve(m_Surfaces.size());
		for (const auto& [key, entry] : m_Surfaces)
		{
			ordered.push_back(entry);
		}
		std::sort(ordered.begin(), ordered.end(), [](const FootstepSurfaceEntry& a, const FootstepSurfaceEntry& b) {
			return a.surfaceType < b.surfaceType;
		});

		const auto res = writer.WriteObjectArray("Surfaces", ordered, [](archive::IArchive& elemAr, const FootstepSurfaceEntry& entry) {
			if (const auto r = elemAr.Write("SurfaceType", entry.surfaceType); !r) return r;
			if (const auto r = elemAr.Write("AudioEventPath", entry.audioEventPath); !r) return r;
			if (const auto r = elemAr.Write("VfxPath", entry.vfxPath); !r) return r;
			return archive::ArchiveResult{};
		});
		if (!res) return false;

		return static_cast<bool>(writer.SaveToFile(path));
	}

	bool FootstepSurfaceMap::LoadFromFile(const std::filesystem::path& path)
	{
		archive::JsonArchive reader;
		if (!reader.LoadFromFile(path)) return false;

		f32 minInterval = m_MinIntervalSeconds;
		std::string defaultSurface = m_DefaultSurfaceName;
		std::vector<std::string> allowedNotifies = m_AllowedNotifyNames;
		std::vector<FootstepSurfaceEntry> loadedEntries;

		(void)reader.Read("MinIntervalSeconds", minInterval);
		(void)reader.Read("DefaultSurfaceName", defaultSurface);
		(void)reader.ReadArray("AllowedNotifyNames", allowedNotifies);

		const auto res = reader.ReadObjectArray("Surfaces", loadedEntries, [](archive::IArchive& elemAr, FootstepSurfaceEntry& entry) {
			if (const auto r = elemAr.Read("SurfaceType", entry.surfaceType); !r) return r;
			(void)elemAr.Read("AudioEventPath", entry.audioEventPath);
			(void)elemAr.Read("VfxPath", entry.vfxPath);
			return archive::ArchiveResult{};
		});
		if (!res) return false;

		m_MinIntervalSeconds = std::max(0.0f, minInterval);
		if (!defaultSurface.empty()) m_DefaultSurfaceName = std::move(defaultSurface);
		m_AllowedNotifyNames = std::move(allowedNotifies);
		m_Surfaces.clear();
		for (auto& entry : loadedEntries)
		{
			RegisterSurface(std::move(entry));
		}

		return true;
	}
}
