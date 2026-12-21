#include "DeferredSceneRenderer.h"
#include "DeferredProfileShaders.h"
#include "PipelineManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "TemporalAA.h"
#include "TimeManager.h"
#include "TemporalUpscaling.h"
#include "UpscalerFactory.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <array>

namespace
{
	// temporalAAPS.hlsl의 TemporalAAParams (b1, space3)
	struct TemporalAAParams
	{
		mat4 ViewProjection{ 1.0f };
		mat4 PreviousViewProjection{ 1.0f };
		mat4 InvViewProjection{ 1.0f };
		vec3 CameraPosition{ 0.0f };
		uint32 HasHistory = 0u;
		vec2 JitterPixels{ 0.0f };
		// 이번 프레임을 섞는 비율. 작을수록 매끈하지만 잔상이 길다. 측정 전 시작값이다.
		f32 StillBlend = 0.06f;
		f32 MovingBlend = 0.15f;
		f32 Sharpness = 0.0f;
		f32 Pad0[3] = { 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(TemporalAAParams) == 240);
	static_assert(offsetof(TemporalAAParams, CameraPosition) == 192);
	static_assert(offsetof(TemporalAAParams, JitterPixels) == 208);

	// temporalAAPS.hlsl의 NO_MOTION
	constexpr f32 NoMotion = 100.0f;

	constexpr const wchar_t* TemporalAAShaderKey = L"Resources/Shader/TemporalAAPS";
	constexpr const wchar_t* TemporalAAShaderFile = L"temporalAAPS.cso";
	constexpr const wchar_t* MotionVectorVSKey = L"Resources/Shader/MotionVectorVS";
	constexpr const wchar_t* MotionVectorVSFile = L"motionVectorVS.cso";
	constexpr const wchar_t* MotionVectorSkinningVSKey = L"Resources/Shader/MotionVectorSkinningVS";
	constexpr const wchar_t* MotionVectorSkinningVSFile = L"motionVectorSkinningVS.cso";
	constexpr const wchar_t* MotionVectorTerrainVSKey = L"Resources/Shader/MotionVectorTerrainVS";
	constexpr const wchar_t* MotionVectorTerrainVSFile = L"motionVectorTerrainVS.cso";
	constexpr const wchar_t* MotionVectorFoliageVSKey = L"Resources/Shader/MotionVectorFoliageVS";
	constexpr const wchar_t* MotionVectorFoliageVSFile = L"motionVectorFoliageVS.cso";
	constexpr const wchar_t* MotionVectorPSKey = L"Resources/Shader/MotionVectorPS";
	constexpr const wchar_t* MotionVectorPSFile = L"motionVectorPS.cso";

	constexpr const wchar_t* DistortionCompositePSKey = L"Resources/Shader/DistortionCompositePS";
	constexpr const wchar_t* DistortionCompositePSFile = L"distortionCompositePS.cso";
	constexpr const wchar_t* SssBlurPSKey = L"Resources/Shader/SssBlurPS";
	constexpr const wchar_t* SssBlurPSFile = L"sssBlurPS.cso";

	// 화면 공간 서브서피스 산란 커널(sssBlurPS.hlsl의 SssBlurParams와 같은 배치)
	constexpr int SssSampleCount = 11;
	struct SssBlurParams
	{
		std::array<vec4, SssSampleCount> Kernel{};
		vec2 Direction{ 1.0f, 0.0f };
		vec2 ProjScale{ 1.0f };
		vec3 CameraPos{ 0.0f };
		f32 Width = 0.0f;
		mat4 InvProjection{ 1.0f };
	};
	static_assert(sizeof(SssBlurParams) == 272);
	// 번짐 폭(월드 길이, m)의 기본값. 머리 크기 정도의 피부에 맞춘 시작값이다.
	constexpr f32 SssDefaultWidth = 0.02f;

