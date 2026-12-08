#include "ViewportDeferredPipeline.h"
#include "RenderTargetManager.h"
#include "RenderTargetTypes.h"
#include "RenderPassManager.h"
#include "Renderer.h"
#include "RHI.h"
#include "EditorSettingsService.h"
#include <algorithm>

namespace
{
	uint32 SceneColorMipsExtent(uint32 sceneExtent) { return (std::max)(sceneExtent / 2u, 8u); }
}

ViewportDeferredPipeline::~ViewportDeferredPipeline()
{
	Free();
}

bool ViewportDeferredPipeline::Initialize(const std::wstring& viewportPrefix, uint32 width, uint32 height,
	bool acceptSceneMeshes)
{
	if (width == 0 || height == 0 || !m_OwnedRTNames.empty())
		return false;

	m_Prefix = viewportPrefix.empty() ? L"VP_" : viewportPrefix + L"_";
	m_DisplayWidth = width;
	m_DisplayHeight = height;
	const auto scaled = Engine::ComputeRenderResolution(width, height, m_UpscalingQuality);
	m_Width = scaled.RenderWidth;
	m_Height = scaled.RenderHeight;
	m_AcceptSceneMeshes = acceptSceneMeshes;

	CreateRenderTargets(m_Width, m_Height);
	m_SceneRenderer.SetUpscalingDisplaySize(m_DisplayWidth, m_DisplayHeight);
	bool ready = m_SceneRenderer.Initialize();
	auto& targets = Engine::RenderTargetManager::Get();

	for (const auto& name : m_OwnedRTNames)
	{
		auto* target = targets.GetRenderTarget(name);
		if (target == nullptr || target->GetTexture() == nullptr ||
			target->GetTexture()->GetNativeHandle() == nullptr)
			ready = false;
	}

	if (!ready)
	{
		Free();
		return false;
	}

	RegisterRenderPasses();
	return true;
}

void ViewportDeferredPipeline::Free()
{
	if (m_ProfilePasses.GetTargets().empty())
	{
		if (Engine::RenderPassManager::IsCreated())
		{
			auto& passes = Engine::RenderPassManager::Get();
			for (auto id : { m_ForwardTransparentPassID, m_ForwardPassID, m_LightingPassID,
				m_GeometryPassID, m_PointShadowPassID, m_ShadowPassID })
				passes.RemoveRenderPass(id);
		}
		if (Engine::RenderTargetManager::IsCreated())
		{
			auto& targets = Engine::RenderTargetManager::Get();
			for (const auto& name : m_OwnedRTNames)
				targets.RemoveRenderTarget(name);
		}
	}
	m_ProfilePasses.Free();
	m_OwnedRTNames.clear();
	m_LightingInputs = {};
	m_ShadowDepthName.clear();
	m_PointShadowDepthName.clear();
	m_DepthName.clear();
	m_LightingColorName.clear();
	m_SssDiffuseName.clear();
	m_SceneColorCopyName.clear();
	m_SceneColorMipsName.clear();
	m_Width = m_Height = 0;
	m_DisplayWidth = m_DisplayHeight = 0;

	m_SceneRenderer.Free();

	m_ShadowPassID = Engine::INVALID_PASS_ID;
	m_PointShadowPassID = Engine::INVALID_PASS_ID;
	m_GeometryPassID = Engine::INVALID_PASS_ID;
	m_LightingPassID = Engine::INVALID_PASS_ID;
	m_ForwardPassID = Engine::INVALID_PASS_ID;
	m_ForwardTransparentPassID = Engine::INVALID_PASS_ID;
}

