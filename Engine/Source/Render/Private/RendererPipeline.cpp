#include "Renderer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "PipelineManager.h"
#include "ResourceManager.h"
#include "Mesh.h"
#include "MeshWinding.h"
#include "Shader.h"
#include "Texture.h"
#include "MaterialInterface.h"
#include "PlatformPath.h"
#include <algorithm>
#include <cwctype>
#include <string_view>

#pragma region Binding
EResult Renderer::PreparePassPipelineDesc(RenderPass* renderPass, RHIPipelineDesc& desc)
{
	if (!renderPass)
		return EResult::InvalidArgument;

	desc = RHIPipelineDesc{};
	desc.colorAttachmentCount = renderPass->GetRenderTargetCount();

	if (desc.colorAttachmentCount > MAX_RENDER_TARGET_COUNT)
		return EResult::InvalidArgument;

	auto& rtManager = RenderTargetManager::Get();

	for (uint32 i = 0; i < desc.colorAttachmentCount; ++i)
	{
		RenderTarget* rt = rtManager.GetRenderTarget(renderPass->GetRenderTargetName(i));
		if (!rt)
			return EResult::InvalidArgument;

		desc.colorAttachmentFormats[i] = rt->GetFormat();
	}

	const wstring& depthStencilName = renderPass->GetDepthStencilName();

	// [수정] 렌더 타깃이 없고 Depth도 없는 백버퍼(스왑체인) 전용 패스인 경우 백버퍼 RTV 1개 설정
	if (desc.colorAttachmentCount == 0 && depthStencilName.empty())
	{
		desc.colorAttachmentCount = 1;
		desc.colorAttachmentFormats[0] = ETextureFormat::R8G8B8A8_UNORM;
	}

	desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	desc.depthClipEnable = !(renderPass->GetPassType() == ERenderPassType::Shadow && m_DirectionalShadowPancaking);

	if (!depthStencilName.empty())
	{
		RenderTarget* ds = rtManager.GetRenderTarget(depthStencilName);
		if (!ds)
			return EResult::InvalidArgument;

		desc.depthStencilAttachmentFormat = ds->GetFormat();
	}

	return EResult::Success;
}

