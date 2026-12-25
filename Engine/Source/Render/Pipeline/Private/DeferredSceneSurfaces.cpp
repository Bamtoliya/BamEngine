#include "DeferredSceneRenderer.h"
#include "RenderDomainHooks.h"
#include "DecalCollector.h"
#include "DeferredProfileShaders.h"
#include "Mesh.h"
#include "DepthOfField.h"
#include "PipelineManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneManager.h"
#include "TimeManager.h"
#include <algorithm>
#include <cmath>
#include <utility>
#include <limits>
#include <vector>

namespace
{
	// decal.hlsli의 DecalParams (b1, space3)
	struct DecalParams
	{
		mat4 BoxToWorld{ 1.0f };
		mat4 WorldToBox{ 1.0f };
		vec4 BaseColor{ 1.0f };
		vec3 AxisX{ 1.0f, 0.0f, 0.0f };
		f32 Opacity = 1.0f;
		vec3 AxisY{ 0.0f, 1.0f, 0.0f };
		f32 NormalOpacity = 1.0f;
		vec3 AxisZ{ 0.0f, 0.0f, 1.0f };
		f32 PBROpacity = 0.0f;
		vec2 AngleFadeRange{ 0.0f, 1.0f };
		f32 DepthFade = 0.1f;
		f32 Roughness = 0.5f;
		f32 Metallic = 0.0f;
		uint32 TextureFlags = 0u;
		vec2 Padding{ 0.0f };
		vec4 UVScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(DecalParams) == 240);
	static_assert(offsetof(DecalParams, BaseColor) == 128);
	static_assert(offsetof(DecalParams, AxisZ) == 176);
	static_assert(offsetof(DecalParams, AngleFadeRange) == 192);
	static_assert(offsetof(DecalParams, TextureFlags) == 212);
	static_assert(offsetof(DecalParams, UVScaleOffset) == 224);

	// decal.hlsli의 DECAL_HAS_*_TEXTURE
	constexpr Engine::uint32 DecalHasBaseColorTexture = 1u << 0u;
	constexpr Engine::uint32 DecalHasNormalTexture = 1u << 1u;
	constexpr Engine::uint32 DecalNormalTextureBC5 = 1u << 3u;
	constexpr Engine::uint32 DecalHasPBRTexture = 1u << 2u;

	constexpr const wchar_t* DecalVSKey = L"Resources/Shader/DecalVS";
	constexpr const wchar_t* DecalVSFile = L"decalVS.cso";
	constexpr const wchar_t* DecalPSKey = L"Resources/Shader/DecalPS";
	constexpr const wchar_t* DecalPSFile = L"decalPS.cso";

	vec3 NormalizedAxis(const vec3& axis)
	{
		const f32 lengthSquared = glm::dot(axis, axis);
		return lengthSquared > 1e-12f ? axis / std::sqrt(lengthSquared) : vec3(0.0f);
	}

	// 데칼 한 개의 상수. TextureFlags는 호출자가 실제로 묶은 텍스처에 맞춰 채운다. 부피가 없는 상자면 false.
	bool TryMakeDecalParams(const Engine::DecalDrawData& decal, DecalParams& params)
	{
		if (!Engine::TryGetDecalWorldToBox(decal.BoxToWorld, params.WorldToBox))
			return false;
		params.BoxToWorld = decal.BoxToWorld;
		params.BaseColor = decal.BaseColor;
		params.AxisX = NormalizedAxis(vec3(decal.BoxToWorld[0]));
		params.AxisY = NormalizedAxis(vec3(decal.BoxToWorld[1]));
		params.AxisZ = NormalizedAxis(vec3(decal.BoxToWorld[2]));
		params.Opacity = decal.Opacity;
		params.NormalOpacity = decal.NormalOpacity;
		params.PBROpacity = decal.PBROpacity;
		params.AngleFadeRange = Engine::GetDecalAngleFadeRange(decal.MaxAngle);
		params.DepthFade = decal.DepthFade;
		params.Roughness = decal.Roughness;
		params.Metallic = decal.Metallic;
		params.UVScaleOffset = decal.UVScaleOffset;
		return true;
	}

	constexpr const wchar_t* DecalForwardVSKey = L"Resources/Shader/DecalForwardVS";
	constexpr const wchar_t* DecalForwardVSFile = L"decalForwardVS.cso";
	constexpr const wchar_t* DecalForwardPSKey = L"Resources/Shader/DecalForwardPS";
	constexpr const wchar_t* DecalForwardPSFile = L"decalForwardPS.cso";
	// 반투명 메시 한 배치의 인스턴스 수와 한 프레임의 드로우 수 상한. 넘친 메시는 데칼을 받지 못한다.
	constexpr size_t MaxForwardDecalBatch = 1024u;
	constexpr Engine::uint32 MaxForwardDecalDraws = 4096u;

