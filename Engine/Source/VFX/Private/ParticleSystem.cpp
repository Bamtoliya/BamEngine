#include "ParticleSystem.h"
#include "VFXPassHelper.h"
#include "ComponentEnable.h"
#include "ParticleEmitterComponent.h"
#include "ParticleEffectComponent.h"
#include "CompositeVFXComponent.h"
#include "ParticleEffect.h"
#include "CompositeEffect.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "ResourceManager.h"
#include "Renderer.h"
#include "RenderPass.h"
#include "RenderPassManager.h"
#include "Mesh.h"
#include "StaticMeshRendererComponent.h"
#include "NameComponent.h"
#include "HierarchyComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Unicode.h"
#include "PlatformPath.h"
#include "Logger.h"
#include <stb_image.h>
#include <climits>
#include <fstream>
#include <iterator>
#include <tuple>
#include "SplineCurve.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "Scene.h"
#include "PickingManager.h"
#include "PhysicsSystem.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>

namespace
{
	// 결정론적 O(1) 비트 해시 함수
	inline f32 FastHash3D(int x, int y, int z)
	{
		int n = x * 374761393 + y * 668265263 + z * 3266489917;
		n = (n ^ (n >> 13)) * 1274126177;
		return static_cast<f32>(n & 0x7fffffff) / static_cast<f32>(0x7fffffff);
	}

	inline f32 Fade(f32 t)
	{
		return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
	}

	// 3D 연속 그래디언트 노이즈 (-1.0f ~ 1.0f)
	f32 Noise3D(f32 x, f32 y, f32 z, int seedOffset = 0)
	{
		int xi = static_cast<int>(std::floor(x));
		int yi = static_cast<int>(std::floor(y));
		int zi = static_cast<int>(std::floor(z));

		f32 xf = x - std::floor(x);
		f32 yf = y - std::floor(y);
		f32 zf = z - std::floor(z);

		f32 u = Fade(xf);
		f32 v = Fade(yf);
		f32 w = Fade(zf);

		auto Grad = [](int h, f32 gx, f32 gy, f32 gz) -> f32
		{
			int n = h & 15;
			f32 a = n < 8 ? gx : gy;
			f32 b = n < 4 ? gy : (n == 12 || n == 14 ? gx : gz);
			return ((n & 1) == 0 ? a : -a) + ((n & 2) == 0 ? b : -b);
		};

		auto H = [seedOffset](int rx, int ry, int rz) -> int
		{
			return static_cast<int>(FastHash3D(rx + seedOffset, ry + seedOffset * 31, rz + seedOffset * 67) * 255.0f);
		};

		f32 x00 = std::lerp(Grad(H(xi, yi, zi), xf, yf, zf), Grad(H(xi + 1, yi, zi), xf - 1.0f, yf, zf), u);
		f32 x10 = std::lerp(Grad(H(xi, yi + 1, zi), xf, yf - 1.0f, zf), Grad(H(xi + 1, yi + 1, zi), xf - 1.0f, yf - 1.0f, zf), u);
		f32 x01 = std::lerp(Grad(H(xi, yi, zi + 1), xf, yf, zf - 1.0f), Grad(H(xi + 1, yi, zi + 1), xf - 1.0f, yf, zf - 1.0f), u);
		f32 x11 = std::lerp(Grad(H(xi, yi + 1, zi + 1), xf, yf - 1.0f, zf - 1.0f), Grad(H(xi + 1, yi + 1, zi + 1), xf - 1.0f, yf - 1.0f, zf - 1.0f), u);

		f32 y0 = std::lerp(x00, x10, v);
		f32 y1 = std::lerp(x01, x11, v);
		return std::lerp(y0, y1, w);
	}

	// 3D 무발산(Divergence-Free) 컬 노이즈 벡터 계산 (유체 와류 시뮬레이션)
	vec3 ComputeCurlNoise3D(const vec3& pos, f32 frequency, f32 strength)
	{
		const vec3 p = pos * frequency;
		const f32 eps = 0.05f;
		const f32 invTwoEps = 1.0f / (2.0f * eps);

		// curl = (dFz/dy - dFy/dz, dFx/dz - dFz/dx, dFy/dx - dFx/dy)
		f32 dFz_dy = (Noise3D(p.x, p.y + eps, p.z, 203) - Noise3D(p.x, p.y - eps, p.z, 203)) * invTwoEps;
		f32 dFy_dz = (Noise3D(p.x, p.y, p.z + eps, 101) - Noise3D(p.x, p.y, p.z - eps, 101)) * invTwoEps;
		f32 curlX = dFz_dy - dFy_dz;

		f32 dFx_dz = (Noise3D(p.x, p.y, p.z + eps, 0) - Noise3D(p.x, p.y, p.z - eps, 0)) * invTwoEps;
		f32 dFz_dx = (Noise3D(p.x + eps, p.y, p.z, 203) - Noise3D(p.x - eps, p.y, p.z, 203)) * invTwoEps;
		f32 curlY = dFx_dz - dFz_dx;

		f32 dFy_dx = (Noise3D(p.x + eps, p.y, p.z, 101) - Noise3D(p.x - eps, p.y, p.z, 101)) * invTwoEps;
		f32 dFx_dy = (Noise3D(p.x, p.y + eps, p.z, 0) - Noise3D(p.x, p.y - eps, p.z, 0)) * invTwoEps;
		f32 curlZ = dFy_dx - dFx_dy;

		return vec3(curlX, curlY, curlZ) * strength;
	}

	mat4 BuildVelocityAlignedRotationMatrix(const vec3& velocityDir)
	{
		const vec3 up = glm::normalize(velocityDir);
		const vec3 ref = std::abs(up.y) < 0.999f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
		const vec3 right = glm::normalize(glm::cross(ref, up));
		const vec3 forward = glm::cross(right, up);

		mat4 rot(1.0f);
		rot[0] = vec4(right, 0.0f);
		rot[1] = vec4(up, 0.0f);
		rot[2] = vec4(forward, 0.0f);
		return rot;
	}

	vec3 ComputeVelocityAlignedEuler(const vec3& velocityDir)
	{
		const mat4 rotMat = BuildVelocityAlignedRotationMatrix(velocityDir);
		return glm::eulerAngles(glm::quat_cast(rotMat));
	}

	mat4 BuildParticleMeshWorldMatrix(const Engine::Particle& p, bool alignToVelocity, bool isWorldSpace, const mat4& parentWorldMat)
	{
		mat4 rotMat(1.0f);
		if (alignToVelocity && glm::length2(p.velocity) > 0.0001f)
		{
			rotMat = BuildVelocityAlignedRotationMatrix(p.velocity);
		}
		else
		{
			rotMat = glm::mat4_cast(glm::quat(p.rotation3D));
		}

		const mat4 localMat = glm::translate(mat4(1.0f), p.position) * rotMat * glm::scale(mat4(1.0f), p.scale3D);
		return isWorldSpace ? localMat : (parentWorldMat * localMat);
	}
}

EResult Engine::ParticleSystem::Initialize(void* arg)
{
	return EResult::Success;
}

void Engine::ParticleSystem::Free()
{
}

Engine::ParticleSystem* Engine::ParticleSystem::Create(void* arg)
{
	auto* instance = new ParticleSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

void Engine::ParticleSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	for (Scene* scene : activeScenes)
	{
		SimulateSceneParticles(scene, dt);
	}
}

namespace
{
	// 메시→파티클 변환 추적. 변환 이펙트 엔티티마다 하나이며, 리플렉션에 등록하지 않는 런타임 전용이라 씬에 저장되지 않는다.
	struct MeshToParticlesTracker
	{
		entt::entity source = entt::null;
		float elapsed = 0.0f;
		float duration = 0.0f;
	};

	// 디졸브 경계 띠의 폭(노이즈 0~1 기준). customData.y로 셰이더의 발광 띠와 같은 값을 쓴다.
	constexpr float MeshToParticlesEdgeBand = 0.05f;
	// 소스 머티리얼에서 디졸브 노이즈를 찾는 텍스처 슬롯(샘플 그래프의 Shader.TextureSample slot과 같아야 한다).
	constexpr Engine::uint32 MeshToParticlesNoiseSlot = 1;

	// 진행도 0~1을 디졸브 경계 값으로 바꾼다. 시작(-band)에는 발광 띠도 비고, 끝(1 초과)에는 노이즈 1인 픽셀까지 사라진다.
	float MeshToParticlesThreshold(float progress)
	{
		return glm::mix(-MeshToParticlesEdgeBand, 1.0f + 1e-3f, progress);
	}