EResult Renderer::PrepareMeshPipelineDesc(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, bool mirrored, bool isTerrainGrid)
{
	if (!m_RHI || !material) return EResult::InvalidArgument;
	Shader* vs = ResolveVertexShader(mesh, material, passType);
	Shader* ps = material->GetPixelShader(passType);

	// 지형 머티리얼을 프리뷰 구체/평면 등 일반 메시로 그릴 때는 지형 높이맵 변위 VS 대신 일반 GBuffer/Shadow VS를 쓴다.
	// 데칼·후처리 머티리얼은 데칼 패스·후처리 스택만 그린다. 메시에 붙으면 그 배치를 건너뛴다.
	if (material->GetDomain() == EMaterialDomain::Decal || material->GetDomain() == EMaterialDomain::PostProcess)
		return EResult::Fail;
	if (!isTerrainGrid && material->GetDomain() == EMaterialDomain::Terrain)
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		if (passType == ERenderPassType::Shadow)
			vs = isSkinned ? m_DefaultShadowDepthSkinningVS.Get() : m_DefaultShadowDepthVS.Get();
		else
			vs = isSkinned ? m_DefaultGBufferSkinningVS.Get() : m_DefaultGBufferVS.Get();
	}

	// 타 패스(Shadow 등)에 머티리얼 전용 오버라이드가 없어 nullptr를 반환한 경우, 렌더러 기본 섀도우 셰이더로 안전 폴백
	if (passType == ERenderPassType::Shadow && (!vs || !ps))
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		if (!vs) vs = isSkinned ? m_DefaultShadowDepthSkinningVS.Get() : m_DefaultShadowDepthVS.Get();
		if (!ps) ps = m_DefaultShadowDepthPS.Get();
	}
	if (passType == ERenderPassType::Shadow && UsesMaskedShadow(mesh, material))
	{
		vs = mesh->IsSkinned() ? m_MaskedShadowDepthSkinningVS.Get() : m_MaskedShadowDepthVS.Get();
		// 투과율 패스는 같은 알파 식으로 깊이 대신 투과율을 색 타깃에 쓴다.
		ps = m_ShadowTransmittanceDraw ? m_ShadowTransmittancePS.Get() : m_MaskedShadowDepthPS.Get();
	}
	else if (m_ShadowTransmittanceDraw)
	{
		// 알파 식을 알 수 없는 재질은 투과율을 만들 수 없으므로 그리지 않는다.
		return EResult::InvalidArgument;
	}

	if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader()) return EResult::InvalidArgument;
	if (vs->GetShaderType() != EShaderType::Vertex || ps->GetShaderType() != EShaderType::Fragment)
	{
		static std::unordered_set<std::string> s_LoggedTypeMismatches;
		const std::string errKey = fmt::format("{}_{}", vs ? Engine::Unicode::WideToUtf8(vs->GetKey()) : "null", ps ? Engine::Unicode::WideToUtf8(ps->GetKey()) : "null");
		if (s_LoggedTypeMismatches.insert(errKey).second)
		{
			BAM_LOG(Error, "Renderer", "PrepareMeshPipelineDesc",
				"Shader stage type mismatch! VS '{}' (type={}) must be Vertex, PS '{}' (type={}) must be Fragment. Skipping pipeline creation.",
				vs ? Engine::Unicode::WideToUtf8(vs->GetKey()) : "null", static_cast<int>(vs ? vs->GetShaderType() : EShaderType::Unknown),
				ps ? Engine::Unicode::WideToUtf8(ps->GetKey()) : "null", static_cast<int>(ps ? ps->GetShaderType() : EShaderType::Unknown));
		}
		return EResult::InvalidArgument;
	}

	// ── VS와 PS의 시그니처 링키지(호환성) 검증 및 자동 보정 ──
	const bool isGBufferPS = ps->IsGBufferPS();
	const bool isGBufferVS = vs->IsGBufferVS();

	// GBuffer 픽셀 셰이더인데 정점 셰이더가 GBuffer용(WorldPos, PickingId 출력)이 아닌 경우 (예: DefaultVS)
	if (isGBufferPS && !isGBufferVS)
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		Shader* fallbackVS = isSkinned ? m_DefaultGBufferSkinningVS.Get() : m_DefaultGBufferVS.Get();
		if (fallbackVS && fallbackVS->GetRHIShader())
		{
			static std::unordered_set<std::string> s_LoggedFixes;
			const std::string vsKeyStr = ToLowerStr(Engine::Unicode::WideToUtf8(vs->GetKey()));
			const std::string psKeyStr = ToLowerStr(Engine::Unicode::WideToUtf8(ps->GetKey()));
			if (s_LoggedFixes.insert(vsKeyStr + "->" + psKeyStr).second)
			{
				BAM_LOG(Warn, "Renderer", "PrepareMeshPipelineDesc",
					"Incompatible shader pair: VS '{}' lacks required outputs for GBuffer PS '{}'. Automatically substituting with GBufferVS.",
					Engine::Unicode::WideToUtf8(vs->GetKey()), Engine::Unicode::WideToUtf8(ps->GetKey()));
			}
			vs = fallbackVS;
		}
		else
		{
			return EResult::InvalidArgument;
		}
	}
	// 포워드/레거시 픽셀 셰이더(DefaultPS)인데 정점 셰이더가 GBufferVS인 경우 (BINORMAL 부재 등)
	else if (!isGBufferPS && isGBufferVS && ps->IsDefaultPS())
	{
		EnsureDefaultShaders();
		Shader* fallbackVS = m_DefaultVS.Get();
		if (fallbackVS && fallbackVS->GetRHIShader())
		{
			vs = fallbackVS;
		}
		else
		{
			return EResult::InvalidArgument;
		}
	}
	desc.pipelineType = EPipelineType::Graphics;
	desc.topology = mesh ? mesh->GetTopology() : ETopology::TriangleList;
	if (mesh)
	{
		const auto& inputLayouts = mesh->GetInputLayoutDescs();
		const bool isSkinningVS = vs->IsSkinningShader();
		const bool hasSkinLayout = (inputLayouts.size() > 2);
		if (isSkinningVS && !hasSkinLayout) return EResult::InvalidArgument;
		// 정적 VS인데 스킨드 레이아웃이 온 경우, 셰이더가 요구하지 않는 슬롯 2(SkinData)를 제외하고 안전하게 정적 레이아웃만 전달
		if (!isSkinningVS && hasSkinLayout)
		{
			desc.inputLayouts.assign(inputLayouts.begin(), inputLayouts.begin() + 2);
		}
		else
		{
			if (desc.inputLayouts != inputLayouts) desc.inputLayouts = inputLayouts;
		}
	}
	else
	{
		desc.inputLayouts.clear();
	}
	desc.vertexShader = vs->GetRHIShader();
	desc.pixelShader = ps->GetRHIShader();
	desc.frontFace = ResolveFrontFace(material->GetFrontFace(), mirrored);
	desc.depthClipEnable = !(passType == ERenderPassType::Shadow && m_DirectionalShadowPancaking);
	desc.cullMode = material->GetCullMode();
	desc.fillMode = material->GetFillMode();
	desc.blendState = material->GetBlendState();
	const bool hasDepthStencil = desc.depthStencilAttachmentFormat != ETextureFormat::UNKNOWN;
	if (passType == ERenderPassType::Distortion)
	{
		// 디스토션 V2 오프셋 버퍼는 반투명 메시·파티클·트레일이 Additive(One/One)로 누적하며 깊이 테스트 LessEqual, 깊이 쓰기 Off를 보장한다.
		desc.blendState = BlendState(EBlendMode::Distortion);
		desc.depthStencilState.depthTestEnable = hasDepthStencil;
		desc.depthStencilState.depthWriteEnable = false;
		desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	}
	else
	{
		desc.depthStencilState.depthTestEnable = hasDepthStencil && material->GetDepthMode() != EDepthMode::None;
		desc.depthStencilState.depthWriteEnable = hasDepthStencil && material->GetDepthMode() == EDepthMode::ReadWrite;
		desc.depthStencilState.depthCompareOp = material->GetDepthCompareOp();
		// 반투명 재질은 깊이를 읽기만 하지만 섀도맵에는 디더링으로 남은 픽셀의 깊이를 써야 한다.
		if (passType == ERenderPassType::Shadow && IsDitheredShadowBlendMode(material->GetBlendMode()))
		{
			desc.depthStencilState.depthTestEnable = hasDepthStencil;
			desc.depthStencilState.depthWriteEnable = hasDepthStencil;
			desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
		}
	}
	// 반투명 투과율 섀도맵: rgb는 곱셈(dst × 투과율), a는 가장 앞 반투명 깊이(최솟값). 불투명 섀도맵 깊이는 읽기만 한다.
	// 양면을 모두 그리지 않도록 컬링은 끈다(한 겹짜리 판도 빛 방향과 무관하게 한 번만 쌓인다).
	if (m_ShadowTransmittanceDraw)
	{
		BlendState transmittance;
		transmittance.enable = true;
		transmittance.srcColor = EBlendFactor::Zero;
		transmittance.dstColor = EBlendFactor::SrcColor;
		transmittance.colorBlendOp = EBlendOp::Add;
		transmittance.srcAlpha = EBlendFactor::One;
		transmittance.dstAlpha = EBlendFactor::One;
		transmittance.alphaBlendOp = EBlendOp::Min;
		transmittance.colorWriteMask = EColorChannel::RGBA;
		desc.blendState = transmittance;
		desc.cullMode = ECullMode::None;
		desc.depthStencilState.depthTestEnable = hasDepthStencil;
		desc.depthStencilState.depthWriteEnable = false;
		desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	}
	// 순서 무관 투명: 색×알파와 알파를 더한다(가중 평균). 합성 패스가 평균 색과 덮는 정도로 바꿔 장면에 섞는다.
	if (m_OrderIndependentDraw)
	{
		BlendState accumulate;
		accumulate.enable = true;
		accumulate.srcColor = EBlendFactor::SrcAlpha;
		accumulate.dstColor = EBlendFactor::One;
		accumulate.colorBlendOp = EBlendOp::Add;
		accumulate.srcAlpha = EBlendFactor::One;
		accumulate.dstAlpha = EBlendFactor::One;
		accumulate.alphaBlendOp = EBlendOp::Add;
		accumulate.colorWriteMask = EColorChannel::RGBA;
		desc.blendState = accumulate;
		desc.depthStencilState.depthWriteEnable = false;
	}
	return EResult::Success;
}

