#include "ParticleSystem.h"
#include "VFXPassHelper.h"
#include "ComponentEnable.h"
#include "ParticleEmitterComponent.h"
#include "ParticleEffectComponent.h"
#include "CompositeVFXComponent.h"
#include "ParticleEffect.h"
#include "CompositeEffect.h"
#include "WorldComponents.h"
#include "ResourceManager.h"
#include "Renderer.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RenderPass.h"
#include "RenderPassManager.h"
#include "Mesh.h"
#include "StaticMeshRendererComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "AnimatorComponent.h"
#include "AnimationSceneQuery.h"
#include "NameComponent.h"
#include "HierarchyComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Unicode.h"
#include "PlatformPath.h"
#include "Logger.h"
#include <stb_image.h>
#include <cfloat>
#include <chrono>
#include <utility>
#include <climits>
#include <cstring>
#include <fstream>
#include <iterator>
#include <tuple>
#include <unordered_map>
#include "SplineCurve.h"
#include "GameplayFeedbackService.h"
#include "EventBindingSystem.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "PickingManager.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <optional>

namespace
{
	vec3 ReadParticleSceneWind(const Engine::Scene* scene)
	{
		if (!scene) return vec3(0.0f);
		const vec4 wind = Engine::ReadSceneWindMotion(Engine::FindSceneWind(scene->GetRegistry()));
		return vec3(wind.x, 0.0f, wind.y) * (wind.z * wind.w);
	}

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

namespace
{
	// 규모 예산(SetScaleBudget). 0이면 제한 없음.
	// CPU 입자 예산은 직전 OnUpdate에서 센 입자 수로 판정한다(한 프레임 늦게 멈추므로 상한을 조금 넘을 수 있다).
	Engine::uint32 s_MaxCpuParticles = 0;
	Engine::f32 s_SimulationDistance = 0.0f;
	Engine::uint64 s_CpuParticlesCounted = 0;
	bool s_CpuBudgetExceeded = false;
	std::chrono::steady_clock::time_point s_CpuBudgetCheckedAt{};
	// 판정은 OnUpdate가 매 프레임 갱신한다. OnUpdate가 돌지 않으면(에디터 편집 중) 0.5초 뒤 판정을 버려 미리보기 방출을 막지 않는다.
	bool IsCpuBudgetExceeded()
	{
		return s_CpuBudgetExceeded && std::chrono::steady_clock::now() - s_CpuBudgetCheckedAt < std::chrono::milliseconds(500);
	}
}

Engine::ComponentAccessDesc Engine::ParticleSystem::GetAccessDesc() const
{
	return ComponentAccessDesc{}
		.Read<FlagComponent>()
		.Read<HierarchyComponent>()
		.Read<WorldTransformComponent>()
		.Write<ParticleEmitterComponent>()
		.Write<ParticleEffectComponent>()
		.Write<TransformComponent>()
		.AllowParallel(false);
}

void Engine::ParticleSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	// 직전 프레임에 센 CPU 입자(단일 이미터, 파티클 이펙트, 복합 VFX 트랙)로 이번 프레임의 예산을 정한다.
	s_CpuBudgetExceeded = s_MaxCpuParticles > 0 && s_CpuParticlesCounted >= s_MaxCpuParticles;
	s_CpuBudgetCheckedAt = std::chrono::steady_clock::now();
	s_CpuParticlesCounted = 0;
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
		entt::entity follow = entt::null; // 위치를 따라갈 엔티티. 스킨드면 본 행렬의 기준인 애니메이터 엔티티
		float elapsed = 0.0f;
		float hold = 0.0f; // 교체 뒤 멈춰 있는 시간
		float duration = 0.0f; // 그 뒤 노이즈 순서로 모두 풀리는 데 걸리는 시간
	};

	// 소스 엔티티의 메시·머티리얼(정적 또는 스킨드). 없으면 false.
	bool ResolveMeshToParticlesSource(entt::registry& world, entt::entity source, Engine::ResourceHandle<Engine::Mesh>& mesh, Engine::MaterialInterface*& material)
	{
		if (!world.valid(source)) return false;
		if (const auto* staticMesh = world.try_get<Engine::StaticMeshRendererComponent>(source); staticMesh && staticMesh->meshHandle.IsValid())
		{
			mesh = staticMesh->meshHandle;
			material = staticMesh->materialHandle.Get();
			return true;
		}
		if (const auto* skinned = world.try_get<Engine::SkinnedMeshRendererComponent>(source); skinned && skinned->meshHandle.IsValid())
		{
			mesh = skinned->meshHandle;
			material = skinned->materialHandle.Get();
			return true;
		}
		return false;
	}

	// ConsumeFrameStats가 돌려줄 누적값과, 범위를 벗어날 때 경과 시간을 더하는 타이머.
	Engine::ParticleSystem::FrameStats s_FrameStats;
	struct ParticleTimer
	{
		Engine::f64& total;
		std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		~ParticleTimer() { total += std::chrono::duration<Engine::f64, std::milli>(std::chrono::steady_clock::now() - start).count(); }
	};

	// 메시→파티클 예산(SetMeshToParticlesBudget). 0이면 제한 없음.
	Engine::uint32 s_MeshToParticlesMaxParticles = 0;
	Engine::uint32 s_MeshToParticlesMaxConcurrent = 0;

	// 디졸브 경계 띠의 폭(노이즈 0~1 기준). customData.y로 셰이더의 발광 띠와 같은 값을 쓴다.
	constexpr float MeshToParticlesEdgeBand = 0.05f;
	// 소스 머티리얼에서 디졸브 노이즈를 찾는 텍스처 슬롯(샘플 그래프의 Shader.TextureSample slot과 같아야 한다).
	constexpr Engine::uint32 MeshToParticlesNoiseSlot = 1;

	// 진행도 0~1을 디졸브 경계 값으로 바꾼다. 시작(-band)에는 발광 띠도 비고, 끝(1 초과)에는 노이즈 1인 픽셀까지 사라진다.
	float MeshToParticlesThreshold(float progress)
	{
		return glm::mix(-MeshToParticlesEdgeBand, 1.0f + 1e-3f, progress);
	}

	// 텍스처 원본 파일을 CPU에서 다시 디코딩해 RGBA 8비트로 둔다. GPU 텍스처는 올린 뒤 CPU 픽셀을 버리기 때문이다.
	// PNG 등 stb가 읽는 원본만 된다(DDS 등은 nullptr).
	// shortcut: 변환을 준비할 때마다 파일을 디코딩한다(2048² PNG는 수십 ms), 자주 쓰이면 경로별 캐시를 둔다.
	std::shared_ptr<std::vector<Engine::uint8>> LoadTextureRGBA(const Engine::Texture* texture, Engine::uint32& width, Engine::uint32& height)
	{
		if (!texture) return nullptr;
		std::ifstream file(Engine::PlatformPath::ResolveUri(texture->GetPath()), std::ios::binary);
		const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (bytes.empty() || bytes.size() > static_cast<size_t>(INT_MAX)) return nullptr;
		int w = 0, h = 0, channels = 0;
		stbi_uc* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, STBI_rgb_alpha);
		if (!pixels) return nullptr;
		auto rgba = std::make_shared<std::vector<Engine::uint8>>(pixels, pixels + static_cast<size_t>(w) * h * 4);
		stbi_image_free(pixels);
		width = static_cast<Engine::uint32>(w);
		height = static_cast<Engine::uint32>(h);
		return rgba;
	}

	// 머티리얼 슬롯의 텍스처 핸들(없으면 빈 핸들)
	Engine::ResourceHandle<Engine::Texture> FindMaterialTexture(const Engine::MaterialInterface* material, Engine::uint32 slot)
	{
		if (!material) return {};
		const auto& bindings = material->GetTextureBindings();
		const auto binding = std::find_if(bindings.begin(), bindings.end(), [slot](const Engine::MaterialTextureBinding& b) { return b.slot == slot; });
		return binding != bindings.end() ? binding->texture : Engine::ResourceHandle<Engine::Texture>();
	}

	// 노이즈 텍스처의 R 채널(1채널로 읽으면 휘도로 바뀌므로 RGBA에서 R만 뽑는다). 실패하면 nullptr이고 UV 해시를 순서로 쓴다.
	std::shared_ptr<const std::vector<Engine::uint8>> LoadMeshToParticlesNoise(const Engine::Texture* texture, Engine::uint32& width, Engine::uint32& height)
	{
		const auto rgba = LoadTextureRGBA(texture, width, height);
		if (!rgba) return nullptr;
		auto noise = std::make_shared<std::vector<Engine::uint8>>(static_cast<size_t>(width) * height);
		for (size_t i = 0; i < noise->size(); ++i) (*noise)[i] = (*rgba)[i * 4];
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

	bool HasCustomParticleMesh(const Engine::ResourceHandle<Engine::Mesh>& handle)
	{
		if (!handle.IsValid()) return false;
		const auto* mesh = handle.Get();
		return mesh && mesh->GetKey() != L"QuadMesh";
	}

	// GPU 경로(gpuParticleSpawnCS + gbufferGpuParticleVS)가 이 이미터를 돌릴 수 있는가. 셰이더에 없는 기능을 쓰면 CPU로 둔다.
	// edgeMode = 메시→파티클 변환 중인 MeshSurface 이미터. 그중 즉시 교체(hold)만 GPU로 돈다.
	bool CanSimulateOnGpu(const Engine::ParticleEmitterData& emitterData, bool edgeMode, bool hold)
	{
		using namespace Engine;
		if (!emitterData.gpuSimulation || HasCustomParticleMesh(emitterData.meshHandle)) return false;
		if (emitterData.triggerMode != EParticleEmitterTrigger::Continuous || emitterData.spawnShape == EParticleSpawnShape::Spline) return false;
		if (edgeMode && !hold) return false;
		if (!edgeMode && emitterData.emissionRate > 0.0f && emitterData.burstCount > 0) return false; // 방출률과 버스트를 함께 쓰면 태어나는 시각을 칸 번호로 풀 수 없다
		// 물리 레이캐스트는 CPU만 한다. 바닥 평면·화면 깊이는 Compute가 CPU와 같은 응답식으로 처리한다.
		if (emitterData.collisionMode == EParticleCollisionMode::PhysicsRaycast) return false;
		return Renderer::IsCreated() && Renderer::Get().SupportsGpuParticles();
	}

	// GPU 표면 표(gpuParticleSpawnCS의 g_Surface). 메시마다 한 번 만들어 지오메트리 버전이 바뀔 때까지 쓴다.
	struct GpuSurfaceTable
	{
		std::shared_ptr<Engine::RHIBuffer> buffer;
		Engine::f32 area = 0.0f;
		Engine::uint64 version = 0;
	};
	// shortcut: 메시 주소로 캐시하고 지우지 않는다(메시 수만큼 남는다), 메시가 자주 바뀌면 리소스 해제 때 지운다.
	std::unordered_map<const Engine::Mesh*, GpuSurfaceTable> s_GpuSurfaceTables;

	// 헤더(삼각형 수, 정점 간격 바이트, 전체 면적, 0) → 정규화 누적 면적 → 삼각형마다 정점 3개(위치·법선·UV, 스킨드면 본 번호·가중치).
	// 바인드 포즈 그대로다(스키닝은 셰이더가 한다). 면적 0 삼각형은 뺀다. 20만 개를 넘으면 CPU 샘플러처럼 일정 간격으로 건너뛴다.
	const GpuSurfaceTable* GetGpuSurfaceTable(const Engine::Mesh& mesh)
	{
		using namespace Engine;
		if (!mesh.IsResident() || mesh.GetTopology() != ETopology::TriangleList) return nullptr;
		GpuSurfaceTable& cached = s_GpuSurfaceTables[&mesh];
		if (cached.buffer && cached.version == mesh.GetGeometryVersion()) return &cached;

		const uint32 vertexCount = mesh.GetVertexCount();
		const vector<uint8>& positionRaw = mesh.GetRawStreamData(EMeshStream::Position);
		if (vertexCount == 0 || positionRaw.size() < static_cast<size_t>(vertexCount) * sizeof(VertexPosition)) return nullptr;
		const vector<uint8>& materialRaw = mesh.GetRawStreamData(EMeshStream::Material);
		const vector<uint8>& skinRaw = mesh.GetRawStreamData(EMeshStream::SkinData);
		const bool hasMaterial = materialRaw.size() >= static_cast<size_t>(vertexCount) * sizeof(VertexMaterial);
		const bool skinned = skinRaw.size() >= static_cast<size_t>(vertexCount) * sizeof(VertexSkinData);
		std::vector<uint32> indices;
		if (!MeshSurfaceSampler::ReadIndices(mesh, indices) || indices.size() < 3) return nullptr;
		const auto position = [&](uint32 i) { vec3 p; std::memcpy(&p, positionRaw.data() + static_cast<size_t>(i) * sizeof(VertexPosition), sizeof(vec3)); return p; };

		constexpr uint32 MaxTriangles = 200000;
		const uint32 triangleCount = static_cast<uint32>(indices.size() / 3);
		const uint32 step = triangleCount > MaxTriangles ? (triangleCount + MaxTriangles - 1) / MaxTriangles : 1;
		std::vector<uint32> kept;
		std::vector<f64> cumulative;
		f64 total = 0.0;
		for (uint32 t = 0; t < triangleCount; t += step)
		{
			const uint32 i0 = indices[t * 3], i1 = indices[t * 3 + 1], i2 = indices[t * 3 + 2];
			if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) return nullptr;
			const f32 doubleArea = glm::length(glm::cross(position(i1) - position(i0), position(i2) - position(i0)));
			if (!(doubleArea > 1e-12f)) continue;
			total += 0.5 * doubleArea;
			kept.push_back(t);
			cumulative.push_back(total);
		}
		if (kept.empty()) return nullptr;

		const uint32 strideWords = skinned ? 16u : 8u;
		const uint32 count = static_cast<uint32>(kept.size());
		std::vector<uint32> words(4 + count + static_cast<size_t>(count) * 3 * strideWords, 0u);
		const f32 area = static_cast<f32>(total);
		words[0] = count;
		words[1] = strideWords * 4u;
		std::memcpy(&words[2], &area, 4);
		for (uint32 k = 0; k < count; ++k)
		{
			const f32 normalized = static_cast<f32>(cumulative[k] / total);
			std::memcpy(&words[4 + k], &normalized, 4);
			for (uint32 c = 0; c < 3; ++c)
			{
				const uint32 vertex = indices[kept[k] * 3 + c];
				uint32* out = &words[4 + count + (static_cast<size_t>(k) * 3 + c) * strideWords];
				std::memcpy(out, positionRaw.data() + static_cast<size_t>(vertex) * sizeof(VertexPosition), sizeof(vec3));
				if (hasMaterial)
				{
					VertexMaterial material;
					std::memcpy(&material, materialRaw.data() + static_cast<size_t>(vertex) * sizeof(VertexMaterial), sizeof(VertexMaterial));
					std::memcpy(out + 3, &material.normal, sizeof(vec3)); // 법선이 없으면 0이고 셰이더가 면 법선을 쓴다
					std::memcpy(out + 6, &material.texCoord, sizeof(vec2));
				}
				if (skinned)
				{
					VertexSkinData skin;
					std::memcpy(&skin, skinRaw.data() + static_cast<size_t>(vertex) * sizeof(VertexSkinData), sizeof(VertexSkinData));
					std::memcpy(out + 8, &skin.boneIDs, sizeof(glm::uvec4));
					std::memcpy(out + 12, &skin.weights, sizeof(vec4));
				}
			}
		}

		RHI* rhi = Renderer::Get().GetRHI();
		RHIBuffer* buffer = rhi ? rhi->CreateBuffer(words.data(), static_cast<uint32>(words.size() * sizeof(uint32)), sizeof(uint32), ERHIBufferType::Structured) : nullptr;
		if (!buffer) return nullptr;
		cached.buffer.reset(buffer, [](RHIBuffer* resource) { Safe_Release(resource); });
		cached.area = area;
		cached.version = mesh.GetGeometryVersion();
		return &cached;
	}

	// CPU 표면 이미터가 처음 돌 때 노이즈·알베도 원본을 디코딩한다(GPU 이미터는 텍스처를 그대로 읽으므로 디코딩하지 않는다).
	void EnsureCpuSurfaceTextures(Engine::ParticleSurfaceEdgeFilter& edge)
	{
		if (edge.cpuTexturesLoaded) return;
		edge.cpuTexturesLoaded = true; // 디코딩할 수 없는 형식(DDS 등)이어도 매 프레임 다시 시도하지 않는다
		edge.noise = LoadMeshToParticlesNoise(edge.noiseTexture.Get(), edge.width, edge.height);
		edge.albedo = LoadTextureRGBA(edge.albedoTexture.Get(), edge.albedoWidth, edge.albedoHeight);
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
		ResourceHandle<Mesh> mesh;
		MaterialInterface* material = nullptr;
		if (ResolveMeshToParticlesSource(world, current, mesh, material))
		{
			const auto* nameComponent = world.try_get<NameComponent>(current);
			if (wideName.empty() || (nameComponent && nameComponent->name == wideName)) return current;
		}
		if (const auto* hierarchy = world.try_get<HierarchyComponent>(current))
			for (auto it = hierarchy->children.rbegin(); it != hierarchy->children.rend(); ++it) pending.push_back(*it);
	}
	return entt::null;
}

