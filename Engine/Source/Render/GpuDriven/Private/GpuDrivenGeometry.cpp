#include "GpuDrivenGeometry.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Mesh.h"
#include "MaterialInterface.h"
#include "Unicode.h"
#include <algorithm>
#include <chrono>
#include <cstring>

BEGIN(Engine)
namespace
{
	constexpr uint32 ComputeGroupSize = 64u;         // gpuDriven*CS.hlsl의 numthreads와 같아야 한다.
	constexpr uint32 MaxCandidates = 1u << 18;       // 262,144개. 넘으면 이번 뷰는 CPU 경로로 그린다.
	constexpr uint32 MinCandidateCapacity = 1024u;
	constexpr uint32 MinBatchCapacity = 64u;
	constexpr float UnboundedExtent = 1.0e30f;       // 경계가 없는 명령은 CPU 경로처럼 항상 보이게 한다.

	uint32 GrowCapacity(uint32 required, uint32 minimum)
	{
		uint32 capacity = minimum;
		while (capacity < required)
			capacity *= 2u;
		return capacity;
	}

	EResult EnsureComputePipeline(RHI* rhi, const wchar_t* key, RHIPipeline*& pipeline)
	{
		if (pipeline)
			return EResult::Success;

		auto handle = ResourceManager::Get().GetResourceHandle<Shader>(key);
		Shader* shader = handle.Get();
		if (!shader)
		{
			ENGINE_LOG_WARN("GPU driven shader resource is not loaded: {}", Unicode::WideToUtf8(key));
			return EResult::Fail;
		}
		if (!shader->GetRHIShader())
		{
			ENGINE_LOG_WARN("GPU driven shader has no RHI shader: {}", Unicode::WideToUtf8(key));
			return EResult::Fail;
		}

		RHIPipelineDesc desc{};
		desc.pipelineType = EPipelineType::Compute;
		desc.computeShader = shader->GetRHIShader();
		pipeline = rhi->CreatePipeline(desc);
		if (!pipeline)
			ENGINE_LOG_WARN("GPU driven compute pipeline creation failed: {}", Unicode::WideToUtf8(key));
		return pipeline ? EResult::Success : EResult::Fail;
	}
}

EResult GpuDrivenGeometry::Initialize(RHI* rhi)
{
	if (!rhi)
		return EResult::InvalidArgument;
	m_RHI = rhi;
	return EResult::Success;
}

void GpuDrivenGeometry::Free()
{
	for (auto& runs : m_Runs)
	{
		for (auto& run : runs)
			ReleaseRun(run);
		runs.clear();
	}
	for (auto& runs : m_FoliageRuns)
	{
		for (auto& run : runs)
		{
			Safe_Release(run.visible);
			Safe_Release(run.arguments);
		}
		runs.clear();
	}
	Safe_Release(m_FoliageCullPipeline);
	m_FoliagePipelineFailed = false;
	Safe_Release(m_ArgsInitPipeline);
	Safe_Release(m_CullPipeline);
	m_PipelineFailed = false;
	m_RHI = nullptr;
}

void GpuDrivenGeometry::BeginFrame()
{
	m_RunCursor = 0;
	m_FoliageRunCursor = 0;
}

bool GpuDrivenGeometry::CanUse()
{
	if (!m_RHI || m_PipelineFailed)
		return false;
	const RHICapabilities& caps = m_RHI->GetCapabilities();
	if (!caps.SupportsIndirectDraw || !caps.SupportsCompute)
		return false;
	// 셰이더·파이프라인을 만들지 못하면 오류 로그가 매 프레임 쌓이지 않게 한 번만 시도한다.
	m_PipelineFailed = !IsSuccess(EnsurePipelines());
	if (m_PipelineFailed)
		ENGINE_LOG_WARN("GPU driven geometry initialization failed. Static meshes will use CPU culling.");
	return !m_PipelineFailed;
}