	// 소스 머티리얼의 노이즈 텍스처를 CPU에서 다시 디코딩해 R 채널만 둔다. GPU 텍스처는 올린 뒤 CPU 픽셀을 버리기 때문이다.
	// PNG 등 stb가 읽는 원본만 된다. 실패하면 nullptr이고 표면 전체에서 생성한다.
	// shortcut: 변환을 시작할 때마다 파일을 디코딩한다(256² PNG는 수 ms), 자주 쓰이면 경로별 캐시를 둔다.
	std::shared_ptr<const std::vector<Engine::uint8>> LoadMeshToParticlesNoise(const Engine::StaticMeshRendererComponent& mesh, Engine::uint32& width, Engine::uint32& height)
	{
		const Engine::MaterialInterface* material = mesh.materialHandle.Get();
		if (!material) return nullptr;
		const auto& bindings = material->GetTextureBindings();
		const auto binding = std::find_if(bindings.begin(), bindings.end(), [](const Engine::MaterialTextureBinding& b) { return b.slot == MeshToParticlesNoiseSlot; });
		const Engine::Texture* texture = binding != bindings.end() ? binding->texture.Get() : nullptr;
		if (!texture) return nullptr;

		std::ifstream file(Engine::PlatformPath::ResolveUri(texture->GetPath()), std::ios::binary);
		const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (bytes.empty() || bytes.size() > static_cast<size_t>(INT_MAX)) return nullptr;
		int w = 0, h = 0, channels = 0;
		// GPU와 같은 값이 되도록 RGBA 8비트로 읽고 R만 쓴다(1채널 요청은 휘도로 바뀐다).
		stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, STBI_rgb_alpha);
		if (!pixels) return nullptr;
		auto noise = std::make_shared<std::vector<Engine::uint8>>(static_cast<size_t>(w) * h);
		for (size_t i = 0; i < noise->size(); ++i) (*noise)[i] = pixels[i * 4];
		stbi_image_free(pixels);
		width = static_cast<Engine::uint32>(w);
		height = static_cast<Engine::uint32>(h);
		return noise;
	}

	// 변환 이펙트(루트 엔티티)의 위치·회전·배율을 소스의 월드 행렬에 맞춘다. 전단(shear)은 무시한다.
	void FollowMeshToParticlesSource(Engine::TransformComponent& transform, Engine::WorldTransformComponent& worldTransform, const Engine::mat4& sourceWorld)
	{
		const Engine::vec3 axisX(sourceWorld[0]), axisY(sourceWorld[1]), axisZ(sourceWorld[2]);
		const Engine::vec3 scale(glm::length(axisX), glm::length(axisY), glm::length(axisZ));
		if (!(scale.x > 1e-6f && scale.y > 1e-6f && scale.z > 1e-6f)) return;
		const Engine::quat rotation = glm::quat_cast(glm::mat3(axisX / scale.x, axisY / scale.y, axisZ / scale.z));
		std::ignore = transform.SetLocalPosition(Engine::vec3(sourceWorld[3]));
		transform.rotation = rotation;
		std::ignore = transform.SetEulerRotation(glm::degrees(glm::eulerAngles(rotation)));
		std::ignore = transform.SetLocalScale(scale);
		Engine::TransformSystem::UpdateRootWorld(transform, worldTransform);
	}
}

entt::entity Engine::ParticleSystem::FindMeshSurfaceSource(entt::registry& world, entt::entity owner, const std::string& name)
{
	const std::wstring wideName = name.empty() ? std::wstring() : Unicode::Utf8ToWide(name);
	std::vector<entt::entity> pending{ owner };
	for (size_t visited = 0; !pending.empty() && visited < 4096; ++visited)
	{
		const entt::entity current = pending.back();
		pending.pop_back();
		if (!world.valid(current)) continue;
		if (const auto* mesh = world.try_get<StaticMeshRendererComponent>(current); mesh && mesh->meshHandle.IsValid())
		{
			const auto* nameComponent = world.try_get<NameComponent>(current);
			if (wideName.empty() || (nameComponent && nameComponent->name == wideName)) return current;
		}
		if (const auto* hierarchy = world.try_get<HierarchyComponent>(current))
			for (auto it = hierarchy->children.rbegin(); it != hierarchy->children.rend(); ++it) pending.push_back(*it);
	}
	return entt::null;
}

entt::entity Engine::ParticleSystem::StartMeshToParticles(Scene* scene, entt::entity source, const ResourceHandle<ParticleEffect>& effect, f32 duration)
{
	if (!scene || !effect.IsValid()) return entt::null;
	auto& world = scene->GetRegistry();
	auto* mesh = world.valid(source) ? world.try_get<StaticMeshRendererComponent>(source) : nullptr;
	const auto* sourceWorld = world.valid(source) ? world.try_get<WorldTransformComponent>(source) : nullptr;
	if (!mesh || !mesh->meshHandle.IsValid() || !sourceWorld) return entt::null;

	// 같은 소스의 이전 변환이 남아 있으면 디졸브 값을 두고 다투므로 지운다.
	std::vector<entt::entity> previous;
	for (auto [entity, tracker] : world.view<MeshToParticlesTracker>().each())
		if (tracker.source == source) previous.push_back(entity);
	for (const entt::entity entity : previous)
		if (auto* existing = scene->FindEntity(entity)) scene->DestroyEntity(*existing);

	Entity& created = scene->CreateEntity();
	const entt::entity vfx = created.GetEntityHandle();
	world.get_or_emplace<NameComponent>(vfx).name = L"MeshToParticles";
	auto& transform = world.get_or_emplace<TransformComponent>(vfx);
	auto& worldTransform = world.get_or_emplace<WorldTransformComponent>(vfx);
	auto& flag = world.get_or_emplace<FlagComponent>(vfx);
	flag.flags = EEntityFlag::Active | EEntityFlag::Visible;
	flag.effectiveFlags = flag.flags;
	FollowMeshToParticlesSource(transform, worldTransform, sourceWorld->worldMatrix);

	auto& effectComp = world.get_or_emplace<ParticleEffectComponent>(vfx);
	effectComp.effectHandle = effect;
	effectComp.playState = EParticlePlayState::Playing;
	if (!PrepareMeshToParticles(*mesh, effectComp))
		BAM_LOG(Warn, "Engine", "Particle", "MeshToParticles: source material has no readable noise texture in slot {}; particles spawn over the whole surface.", MeshToParticlesNoiseSlot);
	ApplyMeshToParticlesProgress(*mesh, effectComp, 0.0f);
	world.emplace<MeshToParticlesTracker>(vfx, MeshToParticlesTracker{ source, 0.0f, std::max(duration, 0.0f) });
	return vfx;
}

bool Engine::ParticleSystem::PrepareMeshToParticles(StaticMeshRendererComponent& source, ParticleEffectComponent& effect)
{
	effect.surfaceMesh = source.meshHandle;
	auto& edge = effect.surfaceEdge;
	edge.noise = LoadMeshToParticlesNoise(source, edge.width, edge.height);
	// shortcut: 머티리얼 baseColor 상수만 쓴다(텍스처·버텍스 색 무시), 텍스처 무늬가 입자에 보여야 하면 UV로 디퓨즈를 CPU 표본한다.
	const MaterialInterface* material = source.materialHandle.Get();
	edge.surfaceColor = material ? material->GetParameter<vec4>("baseColor", vec4(1.0f)) : vec4(1.0f);
	for (auto& inst : effect.instances) inst.edgePoints.clear(); // 노이즈가 바뀌면 점의 정렬 기준도 바뀐다
	return edge.IsValid();
}

void Engine::ParticleSystem::ApplyMeshToParticlesProgress(StaticMeshRendererComponent& source, ParticleEffectComponent& effect, f32 progress)
{
	effect.surfaceEdge.threshold = MeshToParticlesThreshold(std::clamp(progress, 0.0f, 1.0f));
	source.customData.x = effect.surfaceEdge.threshold;
	source.customData.y = MeshToParticlesEdgeBand;
}

void Engine::ParticleSystem::UpdateMeshToParticles(Scene* scene, f32 dt)
{
	auto& world = scene->GetRegistry();
	std::vector<entt::entity> finished;
	for (auto [entity, tracker] : world.view<MeshToParticlesTracker>().each())
	{
		auto* effectComp = world.try_get<ParticleEffectComponent>(entity);
		if (!effectComp) { finished.push_back(entity); continue; }

		auto* mesh = world.valid(tracker.source) ? world.try_get<StaticMeshRendererComponent>(tracker.source) : nullptr;
		const auto* sourceWorld = mesh ? world.try_get<WorldTransformComponent>(tracker.source) : nullptr;
		if (!mesh || !sourceWorld)
		{
			effectComp->stopEmission = true; // 소스가 사라졌으면 더 내지 않고 남은 입자만 마무리한다.
		}
		else
		{
			tracker.elapsed += dt;
			const float progress = tracker.duration > 0.0f ? std::clamp(tracker.elapsed / tracker.duration, 0.0f, 1.0f) : 1.0f;
			ApplyMeshToParticlesProgress(*mesh, *effectComp, progress);
			auto* transform = world.try_get<TransformComponent>(entity);
			auto* worldTransform = world.try_get<WorldTransformComponent>(entity);
			if (transform && worldTransform) FollowMeshToParticlesSource(*transform, *worldTransform, sourceWorld->worldMatrix);
			if (progress >= 1.0f) effectComp->stopEmission = true;
		}

		if (!effectComp->stopEmission) continue;
		const bool alive = std::any_of(effectComp->instances.begin(), effectComp->instances.end(), [](const ParticleEmitterInstance& inst) { return !inst.particles.empty(); });
		if (!alive) finished.push_back(entity);
	}
	for (const entt::entity entity : finished)
		if (auto* existing = scene->FindEntity(entity)) scene->DestroyEntity(*existing);
}