EResult Renderer::BindMeshPipeline(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, RHIPipeline** inOutLastPipeline, bool mirrored, bool isTerrainGrid)
{
	const auto result = PrepareMeshPipelineDesc(mesh, material, passType, desc, mirrored, isTerrainGrid);
	if (result != EResult::Success)
	{
		static std::unordered_set<std::string> s_LoggedInvalidMaterials;
		const std::string matKey = material ? Engine::Unicode::WideToUtf8(material->GetKey()) : "null";
		if (s_LoggedInvalidMaterials.insert(matKey).second)
		{
			BAM_LOG(Warn, "Renderer", "BindMeshPipeline", "Failed to prepare pipeline for material: '{}' (Missing VS/PS). Skipping draw call.", matKey);
		}
		return result;
	}
	auto* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
	if (!pipeline) return EResult::Fail;
	if (inOutLastPipeline && *inOutLastPipeline == pipeline)
		return EResult::Success;
	const EResult bindResult = m_RHI->BindPipeline(pipeline);
	if (IsSuccess(bindResult) && inOutLastPipeline)
		*inOutLastPipeline = pipeline;
	return bindResult;
}

EResult Renderer::ValidateMeshMaterial(Mesh* mesh, MaterialInterface* material, RenderPass* renderPass)
{
	if (!m_RHI || !mesh || !material || !renderPass || !PipelineManager::IsCreated())
		return EResult::InvalidArgument;

	RHIPipelineDesc desc;
	auto result = PreparePassPipelineDesc(renderPass, desc);
	if (result != EResult::Success) return result;

	result = PrepareMeshPipelineDesc(mesh, material, renderPass->GetPassType(), desc);
	if (result != EResult::Success) return result;

	return PipelineManager::Get().GetOrCreatePipeline(desc) ? EResult::Success : EResult::Fail;
}

