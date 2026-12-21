#include "Renderer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "PipelineManager.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "InstanceData.h"
#include "Mesh.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "UIAlphaMaskGeometry.h"
#include <algorithm>
#include <chrono>

// 중간 실패 반환까지 포함해 스프라이트·GPU 입자 그리기의 CPU 시간을 프레임 통계에 더한다.
struct SpriteTimer
{
	Engine::Renderer::SpriteFrameStats& stats;
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	~SpriteTimer() { stats.cpuMs += std::chrono::duration<Engine::f64, std::milli>(std::chrono::steady_clock::now() - start).count(); }
};

EResult Renderer::RenderSprite(f32 dt, vector<SpriteDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	// TilemapRenderSystem·SpriteRenderSystem 등 여러 제출 경로의 명령을 (sortingLayerID, orderInLayer) 순으로 통합 정렬한다.
	// 동일 레이어·순서 내에서는 각 시스템 SpriteBatcher가 묶어 둔 (material, texture, mesh) 연속 구간을 보존한다.
	std::stable_sort(commands.begin(), commands.end(), [](const SpriteDrawCommand& a, const SpriteDrawCommand& b) {
		if (a.sortingLayerID != b.sortingLayerID) return a.sortingLayerID < b.sortingLayerID;
		return a.orderInLayer < b.orderInLayer;
	});

	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();

	auto& samplerManager = SamplerManager::Get();
	RHISampler* sampler = samplerManager.GetDefaultSampler();

	if (renderPass->UsesPointSpriteSampling())
	{
		SamplerDesc desc{};
		desc.MinFilter = ESamplerFilter::Point;
		desc.MagFilter = ESamplerFilter::Point;
		desc.MipFilter = ESamplerFilter::Point;
		sampler = samplerManager.GetOrCreateSampler(desc);
	}

	if (!sampler)
		return EResult::Fail;

	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	Texture* lastTexture = nullptr;

	MaterialInterface* batchMaterial = nullptr;
	Mesh* batchMesh = nullptr;
	Texture* batchTexture = nullptr;
	vector<SpriteInstanceData> instanceBatch;
	instanceBatch.reserve(128);

	const SpriteTimer spriteTimer{ m_SpriteStats };
	m_SpriteStats.instances += static_cast<uint32>(commands.size());

	auto flushBatch = [&]() -> EResult
		{
			if (instanceBatch.empty() || !batchMesh || !batchMaterial || !batchTexture)
				return EResult::Success;

			if (batchMaterial != lastMaterial || batchMesh != lastMesh)
			{
				const auto bindResult = BindMeshPipeline(batchMesh, batchMaterial, passType, pipelineDesc);
				if (bindResult != EResult::Success)
				{
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMaterial = batchMaterial;
			}

			if (batchTexture != lastTexture)
			{
				RHITexture* rhiTexture = batchTexture->GetRHITexture();
				if (!rhiTexture || IsFailure(m_RHI->BindTextureSampler(rhiTexture, sampler, 0)))
				{
					instanceBatch.clear();
					return EResult::Fail;
				}
				lastTexture = batchTexture;
			}

			if (batchMesh != lastMesh)
			{
				if (IsFailure(batchMesh->Bind(0)))
				{
					instanceBatch.clear();
					return EResult::Fail;
				}
				lastMesh = batchMesh;
			}

			const uint32 instanceCount = static_cast<uint32>(instanceBatch.size());
			++m_SpriteStats.draws;
			if (IsFailure(m_RHI->BindInstanceBuffer(instanceBatch.data(), instanceCount, sizeof(SpriteInstanceData))))
			{
				instanceBatch.clear();
				return EResult::Fail;
			}

			const EResult result = batchMesh->GetIndexBuffer()
				? m_RHI->DrawIndexedInstanced(batchMesh->GetIndexCount(), instanceCount)
				: m_RHI->DrawInstanced(batchMesh->GetVertexCount(), instanceCount);

			instanceBatch.clear();
			return result;
		};

	for (const auto& command : commands)
	{
		if (!command.mesh || !command.material || !command.texture)
			return EResult::Fail;

		RHITexture* texture = command.texture->GetRHITexture();
		if (!texture || !command.mesh->GetIndexBuffer())
			return EResult::Fail;

		// 머티리얼·메시·텍스처 상태가 변경되거나 최대 인스턴스 배치 수(1024) 도달 시 이전 배치 일괄 제출
		if (batchMesh && (command.material != batchMaterial || command.mesh != batchMesh ||
			command.texture != batchTexture || instanceBatch.size() >= 1024))
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;
		}

		batchMaterial = command.material;
		batchMesh = command.mesh;
		batchTexture = command.texture;

		const f32 needsSrgbDecode = IsSRGBFormat(texture->GetFormat()) ? 0.0f : 1.0f;
		const f32 flipSignX = command.uvTransform.z < 0.0f ? -1.0f : 1.0f;
		const f32 flipSignY = command.uvTransform.w < 0.0f ? -1.0f : 1.0f;
		SpriteInstanceData inst{};
		inst.worldMatrix = command.worldMatrix;
		inst.color = command.color;
		inst.uvTransform = command.uvTransform;
		inst.pickingData = vec4(static_cast<float>(command.pickingId), needsSrgbDecode, flipSignX, flipSignY);
		instanceBatch.push_back(inst);
	}

	return flushBatch();
}

