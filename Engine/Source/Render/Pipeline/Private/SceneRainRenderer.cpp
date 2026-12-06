#include "SceneRainRenderer.h"

#include "CameraBuffer.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "RenderPass.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "Texture.h"
#include "TimeManager.h"

#include <algorithm>
#include <cmath>

namespace
{
	using namespace Engine;

	constexpr f32 RainViewDistance = 22.0f;
	constexpr f32 RainFallSpeed = 12.0f;
	constexpr f32 RainCellHeight = 12.0f;
	constexpr f32 MaxRainWindSpeed = 5.0f;
	constexpr uint32 RainDropsPerIntensity = 4u;
	const vec3 RainCellSize(4.0f, RainCellHeight, 4.0f);

	f32 RainRandom(uint32 seed)
	{
		seed ^= seed >> 16u;
		seed *= 0x7feb352du;
		seed ^= seed >> 15u;
		seed *= 0x846ca68bu;
		seed ^= seed >> 16u;
		return static_cast<f32>(seed >> 8u) / 16777216.0f;
	}
}

void Engine::SubmitSceneRain(const Scene& scene, const SceneEnvironment& environment, const CameraBuffer& camera, const RenderPass& pass)
{
	const f32 sceneRain = environment.Weather.RenderRain ? environment.Weather.Rain : 0.0f;
	const vec3 eye = camera.cameraPosition;
	if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z) ||
		glm::any(glm::greaterThan(glm::abs(eye), vec3(10000000.0f))))
		return;

	auto boxes = CollectSceneRainBoxes(scene.GetRegistry());
	std::erase_if(boxes, [&](const SceneRainBox& box)
		{
			const vec3 delta = glm::clamp(eye, box.Minimum, box.Maximum) - eye;
			return glm::dot(delta, delta) > RainViewDistance * RainViewDistance;
		});
	if (sceneRain <= 0.0f && std::ranges::none_of(boxes, [](const SceneRainBox& box) { return box.Intensity > 0.0f; }))
		return;
	f32 peakRain = sceneRain;
	for (const auto& box : boxes) peakRain = std::max(peakRain, box.Intensity);
	const uint32 dropCount = RainDropsPerIntensity * static_cast<uint32>(std::ceil(peakRain));

	auto& resources = ResourceManager::Get();
	auto* mesh = resources.GetResourceHandle<Mesh>(L"QuadMesh").Get();
	auto* texture = resources.GetResourceHandle<Texture>(L"Engine://Texture/Particle_SoftCircle.png").Get();
	if (!texture) texture = resources.GetResourceHandle<Texture>(L"Resources/Texture/Particle_SoftCircle.png").Get();
	if (!texture) texture = ResourceHandle<Texture>(resources.LoadFile(L"Engine://Texture/Particle_SoftCircle.png")).Get();
	auto* material = resources.GetResourceHandle<MaterialInterface>(L"Engine://Material/ParticleMaterial_AlphaBlend.bammat.json").Get();
	if (!material) material = resources.GetResourceHandle<MaterialInterface>(L"Resources/Material/ParticleMaterial_AlphaBlend.bammat.json").Get();
	if (!material) material = ResourceHandle<MaterialInterface>(resources.LoadFile(L"Engine://Material/ParticleMaterial_AlphaBlend.bammat.json")).Get();
	if (!mesh || !mesh->GetIndexBuffer() || !texture || !texture->GetRHITexture() || !material ||
		IsFailure(material->EnsureResident()) || !pass.IsAcceptsBlendMode(material->GetBlendMode()))
		return;

	const vec4 wind = ReadSceneWindMotion(environment.Wind);
	const vec3 drift = vec3(wind.x, 0.0f, wind.y) * std::min(wind.z * wind.w, MaxRainWindSpeed);
	const vec3 velocity = drift + vec3(0.0f, -RainFallSpeed, 0.0f);
	const vec3 right = glm::normalize(vec3(camera.invViewMatrix[0]));
	const vec3 up = glm::normalize(vec3(camera.invViewMatrix[1]));
	const vec3 forward = glm::normalize(vec3(camera.invViewMatrix[2]));
	const vec2 cameraPlaneVelocity(glm::dot(velocity, right), glm::dot(velocity, up));
	const f32 cameraDepthVelocity = glm::dot(velocity, forward);
	const bool perspective = camera.projMatrix[3][3] == 0.0f;

	const double fallTime = RainCellHeight / RainFallSpeed;
	const f32 phase = static_cast<f32>(std::fmod(TimeManager::Get().GetTotalTime() / fallTime, 1.0));
	const vec3 driftPerFall = drift * static_cast<f32>(fallTime);
	const vec3 radius = vec3(RainViewDistance) + glm::abs(driftPerFall);
	const glm::ivec3 first(glm::floor((eye - radius) / RainCellSize));
	const glm::ivec3 last(glm::floor((eye + radius) / RainCellSize));

	SpriteDrawCommand command;
	command.mesh = mesh;
	command.texture = texture;
	command.material = material;
	command.color = vec4(0.72f, 0.80f, 0.89f, 0.0f);
	command.worldMatrix[2] = vec4(forward, 0.0f);

	auto& renderer = Renderer::Get();
	for (int z = first.z; z <= last.z; ++z)
	for (int y = first.y; y <= last.y; ++y)
	for (int x = first.x; x <= last.x; ++x)
	{
		const vec3 cell = vec3(x, y, z) * RainCellSize;
		const uint32 seed = static_cast<uint32>(x) * 73856093u ^ static_cast<uint32>(y) * 19349663u ^ static_cast<uint32>(z) * 83492791u;
		// The camera selects world cells. Each drop keeps its phase as cells enter or leave the view.
		for (uint32 drop = 0; drop < dropCount; ++drop)
		{
			const uint32 sample = seed ^ ((drop + 1u) * 2654435761u);
			const f32 age = glm::fract(phase + RainRandom(sample));
			const vec3 position = cell + vec3(RainRandom(sample + 1u), 1.0f - age, RainRandom(sample + 2u)) * RainCellSize + driftPerFall * age;
			const vec3 offset = position - eye;
			const f32 distanceSquared = glm::dot(offset, offset);
			if (distanceSquared >= RainViewDistance * RainViewDistance) continue;
			const vec4 clip = camera.viewProjMatrix * vec4(position, 1.0f);
			if (clip.w <= 0.0f || clip.z < 0.0f || clip.z > clip.w || std::abs(clip.x) > 1.15f * clip.w || std::abs(clip.y) > 1.15f * clip.w)
				continue;

			const f32 intensity = ResolveSceneRainAt(position, sceneRain, boxes);
			const f32 layerIntensity = intensity - static_cast<f32>(drop / RainDropsPerIntensity);
			const f32 visibility = glm::smoothstep(0.0f, 0.22f, layerIntensity - RainRandom(sample + 3u) * 0.78f);
			if (visibility <= 0.0f) continue;
			const f32 distance = std::sqrt(distanceSquared);
			const f32 fade = glm::smoothstep(0.7f, 2.0f, distance) * (1.0f - glm::smoothstep(15.0f, RainViewDistance, distance));
			const f32 fallFade = glm::smoothstep(0.0f, 0.08f, age) * (1.0f - glm::smoothstep(0.91f, 1.0f, age));
			vec2 screenVelocity = cameraPlaneVelocity;
			if (perspective)
			{
				const vec2 lateral(glm::dot(offset, right), glm::dot(offset, up));
				screenVelocity -= lateral * (cameraDepthVelocity / std::max(glm::dot(offset, forward), 0.1f));
			}
			const f32 projectedSpeed = glm::length(screenVelocity);
			if (!std::isfinite(projectedSpeed) || projectedSpeed <= 0.1f) continue;
			command.color.a = 0.38f * visibility * fade * fallFade * glm::smoothstep(0.5f, 4.0f, projectedSpeed);
			if (command.color.a < 0.015f) continue;
			const vec2 direction = screenVelocity / projectedSpeed;
			const f32 halfLength = std::min(projectedSpeed * glm::mix(0.030f, 0.045f, RainRandom(sample + 4u)), 0.75f);
			const f32 halfWidth = glm::min(glm::mix(0.005f, 0.008f, RainRandom(sample + 5u)), halfLength * 0.15f);
			command.worldMatrix[0] = vec4((right * direction.x + up * direction.y) * halfLength, 0.0f);
			command.worldMatrix[1] = vec4((-right * direction.y + up * direction.x) * halfWidth, 0.0f);
			command.worldMatrix[3] = vec4(position, 1.0f);
			renderer.SubmitSprite(command, pass.GetID());
		}
	}
}