EResult Renderer::BindMeshPipeline(Mesh* mesh, MaterialInterface* material, RenderPass* renderPass)
{
	if (!m_RHI || !material || !renderPass)
		return EResult::InvalidArgument;

	RHIPipelineDesc desc;
	const auto result = PreparePassPipelineDesc(renderPass, desc);
	if (IsFailure(result)) return result;

	return BindMeshPipeline(mesh, material, renderPass->GetPassType(), desc);
}
#pragma endregion

#pragma region Default Shaders
void Renderer::EnsureDefaultShaders()
{
	if (m_DefaultGBufferVS.IsValid() && m_DefaultGBufferVS.Get()) return;
	auto& rm = ResourceManager::Get();
	auto getOrLoad = [&](const std::wstring& path) -> ResourceHandle<Shader>
		{
			auto handle = rm.GetResourceHandle<Shader>(path);
			if (!handle.IsValid() || !handle.Get())
			{
				auto loaded = rm.LoadFile(path);
				if (loaded.IsValid()) handle = ResourceHandle<Shader>(loaded);
			}
			return handle;
		};
	m_DefaultGBufferVS = getOrLoad(L"Resources/Shader/GBufferVS");
	m_DefaultGBufferSkinningVS = getOrLoad(L"Resources/Shader/GBufferSkinningVS");
	m_DefaultGBufferPS = getOrLoad(L"Resources/Shader/GBufferPS");
	m_DefaultVS = getOrLoad(L"Resources/Shader/DefaultVS");
	m_DefaultShadowDepthVS = getOrLoad(L"Resources/Shader/ShadowDepthVS");
	m_DefaultShadowDepthSkinningVS = getOrLoad(L"Resources/Shader/ShadowDepthSkinningVS");
	m_DefaultShadowDepthPS = getOrLoad(L"Resources/Shader/ShadowDepthPS");

	// 시작 매니페스트와 재질 에셋이 참조하지 않는 셰이더라 바이너리 경로로 직접 등록한다.
	const auto binRoot = PlatformPath::GetEngineResourceRoot() / "Shader" / "bin";
	const auto getOrRegister = [&](const wchar_t* key, const std::wstring& stem, EShaderType type) -> ResourceHandle<Shader>
		{
			auto handle = rm.GetResourceHandle<Shader>(key);
			if (handle.IsValid() && handle.Get()) return handle;
			ShaderDesc desc{};
			desc.Key = key;
			desc.dxilPath = (binRoot / "dxil" / (stem + L".cso")).wstring();
			desc.spirvPath = (binRoot / "spirv" / (stem + L".spv")).wstring();
			desc.wgslPath = (binRoot / "wgsl" / (stem + L".wgsl")).wstring();
			desc.Path = m_RHIType == ERHIType::DirectX12 ? desc.dxilPath :
				(m_RHIType == ERHIType::WebGPU ? desc.wgslPath : desc.spirvPath);
			desc.shaderType = type;
			return rm.LoadResource<Shader>(&desc);
		};
	m_MaskedShadowDepthVS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedVS", L"shadowDepthMaskedVS", EShaderType::Vertex);
	m_MaskedShadowDepthSkinningVS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedSkinningVS", L"shadowDepthMaskedSkinningVS", EShaderType::Vertex);
	m_MaskedShadowDepthPS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedPS", L"shadowDepthMaskedPS", EShaderType::Fragment);
	m_ShadowTransmittancePS = getOrRegister(L"Resources/Shader/ShadowTransmittancePS", L"shadowTransmittancePS", EShaderType::Fragment);
}
bool Renderer::UsesMaskedShadow(Mesh* mesh, MaterialInterface* material)
{
	// Masked는 알파 기준값으로 자르고, 반투명(AlphaBlend·NonPremultiplied)은 같은 셰이더가 알파만큼 디더링으로 버린다.
	const EBlendMode blendMode = material ? material->GetBlendMode() : EBlendMode::Opaque;
	const bool dithered = IsDitheredShadowBlendMode(blendMode);
	if (!mesh || !material || (blendMode != EBlendMode::Masked && !dithered) || !mesh->GetMaterialBuffer())
		return false;
	// 셰이더 그래프 반투명은 알파 식을 알 수 없으므로 그림자를 드리우지 않는다.
	if (dithered && !material->GetShaderGraphPath().empty())
		return false;
	EnsureDefaultShaders();
	const auto matches = [](const Shader* shader, const Shader* defaultShader)
		{
			return shader && defaultShader && (shader == defaultShader || shader->GetKey() == defaultShader->GetKey());
		};
	// 셰이더 그래프처럼 알파 식이 다른 픽셀 셰이더나 전용 그림자 셰이더를 쓰는 재질은 기존 경로를 유지한다.
	// 반투명 재질의 지오메트리 셰이더는 포워드용이라 이 비교에서 뺀다.
	if (!dithered && !matches(material->GetPixelShader(ERenderPassType::Geometry), m_DefaultGBufferPS.Get()))
		return false;
	const Shader* shadowVS = material->GetVertexShader(ERenderPassType::Shadow);
	const Shader* shadowPS = material->GetPixelShader(ERenderPassType::Shadow);
	if (shadowVS && !matches(shadowVS, m_DefaultShadowDepthVS.Get()) && !matches(shadowVS, m_DefaultShadowDepthSkinningVS.Get()))
		return false;
	if (shadowPS && !matches(shadowPS, m_DefaultShadowDepthPS.Get()))
		return false;
	const Shader* maskedVS = mesh->IsSkinned() ? m_MaskedShadowDepthSkinningVS.Get() : m_MaskedShadowDepthVS.Get();
	const Shader* maskedPS = m_MaskedShadowDepthPS.Get();
	return maskedVS && maskedVS->GetRHIShader() && maskedPS && maskedPS->GetRHIShader();
}
bool Renderer::RefractsSceneColor(MaterialInterface* material, ERenderPassType passType)
{
	if (!material)
		return false;
	const Shader* shader = material->GetPixelShader(passType);
	if (!shader)
		return false;
	// shortcut: 셰이더 키 이름으로 판단한다. 셰이더 그래프의 Shader.SceneColor나 사용자 셰이더는 다층 굴절을 받지 못한다(머티리얼 표시가 필요하면 확장).
	static std::unordered_map<const Shader*, bool> s_Cache;
	const auto [found, inserted] = s_Cache.try_emplace(shader, false);
	if (inserted)
	{
		std::wstring key = shader->GetKey();
		std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		for (const wchar_t* suffix : { L"glassps", L"waterps", L"waveps", L"oceanps", L"watersurfaceps" })
		{
			const std::wstring_view tail(suffix);
			if (key.size() >= tail.size() && std::wstring_view(key).substr(key.size() - tail.size()) == tail)
				found->second = true;
		}
	}
	return found->second;
}