Engine::RenderPipelineProfileResult ViewportDeferredPipeline::Initialize(const Engine::RenderPipelineProfile& profile,
	const std::wstring& viewportPrefix, uint32 width, uint32 height)
{
	if (!m_OwnedRTNames.empty())
		return { {}, {}, "The viewport pipeline is already initialized." };

	auto result = m_ProfilePasses.Initialize(profile, viewportPrefix, width, height);
	if (!result)
		return result;

	if (!m_SceneRenderer.Initialize())
	{
		Free();
		return { {}, "DeferredLighting", "Could not create the lighting pipeline. Check FullscreenQuadVS and LightingPS." };
	}

	m_DisplayWidth = width;
	m_DisplayHeight = height;
	m_Width = width;
	m_Height = height;
	m_AcceptSceneMeshes = true;
	m_OwnedRTNames = m_ProfilePasses.GetTargets();
	m_LightingInputs = m_ProfilePasses.GetLightingInputs();
	m_ShadowDepthName = m_LightingInputs.back();
	m_PointShadowDepthName = m_ProfilePasses.GetPointShadowInput();
	m_LightingColorName = m_ProfilePasses.GetColorTarget();
	m_SssDiffuseName = m_ProfilePasses.GetSssDiffuseTarget();
	m_SceneColorCopyName = m_ProfilePasses.GetSceneColorCopyTarget();
	m_ShadowPassID = m_ProfilePasses.GetPass("DirectionalShadow");
	m_PointShadowPassID = m_ProfilePasses.GetPass("PointShadow");
	m_GeometryPassID = m_ProfilePasses.GetPass("GBuffer");
	m_LightingPassID = m_ProfilePasses.GetPass("DeferredLighting");
	m_ForwardPassID = m_ProfilePasses.GetPass("ForwardOpaque");
	m_ForwardTransparentPassID = m_ProfilePasses.GetPass("ForwardTransparent");
	m_DepthName = Engine::RenderPassManager::Get().GetRenderPassByID(m_GeometryPassID)->GetDepthStencilName();
	return {};
}

void ViewportDeferredPipeline::CreateRenderTargets(uint32 width, uint32 height)
{
	auto& rtm = Engine::RenderTargetManager::Get();

	Engine::RenderTargetDesc gbufferDescs[] = {
		// 0~4: GBuffer (Diffuse, Normal, PBR, Emission, Position)
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R8G8B8A8_UNORM, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_Diffuse" },
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_Normal" },
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R8G8B8A8_UNORM, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_PBR" },
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R11G11B10_UFLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_Emission" },
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R32G32B32A32_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_Position" },
		// 5: ShadowDepth (4096 Atlas)
		{ { 4096, 4096, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::D32_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::DepthStencilTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"ShadowDepth" },
		// 6: Depth
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::D24_UNORM_S8_UINT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::DepthStencilTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"Depth" },
		// 7: LightingColor (HDR 선형 부동소수점 버퍼)
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f, 0.f, 0.f, 1.f) }, m_Prefix + L"LightingColor" },
		// 8: SceneColorCopy (반투명 굴절용 배경 씬 복사 버퍼)
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f, 0.f, 0.f, 1.f) }, m_Prefix + L"SceneColorCopy" },
		// 9: GBuffer RT5 ShadingData (a: Specular Level, rgb: 셰이딩 모델별 값, 이방성 각 정밀도로 16F)
		{ { width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) }, m_Prefix + L"GBuffer_ShadingData" }
	};

	m_OwnedRTNames.clear();
	for (auto& desc : gbufferDescs)
	{
		rtm.CreateRenderTarget(&desc);
		m_OwnedRTNames.push_back(desc.name);
	}

	m_ShadowDepthName = m_OwnedRTNames[5];
	std::copy_n(m_OwnedRTNames.begin(), 5, m_LightingInputs.begin());
	m_LightingInputs[5] = m_OwnedRTNames[9];
	m_LightingInputs.back() = m_ShadowDepthName;
	m_DepthName = m_OwnedRTNames[6];
	m_LightingColorName = m_OwnedRTNames[7];
	m_SceneColorCopyName = m_OwnedRTNames[8];

	// Subsurface 확산광 분리용 두 번째 조명 대상(lightingPS SV_TARGET1). 맨 뒤에 붙여 위 번호를 바꾸지 않는다.
	m_SssDiffuseName = m_Prefix + L"SssDiffuse";
	Engine::RenderTargetDesc sssDesc = {
		{ width, height, 1, 1, 1, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::R16G16B16A16_FLOAT, Engine::ETextureDimension::Texture2D, Engine::ETextureUsage::RenderTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) },
		m_SssDiffuseName
	};
	rtm.CreateRenderTarget(&sssDesc);
	m_OwnedRTNames.push_back(m_SssDiffuseName);

	// 8: PointShadowDepth (Point Light 큐브맵 섀도우)
	m_PointShadowDepthName = m_Prefix + L"PointShadowDepth";
	Engine::RenderTargetDesc pointShadowDesc = {
		{ 1024, 1024, 1, 1, 6, Engine::ETextureSampleCount::TextureSampleCount1, Engine::ETextureFormat::D32_FLOAT, Engine::ETextureDimension::TextureCube, Engine::ETextureUsage::DepthStencilTarget | Engine::ETextureUsage::Sampler, nullptr, 0, false, vec4(0.f) },
		m_PointShadowDepthName
	};
	rtm.CreateRenderTarget(&pointShadowDesc);
	m_OwnedRTNames.push_back(m_PointShadowDepthName);

	// 흐린 굴절(G9) 피라미드: DeferredProfilePasses와 같은 형식(장면 절반 크기, 밉 4단, Compute 쓰기). 만들 수 없으면 반투명 PS가 원본만 쓴다.
	m_SceneColorMipsName.clear();
	const auto& renderer = Engine::Renderer::Get();
	if (renderer.GetRHIType() == Engine::ERHIType::DirectX12 && renderer.GetRHI() && renderer.GetRHI()->GetCapabilities().SupportsCompute)
	{
		Engine::RenderTargetDesc mipsDesc{};
		mipsDesc.name = m_Prefix + L"SceneColorMips";
		mipsDesc.textureDesc.width = SceneColorMipsExtent(width);
		mipsDesc.textureDesc.height = SceneColorMipsExtent(height);
		mipsDesc.textureDesc.mipLevels = 4;
		mipsDesc.textureDesc.format = Engine::ETextureFormat::R16G16B16A16_FLOAT;
		mipsDesc.textureDesc.dimension = Engine::ETextureDimension::Texture2D;
		mipsDesc.textureDesc.usage = Engine::ETextureUsage::Sampler | Engine::ETextureUsage::ComputeReadWrite;
		if (rtm.CreateRenderTarget(&mipsDesc))
		{
			m_OwnedRTNames.push_back(mipsDesc.name);
			m_SceneColorMipsName = mipsDesc.name;
		}
	}
}

