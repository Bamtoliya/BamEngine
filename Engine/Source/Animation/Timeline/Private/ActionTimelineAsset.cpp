#include "ActionTimelineAsset.h"
#include "AssetIdResolver.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <system_error>
#include <string_view>

BEGIN(Engine)

namespace
{
	std::string NormalizeModelPath(const std::string& path)
	{
		if (path.empty()) return {};
		if (PlatformPath::IsVirtualUri(path)) return path;

		const auto inputPath = Utf8ToPath(path);
		const auto physicalPath = PlatformPath::ResolveUri(inputPath);
		std::error_code error;
		const bool exists = std::filesystem::exists(physicalPath, error) && !error;
		const auto virtualUri = PlatformPath::ToVirtualUri(exists ? physicalPath : inputPath);
		return PlatformPath::IsVirtualUri(virtualUri) ? Engine::Unicode::WideToUtf8(virtualUri) : path;
	}
}

EResult ActionTimelineAsset::Initialize(void* arg)
{
	if (IsFailure(Resource::Initialize(arg))) return EResult::Fail;
	if (arg)
	{
		CAST_DESC;
		if (!desc->Path.empty())
		{
			if (!LoadFromFile(Engine::Unicode::WideToUtf8(desc->Path)))
			{
				return EResult::Fail;
			}
		}
		else
		{
			m_ModelPath = NormalizeModelPath(desc->ModelPath);
			m_ClipName = desc->ClipName;
			m_Duration = desc->Duration;
			m_EndPolicy = desc->EndPolicy;
			m_NotifyTracks = desc->NotifyTracks;
			for (auto& track : m_NotifyTracks) track.Kind = ResolveTrackKind(track);
			m_CameraTracks = desc->CameraTracks;
			m_CameraCutTracks = desc->CameraCutTracks;
			m_CameraSplineTracks = desc->CameraSplineTracks;
			m_ClipTimingWarp = desc->ClipTimingWarp;
			m_CurveTracks = desc->CurveTracks;
		}
	}
	return EResult::Success;
}

void ActionTimelineAsset::Free()
{
	m_NotifyTracks.clear();
	m_CameraTracks.clear();
	m_CameraCutTracks.clear();
	m_CameraSplineTracks.clear();
	m_ClipTimingWarp = {};
	m_CurveTracks.clear();
	m_AssetPathReferences.clear();
}

#if BAM_EDITOR
void ActionTimelineAsset::PrepareNotifyPathRelocation(std::vector<TimelineNotifyTrack>& tracks,
	const vector<FilePathChange>& changes, vector<Utf8FilePathUpdate>& updates)
{
	for (auto& track : tracks)
		for (auto& notify : track.Notifies)
		{
			PlatformPath::PrepareUtf8FilePathUpdate(notify.SoundPath, changes, updates, true);
			PlatformPath::PrepareUtf8FilePathUpdate(notify.VFXPath, changes, updates, true);
			PlatformPath::PrepareUtf8FilePathUpdate(notify.ParticleEffectPath, changes, updates, true);
			PlatformPath::PrepareUtf8FilePathUpdate(notify.MeshParticleEffectPath, changes, updates, true);
		}
}

bool ActionTimelineAsset::PrepareFilePathRelocation(const vector<FilePathChange>& changes,
	vector<Utf8FilePathUpdate>& updates)
{
	const auto previousSize = updates.size();
	PlatformPath::PrepareUtf8FilePathUpdate(m_ModelPath, changes, updates, true);
	PrepareNotifyPathRelocation(m_NotifyTracks, changes, updates);
	return updates.size() == previousSize || GetPath().empty() || IsProjectJsonDocument(GetPath());
}

bool ActionTimelineAsset::IsProjectJsonDocument(const std::filesystem::path& pathOrUri)
{
	const auto path = PlatformPath::ResolveUri(pathOrUri);
	const auto extension = ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
	return PlatformPath::IsProjectUri(PlatformPath::ToVirtualUri(path)) &&
		(extension == ".json" || extension == ".actiontimeline");
}
#else
bool ActionTimelineAsset::PrepareFilePathRelocation(const vector<FilePathChange>&, vector<Utf8FilePathUpdate>&)
{
	return true;
}
#endif