EResult GpuDrivenGeometry::EnsurePipelines()
{
	if (!IsSuccess(EnsureComputePipeline(m_RHI, L"Resources/Shader/gpuDrivenArgsInitCS", m_ArgsInitPipeline)))
		return EResult::Fail;
	return EnsureComputePipeline(m_RHI, L"Resources/Shader/gpuDrivenFrustumCullCS", m_CullPipeline);
}

void GpuDrivenGeometry::ReleaseRun(Run& run)
{
	Safe_Release(run.candidates);
	Safe_Release(run.batchIndexCounts);
	Safe_Release(run.visible);
	Safe_Release(run.arguments);
	Safe_Release(run.readback);
	run = {};
}

EResult GpuDrivenGeometry::EnsureRunBuffers(Run& run, uint32 candidateCount, uint32 batchCount)
{
	if (run.candidates && run.candidateCapacity >= candidateCount && run.batchCapacity >= batchCount)
		return EResult::Success;

	// 버퍼를 다시 만들면 이전 프레임의 비교 결과도 사라진다.
	ReleaseRun(run);
	const uint32 candidateCapacity = GrowCapacity(candidateCount, MinCandidateCapacity);
	const uint32 batchCapacity = GrowCapacity(batchCount, MinBatchCapacity);
	const uint32 argumentBytes = batchCapacity * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE;

	run.candidates = m_RHI->CreateBuffer(nullptr, sizeof(GpuDrivenHeader) + candidateCapacity * static_cast<uint32>(sizeof(GpuDrivenCandidate)),
		sizeof(GpuDrivenCandidate), ERHIBufferType::Structured);
	run.batchIndexCounts = m_RHI->CreateBuffer(nullptr, batchCapacity * static_cast<uint32>(sizeof(uint32)), sizeof(uint32), ERHIBufferType::Structured);
	run.visible = m_RHI->CreateBuffer(nullptr, candidateCapacity * static_cast<uint32>(sizeof(InstanceData)), sizeof(InstanceData), ERHIBufferType::Storage);
	run.arguments = m_RHI->CreateBuffer(nullptr, argumentBytes, RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE, ERHIBufferType::IndirectArgs);
	run.readback = m_RHI->CreateBuffer(nullptr, argumentBytes, RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE, ERHIBufferType::Readback);
	if (!run.candidates || !run.batchIndexCounts || !run.visible || !run.arguments || !run.readback)
	{
		ENGINE_LOG_ERROR("Failed to create GPU driven culling buffers.");
		ReleaseRun(run);
		return EResult::Fail;
	}
	run.candidateCapacity = candidateCapacity;
	run.batchCapacity = batchCapacity;
	return EResult::Success;
}

void GpuDrivenGeometry::ComparePreviousResult(Run& run)
{
	if (!run.compareArmed)
		return;
	run.compareArmed = false;

	// 같은 프레임 슬롯을 다시 기록하는 지금은 이전 사용의 GPU 작업이 끝났다(RHI::BeginFrame이 펜스를 기다린다).
	const auto* arguments = static_cast<const uint32*>(run.readback->GetMappedPointer());
	if (!arguments)
		return;

	const uint32 argumentUints = RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE / sizeof(uint32);
	uint32 cpuTotal = 0;
	uint32 gpuTotal = 0;
	uint32 firstMismatch = UINT32_MAX;
	for (uint32 batch = 0; batch < run.cpuVisiblePerBatch.size(); ++batch)
	{
		const uint32 gpuVisible = arguments[batch * argumentUints + 1];
		cpuTotal += run.cpuVisiblePerBatch[batch];
		gpuTotal += gpuVisible;
		if (gpuVisible != run.cpuVisiblePerBatch[batch] && firstMismatch == UINT32_MAX)
			firstMismatch = batch;
	}

	m_Stats.comparedCpuVisible = cpuTotal;
	m_Stats.comparedGpuVisible = gpuTotal;
	++m_Stats.comparedRuns;
	if (firstMismatch != UINT32_MAX)
	{
		++m_Stats.mismatchedRuns;
		// 경계에 걸친 물체는 부동소수점 오차로 갈릴 수 있으므로 로그는 처음 몇 번만 남긴다.
		if (m_Stats.mismatchedRuns <= 16)
		{
			ENGINE_LOG_WARN("GPU culling differs from CPU culling. Visible CPU {} / GPU {} (first differing batch {}: CPU {} / GPU {}).",
				cpuTotal, gpuTotal, firstMismatch, run.cpuVisiblePerBatch[firstMismatch], arguments[firstMismatch * argumentUints + 1]);
		}
	}
}