void ViewportDeferredPipeline::RegisterRenderPasses()
{
	auto& rpm = Engine::RenderPassManager::Get();
	std::vector<std::wstring> gBufferNames = { m_LightingInputs.begin(), m_LightingInputs.begin() + 6 };

	// 1. ShadowPass (Directional Light 그림자)
	m_ShadowPassID = rpm.RegisterRenderPass(
		m_Prefix + L"ShadowPass", {}, m_ShadowDepthName,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 0, Engine::ERenderSortType::FrontToBack,
		Engine::ERenderPassType::Shadow, Engine::EBlendMode::Opaque | Engine::EBlendMode::Masked);

	// 2. PointShadowPass (Point Light 큐브맵 그림자)
	m_PointShadowPassID = rpm.RegisterRenderPass(
		m_Prefix + L"PointShadowPass", {}, m_PointShadowDepthName,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 0, Engine::ERenderSortType::FrontToBack,
		Engine::ERenderPassType::Shadow, Engine::EBlendMode::Opaque | Engine::EBlendMode::Masked);

	// 3. GeometryPass (프리뷰 파이프라인의 경우 메인 씬 메쉬 유입을 차단하기 위해 acceptedBlendModes를 None으로 설정)
	const Engine::EBlendMode acceptedModes = m_AcceptSceneMeshes ? (Engine::EBlendMode::Opaque | Engine::EBlendMode::Masked) : Engine::EBlendMode::None;
	m_GeometryPassID = rpm.RegisterRenderPass(
		m_Prefix + L"GeometryPass", gBufferNames, m_DepthName,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 0, Engine::ERenderSortType::FrontToBack,
		Engine::ERenderPassType::Geometry, acceptedModes);

	// 4. LightingPass (풀스크린 조명 합성)
	m_LightingPassID = rpm.RegisterRenderPass(
		m_Prefix + L"LightingPass", { m_LightingColorName, m_SssDiffuseName }, L"",
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Clear, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 100, Engine::ERenderSortType::None,
		Engine::ERenderPassType::Lighting, Engine::EBlendMode::None);

	// 5. ForwardPass (포워드 불투명 메쉬 렌더링)
	m_ForwardPassID = rpm.RegisterRenderPass(
		m_Prefix + L"ForwardPass", { m_LightingColorName }, m_DepthName,
		Engine::ERenderPassLoadOperation::RPLO_Load, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Load, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 110, Engine::ERenderSortType::FrontToBack,
		Engine::ERenderPassType::Forward, Engine::EBlendMode::Forward);

	// 6. ForwardTransparentPass (반투명 메쉬 렌더링)
	m_ForwardTransparentPassID = rpm.RegisterRenderPass(
		m_Prefix + L"ForwardTransparentPass", { m_LightingColorName }, m_DepthName,
		Engine::ERenderPassLoadOperation::RPLO_Load, Engine::ERenderPassStoreOperation::RPSO_Store,
		Engine::ERenderPassLoadOperation::RPLO_Load, Engine::ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 120, Engine::ERenderSortType::BackToFront,
		Engine::ERenderPassType::ForwardTransparent,
		Engine::EBlendMode::AlphaBlend | Engine::EBlendMode::Additive | Engine::EBlendMode::NonPremultiplied | Engine::EBlendMode::Decal);

	if (auto* rp = rpm.GetRenderPassByID(m_ForwardTransparentPassID))
	{
		rp->SetPrePassCopy(m_LightingColorName, m_SceneColorCopyName);
		rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 0, m_SceneColorCopyName);
		if (!m_SceneColorMipsName.empty())
		{
			rp->SetPrePassCopyMips(m_SceneColorMipsName);
			rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 18, m_SceneColorMipsName); // 반투명 PS의 t18, space3
		}
		if (m_OwnedRTNames.size() > 4 && !m_OwnedRTNames[4].empty())
			rp->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, m_OwnedRTNames[4]);
	}
}

