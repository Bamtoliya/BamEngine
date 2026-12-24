#include "ScreenEffectSystem.h"
#include "MaterialInterface.h"
#include "Scene.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace Engine
{
	namespace
	{
		constexpr f32 MinActiveIntensity = 0.001f;

		struct ActiveOneShotEffect
		{
			uint64 handle = 0;
			ScreenEffectPlayDesc desc;
			f32 elapsed = 0.0f;
		};

		struct ActiveChannelEffect
		{
			ScreenEffectChannelDesc desc;
			f32 currentIntensity = 0.0f;
			f32 elapsed = 0.0f;
			bool removing = false;
			f32 fadeOutSpeed = 4.0f;
		};

		struct ActiveTrackContribution
		{
			ScreenEffectDrawItem item;
			bool useWorldAttenuation = false;
			vec3 worldOrigin = vec3(0.0f);
			f32 attenuationRadius = 0.0f;
		};

		// 각 Scene의 entt::registry::ctx()에 격리 저장되는 런타임 전용 화면 이펙트 상태
		struct SceneScreenEffectState
		{
			uint64 nextHandle = 1;
			std::vector<ActiveOneShotEffect> oneShots;
			std::unordered_map<std::string, ActiveChannelEffect> channels;
			std::vector<ActiveTrackContribution> trackEffects;
		};

		SceneScreenEffectState& EnsureState(Scene& scene)
		{
			auto& ctx = scene.GetRegistry().ctx();
			if (auto* existing = ctx.find<SceneScreenEffectState>())
				return *existing;
			return ctx.emplace<SceneScreenEffectState>();
		}

		const SceneScreenEffectState* FindState(const Scene& scene)
		{
			return scene.GetRegistry().ctx().find<SceneScreenEffectState>();
		}

		f32 SanitizeFinite(f32 value, f32 fallback) noexcept
		{
			return std::isfinite(value) ? value : fallback;
		}

		vec2 SanitizeVec2(const vec2& value, const vec2& fallback) noexcept
		{
			return { SanitizeFinite(value.x, fallback.x), SanitizeFinite(value.y, fallback.y) };
		}

		vec4 SanitizeVec4(const vec4& value, const vec4& fallback) noexcept
		{
			return {
				SanitizeFinite(value.x, fallback.x),
				SanitizeFinite(value.y, fallback.y),
				SanitizeFinite(value.z, fallback.z),
				SanitizeFinite(value.w, fallback.w)
			};
		}

		f32 ComputeWorldAttenuation(bool useWorldAttenuation, const vec3& worldOrigin, f32 radius, const vec3& cameraPosition) noexcept
		{
			if (!useWorldAttenuation || !std::isfinite(radius) || radius <= 0.0f)
				return 1.0f;
			const f32 dist = glm::distance(cameraPosition, worldOrigin);
			if (!std::isfinite(dist) || dist >= radius)
				return 0.0f;
			const f32 t = 1.0f - (dist / radius);
			return t * t;
		}

		f32 EvaluateOneShotIntensity(const ActiveOneShotEffect& entry)
		{
			const f32 duration = std::max(SanitizeFinite(entry.desc.duration, 0.0f), 0.001f);
			const f32 peak = std::max(SanitizeFinite(entry.desc.peakIntensity, 0.0f), 0.0f);
			if (peak <= 0.0f || entry.elapsed < 0.0f || entry.elapsed >= duration)
				return 0.0f;

			const f32 normAge = std::clamp(entry.elapsed / duration, 0.0f, 1.0f);
			if (entry.desc.useIntensityCurve && !entry.desc.intensityCurve.IsEmpty())
			{
				return std::max(0.0f, peak * SanitizeFinite(entry.desc.intensityCurve.Evaluate(normAge, 0.0f), 0.0f));
			}

			const f32 fadeIn = std::max(0.0f, SanitizeFinite(entry.desc.fadeIn, 0.0f));
			const f32 fadeOut = std::max(0.0f, SanitizeFinite(entry.desc.fadeOut, 0.0f));
			f32 envelope = 1.0f;
			if (fadeIn > 0.0f && entry.elapsed < fadeIn)
				envelope = std::min(envelope, entry.elapsed / fadeIn);
			const f32 remaining = duration - entry.elapsed;
			if (fadeOut > 0.0f && remaining < fadeOut)
				envelope = std::min(envelope, remaining / fadeOut);

			return peak * std::clamp(envelope, 0.0f, 1.0f);
		}
	}

	EResult ScreenEffectSystem::Initialize(void* arg)
	{
		(void)arg;
		return EResult::Success;
	}

	ScreenEffectSystem* ScreenEffectSystem::Create(void* arg)
	{
		auto* instance = new ScreenEffectSystem();
		if (instance->Initialize(arg) != EResult::Success)
		{
			delete instance;
			return nullptr;
		}
		return instance;
	}

	void ScreenEffectSystem::Free()
	{
	}

	void ScreenEffectSystem::OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt)
	{
		(void)registry;
		for (Scene* scene : activeScenes)
		{
			if (!scene) continue;
			SimulateSceneScreenEffects(scene, dt);
		}
	}

	uint64 ScreenEffectSystem::PlayOneShot(Scene& scene, const ScreenEffectPlayDesc& desc)
	{
		const f32 duration = SanitizeFinite(desc.duration, 0.0f);
		const f32 peak = SanitizeFinite(desc.peakIntensity, 0.0f);
		if (duration <= 0.0f || peak <= 0.0f)
			return 0;

		auto& state = EnsureState(scene);
		const uint64 handle = state.nextHandle++;
		ActiveOneShotEffect entry{};
		entry.handle = handle;
		entry.desc = desc;
		entry.desc.duration = duration;
		entry.desc.peakIntensity = peak;
		entry.elapsed = 0.0f;
		state.oneShots.push_back(std::move(entry));
		return handle;
	}

	bool ScreenEffectSystem::StopOneShot(Scene& scene, uint64 handle)
	{
		if (handle == 0) return false;
		auto* state = scene.GetRegistry().ctx().find<SceneScreenEffectState>();
		if (!state) return false;

		const auto oldSize = state->oneShots.size();
		std::erase_if(state->oneShots, [handle](const ActiveOneShotEffect& entry) { return entry.handle == handle; });
		return state->oneShots.size() != oldSize;
	}

	void ScreenEffectSystem::SetChannel(Scene& scene, const std::string& channelKey, const ScreenEffectChannelDesc& desc)
	{
		if (channelKey.empty()) return;

		auto& state = EnsureState(scene);
		auto& channel = state.channels[channelKey];
		channel.desc = desc;
		channel.desc.targetIntensity = std::max(0.0f, SanitizeFinite(desc.targetIntensity, 0.0f));
		channel.desc.blendSpeed = SanitizeFinite(desc.blendSpeed, 8.0f);
		channel.removing = false;
		if (channel.desc.blendSpeed <= 0.0f)
			channel.currentIntensity = channel.desc.targetIntensity;
	}

	void ScreenEffectSystem::ClearChannel(Scene& scene, const std::string& channelKey, f32 fadeOutTime)
	{
		if (channelKey.empty()) return;
		auto* state = scene.GetRegistry().ctx().find<SceneScreenEffectState>();
		if (!state) return;

		auto it = state->channels.find(channelKey);
		if (it == state->channels.end()) return;

		if (!std::isfinite(fadeOutTime) || fadeOutTime <= 0.0f || it->second.currentIntensity <= MinActiveIntensity)
		{
			state->channels.erase(it);
			return;
		}

		it->second.desc.targetIntensity = 0.0f;
		it->second.removing = true;
		it->second.fadeOutSpeed = std::max(it->second.currentIntensity / fadeOutTime, 0.001f);
	}

	void ScreenEffectSystem::ClearScene(Scene& scene)
	{
		auto* state = scene.GetRegistry().ctx().find<SceneScreenEffectState>();
		if (!state) return;
		state->oneShots.clear();
		state->channels.clear();
		state->trackEffects.clear();
	}

	void ScreenEffectSystem::ClearTrackEffects(Scene& scene)
	{
		auto* state = scene.GetRegistry().ctx().find<SceneScreenEffectState>();
		if (!state) return;
		state->trackEffects.clear();
	}

	void ScreenEffectSystem::SubmitTrackEffect(Scene& scene, const ScreenEffectDrawItem& item, bool useWorldAttenuation,
		const vec3& worldOrigin, f32 attenuationRadius)
	{
		if (!std::isfinite(item.intensity) || item.intensity <= MinActiveIntensity)
			return;
		if (item.mode == EScreenEffectBuiltinMode::CustomMaterial && !item.customMaterial)
			return;

		auto& state = EnsureState(scene);
		ActiveTrackContribution contrib{};
		contrib.item = item;
		contrib.useWorldAttenuation = useWorldAttenuation;
		contrib.worldOrigin = worldOrigin;
		contrib.attenuationRadius = attenuationRadius;
		state.trackEffects.push_back(contrib);
	}

	void ScreenEffectSystem::SimulateSceneScreenEffects(Scene* scene, f32 dt)
	{
		if (!scene || !std::isfinite(dt) || dt < 0.0f) return;
		auto* state = scene->GetRegistry().ctx().find<SceneScreenEffectState>();
		if (!state) return;

		for (auto& entry : state->oneShots)
			entry.elapsed += dt;
		std::erase_if(state->oneShots, [](const ActiveOneShotEffect& entry)
			{
				return entry.elapsed >= std::max(entry.desc.duration, 0.001f);
			});

		for (auto it = state->channels.begin(); it != state->channels.end();)
		{
			auto& ch = it->second;
			ch.elapsed += dt;
			const f32 target = ch.removing ? 0.0f : std::max(0.0f, ch.desc.targetIntensity);
			const f32 speed = ch.removing ? ch.fadeOutSpeed : ch.desc.blendSpeed;
			if (speed <= 0.0f)
			{
				ch.currentIntensity = target;
			}
			else
			{
				const f32 step = speed * dt;
				if (ch.currentIntensity < target)
					ch.currentIntensity = std::min(target, ch.currentIntensity + step);
				else if (ch.currentIntensity > target)
					ch.currentIntensity = std::max(target, ch.currentIntensity - step);
			}

			if (ch.removing && ch.currentIntensity <= MinActiveIntensity)
				it = state->channels.erase(it);
			else
				++it;
		}
	}

	bool ScreenEffectSystem::HasActiveScreenEffects(const Scene& scene)
	{
		const auto* state = FindState(scene);
		if (!state) return false;

		for (const auto& entry : state->oneShots)
		{
			if (EvaluateOneShotIntensity(entry) > MinActiveIntensity)
				return true;
		}
		for (const auto& [key, ch] : state->channels)
		{
			(void)key;
			if (ch.currentIntensity > MinActiveIntensity)
				return true;
		}
		for (const auto& contrib : state->trackEffects)
		{
			if (contrib.item.intensity > MinActiveIntensity)
				return true;
		}
		return false;
	}

	void ScreenEffectSystem::CollectScreenEffects(const Scene& scene, const vec3& cameraPosition, std::vector<ScreenEffectDrawItem>& outItems)
	{
		const auto* state = FindState(scene);
		if (!state) return;

		for (const auto& entry : state->oneShots)
		{
			const f32 baseIntensity = EvaluateOneShotIntensity(entry);
			const f32 atten = ComputeWorldAttenuation(entry.desc.useWorldAttenuation, entry.desc.worldOrigin, entry.desc.attenuationRadius, cameraPosition);
			const f32 finalIntensity = baseIntensity * atten;
			if (!std::isfinite(finalIntensity) || finalIntensity <= MinActiveIntensity)
				continue;

			const auto mode = ToScreenEffectBuiltinMode(entry.desc.type);
			MaterialInterface* customMat = entry.desc.customMaterial.Get();
			if (mode == EScreenEffectBuiltinMode::CustomMaterial && !customMat)
				continue;

			const f32 duration = std::max(entry.desc.duration, 0.001f);
			ScreenEffectDrawItem item{};
			item.mode = mode;
			item.intensity = finalIntensity;
			item.time = entry.elapsed;
			item.normalizedAge = std::clamp(entry.elapsed / duration, 0.0f, 1.0f);
			item.centerUV = SanitizeVec2(entry.desc.centerUV, vec2(0.5f));
			item.direction = SanitizeVec2(entry.desc.direction, vec2(0.0f));
			item.color = SanitizeVec4(entry.desc.color, vec4(1.0f));
			item.innerRadius = std::clamp(SanitizeFinite(entry.desc.innerRadius, 0.35f), 0.0f, 1.5f);
			item.outerRadius = std::max(item.innerRadius + 0.01f, SanitizeFinite(entry.desc.outerRadius, 0.95f));
			item.density = std::max(1.0f, SanitizeFinite(entry.desc.density, 42.0f));
			item.speed = SanitizeFinite(entry.desc.speed, 14.0f);
			item.blurStrength = std::clamp(SanitizeFinite(entry.desc.blurStrength, 0.15f), 0.0f, 1.0f);
			item.priority = entry.desc.priority;
			item.customMaterial = customMat;
			outItems.push_back(item);
		}

		for (const auto& [key, ch] : state->channels)
		{
			(void)key;
			if (!std::isfinite(ch.currentIntensity) || ch.currentIntensity <= MinActiveIntensity)
				continue;

			const auto mode = ToScreenEffectBuiltinMode(ch.desc.type);
			MaterialInterface* customMat = ch.desc.customMaterial.Get();
			if (mode == EScreenEffectBuiltinMode::CustomMaterial && !customMat)
				continue;

			ScreenEffectDrawItem item{};
			item.mode = mode;
			item.intensity = ch.currentIntensity;
			item.time = ch.elapsed;
			item.normalizedAge = 0.5f;
			item.centerUV = SanitizeVec2(ch.desc.centerUV, vec2(0.5f));
			item.direction = SanitizeVec2(ch.desc.direction, vec2(0.0f));
			item.color = SanitizeVec4(ch.desc.color, vec4(1.0f));
			item.innerRadius = std::clamp(SanitizeFinite(ch.desc.innerRadius, 0.38f), 0.0f, 1.5f);
			item.outerRadius = std::max(item.innerRadius + 0.01f, SanitizeFinite(ch.desc.outerRadius, 0.95f));
			item.density = std::max(1.0f, SanitizeFinite(ch.desc.density, 48.0f));
			item.speed = SanitizeFinite(ch.desc.speed, 18.0f);
			item.blurStrength = std::clamp(SanitizeFinite(ch.desc.blurStrength, 0.12f), 0.0f, 1.0f);
			item.priority = ch.desc.priority;
			item.customMaterial = customMat;
			outItems.push_back(item);
		}

		for (const auto& contrib : state->trackEffects)
		{
			const f32 atten = ComputeWorldAttenuation(contrib.useWorldAttenuation, contrib.worldOrigin, contrib.attenuationRadius, cameraPosition);
			const f32 finalIntensity = contrib.item.intensity * atten;
			if (!std::isfinite(finalIntensity) || finalIntensity <= MinActiveIntensity)
				continue;

			ScreenEffectDrawItem item = contrib.item;
			item.intensity = finalIntensity;
			item.centerUV = SanitizeVec2(item.centerUV, vec2(0.5f));
			item.direction = SanitizeVec2(item.direction, vec2(0.0f));
			item.color = SanitizeVec4(item.color, vec4(1.0f));
			item.innerRadius = std::clamp(SanitizeFinite(item.innerRadius, 0.35f), 0.0f, 1.5f);
			item.outerRadius = std::max(item.innerRadius + 0.01f, SanitizeFinite(item.outerRadius, 0.95f));
			item.density = std::max(1.0f, SanitizeFinite(item.density, 42.0f));
			item.speed = SanitizeFinite(item.speed, 14.0f);
			item.blurStrength = std::clamp(SanitizeFinite(item.blurStrength, 0.15f), 0.0f, 1.0f);
			outItems.push_back(item);
		}

		std::stable_sort(outItems.begin(), outItems.end(),
			[](const ScreenEffectDrawItem& a, const ScreenEffectDrawItem& b) { return a.priority < b.priority; });
	}
}