void Engine::ParticleSystem::SimulateSceneParticles(Scene* scene, f32 dt)
{
	if (!scene || dt <= 0.0f) return;
	UpdateMeshToParticles(scene, dt);

	auto view = scene->GetRegistry().view<ParticleEmitterComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, emitter, transform, flag] : view.each())
	{
		if (!IsComponentEnabled<ParticleEmitterComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		emitter.ClearEvents();
		// 최초 1회 예열(Warmup) 시뮬레이션
		if (emitter.warmupTime > 0.0f && !emitter.warmupDone && emitter.playState == EParticlePlayState::Playing)
		{
			emitter.warmupDone = true;
			const f32 step = 0.0333f;
			const f32 maxWarmup = std::min(emitter.warmupTime, 10.0f); // 최대 10초 상한 방어
			for (f32 simTime = 0.0f; simTime < maxWarmup; simTime += step)
				UpdateEmitter(scene, emitter, transform, step);
		}
		UpdateEmitter(scene, emitter, transform, dt);
	}

	// 모듈형 파티클 이펙트 컴포넌트 시뮬레이션
	auto effectView = scene->GetRegistry().view<ParticleEffectComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, effectComp, transform, flag] : effectView.each())
	{
		if (!IsComponentEnabled<ParticleEffectComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		UpdateEffectComponent(scene, effectComp, transform, dt);
	}
}

void Engine::ParticleSystem::UpdateEmitter(Scene* scene, ParticleEmitterComponent& emitter, const WorldTransformComponent& transform, f32 dt)
{
	if (emitter.playState == EParticlePlayState::Paused) return;

	// 난수 생성기 초기화
	if (!emitter.rngInitialized)
	{
		if (emitter.useFixedSeed)
			emitter.rng.seed(emitter.seed);
		else
		{
			std::random_device rd;
			emitter.rng.seed(rd());
		}
		emitter.rngInitialized = true;
	}

	// 1. 파티클 방출 (Playing 상태일 때만)
	if (emitter.playState == EParticlePlayState::Playing)
	{
		// 지속 방출 계산
		if (emitter.emissionRate > 0.0f)
		{
			emitter.emissionAccumulator += dt;
			f32 spawnInterval = 1.0f / emitter.emissionRate;
			while (emitter.emissionAccumulator >= spawnInterval && emitter.particles.size() < emitter.maxParticles)
			{
				SpawnParticle(emitter, transform);
				emitter.emissionAccumulator -= spawnInterval;
			}
		}

		// 주기적 버스트 계산
		if (emitter.burstCount > 0 && emitter.burstInterval > 0.0f)
		{
			emitter.burstTimer += dt;
			if (emitter.burstTimer >= emitter.burstInterval)
			{
				emitter.burstTimer -= emitter.burstInterval;
				uint32 spawnBurst = std::min(emitter.burstCount, emitter.maxParticles - static_cast<uint32>(emitter.particles.size()));
				for (uint32 b = 0; b < spawnBurst; ++b)
					SpawnParticle(emitter, transform);
			}
		}
	}

	// 2. 파티클 물리 적분 및 수명 갱신
	uint32 raycastChecksThisFrame = 0;
	const bool isWorld = (emitter.simulationSpace == EParticleSimulationSpace::World);
	const mat4& worldMat = transform.worldMatrix;
	const mat4 invWorldMat = isWorld ? mat4(1.0f) : glm::inverse(worldMat);

	const vec3 totalGravity = emitter.gravity + vec3(0.0f, emitter.buoyancy, 0.0f);
	const vec3 localWind = isWorld ? emitter.wind : vec3(invWorldMat * vec4(emitter.wind, 0.0f));

	for (size_t i = 0; i < emitter.particles.size();)
	{
		auto& p = emitter.particles[i];
		p.age += dt;

		// 수명 다한 입자 O(1) 삭제
		if (!p.IsAlive())
		{
			std::swap(emitter.particles[i], emitter.particles.back());
			emitter.particles.pop_back();
			continue;
		}

		// 속도 적분 (중력, 부력 및 공기 저항, 바람)
		p.velocity += totalGravity * dt;
		if (emitter.drag > 0.0f)
		{
			const vec3 relVel = localWind - p.velocity;
			p.velocity += relVel * glm::clamp(emitter.drag * dt, 0.0f, 1.0f);
		}

		// 위치 이동 및 충돌 판정
		const vec3 prevPosWorld = isWorld ? p.position : vec3(worldMat * vec4(p.position, 1.0f));
		vec3 stepVelWorld = isWorld ? p.velocity : mat3(worldMat) * p.velocity;

		// 컬 노이즈 (Turbulence 와류) 합성
		if (emitter.enableCurlNoise && emitter.curlNoiseStrength > 0.0f)
		{
			const f32 scrollTime = p.age * emitter.curlNoiseScrollSpeed;
			const vec3 samplePos = prevPosWorld + vec3(scrollTime * 0.3f, scrollTime * 0.15f, scrollTime * 0.2f);
			const vec3 curlVel = ComputeCurlNoise3D(samplePos, emitter.curlNoiseFrequency, emitter.curlNoiseStrength);
			stepVelWorld += curlVel;
		}

		vec3 nextPosWorld = prevPosWorld + stepVelWorld * dt;

		if (emitter.collisionMode != EParticleCollisionMode::None)
		{
			bool hasCollision = false;
			vec3 hitNormal(0.0f, 1.0f, 0.0f);
			vec3 hitPoint = nextPosWorld;
			f32 hitFraction = 1.0f;

			if (emitter.collisionMode == EParticleCollisionMode::FloorPlane)
			{
				const f32 floorLevel = emitter.floorHeight + emitter.collisionRadius;
				if ((prevPosWorld.y >= floorLevel && nextPosWorld.y < floorLevel) || (nextPosWorld.y < floorLevel && stepVelWorld.y < 0.0f))
				{
					hasCollision = true;
					hitNormal = vec3(0.0f, 1.0f, 0.0f);
					const f32 dy = nextPosWorld.y - prevPosWorld.y;
					hitFraction = std::abs(dy) > 0.0001f ? glm::clamp((floorLevel - prevPosWorld.y) / dy, 0.0f, 1.0f) : 0.0f;
					hitPoint = glm::mix(prevPosWorld, nextPosWorld, hitFraction);
					hitPoint.y = floorLevel;
				}
			}
			else if (emitter.collisionMode == EParticleCollisionMode::PhysicsRaycast && scene)
			{
				if (raycastChecksThisFrame < emitter.maxCollisionChecksPerFrame)
				{
					const vec3 rayDelta = nextPosWorld - prevPosWorld;
					const f32 rayDist = glm::length(rayDelta);
					if (rayDist > 0.0001f)
					{
						Ray ray(prevPosWorld, rayDelta / rayDist);
						RaycastQuery query;
						query.maxDistance = rayDist + emitter.collisionRadius;
						query.includeTrigger = false;

						SceneRaycastHit hit;
						if (PhysicsSystem::Raycast(*scene, ray, hit, query))
						{
							hasCollision = true;
							hitNormal = hit.Hit.normal;
							hitPoint = hit.Hit.point + hitNormal * emitter.collisionRadius;
							hitFraction = glm::clamp(hit.Hit.distance / rayDist, 0.0f, 1.0f);
						}
						raycastChecksThisFrame++;
					}
				}
			}

			if (hasCollision)
			{
				// 충돌 이벤트 큐에 기록 (외부 모듈/서브이미터 소비용)
				if (emitter.collisionEvents.size() < 128)
				{
					emitter.collisionEvents.push_back({ hitPoint, hitNormal, stepVelWorld, p.age });
				}

				p.bounceCount++;
				if (emitter.collisionResponse == EParticleCollisionResponse::DieOnContact)
				{
					p.age = p.lifetime;
					std::swap(emitter.particles[i], emitter.particles.back());
					emitter.particles.pop_back();
					continue;
				}
				else if (emitter.collisionResponse == EParticleCollisionResponse::Stop)
				{
					p.velocity = vec3(0.0f);
					nextPosWorld = hitPoint;
				}
				else if (emitter.collisionResponse == EParticleCollisionResponse::Bounce)
				{
					const f32 vn = glm::dot(stepVelWorld, hitNormal);
					if (vn < 0.0f)
					{
						const vec3 vt = stepVelWorld - vn * hitNormal;
						const f32 frictionFactor = glm::clamp(1.0f - emitter.friction, 0.0f, 1.0f);
						const vec3 newVt = vt * frictionFactor;
						f32 newVn = -vn * glm::clamp(emitter.restitution, 0.0f, 1.0f);

						if (newVn < emitter.minBounceSpeed)
						{
							newVn = 0.0f;
						}

						const vec3 newVelWorld = newVt + newVn * hitNormal;
						p.velocity = isWorld ? newVelWorld : vec3(invWorldMat * vec4(newVelWorld, 0.0f));

						const f32 remainingDt = dt * (1.0f - hitFraction);
						nextPosWorld = hitPoint + newVelWorld * remainingDt;
					}
					else
					{
						nextPosWorld = hitPoint;
					}
				}
				else if (emitter.collisionResponse == EParticleCollisionResponse::Slide)
				{
					const f32 vn = glm::dot(stepVelWorld, hitNormal);
					if (vn < 0.0f)
					{
						const vec3 vt = stepVelWorld - vn * hitNormal;
						const f32 frictionFactor = glm::clamp(1.0f - emitter.friction * dt, 0.0f, 1.0f);
						const vec3 newVelWorld = vt * frictionFactor;
						p.velocity = isWorld ? newVelWorld : vec3(invWorldMat * vec4(newVelWorld, 0.0f));
					}
					nextPosWorld = hitPoint;
				}
			}
		}

		p.position = isWorld ? nextPosWorld : vec3(invWorldMat * vec4(nextPosWorld, 1.0f));
		p.rotation += p.angularVelocity * dt;
		p.rotation3D += p.angularVelocity3D * dt;

		// 수명 진행에 따른 색상 및 크기 보간
		const f32 t = p.GetNormalizedAge();
		p.color = glm::mix(emitter.colorStart, emitter.colorEnd, t);
		p.size = glm::mix(emitter.sizeStart, emitter.sizeEnd, t);
		p.scale3D = vec3(p.size.x, p.size.y, (p.size.x + p.size.y) * 0.5f);

		if (emitter.alignToVelocity)
		{
			const f32 speedSq = glm::length2(p.velocity);
			if (speedSq > 0.0001f)
			{
				const f32 speed = std::sqrt(speedSq);
				p.rotation3D = ComputeVelocityAlignedEuler(p.velocity / speed);
				if (emitter.velocityStretchFactor > 0.0f)
				{
					p.scale3D.y *= (1.0f + speed * emitter.velocityStretchFactor);
				}
			}
		}

		++i;
	}
}