	// translucentDepthPS.hlsl의 TranslucentDepthParams
	struct TranslucentDepthParams
	{
		Engine::vec3 CameraPosition{ 0.0f };
		Engine::f32 Padding0 = 0.0f;
		Engine::vec3 CameraForward{ 0.0f, 0.0f, 1.0f };
		Engine::f32 Padding1 = 0.0f;
	};
	static_assert(sizeof(TranslucentDepthParams) == 32);
	constexpr const wchar_t* TranslucentDepthPSKey = L"Resources/Shader/TranslucentDepthPS";
	constexpr const wchar_t* TranslucentDepthPSFile = L"translucentDepthPS.cso";
	constexpr Engine::uint32 MaxTranslucentDepthDraws = 4096u;

	constexpr const wchar_t* OitCompositePSKey = L"Resources/Shader/OitCompositePS";
	constexpr const wchar_t* OitCompositePSFile = L"oitCompositePS.cso";
}

void Engine::DeferredSceneRenderer::SubmitDecalPass(const CameraBuffer& sceneCamera, Engine::Scene* scene, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* decalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
	const auto disable = [&]()
		{
			if (decalPass)
				decalPass->SetEnabled(false);
		};

	const auto* geometry = rpm.GetRenderPassByID(passes.Geometry);
	const auto* rhi = renderer.GetRHI();
	if (!geometry || !geometry->IsEnabled() || !rhi || !rhi->GetCapabilities().SupportsAdvancedDeferredPasses || m_DecalShaderMissing)
		return disable();

	// 메인 뷰포트는 활성 씬 전체, 독립 프리뷰는 자기 씬의 데칼만 모은다(그림자 광원과 같은 규칙).
	m_Decals.clear();
	std::vector<Engine::Scene*> scenes;
	if (passes.AcceptSceneMeshes && Engine::SceneManager::IsCreated())
		scenes = Engine::SceneManager::Get().GetActiveScenes();
	else if (scene)
		scenes.push_back(scene);
	for (Engine::Scene* source : scenes)
	{
		if (!source) continue;
		CollectDecalComponents(*source, m_Decals);
		if (const auto& vfxHooks = Engine::RenderDomainHooks::GetVFXHooks(); vfxHooks.CollectDecals)
			vfxHooks.CollectDecals(*source, m_Decals);
	}
	if (m_Decals.empty())
		return disable();
	if (m_Decals.size() > MaxDecalsPerView && !m_DecalLimitLogged)
	{
		ENGINE_LOG_WARN("More than {} decals are in view; decals with the highest sort orders are skipped.", MaxDecalsPerView);
		m_DecalLimitLogged = true;
	}
	SortDecals(m_Decals);

	// 자리만 등록된 텍스처는 처음 읽을 때 GPU에 올리는데, 렌더 패스 안에서는 올릴 수 없다(DirectX12RHI::UploadTextureData).
	// 그리기 명령을 기록하기 전인 지금 올린다. 읽지 못한 텍스처는 다시 시도하지 않으므로 빼고 색만 칠한다.
	for (DecalDrawData& decal : m_Decals)
	{
		for (Texture** texture : { &decal.BaseColorTexture, &decal.NormalTexture, &decal.PBRTexture })
		{
			if (*texture && IsFailure((*texture)->EnsureResident()))
				*texture = nullptr;
		}
	}
	auto white = Engine::ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
	if (!white.Get())
		white = Engine::ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
	if (white.Get())
		static_cast<void>(white->EnsureResident());

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring& diffuseName = passes.LightingInputs[0];
	const std::wstring& normalName = passes.LightingInputs[1];
	const std::wstring& pbrName = passes.LightingInputs[2];
	const std::wstring& positionName = passes.LightingInputs[4];
	const auto* diffuse = targets.GetRenderTarget(diffuseName);
	const auto* normal = targets.GetRenderTarget(normalName);
	const auto* pbr = targets.GetRenderTarget(pbrName);
	if (!diffuse || !normal || !pbr || !targets.GetRenderTarget(positionName))
		return disable();
	if (!EnsureOwnedTarget(normalName + L"_DecalNormalCopy", normal->GetFormat(), normal->GetWidth(), normal->GetHeight(), m_DecalNormalCopyName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler))
		return disable();

	Engine::Shader* vs = GetOwnedShader(DecalVSKey, DecalVSFile, EShaderType::Vertex, m_DecalShaderMissing);
	Engine::Shader* ps = GetOwnedShader(DecalPSKey, DecalPSFile, EShaderType::Fragment, m_DecalShaderMissing);
	if (!vs || !ps)
		return disable();

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다: G-Buffer → 데칼 → 조명(더 큰 우선순위)
	if (!decalPass)
	{
		RenderPassDesc desc{};
		desc.name = geometry->GetName() + L"_DecalPass";
		desc.priority = geometry->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		m_DecalPassID = rpm.RegisterRenderPass(std::move(desc));
		decalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
		if (!decalPass)
			return;
	}
	decalPass->SetColorAttachments({ diffuseName, normalName, pbrName });
	decalPass->SetPrePassCopy(normalName, m_DecalNormalCopyName);
	decalPass->SetEnabled(true);

	// 각 타깃의 RGB만 섞는다. a에는 하늘 판정(디퓨즈), 셰이딩 플래그(법선), AO(PBR)가 있다.
	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 3;
	pipelineDesc.colorAttachmentFormats[0] = diffuse->GetFormat();
	pipelineDesc.colorAttachmentFormats[1] = normal->GetFormat();
	pipelineDesc.colorAttachmentFormats[2] = pbr->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	// 바깥면을 버리고 안쪽 면만 그려 카메라가 상자 안에 있어도 한 번씩만 섞는다. 뒤집힌 상자는 반대쪽을 버린다.
	pipelineDesc.cullMode = ECullMode::Front;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	pipelineDesc.cullMode = ECullMode::Back;
	RHIPipeline* mirroredPipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline || !mirroredPipeline)
		return disable();

	// 데칼 도메인 그래프 머티리얼(G11): 정점 셰이더·블렌드는 같고 픽셀 셰이더만 머티리얼 것이다. 그릴 수 없으면 텍스처 경로로 그린다.
	std::vector<std::pair<RHIPipeline*, RHIPipeline*>> materialPipelines(m_Decals.size());
	for (size_t index = 0; index < m_Decals.size(); ++index)
	{
		DecalDrawData& decal = m_Decals[index];
		Engine::Shader* graphPS = decal.Material && decal.Material->GetDomain() == EMaterialDomain::Decal
			? decal.Material->GetPixelShader(ERenderPassType::Geometry) : nullptr;
		RHIPipelineDesc materialDesc = pipelineDesc;
		materialDesc.pixelShader = graphPS ? graphPS->GetRHIShader() : nullptr;
		materialDesc.cullMode = ECullMode::Front;
		RHIPipeline* front = materialDesc.pixelShader ? Engine::PipelineManager::Get().GetOrCreatePipeline(materialDesc) : nullptr;
		materialDesc.cullMode = ECullMode::Back;
		RHIPipeline* back = front ? Engine::PipelineManager::Get().GetOrCreatePipeline(materialDesc) : nullptr;
		if (!back)
			decal.Material = nullptr;
		else
			materialPipelines[index] = { front, back };
	}

	renderer.SubmitCustomCommand([this, pipeline, mirroredPipeline, sceneCamera, decals = m_Decals, materialPipelines, positionName,
		normalCopyName = m_DecalNormalCopyName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			auto& targetManager = RenderTargetManager::Get();
			const auto* position = targetManager.GetRenderTarget(positionName);
			const auto* normalCopy = targetManager.GetRenderTarget(normalCopyName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			auto white = ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
			if (!white.Get())
				white = ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
			RHITexture* fallback = white.Get() ? white->GetRHITexture() : nullptr;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			RHIPipeline* bound = nullptr;
			// 파이프라인을 바꾼 뒤에도 공통 입력이 묶여 있도록 다시 묶는다.
			const auto bindPipeline = [&](RHIPipeline* next) -> bool
				{
					if (next == bound) return true;
					bound = next;
					return IsSuccess(rhi->BindPipeline(next)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
						IsSuccess(rhi->BindTextureSampler(position->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
						IsSuccess(rhi->BindTextureSampler(normalCopy->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1));
				};

			bool succeeded = rhi && sampler && fallback && position && position->GetTexture() && normalCopy && normalCopy->GetTexture();
			for (size_t index = 0; index < decals.size(); ++index)
			{
				if (!succeeded) break;
				const DecalDrawData& decal = decals[index];
				DecalParams params{};
				if (!TryMakeDecalParams(decal, params))
					continue;

				if (decal.Material)
				{
					const auto& [front, back] = materialPipelines[index];
					succeeded = bindPipeline(IsDecalBoxMirrored(decal.BoxToWorld) ? back : front) && IsSuccess(decal.Material->Bind(2)) &&
						IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3)) && IsSuccess(rhi->Draw(36));
					continue;
				}

				const Texture* textures[3] = { decal.BaseColorTexture, decal.NormalTexture, decal.PBRTexture };
				const uint32 textureFlags[3] = { DecalHasBaseColorTexture, DecalHasNormalTexture, DecalHasPBRTexture };
				succeeded = bindPipeline(IsDecalBoxMirrored(decal.BoxToWorld) ? mirroredPipeline : pipeline);
				for (uint32 slot = 0; succeeded && slot < 3; ++slot)
				{
					RHITexture* texture = textures[slot] ? textures[slot]->GetRHITexture() : nullptr;
					if (texture)
					{
						params.TextureFlags |= textureFlags[slot];
						if (slot == 1 && texture->GetFormat() == ETextureFormat::BC5_RG_UNORM)
							params.TextureFlags |= DecalNormalTextureBC5;
					}
					succeeded = IsSuccess(rhi->BindTextureSampler(texture ? texture : fallback, sampler, slot));
				}
				succeeded = succeeded && IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3)) && IsSuccess(rhi->Draw(36));
			}
			if (!succeeded && !m_DecalFailureLogged)
			{
				ENGINE_LOG_ERROR("Decals were not drawn this frame.");
				m_DecalFailureLogged = true;
			}
			return EResult::Success;
		}, m_DecalPassID);
}