EResult GpuDrivenGeometry::Cull(const std::vector<StaticDrawCommand>& commands, const Frustum& frustum, GpuDrivenCullResult& result)
{
	// 모든 반환 경로에서 이 호출의 CPU 시간을 남긴다.
	struct CullTimer
	{
		f32& target;
		std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		~CullTimer() { target = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - start).count(); }
	} cullTimer{ m_Stats.cullCpuMs };

	result.batches.clear();
	result.leftover.clear();
	result.instanceBuffer = nullptr;
	result.argumentBuffer = nullptr;

	if (!CanUse())
		return EResult::NotImplemented;

	// 1. 후보와 배치를 모은다. 정렬된 목록에서 (메시, 재질, mirrored)가 같은 연속 구간이 한 배치다.
	m_CandidateData.assign(sizeof(GpuDrivenHeader), 0);
	m_BatchIndexCounts.clear();
	std::vector<uint32> cpuVisiblePerBatch;
	uint32 candidateCount = 0;

	for (const StaticDrawCommand& command : commands)
	{
		Mesh* mesh = command.mesh;
		MaterialInterface* material = command.material;
		if (!mesh || !material)
			return EResult::Fail;

		if (command.heightfield || (command.foliageOwner && command.foliageOwner->treeSpace) ||
			!mesh->GetIndexBuffer() || mesh->GetIndexCount() == 0)
		{
			result.leftover.push_back(command);
			continue;
		}
		if (candidateCount >= MaxCandidates)
			return EResult::OutOfMemory;

		if (result.batches.empty() || result.batches.back().mesh != mesh || result.batches.back().material != material ||
			result.batches.back().mirrored != command.mirrored)
		{
			GpuDrivenBatch batch;
			batch.mesh = mesh;
			batch.material = material;
			batch.mirrored = command.mirrored;
			batch.firstCandidate = candidateCount;
			result.batches.push_back(batch);
			m_BatchIndexCounts.push_back(mesh->GetIndexCount());
			cpuVisiblePerBatch.push_back(0);
		}

		const uint32 batchIndex = static_cast<uint32>(result.batches.size() - 1);
		GpuDrivenCandidate candidate{};
		candidate.instance.worldMatrix = command.worldMatrix;
		candidate.instance.pickingData.x = static_cast<float>(command.pickingId);
		candidate.instance.pickingData.y = command.receiveDecals ? 0.0f : 1.0f;
		candidate.instance.pickingData.z = command.distanceFade;
		candidate.instance.pickingData.w = command.foliageData;
		candidate.instance.customData = command.customData;
		candidate.batchIndex = batchIndex;
		candidate.outputBase = result.batches.back().firstCandidate;
		for (int axis = 0; axis < 3; ++axis)
		{
			candidate.boundsMin[axis] = command.worldBounds ? command.worldBounds->min[axis] : -UnboundedExtent;
			candidate.boundsMax[axis] = command.worldBounds ? command.worldBounds->max[axis] : UnboundedExtent;
		}
		// CPU 기준 경로(Renderer::RenderMeshes)와 같은 판정
		if (m_CompareEnabled && (!command.worldBounds || FrustumCuller::TestBoundingBox(frustum, *command.worldBounds)))
			++cpuVisiblePerBatch.back();

		++result.batches.back().candidateCount;
		++candidateCount;
		const auto* bytes = reinterpret_cast<const uint8*>(&candidate);
		m_CandidateData.insert(m_CandidateData.end(), bytes, bytes + sizeof(candidate));
	}

	const uint32 batchCount = static_cast<uint32>(result.batches.size());
	if (batchCount == 0)
		return EResult::Success; // 전부 CPU 경로로 그린다.

	// 2. 이번 프레임의 실행 버퍼를 얻고, 이 슬롯의 이전 비교를 마친다.
	auto& runs = m_Runs[m_RHI->GetFrameResourceIndex()];
	if (m_RunCursor >= runs.size())
		runs.resize(m_RunCursor + 1);
	Run& run = runs[m_RunCursor];
	ComparePreviousResult(run);
	if (IsFailure(EnsureRunBuffers(run, candidateCount, batchCount)))
		return EResult::Fail;
	++m_RunCursor;

	GpuDrivenHeader header{};
	for (uint32 i = 0; i < 6; ++i)
		header.planes[i] = vec4(frustum.Planes[i].Normal, frustum.Planes[i].Distance);
	header.candidateCount = candidateCount;
	header.batchCount = batchCount;
	std::memcpy(m_CandidateData.data(), &header, sizeof(header));

	if (IsFailure(run.candidates->UpdateData(m_CandidateData.data(), static_cast<uint32>(m_CandidateData.size()))) ||
		IsFailure(run.batchIndexCounts->UpdateData(m_BatchIndexCounts.data(), batchCount * static_cast<uint32>(sizeof(uint32)))))
		return EResult::Fail;

	// 3. 인자를 초기화하고 컬링한다. u0 = 보이는 인스턴스, u1 = 간접 인자, t6 = 후보, t9 = 배치별 인덱스 수.
	// 두 슬롯에 묶는 읽기 버퍼는 이 Compute가 끝나면 푼다. 조명 패스가 같은 슬롯에 자기 버퍼를 다시 묶는다.
	if (IsFailure(m_RHI->BindStorageBuffer(run.candidates, 0)) || IsFailure(m_RHI->BindStorageBuffer(run.batchIndexCounts, 2)))
		return EResult::Fail;

	EResult dispatch = m_RHI->BindPipeline(m_ArgsInitPipeline);
	if (IsSuccess(dispatch)) dispatch = m_RHI->BindComputeStorageBuffer(run.arguments, 1);
	if (IsSuccess(dispatch)) dispatch = m_RHI->Dispatch((batchCount + ComputeGroupSize - 1) / ComputeGroupSize, 1, 1);
	if (IsSuccess(dispatch)) dispatch = m_RHI->ResourceBarrierUAV(run.arguments);
	if (IsSuccess(dispatch)) dispatch = m_RHI->BindPipeline(m_CullPipeline);
	if (IsSuccess(dispatch)) dispatch = m_RHI->BindComputeStorageBuffer(run.visible, 0);
	if (IsSuccess(dispatch)) dispatch = m_RHI->BindComputeStorageBuffer(run.arguments, 1);
	if (IsSuccess(dispatch)) dispatch = m_RHI->Dispatch((candidateCount + ComputeGroupSize - 1) / ComputeGroupSize, 1, 1);
	if (IsSuccess(dispatch)) dispatch = m_RHI->TransitionStorageBufferToShaderRead(run.visible);
	if (IsSuccess(dispatch)) dispatch = m_RHI->TransitionBufferToIndirectArgument(run.arguments);
	if (IsSuccess(dispatch) && m_CompareEnabled)
		dispatch = m_RHI->CopyBufferToReadback(run.arguments, run.readback, batchCount * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE);

	// 후속 그래픽스 드로우가 파이프라인과 루트 시그니처를 다시 묶게 한다.
	m_RHI->InvalidatePipelineBinding(m_CullPipeline);
	m_RHI->BindStorageBuffer(nullptr, 0);
	m_RHI->BindStorageBuffer(nullptr, 2);
	if (IsFailure(dispatch))
	{
		ENGINE_LOG_ERROR("GPU driven culling dispatch failed.");
		return EResult::Fail;
	}

	run.cpuVisiblePerBatch = std::move(cpuVisiblePerBatch);
	run.compareArmed = m_CompareEnabled;
	m_Stats.candidateCount = candidateCount;
	m_Stats.batchCount = batchCount;
	result.instanceBuffer = run.visible;
	result.argumentBuffer = run.arguments;
	return EResult::Success;
}
EResult GpuDrivenGeometry::CullFoliage(const FoliageDrawBatch& batch, const Frustum& frustum, const vec3& eye,
	GpuDrivenCullResult& result, bool isShadow, RHITexture* hizTexture, const mat4* prevViewProj)
{
	const auto* source = batch.source.get();
	if (!m_RHI || !source || source->instances.empty() || source->instances.size() > MaxCandidates)
		return EResult::InvalidArgument;
	if (!IsFoliageFadeConfigurationValid(*source) || !IsFoliagePickingRangeValid(batch))
		return EResult::InvalidArgument;
	const auto& capabilities = m_RHI->GetCapabilities();
	if (!capabilities.SupportsIndirectDraw || !capabilities.SupportsCompute || m_FoliagePipelineFailed)
		return EResult::NotImplemented;
	if (EnsureComputePipeline(m_RHI, L"Resources/Shader/foliageCullCS", m_FoliageCullPipeline) != EResult::Success)
	{
		m_FoliagePipelineFailed = true;
		return EResult::NotImplemented;
	}

	struct Constants
	{
		vec4 planes[6];
		vec4 camera;
		vec4 transition;
		vec4 rangePicking;
		vec4 shape[3];
		vec4 mode;
		glm::uvec4 indexCountsAndLods;
		glm::uvec4 control;
		vec4 density;
		mat4 prevViewProj;
		vec4 hizParams;
	};
	static_assert(sizeof(Constants) == 336 && offsetof(Constants, camera) == 96 && offsetof(Constants, control) == 224);
	Constants constants{};
	for (uint32 i = 0; i < 6; ++i)
		constants.planes[i] = vec4(frustum.Planes[i].Normal, frustum.Planes[i].Distance);
	constants.camera = vec4(eye, source->billboardFadeInEnd);
	constants.transition = source->transition;
	// 그림자 패스에서 다단계 메시 LOD가 있으면 잔디·소형 식생은 저정점 LOD1을 바로 사용해 GPU 비용을 줄이고,
	// 바람에 흔들리는 근거리 나무는 G-Buffer(LOD0)와의 삼각형 불일치로 잎 내부 자기 차폐가 점멸하지 않도록 근거리 LOD0 구간을 유지한다.
	if (isShadow && source->lodCount > 1u && source->mode[1] != -4.0f)
	{
		constexpr f32 TreeShadowLod0MaxDistance = 24.0f;
		const bool isTreeFoliage = source->treeSpace.has_value() || (source->mode[0] < 0.0f && source->mode[0] != -4.0f);
		const f32 shadowLod1Start = isTreeFoliage ? (std::min)(source->transition.x, TreeShadowLod0MaxDistance) : 0.0f;
		constants.transition.x = shadowLod1Start;
		constants.transition.y = shadowLod1Start;
	}
	const vec2 activeRange = (isShadow && source->shadowRange && source->shadowRange->x > 0.0f) ? *source->shadowRange : source->range;
	constants.rangePicking = vec4(activeRange, static_cast<f32>(batch.pickingId), source->minDistance);
	constants.density = vec4(source->densityFalloffDistance, FoliageMinDensityFraction, 0.0f, 0.0f);
	const bool useHiZ = !isShadow && hizTexture && prevViewProj && hizTexture->GetWidth() > 0 && hizTexture->GetHeight() > 0;
	if (useHiZ)
	{
		constants.prevViewProj = *prevViewProj;
		constants.hizParams = vec4(static_cast<f32>(hizTexture->GetWidth()), static_cast<f32>(hizTexture->GetHeight()), 1.0f, 0.0005f);
	}
	else
	{
		constants.prevViewProj = mat4(1.0f);
		constants.hizParams = vec4(0.0f);
	}

	const uint32 count = static_cast<uint32>(source->instances.size());
	result = {};
	for (uint32 lod = 0; lod < source->lodCount; ++lod)
	{
		auto* mesh = source->meshes[lod];
		if (!mesh || !source->materials[lod] || !mesh->GetIndexBuffer() || mesh->GetIndexCount() == 0)
			return EResult::NotImplemented;

		constants.indexCountsAndLods[lod] = mesh->GetIndexCount();
		constants.mode[lod] = source->mode[lod];
		constants.shape[lod] = source->shape[lod]; // 모델 잔디는 mode가 0이어도 높이 정규화 값(y > 0)을 쓴다.
		result.batches.push_back({ mesh, source->materials[lod], source->mode[lod] == -4.0f ? false : source->mirrored, lod * count, count });
		result.batches.back().treeSpace = source->treeSpace ? &*source->treeSpace : nullptr;
	}
	constants.indexCountsAndLods.w = source->lodCount;
	constants.control = glm::uvec4(count, 1u, batch.pickingBase, batch.pickingCount);

	// Structured 업로드 힙은 처음 올린 뒤 해당 타일·레이어가 바뀔 때까지 그대로 읽는다.
	auto& input = batch.source->buffer;
	if (!input)
	{
		auto* buffer = m_RHI->CreateBuffer(batch.source->instances.data(), count * static_cast<uint32>(sizeof(FoliageGpuInstance)),
			sizeof(FoliageGpuInstance), ERHIBufferType::Structured);
		if (!buffer) return EResult::Fail;
		input.reset(buffer, [](RHIBuffer* resource) { Safe_Release(resource); });
	}

	auto& runs = m_FoliageRuns[m_RHI->GetFrameResourceIndex()];
	if (m_FoliageRunCursor == runs.size()) runs.emplace_back();
	auto& run = runs[m_FoliageRunCursor++];
	const uint32 required = count * source->lodCount;
	if (run.capacity < required)
	{
		Safe_Release(run.visible);
		Safe_Release(run.arguments);
		run.capacity = 0;
		const uint32 capacity = GrowCapacity(required, 64u);
		run.visible = m_RHI->CreateBuffer(nullptr, capacity * static_cast<uint32>(sizeof(InstanceData)), sizeof(InstanceData), ERHIBufferType::Storage);
		run.arguments = m_RHI->CreateBuffer(nullptr, 3u * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE,
			RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE, ERHIBufferType::IndirectArgs);
		if (!run.visible || !run.arguments) return EResult::Fail;
		run.capacity = capacity;
	}

	EResult status = m_RHI->BindStorageBuffer(input.get(), 0);
	if (status == EResult::Success) status = m_RHI->BindPipeline(m_FoliageCullPipeline);
	if (status == EResult::Success && useHiZ) status = m_RHI->BindTexture(hizTexture, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	if (status == EResult::Success) status = m_RHI->BindComputeStorageBuffer(run.visible, 0);
	if (status == EResult::Success) status = m_RHI->BindComputeStorageBuffer(run.arguments, 1);
	if (status == EResult::Success) status = m_RHI->BindConstantBuffer(&constants, sizeof(constants), 2);
	if (status == EResult::Success) status = m_RHI->Dispatch(1, 1, 1);
	if (status == EResult::Success) status = m_RHI->ResourceBarrierUAV(run.arguments);
	constants.control.y = 0u;
	if (status == EResult::Success) status = m_RHI->BindConstantBuffer(&constants, sizeof(constants), 2);
	if (status == EResult::Success) status = m_RHI->Dispatch((count + ComputeGroupSize - 1u) / ComputeGroupSize, 1, 1);
	if (status == EResult::Success) status = m_RHI->TransitionStorageBufferToShaderRead(run.visible);
	if (status == EResult::Success) status = m_RHI->TransitionBufferToIndirectArgument(run.arguments);

	if (status != EResult::Success) return status;
	result.instanceBuffer = run.visible;
	result.argumentBuffer = run.arguments;
	return EResult::Success;
}
END