void Engine::ParticleSystem::SpawnParticle(ParticleEmitterComponent& emitter, const WorldTransformComponent& transform)
{
	if (emitter.particles.size() >= emitter.maxParticles) return;

	auto RandomFloat = [&](f32 minVal, f32 maxVal) -> f32
	{
		if (minVal >= maxVal) return minVal;
		std::uniform_real_distribution<f32> dist(minVal, maxVal);
		return dist(emitter.rng);
	};

	Particle p;
	p.age = 0.0f;
	p.lifetime = std::max(RandomFloat(emitter.lifetimeMin, emitter.lifetimeMax), 0.001f);
	p.size = emitter.sizeStart;
	p.scale3D = vec3(p.size.x, p.size.y, (p.size.x + p.size.y) * 0.5f);
	p.color = emitter.colorStart;
	p.rotation = RandomFloat(0.0f, glm::two_pi<f32>());
	p.angularVelocity = RandomFloat(emitter.rotationSpeedMin, emitter.rotationSpeedMax);
	p.rotation3D = vec3(RandomFloat(0.0f, glm::two_pi<f32>()), RandomFloat(0.0f, glm::two_pi<f32>()), p.rotation);
	p.angularVelocity3D = vec3(RandomFloat(emitter.rotationSpeedMin, emitter.rotationSpeedMax), RandomFloat(emitter.rotationSpeedMin, emitter.rotationSpeedMax), p.angularVelocity);
	p.bounceCount = 0;

	// 원뿔(Cone) 방향 계산
	vec3 baseDir = glm::length2(emitter.emissionDirection) > 0.0001f ? glm::normalize(emitter.emissionDirection) : vec3(0.0f, 1.0f, 0.0f);
	f32 maxAngleRad = glm::radians(glm::clamp(emitter.spreadAngleDegrees, 0.0f, 180.0f));

	vec3 up = std::abs(baseDir.y) < 0.999f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
	vec3 right = glm::normalize(glm::cross(up, baseDir));
	vec3 realUp = glm::cross(baseDir, right);

	f32 cosTheta = RandomFloat(std::cos(maxAngleRad), 1.0f);
	f32 sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
	f32 phi = RandomFloat(0.0f, glm::two_pi<f32>());

	vec3 coneDir = right * (sinTheta * std::cos(phi)) + realUp * (sinTheta * std::sin(phi)) + baseDir * cosTheta;
	f32 speed = RandomFloat(emitter.initialSpeedMin, emitter.initialSpeedMax);

	// 시뮬레이션 공간 분기
	if (emitter.simulationSpace == EParticleSimulationSpace::World)
	{
		mat3 worldRot = mat3(transform.worldMatrix);
		p.position = vec3(transform.worldMatrix[3]);
		p.velocity = (worldRot * coneDir) * speed;
	}
	else
	{
		p.position = vec3(0.0f);
		p.velocity = coneDir * speed;
	}

	emitter.particles.push_back(p);
}

static bool PrepareParticleEdgePoints(const Engine::ParticleEmitterData& emitterData, Engine::ParticleEmitterInstance& inst);

