#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <entt/entity/registry.hpp>

#include <functional>
#include <span>
#include <vector>

namespace Engine
{
	class RHI;
	class RHITexture;
	class Scene;

	// 2D RG16F 강 유속장 베이크 설정.
	struct RiverFlowFieldConfig
	{
		uint32 Resolution = 256u;      // 텍스처 해상도([32..512], 기본 256x256 RG16F = 256 KB)
		f32 MaxDomainSpan = 256.0f;    // 최대 월드 커버 범위(m, 강 전체가 이보다 크면 카메라 중심 윈도우 사용)
		f32 PaddingMeters = 8.0f;      // 강 바운딩 박스 외곽 여유(m)
		f32 RecenterFraction = 0.20f;  // 카메라 추종 모드에서 재베이크를 트리거할 이동 비율([0.05..0.45])
	};

	// ECS 없이도 유속장을 베이크·검증할 수 있는 순수 강 경로 기술자.
	struct RiverFlowPathDesc
	{
		std::vector<vec3> ControlPoints;
		mat4 WorldMatrix{ 1.0f };
		f32 Width = 8.0f;
		f32 FlowSpeed = 1.2f;
		f32 SlopeFlowBoost = 1.5f;
		uint32 Subdivisions = 48u;
		bool Closed = false;
		bool ConformToTerrain = false;
	};

	struct RiverFlowFieldStats
	{
		uint32 RiverCount = 0u;
		uint32 ActiveCellCount = 0u;
		uint32 Resolution = 0u;
		f32 MaxSpeed = 0.0f;
		bool HasGpuTexture = false;
		bool HasFiniteValues = true;
	};

	// Feature (4): 씬의 River WaterBodyComponent + SplineComponent 경로에서 2D RG16F 월드 유속장(vx, vz m/s)을 베이크한다.
	// - Zero-Cost OFF: 활성 강 수체가 없거나 비활성화되면 GPU 텍스처와 CPU 버퍼를 0바이트로 유지한다.
	// - 변경 감지(FNV-1a 서명)를 통해 강 스플라인/속성 변경 또는 대형 강 카메라 이탈 시에만 재베이크·업로드한다.
	// - Update()는 UploadTextureData를 호출하므로 반드시 활성 렌더 패스 밖(Submit 단계)에서 호출해야 한다.
	class ENGINE_API RiverFlowFieldBaker
	{
	public:
		RiverFlowFieldBaker() = default;
		~RiverFlowFieldBaker();

		RiverFlowFieldBaker(const RiverFlowFieldBaker&) = delete;
		RiverFlowFieldBaker& operator=(const RiverFlowFieldBaker&) = delete;

		void SetConfig(const RiverFlowFieldConfig& config) noexcept;
		[[nodiscard]] const RiverFlowFieldConfig& GetConfig() const noexcept { return m_Config; }

		// GPU 텍스처 및 CPU 유속 버퍼를 즉시 해제한다.
		void Shutdown();

		// 씬의 활성 River 엔티티를 수집해 필요 시 RG16F 유속장을 베이크·업로드한다.
		// rhi가 nullptr이면 CPU 베이크만 수행한다(헤드리스 CTest 지원).
		// beforeGpuMutate: GPU 텍스처 생성·업로드·해제 직전에만 1회 호출(멀티스레드 렌더 스레드 플러시 용도).
		bool Update(
			RHI* rhi,
			const Scene* scene,
			const vec3& cameraWorldPos,
			bool enabled = true,
			const std::function<void()>& beforeGpuMutate = {});
		bool UpdateFromRegistry(
			RHI* rhi,
			const entt::registry& registry,
			const vec3& cameraWorldPos,
			bool enabled = true,
			const std::function<void()>& beforeGpuMutate = {});

		// 명시적 강 경로 목록에서 직접 유속장을 베이크한다(헤드리스 단위 테스트 및 도구용).
		bool BakeFromPaths(
			std::span<const RiverFlowPathDesc> paths,
			const vec3& cameraWorldPos = vec3(0.0f),
			RHI* rhi = nullptr,
			const entt::registry* terrainRegistry = nullptr,
			const std::function<void()>& beforeGpuMutate = {});

		[[nodiscard]] bool IsActive() const noexcept { return m_Active && m_Domain.z > 0.0f; }
		[[nodiscard]] RHITexture* GetTexture() const noexcept { return m_Active ? m_Texture : nullptr; }
		// WaterLightingData.RiverFlowTex(space4 Bindless)에 그대로 대입할 인덱스를 반환한다(비활성 시 0xFFFFFFFFu).
		[[nodiscard]] uint32 GetBindlessIndex(RHI* rhi) const noexcept;
		// WaterLightingData.RiverFlowDomain: xy = OriginXZ(m), z = Span(m, <=0 비활성), w = MaxSpeed(m/s).
		[[nodiscard]] const vec4& GetDomain() const noexcept { return m_Domain; }
		[[nodiscard]] const RiverFlowFieldStats& GetStats() const noexcept { return m_Stats; }

		// CPU 베이크 격자에서 월드 XZ 좌표의 유속(m/s)을 이중선형 보간해 조회한다.
		[[nodiscard]] vec2 SampleVelocityAt(f32 worldX, f32 worldZ) const noexcept;

	private:
		static RiverFlowFieldConfig SanitizeConfig(const RiverFlowFieldConfig& config) noexcept;
		void ShutdownWithFlush(const std::function<void()>& beforeGpuMutate);
		bool BakeInternal(
			std::span<const RiverFlowPathDesc> paths,
			uint64 signature,
			const vec3& cameraWorldPos,
			RHI* rhi,
			const entt::registry* terrainRegistry,
			const std::function<void()>& beforeGpuMutate);
		bool UploadToGpu(RHI* rhi, uint32 resolution, const std::function<void()>& beforeGpuMutate);

		RiverFlowFieldConfig m_Config{};
		RHITexture* m_Texture = nullptr;
		uint32 m_GpuResolution = 0u;

		std::vector<vec2> m_VelocityGrid;
		vec4 m_Domain{ 0.0f }; // xy = OriginXZ, z = Span, w = MaxSpeed
		uint64 m_Signature = 0ull;
		const entt::registry* m_LastRegistry = nullptr;
		bool m_UsesCameraWindow = false;
		bool m_Active = false;
		RiverFlowFieldStats m_Stats{};
	};
}