	// Jimenez 외의 피부 프로파일(가우시안 5개 합)로 가중치를 만든다. rgb는 합이 1이고 0번이 중심, a는 오프셋이다.
	std::array<vec4, SssSampleCount> BuildSssKernel()
	{
		constexpr float range = 2.0f;
		const vec3 falloff(1.0f, 0.37f, 0.3f);
		const auto gaussian = [](float variance, float r, float falloffChannel)
			{
				const float rr = r / (0.001f + falloffChannel);
				return std::exp(-(rr * rr) / (2.0f * variance)) / (2.0f * 3.14159265f * variance);
			};
		const auto profile = [&](float r)
			{
				vec3 result(0.0f);
				for (int channel = 0; channel < 3; ++channel)
				{
					const float f = falloff[channel];
					result[channel] = 0.100f * gaussian(0.0484f, r, f) + 0.118f * gaussian(0.187f, r, f) +
						0.113f * gaussian(0.567f, r, f) + 0.358f * gaussian(1.99f, r, f) + 0.078f * gaussian(7.41f, r, f);
				}
				return result;
			};

		std::array<vec4, SssSampleCount> kernel{};
		const float step = 2.0f * range / (SssSampleCount - 1);
		for (int i = 0; i < SssSampleCount; ++i)
		{
			const float o = -range + static_cast<float>(i) * step;
			kernel[i].w = range * (o < 0.0f ? -1.0f : 1.0f) * (o * o) / (range * range);
		}
		for (int i = 0; i < SssSampleCount; ++i)
		{
			const float w0 = i > 0 ? std::abs(kernel[i].w - kernel[i - 1].w) : 0.0f;
			const float w1 = i < SssSampleCount - 1 ? std::abs(kernel[i].w - kernel[i + 1].w) : 0.0f;
			const vec3 weight = (w0 + w1) * 0.5f * profile(kernel[i].w);
			kernel[i] = vec4(weight, kernel[i].w);
		}
		// 오프셋 0이 맨 앞에 오도록 옮긴다.
		const vec4 centerSample = kernel[SssSampleCount / 2];
		for (int i = SssSampleCount / 2; i > 0; --i)
			kernel[i] = kernel[i - 1];
		kernel[0] = centerSample;

		vec3 sum(0.0f);
		for (const auto& sample : kernel)
			sum += vec3(sample);
		for (auto& sample : kernel)
			sample = vec4(vec3(sample) / sum, sample.w);
		return kernel;
	}
}

void Engine::DeferredSceneRenderer::SetSubsurfaceScattering(bool enabled, f32 width)
{
	m_SubsurfaceRequested = enabled;
	m_SubsurfaceWidth = std::isfinite(width) ? std::clamp(width, 0.0f, 0.1f) : SssDefaultWidth;
}

bool Engine::DeferredSceneRenderer::EnsureTemporalAAPasses(RenderPassID geometryPass, RenderPassID transparentPass, const std::wstring& prefix)
{
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* geometry = rpm.GetRenderPassByID(geometryPass);
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!geometry || !transparent)
		return false;

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다.
	// 모션 벡터는 G-Buffer 위치만 읽으므로 G-Buffer 직후(조명 앞)에 그린다. 조명 안의 레이트레이싱 반사 누적이 같은 프레임의
	// 이동량을 읽기 위해서다: G-Buffer → 모션 벡터 → 조명 → … → 반투명 → TAA → 후처리
	const auto ensure = [&](RenderPassID& id, const wchar_t* suffix, ERenderPassLoadOperation load, const RenderPass& priorityPass)
		{
			if (id == INVALID_PASS_ID)
			{
				RenderPassDesc desc{};
				desc.name = prefix + suffix;
				desc.priority = priorityPass.GetPriority();
				desc.loadOperation = load;
				desc.passType = ERenderPassType::PostProcess;
				desc.acceptedBlendModes = EBlendMode::None;
				id = rpm.RegisterRenderPass(std::move(desc));
			}
			return id != INVALID_PASS_ID;
		};
	if (!ensure(m_MotionPassID, L"_MotionVectorPass", ERenderPassLoadOperation::RPLO_Clear, *geometry))
		return false;
	// 움직인 반투명 메시의 모션 벡터. 반투명 패스의 깊이를 읽기만 하므로 색·깊이·스텐실을 모두 지우지 않는다.
	// 반드시 TAA 패스보다 먼저 등록한다.
	if (m_TranslucentMotionPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_TranslucentMotionVectorPass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		m_TranslucentMotionPassID = rpm.RegisterRenderPass(std::move(desc));
		if (m_TranslucentMotionPassID == INVALID_PASS_ID)
			return false;
	}
	return ensure(m_TemporalPassID, L"_TemporalAAPass", ERenderPassLoadOperation::RPLO_Load, *transparent);
}