ActionTimelineAsset* ActionTimelineAsset::Create(void* arg)
{
	auto* asset = new ActionTimelineAsset();
	if (IsFailure(asset->Initialize(arg)))
	{
		delete asset;
		return nullptr;
	}
	return asset;
}

ETimelineNotifyTrackKind ActionTimelineAsset::ResolveTrackKind(const TimelineNotifyTrack& track)
{
	if (track.Kind != ETimelineNotifyTrackKind::Unspecified) return track.Kind;
	const auto& name = track.TrackName;
	if (name.find("Audio") != std::string::npos || name.find("Sound") != std::string::npos) return ETimelineNotifyTrackKind::Audio;
	if (name.find("Event") != std::string::npos) return ETimelineNotifyTrackKind::Event;
	return ETimelineNotifyTrackKind::Effect;
}

float ActionTimelineAsset::ComputeLastTrackEnd(const std::vector<TimelineNotifyTrack>& notifyTracks, const std::vector<TimelineCameraTrack>& cameraTracks,
	const std::vector<TimelineCameraCutSection>& cutTracks, const std::vector<TimelineCameraSplineSection>& splineTracks)
{
	float lastEnd = 0.0f;
	const auto extend = [&lastEnd](float end) { if (std::isfinite(end) && end > lastEnd) lastEnd = end; };
	for (const auto& track : notifyTracks)
		for (const auto& notify : track.Notifies)
			extend(notify.TriggerTime + std::max(0.0f, notify.Duration));
	for (const auto& shot : cameraTracks) extend(shot.StartTime + std::max(0.0f, shot.Duration));
	for (const auto& section : cutTracks) extend(std::max(section.StartTime, section.EndTime));
	for (const auto& section : splineTracks) extend(std::max(section.StartTime, section.EndTime));
	return lastEnd;
}

float ActionTimelineAsset::ComputeLastTrackEnd(const std::vector<TimelineNotifyTrack>& notifyTracks, const std::vector<TimelineCameraTrack>& cameraTracks,
	const std::vector<TimelineCameraCutSection>& cutTracks, const std::vector<TimelineCameraSplineSection>& splineTracks,
	const TimelineClipTimingWarp& warp, const std::vector<TimelineFloatCurveTrack>& curveTracks)
{
	float lastEnd = ComputeLastTrackEnd(notifyTracks, cameraTracks, cutTracks, splineTracks);
	const auto extend = [&lastEnd](float end) { if (std::isfinite(end) && end > lastEnd) lastEnd = end; };
	if (warp.Mode == ETimelineWarpMode::Sections)
	{
		for (const auto& pin : warp.Pins) extend(pin.TimelineTime);
	}
	for (const auto& curveTrack : curveTracks)
	{
		if (!curveTrack.Curve.keys.empty()) extend(curveTrack.Curve.keys.back().time);
	}
	return lastEnd;
}

float ActionTimelineAsset::ResolveEffectiveClipDuration(float clipLength, const TimelineClipTimingWarp& warp)
{
	const float raw = (std::isfinite(clipLength) && clipLength > 0.0f) ? clipLength : 0.0f;
	if (warp.Mode == ETimelineWarpMode::Sections && !warp.Pins.empty())
	{
		const TimelineTimingPin* lastPin = nullptr;
		for (const auto& pin : warp.Pins)
		{
			if (!std::isfinite(pin.TimelineTime)) continue;
			if (!lastPin || pin.TimelineTime >= lastPin->TimelineTime) lastPin = &pin;
		}
		if (lastPin && lastPin->TimelineTime > 0.0f)
		{
			if (raw > 0.0f && std::isfinite(lastPin->ClipTime) && lastPin->ClipTime >= raw - 1e-4f)
				return lastPin->TimelineTime;
			return std::max(raw, lastPin->TimelineTime);
		}
	}
	return raw;
}

