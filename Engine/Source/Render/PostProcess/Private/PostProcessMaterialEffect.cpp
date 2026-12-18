#include "PostProcessMaterialEffect.h"
#include "ResourceManager.h"
#include "PipelineManager.h"
#include "Renderer.h"
#include "RenderTargetManager.h"
#include "SamplerManager.h"
#include "RHI.h"
#include "PostProcessPipeline.h"

void PostProcessMaterialEffect::Initialize(const wstring& prefix)
{
	if (!m_Material) return;

	ResourceManager& rm = ResourceManager::Get();

	RHIPipelineDesc pd = {};
	pd.pipelineType = EPipelineType::Graphics;

	// 머티리얼에 지정된 PostProcess용 VS가 있으면 사용, 없으면 기본 FullscreenQuadVS 사용
	Shader* vs = m_Material->GetVertexShader(ERenderPassType::PostProcess);
	if (!vs) vs = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS").Get();

	Shader* ps = m_Material->GetPixelShader(ERenderPassType::PostProcess);
	if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader())
		return;

	pd.vertexShader = vs->GetRHIShader();
	pd.pixelShader = ps->GetRHIShader();
	pd.colorAttachmentCount = 1;
	pd.colorAttachmentFormats[0] = WritesHdr() ? PostProcessPipeline::HdrFormat : ETextureFormat::R8G8B8A8_UNORM;
	pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pd.depthStencilState.depthTestEnable = false;
	pd.depthStencilState.depthWriteEnable = false;
	pd.topology = ETopology::TriangleList;
	pd.cullMode = m_Material->GetCullMode();
	pd.blendState = m_Material->GetBlendState();

	m_Pipeline = PipelineManager::Get().GetOrCreatePipeline(pd);
	m_PipelinePixelShader = m_Pipeline ? ps : nullptr;

	UpdateParameterBuffer();
}

void PostProcessMaterialEffect::Free()
{
	m_Pipeline = nullptr;
	m_PipelinePixelShader = nullptr;
}

void PostProcessMaterialEffect::SetSceneInputs(const PostProcessSceneInputs* inputs)
{
	// SubmitPass가 이름과 카메라를 복사해 가므로 포인터 수명과 무관하다.
	m_HasSceneInputs = inputs != nullptr;
	m_SceneInputs = inputs ? *inputs : PostProcessSceneInputs{};
}

void PostProcessMaterialEffect::UpdateParameterBuffer()
{
	if (!m_Material) return;

	const auto& params = m_Material->GetParameters();
	if (params.empty())
	{
		m_ParamBuffer.clear();
		return;
	}

	size_t maxEnd = 0;
	for (const auto& [name, param] : params)
	{
		const size_t end = param.offset + param.data.size();
		if (end > maxEnd) maxEnd = end;
	}

	if (maxEnd == 0) return;

	const size_t alignedSize = (maxEnd + 15) & ~15;
	if (m_ParamBuffer.size() != alignedSize)
		m_ParamBuffer.assign(alignedSize, 0);

	for (const auto& [name, param] : params)
	{
		if (param.offset + param.data.size() <= m_ParamBuffer.size())
		{
			memcpy(m_ParamBuffer.data() + param.offset, param.data.data(), param.data.size());
		}
	}
}

EResult PostProcessMaterialEffect::SubmitPass(f32 dt, RenderPassID passID, const wstring& sourceRT)
{
	if (!m_Material) return EResult::Fail;
	const bool graphMaterial = IsGraphMaterial();
	if (graphMaterial && m_Material->GetPixelShader(ERenderPassType::PostProcess) != m_PipelinePixelShader)
		Initialize(L"");
	if (!m_Pipeline) return EResult::Fail;

	if (graphMaterial)
	{
		// 그래프 머티리얼: 재질 상수(b0, space3)·텍스처는 Bind(2), 장면 위치·법선은 t1·t2, space3, 카메라는 b0, space0.
		const bool hasScene = m_HasSceneInputs;
		Renderer::Get().SubmitCustomCommand([this, capturedRead = sourceRT, hasScene, camera = m_SceneInputs.Camera,
			positionRT = m_SceneInputs.PositionRT, normalRT = m_SceneInputs.NormalRT](f32, RenderPass*) -> EResult
			{
				auto& targets = RenderTargetManager::Get();
				auto* src = targets.GetRenderTarget(capturedRead);
				auto* rhi = Renderer::Get().GetRHI();
				if (!src || !src->GetTexture() || !rhi) return EResult::Fail;
				SamplerDesc clampDesc{};
				clampDesc.AddressU = clampDesc.AddressV = clampDesc.AddressW = ESamplerAddressMode::Clamp;
				auto* sampler = SamplerManager::Get().GetOrCreateSampler(clampDesc);
				const auto* position = hasScene ? targets.GetRenderTarget(positionRT) : nullptr;
				const auto* normal = hasScene && !normalRT.empty() ? targets.GetRenderTarget(normalRT) : nullptr;
				// 장면 입력이 없으면 빈 SRV를 묶어 위치·법선이 0(하늘)으로 읽힌다.
				const auto bindScene = [&](const RenderTarget* target, uint32 slot)
				{
					return target && target->GetTexture() ? rhi->BindTextureSampler(target->GetTexture(), sampler, slot) : rhi->BindTexture(nullptr, slot);
				};
				if (IsFailure(rhi->BindPipeline(m_Pipeline)) || IsFailure(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) ||
					IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS)) ||
					IsFailure(bindScene(position, MAX_MATERIAL_TEXTURE_SLOTS + 1)) || IsFailure(bindScene(normal, MAX_MATERIAL_TEXTURE_SLOTS + 2)) ||
					IsFailure(m_Material->Bind(2)))
					return EResult::Fail;
				return rhi->Draw(3);
			}, passID);
		return EResult::Success;
	}

	UpdateParameterBuffer();

	Renderer::Get().SubmitCustomCommand([this, capturedRead = sourceRT](f32 dt, RenderPass* pass) -> EResult
		{
			auto* src = RenderTargetManager::Get().GetRenderTarget(capturedRead);
			if (!src || !src->GetTexture()) return EResult::Fail;

			auto* rhi = Renderer::Get().GetRHI();
			SamplerDesc clampDesc{};
			clampDesc.AddressU = ESamplerAddressMode::Clamp;
			clampDesc.AddressV = ESamplerAddressMode::Clamp;
			clampDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(clampDesc);

			// 1. 이전 패스 출력 화면 텍스처 바인딩 (space3, t0 / slot 16)
			if (IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS)))
				return EResult::Fail;

			// 2. 머티리얼이 보유한 추가 텍스처(예: 톤매핑 3D LUT Strip) 바인딩 (space1, t0~t15). 없으면 슬롯 0을 명시적으로 비워 잔류 SRV를 차단한다.
			if (!m_Material->GetTextureBindings().empty())
			{
				if (IsFailure(m_Material->Bind(2)))
					return EResult::Fail;
			}
			else
			{
				(void)rhi->BindTexture(nullptr, 0);
			}

			// 3. 머티리얼 파라미터 상수 버퍼 바인딩 (space3, b0 / slot 2)
			if (!m_ParamBuffer.empty())
			{
				if (IsFailure(rhi->BindConstantBuffer(m_ParamBuffer.data(), static_cast<uint32>(m_ParamBuffer.size()), 2)))
					return EResult::Fail;
			}

			// 4. 파이프라인 바인딩 및 풀스크린 Quad 드로우
			if (IsFailure(rhi->BindPipeline(m_Pipeline)))
				return EResult::Fail;

			return rhi->Draw(3);
		}, passID);

	return EResult::Success;
}