void Engine::ParticleSystem::SetMeshToParticlesBudget(uint32 maxParticles, uint32 maxConcurrent)
{
	s_MeshToParticlesMaxParticles = maxParticles;
	s_MeshToParticlesMaxConcurrent = maxConcurrent;
}

Engine::uint32 Engine::ParticleSystem::GetMeshToParticlesMaxParticles()
{
	return s_MeshToParticlesMaxParticles;
}

void Engine::ParticleSystem::SetScaleBudget(uint32 maxCpuParticles, f32 simulationDistance)
{
	s_MaxCpuParticles = maxCpuParticles;
	s_SimulationDistance = std::max(0.0f, simulationDistance);
}

bool Engine::ParticleSystem::IsBeyondSimulationDistance(const vec3& worldPosition)
{
	if (s_SimulationDistance <= 0.0f || !Renderer::IsCreated()) return false;
	const f32 limitSq = s_SimulationDistance * s_SimulationDistance;
	bool anyCamera = false;
	for (const auto& viewport : Renderer::Get().GetActiveViewportCameras())
	{
		if (!viewport.hasCamera) continue;
		anyCamera = true;
		if (glm::distance2(viewport.cameraBuffer.cameraPosition, worldPosition) <= limitSq) return false;
	}
	return anyCamera; // 카메라가 없으면(헤드리스 등) 멈추지 않는다
}