float ActionTimelineAsset::ResolvePlaybackDuration(ETimelineEndPolicy policy, float fixedDuration, float clipLength, float lastTrackEnd)
{
	const auto positive = [](float value) { return std::isfinite(value) && value > 0.0f ? value : 0.0f; };
	float duration = positive(fixedDuration);
	if (policy == ETimelineEndPolicy::ClipLength && positive(clipLength) > 0.0f)
		duration = positive(clipLength);
	else if (policy == ETimelineEndPolicy::LastTrackEnd)
		duration = std::max(positive(clipLength), positive(lastTrackEnd));
	return std::max(MinPlaybackDuration, duration);
}

float ActionTimelineAsset::ResolvePlaybackDuration(float clipLength) const
{
	const float effectiveClip = ResolveEffectiveClipDuration(clipLength, m_ClipTimingWarp);
	const float lastTrackEnd = m_EndPolicy == ETimelineEndPolicy::LastTrackEnd
		? ComputeLastTrackEnd(m_NotifyTracks, m_CameraTracks, m_CameraCutTracks, m_CameraSplineTracks, m_ClipTimingWarp, m_CurveTracks) : 0.0f;
	return ResolvePlaybackDuration(m_EndPolicy, m_Duration, effectiveClip, lastTrackEnd);
}

void ActionTimelineAsset::SetModelPath(const std::string& path)
{
	m_ModelPath = NormalizeModelPath(path);
}

bool ActionTimelineAsset::SaveToFile(const std::string& filePath) const
{
	const auto path = Utf8ToPath(filePath);
	const auto fullPath = PlatformPath::IsVirtualUri(filePath)
		? PlatformPath::ResolveUri(path) : PlatformPath::ResolveProjectRelative(path);
	if (fullPath.has_parent_path())
	{
		std::filesystem::create_directories(fullPath.parent_path());
	}

	archive::JsonArchive ar;
	// Resource 베이스 클래스의 리플렉션 직렬화 자동 수행
	const auto writeRes = WriteArchive(ar);
	if (!writeRes) return false;

	const auto saveRes = ar.SaveToFile(fullPath);
	return static_cast<bool>(saveRes);
}

bool ActionTimelineAsset::LoadFromFile(const std::string& filePath)
{
	const auto path = Utf8ToPath(filePath);
	std::filesystem::path fullPath = PlatformPath::ResolveUri(path);
	if (!std::filesystem::exists(fullPath))
		fullPath = PlatformPath::ResolveProjectRelative(path);
	archive::JsonArchive ar;
	const auto loadRes = ar.LoadFromFile(fullPath);
	if (!loadRes) return false;

	// Resource 베이스 클래스의 리플렉션 역직렬화 자동 수행. 트랙 종류 판정은 OnPostLoad에서 수행된다.
	const auto readRes = ReadArchive(ar);
	if (readRes) m_ModelPath = NormalizeModelPath(m_ModelPath);
	return static_cast<bool>(readRes);
}