void Engine::ParticleSystem::UpdateEffectComponent(Scene* scene, ParticleEffectComponent& effectComp, const WorldTransformComponent& transform, f32 dt)
{
	if (effectComp.playState == EParticlePlayState::Paused || effectComp.playState == EParticlePlayState::Stopped) return;
	ParticleEffect* effect = effectComp.effectHandle.Get();
	if (!effect) return;

	const auto& emitters = effect->GetEmitters();
	if (emitters.empty()) return;

	const f32 effectiveDt = dt * std::max(effectComp.playRate, 0.0f);
	if (!std::isfinite(effectiveDt) || effectiveDt <= 0.0f) return;

	// 인스턴스 배열 크기 동기화
	if (effectComp.instances.size() != emitters.size())
	{
		effectComp.instances.resize(emitters.size());
	}

	const mat4& worldMat = transform.worldMatrix;
	const f32 effectDuration = effect->GetPlaybackDuration();
	const auto emissionDelta = [&](const ParticleEmitterData& data, const ParticleEmitterInstance& instance)
	{
		if (effectComp.stopEmission) return 0.0f;
		const f64 start = std::isfinite(data.emissionStartTime) ? std::max(0.0f, data.emissionStartTime) : 0.0;
		const bool bounded = std::isfinite(data.emissionDuration) && data.emissionDuration > 0.0f;
		if (start == 0.0 && !bounded && effectDuration <= 0.0f) return effectiveDt;
		f64 end = bounded ? start + data.emissionDuration : instance.elapsedTime;
		if (effectDuration > 0.0f) end = std::min(end, static_cast<f64>(effectDuration));
		const f64 stepStart = instance.elapsedTime - effectiveDt;
		return static_cast<f32>(std::max(0.0, std::min(end, instance.elapsedTime) - std::max(start, stepStart)));
	};

	// 1단계: 지속(Continuous) 방출 및 물리/수명 적분
	for (size_t eIdx = 0; eIdx < emitters.size(); ++eIdx)
	{
		const auto& emitterData = emitters[eIdx];
		auto& inst = effectComp.instances[eIdx];
		inst.ClearEvents();
		inst.surfaceMeshOverride = effectComp.surfaceMesh.Get();
		inst.surfaceEdge = effectComp.surfaceEdge.IsValid() ? &effectComp.surfaceEdge : nullptr;
		inst.elapsedTime += effectiveDt;

		if (!emitterData.enabled) continue;

		// RNG 초기화
		if (!inst.rngInitialized)
		{
			const uint32 seed = effectComp.previewSeed ? *effectComp.previewSeed : std::random_device{}();
			inst.rng.seed(seed + static_cast<uint32>(eIdx * 997));
			inst.rngInitialized = true;
		}

		// 메시→파티클 변환: 방출률 대신 이번 갱신에 경계가 지나간 표면 점을 모두 내보낸다. 넓게 사라지면 많이, 조금 사라지면 적게 나오고
		// 디졸브가 끝나면 maxParticles개를 다 낸다. 방출 시간·방출률·버스트·stopEmission은 쓰지 않는다.
		const bool edgeMode = inst.surfaceEdge && emitterData.spawnShape == EParticleSpawnShape::MeshSurface;
		if (edgeMode && PrepareParticleEdgePoints(emitterData, inst))
		{
			const f32 threshold = inst.surfaceEdge->threshold;
			const auto below = [](const std::pair<f32, MeshSurfaceSample>& point, f32 value) { return point.first < value; };
			const size_t passed = std::lower_bound(inst.edgePoints.begin(), inst.edgePoints.end(), threshold, below) - inst.edgePoints.begin();
			inst.edgeCursor = std::min(inst.edgeCursor, passed); // 경계가 되돌아가면(되감기) 거기서부터 다시 낸다
			for (; inst.edgeCursor < passed; ++inst.edgeCursor)
				SpawnEffectParticle(emitterData, inst, transform, nullptr, nullptr, nullptr, &inst.edgePoints[inst.edgeCursor].second);
		}

		// 지속 방출 (Continuous 모드일 때)
		const float emitDt = emissionDelta(emitterData, inst);
		if (!edgeMode && emitDt > 0.0f && emitterData.triggerMode == EParticleEmitterTrigger::Continuous)
		{
			if (emitterData.emissionRate > 0.0f)
			{
				inst.emissionAccumulator += emitDt;
				f32 spawnInterval = 1.0f / emitterData.emissionRate;
				while (inst.emissionAccumulator >= spawnInterval && inst.particles.size() < emitterData.maxParticles)
				{
					SpawnEffectParticle(emitterData, inst, transform);
					inst.emissionAccumulator -= spawnInterval;
				}
			}

			if (emitterData.burstCount > 0 && emitterData.burstInterval > 0.0f)
			{
				inst.burstTimer += emitDt;
				if (inst.burstTimer >= emitterData.burstInterval)
				{
					inst.burstTimer -= emitterData.burstInterval;
					uint32 spawnBurst = std::min(emitterData.burstCount, emitterData.maxParticles - static_cast<uint32>(inst.particles.size()));
					for (uint32 b = 0; b < spawnBurst; ++b)
						SpawnEffectParticle(emitterData, inst, transform);
				}
			}
		}

		// 물리 적분 및 수명 갱신
		const bool isWorld = (emitterData.simulationSpace == EParticleSimulationSpace::World);
		const mat4 invWorldMat = isWorld ? mat4(1.0f) : glm::inverse(worldMat);
		const vec3 totalGravity = emitterData.gravity + vec3(0.0f, emitterData.buoyancy, 0.0f);
		const vec3 localWind = isWorld ? emitterData.wind : vec3(invWorldMat * vec4(emitterData.wind, 0.0f));

		for (size_t i = 0; i < inst.particles.size();)
		{
			auto& p = inst.particles[i];
			p.age += effectiveDt;

			if (!p.IsAlive())
			{
				std::swap(inst.particles[i], inst.particles.back());
				inst.particles.pop_back();
				continue;
			}

			p.velocity += totalGravity * effectiveDt;
			if (emitterData.drag > 0.0f)
			{
				const vec3 relVel = localWind - p.velocity;
				p.velocity += relVel * glm::clamp(emitterData.drag * effectiveDt, 0.0f, 1.0f);
			}

			const vec3 prevPosWorld = isWorld ? p.position : vec3(worldMat * vec4(p.position, 1.0f));
			vec3 stepVelWorld = isWorld ? p.velocity : mat3(worldMat) * p.velocity;

			if (emitterData.enableCurlNoise && emitterData.curlNoiseStrength > 0.0f)
			{
				const f32 scrollTime = p.age * emitterData.curlNoiseScrollSpeed;
				const vec3 samplePos = prevPosWorld + vec3(scrollTime * 0.3f, scrollTime * 0.15f, scrollTime * 0.2f);
				const vec3 curlVel = ComputeCurlNoise3D(samplePos, emitterData.curlNoiseFrequency, emitterData.curlNoiseStrength);
				stepVelWorld += curlVel;
			}

			vec3 nextPosWorld = prevPosWorld + stepVelWorld * effectiveDt;

			// 충돌 판정
			if (emitterData.collisionMode != EParticleCollisionMode::None)
			{
				bool hasCollision = false;
				vec3 hitNormal(0.0f, 1.0f, 0.0f);
				vec3 hitPoint = nextPosWorld;
				f32 hitFraction = 1.0f;

				if (emitterData.collisionMode == EParticleCollisionMode::FloorPlane)
				{
					const f32 floorLevel = emitterData.floorHeight + emitterData.collisionRadius;
					if ((prevPosWorld.y >= floorLevel && nextPosWorld.y < floorLevel) || (nextPosWorld.y < floorLevel && stepVelWorld.y < 0.0f))
					{
						hasCollision = true;
						hitNormal = vec3(0.0f, 1.0f, 0.0f);
						const f32 dy = nextPosWorld.y - prevPosWorld.y;
						hitFraction = std::abs(dy) > 0.0001f ? glm::clamp((floorLevel - prevPosWorld.y) / dy, 0.0f, 1.0f) : 0.0f;
						hitPoint = glm::mix(prevPosWorld, nextPosWorld, hitFraction);
						hitPoint.y = floorLevel;
					}
				}
				else if (emitterData.collisionMode == EParticleCollisionMode::PhysicsRaycast && scene)
				{
					const vec3 rayDelta = nextPosWorld - prevPosWorld;
					const f32 rayDist = glm::length(rayDelta);
					if (rayDist > 0.0001f)
					{
						Ray ray(prevPosWorld, rayDelta / rayDist);
						RaycastQuery query;
						query.maxDistance = rayDist + emitterData.collisionRadius;
						query.includeTrigger = false;

						SceneRaycastHit hit;
						if (PhysicsSystem::Raycast(*scene, ray, hit, query))
						{
							hasCollision = true;
							hitNormal = hit.Hit.normal;
							hitPoint = hit.Hit.point + hitNormal * emitterData.collisionRadius;
							hitFraction = glm::clamp(hit.Hit.distance / rayDist, 0.0f, 1.0f);
						}
					}
				}

				if (hasCollision)
				{
					if (inst.collisionEvents.size() < 128)
					{
						inst.collisionEvents.push_back({ hitPoint, hitNormal, stepVelWorld, p.age });
					}

					p.bounceCount++;
					if (emitterData.collisionResponse == EParticleCollisionResponse::DieOnContact)
					{
						p.age = p.lifetime;
						std::swap(inst.particles[i], inst.particles.back());
						inst.particles.pop_back();
						continue;
					}
					else if (emitterData.collisionResponse == EParticleCollisionResponse::Stop)
					{
						p.velocity = vec3(0.0f);
						nextPosWorld = hitPoint;
					}
					else if (emitterData.collisionResponse == EParticleCollisionResponse::Bounce)
					{
						const f32 vn = glm::dot(stepVelWorld, hitNormal);
						if (vn < 0.0f)
						{
							const vec3 vt = stepVelWorld - vn * hitNormal;
							const f32 frictionFactor = glm::clamp(1.0f - emitterData.friction, 0.0f, 1.0f);
							const vec3 newVt = vt * frictionFactor;
							f32 newVn = -vn * glm::clamp(emitterData.restitution, 0.0f, 1.0f);
							if (newVn < emitterData.minBounceSpeed) newVn = 0.0f;

							const vec3 newVelWorld = newVt + newVn * hitNormal;
							p.velocity = isWorld ? newVelWorld : vec3(invWorldMat * vec4(newVelWorld, 0.0f));

							const f32 remainingDt = effectiveDt * (1.0f - hitFraction);
							nextPosWorld = hitPoint + newVelWorld * remainingDt;
						}
						else
						{
							nextPosWorld = hitPoint;
						}
					}
					else if (emitterData.collisionResponse == EParticleCollisionResponse::Slide)
					{
						const f32 vn = glm::dot(stepVelWorld, hitNormal);
						if (vn < 0.0f)
						{
							const vec3 vt = stepVelWorld - vn * hitNormal;
							const f32 frictionFactor = glm::clamp(1.0f - emitterData.friction * effectiveDt, 0.0f, 1.0f);
							const vec3 newVelWorld = vt * frictionFactor;
							p.velocity = isWorld ? newVelWorld : vec3(invWorldMat * vec4(newVelWorld, 0.0f));
						}
						nextPosWorld = hitPoint;
					}
				}
			}

			p.position = isWorld ? nextPosWorld : vec3(invWorldMat * vec4(nextPosWorld, 1.0f));
			p.rotation += p.angularVelocity * effectiveDt;
			p.rotation3D += p.angularVelocity3D * effectiveDt;

			const f32 t = p.GetNormalizedAge();
			p.color = emitterData.EvaluateColor(t) * p.tint;
			p.size = emitterData.EvaluateSize(t);
			p.scale3D = vec3(p.size.x, p.size.y, (p.size.x + p.size.y) * 0.5f);

			if (emitterData.alignToVelocity)
			{
				const f32 speedSq = glm::length2(p.velocity);
				if (speedSq > 0.0001f)
				{
					const f32 speed = std::sqrt(speedSq);
					p.rotation3D = ComputeVelocityAlignedEuler(p.velocity / speed);
					if (emitterData.velocityStretchFactor > 0.0f)
					{
						p.scale3D.y *= (1.0f + speed * emitterData.velocityStretchFactor);
					}
				}
			}

			++i;
		}
	}

	// 2단계: 부모-자식 이벤트 체이닝 (Event Triggered Spawning)
	for (size_t eIdx = 0; eIdx < emitters.size(); ++eIdx)
	{
		const auto& emitterData = emitters[eIdx];
		auto& inst = effectComp.instances[eIdx];
		if (!emitterData.enabled) continue;

		if (emissionDelta(emitterData, inst) > 0.0f && emitterData.triggerMode == EParticleEmitterTrigger::OnParentCollision)
		{
			const int32 pIdx = emitterData.parentEmitterIndex;
			if (pIdx >= 0 && pIdx < static_cast<int32>(emitters.size()) && pIdx != static_cast<int32>(eIdx))
			{
				const auto& parentEvents = effectComp.instances[pIdx].collisionEvents;
				for (const auto& ev : parentEvents)
				{
					const uint32 burst = emitterData.triggerBurstCount;
					vec3 inheritedVel(0.0f);
					if (emitterData.inheritParentVelocity)
						inheritedVel = ev.velocity * emitterData.inheritVelocityRatio;

					for (uint32 b = 0; b < burst; ++b)
					{
						if (inst.particles.size() >= emitterData.maxParticles) break;
						SpawnEffectParticle(emitterData, inst, transform, &ev.hitPosition, emitterData.alignToSurfaceNormal ? &ev.hitNormal : nullptr, &inheritedVel);
					}
				}
			}
		}
	}
}

// MeshSurface 형상의 샘플러를 돌려준다. 메시가 없거나 아직 상주하지 않았으면 nullptr이고 다음 스폰에 다시 시도한다.
// 상주했는데 만들지 못한 메시(원본 없음, 삼각형 아님)는 같은 버전에서 다시 만들지 않는다.
static const Engine::MeshSurfaceSampler* ResolveParticleSurfaceSampler(const Engine::ParticleEmitterData& emitterData, Engine::ParticleEmitterInstance& inst)
{
	const Engine::Mesh* mesh = inst.surfaceMeshOverride ? inst.surfaceMeshOverride : emitterData.spawnSurfaceMesh.Get();
	if (!mesh || !mesh->IsResident())
		return nullptr;
	const auto version = mesh->GetGeometryVersion();
	if (inst.surfaceMesh != mesh || inst.surfaceGeometryVersion != version)
	{
		inst.surfaceMesh = mesh;
		inst.surfaceGeometryVersion = version;
		inst.surfaceSampler.BuildFromMesh(*mesh);
		inst.edgePoints.clear();
	}
	return inst.surfaceSampler.IsValid() ? &inst.surfaceSampler : nullptr;
}