entt::entity Engine::ParticleSystem::StartMeshToParticles(Scene* scene, entt::entity source, const ResourceHandle<ParticleEffect>& effect, const MeshToParticlesSettings& settings)
{
	if (!scene || !effect.IsValid()) return entt::null;
	auto& world = scene->GetRegistry();
	ResourceHandle<Mesh> mesh;
	MaterialInterface* material = nullptr;
	if (!ResolveMeshToParticlesSource(world, source, mesh, material)) return entt::null;

	// 스킨드 메시는 교체 순간의 본 행렬로 표면을 만들고, 정점이 놓인 애니메이터 엔티티 공간을 따라간다(렌더러와 같은 규칙).
	const bool skinned = !world.all_of<StaticMeshRendererComponent>(source) || !world.get<StaticMeshRendererComponent>(source).meshHandle.IsValid();
	entt::entity follow = source;
	std::shared_ptr<const std::vector<mat4>> skinPose;
	if (skinned)
	{
		const entt::entity animatorEntity = FindAnimatorEntityInAncestors(world, source);
		const auto* animator = animatorEntity != entt::null ? TryGetEnabledComponent<AnimatorComponent>(world, animatorEntity) : nullptr;
		if (animator && !animator->finalBoneMatrices.empty())
		{
			skinPose = std::make_shared<const std::vector<mat4>>(animator->finalBoneMatrices);
			follow = animatorEntity;
		}
	}
	const auto* sourceWorld = world.try_get<WorldTransformComponent>(follow);
	if (!sourceWorld) return entt::null;

	// 같은 소스의 이전 변환이 남아 있으면 디졸브 값을 두고 다투므로 지운다.
	std::vector<entt::entity> previous;
	for (auto [entity, tracker] : world.view<MeshToParticlesTracker>().each())
		if (tracker.source == source) previous.push_back(entity);
	for (const entt::entity entity : previous)
		if (const Entity existing = scene->FindEntity(entity)) (void)scene->DestroyEntity(existing);
	// shortcut: 동시 수가 차면 새 변환을 거절한다(입자를 나눠 주지 않는다), 거절이 눈에 띄면 남은 예산으로 입자 수를 줄여 시작한다.
	if (s_MeshToParticlesMaxConcurrent > 0 && world.view<MeshToParticlesTracker>().size() >= s_MeshToParticlesMaxConcurrent)
	{
		BAM_LOG(Warn, "Engine", "Particle", "MeshToParticles: {} conversions already running (project budget); the new one is skipped.", s_MeshToParticlesMaxConcurrent);
		return entt::null;
	}

	const Entity created = scene->CreateEntity();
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
	if (!PrepareMeshToParticles(mesh, material, effectComp))
		BAM_LOG(Warn, "Engine", "Particle", "MeshToParticles: source material has no readable noise texture in slot {}; the release order is a UV hash.", MeshToParticlesNoiseSlot);
	// 즉시 교체: 메시를 바로 숨기고 표면 입자를 전부 만들어 hold초 멈춰 둔 뒤 duration초에 걸쳐 노이즈 순서로 날린다.
	auto& edge = effectComp.surfaceEdge;
	edge.hold = true;
	edge.skinPose = std::move(skinPose);
	edge.colorBlendTime = std::max(settings.colorBlendTime, 0.0f);
	edge.releaseHold = std::max(settings.holdTime, 0.0f);
	edge.releaseDuration = std::max(settings.duration, 0.0f);
	edge.autoSize = std::max(settings.autoSize, 0.0f);
	edge.maxPoints = s_MeshToParticlesMaxParticles;
	ApplyMeshToParticlesProgress(effectComp, 0.0f);
	edge.started = true;
	if (skinned) detail::SetComponentEnabled<SkinnedMeshRendererComponent>(world, source, false);
	else detail::SetComponentEnabled<StaticMeshRendererComponent>(world, source, false);
	world.emplace<MeshToParticlesTracker>(vfx, MeshToParticlesTracker{ source, follow, 0.0f, std::max(settings.holdTime, 0.0f), std::max(settings.duration, 0.0f) });
	return vfx;
}

bool Engine::ParticleSystem::PrepareMeshToParticles(const ResourceHandle<Mesh>& mesh, const MaterialInterface* material, ParticleEffectComponent& effect)
{
	effect.surfaceMesh = mesh;
	auto& edge = effect.surfaceEdge;
	// 표면 색 = baseColor × 디퓨즈(슬롯 0) 텍셀. 버텍스 색과 그래프가 계산한 색은 반영하지 않는다.
	// CPU 디코딩은 CPU 이미터가 처음 돌 때 한다(EnsureCpuSurfaceTextures). GPU 이미터는 이 텍스처를 그대로 읽는다.
	edge.noiseTexture = FindMaterialTexture(material, MeshToParticlesNoiseSlot);
	edge.albedoTexture = FindMaterialTexture(material, 0);
	edge.surfaceColor = material ? material->GetParameter<vec4>("baseColor", vec4(1.0f)) : vec4(1.0f);
	edge.noise.reset();
	edge.albedo.reset();
	edge.cpuTexturesLoaded = false;
	for (auto& inst : effect.instances) inst.edgePoints.clear(); // 노이즈가 바뀌면 점의 정렬 기준도 바뀐다
	return edge.noiseTexture.IsValid();
}

Engine::ResourceHandle<Engine::Mesh> Engine::ParticleSystem::CreateFragmentMesh(const Mesh& source, const ParticleSurfaceEdgeFilter& sourceEdge)
{
	ParticleSurfaceEdgeFilter edge = sourceEdge; // 노이즈를 아직 디코딩하지 않았으면 여기서 한다(공유 포인터 복사라 가볍다)
	EnsureCpuSurfaceTextures(edge);
	if (!source.IsResident() || source.GetTopology() != ETopology::TriangleList) return {};
	const vector<uint8>& positionRaw = source.GetRawStreamData(EMeshStream::Position);
	const vector<uint8>& materialRaw = source.GetRawStreamData(EMeshStream::Material);
	const uint32 vertexCount = source.GetVertexCount();
	if (vertexCount == 0 || positionRaw.size() < static_cast<size_t>(vertexCount) * sizeof(VertexPosition) ||
		materialRaw.size() < static_cast<size_t>(vertexCount) * sizeof(VertexMaterial)) return {};

	// 출발 순서가 노이즈로 정해지므로 원본 키와 노이즈 내용(FNV-1a)으로 캐시한다.
	// shortcut: 만든 조각 메시를 지우지 않는다(원본·노이즈 조합마다 하나), 조합이 많아지면 참조가 끝날 때 DestroyResource한다.
	uint64 hash = 1469598103934665603ull;
	if (edge.IsValid())
		for (const uint8 value : *edge.noise) hash = (hash ^ value) * 1099511628211ull;
	auto& resourceManager = ResourceManager::Get();
	const wstring key = L"__MeshFragment/" + source.GetKey() + L"/" + std::to_wstring(hash);
	if (auto cached = resourceManager.GetResourceHandle<Mesh>(key); cached.IsValid()) return cached;

	std::vector<uint32> indices;
	if (!MeshSurfaceSampler::ReadIndices(source, indices) || indices.size() < 3) return {};
	const size_t triangleCount = indices.size() / 3;
	std::vector<VertexPosition> positions(triangleCount * 3);
	std::vector<VertexMaterial> materials(triangleCount * 3);
	std::mt19937 rng(0x5EED);
	std::uniform_real_distribution<f32> random(0.0f, 1.0f);
	vec3 minBound(FLT_MAX), maxBound(-FLT_MAX);
	for (size_t t = 0; t < triangleCount; ++t)
	{
		vec3 normalSum(0.0f);
		vec2 uvSum(0.0f);
		for (size_t k = 0; k < 3; ++k)
		{
			const uint32 index = indices[t * 3 + k];
			if (index >= vertexCount) return {};
			std::memcpy(&positions[t * 3 + k], positionRaw.data() + static_cast<size_t>(index) * sizeof(VertexPosition), sizeof(VertexPosition));
			std::memcpy(&materials[t * 3 + k], materialRaw.data() + static_cast<size_t>(index) * sizeof(VertexMaterial), sizeof(VertexMaterial));
			normalSum += materials[t * 3 + k].normal;
			uvSum += materials[t * 3 + k].texCoord;
			minBound = glm::min(minBound, positions[t * 3 + k].position);
			maxBound = glm::max(maxBound, positions[t * 3 + k].position);
		}
		// 정점 법선 합은 감기 방향과 무관하게 바깥을 향한다. 법선이 없으면 면 법선으로 대신한다.
		if (glm::length2(normalSum) < 1e-12f)
			normalSum = glm::cross(positions[t * 3 + 1].position - positions[t * 3].position, positions[t * 3 + 2].position - positions[t * 3].position);
		// 거의 위·아래를 향한 면은 수평 방향이 불안정하므로 무작위 방위로 둔다.
		const f32 horizontal = glm::length(vec2(normalSum.x, normalSum.z));
		const f32 azimuth = horizontal > 0.2f * glm::length(normalSum) ? std::atan2(normalSum.z, normalSum.x) : random(rng) * glm::two_pi<f32>();
		const f32 order = edge.IsValid() ? edge.Noise(uvSum / 3.0f) : random(rng);
		for (size_t k = 0; k < 3; ++k)
			materials[t * 3 + k].texCoord1 = vec2(order, azimuth);
	}

	std::vector<uint32> fragmentIndices(triangleCount * 3);
	for (uint32 i = 0; i < fragmentIndices.size(); ++i) fragmentIndices[i] = i;
	// 조각이 날아가도 컬링되지 않게 경계 상자를 키운다.
	// shortcut: 이동 거리는 머티리얼 그래프가 정해 CPU가 모른다, 가장 긴 변의 2배 + 1을 더한다. 잘려 보이면 이 여유를 늘린다.
	const vec3 extent = maxBound - minBound;
	const f32 padding = std::max({ extent.x, extent.y, extent.z }) * 2.0f + 1.0f;

	MeshCreateDesc desc = {};
	desc.Streams[(uint32)EMeshStream::Position] = { positions.data(), static_cast<uint32>(positions.size()), sizeof(VertexPosition) };
	desc.Streams[(uint32)EMeshStream::Material] = { materials.data(), static_cast<uint32>(materials.size()), sizeof(VertexMaterial) };
	desc.IndexData = fragmentIndices.data();
	desc.IndexCount = static_cast<uint32>(fragmentIndices.size());
	desc.IndexStride = sizeof(uint32);
	desc.BoundingBoxMin = minBound - vec3(padding);
	desc.BoundingBoxMax = maxBound + vec3(padding);
	Mesh* mesh = Mesh::Create(&desc);
	return mesh ? resourceManager.AddResource<Mesh>(key, mesh) : ResourceHandle<Mesh>();
}

void Engine::ParticleSystem::ApplyMeshToParticlesProgress(ParticleEffectComponent& effect, f32 progress, vec4* sourceCustomData)
{
	effect.surfaceEdge.threshold = MeshToParticlesThreshold(std::clamp(progress, 0.0f, 1.0f));
	effect.surfaceEdge.started = progress > 0.0f;
	if (!sourceCustomData) return;
	sourceCustomData->x = effect.surfaceEdge.threshold;
	sourceCustomData->y = MeshToParticlesEdgeBand;
}

