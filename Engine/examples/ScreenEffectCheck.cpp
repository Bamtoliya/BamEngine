#include "CompositeEffect.h"
#include "PostProcessOrder.h"
#include "PostProcessPipeline.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "ScreenEffectSystem.h"
#include <archive/JsonArchive.h>
#include <cmath>
#include <iostream>
#include <memory>
#include <string_view>

namespace
{
	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[FAIL] " << description << std::endl;
			return false;
		}
		std::cout << "[PASS] " << description << std::endl;
		return true;
	}

	struct ReleaseScene
	{
		void operator()(Engine::Scene* scene) const
		{
			if (scene) scene->Release();
		}
	};

	struct ReleaseCompositeEffect
	{
		void operator()(Engine::CompositeEffect* effect) const
		{
			if (effect) Engine::ResourceManager::DestroyUnregisteredResource(effect);
		}
	};

	struct ReflectionRegistryScope
	{
		bool Created = Engine::ReflectionRegistry::Create() != nullptr;
		~ReflectionRegistryScope()
		{
			if (Created) Engine::ReflectionRegistry::Destroy();
		}
	};

	std::unique_ptr<Engine::Scene, ReleaseScene> MakeScene(const wchar_t* name)
	{
		Engine::SceneCreateDesc desc{};
		desc.name = name;
		return std::unique_ptr<Engine::Scene, ReleaseScene>(Engine::Scene::Create(&desc));
	}
}