EResult Renderer::RenderGpuParticles(const vector<GpuParticleDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	// shortcut: 그림자를 드리우지 않는다(섀도 VS가 입자 위치를 모른다), 필요하면 섀도용 GPU 입자 VS를 따로 만든다.
	if (commands.empty() || m_GpuParticlesFailed || renderPass->GetPassType() == ERenderPassType::Shadow) return EResult::Success;

	RHIPipelineDesc passDesc;
	if (const EResult result = PreparePassPipelineDesc(renderPass, passDesc); IsFailure(result)) return result;
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!m_GpuParticleVS.IsValid() || !m_GpuParticleVS.Get())
		m_GpuParticleVS = ResourceManager::Get().GetResourceHandle<Shader>(L"Resources/Shader/GBufferGpuParticleVS");
	Shader* vertexShader = m_GpuParticleVS.Get();
	if (!sampler || !vertexShader || !vertexShader->GetRHIShader())
	{
		static bool s_Logged = false;
		if (!std::exchange(s_Logged, true)) ENGINE_LOG_ERROR("GPU particle vertex shader is not loaded; GPU particles are not drawn.");
		return EResult::Success;
	}

	const SpriteTimer timer{ m_SpriteStats };
	for (const auto& command : commands)
	{
		if (!command.mesh || !command.material || !command.state || command.count == 0) continue;
		if (frustum && command.worldBounds && !FrustumCuller::TestBoundingBox(*frustum, *command.worldBounds)) continue;
		if (!command.mesh->GetIndexBuffer()) continue;

		// 머티리얼의 픽셀 셰이더·블렌드·깊이는 그대로 두고 정점 셰이더만 GPU 입자용으로 바꾼다.
		RHIPipelineDesc desc = passDesc;
		if (IsFailure(PrepareMeshPipelineDesc(command.mesh, command.material, renderPass->GetPassType(), desc))) continue;
		desc.vertexShader = vertexShader->GetRHIShader();
		RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
		if (!pipeline) continue;

		if (IsFailure(m_RHI->BindPipeline(pipeline)) || IsFailure(command.material->Bind(2)))
			return EResult::Fail;

		// 머티리얼이 슬롯 0 텍스처를 직접 바인딩하지 않은 기존 이펙트만 이미터/폴백 텍스처로 t0를 채운다.
		if (!command.material->GetTextureBySlot(0) && command.texture)
		{
			if (RHITexture* texture = command.texture->GetRHITexture())
			{
				if (IsFailure(m_RHI->BindTextureSampler(texture, sampler, 0)))
					return EResult::Fail;
			}
		}

		if (IsFailure(command.mesh->Bind(0)) ||
			IsFailure(m_RHI->BindConstantBuffer(&command.constants, sizeof(GpuParticleConstants), 1)) ||
			IsFailure(m_RHI->BindInstanceBuffer(command.state.get(), 0)) ||
			IsFailure(m_RHI->DrawIndexedInstanced(command.mesh->GetIndexCount(), command.count)))
			return EResult::Fail;
		m_SpriteStats.gpuInstances += command.count;
		++m_SpriteStats.gpuDraws;
	}
	return EResult::Success;
}