void Engine::ParticleSystem::UpdateMeshToParticles(Scene* scene, f32 dt)
{
	auto& world = scene->GetRegistry();
	std::vector<entt::entity> finished;
	for (auto [entity, tracker] : world.view<MeshToParticlesTracker>().each())
	{
		auto* effectComp = world.try_get<ParticleEffectComponent>(entity);
		if (!effectComp) { finished.push_back(entity); continue; }

		// 입자는 시작할 때 모두 만들어졌으므로 소스가 사라져도 진행은 계속한다. 따라가기만 멈춘다.
		tracker.elapsed += dt;
		const float released = tracker.elapsed - tracker.hold;
		const float progress = released <= 0.0f ? 0.0f : tracker.duration > 0.0f ? std::clamp(released / tracker.duration, 0.0f, 1.0f) : 1.0f;
		ApplyMeshToParticlesProgress(*effectComp, progress);
		effectComp->surfaceEdge.started = true;
		if (progress >= 1.0f) effectComp->stopEmission = true;

		if (const auto* sourceWorld = world.valid(tracker.follow) ? world.try_get<WorldTransformComponent>(tracker.follow) : nullptr)
		{
			auto* transform = world.try_get<TransformComponent>(entity);
			auto* worldTransform = world.try_get<WorldTransformComponent>(entity);
			if (transform && worldTransform) FollowMeshToParticlesSource(*transform, *worldTransform, sourceWorld->worldMatrix);
		}

		// 스킨드 소스: 멈춘 GPU 입자가 지금 포즈를 따라가도록 본 행렬을 넘긴다(모두 풀리면 쓰지 않으므로 멈춘다). CPU 입자는 시작 포즈 그대로다.
		auto& edge = effectComp->surfaceEdge;
		const auto* animator = edge.skinPose && progress < 1.0f && world.valid(tracker.follow) ? TryGetEnabledComponent<AnimatorComponent>(world, tracker.follow) : nullptr;
		if (animator && animator->finalBoneMatrices.size() == edge.skinPose->size())
			edge.followPose = std::make_shared<const std::vector<mat4>>(animator->finalBoneMatrices);

		// 첫 갱신에는 아직 입자가 만들어지기 전이다(이 함수가 이펙트 갱신보다 먼저 돈다).
		if (!effectComp->stopEmission || tracker.elapsed <= dt) continue;
		const bool alive = std::any_of(effectComp->instances.begin(), effectComp->instances.end(), [](const ParticleEmitterInstance& inst) { return !inst.particles.empty() || inst.gpuVisible; });
		if (!alive) finished.push_back(entity);
	}
	for (const entt::entity entity : finished)
		if (const Entity existing = scene->FindEntity(entity)) (void)scene->DestroyEntity(existing);
}

Engine::ParticleSystem::FrameStats Engine::ParticleSystem::ConsumeFrameStats()
{
	return std::exchange(s_FrameStats, FrameStats{});
}