// 경계 방출용 표면 점을 maxParticles개 뽑아 노이즈 오름차순으로 정렬해 둔다. 이미 있으면 그대로 쓴다.
// 샘플러가 아직 없으면 false이고 다음 갱신에 다시 시도한다.
static bool PrepareParticleEdgePoints(const Engine::ParticleEmitterData& emitterData, Engine::ParticleEmitterInstance& inst)
{
	const Engine::MeshSurfaceSampler* sampler = ResolveParticleSurfaceSampler(emitterData, inst);
	if (!sampler) return false;
	if (!inst.edgePoints.empty()) return true;

	std::uniform_real_distribution<Engine::f32> random(0.0f, 1.0f);
	Engine::MeshSurfaceSample sample;
	inst.edgePoints.reserve(emitterData.maxParticles);
	for (Engine::uint32 i = 0; i < emitterData.maxParticles; ++i)
		if (sampler->Sample(random(inst.rng), random(inst.rng), random(inst.rng), sample))
			inst.edgePoints.emplace_back(inst.surfaceEdge->Noise(sample.uv), sample);
	std::sort(inst.edgePoints.begin(), inst.edgePoints.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	inst.edgeCursor = 0;
	return !inst.edgePoints.empty();
}

// Spline 형상의 거리 표를 돌려준다. 제어점이 올바르지 않으면 nullptr. 제어점은 최대 64개라 매 스폰 비교해도 싸다.
static const Engine::SplineDistanceTable* ResolveParticleSplineTable(const Engine::ParticleEmitterData& emitterData, Engine::ParticleEmitterInstance& inst)
{
	const auto& points = emitterData.spawnSplinePoints;
	const bool closed = emitterData.spawnSplineClosed;
	if (points.size() < 2 || points.size() > Engine::SplineComponent::MaxControlPoints || (closed && points.size() < 3))
		return nullptr;

	bool same = inst.splineClosed == closed && inst.splinePoints.size() == points.size();
	for (size_t i = 0; same && i < points.size(); ++i)
		same = inst.splinePoints[i] == points[i].Position;
	if (!same)
	{
		inst.splinePoints.resize(points.size());
		for (size_t i = 0; i < points.size(); ++i)
			inst.splinePoints[i] = points[i].Position;
		inst.splineClosed = closed;
		inst.splineValid = inst.splineTable.Build(inst.splinePoints, closed, mat4(1.0f));
	}
	return inst.splineValid ? &inst.splineTable : nullptr;
}

void Engine::ParticleSystem::SpawnEffectParticle(const ParticleEmitterData& emitterData, ParticleEmitterInstance& inst, const WorldTransformComponent& transform, const vec3* overridePos, const vec3* overrideDir, const vec3* inheritedVel, const MeshSurfaceSample* surfaceSample)
{
	if (inst.particles.size() >= emitterData.maxParticles) return;

	auto RandomFloat = [&](f32 minVal, f32 maxVal) -> f32
	{
		if (minVal >= maxVal) return minVal;
		std::uniform_real_distribution<f32> dist(minVal, maxVal);
		return dist(inst.rng);
	};

	Particle p;
	p.age = 0.0f;
	p.lifetime = std::max(RandomFloat(emitterData.lifetimeMin, emitterData.lifetimeMax), 0.001f);
	p.size = emitterData.EvaluateSize(0.0f);
	p.scale3D = vec3(p.size.x, p.size.y, (p.size.x + p.size.y) * 0.5f);
	p.color = emitterData.EvaluateColor(0.0f);
	p.rotation = RandomFloat(0.0f, glm::two_pi<f32>());
	p.angularVelocity = RandomFloat(emitterData.rotationSpeedMin, emitterData.rotationSpeedMax);
	p.rotation3D = vec3(RandomFloat(0.0f, glm::two_pi<f32>()), RandomFloat(0.0f, glm::two_pi<f32>()), p.rotation);
	p.angularVelocity3D = vec3(RandomFloat(emitterData.rotationSpeedMin, emitterData.rotationSpeedMax), RandomFloat(emitterData.rotationSpeedMin, emitterData.rotationSpeedMax), p.angularVelocity);
	p.bounceCount = 0;

	// 메시 표면 형상: 난수 3개를 이 형상에서만 쓰므로 다른 형상의 난수 순서는 바뀌지 않는다.
	// 메시가 아직 준비되지 않았거나 샘플러를 만들 수 없으면 이미터 원점에서 생성한다.
	MeshSurfaceSample surface;
	bool hasSurface = false;
	if (surfaceSample)
	{
		surface = *surfaceSample;
		hasSurface = true;
		p.tint = inst.surfaceEdge ? inst.surfaceEdge->surfaceColor : vec4(1.0f);
		p.color *= p.tint;
	}
	else if (emitterData.spawnShape == EParticleSpawnShape::MeshSurface && !overridePos)
	{
		// 경계 방출 중에는 점을 edgePoints에서만 받는다. 다른 경로(버스트·트리거)로는 내지 않는다.
		if (inst.surfaceEdge) return;
		if (const MeshSurfaceSampler* sampler = ResolveParticleSurfaceSampler(emitterData, inst))
			hasSurface = sampler->Sample(RandomFloat(0.0f, 1.0f), RandomFloat(0.0f, 1.0f), RandomFloat(0.0f, 1.0f), surface);
	}

	// 원뿔 방향 계산
	vec3 baseDir = overrideDir ? *overrideDir : emitterData.direction;
	if (hasSurface && emitterData.spawnAlignToSurfaceNormal) baseDir = surface.normal;
	if (glm::length2(baseDir) < 0.0001f) baseDir = vec3(0.0f, 1.0f, 0.0f);
	baseDir = glm::normalize(baseDir);

	f32 maxAngleRad = glm::radians(glm::clamp(emitterData.spreadAngleDegrees, 0.0f, 180.0f));

	vec3 up = std::abs(baseDir.y) < 0.999f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
	vec3 right = glm::normalize(glm::cross(up, baseDir));
	vec3 realUp = glm::cross(baseDir, right);

	f32 cosTheta = RandomFloat(std::cos(maxAngleRad), 1.0f);
	f32 sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
	f32 phi = RandomFloat(0.0f, glm::two_pi<f32>());

	vec3 coneDir = right * (sinTheta * std::cos(phi)) + realUp * (sinTheta * std::sin(phi)) + baseDir * cosTheta;
	f32 speed = RandomFloat(emitterData.speedMin, emitterData.speedMax);
	vec3 velWorld = coneDir * speed;
	if (inheritedVel) velWorld += *inheritedVel;

	const bool isWorld = (emitterData.simulationSpace == EParticleSimulationSpace::World);
	const mat4& worldMat = transform.worldMatrix;
	const mat4 invWorldMat = isWorld ? mat4(1.0f) : glm::inverse(worldMat);

	if (overridePos)
	{
		const vec3 spawnPosWorld = *overridePos + (overrideDir ? (*overrideDir * (emitterData.collisionRadius * 1.2f)) : vec3(0.0f));
		p.position = isWorld ? spawnPosWorld : vec3(invWorldMat * vec4(spawnPosWorld, 1.0f));
		p.velocity = isWorld ? velWorld : vec3(invWorldMat * vec4(velWorld, 0.0f));
	}
	else
	{
		// 형상은 이미터 로컬 오프셋만 정한다. Cone은 난수를 쓰지 않아 기존 이펙트의 난수 순서가 바뀌지 않는다.
		vec3 shapeOffset = hasSurface ? surface.position : vec3(0.0f);
		if (emitterData.spawnShape == EParticleSpawnShape::Sphere)
		{
			const f32 z = RandomFloat(-1.0f, 1.0f);
			const f32 angle = RandomFloat(0.0f, glm::two_pi<f32>());
			const f32 ring = std::sqrt(std::max(0.0f, 1.0f - z * z));
			const f32 radius = std::max(emitterData.spawnShapeRadius, 0.0f) * std::cbrt(RandomFloat(0.0f, 1.0f)); // 부피 균일
			shapeOffset = vec3(ring * std::cos(angle), ring * std::sin(angle), z) * radius;
		}
		else if (emitterData.spawnShape == EParticleSpawnShape::Box)
		{
			const vec3 e = glm::max(emitterData.spawnShapeExtents, vec3(0.0f));
			shapeOffset = vec3(RandomFloat(-e.x, e.x), RandomFloat(-e.y, e.y), RandomFloat(-e.z, e.z));
		}
		else if (emitterData.spawnShape == EParticleSpawnShape::Spline)
		{
			// 거리 균등: 곡선 길이에서 거리를 고르고 표로 매개변수로 바꾼다. 실패하면 원점.
			if (const SplineDistanceTable* table = ResolveParticleSplineTable(emitterData, inst))
			{
				f64 parameter = 0.0;
				SplineSample sample;
				if (table->TryGetParameter((f64)RandomFloat(0.0f, 1.0f) * table->GetLength(), parameter) &&
					SplineCurve::Evaluate(inst.splinePoints, inst.splineClosed, parameter, sample))
					shapeOffset = sample.Position;
			}
		}

		if (isWorld)
		{
			mat3 worldRot = mat3(worldMat);
			p.position = vec3(worldMat * vec4(shapeOffset, 1.0f));
			p.velocity = (worldRot * coneDir) * speed;
			if (inheritedVel) p.velocity += *inheritedVel;
		}
		else
		{
			p.position = shapeOffset;
			p.velocity = coneDir * speed;
			if (inheritedVel) p.velocity += vec3(invWorldMat * vec4(*inheritedVel, 0.0f));
		}
	}

	inst.particles.push_back(p);
}

void Engine::ParticleSystem::SubmitSceneParticles(Scene* scene, const CameraBuffer& cameraBuffer, uint32 targetPassId)
{
	if (!scene) return;

	auto& renderer = Renderer::Get();
	const auto* renderPass = RenderPassManager::Get().GetRenderPassByID(targetPassId);
	if (!renderPass || !renderPass->IsEnabled()) return;

	const EBlendMode acceptedBlendModes = VFXPassHelper::ResolveEffectiveAcceptedBlendModes(renderPass);

	auto& resourceManager = ResourceManager::Get();
	Mesh* defaultQuadMesh = resourceManager.GetResourceHandle<Mesh>(L"QuadMesh").Get();
	Texture* defaultTexture = resourceManager.GetResourceHandle<Texture>(L"Resources/Texture/Particle_SoftCircle.png").Get();
	if (!defaultTexture)
		defaultTexture = resourceManager.GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png").Get();
	MaterialInterface* defaultMaterial = resourceManager.GetResourceHandle<MaterialInterface>(L"Resources/Material/ParticleMaterial_AlphaBlend.bammat.json").Get();
	if (!defaultMaterial)
		defaultMaterial = resourceManager.GetResourceHandle<MaterialInterface>(L"Resources/Material/SpriteMaterial.bammat.json").Get();

	const vec3 camRight = glm::normalize(vec3(cameraBuffer.invViewMatrix[0]));
	const vec3 camUp = glm::normalize(vec3(cameraBuffer.invViewMatrix[1]));
	const vec3 camForward = glm::normalize(vec3(cameraBuffer.invViewMatrix[2]));

	// 1. 단일 Emitter 컴포넌트 순회 제출
	auto view = scene->GetRegistry().view<ParticleEmitterComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, emitter, transform, flag] : view.each())
	{
		if (!IsComponentEnabled<ParticleEmitterComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		if (emitter.particles.empty()) continue;

		Mesh* customMesh = emitter.meshHandle.Get();
		MaterialInterface* material = emitter.materialHandle.Get() ? emitter.materialHandle.Get() : defaultMaterial;
		if (!material) continue;
		if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

		const uint32 pickingId = PickingManager::Get().RegisterPickingEntity<ParticleEmitterComponent>(scene, entity);
		const bool isWorldSpace = (emitter.simulationSpace == EParticleSimulationSpace::World);

		if (customMesh)
		{
			if (!customMesh->GetIndexBuffer()) continue;
			const BoundingBox localBounds(customMesh->GetMin(), customMesh->GetMax());

			for (const auto& p : emitter.particles)
			{
				const mat4 worldMatrix = BuildParticleMeshWorldMatrix(p, emitter.alignToVelocity, isWorldSpace, transform.worldMatrix);
				StaticDrawCommand command;
				command.mesh = customMesh;
				command.material = material;
				command.worldMatrix = worldMatrix;
				BoundingBox worldBounds;
				if (localBounds.TryTransformToAABB(worldMatrix, worldBounds))
					command.worldBounds = worldBounds;
				command.pickingId = pickingId;

				renderer.SubmitStatic(command, targetPassId);
			}
			continue;
		}

		Mesh* mesh = defaultQuadMesh;
		Texture* texture = emitter.textureHandle.Get() ? emitter.textureHandle.Get() : defaultTexture;

		if (!mesh || !texture) continue;
		if (!texture->GetRHITexture() || !mesh->GetIndexBuffer()) continue;

		for (const auto& p : emitter.particles)
		{
			const vec3 worldPos = isWorldSpace ? p.position : vec3(transform.worldMatrix * vec4(p.position, 1.0f));

			const f32 cosR = std::cos(p.rotation);
			const f32 sinR = std::sin(p.rotation);
			const f32 halfW = p.size.x * 0.5f;
			const f32 halfH = p.size.y * 0.5f;

			mat4 worldMatrix(1.0f);
			if (emitter.billboardMode == ESpriteBillboardMode::None)
			{
				const vec3 axisX = vec3(cosR, sinR, 0.0f) * halfW;
				const vec3 axisY = vec3(-sinR, cosR, 0.0f) * halfH;
				worldMatrix[0] = vec4(axisX, 0.0f);
				worldMatrix[1] = vec4(axisY, 0.0f);
				worldMatrix[2] = vec4(0.0f, 0.0f, 1.0f, 0.0f);
				worldMatrix[3] = vec4(worldPos, 1.0f);
			}
			else
			{
				const vec3 axisX = (camRight * cosR + camUp * sinR) * halfW;
				const vec3 axisY = (-camRight * sinR + camUp * cosR) * halfH;
				worldMatrix[0] = vec4(axisX, 0.0f);
				worldMatrix[1] = vec4(axisY, 0.0f);
				worldMatrix[2] = vec4(camForward, 0.0f);
				worldMatrix[3] = vec4(worldPos, 1.0f);
			}

			vec4 uvTransform = vec4(0.0f, 0.0f, 1.0f, 1.0f);
			if (emitter.subUVColumns > 1 || emitter.subUVRows > 1)
			{
				const uint32 totalFrames = emitter.subUVColumns * emitter.subUVRows;
				const f32 normAge = p.GetNormalizedAge();
				const f32 cycledAge = std::fmod(normAge * (std::max)(1.0f, emitter.subUVCycles), 1.0f);
				const uint32 frameIndex = (std::min)(static_cast<uint32>(cycledAge * totalFrames), totalFrames - 1);
				const uint32 col = frameIndex % emitter.subUVColumns;
				const uint32 row = frameIndex / emitter.subUVColumns;
				const f32 uSize = 1.0f / static_cast<f32>(emitter.subUVColumns);
				const f32 vSize = 1.0f / static_cast<f32>(emitter.subUVRows);
				uvTransform = vec4(col * uSize, row * vSize, uSize, vSize);
			}

			SpriteDrawCommand command;
			command.mesh = mesh;
			command.texture = texture;
			command.material = material;
			command.color = p.color;
			command.uvTransform = uvTransform;
			command.worldMatrix = worldMatrix;
			command.pickingId = pickingId;

			renderer.SubmitSprite(command, targetPassId);
		}
	}

	// 2. 모듈형 파티클 이펙트 컴포넌트 순회 제출
	auto effectView = scene->GetRegistry().view<ParticleEffectComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, effectComp, transform, flag] : effectView.each())
	{
		if (!IsComponentEnabled<ParticleEffectComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		ParticleEffect* effect = effectComp.effectHandle.Get();
		if (!effect) continue;

		const auto& emitters = effect->GetEmitters();
		const uint32 pickingId = PickingManager::Get().RegisterPickingEntity<ParticleEffectComponent>(scene, entity);

		for (size_t eIdx = 0; eIdx < emitters.size() && eIdx < effectComp.instances.size(); ++eIdx)
		{
			const auto& emitterData = emitters[eIdx];
			const auto& inst = effectComp.instances[eIdx];
			if (!emitterData.enabled || inst.particles.empty()) continue;

			Mesh* customMesh = emitterData.meshHandle.Get();
			MaterialInterface* material = emitterData.materialHandle.Get() ? emitterData.materialHandle.Get() : defaultMaterial;
			if (!material) continue;
			if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

			const bool isWorldSpace = (emitterData.simulationSpace == EParticleSimulationSpace::World);

			if (customMesh)
			{
				if (!customMesh->GetIndexBuffer()) continue;
				const BoundingBox localBounds(customMesh->GetMin(), customMesh->GetMax());

				for (const auto& p : inst.particles)
				{
					const mat4 worldMatrix = BuildParticleMeshWorldMatrix(p, emitterData.alignToVelocity, isWorldSpace, transform.worldMatrix);
					StaticDrawCommand command;
					command.mesh = customMesh;
					command.material = material;
					command.worldMatrix = worldMatrix;
					BoundingBox worldBounds;
					if (localBounds.TryTransformToAABB(worldMatrix, worldBounds))
						command.worldBounds = worldBounds;
					command.pickingId = pickingId;

					renderer.SubmitStatic(command, targetPassId);
				}
				continue;
			}

			Mesh* mesh = defaultQuadMesh;
			Texture* texture = emitterData.textureHandle.Get() ? emitterData.textureHandle.Get() : defaultTexture;

			if (!mesh || !texture) continue;
			if (!texture->GetRHITexture() || !mesh->GetIndexBuffer()) continue;

			for (const auto& p : inst.particles)
			{
				const vec3 worldPos = isWorldSpace ? p.position : vec3(transform.worldMatrix * vec4(p.position, 1.0f));

				mat4 worldMatrix(1.0f);
				if (emitterData.alignToSurfaceDisk)
				{
					const f32 halfW = p.size.x * 0.5f;
					const f32 halfH = p.size.y * 0.5f;
					worldMatrix[0] = vec4(halfW, 0.0f, 0.0f, 0.0f);
					worldMatrix[1] = vec4(0.0f, 0.0f, halfH, 0.0f);
					worldMatrix[2] = vec4(0.0f, 1.0f, 0.0f, 0.0f);
					worldMatrix[3] = vec4(worldPos + vec3(0.0f, 0.015f, 0.0f), 1.0f);
				}
				else
				{
					f32 rotation = p.rotation;
					if (emitterData.alignToVelocity && emitterData.billboardMode != ESpriteBillboardMode::None)
					{
						const vec3 velocity = isWorldSpace ? p.velocity : vec3(transform.worldMatrix * vec4(p.velocity, 0.0f));
						const vec2 projected{ glm::dot(velocity, camRight), glm::dot(velocity, camUp) };
						if (glm::dot(projected, projected) > 1e-4f)
							rotation = std::atan2(projected.y, projected.x);
					}
					const f32 cosR = std::cos(rotation);
					const f32 sinR = std::sin(rotation);
					const f32 halfW = p.size.x * 0.5f;
					const f32 halfH = p.size.y * 0.5f;

					if (emitterData.billboardMode == ESpriteBillboardMode::None)
					{
						const vec3 axisX = vec3(cosR, sinR, 0.0f) * halfW;
						const vec3 axisY = vec3(-sinR, cosR, 0.0f) * halfH;
						worldMatrix[0] = vec4(axisX, 0.0f);
						worldMatrix[1] = vec4(axisY, 0.0f);
						worldMatrix[2] = vec4(0.0f, 0.0f, 1.0f, 0.0f);
						worldMatrix[3] = vec4(worldPos, 1.0f);
					}
					else
					{
						const vec3 axisX = (camRight * cosR + camUp * sinR) * halfW;
						const vec3 axisY = (-camRight * sinR + camUp * cosR) * halfH;
						worldMatrix[0] = vec4(axisX, 0.0f);
						worldMatrix[1] = vec4(axisY, 0.0f);
						worldMatrix[2] = vec4(camForward, 0.0f);
						worldMatrix[3] = vec4(worldPos, 1.0f);
					}
				}

				vec4 uvTransform = vec4(0.0f, 0.0f, 1.0f, 1.0f);
				if (emitterData.subUVColumns > 1 || emitterData.subUVRows > 1)
				{
					const uint32 totalFrames = emitterData.subUVColumns * emitterData.subUVRows;
					const f32 normAge = p.GetNormalizedAge();
					const f32 cycledAge = std::fmod(normAge * (std::max)(1.0f, emitterData.subUVCycles), 1.0f);
					const uint32 frameIndex = (std::min)(static_cast<uint32>(cycledAge * totalFrames), totalFrames - 1);
					const uint32 col = frameIndex % emitterData.subUVColumns;
					const uint32 row = frameIndex / emitterData.subUVColumns;
					const f32 uSize = 1.0f / static_cast<f32>(emitterData.subUVColumns);
					const f32 vSize = 1.0f / static_cast<f32>(emitterData.subUVRows);
					uvTransform = vec4(col * uSize, row * vSize, uSize, vSize);
				}

				SpriteDrawCommand command;
				command.mesh = mesh;
				command.texture = texture;
				command.material = material;
				command.color = p.color;
				command.uvTransform = uvTransform;
				command.worldMatrix = worldMatrix;
				command.pickingId = pickingId;

				renderer.SubmitSprite(command, targetPassId);
			}
		}
	}

	// 3. 복합 비주얼 이펙트(CompositeVFXComponent) 내의 파티클 트랙 순회 제출
	auto vfxView = scene->GetRegistry().view<CompositeVFXComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, vfxComp, transform, flag] : vfxView.each())
	{
		if (!IsComponentEnabled<CompositeVFXComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		CompositeEffect* effect = vfxComp.effectHandle.Get();
		if (!effect) continue;

		const auto& pTracks = effect->GetParticleTracks();
		const uint32 pickingId = PickingManager::Get().RegisterPickingEntity<CompositeVFXComponent>(scene, entity);

		for (size_t tIdx = 0; tIdx < pTracks.size() && tIdx < vfxComp.particleRuntimes.size(); ++tIdx)
		{
			const auto& track = pTracks[tIdx];
			const auto& rt = vfxComp.particleRuntimes[tIdx];
			if (!track.enabled || track.isMuted) continue;

			ParticleEffect* subEffect = track.effectHandle.Get();
			if (!subEffect) continue;

			const auto& emitters = subEffect->GetEmitters();
			const mat4 trackLocalMat = glm::translate(mat4(1.0f), track.localPosition) *
				glm::mat4_cast(glm::quat(glm::radians(track.localRotation))) *
				glm::scale(mat4(1.0f), track.localScale);
			const mat4 trackWorldMat = transform.worldMatrix * trackLocalMat;

			for (size_t eIdx = 0; eIdx < emitters.size() && eIdx < rt.emitterInstances.size(); ++eIdx)
			{
				const auto& emitterData = emitters[eIdx];
				const auto& inst = rt.emitterInstances[eIdx];
				if (!emitterData.enabled || inst.particles.empty()) continue;

				Mesh* customMesh = emitterData.meshHandle.Get();
				MaterialInterface* material = emitterData.materialHandle.Get() ? emitterData.materialHandle.Get() : defaultMaterial;
				if (!material) continue;
				if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

				const bool isWorldSpace = (emitterData.simulationSpace == EParticleSimulationSpace::World);

				if (customMesh)
				{
					if (!customMesh->GetIndexBuffer()) continue;
					const BoundingBox localBounds(customMesh->GetMin(), customMesh->GetMax());

					for (const auto& p : inst.particles)
					{
						const mat4 worldMatrix = BuildParticleMeshWorldMatrix(p, emitterData.alignToVelocity, isWorldSpace, trackWorldMat);
						StaticDrawCommand command;
						command.mesh = customMesh;
						command.material = material;
						command.worldMatrix = worldMatrix;
						BoundingBox worldBounds;
						if (localBounds.TryTransformToAABB(worldMatrix, worldBounds))
							command.worldBounds = worldBounds;
						command.pickingId = pickingId;

						renderer.SubmitStatic(command, targetPassId);
					}
					continue;
				}

				Mesh* mesh = defaultQuadMesh;
				Texture* texture = emitterData.textureHandle.Get() ? emitterData.textureHandle.Get() : defaultTexture;

				if (!mesh || !texture) continue;
				if (!texture->GetRHITexture() || !mesh->GetIndexBuffer()) continue;

				for (const auto& p : inst.particles)
				{
					const vec3 worldPos = isWorldSpace ? p.position : vec3(trackWorldMat * vec4(p.position, 1.0f));

					mat4 worldMatrix(1.0f);
					if (emitterData.alignToSurfaceDisk)
					{
						const f32 halfW = p.size.x * 0.5f;
						const f32 halfH = p.size.y * 0.5f;
						worldMatrix[0] = vec4(halfW, 0.0f, 0.0f, 0.0f);
						worldMatrix[1] = vec4(0.0f, 0.0f, halfH, 0.0f);
						worldMatrix[2] = vec4(0.0f, 1.0f, 0.0f, 0.0f);
						worldMatrix[3] = vec4(worldPos + vec3(0.0f, 0.015f, 0.0f), 1.0f);
					}
					else
					{
						const f32 cosR = std::cos(p.rotation);
						const f32 sinR = std::sin(p.rotation);
						const f32 halfW = p.size.x * 0.5f;
						const f32 halfH = p.size.y * 0.5f;

						if (emitterData.billboardMode == ESpriteBillboardMode::None)
						{
							const vec3 axisX = vec3(cosR, sinR, 0.0f) * halfW;
							const vec3 axisY = vec3(-sinR, cosR, 0.0f) * halfH;
							worldMatrix[0] = vec4(axisX, 0.0f);
							worldMatrix[1] = vec4(axisY, 0.0f);
							worldMatrix[2] = vec4(0.0f, 0.0f, 1.0f, 0.0f);
							worldMatrix[3] = vec4(worldPos, 1.0f);
						}
						else
						{
							const vec3 axisX = (camRight * cosR + camUp * sinR) * halfW;
							const vec3 axisY = (-camRight * sinR + camUp * cosR) * halfH;
							worldMatrix[0] = vec4(axisX, 0.0f);
							worldMatrix[1] = vec4(axisY, 0.0f);
							worldMatrix[2] = vec4(camForward, 0.0f);
							worldMatrix[3] = vec4(worldPos, 1.0f);
						}
					}

					vec4 uvTransform = vec4(0.0f, 0.0f, 1.0f, 1.0f);
					if (emitterData.subUVColumns > 1 || emitterData.subUVRows > 1)
					{
						const uint32 totalFrames = emitterData.subUVColumns * emitterData.subUVRows;
						const f32 normAge = p.GetNormalizedAge();
						const f32 cycledAge = std::fmod(normAge * (std::max)(1.0f, emitterData.subUVCycles), 1.0f);
						const uint32 frameIndex = (std::min)(static_cast<uint32>(cycledAge * totalFrames), totalFrames - 1);
						const uint32 col = frameIndex % emitterData.subUVColumns;
						const uint32 row = frameIndex / emitterData.subUVColumns;
						const f32 uSize = 1.0f / static_cast<f32>(emitterData.subUVColumns);
						const f32 vSize = 1.0f / static_cast<f32>(emitterData.subUVRows);
						uvTransform = vec4(col * uSize, row * vSize, uSize, vSize);
					}

					SpriteDrawCommand command;
					command.mesh = mesh;
					command.texture = texture;
					command.material = material;
					command.color = p.color;
					command.uvTransform = uvTransform;
					command.worldMatrix = worldMatrix;
					command.pickingId = pickingId;

					renderer.SubmitSprite(command, targetPassId);
				}
			}
		}
	}
}

void Engine::ParticleSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	const auto targets = VFXPassHelper::CollectVFXViewportTargets();
	if (targets.empty()) return;

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;
		for (const auto& target : targets)
		{
			SubmitSceneParticles(scene, target.cameraBuffer, target.renderPass->GetID());
		}
	}
}