void ViewportDeferredPipeline::SetUpscalingQuality(Engine::EUpscalingQuality quality)
{
	if (m_UpscalingQuality == quality && !m_DynamicResolutionEnabled)
		return;
	m_UpscalingQuality = quality;
	m_DynamicResolutionEnabled = false;
	m_DynamicResolution.Reset();
	if (m_DisplayWidth > 0 && m_DisplayHeight > 0)
		(void)Resize(m_DisplayWidth, m_DisplayHeight);
}

void ViewportDeferredPipeline::SetDynamicResolutionEnabled(bool enabled)
{
	if (m_DynamicResolutionEnabled == enabled)
		return;
	m_DynamicResolutionEnabled = enabled;
	m_DynamicResolution.Reset();
	if (m_DisplayWidth > 0 && m_DisplayHeight > 0)
		(void)Resize(m_DisplayWidth, m_DisplayHeight);
}

EResult ViewportDeferredPipeline::Resize(uint32 width, uint32 height)
{
	if (width == 0 || height == 0 || m_OwnedRTNames.empty())
		return EResult::InvalidArgument;

	m_DisplayWidth = width;
	m_DisplayHeight = height;
	const auto scaled = m_DynamicResolutionEnabled
		? Engine::ComputeRenderResolution(width, height, Engine::EUpscalingQuality::Custom, m_DynamicResolution.GetCurrentScale())
		: Engine::ComputeRenderResolution(width, height, m_UpscalingQuality);
	const uint32 renderWidth = scaled.RenderWidth > 0 ? scaled.RenderWidth : width;
	const uint32 renderHeight = scaled.RenderHeight > 0 ? scaled.RenderHeight : height;

	auto& rtMgr = Engine::RenderTargetManager::Get();
	bool succeeded = true;

	if (!m_ProfilePasses.GetTargets().empty())
	{
		succeeded = m_ProfilePasses.Resize(renderWidth, renderHeight) == EResult::Success;
	}
	else
	{
		for (const auto& name : m_OwnedRTNames)
		{
			if (name == m_ShadowDepthName || name == m_PointShadowDepthName)
				continue;

			auto* target = rtMgr.GetRenderTarget(name);
			const bool mips = name == m_SceneColorMipsName;
			if (!target || target->Resize(mips ? SceneColorMipsExtent(renderWidth) : renderWidth,
				mips ? SceneColorMipsExtent(renderHeight) : renderHeight) != EResult::Success)
				succeeded = false;
		}
	}

	if (!succeeded) return EResult::Fail;

	m_Width = renderWidth;
	m_Height = renderHeight;
	m_SceneRenderer.SetUpscalingDisplaySize(m_DisplayWidth, m_DisplayHeight);
	return EResult::Success;
}