int main()
{
	using namespace Engine;
	bool allPassed = true;

	std::cout << "=== [Test 1] Scene Isolation for ScreenEffectSystem ===" << std::endl;
	{
		auto sceneA = MakeScene(L"ScreenFX_A");
		auto sceneB = MakeScene(L"ScreenFX_B");
		allPassed &= Expect(sceneA && sceneB, "Created two independent scenes");

		ScreenEffectPlayDesc desc{};
		desc.type = EScreenEffectType::SpeedLines;
		desc.duration = 0.5f;
		desc.fadeIn = 0.0f;
		desc.fadeOut = 0.1f;
		desc.peakIntensity = 1.0f;

		const uint64 handle = ScreenEffectSystem::PlayOneShot(*sceneA, desc);
		allPassed &= Expect(handle != 0, "PlayOneShot returned non-zero handle");
		allPassed &= Expect(ScreenEffectSystem::HasActiveScreenEffects(*sceneA), "Scene A reports active screen effect");
		allPassed &= Expect(!ScreenEffectSystem::HasActiveScreenEffects(*sceneB), "Scene B remains isolated with zero active effects");

		allPassed &= Expect(ScreenEffectSystem::StopOneShot(*sceneA, handle), "StopOneShot removes active handle");
		allPassed &= Expect(!ScreenEffectSystem::HasActiveScreenEffects(*sceneA), "Scene A becomes inactive after StopOneShot");
	}

	std::cout << "\n=== [Test 2] One-Shot Envelope, Expiration, and Distance Attenuation ===" << std::endl;
	{
		auto scene = MakeScene(L"ScreenFX_OneShot");

		ScreenEffectPlayDesc desc{};
		desc.type = EScreenEffectType::RadialBlur;
		desc.duration = 0.4f;
		desc.fadeIn = 0.1f;
		desc.fadeOut = 0.1f;
		desc.peakIntensity = 1.0f;
		desc.useWorldAttenuation = true;
		desc.worldOrigin = vec3(0.0f, 0.0f, 0.0f);
		desc.attenuationRadius = 10.0f;
		(void)ScreenEffectSystem::PlayOneShot(*scene, desc);

		ScreenEffectSystem::SimulateSceneScreenEffects(scene.get(), 0.2f);
		std::vector<ScreenEffectDrawItem> nearItems;
		ScreenEffectSystem::CollectScreenEffects(*scene, vec3(0.0f, 0.0f, 0.0f), nearItems);
		allPassed &= Expect(nearItems.size() == 1 && std::abs(nearItems[0].intensity - 1.0f) < 0.01f,
			"Full intensity at origin during sustain phase");

		std::vector<ScreenEffectDrawItem> midItems;
		ScreenEffectSystem::CollectScreenEffects(*scene, vec3(5.0f, 0.0f, 0.0f), midItems);
		allPassed &= Expect(midItems.size() == 1 && std::abs(midItems[0].intensity - 0.25f) < 0.01f,
			"Quadratic attenuation (0.25) at half radius");

		std::vector<ScreenEffectDrawItem> farItems;
		ScreenEffectSystem::CollectScreenEffects(*scene, vec3(12.0f, 0.0f, 0.0f), farItems);
		allPassed &= Expect(farItems.empty(), "Culled beyond attenuation radius");

		ScreenEffectSystem::SimulateSceneScreenEffects(scene.get(), 0.25f);
		allPassed &= Expect(!ScreenEffectSystem::HasActiveScreenEffects(*scene), "One-shot expired and removed after duration");
	}

	std::cout << "\n=== [Test 3] Channel Blending, Clear Fade-Out, and Priority Sorting ===" << std::endl;
	{
		auto scene = MakeScene(L"ScreenFX_Channel");

		ScreenEffectChannelDesc wind{};
		wind.type = EScreenEffectType::SpeedLines;
		wind.targetIntensity = 1.0f;
		wind.blendSpeed = 4.0f;
		wind.priority = 10;
		ScreenEffectSystem::SetChannel(*scene, "DashWind", wind);

		ScreenEffectChannelDesc vignette{};
		vignette.type = EScreenEffectType::VignetteFlash;
		vignette.targetIntensity = 0.8f;
		vignette.blendSpeed = 0.0f; // immediate
		vignette.priority = 2;
		ScreenEffectSystem::SetChannel(*scene, "LowHealth", vignette);

		ScreenEffectSystem::SimulateSceneScreenEffects(scene.get(), 0.125f);
		std::vector<ScreenEffectDrawItem> items;
		ScreenEffectSystem::CollectScreenEffects(*scene, vec3(0.0f), items);
		allPassed &= Expect(items.size() == 2, "Both channels collected");
		if (items.size() == 2)
		{
			allPassed &= Expect(items[0].mode == EScreenEffectBuiltinMode::VignetteFlash, "Lower priority (2) sorted first");
			allPassed &= Expect(items[1].mode == EScreenEffectBuiltinMode::SpeedLines && std::abs(items[1].intensity - 0.5f) < 0.02f,
				"DashWind smoothly blended to 0.5 after 0.125s at blendSpeed 4.0");
		}

		ScreenEffectSystem::ClearChannel(*scene, "DashWind", 0.25f);
		ScreenEffectSystem::SimulateSceneScreenEffects(scene.get(), 0.3f);
		items.clear();
		ScreenEffectSystem::CollectScreenEffects(*scene, vec3(0.0f), items);
		allPassed &= Expect(items.size() == 1 && items[0].mode == EScreenEffectBuiltinMode::VignetteFlash,
			"Cleared channel faded out and removed cleanly");
	}

	std::cout << "\n=== [Test 4] CompositeEffect ScreenEffectTrack & AttachSpace Archive Round-Trip ===" << std::endl;
	{
		ReflectionRegistryScope reflectionScope;
		allPassed &= Expect(reflectionScope.Created, "ReflectionRegistry initialized");

		CompositeEffectCreateDesc desc{};
		desc.totalDuration = 1.5f;
		std::unique_ptr<CompositeEffect, ReleaseCompositeEffect> src(CompositeEffect::Create(&desc));
		allPassed &= Expect(src != nullptr, "CompositeEffect created");

		VFXMeshTrack meshTrack{};
		meshTrack.trackName = "WindTunnel";
		meshTrack.attachSpace = EVFXAttachSpace::Camera;
		meshTrack.localPosition = vec3(0.0f, 0.0f, 1.5f);
		src->GetMeshTracks().push_back(meshTrack);

		VFXScreenEffectTrack screenTrack{};
		screenTrack.trackName = "DashSpeedLines";
		screenTrack.startTime = 0.1f;
		screenTrack.duration = 0.6f;
		screenTrack.effectType = EScreenEffectType::SpeedLines;
		screenTrack.peakIntensity = 0.85f;
		screenTrack.density = 56.0f;
		screenTrack.speed = 20.0f;
		screenTrack.useIntensityCurve = true;
		src->GetScreenEffectTracks().push_back(screenTrack);

		archive::JsonArchive writeAr;
		allPassed &= Expect(static_cast<bool>(src->WriteArchive(writeAr)), "CompositeEffect WriteArchive succeeded");
		std::string json;
		allPassed &= Expect(static_cast<bool>(writeAr.Encode(json)), "Encoded JSON string");

		std::unique_ptr<CompositeEffect, ReleaseCompositeEffect> dst(CompositeEffect::Create(&desc));
		archive::JsonArchive readAr;
		allPassed &= Expect(static_cast<bool>(readAr.Decode(json)), "Decoded JSON string");
		allPassed &= Expect(static_cast<bool>(dst->ReadArchive(readAr)), "CompositeEffect ReadArchive succeeded");

		allPassed &= Expect(dst->GetMeshTracks().size() == 1 && dst->GetMeshTracks()[0].attachSpace == EVFXAttachSpace::Camera,
			"MeshTrack attachSpace::Camera preserved through archive round-trip");
		allPassed &= Expect(dst->GetScreenEffectTracks().size() == 1 &&
			dst->GetScreenEffectTracks()[0].effectType == EScreenEffectType::SpeedLines &&
			std::abs(dst->GetScreenEffectTracks()[0].density - 56.0f) < 0.01f &&
			dst->GetScreenEffectTracks()[0].useIntensityCurve,
			"ScreenEffectTrack fields preserved through archive round-trip");
		allPassed &= Expect(ScreenEffectPassPriority(PostProcessPipeline::MAX_PP_PASSES, PostProcessPipeline::MAX_SCREEN_EFFECT_PASSES) < 200u,
			"ScreenEffect pass priority remains strictly before UI pass (200)");
	}

	return allPassed ? 0 : 1;
}