EResult Renderer::RecopySceneColor(RenderPass* pass)
{
	if (!m_RHI || !pass || !m_PassStateRebind)
		return EResult::Fail;
	auto& rtm = RenderTargetManager::Get();
	auto* srcRT = rtm.GetRenderTarget(pass->GetPrePassCopySource());
	auto* dstRT = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
	if (!srcRT || !dstRT || !srcRT->GetTexture() || !dstRT->GetTexture())
		return EResult::Success;
	if (IsFailure(m_RHI->EndRenderPass()))
		return EResult::Fail;
	m_RHI->CopyTexture(srcRT->GetTexture(), dstRT->GetTexture());
	BuildSceneColorMips(pass);
	if (IsFailure(m_RHI->BeginRenderPass(pass)))
		return EResult::Fail;
	return m_PassStateRebind();
}

void Renderer::BuildSceneColorMips(RenderPass* pass)
{
	if (!m_RHI || !pass || pass->GetPrePassCopyMips().empty() || m_SceneColorMipsFailed || m_RHIType != ERHIType::DirectX12 ||
		!m_RHI->GetCapabilities().SupportsCompute)
		return;
	auto& rtm = RenderTargetManager::Get();
	auto* source = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
	auto* mips = rtm.GetRenderTarget(pass->GetPrePassCopyMips());
	RHITexture* mipTexture = mips ? mips->GetTexture() : nullptr;
	if (!source || !source->GetTexture() || !mipTexture || mipTexture->GetMipLevels() < 4)
		return;
	if (!m_SceneColorMipsPipeline)
	{
		// 시작 매니페스트에 없는 DX12 전용 Compute라 바이너리를 직접 등록한다.
		ShaderDesc shaderDesc{};
		shaderDesc.Key = L"Resources/Shader/SceneColorMipsCS";
		shaderDesc.dxilPath = (PlatformPath::GetEngineResourceRoot() / "Shader" / "bin" / "dxil" / "sceneColorMipsCS.cso").wstring();
		shaderDesc.Path = shaderDesc.dxilPath;
		shaderDesc.shaderType = EShaderType::Compute;
		auto& rm = ResourceManager::Get();
		m_SceneColorMipsCS = rm.GetResourceHandle<Shader>(shaderDesc.Key);
		if (!m_SceneColorMipsCS.Get())
			m_SceneColorMipsCS = rm.LoadResource<Shader>(&shaderDesc);
		RHIPipelineDesc desc{};
		desc.pipelineType = EPipelineType::Compute;
		desc.computeShader = m_SceneColorMipsCS.Get() ? m_SceneColorMipsCS->GetRHIShader() : nullptr;
		m_SceneColorMipsPipeline = desc.computeShader ? m_RHI->CreatePipeline(desc) : nullptr;
		if (!m_SceneColorMipsPipeline)
		{
			// 매 프레임 로그가 쌓이지 않게 한 번만 시도한다. 피라미드가 비면 반투명 PS는 GetDimensions로 보고 원본만 쓴다.
			ENGINE_LOG_ERROR("Scene color mip compute shader is not loaded; rough refraction stays sharp.");
			m_SceneColorMipsFailed = true;
			return;
		}
	}

	// sceneColorMipsCS: 그룹 하나가 밉 0의 16×16을 맡는다.
	const uint32 width = mipTexture->GetWidth();
	const uint32 height = mipTexture->GetHeight();
	// 다시 복사할 때는 반투명 패스가 피라미드를 SRV(t18)로 묶어 둔 상태라 같은 텍스처를 UAV로 쓰려면 먼저 비운다.
	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
		(void)m_RHI->BindTexture(nullptr, slot);
	bool succeeded = IsSuccess(m_RHI->BindPipeline(m_SceneColorMipsPipeline)) &&
		IsSuccess(m_RHI->BindTexture(source->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS));
	for (uint32 mip = 0; succeeded && mip < 4; ++mip)
		succeeded = IsSuccess(m_RHI->BindComputeStorageTexture(mipTexture, mip, mip));
	if (succeeded && IsFailure(m_RHI->Dispatch((width + 15) / 16, (height + 15) / 16, 1)))
		ENGINE_LOG_ERROR("Scene color mip dispatch failed.");
	(void)m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
	for (uint32 slot = 0; slot < 4; ++slot)
		(void)m_RHI->BindComputeStorageTexture(nullptr, slot);
	m_RHI->InvalidatePipelineBinding(m_SceneColorMipsPipeline);
}