bool Engine::DeferredSceneRenderer::EnsureForwardDecalPass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_ForwardDecalPassID != INVALID_PASS_ID)
		return true;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다: 반투명 → 반투명 데칼 → 디스토션 → TAA
	RenderPassDesc desc{};
	desc.name = prefix + L"_ForwardDecalPass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	m_ForwardDecalPassID = rpm.RegisterRenderPass(std::move(desc));
	return m_ForwardDecalPassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitForwardDecalPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* forwardDecalPass = m_ForwardDecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ForwardDecalPassID) : nullptr;
	const auto* deferredDecalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* rhi = renderer.GetRHI();
	if (!forwardDecalPass || !deferredDecalPass || !deferredDecalPass->IsEnabled() || m_Decals.empty() || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u || transparent->GetDepthStencilName().empty() || !rhi ||
		!rhi->GetCapabilities().SupportsAdvancedDeferredPasses || m_ForwardDecalShaderMissing)
		return;

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const auto* color = targets.GetRenderTarget(colorName);
	const auto* depth = targets.GetRenderTarget(transparent->GetDepthStencilName());
	Engine::Shader* vs = GetOwnedShader(DecalForwardVSKey, DecalForwardVSFile, EShaderType::Vertex, m_ForwardDecalShaderMissing);
	Engine::Shader* ps = GetOwnedShader(DecalForwardPSKey, DecalForwardPSFile, EShaderType::Fragment, m_ForwardDecalShaderMissing);
	if (!color || !depth || !vs || !ps)
		return;

	forwardDecalPass->SetColorAttachments({ colorName });
	forwardDecalPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());

	// 장면 색의 RGB만 알파로 섞는다. 알파는 TAA가 그대로 쓰므로 건드리지 않는다.
	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = depth->GetFormat();
	// 반투명 메시는 깊이를 쓰지 않으므로 불투명 물체에 가려진 곳만 걸러진다.
	pipelineDesc.depthStencilState.depthTestEnable = true;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.cullMode = ECullMode::None;
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;

	renderer.SubmitCustomCommand([this, pipelineDesc, sceneCamera, decals = m_Decals, transparentPass = passes.ForwardTransparent](f32, RenderPass*) mutable -> EResult
		{
			auto& rendererRef = Renderer::Get();
			auto* rhi = rendererRef.GetRHI();
			const auto& commands = rendererRef.GetStaticDrawCommands(transparentPass);
			if (commands.empty())
				return EResult::Success;

			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			auto white = ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
			if (!white.Get())
				white = ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
			RHITexture* fallback = white.Get() ? white->GetRHITexture() : nullptr;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			bool succeeded = rhi && sampler && fallback;
			uint32 drawCount = 0;
			bool limited = false;

			for (const DecalDrawData& decal : decals)
			{
				if (!succeeded) break;
				DecalParams params{};
				if (!TryMakeDecalParams(decal, params))
					continue;
				const Texture* baseColor = decal.BaseColorTexture;
				RHITexture* baseColorTexture = baseColor ? baseColor->GetRHITexture() : nullptr;
				if (baseColorTexture)
					params.TextureFlags |= DecalHasBaseColorTexture;

				// 데칼 상자의 월드 경계. 겹치지 않는 메시는 그리지 않는다.
				vec3 boxMin(std::numeric_limits<f32>::max());
				vec3 boxMax(std::numeric_limits<f32>::lowest());
				for (uint32 corner = 0; corner < 8u; ++corner)
				{
					const vec3 point = vec3(decal.BoxToWorld * vec4(GetDecalBoxCorner(corner), 1.0f));
					boxMin = glm::min(boxMin, point);
					boxMax = glm::max(boxMax, point);
				}

				RHIPipeline* bound = nullptr;
				std::vector<mat4> batch;
				Mesh* batchMesh = nullptr;
				const auto flush = [&]() -> bool
					{
						if (batch.empty() || !batchMesh) return true;
						const auto& layouts = batchMesh->GetInputLayoutDescs();
						pipelineDesc.inputLayouts.assign(layouts.begin(), layouts.begin() + 1);
						RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
						bool drawn = pipeline != nullptr;
						// 파이프라인이 바뀌면 공통 입력을 다시 묶는다.
						if (drawn && pipeline != bound)
						{
							drawn = IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
								IsSuccess(rhi->BindTextureSampler(baseColorTexture ? baseColorTexture : fallback, sampler, 0)) &&
								IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3));
							bound = drawn ? pipeline : nullptr;
						}
						const uint32 count = static_cast<uint32>(batch.size());
						drawn = drawn && IsSuccess(batchMesh->Bind(0)) && IsSuccess(rhi->BindInstanceBuffer(batch.data(), count, sizeof(mat4))) &&
							IsSuccess(batchMesh->GetIndexBuffer() ? rhi->DrawIndexedInstanced(batchMesh->GetIndexCount(), count)
								: rhi->DrawInstanced(batchMesh->GetVertexCount(), count));
						++drawCount;
						batch.clear();
						return drawn;
					};

				for (const StaticDrawCommand& command : commands)
				{
					if (!command.mesh || command.heightfield || !command.receiveDecals || command.mesh->IsSkinned() ||
						command.mesh->GetTopology() != ETopology::TriangleList || command.mesh->GetInputLayoutDescs().empty())
						continue;
					if (command.worldBounds && (glm::any(glm::greaterThan(command.worldBounds->min, boxMax)) || glm::any(glm::lessThan(command.worldBounds->max, boxMin))))
						continue;
					if (drawCount >= MaxForwardDecalDraws)
					{
						limited = true;
						break;
					}
					if (command.mesh != batchMesh || batch.size() >= MaxForwardDecalBatch)
					{
						succeeded = flush();
						if (!succeeded) break;
						batchMesh = command.mesh;
					}
					batch.push_back(command.worldMatrix);
				}
				succeeded = succeeded && flush();
				if (limited) break;
			}
			if (limited && !m_ForwardDecalLimitLogged)
			{
				ENGINE_LOG_WARN("More than {} translucent decal draws in a view; remaining translucent meshes do not receive decals.", MaxForwardDecalDraws);
				m_ForwardDecalLimitLogged = true;
			}
			if (!succeeded && !m_ForwardDecalFailureLogged)
			{
				ENGINE_LOG_ERROR("Decals on translucent meshes were not drawn this frame.");
				m_ForwardDecalFailureLogged = true;
			}
			return EResult::Success;
		}, m_ForwardDecalPassID);
}