void Engine::ParticleSystem::SimulateSceneParticles(Scene* scene, f32 dt)
{
	if (!scene || dt <= 0.0f) return;
	const ParticleTimer timer{ s_FrameStats.simulateMs };
	s_FrameStats.budgetLimited |= IsCpuBudgetExceeded();
	UpdateMeshToParticles(scene, dt);

	auto view = scene->GetRegistry().view<ParticleEmitterComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, emitter, transform, flag] : view.each())
	{
		if (!IsComponentEnabled<ParticleEmitterComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		emitter.ClearEvents();
		const f32 entityDt = dt * CombatEffectService::GetEntityTimeScale(scene->GetRegistry(), entity);
		if (entityDt <= 0.0f) continue;
		// 단일 이미터는 끝이 없는 방출이라 시뮬레이션 거리 밖이면 멈춘다(남은 입자는 그 자리에 그대로 그려진다).
		if (IsBeyondSimulationDistance(vec3(transform.worldMatrix[3])))
		{
			++s_FrameStats.culledEffects;
			s_CpuParticlesCounted += emitter.particles.size();
			continue;
		}
		// 최초 1회 예열(Warmup) 시뮬레이션
		if (emitter.warmupTime > 0.0f && !emitter.warmupDone && emitter.playState == EParticlePlayState::Playing)
		{
			emitter.warmupDone = true;
			const f32 step = 0.0333f;
			const f32 maxWarmup = std::min(emitter.warmupTime, 10.0f); // 최대 10초 상한 방어
			for (f32 simTime = 0.0f; simTime < maxWarmup; simTime += step)
				UpdateEmitter(scene, emitter, transform, step);
		}
		UpdateEmitter(scene, emitter, transform, entityDt);
		s_FrameStats.particles += emitter.particles.size();
		s_CpuParticlesCounted += emitter.particles.size();
	}

	// 모듈형 파티클 이펙트 컴포넌트 시뮬레이션. 충돌 이벤트는 순회가 끝난 뒤 보낸다(바인딩이 엔티티를 지울 수 있다).
	std::vector<entt::entity> eventSources;
	auto effectView = scene->GetRegistry().view<ParticleEffectComponent, WorldTransformComponent, FlagComponent>();
	for (auto [entity, effectComp, transform, flag] : effectView.each())
	{
		if (!IsComponentEnabled<ParticleEffectComponent>(scene->GetRegistry(), entity)) continue;
		if (!flag.IsActiveInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
		// 엔티티별 히트스톱: 이펙트가 붙은 계층 루트의 배율을 따른다. 0이면 전역 히트스톱처럼 이번 프레임을 건너뛴다.
		const f32 entityDt = dt * CombatEffectService::GetEntityTimeScale(scene->GetRegistry(), entity);
		// 무한 반복(재생 길이 0) 이펙트만 시뮬레이션 거리 밖에서 멈춘다. 길이가 있는 이펙트는 끝나야 정리되므로 계속 돈다.
		const ParticleEffect* asset = effectComp.effectHandle.Get();
		const bool hasCameraWrapEmitter = asset && std::any_of(asset->GetEmitters().begin(), asset->GetEmitters().end(),
			[](const ParticleEmitterData& em) { return em.enabled && em.gpuSimulation && em.cameraWrapBox; });
		const bool culled = asset && !hasCameraWrapEmitter && asset->GetPlaybackDuration() <= 0.0f && !effectComp.stopEmission && IsBeyondSimulationDistance(vec3(transform.worldMatrix[3]));
		if (culled) ++s_FrameStats.culledEffects;
		else if (entityDt > 0.0f)
		{
			UpdateEffectComponent(scene, effectComp, transform, entityDt);
			if (scene->GetRegistry().all_of<EventBindingComponent>(entity)) eventSources.push_back(entity);
		}
		for (const auto& inst : effectComp.instances)
		{
			s_FrameStats.particles += inst.particles.size();
			if (culled || entityDt <= 0.0f) s_CpuParticlesCounted += inst.particles.size(); // 갱신한 이펙트는 UpdateEffectComponent가 센다
			if (inst.gpuVisible) s_FrameStats.gpuParticles += inst.gpuCount;
		}
	}
	for (const entt::entity entity : eventSources)
	{
		auto& world = scene->GetRegistry();
		const auto* effectComp = world.valid(entity) ? world.try_get<ParticleEffectComponent>(entity) : nullptr;
		if (const ParticleEffect* effect = effectComp ? effectComp->effectHandle.Get() : nullptr)
			DispatchCollisionEvents(*scene, entity, *effect, effectComp->instances);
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

	// 1. 파티클 방출 (Playing 상태이고 전역 CPU 입자 예산 안일 때만)
	if (emitter.playState == EParticlePlayState::Playing && !IsCpuBudgetExceeded())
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
	const vec3 worldWind = emitter.useSceneWind ? emitter.wind + ReadParticleSceneWind(scene) : emitter.wind;
	const vec3 localWind = isWorld ? worldWind : vec3(invWorldMat * vec4(worldWind, 0.0f));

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
			else if ((emitter.collisionMode == EParticleCollisionMode::PhysicsRaycast || emitter.collisionMode == EParticleCollisionMode::SceneDepth) && scene) // CPU는 G-Buffer를 읽지 못해 화면 깊이를 레이캐스트로 대신한다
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
					vec3 slideVelWorld = stepVelWorld;
					if (vn < 0.0f)
					{
						const vec3 vt = stepVelWorld - vn * hitNormal;
						const f32 frictionFactor = glm::clamp(1.0f - emitter.friction * dt, 0.0f, 1.0f);
						slideVelWorld = vt * frictionFactor;
						p.velocity = isWorld ? slideVelWorld : vec3(invWorldMat * vec4(slideVelWorld, 0.0f));
					}
					// 충돌 뒤 남은 시간만큼 면을 따라 움직인다(바닥에 붙어 hitFraction이 0이어도 미끄러진다).
					nextPosWorld = hitPoint + slideVelWorld * (dt * (1.0f - hitFraction));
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

// GPU 이미터를 한 번 갱신하고 이번 프레임의 생성 Compute를 제출한다. CPU로 돌려야 하면 GPU 버퍼를 놓고 false.
// 메시→파티클(즉시 교체)은 교체 뒤 시계로, 연속 방출은 이미터 경과 시간으로 돈다. 표면 메시가 아직 상주하지 않았으면 이번 갱신은 그리지 않는다.
// GPU 이미터 그리기 경계(보수적). 입자는 생성 형상 + (최대 속력 + 바람 + 와류 세기) × 수명 + ½|중력|·수명² + 최대 크기 안에 머문다.
// 로컬 시뮬레이션은 이미터와 함께 움직이므로 지금 위치만, 월드 시뮬레이션은 최근 두 수명 구간 동안의 이미터 위치를 모두 감싼다.
// shortcut: 반사 충돌·스플라인은 GPU 경로에 없어 고려하지 않는다, 경계 밖으로 나가는 기능이 GPU에 생기면 여기에 더한다.
static Engine::BoundingBox ComputeGpuEmitterBounds(const Engine::ParticleEmitterData& d, Engine::ParticleEmitterInstance& inst,
	const Engine::mat4& world, Engine::f32 life, Engine::f32 sizeScale, Engine::f32 windSpeed)
{
	using namespace Engine;
	const f32 scale = std::max({ glm::length(vec3(world[0])), glm::length(vec3(world[1])), glm::length(vec3(world[2])), 1.0f });
	f32 shape = std::max(d.spawnShapeRadius, glm::length(d.spawnShapeExtents));
	if (d.spawnShape == EParticleSpawnShape::MeshSurface)
		if (const Mesh* mesh = inst.surfaceMeshOverride ? inst.surfaceMeshOverride : d.spawnSurfaceMesh.Get(); mesh && mesh->IsResident())
			shape = glm::length(glm::max(glm::abs(mesh->GetMin()), glm::abs(mesh->GetMax())));
	f32 sizeCurveMax = 1.0f;
	if (d.useSizeCurve)
		for (uint32 i = 0; i < 32; ++i) sizeCurveMax = std::max(sizeCurveMax, d.sizeCurve.Evaluate(i / 31.0f, 1.0f));
	const f32 size = std::max({ d.sizeStart.x, d.sizeStart.y, d.sizeEnd.x, d.sizeEnd.y }) * sizeCurveMax * sizeScale;
	const vec3 pos(world[3]);
	const bool restart = inst.gpuTrailStart < 0.0f || inst.gpuClock < inst.gpuTrailStart;
	if (restart || inst.gpuClock - inst.gpuTrailStart >= life)
	{
		inst.gpuTrailMin[0] = restart ? pos : inst.gpuTrailMin[1];
		inst.gpuTrailMax[0] = restart ? pos : inst.gpuTrailMax[1];
		inst.gpuTrailMin[1] = inst.gpuTrailMax[1] = pos;
		inst.gpuTrailWindSpeed[0] = restart ? 0.0f : inst.gpuTrailWindSpeed[1];
		inst.gpuTrailWindSpeed[1] = 0.0f;
		inst.gpuTrailStart = inst.gpuClock;
	}
	// Particles already moved by stronger wind still need the wider bounds after the wind drops.
	inst.gpuTrailWindSpeed[1] = std::max(inst.gpuTrailWindSpeed[1], windSpeed);
	const f32 peakWindSpeed = std::max(inst.gpuTrailWindSpeed[0], inst.gpuTrailWindSpeed[1]);
	const f32 travel = (std::max(d.speedMin, d.speedMax) + peakWindSpeed + std::max(d.curlNoiseStrength, 0.0f)) * life
		+ 0.5f * glm::length(d.gravity + vec3(0.0f, d.buoyancy, 0.0f)) * life * life;
	const vec3 radius((shape + travel + size) * scale);
	if (d.simulationSpace != EParticleSimulationSpace::World)
		return BoundingBox(pos - radius, pos + radius);

	inst.gpuTrailMin[1] = glm::min(inst.gpuTrailMin[1], pos);
	inst.gpuTrailMax[1] = glm::max(inst.gpuTrailMax[1], pos);
	return BoundingBox(glm::min(inst.gpuTrailMin[0], inst.gpuTrailMin[1]) - radius, glm::max(inst.gpuTrailMax[0], inst.gpuTrailMax[1]) + radius);
}

static bool UpdateGpuEmitter(const Engine::Scene* scene, const Engine::ParticleEffectComponent& effectComp, const Engine::ParticleEmitterData& emitterData, Engine::ParticleEmitterInstance& inst,
	const Engine::WorldTransformComponent& transform, Engine::f32 dt, Engine::f32 effectDuration, const Engine::vec3& worldWind)
{
	using namespace Engine;
	const ParticleSurfaceEdgeFilter* edge = inst.surfaceEdge;
	const bool hold = edge && emitterData.spawnShape == EParticleSpawnShape::MeshSurface;
	if (!CanSimulateOnGpu(emitterData, hold, hold && edge->hold))
	{
		inst.gpuState.reset();
		inst.gpuSurface.reset();
		inst.gpuVisible = false;
		inst.gpuReset = true;
		return false;
	}
	inst.particles.clear(); // CPU에서 넘어왔으면 남은 입자를 버린다

	inst.gpuSurface.reset();
	if (emitterData.spawnShape == EParticleSpawnShape::MeshSurface)
	{
		const Mesh* mesh = inst.surfaceMeshOverride ? inst.surfaceMeshOverride : emitterData.spawnSurfaceMesh.Get();
		const GpuSurfaceTable* table = mesh ? GetGpuSurfaceTable(*mesh) : nullptr;
		if (!table)
		{
			inst.gpuVisible = false;
			return true;
		}
		inst.gpuSurface = table->buffer;
		inst.gpuSurfaceArea = table->area;
	}

	uint32 count = std::max(emitterData.maxParticles, 1u);
	if (hold && edge->maxPoints > 0) count = std::min(count, edge->maxPoints); // 프로젝트 예산
	if (!inst.gpuState || inst.gpuCount != count)
	{
		RHI* rhi = Renderer::Get().GetRHI();
		RHIBuffer* buffer = rhi ? rhi->CreateBuffer(nullptr, count * static_cast<uint32>(sizeof(GpuParticleState)), sizeof(GpuParticleState), ERHIBufferType::Storage) : nullptr;
		if (!buffer)
		{
			BAM_LOG(Warn, "Engine", "Particle", "GPU particle buffer ({} slots) could not be created; the emitter runs on the CPU.", count);
			return false;
		}
		inst.gpuState.reset(buffer, [](RHIBuffer* resource) { Safe_Release(resource); });
		inst.gpuCount = count;
		inst.gpuReset = true;
	}
	if (inst.gpuSeed == 0) inst.gpuSeed = static_cast<uint32>(inst.rng()) | 1u;

	const f32 lifetimeMax = std::max(emitterData.lifetimeMin, emitterData.lifetimeMax);
	f32 emissionStart = 0.0f, emissionEnd = -1.0f;
	if (hold)
	{
		// 교체 전에는 메시가 보이므로 그리지 않는다. 교체 프레임을 시계 0으로 둔다.
		if (!edge->started)
		{
			inst.gpuClock = 0.0f;
			inst.gpuVisible = false;
			inst.gpuReset = true;
			return true;
		}
		if (inst.gpuVisible) inst.gpuClock += dt;
		const f32 releaseEnd = std::max(edge->releaseHold, 0.0f) + std::max(edge->releaseDuration, 0.0f);
		inst.gpuVisible = inst.gpuClock < releaseEnd + lifetimeMax;
		if (!inst.gpuVisible) return true;
		// 입자 원판이 표면을 덮도록 크기를 표면적 ÷ 입자 수에 맞춘다(CPU와 같다, 바인드 포즈 면적).
		const f32 baseSize = std::max(emitterData.EvaluateSize(0.0f).x, 1e-6f);
		inst.edgeSizeScale = edge->autoSize > 0.0f ? std::sqrt(inst.gpuSurfaceArea / count) * edge->autoSize / baseSize : 1.0f;
	}
	else
	{
		inst.gpuClock = static_cast<f32>(inst.elapsedTime);
		inst.edgeSizeScale = 1.0f;
		emissionStart = std::isfinite(emitterData.emissionStartTime) ? std::max(0.0f, emitterData.emissionStartTime) : 0.0f;
		if (std::isfinite(emitterData.emissionDuration) && emitterData.emissionDuration > 0.0f) emissionEnd = emissionStart + emitterData.emissionDuration;
		if (effectDuration > 0.0f) emissionEnd = emissionEnd < 0.0f ? effectDuration : std::min(emissionEnd, effectDuration);
		if (effectComp.stopEmission)
		{
			if (inst.gpuEmitEnd < 0.0f) inst.gpuEmitEnd = inst.gpuClock;
			emissionEnd = emissionEnd < 0.0f ? inst.gpuEmitEnd : std::min(emissionEnd, inst.gpuEmitEnd);
		}
		else
		{
			inst.gpuEmitEnd = -1.0f;
		}
		inst.gpuVisible = emissionEnd < 0.0f || inst.gpuClock < emissionEnd + lifetimeMax;
		if (!inst.gpuVisible) return true;
	}

	// 스킨드 소스: 추종 포즈(매 프레임) → 없으면 시작 포즈. 상수 버퍼에 담을 수 있는 256개까지만 쓴다. 모두 풀린 뒤에는 쓰지 않는다.
	const bool holding = hold && (inst.gpuReset || inst.gpuClock <= std::max(edge->releaseHold, 0.0f) + std::max(edge->releaseDuration, 0.0f));
	const std::vector<mat4>* pose = holding ? (edge->followPose ? edge->followPose.get() : edge->skinPose.get()) : nullptr;
	const uint32 boneCount = pose ? static_cast<uint32>(std::min<size_t>(pose->size(), 256)) : 0u;

	GpuParticleSpawnConstants constants{};
	const bool worldSpace = emitterData.simulationSpace == EParticleSimulationSpace::World;
	constants.world = transform.worldMatrix;
	constants.invWorld = glm::inverse(transform.worldMatrix);
	constants.direction = vec4(emitterData.direction, glm::radians(glm::clamp(emitterData.spreadAngleDegrees, 0.0f, 180.0f)));
	constants.speedLifetime = vec4(emitterData.speedMin, emitterData.speedMax, emitterData.lifetimeMin, emitterData.lifetimeMax);
	constants.rotationShape = vec4(emitterData.rotationSpeedMin, emitterData.rotationSpeedMax, static_cast<f32>(emitterData.spawnShape), emitterData.spawnShapeRadius);
	constants.boxExtents = vec4(emitterData.spawnShapeExtents, 0.0f);
	constants.emission = vec4(emissionStart, emissionEnd, emitterData.emissionRate, emitterData.burstInterval);
	constants.release = hold ? vec4(edge->releaseHold, edge->releaseDuration, edge->orderScale, inst.gpuClock) : vec4(0.0f, 0.0f, 1.0f, inst.gpuClock);
	constants.surfaceColor = hold ? edge->surfaceColor : vec4(1.0f);
	// CPU 적분과 같게 중력은 시뮬레이션 공간에 그대로 더하고, 바람만 로컬로 돌린다.
	constants.gravityDrag = vec4(emitterData.gravity + vec3(0.0f, emitterData.buoyancy, 0.0f), emitterData.drag);
	constants.windStep = vec4(worldSpace ? worldWind : vec3(constants.invWorld * vec4(worldWind, 0.0f)), dt);
	constants.curlFloor = vec4(emitterData.curlNoiseStrength, emitterData.curlNoiseFrequency, emitterData.curlNoiseScrollSpeed, emitterData.floorHeight + emitterData.collisionRadius);
	constants.counts = glm::uvec4(count, inst.gpuSeed, emitterData.burstCount, boneCount);
	uint32 flags = 0;
	if (worldSpace || emitterData.cameraWrapBox) flags |= GpuParticleSpawnWorldSpace;
	if (emitterData.spawnAlignToSurfaceNormal) flags |= GpuParticleSpawnAlignSurface;
	if (hold) flags |= GpuParticleSpawnHold;
	if (emitterData.enableCurlNoise && emitterData.curlNoiseStrength > 0.0f) flags |= GpuParticleSpawnCurl;
	if (emitterData.collisionMode == EParticleCollisionMode::FloorPlane) flags |= GpuParticleSpawnFloor;
	if (emitterData.collisionMode == EParticleCollisionMode::SceneDepth) flags |= GpuParticleSpawnSceneDepth;
	if (emitterData.cameraWrapBox) flags |= GpuParticleSpawnCameraWrap;
	// y: 방출 비율(0~1, float 비트). Compute가 입자 번호의 난수로 솎아내므로 재생 중에 바꿔도 이미 태어난 입자 번호가 흔들리지 않는다.
	constants.control = glm::uvec4(flags, glm::floatBitsToUint(glm::clamp(effectComp.emissionScale, 0.0f, 1.0f)), static_cast<uint32>(emitterData.collisionResponse), 0u);
	constants.collision = vec4(glm::clamp(emitterData.restitution, 0.0f, 1.0f), glm::clamp(emitterData.friction, 0.0f, 1.0f), emitterData.minBounceSpeed, emitterData.collisionRadius);
	constants.collisionCamera = vec4(0.0f, 0.0f, 0.0f, std::max(emitterData.sceneDepthThickness, 0.01f));

	GpuParticleUpdateCommand update;
	update.state = inst.gpuState;
	update.surface = inst.gpuSurface;
	update.scene = scene;
	update.count = count;
	update.reset = std::exchange(inst.gpuReset, false);
	if (hold)
	{
		update.noise = edge->noiseTexture.Get();
		update.albedo = edge->albedoTexture.Get();
	}
	update.constants.resize(sizeof(constants) + static_cast<size_t>(boneCount) * 3 * sizeof(vec4));
	std::memcpy(update.constants.data(), &constants, sizeof(constants));
	for (uint32 b = 0; b < boneCount; ++b)
	{
		// 3×4 행(셰이더 mul(rows, float4(p, 1))). glm은 열 우선이라 행 r = (m[0][r], m[1][r], m[2][r], m[3][r])
		const mat4& m = (*pose)[b];
		for (uint32 r = 0; r < 3; ++r)
		{
			const vec4 row(m[0][r], m[1][r], m[2][r], m[3][r]);
			std::memcpy(update.constants.data() + sizeof(constants) + (static_cast<size_t>(b) * 3 + r) * sizeof(vec4), &row, sizeof(vec4));
		}
	}
	Renderer::Get().SubmitGpuParticleUpdate(std::move(update));
	inst.gpuWorldBounds.reset();
	if (!hold && !emitterData.cameraWrapBox)
		inst.gpuWorldBounds = ComputeGpuEmitterBounds(emitterData, inst, transform.worldMatrix, lifetimeMax, effectComp.sizeScale, glm::length(worldWind));
	return true;
}

bool Engine::ParticleSystem::DispatchCollisionEvents(Scene& scene, entt::entity entity, const ParticleEffect& effect, const std::vector<ParticleEmitterInstance>& instances)
{
	const auto& emitters = effect.GetEmitters();
	std::vector<ParticleCollisionEvent> events;
	for (size_t i = 0; i < emitters.size() && i < instances.size(); ++i)
	{
		const auto& emitterData = emitters[i];
		if (!emitterData.enabled || !emitterData.sendCollisionEvents) continue;
		const auto& source = instances[i].collisionEvents;
		events.insert(events.end(), source.begin(), source.begin() + std::min<size_t>(source.size(), std::max(emitterData.maxCollisionEventsPerFrame, 1u)));
	}
	for (const auto& ev : events)
	{
		if (!scene.GetRegistry().valid(entity)) return false;
		EventBindingSystem::Dispatch(scene, entity, ev.hitEntity, EventBindingSystem::ParticleCollision, glm::length(ev.velocity), ev.hitPosition);
	}
	return scene.GetRegistry().valid(entity);
}

void Engine::ParticleSystem::UpdateEffectComponent(Scene* scene, ParticleEffectComponent& effectComp, const WorldTransformComponent& transform, f32 dt)
{
	// 전역 CPU 입자 예산 집계(복합 VFX 트랙도 이 함수를 거친다). 갱신 전 입자 수로 센다.
	for (const auto& inst : effectComp.instances) s_CpuParticlesCounted += inst.particles.size();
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
	std::optional<vec3> sceneWind;
	std::optional<SceneWeather> weather;
	std::vector<SceneRainBox> rainBoxes;
	f32 globalImpactRain = 0.0f;
	f32 maxImpactRain = 0.0f;
	const auto emissionDelta = [&](const ParticleEmitterData& data, const ParticleEmitterInstance& instance)
	{
		if (effectComp.stopEmission || IsCpuBudgetExceeded()) return 0.0f; // 전역 CPU 입자 예산을 넘으면 새 방출을 멈춘다(GPU 이미터는 이 경로를 쓰지 않는다)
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
		inst.surfaceEdge = effectComp.surfaceMesh.IsValid() ? &effectComp.surfaceEdge : nullptr; // 변환 중이면 노이즈가 없어도(UV 해시) 경계를 쓴다
		inst.elapsedTime += effectiveDt;

		if (!emitterData.enabled) continue;
		if (emitterData.useSceneWind && !sceneWind)
			sceneWind = ReadParticleSceneWind(scene);
		const vec3 worldWind = emitterData.useSceneWind ? emitterData.wind + *sceneWind : emitterData.wind;
		const bool edgeMode = inst.surfaceEdge && emitterData.spawnShape == EParticleSpawnShape::MeshSurface;
		const bool continuous = emitterData.triggerMode == EParticleEmitterTrigger::Continuous;
		const bool followsRain = !edgeMode && continuous && emitterData.useSceneRain;
		if (followsRain && !weather)
		{
			weather = scene ? ReadSceneWeather(scene->GetRegistry()) : SceneWeather{};
			if (weather->UseImpactWetness)
			{
				rainBoxes = CollectSceneRainBoxes(scene->GetRegistry());
				globalImpactRain = weather->RenderRain ? weather->Rain : 0.0f;
				maxImpactRain = globalImpactRain;
				for (const auto& box : rainBoxes) maxImpactRain = std::max(maxImpactRain, box.Intensity);
			}
		}
		const bool depositsRain = followsRain && weather->UseImpactWetness &&
			(emitterData.collisionMode == EParticleCollisionMode::PhysicsRaycast || emitterData.collisionMode == EParticleCollisionMode::SceneDepth);
		const f32 rainScale = followsRain ? (depositsRain ? maxImpactRain : weather->Rain) : 1.0f;

		// RNG 초기화
		if (!inst.rngInitialized)
		{
			const uint32 seed = effectComp.previewSeed ? *effectComp.previewSeed : std::random_device{}();
			inst.rng.seed(seed + static_cast<uint32>(eIdx * 997));
			inst.rngInitialized = true;
		}

		// GPU 이미터면 CPU 방출·적분을 건너뛴다(생성 Compute 제출까지 여기서 끝난다).
		// 충돌·사망 이벤트를 받는 자식 이미터가 있으면 이벤트를 CPU에서 만들어야 하므로 CPU로 둔다(GPU는 이벤트를 만들지 않는다).
		const bool hasEventChildren = std::any_of(emitters.begin(), emitters.end(), [eIdx](const ParticleEmitterData& child)
			{ return child.enabled && child.triggerMode != EParticleEmitterTrigger::Continuous && child.parentEmitterIndex == static_cast<int32>(eIdx); });
		// GPU birth times use a fixed rate and would change the identities of live particles as rain varies.
		const bool gpuAllowed = effectComp.allowGpu && !hasEventChildren && !emitterData.sendCollisionEvents && !followsRain;
		if (gpuAllowed && UpdateGpuEmitter(scene, effectComp, emitterData, inst, transform, effectiveDt, effectDuration, worldWind)) continue;
		if (!gpuAllowed && inst.gpuState) { inst.gpuState.reset(); inst.gpuSurface.reset(); inst.gpuVisible = false; inst.gpuReset = true; }
		if (inst.surfaceEdge) EnsureCpuSurfaceTextures(effectComp.surfaceEdge);

		// 메시→파티클 변환: 방출률 대신 이번 갱신에 경계가 지나간 표면 점을 모두 내보낸다. 넓게 사라지면 많이, 조금 사라지면 적게 나오고
		// 디졸브가 끝나면 maxParticles개를 다 낸다. 방출 시간·방출률·버스트·stopEmission은 쓰지 않는다.
		if (edgeMode && PrepareParticleEdgePoints(emitterData, inst))
		{
			// 입자 원판이 표면을 덮도록 크기를 표면적 ÷ 입자 수에 맞춘다. shortcut: 메시 로컬 면적이라 소스 배율은 무시한다.
			const f32 baseSize = std::max(emitterData.EvaluateSize(0.0f).x, 1e-6f);
			const f32 autoSize = inst.surfaceEdge->autoSize;
			inst.edgeSizeScale = autoSize > 0.0f ? std::sqrt(static_cast<f32>(inst.surfaceSampler.GetTotalArea()) / inst.edgePoints.size()) * autoSize / baseSize : 1.0f;
			const f32 threshold = inst.surfaceEdge->threshold / std::max(inst.surfaceEdge->orderScale, 1e-3f);
			const auto below = [](const std::pair<f32, MeshSurfaceSample>& point, f32 value) { return point.first < value; };
			const size_t passed = std::lower_bound(inst.edgePoints.begin(), inst.edgePoints.end(), threshold, below) - inst.edgePoints.begin();
			if (inst.surfaceEdge->hold)
			{
				// 즉시 교체: 시작 프레임에 전부 만들고 release(노이즈)를 적어 둔다. 날리는 시점은 아래 적분 루프가 정한다.
				// 시작 전으로 되돌아가면 지우고 다음 시작에 다시 만든다.
				const bool started = inst.surfaceEdge->started;
				if (!started && inst.edgeCursor > 0)
				{
					inst.particles.clear();
					inst.edgeCursor = 0;
				}
				for (; started && inst.edgeCursor < inst.edgePoints.size(); ++inst.edgeCursor)
				{
					const size_t before = inst.particles.size();
					SpawnEffectParticle(emitterData, inst, transform, nullptr, nullptr, nullptr, &inst.edgePoints[inst.edgeCursor].second);
					if (inst.particles.size() > before) inst.particles.back().release = inst.edgePoints[inst.edgeCursor].first;
				}
			}
			else
			{
				inst.edgeCursor = std::min(inst.edgeCursor, passed); // 경계가 되돌아가면(되감기) 거기서부터 다시 낸다
				for (; inst.edgeCursor < passed; ++inst.edgeCursor)
					SpawnEffectParticle(emitterData, inst, transform, nullptr, nullptr, nullptr, &inst.edgePoints[inst.edgeCursor].second);
			}
		}

		// 지속 방출 (Continuous 모드일 때)
		const float emitDt = emissionDelta(emitterData, inst);
		if (!edgeMode && continuous && emitDt > 0.0f && rainScale > 0.0f)
		{
			const f32 emissionScale = glm::clamp(effectComp.emissionScale, 0.0f, 1.0f) * rainScale;
			if (emitterData.emissionRate > 0.0f)
			{
				inst.emissionAccumulator += emitDt * emissionScale;
				f32 spawnInterval = 1.0f / emitterData.emissionRate;
				while (inst.emissionAccumulator >= spawnInterval && inst.particles.size() < emitterData.maxParticles)
				{
					const size_t before = inst.particles.size();
					SpawnEffectParticle(emitterData, inst, transform);
					if (depositsRain && inst.particles.size() > before)
					{
						const vec3 born = inst.particles.back().position;
						const vec3 worldBorn = emitterData.simulationSpace == EParticleSimulationSpace::World ? born : vec3(worldMat * vec4(born, 1.0f));
						const f32 bornIntensity = ResolveSceneRainAt(worldBorn, globalImpactRain, rainBoxes);
						if (std::generate_canonical<f32, 24>(inst.rng) * maxImpactRain >= bornIntensity) inst.particles.pop_back();
					}
					inst.emissionAccumulator -= spawnInterval;
				}
				if (followsRain && spawnInterval > 0.0f && inst.particles.size() >= emitterData.maxParticles && inst.emissionAccumulator >= spawnInterval)
					inst.emissionAccumulator = std::fmod(inst.emissionAccumulator, spawnInterval);
			}

			if (!followsRain && emitterData.burstCount > 0 && emitterData.burstInterval > 0.0f)
			{
				inst.burstTimer += emitDt;
				if (inst.burstTimer >= emitterData.burstInterval)
				{
					inst.burstTimer -= emitterData.burstInterval;
					const uint32 scaledBurst = static_cast<uint32>(std::round(emitterData.burstCount * emissionScale));
					uint32 spawnBurst = std::min(scaledBurst, emitterData.maxParticles - static_cast<uint32>(inst.particles.size()));
					for (uint32 b = 0; b < spawnBurst; ++b)
						SpawnEffectParticle(emitterData, inst, transform);
				}
			}
		}

		// 물리 적분 및 수명 갱신
		const bool isWorld = (emitterData.simulationSpace == EParticleSimulationSpace::World);
		const mat4 invWorldMat = isWorld ? mat4(1.0f) : glm::inverse(worldMat);
		const vec3 totalGravity = emitterData.gravity + vec3(0.0f, emitterData.buoyancy, 0.0f);
		const vec3 localWind = isWorld ? worldWind : vec3(invWorldMat * vec4(worldWind, 0.0f));
		const f32 surfaceColorBlend = edgeMode ? inst.surfaceEdge->colorBlendTime : 0.0f;
		uint32 raycastChecks = 0;

		for (size_t i = 0; i < inst.particles.size();)
		{
			auto& p = inst.particles[i];
			// 즉시 교체로 멈춘 입자는 경계가 지나갈 때까지 나이·물리를 건너뛴다. 경계 필터가 없어지면 바로 풀린다.
			if (p.release >= 0.0f)
			{
				if (inst.surfaceEdge && p.release * inst.surfaceEdge->orderScale >= inst.surfaceEdge->threshold)
				{
					++i;
					continue;
				}
				p.release = -1.0f;
			}
			p.age += effectiveDt;

			if (!p.IsAlive())
			{
				// OnParentDeath 자식 이미터용(충돌 이벤트와 같은 상한). 위치·속도는 월드로 둔다.
				if (inst.deathEvents.size() < 128)
					inst.deathEvents.push_back({ isWorld ? p.position : vec3(worldMat * vec4(p.position, 1.0f)), vec3(0.0f, 1.0f, 0.0f), isWorld ? p.velocity : mat3(worldMat) * p.velocity, p.age });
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
				entt::entity hitEntity = entt::null;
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
				// CPU는 G-Buffer를 읽지 못해 화면 깊이를 레이캐스트로 대신한다
				else if ((emitterData.collisionMode == EParticleCollisionMode::PhysicsRaycast || emitterData.collisionMode == EParticleCollisionMode::SceneDepth) && scene &&
					raycastChecks < emitterData.maxCollisionChecksPerFrame)
				{
					++raycastChecks;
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
							hitEntity = hit.Entity;
							hitPoint = hit.Hit.point + hitNormal * emitterData.collisionRadius;
							hitFraction = glm::clamp(hit.Hit.distance / rayDist, 0.0f, 1.0f);
							if (depositsRain && hitEntity != entt::null)
							{
								auto& world = scene->GetRegistry();
								const auto* body = world.try_get<RigidBodyComponent>(hitEntity);
								if (!body || body->BodyType == ERigidBodyType::Static)
								{
									// Sample just before contact so a surface on the box floor receives rain.
									const vec3 incomingPoint = hit.Hit.point - ray.direction * 0.01f;
									const f32 rain = ResolveSceneRainAt(incomingPoint, globalImpactRain, rainBoxes);
									const vec3 surfaceNormal = glm::dot(hitNormal, ray.direction) > 0.0f ? -hitNormal : hitNormal;
									AddRainWetnessImpact(world, hit.Hit.point, surfaceNormal, rain);
								}
							}
						}
					}
				}

				if (hasCollision)
				{
					if (inst.collisionEvents.size() < 128)
					{
						inst.collisionEvents.push_back({ hitPoint, hitNormal, stepVelWorld, p.age, hitEntity });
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
						vec3 slideVelWorld = stepVelWorld;
						if (vn < 0.0f)
						{
							const vec3 vt = stepVelWorld - vn * hitNormal;
							const f32 frictionFactor = glm::clamp(1.0f - emitterData.friction * effectiveDt, 0.0f, 1.0f);
							slideVelWorld = vt * frictionFactor;
							p.velocity = isWorld ? slideVelWorld : vec3(invWorldMat * vec4(slideVelWorld, 0.0f));
						}
						// 충돌 뒤 남은 시간만큼 면을 따라 움직인다(바닥에 붙어 hitFraction이 0이어도 미끄러진다).
						nextPosWorld = hitPoint + slideVelWorld * (effectiveDt * (1.0f - hitFraction));
					}
				}
			}

			p.position = isWorld ? nextPosWorld : vec3(invWorldMat * vec4(nextPosWorld, 1.0f));
			p.rotation += p.angularVelocity * effectiveDt;
			p.rotation3D += p.angularVelocity3D * effectiveDt;

			const f32 t = p.GetNormalizedAge();
			// 메시→파티클 표면 입자는 풀린 뒤(나이는 풀린 순간부터) colorBlendTime 동안 표면 색에서 수명 색으로 넘어간다.
			p.color = surfaceColorBlend > 0.0f ? glm::mix(p.tint, emitterData.EvaluateColor(t), glm::clamp(p.age / surfaceColorBlend, 0.0f, 1.0f)) : emitterData.EvaluateColor(t);
			p.color *= effectComp.colorScale;
			p.size = emitterData.EvaluateSize(t) * (edgeMode ? inst.edgeSizeScale : 1.0f) * effectComp.sizeScale;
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

		const bool eventTrigger = emitterData.triggerMode == EParticleEmitterTrigger::OnParentCollision || emitterData.triggerMode == EParticleEmitterTrigger::OnParentDeath;
		if (eventTrigger && emissionDelta(emitterData, inst) > 0.0f)
		{
			const int32 pIdx = emitterData.parentEmitterIndex;
			if (pIdx >= 0 && pIdx < static_cast<int32>(emitters.size()) && pIdx != static_cast<int32>(eIdx))
			{
				const auto& parentInst = effectComp.instances[pIdx];
				const auto& parentEvents = emitterData.triggerMode == EParticleEmitterTrigger::OnParentDeath ? parentInst.deathEvents : parentInst.collisionEvents;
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
	const std::vector<Engine::mat4>* pose = inst.surfaceEdge ? inst.surfaceEdge->skinPose.get() : nullptr;
	if (inst.surfaceMesh != mesh || inst.surfaceGeometryVersion != version || inst.surfacePose != pose)
	{
		inst.surfaceMesh = mesh;
		inst.surfaceGeometryVersion = version;
		inst.surfacePose = pose;
		inst.surfaceSampler.BuildFromMesh(*mesh, 200000, pose);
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
	// shortcut: 예산은 MeshSurface 이미터마다 따로 적용된다, 한 이펙트에 표면 이미터가 여럿이면 변환 하나가 예산의 배수를 쓴다.
	const Engine::uint32 maxPoints = inst.surfaceEdge->maxPoints;
	const Engine::uint32 count = maxPoints > 0 ? std::min(emitterData.maxParticles, maxPoints) : emitterData.maxParticles;
	inst.edgePoints.reserve(count);
	for (Engine::uint32 i = 0; i < count; ++i)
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
		// 색 전환이 있으면 표면 색으로 시작한다(멈춰 있는 동안 그대로). 없으면 수명 색.
		p.tint = inst.surfaceEdge ? inst.surfaceEdge->SurfaceColorAt(surface.uv) : vec4(1.0f);
		p.size *= inst.edgeSizeScale;
		p.scale3D = vec3(p.size.x, p.size.y, (p.size.x + p.size.y) * 0.5f);
		if (inst.surfaceEdge && inst.surfaceEdge->colorBlendTime > 0.0f) p.color = p.tint;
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
		if (surfaceSample) p.normal = isWorld ? glm::normalize(mat3(worldMat) * surface.normal) : surface.normal;
	}

	inst.particles.push_back(p);
}

void Engine::ParticleSystem::SubmitSceneParticles(Scene* scene, const CameraBuffer& cameraBuffer, uint32 targetPassId, bool allowCameraAttached)
{
	if (!scene) return;
	const ParticleTimer timer{ s_FrameStats.submitMs };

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

		Mesh* rawMesh = emitter.meshHandle.Get();
		Mesh* customMesh = (rawMesh && rawMesh != defaultQuadMesh && rawMesh->GetKey() != L"QuadMesh") ? rawMesh : nullptr;
		MaterialInterface* material = emitter.materialHandle.Get() ? emitter.materialHandle.Get() : defaultMaterial;
		if (!material) continue;
		if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

		const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<ParticleEmitterComponent>(scene, entity);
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
		const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<ParticleEffectComponent>(scene, entity);

		for (size_t eIdx = 0; eIdx < emitters.size() && eIdx < effectComp.instances.size(); ++eIdx)
		{
			const auto& emitterData = emitters[eIdx];
			const auto& inst = effectComp.instances[eIdx];
			if (!emitterData.enabled || (inst.particles.empty() && !(inst.gpuState && inst.gpuVisible))) continue;

			Mesh* rawMesh = emitterData.meshHandle.Get();
			Mesh* customMesh = (rawMesh && rawMesh != defaultQuadMesh && rawMesh->GetKey() != L"QuadMesh") ? rawMesh : nullptr;
			MaterialInterface* material = emitterData.materialHandle.Get() ? emitterData.materialHandle.Get() : defaultMaterial;
			if (!material) continue;
			if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

			const bool isWorldSpace = (emitterData.simulationSpace == EParticleSimulationSpace::World);

			if (inst.gpuState && inst.gpuVisible)
			{
				// GPU 입자: 이미터 하나를 그리기 한 번으로 낸다. 위치는 Compute가 적분하고, 크기·색·방향은 정점 셰이더가 gpuClock으로 계산한다.
				Texture* texture = emitterData.textureHandle.Get() ? emitterData.textureHandle.Get() : defaultTexture;
				if (!defaultQuadMesh || !texture) continue;
				GpuParticleDrawCommand command;
				command.mesh = defaultQuadMesh;
				command.texture = texture;
				command.material = material;
				command.state = inst.gpuState;
				command.count = inst.gpuCount;
				command.worldBounds = inst.gpuWorldBounds;
				GpuParticleConstants& c = command.constants;
				c.world = (isWorldSpace || emitterData.cameraWrapBox) ? mat4(1.0f) : transform.worldMatrix;
				c.clock = vec4(inst.gpuClock, 0.0f, 0.0f, 0.0f);
				uint32 flags = 0;
				if (emitterData.billboardMode == ESpriteBillboardMode::None) flags |= GpuParticleBillboardNone;
				if (emitterData.alignToSurfaceDisk) flags |= GpuParticleSurfaceDisk;
				if (emitterData.alignToVelocity) flags |= GpuParticleAlignVelocity;
				if (emitterData.weatherOcclusion) flags |= GpuParticleWeatherOcclusion;
				const f32 colorBlend = inst.surfaceEdge ? inst.surfaceEdge->colorBlendTime : 0.0f;
				c.sizeFlags = vec4(inst.edgeSizeScale * effectComp.sizeScale, colorBlend, 0.0f, static_cast<f32>(flags));
				c.sizeStartEnd = vec4(emitterData.sizeStart, emitterData.sizeEnd);
				c.colorStart = emitterData.colorStart * effectComp.colorScale;
				c.colorEnd = emitterData.colorEnd * effectComp.colorScale;
				c.subUV = vec4(static_cast<f32>(emitterData.subUVColumns), static_cast<f32>(emitterData.subUVRows), emitterData.subUVCycles, static_cast<f32>(pickingId));
				for (uint32 i = 0; i < 32; ++i)
				{
					const f32 t = i / 31.0f;
					c.curves[i] = vec4(emitterData.useSizeCurve ? emitterData.sizeCurve.Evaluate(t, 1.0f) : 1.0f, emitterData.useAlphaCurve ? emitterData.alphaCurve.Evaluate(t, 1.0f) : 1.0f, 0.0f, 0.0f);
				}
				renderer.SubmitGpuParticles(std::move(command), targetPassId);
				continue;
			}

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
				if (p.release >= 0.0f && glm::length2(p.normal) > 0.0f)
				{
					// 메시→파티클로 멈춰 있는 입자는 표면 법선에 붙은 원판으로 그린다. 조명 받는 머티리얼이면 표면과 같은 음영이 된다.
					const vec3 normal = glm::normalize(isWorldSpace ? p.normal : mat3(transform.worldMatrix) * p.normal);
					const vec3 right = glm::normalize(glm::cross(std::abs(normal.y) < 0.999f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f), normal));
					worldMatrix[0] = vec4(right * (p.size.x * 0.5f), 0.0f);
					worldMatrix[1] = vec4(glm::cross(normal, right) * (p.size.y * 0.5f), 0.0f);
					worldMatrix[2] = vec4(normal, 0.0f);
					worldMatrix[3] = vec4(worldPos, 1.0f);
				}
				else if (emitterData.alignToSurfaceDisk)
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
		const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<CompositeVFXComponent>(scene, entity);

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
			const bool wantsCameraAttach = (vfxComp.attachSpace == EVFXAttachSpace::Camera || track.attachSpace == EVFXAttachSpace::Camera);
			if (wantsCameraAttach && !allowCameraAttached) continue;
			const bool isCameraAttached = wantsCameraAttach;
			const mat4 trackWorldMat = (isCameraAttached ? cameraBuffer.invViewMatrix : transform.worldMatrix) * trackLocalMat;

			for (size_t eIdx = 0; eIdx < emitters.size() && eIdx < rt.emitterInstances.size(); ++eIdx)
			{
				const auto& emitterData = emitters[eIdx];
				const auto& inst = rt.emitterInstances[eIdx];
				if (!emitterData.enabled || (inst.particles.empty() && !(inst.gpuState && inst.gpuVisible))) continue;

				Mesh* rawMesh = emitterData.meshHandle.Get();
				Mesh* customMesh = (rawMesh && rawMesh != defaultQuadMesh && rawMesh->GetKey() != L"QuadMesh") ? rawMesh : nullptr;
				MaterialInterface* material = emitterData.materialHandle.Get() ? emitterData.materialHandle.Get() : defaultMaterial;
				if (!material) continue;
				if (!VFXPassHelper::IsBlendModeAccepted(acceptedBlendModes, material->GetBlendMode())) continue;

				const bool isWorldSpace = !isCameraAttached && (emitterData.simulationSpace == EParticleSimulationSpace::World);

				if (inst.gpuState && inst.gpuVisible)
				{
					Texture* texture = emitterData.textureHandle.Get() ? emitterData.textureHandle.Get() : defaultTexture;
					if (!defaultQuadMesh || !texture) continue;
					GpuParticleDrawCommand command;
					command.mesh = defaultQuadMesh;
					command.texture = texture;
					command.material = material;
					command.state = inst.gpuState;
					command.count = inst.gpuCount;
					command.worldBounds = inst.gpuWorldBounds;
					GpuParticleConstants& c = command.constants;
					c.world = (isWorldSpace || emitterData.cameraWrapBox) ? mat4(1.0f) : trackWorldMat;
					c.clock = vec4(inst.gpuClock, 0.0f, 0.0f, 0.0f);
					uint32 flags = 0;
					if (emitterData.billboardMode == ESpriteBillboardMode::None) flags |= GpuParticleBillboardNone;
					if (emitterData.alignToSurfaceDisk) flags |= GpuParticleSurfaceDisk;
					if (emitterData.alignToVelocity) flags |= GpuParticleAlignVelocity;
					if (emitterData.weatherOcclusion) flags |= GpuParticleWeatherOcclusion;
					const f32 colorBlend = inst.surfaceEdge ? inst.surfaceEdge->colorBlendTime : 0.0f;
					c.sizeFlags = vec4(inst.edgeSizeScale * vfxComp.sizeScale, colorBlend, 0.0f, static_cast<f32>(flags));
					c.sizeStartEnd = vec4(emitterData.sizeStart, emitterData.sizeEnd);
					c.colorStart = emitterData.colorStart * vfxComp.colorScale;
					c.colorEnd = emitterData.colorEnd * vfxComp.colorScale;
					c.subUV = vec4(static_cast<f32>(emitterData.subUVColumns), static_cast<f32>(emitterData.subUVRows), emitterData.subUVCycles, static_cast<f32>(pickingId));
					for (uint32 i = 0; i < 32; ++i)
					{
						const f32 t = i / 31.0f;
						c.curves[i] = vec4(emitterData.useSizeCurve ? emitterData.sizeCurve.Evaluate(t, 1.0f) : 1.0f, emitterData.useAlphaCurve ? emitterData.alphaCurve.Evaluate(t, 1.0f) : 1.0f, 0.0f, 0.0f);
					}
					renderer.SubmitGpuParticles(std::move(command), targetPassId);
					continue;
				}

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
			SubmitSceneParticles(scene, target.cameraBuffer, target.renderPass->GetID(), target.allowCameraAttachedVFX);
		}
	}
}