void ViewportDeferredPipeline::Submit(const CameraBuffer& cameraBuffer, Engine::Scene* targetScene)
{
	Engine::RaytracedShadowOverrides overrides;
	overrides.Viewport = m_RaytracedShadowMode;
	Engine::RaytracedShadowOverrides reflectionOverrides;
	reflectionOverrides.Viewport = m_RaytracedReflectionMode;
	auto projectAA = Engine::EAntiAliasingMode::Inherit;
	auto graphicsAA = Engine::EAntiAliasingMode::Inherit;
	Engine::AmbientOcclusionOverrides occlusionOverrides;
	occlusionOverrides.Viewport = m_AmbientOcclusionMode;
	Engine::RaytracedShadowOverrides probeGIOverrides;
	probeGIOverrides.Viewport = m_ProbeGIMode;
	if (EditorSettingsService::IsCreated())
	{
		const auto& settings = EditorSettingsService::Get();
		overrides.Project = Engine::ToRaytracedShadowMode(settings.GetProjectSettings().RaytracedShadowMode);
		overrides.Graphics = Engine::ToRaytracedShadowMode(settings.GetPreferences().RaytracedShadowMode);
		reflectionOverrides.Project = Engine::ToRaytracedShadowMode(settings.GetProjectSettings().RaytracedReflectionMode);
		reflectionOverrides.Graphics = Engine::ToRaytracedShadowMode(settings.GetPreferences().RaytracedReflectionMode);
		projectAA = Engine::ToAntiAliasingMode(settings.GetProjectSettings().TemporalAAMode);
		graphicsAA = Engine::ToAntiAliasingMode(settings.GetPreferences().TemporalAAMode);
		occlusionOverrides.Project = Engine::ToAmbientOcclusionMode(settings.GetProjectSettings().AmbientOcclusionMode);
		occlusionOverrides.Graphics = Engine::ToAmbientOcclusionMode(settings.GetPreferences().AmbientOcclusionMode);
		probeGIOverrides.Project = Engine::ToRaytracedShadowMode(settings.GetProjectSettings().ProbeGIMode);
		probeGIOverrides.Graphics = Engine::ToRaytracedShadowMode(settings.GetPreferences().ProbeGIMode);
	}
	m_SceneRenderer.SetRaytracedShadowOverrides(overrides);
	m_SceneRenderer.SetRaytracedReflectionOverrides(reflectionOverrides);
	if (m_DynamicResolutionEnabled && Engine::Renderer::IsCreated() && Engine::Renderer::Get().GetRHI())
	{
		const auto& lastMetrics = Engine::Renderer::Get().GetRHI()->GetLastFrameMetrics();
		if (lastMetrics.Available && m_DynamicResolution.Update(lastMetrics.TotalGPUTimeMs))
		{
			if (m_DisplayWidth > 0 && m_DisplayHeight > 0)
				(void)Resize(m_DisplayWidth, m_DisplayHeight);
		}
	}

	m_EffectiveAntiAliasingMode = Engine::ResolveAntiAliasingMode(projectAA, graphicsAA, m_AntiAliasingMode);
	const bool isUpscalingActive = m_DynamicResolutionEnabled
		? (m_DynamicResolution.GetCurrentScale() < 0.999f)
		: (m_UpscalingQuality != Engine::EUpscalingQuality::Native);
	const bool forceTemporalForUpscaling =
		isUpscalingActive && (m_AntiAliasingMode == Engine::EAntiAliasingMode::Inherit);
	m_SceneRenderer.SetTemporalAAEnabled(m_EffectiveAntiAliasingMode == Engine::EAntiAliasingMode::TAA || forceTemporalForUpscaling);
	m_SceneRenderer.SetUpscalingSharpness(isUpscalingActive ? m_UpscalingSharpness : 0.0f);
	m_SceneRenderer.SetAmbientOcclusionOverrides(occlusionOverrides);
	m_SceneRenderer.SetProbeGIOverrides(probeGIOverrides);
	m_SceneRenderer.SetOrderIndependentTransparency(m_OrderIndependentTransparency);
	m_SceneRenderer.SetSubsurfaceScattering(m_SubsurfaceScattering, m_SubsurfaceWidth);

	m_SceneRenderer.Submit(cameraBuffer, targetScene, { m_ShadowPassID, m_PointShadowPassID, m_GeometryPassID,
		m_LightingPassID, m_ForwardPassID, m_ForwardTransparentPassID, m_LightingInputs, m_PointShadowDepthName, m_AcceptSceneMeshes });
}