archive::ArchiveResult ActionTimelineAsset::WriteArchive(archive::IArchive& ar) const
{
	auto result = Resource::WriteArchive(ar);
	if (!result) return result;

	std::vector<AssetPathReference> references;
	auto* resolver = GetAssetIdResolver();
	const auto appendReference = [&](const std::string& fieldPath, const std::string& assetPath) -> archive::ArchiveResult
	{
		if (assetPath.empty()) return {};

		const auto cached = std::find_if(m_AssetPathReferences.begin(), m_AssetPathReferences.end(),
			[&fieldPath](const AssetPathReference& reference) { return reference.FieldPath == fieldPath; });
		AssetId id;
		bool foundId = false;
		if (resolver)
		{
			std::wstring widePath;
			if (!Unicode::TryUtf8ToWide(assetPath, widePath))
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			foundId = resolver->FindId(widePath, id) && id.IsValid();
		}
		if (foundId)
		{
			references.push_back({ fieldPath, assetPath, id });
		}
		else if (cached != m_AssetPathReferences.end() && cached->AssetPath == assetPath)
		{
			references.push_back(*cached);
		}
		else if (cached != m_AssetPathReferences.end())
		{
			if (!resolver)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };

			std::wstring currentUri;
			const auto lookup = resolver->FindPath(cached->Id, currentUri);
			if (lookup == AssetIdLookup::NotReady)
			{
				references.push_back(*cached);
				return {};
			}
			if (lookup != AssetIdLookup::Found)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };

			std::string resolvedPath;
			if (!Unicode::TryWideToUtf8(currentUri, resolvedPath) || resolvedPath != assetPath)
				return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
			references.push_back({ fieldPath, assetPath, cached->Id });
		}
		return {};
	};

	result = appendReference("m_ModelPath", m_ModelPath);
	if (!result) return result;
	for (size_t trackIndex = 0; trackIndex < m_NotifyTracks.size(); ++trackIndex)
	{
		const auto& track = m_NotifyTracks[trackIndex];
		for (size_t notifyIndex = 0; notifyIndex < track.Notifies.size(); ++notifyIndex)
		{
			const auto prefix = "m_NotifyTracks[" + std::to_string(trackIndex) + "].Notifies[" +
				std::to_string(notifyIndex) + "].";
			const auto& notify = track.Notifies[notifyIndex];
			result = appendReference(prefix + "SoundPath", notify.SoundPath);
			if (!result) return result;
			result = appendReference(prefix + "VFXPath", notify.VFXPath);
			if (!result) return result;
			result = appendReference(prefix + "ParticleEffectPath", notify.ParticleEffectPath);
			if (!result) return result;
			result = appendReference(prefix + "MeshParticleEffectPath", notify.MeshParticleEffectPath);
			if (!result) return result;
		}
	}

	if (references.empty()) return {};
	return ar.WriteObjectArray("AssetPathReferences", references,
		[](archive::IArchive& object, const AssetPathReference& reference)
		{
			auto field = object.Write("FieldPath", reference.FieldPath);
			if (!field) return field;
			field = object.Write("AssetPath", reference.AssetPath);
			if (!field) return field;
			return object.Write("AssetId", reference.Id.ToString());
		});
}