EResult Renderer::RenderDynamicGeometry(const vector<DynamicGeometryDrawCommand>& commands, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;

	RHIPipelineDesc pipelineDesc;
	if (const EResult result = PreparePassPipelineDesc(renderPass, pipelineDesc); IsFailure(result)) return result;
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!sampler) return EResult::Fail;

	// 메시와 같은 2스트림 레이아웃(슬롯 0: 위치, 슬롯 1: 재질 속성)을 써서 기존 스프라이트 VS를 그대로 사용한다.
	static const vector<InputLayoutDesc> s_DynamicLayouts = { VertexPosition::Layout, VertexMaterial::Layout };
	const ERenderPassType passType = renderPass->GetPassType();

	for (const auto& command : commands)
	{
		const uint32 vertexCount = static_cast<uint32>(command.positions.size());
		if (!command.material || !command.texture || vertexCount < 3 || command.attributes.size() != vertexCount) continue;
		RHITexture* rhiTexture = command.texture->GetRHITexture();
		if (!rhiTexture) continue;

		if (PrepareMeshPipelineDesc(nullptr, command.material, passType, pipelineDesc) != EResult::Success) continue;
		pipelineDesc.inputLayouts = s_DynamicLayouts;
		pipelineDesc.topology = command.topology;
		auto* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
		if (!pipeline || IsFailure(m_RHI->BindPipeline(pipeline))) continue;

		// 동적 정점 버퍼를 지원하지 않는 백엔드는 조용히 건너뛴다. (호출 측 대체 경로는 3단계에서 처리)
		const EResult vbResult = m_RHI->BindDynamicVertexBuffer(0, command.positions.data(), vertexCount, sizeof(VertexPosition));
		if (vbResult == EResult::NotImplemented) return EResult::Success;
		if (IsFailure(vbResult) ||
			IsFailure(m_RHI->BindDynamicVertexBuffer(1, command.attributes.data(), vertexCount, sizeof(VertexMaterial))))
			return EResult::Fail;

		const f32 needsSrgbDecode = IsSRGBFormat(rhiTexture->GetFormat()) ? 0.0f : 1.0f;
		SpriteInstanceData instance{};
		instance.worldMatrix = glm::identity<mat4>();
		instance.color = command.color;
		instance.uvTransform = vec4(0.0f, 0.0f, 1.0f, 1.0f);
		instance.pickingData = vec4(static_cast<f32>(command.pickingId), needsSrgbDecode, 1.0f, 1.0f);

		if (IsFailure(m_RHI->BindTextureSampler(rhiTexture, sampler, 0)) ||
			IsFailure(m_RHI->BindInstanceBuffer(&instance, 1, sizeof(SpriteInstanceData))) ||
			IsFailure(m_RHI->DrawInstanced(vertexCount, 1)))
			return EResult::Fail;
	}
	return EResult::Success;
}