bool Engine::DeferredSceneRenderer::EnsureDistortionPasses(RenderPassID transparentPass, const std::wstring& prefix,
	const std::wstring& colorName, const std::wstring& copyName)
{
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	if (m_DistortionWritePassID == INVALID_PASS_ID)
	{
		RenderPassDesc writeDesc{};
		writeDesc.name = prefix + L"_DistortionWritePass";
		writeDesc.priority = transparent->GetPriority();
		writeDesc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
		writeDesc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		writeDesc.depthStencilName = transparent->GetDepthStencilName();
		writeDesc.sortType = ERenderSortType::None;
		writeDesc.passType = ERenderPassType::Distortion;
		writeDesc.acceptedBlendModes = EBlendMode::Distortion;
		m_DistortionWritePassID = rpm.RegisterRenderPass(std::move(writeDesc));
	}

	if (m_DistortionWritePassID != INVALID_PASS_ID && m_DistortionCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc compositeDesc{};
		compositeDesc.name = prefix + L"_DistortionCompositePass";
		compositeDesc.priority = transparent->GetPriority();
		compositeDesc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		compositeDesc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		compositeDesc.renderTargetNames = { colorName };
		compositeDesc.prePassCopySrcRT = colorName;
		compositeDesc.prePassCopyDstRT = copyName;
		compositeDesc.requireNonEmptyPassID = m_DistortionWritePassID;
		compositeDesc.passType = ERenderPassType::PostProcess;
		compositeDesc.acceptedBlendModes = EBlendMode::None;
		m_DistortionCompositePassID = rpm.RegisterRenderPass(std::move(compositeDesc));
	}

	return m_DistortionWritePassID != INVALID_PASS_ID && m_DistortionCompositePassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitDistortionPasses(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto* writePass = m_DistortionWritePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DistortionWritePassID) : nullptr;
	auto* compositePass = m_DistortionCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DistortionCompositePassID) : nullptr;
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (!writePass || !compositePass || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u || !transparent->HasPrePassCopy())
		return;

	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(colorName);
	if (!color || !targets.GetRenderTarget(copyName))
		return;

	Engine::Shader* compositePS = GetOwnedShader(DistortionCompositePSKey, DistortionCompositePSFile, EShaderType::Fragment, m_DistortionShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!compositePS || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
		return;

	const auto* offsetTarget = EnsureOwnedTarget(colorName + L"_DistortionOffset", ETextureFormat::R16G16_FLOAT,
		color->GetWidth(), color->GetHeight(), m_DistortionOffsetTargetName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!offsetTarget)
		return;

	writePass->SetColorAttachments({ m_DistortionOffsetTargetName });
	writePass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	compositePass->SetColorAttachments({ colorName });
	compositePass->SetPrePassCopy(colorName, copyName);
	compositePass->SetRequireNonEmptyPassID(m_DistortionWritePassID);

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = compositePS->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
		return;

	auto& renderer = Engine::Renderer::Get();
	renderer.RegisterViewportCamera(sceneCamera, writePass, passes.AcceptSceneMeshes, passes.Geometry);

	const std::wstring offsetName = m_DistortionOffsetTargetName;
	renderer.SubmitCustomCommand([this, pipeline, copyName, offsetName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			auto& rtm = RenderTargetManager::Get();
			const auto* sceneCopy = rtm.GetRenderTarget(copyName);
			const auto* offsetRT = rtm.GetRenderTarget(offsetName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);

			const bool succeeded = rhi && sampler && sceneCopy && sceneCopy->GetTexture() && offsetRT && offsetRT->GetTexture() &&
				IsSuccess(rhi->BindPipeline(pipeline)) &&
				IsSuccess(rhi->BindTextureSampler(sceneCopy->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
				IsSuccess(rhi->BindTextureSampler(offsetRT->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1)) &&
				IsSuccess(rhi->Draw(3));
			if (!succeeded && !m_DistortionFailureLogged)
			{
				ENGINE_LOG_ERROR("Distortion composite pass failed.");
				m_DistortionFailureLogged = true;
			}
			return EResult::Success;
		}, m_DistortionCompositePassID);
}

bool Engine::DeferredSceneRenderer::SubmitSubsurfaceScattering(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	const auto setEnabled = [&](bool enabled)
		{
			for (const auto id : { m_SssBlurPassID, m_SssCompositePassID })
				if (auto* pass = id != INVALID_PASS_ID ? rpm.GetRenderPassByID(id) : nullptr)
					pass->SetEnabled(enabled);
		};

	// 조명 패스가 _SssDiffuse를 둘째 대상으로 가지고 있어야 한다. 직교 카메라는 거리 기반 번짐 폭을 정할 수 없어 제외한다.
	const auto* lighting = rpm.GetRenderPassByID(passes.Lighting);
	if (!m_SubsurfaceRequested || m_SubsurfaceWidth <= 0.0f || !lighting || !lighting->IsEnabled() || lighting->GetRenderTargetCount() < 2u || m_SssShaderMissing ||
		!SupportsScreenSpaceAmbientOcclusion(sceneCamera.projMatrix))
	{
		setEnabled(false);
		return false;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = lighting->GetRenderTargetName(0);
	const std::wstring sssName = lighting->GetRenderTargetName(1);
	const auto* color = targets.GetRenderTarget(colorName);
	const auto* sss = targets.GetRenderTarget(sssName);
	Engine::Shader* ps = GetOwnedShader(SssBlurPSKey, SssBlurPSFile, EShaderType::Fragment, m_SssShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!color || !sss || !ps || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
	{
		setEnabled(false);
		return false;
	}
	const auto* temp = EnsureOwnedTarget(colorName + L"_SssBlurTemp", ETextureFormat::R16G16B16A16_FLOAT, color->GetWidth(), color->GetHeight(),
		m_SssTempTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!temp)
	{
		setEnabled(false);
		return false;
	}

	// 조명 패스와 같은 우선순위에 나중에 등록해 조명 → 가로 블러 → 합성 → 포워드 순서를 지킨다.
	if (m_SssBlurPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = colorName + L"_SssBlurPass";
		desc.priority = lighting->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		m_SssBlurPassID = rpm.RegisterRenderPass(std::move(desc));
	}
	if (m_SssBlurPassID != INVALID_PASS_ID && m_SssCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = colorName + L"_SssCompositePass";
		desc.priority = lighting->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		m_SssCompositePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	auto* blurPass = m_SssBlurPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_SssBlurPassID) : nullptr;
	auto* compositePass = m_SssCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_SssCompositePassID) : nullptr;
	if (!blurPass || !compositePass)
	{
		setEnabled(false);
		return false;
	}

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = ETextureFormat::R16G16B16A16_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* blurPipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	// 합성 패스는 같은 셰이더로 HdrColor에 더한다.
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::One;
	pipelineDesc.blendState.dstColor = EBlendFactor::One;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	RHIPipeline* compositePipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!blurPipeline || !compositePipeline)
	{
		setEnabled(false);
		return false;
	}

	blurPass->SetColorAttachments({ m_SssTempTargetName });
	blurPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	compositePass->SetColorAttachments({ colorName });
	blurPass->SetEnabled(true);
	compositePass->SetEnabled(true);

	static const std::array<vec4, SssSampleCount> kernel = BuildSssKernel();
	SssBlurParams params;
	params.Kernel = kernel;
	params.ProjScale = vec2(sceneCamera.projMatrix[0][0], sceneCamera.projMatrix[1][1]);
	params.CameraPos = sceneCamera.cameraPosition;
	params.Width = m_SubsurfaceWidth;
	params.InvProjection = glm::inverse(sceneCamera.projMatrix);

	const std::wstring positionName = passes.LightingInputs[4];
	const std::wstring shadingName = passes.LightingInputs[5];
	const auto submit = [&](RenderPassID passID, RHIPipeline* pipeline, const std::wstring& sourceName, const vec2& direction)
		{
			SssBlurParams passParams = params;
			passParams.Direction = direction;
			renderer.SubmitCustomCommand([this, pipeline, passParams, sourceName, positionName, shadingName](f32, RenderPass*) -> EResult
				{
					auto* rhi = Renderer::Get().GetRHI();
					auto& rtm = RenderTargetManager::Get();
					const auto* source = rtm.GetRenderTarget(sourceName);
					const auto* position = rtm.GetRenderTarget(positionName);
					const auto* shading = rtm.GetRenderTarget(shadingName);
					SamplerDesc samplerDesc{};
					samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
					auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
					const bool succeeded = rhi && sampler && source && source->GetTexture() && position && position->GetTexture() &&
						shading && shading->GetTexture() &&
						IsSuccess(rhi->BindPipeline(pipeline)) &&
						IsSuccess(rhi->BindConstantBuffer(&passParams, sizeof(passParams), 3)) &&
						IsSuccess(rhi->BindTextureSampler(source->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
						IsSuccess(rhi->BindTextureSampler(position->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1)) &&
						IsSuccess(rhi->BindTextureSampler(shading->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 2)) &&
						IsSuccess(rhi->Draw(3));
					if (!succeeded && !m_SssFailureLogged)
					{
						ENGINE_LOG_ERROR("Subsurface scattering pass failed.");
						m_SssFailureLogged = true;
					}
					return EResult::Success;
				}, passID);
		};
	submit(m_SssBlurPassID, blurPipeline, sssName, vec2(1.0f, 0.0f));
	submit(m_SssCompositePassID, compositePipeline, m_SssTempTargetName, vec2(0.0f, 1.0f));
	return true;
}

CameraBuffer Engine::DeferredSceneRenderer::PrepareTemporalAA(const CameraBuffer& camera, Engine::Scene* scene, const DeferredScenePassBindings& passes)
{
	// 쓰지 않는 동안의 이력은 다시 켤 때 이어 쓰지 않는다.
	const auto disable = [&]() -> const CameraBuffer&
		{
			m_TemporalAAActive = false;
			m_FSRActive = false;
			m_UpscaledOutputActive = false;
			m_TemporalJitterNDC = vec2(0.0f);
			m_TemporalHistory.Reset();
			m_MotionHistory.Reset();
			return camera;
		};

	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* geometry = rpm.GetRenderPassByID(passes.Geometry);
	const auto* lighting = rpm.GetRenderPassByID(passes.Lighting);
	const auto* rhi = renderer.GetRHI();
	if (!scene || !passes.AcceptSceneMeshes || !m_TemporalAAEnabled || !SupportsTemporalAA(camera) ||
		!rhi || !rhi->GetCapabilities().SupportsAdvancedDeferredPasses || !geometry || !geometry->IsEnabled() || !lighting || !lighting->IsEnabled() ||
		!transparent || transparent->GetRenderTargetCount() == 0u || !transparent->HasPrePassCopy())
		return disable();

	// 반투명 패스가 쓰고 난 장면 복사 타깃을 이번 프레임의 입력으로 다시 쓴다.
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(colorName);
	if (!color || !targets.GetRenderTarget(copyName) || !targets.GetRenderTarget(passes.LightingInputs[0]) || !targets.GetRenderTarget(passes.LightingInputs[4]))
		return disable();

	Engine::Shader* resolvePS = GetOwnedShader(TemporalAAShaderKey, TemporalAAShaderFile, EShaderType::Fragment, m_TemporalShaderMissing);
	Engine::Shader* motionVS = GetOwnedShader(MotionVectorVSKey, MotionVectorVSFile, EShaderType::Vertex, m_TemporalShaderMissing);
	Engine::Shader* motionSkinningVS = GetOwnedShader(MotionVectorSkinningVSKey, MotionVectorSkinningVSFile, EShaderType::Vertex, m_TemporalShaderMissing);
	Engine::Shader* motionPS = GetOwnedShader(MotionVectorPSKey, MotionVectorPSFile, EShaderType::Fragment, m_TemporalShaderMissing);
	// 지형·식생 셰이더가 없어도 TAA는 켜 두고 해당 물체만 카메라 이동으로 처리한다.
	Engine::Shader* motionTerrainVS = GetOwnedShader(MotionVectorTerrainVSKey, MotionVectorTerrainVSFile, EShaderType::Vertex, m_MotionTerrainShaderMissing);
	Engine::Shader* motionFoliageVS = GetOwnedShader(MotionVectorFoliageVSKey, MotionVectorFoliageVSFile, EShaderType::Vertex, m_MotionFoliageShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!resolvePS || !motionVS || !motionSkinningVS || !motionPS || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
		return disable();

	const uint32 width = color->GetWidth();
	const uint32 height = color->GetHeight();
	const uint32 dispW = m_UpscalingDisplayWidth > 0u ? m_UpscalingDisplayWidth : width;
	const uint32 dispH = m_UpscalingDisplayHeight > 0u ? m_UpscalingDisplayHeight : height;
	const bool isUpscaling = (dispW != width || dispH != height);

	// _MotionVectors·_ReactiveMask는 내부 렌더 해상도, _TemporalColor0/1(NativeTSR 히스토리)은 출력 해상도(DisplayW x DisplayH)로 생성한다.
	struct TargetInfo { const wchar_t* Suffix; ETextureFormat Format; vec4 ClearColor; ETextureUsage Usage; uint32 Width; uint32 Height; };
	const TargetInfo targetInfos[TemporalTargetCount] = {
		{ L"_MotionVectors", ETextureFormat::R16G16_FLOAT, vec4(NoMotion, NoMotion, 0.0f, 0.0f),
			ETextureUsage::RenderTarget | ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite, width, height },
		{ L"_TemporalColor0", ETextureFormat::R16G16B16A16_FLOAT, vec4(0.0f),
			ETextureUsage::RenderTarget | ETextureUsage::Sampler, dispW, dispH },
		{ L"_TemporalColor1", ETextureFormat::R16G16B16A16_FLOAT, vec4(0.0f),
			ETextureUsage::RenderTarget | ETextureUsage::Sampler, dispW, dispH },
		{ L"_ReactiveMask", ETextureFormat::R8_UNORM, vec4(0.0f),
			ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite, width, height },
	};
	for (int index = 0; index < TemporalTargetCount; ++index)
	{
		if (!EnsureOwnedTarget(colorName + targetInfos[index].Suffix, targetInfos[index].Format,
			targetInfos[index].Width, targetInfos[index].Height, m_TemporalTargetNames[index],
			targetInfos[index].Usage, targetInfos[index].ClearColor))
			return disable();
	}
	if (!EnsureTemporalAAPasses(passes.Geometry, passes.ForwardTransparent, colorName))
		return disable();
	auto* motionPass = rpm.GetRenderPassByID(m_MotionPassID);
	auto* temporalPass = rpm.GetRenderPassByID(m_TemporalPassID);
	if (!motionPass || !temporalPass)
		return disable();

	// 업스케일링(FSR 또는 NativeTSR) 시 출력 해상도 공용 타깃(_FSROutput)을 확보한다.
	bool hasUpscaledRT = false;
	if (isUpscaling || m_UpscalerBackend == EUpscalerBackend::FSR)
	{
		if (m_FSROutputRTName.empty())
			m_FSROutputRTName = colorName + L"_FSROutput";
		auto& rtMgr = RenderTargetManager::Get();
		auto* upscaledRT = rtMgr.GetRenderTarget(m_FSROutputRTName);
		if (!upscaledRT)
		{
			RenderTargetDesc outDesc{};
			outDesc.name = m_FSROutputRTName;
			outDesc.textureDesc.width = dispW;
			outDesc.textureDesc.height = dispH;
			outDesc.textureDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
			outDesc.textureDesc.dimension = ETextureDimension::Texture2D;
			outDesc.textureDesc.arraySize = 1;
			outDesc.textureDesc.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget | ETextureUsage::ComputeReadWrite;
			upscaledRT = rtMgr.CreateRenderTarget(&outDesc);
		}
		else if (upscaledRT->GetTexture() &&
			(upscaledRT->GetTexture()->GetWidth() != dispW || upscaledRT->GetTexture()->GetHeight() != dispH))
		{
			(void)upscaledRT->Resize(dispW, dispH);
		}
		hasUpscaledRT = upscaledRT && upscaledRT->GetTexture() && upscaledRT->GetTexture()->GetNativeHandle();
	}
	const bool useUpscaledTarget = isUpscaling && hasUpscaledRT;
	m_UpscaledOutputActive = useUpscaledTarget;

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = resolvePS->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 2;
	pipelineDesc.colorAttachmentFormats[0] = useUpscaledTarget ? ETextureFormat::R16G16B16A16_FLOAT : color->GetFormat();
	pipelineDesc.colorAttachmentFormats[1] = ETextureFormat::R16G16B16A16_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
		return disable();

	const auto frame = m_TemporalHistory.Begin(camera, scene, dispW, dispH);
	const uint32 jitterPhases = ComputeTemporalJitterPhaseCount(width, dispW);
	const vec2 jitter = TemporalJitterPixels(frame.FrameIndex, jitterPhases);
	const CameraBuffer jittered = MakeJitteredCamera(camera, jitter, width, height);
	const std::wstring historyName = m_TemporalTargetNames[TemporalColor0 + frame.ReadIndex];
	const std::wstring writeName = m_TemporalTargetNames[TemporalColor0 + frame.WriteIndex];
	motionPass->SetColorAttachments({ m_TemporalTargetNames[TemporalMotion] });
	auto* translucentMotionPass = rpm.GetRenderPassByID(m_TranslucentMotionPassID);
	if (!translucentMotionPass)
		return disable();
	translucentMotionPass->SetColorAttachments({ m_TemporalTargetNames[TemporalMotion] });
	translucentMotionPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	temporalPass->SetColorAttachments({ useUpscaledTarget ? m_FSROutputRTName : colorName, writeName });
	temporalPass->SetPrePassCopy(colorName, copyName);

	// 1. 움직인 물체의 모션 벡터. 실패해도 카메라 이동만 반영하고 계속한다.
	MotionVectorInfo motionInfo;
	motionInfo.geometryPass = passes.Geometry;
	motionInfo.transparentPass = passes.ForwardTransparent;
	motionInfo.jitteredViewProjection = jittered.viewProjMatrix;
	motionInfo.viewProjection = camera.viewProjMatrix;
	motionInfo.previousViewProjection = frame.PrevViewProjection;
	motionInfo.staticVertexShader = motionVS;
	motionInfo.skinnedVertexShader = motionSkinningVS;
	motionInfo.terrainVertexShader = motionTerrainVS;
	motionInfo.foliageVertexShader = motionFoliageVS;
	motionInfo.pixelShader = motionPS;
	motionInfo.camera = jittered;
	motionInfo.camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
	motionInfo.previousTime = frame.Valid ? m_PreviousMotionTime : motionInfo.camera.time;
	m_PreviousMotionTime = motionInfo.camera.time;
	motionInfo.draw = frame.Valid;
	renderer.SubmitCustomCommand([this, motionInfo, positionName = passes.LightingInputs[4]](f32, RenderPass* pass) mutable -> EResult
		{
			const auto* position = RenderTargetManager::Get().GetRenderTarget(positionName);
			motionInfo.position = position ? position->GetTexture() : nullptr;
			if (IsFailure(Renderer::Get().RenderMotionVectors(motionInfo, m_MotionHistory, pass)) && !m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Motion vectors were not drawn; moving objects are treated as static by temporal anti-aliasing.");
				m_TemporalFailureLogged = true;
			}
			return EResult::Success;
		}, m_MotionPassID);

	// 1-1. 움직인 반투명 메시의 모션 벡터 및 R8_UNORM Reactive Mask 생성.
	// 이 시점에 copyName은 불투명 전용 HDR 색, colorName은 반투명/파티클/수면 합성 후 HDR 색이다.
	RHIPipeline* reactiveMaskPipeline = GetRaytracingPipeline(
		L"Resources/Shader/generateReactiveMaskCS", L"generateReactiveMaskCS.cso", m_GenerateReactiveMaskShaderMissing);
	motionInfo.translucentPhase = true;
	renderer.SubmitCustomCommand([this, motionInfo, positionName = passes.LightingInputs[4],
		reactiveMaskPipeline, copyName, colorName, reactiveName = m_TemporalTargetNames[TemporalReactive], width, height](f32, RenderPass* pass) mutable -> EResult
		{
			const auto* position = RenderTargetManager::Get().GetRenderTarget(positionName);
			motionInfo.position = position ? position->GetTexture() : nullptr;
			if (IsFailure(Renderer::Get().RenderMotionVectors(motionInfo, m_MotionHistory, pass)) && !m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Translucent motion vectors were not drawn; moving translucent objects are treated as static by temporal anti-aliasing.");
				m_TemporalFailureLogged = true;
			}
			if (reactiveMaskPipeline)
			{
				auto* rhi = Renderer::Get().GetRHI();
				auto& rtMgr = RenderTargetManager::Get();
				auto* opaqueRT = rtMgr.GetRenderTarget(copyName);
				auto* finalRT = rtMgr.GetRenderTarget(colorName);
				auto* reactiveRT = rtMgr.GetRenderTarget(reactiveName);
				if (rhi && opaqueRT && opaqueRT->GetTexture() && finalRT && finalRT->GetTexture() && reactiveRT && reactiveRT->GetTexture())
				{
					RHI::RHIResourceBarrier barriers[3]{};
					barriers[0] = { opaqueRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					barriers[1] = { finalRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					barriers[2] = { reactiveRT->GetTexture(), nullptr, RHI::ERHIResourceState::UnorderedAccess, false };
					(void)rhi->ResourceBarriers(barriers, 3);

					EResult status = rhi->BindPipeline(reactiveMaskPipeline);
					if (status == EResult::Success) status = rhi->BindTexture(opaqueRT->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS + 0);
					if (status == EResult::Success) status = rhi->BindTexture(finalRT->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS + 1);
					if (status == EResult::Success) status = rhi->BindComputeStorageTexture(reactiveRT->GetTexture(), 0, 0);
					if (status == EResult::Success) status = rhi->Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u);
					if (status == EResult::Success) status = rhi->ResourceBarrierUAV(reactiveRT->GetTexture());
					rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
					rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1);
					rhi->InvalidatePipelineBinding(reactiveMaskPipeline);
				}
			}
			return EResult::Success;
		}, m_TranslucentMotionPassID);

	// 2. 이전 결과와 섞어 장면 색과 다음 프레임의 이력에 함께 쓴다.
	TemporalAAParams params{};
	params.ViewProjection = camera.viewProjMatrix;
	params.PreviousViewProjection = frame.PrevViewProjection;
	// 깊이는 지터가 적용된 좌표로 복원하고, 이동량은 지터를 뺀 두 행렬로 구한다.
	params.InvViewProjection = jittered.invViewProjMatrix;
	params.CameraPosition = camera.cameraPosition;
	params.HasHistory = frame.Valid ? 1u : 0u;
	params.JitterPixels = jitter;
	params.Sharpness = std::clamp(m_UpscalingSharpness, 0.0f, 1.0f);
	const std::array<std::wstring, 6> inputs{ passes.LightingInputs[0], copyName, historyName, m_TemporalTargetNames[TemporalMotion], passes.LightingInputs[4], m_TemporalTargetNames[TemporalReactive] };

	// AMD FidelityFX FSR 경로 준비 (출력 타깃은 위에서 이미 확보됨)
	bool tryFSR = false;
	const std::wstring depthRTName = transparent->GetDepthStencilName();
	if (m_UpscalerBackend == EUpscalerBackend::FSR && hasUpscaledRT && !depthRTName.empty() && Renderer::IsCreated() && Renderer::Get().GetRHI())
	{
		RHI* rhi = Renderer::Get().GetRHI();
		if (QueryUpscalerSupport(rhi).FSRSupported)
		{
			if (!m_ExternalUpscaler || m_ExternalUpscaler->GetBackend() != EUpscalerBackend::FSR)
				m_ExternalUpscaler = CreateExternalUpscaler(EUpscalerBackend::FSR, rhi);

			if (m_ExternalUpscaler &&
				(m_ExternalUpscalerWidth != dispW || m_ExternalUpscalerHeight != dispH))
			{
				if (m_ExternalUpscaler->Initialize(*rhi, dispW, dispH))
				{
					m_ExternalUpscalerWidth = dispW;
					m_ExternalUpscalerHeight = dispH;
				}
				else
				{
					m_ExternalUpscaler.reset();
					m_ExternalUpscalerWidth = m_ExternalUpscalerHeight = 0;
				}
			}

			tryFSR = m_ExternalUpscaler != nullptr;
		}
	}
	m_FSRActive = tryFSR;
	if (tryFSR)
		m_UpscaledOutputActive = true;
	RHIPipeline* resolveMotionPipeline = tryFSR
		? GetRaytracingPipeline(L"Resources/Shader/resolveCameraMotionCS", L"resolveCameraMotionCS.cso", m_ResolveCameraMotionShaderMissing)
		: nullptr;

	const vec4 nearCorner = camera.invProjMatrix * vec4(0.0f, 0.0f, 0.0f, 1.0f);
	const vec4 farCorner = camera.invProjMatrix * vec4(0.0f, 0.0f, 1.0f, 1.0f);
	const f32 cameraNear = std::abs(nearCorner.w) > 1e-6f ? std::abs(nearCorner.z / nearCorner.w) : 0.1f;
	const f32 cameraFar = std::abs(farCorner.w) > 1e-6f ? std::abs(farCorner.z / farCorner.w) : 1000.0f;
	const f32 cameraFovY = std::abs(camera.projMatrix[1][1]) > 1e-5f
		? 2.0f * std::atan(1.0f / std::abs(camera.projMatrix[1][1]))
		: 1.0472f;

	renderer.SubmitCustomCommand([this, pipeline, resolveMotionPipeline, params, inputs, tryFSR, depthRTName, width, height, dispW, dispH,
		cameraNear, cameraFar, cameraFovY, resetHistory = !frame.Valid](f32 dt, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			if (tryFSR && rhi && m_ExternalUpscaler)
			{
				auto& rtMgr = RenderTargetManager::Get();
				auto* diffuseRT = rtMgr.GetRenderTarget(inputs[0]);
				auto* colorRT = rtMgr.GetRenderTarget(inputs[1]);
				auto* depthRT = rtMgr.GetRenderTarget(depthRTName);
				auto* motionRT = rtMgr.GetRenderTarget(inputs[3]);
				auto* posRT = rtMgr.GetRenderTarget(inputs[4]);
				auto* reactiveRT = rtMgr.GetRenderTarget(inputs[5]);
				auto* outRT = rtMgr.GetRenderTarget(m_FSROutputRTName);
				if (colorRT && colorRT->GetTexture() && depthRT && depthRT->GetTexture() &&
					motionRT && motionRT->GetTexture() && outRT && outRT->GetTexture())
				{
					if (resolveMotionPipeline && diffuseRT && diffuseRT->GetTexture() && posRT && posRT->GetTexture())
					{
						RHI::RHIResourceBarrier motionPrepBarriers[3]{};
						motionPrepBarriers[0] = { diffuseRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
						motionPrepBarriers[1] = { posRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
						motionPrepBarriers[2] = { motionRT->GetTexture(), nullptr, RHI::ERHIResourceState::UnorderedAccess, false };
						(void)rhi->ResourceBarriers(motionPrepBarriers, 3);

						struct ResolveCameraMotionCB
						{
							mat4 ViewProjection;
							mat4 PreviousViewProjection;
							mat4 InvViewProjection;
							vec3 CameraPosition;
							uint32 HasHistory;
						};
						ResolveCameraMotionCB motionCB{};
						motionCB.ViewProjection = params.ViewProjection;
						motionCB.PreviousViewProjection = params.PreviousViewProjection;
						motionCB.InvViewProjection = params.InvViewProjection;
						motionCB.CameraPosition = params.CameraPosition;
						motionCB.HasHistory = params.HasHistory;

						EResult motionStatus = rhi->BindPipeline(resolveMotionPipeline);
						if (motionStatus == EResult::Success) motionStatus = rhi->BindTexture(diffuseRT->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS + 0);
						if (motionStatus == EResult::Success) motionStatus = rhi->BindTexture(posRT->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS + 1);
						if (motionStatus == EResult::Success) motionStatus = rhi->BindComputeStorageTexture(motionRT->GetTexture(), 0, 0);
						if (motionStatus == EResult::Success) motionStatus = rhi->BindConstantBuffer(&motionCB, sizeof(motionCB), 2);
						if (motionStatus == EResult::Success) motionStatus = rhi->Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u);
						if (motionStatus == EResult::Success) motionStatus = rhi->ResourceBarrierUAV(motionRT->GetTexture());
						rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
						rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1);
						rhi->InvalidatePipelineBinding(resolveMotionPipeline);
					}

					RHI::RHIResourceBarrier preBarriers[5]{};
					uint32 preCount = 4;
					preBarriers[0] = { colorRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[1] = { depthRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[2] = { motionRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[3] = { outRT->GetTexture(), nullptr, RHI::ERHIResourceState::UnorderedAccess, false };
					if (reactiveRT && reactiveRT->GetTexture())
						preBarriers[preCount++] = { reactiveRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					(void)rhi->ResourceBarriers(preBarriers, preCount);

					UpscalerDispatchDesc fsrDesc{};
					fsrDesc.ColorInput = colorRT->GetTexture();
					fsrDesc.DepthInput = depthRT->GetTexture();
					fsrDesc.MotionVectors = motionRT->GetTexture();
					fsrDesc.ReactiveMask = (reactiveRT && reactiveRT->GetTexture()) ? reactiveRT->GetTexture() : nullptr;
					fsrDesc.OutputColor = outRT->GetTexture();
					fsrDesc.RenderWidth = width;
					fsrDesc.RenderHeight = height;
					fsrDesc.DisplayWidth = dispW;
					fsrDesc.DisplayHeight = dispH;
					fsrDesc.JitterOffsetPixels = params.JitterPixels;
					fsrDesc.DeltaTimeSeconds = dt > 0.0f ? dt : 0.016f;
					fsrDesc.Sharpness = params.Sharpness;
					fsrDesc.CameraNear = cameraNear;
					fsrDesc.CameraFar = cameraFar;
					fsrDesc.CameraFovY = cameraFovY;
					fsrDesc.ResetHistory = resetHistory;

					const bool fsrOk = m_ExternalUpscaler->Dispatch(*rhi, fsrDesc);
					RHI::RHIResourceBarrier postBarrier{ outRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					(void)rhi->ResourceBarriers(&postBarrier, 1);
					if (fsrOk)
					{
						m_TemporalHistory.Commit();
						return EResult::Success;
					}
				}
				m_FSRActive = false;
			}

			if (rhi)
			{
				if (const auto* reactiveRT = RenderTargetManager::Get().GetRenderTarget(inputs[5]); reactiveRT && reactiveRT->GetTexture())
				{
					RHI::RHIResourceBarrier reactiveBarrier{ reactiveRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					(void)rhi->ResourceBarriers(&reactiveBarrier, 1);
				}
			}
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			bool succeeded = rhi && sampler && IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3));
			for (uint32 index = 0; succeeded && index < inputs.size(); ++index)
			{
				const auto* input = RenderTargetManager::Get().GetRenderTarget(inputs[index]);
				succeeded = input && input->GetTexture() && IsSuccess(rhi->BindTextureSampler(input->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + index));
			}
			succeeded = succeeded && IsSuccess(rhi->Draw(3));
			if (succeeded)
			{
				m_TemporalHistory.Commit();
			}
			else if (!m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Temporal anti-aliasing was not applied.");
				m_TemporalFailureLogged = true;
			}
			return EResult::Success;
		}, m_TemporalPassID);

	m_TemporalAAActive = true;
	m_TemporalJitterNDC = TemporalJitterNDC(jitter, width, height);
	return jittered;
}