archive::ArchiveResult ActionTimelineAsset::ReadArchive(const archive::IArchive& ar)
{
	ActionTimelineAsset candidate(*this);
	auto result = candidate.Resource::ReadArchive(ar);
	if (!result) return result;

	candidate.m_AssetPathReferences.clear();
	bool hasReferences = false;
	result = ar.HasField("AssetPathReferences", hasReferences);
	if (!result) return result;
	if (hasReferences)
	{
		result = ar.ReadObjectArray("AssetPathReferences", candidate.m_AssetPathReferences,
			[](const archive::IArchive& object, AssetPathReference& reference) -> archive::ArchiveResult
			{
				auto field = object.Read("FieldPath", reference.FieldPath);
				if (!field) return field;
				field = object.Read("AssetPath", reference.AssetPath);
				if (!field) return field;
				std::string assetId;
				field = object.Read("AssetId", assetId);
				if (!field) return field;
				if (!AssetId::TryParse(assetId, reference.Id))
					return { archive::ArchiveErrorCode::InvalidValue, "AssetId" };
				return {};
			});
		if (!result) return result;
	}

	const auto getPathField = [&candidate](const std::string& fieldPath) -> std::string*
	{
		if (fieldPath == "m_ModelPath") return &candidate.m_ModelPath;

		constexpr std::string_view trackPrefix = "m_NotifyTracks[";
		if (!fieldPath.starts_with(trackPrefix)) return nullptr;
		std::string_view remaining(fieldPath);
		remaining.remove_prefix(trackPrefix.size());

		const auto parseIndex = [](std::string_view& text, size_t& index) -> bool
		{
			const auto closing = text.find(']');
			if (closing == std::string_view::npos || closing == 0) return false;
			const auto number = text.substr(0, closing);
			const auto parsed = std::from_chars(number.data(), number.data() + number.size(), index);
			if (parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size() ||
				std::to_string(index) != number)
				return false;
			text.remove_prefix(closing + 1);
			return true;
		};

		size_t trackIndex = 0;
		if (!parseIndex(remaining, trackIndex) || !remaining.starts_with(".Notifies[")) return nullptr;
		remaining.remove_prefix(std::string_view(".Notifies[").size());
		size_t notifyIndex = 0;
		if (!parseIndex(remaining, notifyIndex) || !remaining.starts_with('.')) return nullptr;
		remaining.remove_prefix(1);
		if (trackIndex >= candidate.m_NotifyTracks.size() ||
			notifyIndex >= candidate.m_NotifyTracks[trackIndex].Notifies.size())
			return nullptr;

		auto& notify = candidate.m_NotifyTracks[trackIndex].Notifies[notifyIndex];
		if (remaining == "SoundPath") return &notify.SoundPath;
		if (remaining == "VFXPath") return &notify.VFXPath;
		if (remaining == "ParticleEffectPath") return &notify.ParticleEffectPath;
		if (remaining == "MeshParticleEffectPath") return &notify.MeshParticleEffectPath;
		return nullptr;
	};

	std::vector<std::string> seenFields;
	auto* resolver = GetAssetIdResolver();
	for (auto& reference : candidate.m_AssetPathReferences)
	{
		auto* path = getPathField(reference.FieldPath);
		if (!path || path->empty() || reference.AssetPath.empty() || !reference.Id.IsValid() ||
			std::find(seenFields.begin(), seenFields.end(), reference.FieldPath) != seenFields.end())
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences" };
		seenFields.push_back(reference.FieldPath);
		if (!resolver)
		{
			reference.AssetPath = *path;
			continue;
		}

		std::wstring widePath;
		if (!Unicode::TryUtf8ToWide(*path, widePath))
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
		AssetId currentId;
		const bool currentPathHasId = resolver->FindId(widePath, currentId);
		if (currentPathHasId && currentId == reference.Id)
		{
			reference.AssetPath = *path;
			continue;
		}

		std::wstring currentUri;
		const auto lookup = resolver->FindPath(reference.Id, currentUri);
		if (lookup == AssetIdLookup::NotReady) continue;
		if (*path != reference.AssetPath || lookup != AssetIdLookup::Found)
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetId" };

		std::string resolvedPath;
		if (!Unicode::TryWideToUtf8(currentUri, resolvedPath) || resolvedPath.empty())
			return { archive::ArchiveErrorCode::InvalidValue, "AssetPathReferences.AssetPath" };
		*path = std::move(resolvedPath);
		reference.AssetPath = *path;
	}

	using std::swap;
	swap(m_Version, candidate.m_Version);
	swap(m_ResourceType, candidate.m_ResourceType);
	if (!IsManagerOwned())
	{
		swap(m_Key, candidate.m_Key);
		swap(m_Path, candidate.m_Path);
	}
	swap(m_ModelPath, candidate.m_ModelPath);
	swap(m_ClipName, candidate.m_ClipName);
	swap(m_Duration, candidate.m_Duration);
	swap(m_BlendOutTime, candidate.m_BlendOutTime);
	swap(m_EndPolicy, candidate.m_EndPolicy);
	swap(m_NotifyTracks, candidate.m_NotifyTracks);
	swap(m_CameraTracks, candidate.m_CameraTracks);
	swap(m_CameraCutTracks, candidate.m_CameraCutTracks);
	swap(m_CameraSplineTracks, candidate.m_CameraSplineTracks);
	swap(m_ClipTimingWarp, candidate.m_ClipTimingWarp);
	swap(m_CurveTracks, candidate.m_CurveTracks);
	swap(m_AssetPathReferences, candidate.m_AssetPathReferences);
	if (candidate.HasBundleReferences())
		MarkBundleReferences();
	return {};
}

EResult ActionTimelineAsset::OnPostLoad()
{
	// 이전 파일의 트랙 종류를 한 번 판정한다. 이후 저장하면 판정값이 기록되어 이름을 바꿔도 종류가 유지된다.
	for (auto& track : m_NotifyTracks) track.Kind = ResolveTrackKind(track);
	std::stable_sort(m_ClipTimingWarp.Pins.begin(), m_ClipTimingWarp.Pins.end(), [](const TimelineTimingPin& a, const TimelineTimingPin& b) { return a.TimelineTime < b.TimelineTime; });
	m_ClipTimingWarp.CustomCurve.SortKeys();
	for (auto& curveTrack : m_CurveTracks) curveTrack.Curve.SortKeys();
	m_ModelPath = NormalizeModelPath(m_ModelPath);
	return EResult::Success;
}

END