void Engine::DeferredSceneRenderer::SetOrderIndependentTransparency(bool enabled)
{
	m_OitRequested = enabled;
}

bool Engine::DeferredSceneRenderer::IsOrderIndependentTransparencyActive() const
{
	return m_OitActive;
}

bool Engine::DeferredSceneRenderer::EnsureOrderIndependentPasses(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID != INVALID_PASS_ID)
		return true;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 같은 우선순위에서는 먼저 등록한 패스가 먼저 실행된다: 반투명 → 누적 → 합성 → (이후 등록되는) 데칼·디스토션·TAA.
	// 꺼진 동안은 Load/비활성이라 지우기조차 하지 않는다. 켜질 때 색 타깃과 지우기 연산을 정한다.
	if (m_OitAccumPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_OITAccumPass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.overrideClearColor = vec4(0.0f);
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::ForwardTransparent;
		desc.acceptedBlendModes = EBlendMode::AlphaBlend | EBlendMode::NonPremultiplied;
		desc.isEnabled = false;
		desc.orderIndependent = true;
		m_OitAccumPassID = rpm.RegisterRenderPass(std::move(desc));
	}
	if (m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_OITCompositePass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		desc.requireNonEmptyPassID = m_OitAccumPassID; // 누적한 메시가 없으면 합성도 건너뛴다.
		m_OitCompositePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	return m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitOrderIndependentTransparency(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* accumPass = m_OitAccumPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_OitAccumPassID) : nullptr;
	auto* compositePass = m_OitCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_OitCompositePassID) : nullptr;
	if (!accumPass || !compositePass)
	{
		m_OitActive = false;
		return;
	}

	// 쓸 수 없으면 두 패스를 끄고 Load로 되돌린다(켜 둔 채 누적 타깃이 사라지면 지우기 패스가 남기 때문).
	const auto deactivate = [&]()
		{
			accumPass->SetEnabled(false);
			accumPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Load);
			compositePass->SetEnabled(false);
			if (!m_OitTargetName.empty())
			{
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_OitTargetName);
				m_OitTargetName.clear();
			}
			m_OitActive = false;
		};

	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* rhi = renderer.GetRHI();
	if (!m_OitRequested || !transparent || !transparent->IsEnabled() || transparent->GetRenderTargetCount() == 0u ||
		transparent->GetDepthStencilName().empty() || !transparent->HasPrePassCopy() || !rhi ||
		!rhi->GetCapabilities().SupportsAdvancedDeferredPasses || m_OitShaderMissing)
	{
		deactivate();
		return;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	const auto* color = targets.GetRenderTarget(colorName);
	Engine::Shader* ps = GetOwnedShader(OitCompositePSKey, OitCompositePSFile, EShaderType::Fragment, m_OitShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!color || !ps || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
	{
		deactivate();
		return;
	}
	const auto* accum = EnsureOwnedTarget(colorName + L"_OITAccum", ETextureFormat::R16G16B16A16_FLOAT, color->GetWidth(), color->GetHeight(),
		m_OitTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!accum)
	{
		deactivate();
		return;
	}

	// 누적 패스: 누적 타깃을 0으로 지우고 반투명 패스의 깊이(읽기만)로 가린다. 굴절 머티리얼이 읽는 씬 색 복사본과 G-Buffer 입력은 반투명 패스와 같다.
	accumPass->SetColorAttachments({ m_OitTargetName });
	accumPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	accumPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	accumPass->SetOverrideClearColor(vec4(0.0f));
	accumPass->SetPrePassCopy(colorName, copyName);
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 0, copyName);
	// 흐린 굴절(G9) 피라미드도 반투명 패스와 같이 다시 만들고 t18에 묶는다.
	accumPass->SetPrePassCopyMips(transparent->GetPrePassCopyMips());
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 18, transparent->GetPrePassCopyMips());
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 1, passes.LightingInputs[1]);
	if (transparent->HasPrePassDepthCopy())
	{
		accumPass->SetPrePassDepthCopy(transparent->GetPrePassDepthCopySource(), transparent->GetPrePassDepthCopyDest());
		accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, transparent->GetPrePassDepthCopyDest());
	}
	else
	{
		accumPass->ClearPrePassDepthCopy();
		accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, passes.LightingInputs[4]);
	}
	accumPass->SetEnabled(true);
	compositePass->SetColorAttachments({ colorName });
	compositePass->SetEnabled(true);

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	// 평균 색을 덮는 정도로 섞는다. 장면 알파는 TAA가 그대로 쓰므로 RGB만 쓴다.
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
	{
		deactivate();
		return;
	}

	renderer.RegisterViewportCamera(sceneCamera, accumPass, passes.AcceptSceneMeshes, passes.Geometry);
	m_OitActive = true;

	const std::wstring accumName = m_OitTargetName;
	renderer.SubmitCustomCommand([this, pipeline, accumName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			const auto* accumRT = RenderTargetManager::Get().GetRenderTarget(accumName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			const bool succeeded = rhi && sampler && accumRT && accumRT->GetTexture() &&
				IsSuccess(rhi->BindPipeline(pipeline)) &&
				IsSuccess(rhi->BindTextureSampler(accumRT->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
				IsSuccess(rhi->Draw(3));
			if (!succeeded && !m_OitFailureLogged)
			{
				ENGINE_LOG_ERROR("Order independent transparency was not composited this frame.");
				m_OitFailureLogged = true;
			}
			return EResult::Success;
		}, m_OitCompositePassID);
}

void Engine::DeferredSceneRenderer::SetTranslucentDepthEnabled(bool enabled)
{
	m_TranslucentDepthRequested = enabled;
}

const std::wstring& Engine::DeferredSceneRenderer::GetTranslucentDepthRTName() const
{
	return m_TranslucentDepthActive ? m_TranslucentDepthTargetName : m_EmptyName;
}

void Engine::DeferredSceneRenderer::SubmitTranslucentShadowMap(RenderPass* shadowPass, const CameraBuffer& viewCamera, const DeferredScenePassBindings& passes)
{
	m_TranslucentShadowActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();

	// 쓸 수 없으면 패스를 끄고 Load로 되돌린다. 지우기 패스와 쓰지 않는 아틀라스 크기 타깃이 남지 않게 한다.
	const auto deactivate = [&]()
		{
			if (auto* mapPass = m_ShadowTransmittancePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ShadowTransmittancePassID) : nullptr)
			{
				mapPass->SetEnabled(false);
				mapPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Load);
			}
			if (shadowPass)
				shadowPass->SetUsesTransmittanceShadow(false);
			if (!m_TranslucentShadowTargetName.empty())
			{
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_TranslucentShadowTargetName);
				m_TranslucentShadowTargetName.clear();
			}
		};

	auto& targets = Engine::RenderTargetManager::Get();
	const auto* depth = shadowPass && !shadowPass->GetDepthStencilName().empty() ? targets.GetRenderTarget(shadowPass->GetDepthStencilName()) : nullptr;
	const auto* rhi = renderer.GetRHI();
	const bool canDraw = m_TranslucentShadowRequested && shadowPass && shadowPass->IsEnabled() && depth && depth->GetTexture() &&
		depth->GetTexture()->GetDimension() == ETextureDimension::Texture2D && rhi && rhi->GetCapabilities().SupportsAdvancedDeferredPasses &&
		renderer.HasShadowTransmittanceShader();
	if (!canDraw)
	{
		deactivate();
		return;
	}

	if (m_ShadowTransmittancePassID == INVALID_PASS_ID)
	{
		// 같은 우선순위에서는 나중에 등록한 패스가 나중에 실행된다: 방향 섀도 패스 → 투과율 패스 → 지오메트리·조명.
		RenderPassDesc desc{};
		desc.name = shadowPass->GetName() + L"_TransmittancePass";
		desc.priority = shadowPass->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.overrideClearColor = vec4(1.0f); // 투과율 1(빛이 그대로 통과), 가장 앞 깊이 1(없음)
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::Shadow;
		desc.acceptedBlendModes = EBlendMode::AlphaBlend | EBlendMode::NonPremultiplied;
		desc.isEnabled = false;
		desc.shadowTransmittance = true;
		m_ShadowTransmittancePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	auto* mapPass = m_ShadowTransmittancePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ShadowTransmittancePassID) : nullptr;
	const auto* target = mapPass ? EnsureOwnedTarget(shadowPass->GetDepthStencilName() + L"_Transmittance", ETextureFormat::R16G16B16A16_UNORM,
		depth->GetWidth(), depth->GetHeight(), m_TranslucentShadowTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(1.0f)) : nullptr;
	if (!target)
	{
		if (!m_TranslucentShadowFailureLogged)
		{
			ENGINE_LOG_ERROR("Translucent shadow map could not be created; translucent casters use dithered shadow maps instead.");
			m_TranslucentShadowFailureLogged = true;
		}
		deactivate();
		return;
	}

	// 색은 매 프레임 1로 지우고 깊이는 불투명 섀도맵을 그대로 읽는다(쓰지 않는다).
	mapPass->SetColorAttachments({ m_TranslucentShadowTargetName });
	mapPass->SetDepthStencilAttachment(shadowPass->GetDepthStencilName());
	mapPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	mapPass->SetEnabled(true);
	shadowPass->SetUsesTransmittanceShadow(true);
	renderer.RegisterShadowPassForView(mapPass, viewCamera, passes.Geometry, passes.AcceptSceneMeshes);
	m_TranslucentShadowActive = true;
}

