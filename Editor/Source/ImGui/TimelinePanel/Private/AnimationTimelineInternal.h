#pragma once
#include "AnimationTimelinePanel.h"
#include "ComponentEnable.h"
#include "EditorUI.h"
#include "CurveCanvasWidget.h"
#include "AssetPathRelocation.h"
#include "TimelineView.h"
#include "LocalizationManager.h"
#include "IconsFontAwesome7.h"
#include "ResourceManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "CameraBuffer.h"
#include "TimeManager.h"
#include "InputManager.h"
#include "ImGuiManager.h"
#include "Scene.h"
#include "ModelInstance.h"
#include "Functions.h"
#include "AnimationEvaluator.h"
#include "SelectionManager.h"
#include "Entity.h"
#include "FileDialogs.h"
#include "PlatformPath.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "FlagComponent.h"
#include "LightComponent.h"
#include "AnimatorComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "TransformSystem.h"
#include "LightSystem.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <system_error>
#include "AudioClip.h"
#include "AudioManager.h"
#include "ActionTimelineComponent.h"
#include "ActionTimelinePlayback.h"
#include "ActionTimelineSystem.h"
#include "AnimatorPoseUpdate.h"
#include "NameComponent.h"
#include "ShortcutManager.h"
#include "CompositeVFXComponent.h"
#include "CompositeVFXSystem.h"
#include "CompositeEffect.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "ParticleSystem.h"
#include "Skeleton.h"
#include "BoneNamePicker.h"
#include "MaterialInterface.h"
#include "ContentBrowserDragPayload.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionRegistry.h"
#include "ReflectionEditState.h"
#include "AssetPathPicker.h"
#include "NotificationManager.h"


namespace Editor::AnimationTimelineDetail
{
	inline bool IsNotifyAudioFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".wav") || name.ends_with(".mp3") || name.ends_with(".ogg");
	}

	inline bool IsNotifyVFXFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bamvfx") || name.ends_with(".bamvfx.json");
	}

	inline bool IsNotifyParticleEffectFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bameffect") || name.ends_with(".bameffect.json");
	}

	inline std::string NormalizeModelAssetPath(const std::string& path)
	{
		if (path.empty()) return {};
		if (Engine::PlatformPath::IsVirtualUri(path)) return path;

		const auto inputPath = Engine::Utf8ToPath(path);
		const auto physicalPath = Engine::PlatformPath::ResolveUri(inputPath);
		std::error_code error;
		const bool exists = std::filesystem::exists(physicalPath, error) && !error;
		const auto virtualUri = Engine::PlatformPath::ToVirtualUri(exists ? physicalPath : inputPath);
		return Engine::PlatformPath::IsVirtualUri(virtualUri) ? Engine::Unicode::WideToUtf8(virtualUri) : path;
	}

	inline const Editor::AssetPathPickerDesc NotifySoundPicker{ { ICON_FA_MUSIC, ImVec4(0.45f, 0.80f, 0.95f, 1.0f), "AUDIO" }, IsNotifyAudioFile };
	inline const Editor::AssetPathPickerDesc NotifyVFXPicker{ { ICON_FA_WAND_MAGIC_SPARKLES, ImVec4(0.95f, 0.55f, 0.25f, 1.0f), "VFX" }, IsNotifyVFXFile };
	inline const Editor::AssetPathPickerDesc NotifyParticleEffectPicker{ { ICON_FA_WAND_MAGIC_SPARKLES, ImVec4(0.55f, 0.85f, 0.45f, 1.0f), "FX" }, IsNotifyParticleEffectFile };

	// 상단에 둘 속성과, 리플렉션 표 대신 직접 그리는 속성(본 목록·에셋 선택이 필요함).
	constexpr std::string_view NotifyHeaderProperties[] = { "Name", "TriggerTime", "Duration", "Type" };
	constexpr std::string_view NotifyCustomProperties[] = { "SocketBoneName", "SoundPath", "VFXPath", "ParticleEffectPath", "MeshParticleEffectPath", "LayerClipName", "LayerMaskRoot" };

	template<std::size_t N>
	bool ContainsName(const std::string_view(&names)[N], std::string_view name)
	{
		return std::find(std::begin(names), std::end(names), name) != std::end(names);
	}

	struct NotifyTrackVisual
	{
		const char* Icon;
		ImU32 Color;
		Engine::EAnimNotifyType DefaultType; // 더블클릭으로 만드는 노티파이 유형
	};

	inline NotifyTrackVisual GetNotifyTrackVisual(const Engine::TimelineNotifyTrack& track)
	{
		switch (Engine::ActionTimelineAsset::ResolveTrackKind(track))
		{
		case Engine::ETimelineNotifyTrackKind::Audio: return { ICON_FA_MUSIC, IM_COL32(80, 200, 255, 255), Engine::EAnimNotifyType::Sound };
		case Engine::ETimelineNotifyTrackKind::Event: return { ICON_FA_BELL, IM_COL32(200, 120, 255, 255), Engine::EAnimNotifyType::CustomEvent };
		default: return { ICON_FA_BURST, IM_COL32(255, 175, 45, 255), Engine::EAnimNotifyType::SpawnCompositeVFX };
		}
	}
}
using Editor::AnimationTimelineDetail::IsNotifyAudioFile;
using Editor::AnimationTimelineDetail::IsNotifyVFXFile;
using Editor::AnimationTimelineDetail::IsNotifyParticleEffectFile;
using Editor::AnimationTimelineDetail::NormalizeModelAssetPath;
using Editor::AnimationTimelineDetail::NotifySoundPicker;
using Editor::AnimationTimelineDetail::NotifyVFXPicker;
using Editor::AnimationTimelineDetail::NotifyParticleEffectPicker;
using Editor::AnimationTimelineDetail::NotifyHeaderProperties;
using Editor::AnimationTimelineDetail::NotifyCustomProperties;
using Editor::AnimationTimelineDetail::ContainsName;
using Editor::AnimationTimelineDetail::NotifyTrackVisual;
using Editor::AnimationTimelineDetail::GetNotifyTrackVisual;