bool Renderer::HasShadowTransmittanceShader()
{
	EnsureDefaultShaders();
	const Shader* ps = m_ShadowTransmittancePS.Get();
	return ps && ps->GetRHIShader();
}

Shader* Renderer::GetDefaultShadowDepthVertexShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthVS.Get();
}
Shader* Renderer::GetDefaultShadowDepthPixelShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthPS.Get();
}
Shader* Renderer::GetDefaultShadowDepthSkinningVertexShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthSkinningVS.Get();
}
Shader* Renderer::ResolveVertexShader(Mesh* mesh, MaterialInterface* material, ERenderPassType passType)
{
	Shader* matVS = material ? material->GetVertexShader(passType) : nullptr;
	if (!mesh || !matVS) return matVS;
	const bool isSkinned = mesh->IsSkinned();
	const std::wstring vsKey = matVS->GetKey();
	const bool isSkinningVS = (vsKey.find(L"Skinning") != std::wstring::npos || vsKey.find(L"skinning") != std::wstring::npos);
	// 1. [안전 보장] 메시와 머티리얼의 스키닝 속성이 일치하면 기존 셰이더를 100% 그대로 유지합니다.
	// (기존의 모든 정상적인 정적 메시 드로우콜은 이 분기를 타고 그대로 렌더링되므로 안전합니다.)
	if (isSkinned == isSkinningVS)
	{
		return matVS;
	}
	// 2. [불일치 해결] 오직 타입이 어긋났을 때만 대체 셰이더를 찾습니다.
	EnsureDefaultShaders();
	if (isSkinned)
	{
		// 스킨드 메시인데 정적 VS가 온 경우 -> 스키닝 VS로 자동 승격
		if (passType == ERenderPassType::Shadow)
		{
			Shader* shadowSkinVS = m_DefaultShadowDepthSkinningVS.Get();
			return shadowSkinVS ? shadowSkinVS : matVS;
		}
		Shader* gbufferSkinVS = m_DefaultGBufferSkinningVS.Get();
		return gbufferSkinVS ? gbufferSkinVS : matVS;
	}
	else
	{
		// 정적 메시인데 스키닝 VS가 온 경우 -> 정적 VS로 안전 강등 (마테리얼 에디터 프리뷰 구체 등)
		if (passType == ERenderPassType::Shadow)
		{
			Shader* shadowVS = m_DefaultShadowDepthVS.Get();
			return shadowVS ? shadowVS : matVS;
		}
		Shader* gbufferVS = m_DefaultGBufferVS.Get();
		return gbufferVS ? gbufferVS : matVS;
	}
}
#pragma endregion