bool Engine::DeferredSceneRenderer::EnsureTranslucentDepthPass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_TranslucentDepthPassID != INVALID_PASS_ID)
		return true;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 색은 지우고 깊이·스텐실은 읽기만 한다. LiquidSurfacePass·Distortion·TAA보다 앞에 실행되도록 꺼진 상태로 미리 등록한다.
	RenderPassDesc desc{};
	desc.name = prefix + L"_TranslucentDepthPass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.overrideClearColor = vec4(0.0f);
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	desc.isEnabled = false;
	m_TranslucentDepthPassID = rpm.RegisterRenderPass(std::move(desc));
	return m_TranslucentDepthPassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitTranslucentDepthPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	m_TranslucentDepthActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* depthPass = m_TranslucentDepthPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_TranslucentDepthPassID) : nullptr;
	if (!depthPass)
		return;
	// 비활성 프레임에는 패스 슬롯 순서만 유지하고 Clear·전체 해상도 타깃을 회수한다.
	const auto deactivate = [&]()
		{
			depthPass->SetEnabled(false);
			depthPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Load);
			if (!m_TranslucentDepthTargetName.empty())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_TranslucentDepthTargetName);
			m_TranslucentDepthTargetName.clear();
		};
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* rhi = renderer.GetRHI();
	const bool needsDepth = m_TranslucentDepthRequested || m_ParticleFluidActive;
	const bool canDraw = needsDepth && transparent && transparent->IsEnabled() && transparent->GetRenderTargetCount() > 0u &&
		!transparent->GetDepthStencilName().empty() && rhi && rhi->GetCapabilities().SupportsAdvancedDeferredPasses && !m_TranslucentDepthShaderMissing;
	if (!canDraw)
	{
		deactivate();
		return;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(transparent->GetRenderTargetName(0));
	const auto* depth = targets.GetRenderTarget(transparent->GetDepthStencilName());
	Engine::Shader* vs = GetOwnedShader(DecalForwardVSKey, DecalForwardVSFile, EShaderType::Vertex, m_TranslucentDepthShaderMissing);
	Engine::Shader* ps = GetOwnedShader(TranslucentDepthPSKey, TranslucentDepthPSFile, EShaderType::Fragment, m_TranslucentDepthShaderMissing);
	const auto* target = color && depth && vs && ps ? EnsureOwnedTarget(transparent->GetRenderTargetName(0) + L"_TranslucentDepth",
		ETextureFormat::R32_FLOAT, color->GetWidth(), color->GetHeight(), m_TranslucentDepthTargetName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f)) : nullptr;
	if (!target)
	{
		deactivate();
		return;
	}
	depthPass->SetColorAttachments({ m_TranslucentDepthTargetName });
	depthPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	depthPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	depthPass->SetEnabled(true);
	m_TranslucentDepthActive = true;

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = ETextureFormat::R32_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = depth->GetFormat();
	// 반투명 메시는 깊이를 쓰지 않으므로 불투명 물체에 가려진 곳만 걸러진다. 겹치면 나중에 그린 것이 덮어쓴다.
	pipelineDesc.depthStencilState.depthTestEnable = true;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.cullMode = ECullMode::None;
	pipelineDesc.blendState = BlendState(EBlendMode::None);

	TranslucentDepthParams params;
	params.CameraPosition = sceneCamera.cameraPosition;
	params.CameraForward = GetCameraForward(sceneCamera);

	renderer.SubmitCustomCommand([this, pipelineDesc, sceneCamera, params, transparentPass = passes.ForwardTransparent](f32, RenderPass*) mutable -> EResult
		{
			auto& rendererRef = Renderer::Get();
			auto* rhi = rendererRef.GetRHI();
			const auto& commands = rendererRef.GetStaticDrawCommands(transparentPass);
			if (commands.empty())
				return EResult::Success;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			bool succeeded = rhi != nullptr;
			uint32 drawCount = 0;
			bool limited = false;
			RHIPipeline* bound = nullptr;
			std::vector<mat4> batch;
			Mesh* batchMesh = nullptr;
			const auto flush = [&]() -> bool
				{
					if (batch.empty() || !batchMesh) return true;
					const auto& layouts = batchMesh->GetInputLayoutDescs();
					pipelineDesc.inputLayouts.assign(layouts.begin(), layouts.begin() + 1);
					RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
					bool drawn = pipeline != nullptr;
					if (drawn && pipeline != bound)
					{
						drawn = IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
							IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2));
						bound = drawn ? pipeline : nullptr;
					}
					const uint32 count = static_cast<uint32>(batch.size());
					drawn = drawn && IsSuccess(batchMesh->Bind(0)) && IsSuccess(rhi->BindInstanceBuffer(batch.data(), count, sizeof(mat4))) &&
						IsSuccess(batchMesh->GetIndexBuffer() ? rhi->DrawIndexedInstanced(batchMesh->GetIndexCount(), count)
							: rhi->DrawInstanced(batchMesh->GetVertexCount(), count));
					++drawCount;
					batch.clear();
					return drawn;
				};

			// 반투명 패스가 정렬한 순서(뒤 → 앞) 그대로 그려 가장 앞 표면이 남게 한다. 같은 메시가 이어질 때만 묶는다.
			for (const StaticDrawCommand& command : commands)
			{
				if (!command.contributeTranslucentDepth || !command.mesh || command.heightfield || command.mesh->IsSkinned() ||
					command.mesh->GetTopology() != ETopology::TriangleList || command.mesh->GetInputLayoutDescs().empty())
					continue;
				if (drawCount >= MaxTranslucentDepthDraws)
				{
					limited = true;
					break;
				}
				if (command.mesh != batchMesh || batch.size() >= MaxForwardDecalBatch)
				{
					succeeded = flush();
					if (!succeeded) break;
					batchMesh = command.mesh;
				}
				batch.push_back(command.worldMatrix);
			}
			succeeded = succeeded && flush();
			if (limited && !m_TranslucentDepthLimitLogged)
			{
				ENGINE_LOG_WARN("More than {} translucent depth draws in a view; remaining translucent meshes do not affect depth of field.", MaxTranslucentDepthDraws);
				m_TranslucentDepthLimitLogged = true;
			}
			if (!succeeded && !m_TranslucentDepthFailureLogged)
			{
				ENGINE_LOG_ERROR("Translucent depth was not drawn this frame.");
				m_TranslucentDepthFailureLogged = true;
			}
			return EResult::Success;
		}, m_TranslucentDepthPassID);
}