EResult Renderer::RenderUIImages(const vector<UIImageDrawCommand>& commands, RenderPass* renderPass, uint32 width, uint32 height)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;
	struct AlphaMaskUBO
	{
		vec4 xPlane{ 0.0f };
		vec4 yPlane{ 0.0f };
		vec4 uvTransform{ 0.0f };
		vec4 uvClamp{ 0.0f };
	};
	struct ImageUBO
	{
		mat4 worldMatrix;
		vec4 uvRect;
		vec2 tiling;
		vec2 offset;
		vec4 color;
		UIEllipseMaskPlanes ellipseMaskPlanes;
		std::array<AlphaMaskUBO, MaxUIAlphaMasks> alphaMasks;
	};
	static_assert(sizeof(AlphaMaskUBO) == 64);
	static_assert(sizeof(ImageUBO) == 368);
	static_assert(offsetof(ImageUBO, color) == 96);
	static_assert(offsetof(ImageUBO, ellipseMaskPlanes) == 112);
	static_assert(offsetof(ImageUBO, alphaMasks) == 240);
	auto* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!sampler) return EResult::Fail;
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult)) return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	auto defaultMaterialHandle = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/UIMaterial.bammat.json");
	if (!defaultMaterialHandle.IsValid())
		defaultMaterialHandle = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Resources/Material/UIMaterial.bammat.json");
	auto* defaultMaterial = defaultMaterialHandle.Get();
	auto* defaultPixelShader = defaultMaterial ? defaultMaterial->GetPixelShader(passType) : nullptr;
	MaterialInterface* lastMaterial = nullptr;
	bool bindAlphaTextures = false;
	vec2 lastCanvasSize(0.0f);
	const glm::uvec4 fullScissor(0, 0, width, height);
	glm::uvec4 lastScissor = fullScissor;
	for (const auto& command : commands)
	{
		Texture* texture = command.textureHandle.Get();
		MaterialInterface* material = command.alphaMaskCount > 0 ? defaultMaterial : command.materialHandle.Get();
		if (command.alphaMaskCount > MaxUIAlphaMasks || (command.alphaMaskCount > 0 && !defaultPixelShader)) continue;
		if (!texture || !material || !texture->GetRHITexture() ||
			command.canvasSize.x <= 0.0f || command.canvasSize.y <= 0.0f) return EResult::InvalidArgument;
		if (material != lastMaterial)
		{
			if (IsFailure(BindMeshPipeline(nullptr, material, passType, pipelineDesc)))
			{
				if (defaultMaterial && defaultMaterial != material &&
					IsSuccess(BindMeshPipeline(nullptr, defaultMaterial, passType, pipelineDesc)))
				{
					lastMaterial = defaultMaterial;
				}
				else
				{
					continue;
				}
			}
			else
			{
				lastMaterial = material;
			}
			bindAlphaTextures = defaultPixelShader && lastMaterial->GetPixelShader(passType) == defaultPixelShader;
		}
		if (command.canvasSize != lastCanvasSize)
		{
			CameraBuffer camera{};
			camera.viewMatrix = camera.invViewMatrix = mat4(1.0f);
			camera.projMatrix = glm::ortho(0.0f, command.canvasSize.x, command.canvasSize.y, 0.0f, -1.0f, 1.0f);
			camera.invProjMatrix = glm::inverse(camera.projMatrix);
			camera.viewProjMatrix = camera.projMatrix;
			camera.invViewProjMatrix = camera.invProjMatrix;

			if (IsFailure(m_RHI->BindConstantBuffer(&camera, sizeof(camera), 0)))
				return EResult::Fail;

			lastCanvasSize = command.canvasSize;
		}
		glm::uvec4 scissor = fullScissor;
		if (const auto& clip = command.clipRect)
		{
			if (!std::isfinite(clip->x) || !std::isfinite(clip->y) || !std::isfinite(clip->z) || !std::isfinite(clip->w))
				return EResult::InvalidArgument;
			const vec2 scale = vec2(width, height) / command.canvasSize;
			const auto toPixel = [](float edge, float pixelScale, uint32 limit)
			{
				// Use half-open bounds at pixel centers, matching the logical hit test.
				return static_cast<uint32>(glm::clamp(std::ceil(edge * pixelScale - 0.5f), 0.0f, static_cast<float>(limit)));
			};
			scissor = { toPixel(clip->x, scale.x, width), toPixel(clip->y, scale.y, height),
				toPixel(clip->z, scale.x, width), toPixel(clip->w, scale.y, height) };
			if (scissor.x >= scissor.z || scissor.y >= scissor.w) continue;
		}
		if (scissor != lastScissor)
		{
			if (IsFailure(m_RHI->SetScissorRect(scissor.x, scissor.y, scissor.z, scissor.w))) return EResult::Fail;
			lastScissor = scissor;
		}
		ImageUBO data{};
		data.worldMatrix = command.worldMatrix;
		data.uvRect = vec4(vec2(command.uvTransform),
			vec2(command.uvTransform) + vec2(command.uvTransform.z, command.uvTransform.w));
		data.tiling = vec2(1.0f);
		data.color = command.color;
		data.ellipseMaskPlanes.fill(vec4(0.0f));
		const auto maskPlanes = std::min(command.ellipseMaskCount, MaxUIEllipseMasks) * 2;
		std::copy_n(command.ellipseMaskPlanes.begin(), maskPlanes, data.ellipseMaskPlanes.begin());
		auto* baseTexture = texture->GetRHITexture();
		std::array<RHITexture*, MaxUIAlphaMasks> alphaTextures;
		alphaTextures.fill(baseTexture);
		bool validMasks = true;
		for (std::size_t i = 0; i < command.alphaMaskCount; ++i)
		{
			const auto& region = command.alphaMasks[i];
			const auto* mask = region.texture.Get();
			auto* maskTexture = mask ? mask->GetRHITexture() : nullptr;
			if (!maskTexture || maskTexture->GetWidth() == 0 || maskTexture->GetHeight() == 0)
			{
				validMasks = false;
				break;
			}
			alphaTextures[i] = maskTexture;
			const vec2 textureSize(maskTexture->GetWidth(), maskTexture->GetHeight());
			data.alphaMasks[i] = { region.xPlane, region.yPlane, region.uvTransform, UIAlphaMaskUVBounds(region.uvTransform, textureSize) };
		}
		if (!validMasks) continue;
		if (bindAlphaTextures)
		{
			// SDL declares all fragment descriptors, including both inactive mask slots.
			for (uint32 i = 0; i < alphaTextures.size(); ++i)
				if (IsFailure(m_RHI->BindTextureSampler(alphaTextures[i], sampler, 1 + i))) return EResult::Fail;
		}
		if (IsFailure(m_RHI->BindConstantBuffer(&data, sizeof(data), 1)) ||
			IsFailure(m_RHI->BindTextureSampler(baseTexture, sampler, 0)) ||
			IsFailure(m_RHI->Draw(6))) return EResult::Fail;
	}
	if (lastScissor != fullScissor && IsFailure(m_RHI->SetScissorRect(0, 0, width, height)))
		return EResult::Fail;
	// Restore the pass projection for legacy UI components drawn afterwards.
	if (renderPass->GetRenderTargetCount() > 0)
	{
		if (auto* target = RenderTargetManager::Get().GetRenderTarget(renderPass->GetRenderTargetName(0)))
		{
			CameraBuffer camera{};
			camera.viewMatrix = camera.invViewMatrix = mat4(1.0f);
			camera.projMatrix = glm::ortho(0.0f, float(target->GetWidth()),
				float(target->GetHeight()), 0.0f, -1.0f, 1.0f);
			camera.invProjMatrix = glm::inverse(camera.projMatrix);
			camera.viewProjMatrix = camera.projMatrix;
			camera.invViewProjMatrix = camera.invProjMatrix;
			return m_RHI->BindConstantBuffer(&camera, sizeof(camera), 0);
		}
	}
	return EResult::Success;
}
