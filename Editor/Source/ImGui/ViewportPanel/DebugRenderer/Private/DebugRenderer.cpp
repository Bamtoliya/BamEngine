#pragma once

#include "DebugRenderer.h"
#include "DebugOverlayRegistry.h"
#include "ComponentEnable.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "PipelineManager.h"
#include "RenderTargetManager.h"
#include "SceneManager.h"
#include "WorldComponents.h"
#include "PhysicsComponent.h"
#include "SpringArmComponent.h"
#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif
#if BAM_WITH_GAMEPLAY_PACK
#include "HitboxComponent.h"
#include "InteractableComponent.h"
#endif
#if BAM_WITH_NAVIGATION_MODULE
#include "NavAgentComponent.h"
#include "AIPerceptionComponent.h"
#include "NavGrid.h"
#include "NavMesh.h"
#include "NavigationSystem.h"
#endif
#include "SelectionManager.h"
#include "TransformSystem.h"
#include "Mesh.h"
#include <algorithm>
#include <cmath>

void DebugRenderer::Initialize(const wstring& prefix)
{
	ResourceManager& rm = ResourceManager::Get();

	ShaderDesc vsDesc = {};
	{
		vsDesc.Key			= L"DebugLineVS";
		vsDesc.Path			= L"Resources/Shader/bin/dxil/debugLineVS.cso";
		vsDesc.spirvPath	= L"Resources/Shader/bin/spirv/debugLineVS.spv";
		vsDesc.shaderType = EShaderType::Vertex;
		vsDesc.entryPoint = "main";
		auto handle = rm.LoadResource<Shader>(&vsDesc);
		//rm.SaveToBinaryFile(handle.Get(), L"Resources/Shader/debugLine.vert.bamshader");
	}

	ShaderDesc psDesc = {};
	{
		psDesc.Key			= L"DebugLinePS";
		psDesc.Path			= L"Resources/Shader/bin/dxil/debugLinePS.cso";
		psDesc.spirvPath	= L"Resources/Shader/bin/spirv/debugLinePS.spv";
		psDesc.shaderType = EShaderType::Fragment;
		psDesc.entryPoint = "main";
		auto handle = rm.LoadResource<Shader>(&psDesc);
		//rm.SaveToBinaryFile(handle.Get(), L"Resources/Shader/debugLine.frag.bamshader");
	}

	m_Vertices.reserve(2 * m_MaxLines);

	m_RenderPassID = Engine::RenderPassManager::Get().RegisterRenderPass(
		prefix + L"_DebugPass", {}, L"",
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.f, 0.f, -1.f), 500, ERenderSortType::None, ERenderPassType::Custom, EBlendMode::None);
}

void DebugRenderer::Free()
{
	for (auto& buffer : m_VertexBuffers)
		Safe_Release(buffer);

	m_Vertices.clear();
	ReleaseNavMeshBuffers();
}

void DebugRenderer::SubmitDebugDraw(const CameraBuffer& cameraBuffer, const wstring& colorRTName)
{
	if (m_DrawColliders)
		RegisterColliderDebug(cameraBuffer);
	if (m_DrawGameplayGizmos)
		RegisterGameplayDebug(cameraBuffer);
	if (m_ShowNavGridOverlay)
		RegisterNavGridDebug(cameraBuffer);
	DebugOverlayRegistry::InvokeAll(DebugOverlayContext{
		*this,
		cameraBuffer,
		SceneManager::Get().GetCurrentScene(),
		m_DrawColliders,
		m_DrawGameplayGizmos,
		m_ShowNavGridOverlay,
		m_ShowNavMeshOverlay
	});
	if (m_ShowNavMeshOverlay)
		UpdateNavMeshBuffers();

	const bool hasNavMeshDraw = m_ShowNavMeshOverlay && (m_NavMeshFillVertexCount > 0 || m_NavMeshLineVertexCount > 0);
	if ((m_Vertices.empty() && !hasNavMeshDraw) || colorRTName.empty()) return;

	RenderPass* pass = Engine::RenderPassManager::Get().GetRenderPassByID(m_RenderPassID);
	pass->SetColorAttachments({ colorRTName });
	Renderer::Get().RegisterViewportCamera(cameraBuffer, pass);

	Engine::Renderer::Get().SubmitCustomCommand(
		[this](f32 dt, Engine::RenderPass* pass)->EResult
		{
			const bool hasLines = !m_Vertices.empty();
			const bool hasNavMesh = m_ShowNavMeshOverlay && (m_NavMeshFillVertexCount > 0 || m_NavMeshLineVertexCount > 0);
			if (!hasLines && !hasNavMesh) return EResult::Success;

			Engine::RHI* rhi = Engine::Renderer::Get().GetRHI();
			if (!rhi)
			{
				m_Vertices.clear();
				return EResult::Fail;
			}

			ResourceManager& rm = ResourceManager::Get();
			auto debugVSHandle = rm.GetResourceHandle<Shader>(L"DebugLineVS");
			auto debugPSHandle = rm.GetResourceHandle<Shader>(L"DebugLinePS");
			if (!debugVSHandle || !debugPSHandle)
			{
				m_Vertices.clear();
				return EResult::Fail;
			}

			RHIPipelineDesc baseDesc = {};
			baseDesc.pipelineType = EPipelineType::Graphics;
			baseDesc.fillMode = EFillMode::Solid;
			baseDesc.cullMode = ECullMode::None;
			baseDesc.vertexShader = debugVSHandle->GetRHIShader();
			baseDesc.pixelShader = debugPSHandle->GetRHIShader();
			baseDesc.inputLayouts.push_back(Engine::DebugVertex::Layout);

			baseDesc.colorAttachmentCount = pass->GetRenderTargetCount();
			for (uint32 i = 0; i < baseDesc.colorAttachmentCount; ++i)
			{
				baseDesc.colorAttachmentFormats[i] = Engine::RenderTargetManager::Get()
					.GetRenderTarget(pass->GetRenderTargetName(i))->GetFormat();
			}

			wstring depthStencilName = pass->GetDepthStencilName();
			if (!depthStencilName.empty())
			{
				baseDesc.depthStencilAttachmentFormat = Engine::RenderTargetManager::Get()
					.GetRenderTarget(depthStencilName)->GetFormat();
			}
			else
			{
				baseDesc.depthStencilAttachmentFormat = Engine::ETextureFormat::UNKNOWN;
			}

			EResult res = EResult::Success;

			if (hasLines)
			{
				const uint32 frameCount = rhi->GetFrameResourceCount();
				const uint32 frameIndex = rhi->GetFrameResourceIndex();
				if (frameCount > MAX_SWAPCHAIN_BUFFERS || frameIndex >= frameCount)
				{
					m_Vertices.clear();
					return EResult::Fail;
				}

				auto& vertexBuffer = m_VertexBuffers[frameIndex];
				if (!vertexBuffer)
				{
					const uint32 bufferSize = 2 * m_MaxLines * static_cast<uint32>(sizeof(DebugVertex));
					vertexBuffer = rhi->CreateBuffer(nullptr, bufferSize, sizeof(DebugVertex), ERHIBufferType::Vertex);
					if (!vertexBuffer)
					{
						m_Vertices.clear();
						return EResult::Fail;
					}
				}

				RHIPipelineDesc lineDesc = baseDesc;
				lineDesc.blendState = Engine::BlendState{};
				lineDesc.topology = ETopology::LineList;
				lineDesc.depthStencilState.depthTestEnable = false;
				lineDesc.depthStencilState.depthWriteEnable = false;
				lineDesc.depthStencilState.stencilTestEnable = false;
				lineDesc.depthStencilState.depthCompareOp = ECompareOp::Always;

				RHIPipeline* linePipeline = PipelineManager::Get().GetOrCreatePipeline(lineDesc);
				if (!linePipeline || IsFailure(rhi->BindPipeline(linePipeline)))
				{
					m_Vertices.clear();
					return EResult::Fail;
				}

				const uint32 vertexCount = static_cast<uint32>(m_Vertices.size());
				const uint32 dataSize = vertexCount * static_cast<uint32>(sizeof(DebugVertex));
				vertexBuffer->SetData(m_Vertices.data(), dataSize);

				RHIBuffer* buffers[1] = { vertexBuffer };
				if (IsFailure(rhi->BindVertexBuffers(0, buffers, 1)))
				{
					m_Vertices.clear();
					return EResult::Fail;
				}

				res = rhi->Draw(vertexCount);
				m_Vertices.clear();
				if (IsFailure(res)) return res;
			}

			if (hasNavMesh)
			{
				const bool hasDepth = !depthStencilName.empty();
				if (m_NavMeshFillVB && m_NavMeshFillVertexCount > 0)
				{
					RHIPipelineDesc fillDesc = baseDesc;
					fillDesc.blendState = Engine::BlendState(EBlendMode::AlphaBlend);
					fillDesc.topology = ETopology::TriangleList;
					fillDesc.depthStencilState.depthTestEnable = hasDepth;
					fillDesc.depthStencilState.depthWriteEnable = false;
					fillDesc.depthStencilState.stencilTestEnable = false;
					fillDesc.depthStencilState.depthCompareOp = hasDepth ? ECompareOp::LessOrEqual : ECompareOp::Always;

					RHIPipeline* fillPipeline = PipelineManager::Get().GetOrCreatePipeline(fillDesc);
					if (fillPipeline && !IsFailure(rhi->BindPipeline(fillPipeline)))
					{
						RHIBuffer* buffers[1] = { m_NavMeshFillVB };
						if (!IsFailure(rhi->BindVertexBuffers(0, buffers, 1)))
						{
							res = rhi->Draw(m_NavMeshFillVertexCount);
						}
					}
				}

				if (m_NavMeshLineVB && m_NavMeshLineVertexCount > 0)
				{
					RHIPipelineDesc navLineDesc = baseDesc;
					navLineDesc.blendState = Engine::BlendState(EBlendMode::AlphaBlend);
					navLineDesc.topology = ETopology::LineList;
					navLineDesc.depthStencilState.depthTestEnable = hasDepth;
					navLineDesc.depthStencilState.depthWriteEnable = false;
					navLineDesc.depthStencilState.stencilTestEnable = false;
					navLineDesc.depthStencilState.depthCompareOp = hasDepth ? ECompareOp::LessOrEqual : ECompareOp::Always;

					RHIPipeline* navLinePipeline = PipelineManager::Get().GetOrCreatePipeline(navLineDesc);
					if (navLinePipeline && !IsFailure(rhi->BindPipeline(navLinePipeline)))
					{
						RHIBuffer* buffers[1] = { m_NavMeshLineVB };
						if (!IsFailure(rhi->BindVertexBuffers(0, buffers, 1)))
						{
							res = rhi->Draw(m_NavMeshLineVertexCount);
						}
					}
				}
			}

			return res;
		}, m_RenderPassID);
}

void DebugRenderer::RegisterColliderDebug(const CameraBuffer& cameraBuffer)
{
	Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return;
	auto& registry = scene->GetRegistry();
	TransformSystem::UpdateHierarchy(registry);
	const Frustum frustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
	const auto isVisibleInFrustum = [&](const vec3& localCenter, const vec3& localExtent, const mat4& worldMatrix)
		{
			const BoundingBox localBounds(localCenter - localExtent, localCenter + localExtent);
			BoundingBox worldBounds;
			if (!localBounds.TryTransformToAABB(worldMatrix, worldBounds))
				return true;

			return FrustumCuller::TestBoundingBox(frustum, worldBounds);
		};
	const auto drawCircleXY = [&](const vec3& localCenter, f32 radius, const vec4& color, const mat4& worldMatrix)
		{
			constexpr uint32 segments = 32;
			const f32 step = glm::two_pi<f32>() / static_cast<f32>(segments);
			for (uint32 i = 0; i < segments; ++i)
			{
				const f32 a0 = step * static_cast<f32>(i);
				const f32 a1 = step * static_cast<f32>(i + 1);
				const vec3 p0 = localCenter + vec3(std::cos(a0) * radius, std::sin(a0) * radius, 0.f);
				const vec3 p1 = localCenter + vec3(std::cos(a1) * radius, std::sin(a1) * radius, 0.f);
				DrawLine(vec3(worldMatrix * vec4(p0, 1.f)), vec3(worldMatrix * vec4(p1, 1.f)), color);
			}
		};
	for (auto [entity, collider, tr, flag] : registry.view<ColliderComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<ColliderComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;
		const auto& settings = collider.GetSettings();
		if (!settings.Enabled) continue;
		const vec4 color = settings.IsTrigger ? vec4(0.f, 1.f, 1.f, 1.f) : vec4(0.f, 1.f, 0.f, 1.f);
		const vec3 offset = collider.GetOffset();
		const mat4& worldMatrix = tr.worldMatrix;
		const f32 maxScale = glm::max(glm::max(glm::length(vec3(worldMatrix[0])), glm::length(vec3(worldMatrix[1]))),
			glm::length(vec3(worldMatrix[2])));
		std::visit([&](const auto& shape)
			{
				using ShapeType = std::decay_t<decltype(shape)>;
				if constexpr (std::is_same_v<ShapeType, BoxShape>)
				{
					const vec3 extent = shape.Size * 0.5f;
					if (isVisibleInFrustum(offset, extent, worldMatrix))
						DrawBox(offset, extent, color, worldMatrix);
				}
				else if constexpr (std::is_same_v<ShapeType, SphereShape>)
				{
					const vec3 extent(shape.Radius);
					if (isVisibleInFrustum(offset, extent, worldMatrix))
						DrawSphere(vec3(worldMatrix * vec4(offset, 1.f)), shape.Radius * maxScale, color);
				}
				else if constexpr (std::is_same_v<ShapeType, CapsuleShape>)
				{
					const f32 halfHeight = shape.Height * 0.5f;
					const vec3 extent(shape.Radius, halfHeight, shape.Radius);
					if (!isVisibleInFrustum(offset, extent, worldMatrix)) return;
					const f32 halfSegment = glm::max(0.f, halfHeight - shape.Radius);
					const vec3 topLocal = offset + vec3(0.f, halfSegment, 0.f);
					const vec3 bottomLocal = offset - vec3(0.f, halfSegment, 0.f);
					DrawSphere(vec3(worldMatrix * vec4(topLocal, 1.f)), shape.Radius * maxScale, color);
					DrawSphere(vec3(worldMatrix * vec4(bottomLocal, 1.f)), shape.Radius * maxScale, color);
					const vec3 sideOffsets[4] = {
						vec3(shape.Radius, 0.f, 0.f), vec3(-shape.Radius, 0.f, 0.f),
						vec3(0.f, 0.f, shape.Radius), vec3(0.f, 0.f, -shape.Radius)
					};
					for (const vec3& side : sideOffsets)
					{
						DrawLine(vec3(worldMatrix * vec4(topLocal + side, 1.f)),
							vec3(worldMatrix * vec4(bottomLocal + side, 1.f)), color);
					}
				}
				else if constexpr (std::is_same_v<ShapeType, MeshShape>)
				{
					if (const Mesh* mesh = shape.MeshHandle.Get())
					{
						const vec3 center = offset + mesh->GetCenter();
						const vec3 extent = mesh->GetExtents();
						if (isVisibleInFrustum(center, extent, worldMatrix))
							DrawBox(center, extent, color, worldMatrix);
					}
				}
			}, collider.GetShape());
	}
	// CharacterControllerComponent 캡슐 와이어프레임 디버그 렌더링
	for (auto [entity, kcc, tr, flag] : registry.view<CharacterControllerComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<CharacterControllerComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;
		const vec4 color = kcc.IsGrounded ? vec4(0.2f, 0.9f, 0.3f, 1.0f) : vec4(0.9f, 0.6f, 0.1f, 1.0f);
		const vec3 offset = kcc.Center;
		const mat4& worldMatrix = tr.worldMatrix;
		const f32 halfHeight = kcc.Height * 0.5f;
		const vec3 extent(kcc.Radius, halfHeight, kcc.Radius);
		if (!isVisibleInFrustum(offset, extent, worldMatrix)) continue;

		const f32 halfSegment = glm::max(0.0f, halfHeight - kcc.Radius);
		const vec3 topLocal = offset + vec3(0.0f, halfSegment, 0.0f);
		const vec3 bottomLocal = offset - vec3(0.0f, halfSegment, 0.0f);
		const f32 maxScale = glm::max(glm::max(glm::length(vec3(worldMatrix[0])), glm::length(vec3(worldMatrix[1]))),
			glm::length(vec3(worldMatrix[2])));

		DrawSphere(vec3(worldMatrix * vec4(topLocal, 1.0f)), kcc.Radius * maxScale, color);
		DrawSphere(vec3(worldMatrix * vec4(bottomLocal, 1.0f)), kcc.Radius * maxScale, color);

		const vec3 sideOffsets[4] = {
			vec3(kcc.Radius, 0.0f, 0.0f), vec3(-kcc.Radius, 0.0f, 0.0f),
			vec3(0.0f, 0.0f, kcc.Radius), vec3(0.0f, 0.0f, -kcc.Radius)
		};
		for (const vec3& side : sideOffsets)
		{
			DrawLine(vec3(worldMatrix * vec4(topLocal + side, 1.0f)),
				vec3(worldMatrix * vec4(bottomLocal + side, 1.0f)), color);
		}

		if (kcc.IsGrounded)
		{
			const vec3 footWorld = vec3(worldMatrix * vec4(offset - vec3(0.0f, halfHeight, 0.0f), 1.0f));
			DrawLine(footWorld, footWorld + kcc.GroundNormal * 0.5f, vec4(0.0f, 1.0f, 1.0f, 1.0f));
		}
	}
	// SpringArmComponent 디버그 렌더링 (피벗, 붐 라인, 프로브 구체)
	for (auto [entity, arm, tr, flag] : registry.view<SpringArmComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<SpringArmComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;

		// 1. 타깃 기준점 위치(피벗) 산출 (SpringArmSystem과 동일한 로직)
		vec3 pivot = vec3(0.0f);
		if (arm.TargetEntity != entt::null && registry.valid(arm.TargetEntity))
		{
			const auto* targetTr = registry.try_get<WorldTransformComponent>(arm.TargetEntity);
			pivot = (targetTr ? vec3(targetTr->worldMatrix[3]) : vec3(0.0f)) + arm.TargetOffset;
		}
		else if (const auto* hier = registry.try_get<HierarchyComponent>(entity); hier && hier->parent != entt::null && registry.valid(hier->parent))
		{
			const auto* parentTr = registry.try_get<WorldTransformComponent>(hier->parent);
			pivot = (parentTr ? vec3(parentTr->worldMatrix[3]) : vec3(0.0f)) + arm.TargetOffset;
		}
		else
		{
			const vec3 entityPos = vec3(tr.worldMatrix[3]);
			pivot = (arm.HasAnchor ? arm.AnchorPosition : entityPos) + arm.TargetOffset;
		}

		// 2. 붐 회전 및 끝단 위치 계산 (Pitch, Yaw 2축 회전 반영)
		const glm::quat rot = glm::quat(vec3(glm::radians(arm.Pitch), glm::radians(arm.Yaw), 0.0f));
		const vec3 boomDir = -(rot * vec3(0.0f, 0.0f, 1.0f));
		const vec3 socketOffsetWorld = rot * arm.SocketOffset;
		const vec3 targetEnd = pivot + boomDir * arm.TargetArmLength + socketOffsetWorld;
		const vec3 currentEnd = pivot + boomDir * arm.CurrentArmLength + socketOffsetWorld;

		// 3. 디버그 와이어프레임 드로우
		DrawSphere(pivot, 0.08f, vec4(1.0f, 1.0f, 0.2f, 0.8f));           // 피벗 지점 노란 점
		DrawLine(pivot, targetEnd, vec4(1.0f, 0.9f, 0.3f, 0.35f));          // 목표 길이 가이드 라인 (연한 노랑)
		DrawLine(pivot, currentEnd, vec4(0.2f, 0.8f, 1.0f, 1.0f));          // 현재 실제 카메라 라인 (시안색)
		if (arm.DoCollisionTest && arm.ProbeRadius > 0.01f)
		{
			DrawSphere(currentEnd, arm.ProbeRadius, vec4(0.2f, 0.8f, 1.0f, 0.6f)); // 프로브 충돌 구체
		}
	}
	for (auto [entity, collider2D, tr, flag] : registry.view<Collider2DComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<Collider2DComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;
		const auto& settings = collider2D.GetSettings();
		if (!settings.Enabled) continue;
		const vec4 color = settings.IsTrigger ? vec4(0.f, 1.f, 1.f, 1.f) : vec4(0.f, 1.f, 0.f, 1.f);
		const vec3 offset(collider2D.GetOffset(), 0.f);
		const mat4& worldMatrix = tr.worldMatrix;
		std::visit([&](const auto& shape)
			{
				using ShapeType = std::decay_t<decltype(shape)>;
				if constexpr (std::is_same_v<ShapeType, Box2DShape>)
				{
					const vec3 extent(shape.Size * 0.5f, 0.f);
					if (isVisibleInFrustum(offset, extent, worldMatrix))
						DrawBox(offset, extent, color, worldMatrix);
				}
				else if constexpr (std::is_same_v<ShapeType, Circle2DShape>)
				{
					const vec3 extent(shape.Radius, shape.Radius, 0.f);
					if (isVisibleInFrustum(offset, extent, worldMatrix))
						drawCircleXY(offset, shape.Radius, color, worldMatrix);
				}
				else if constexpr (std::is_same_v<ShapeType, Capsule2DShape>)
				{
					const f32 halfHeight = shape.Height * 0.5f;
					const vec3 extent(shape.Radius, halfHeight, 0.f);
					if (!isVisibleInFrustum(offset, extent, worldMatrix)) return;
					const f32 halfSegment = glm::max(0.f, halfHeight - shape.Radius);
					const vec3 topLocal = offset + vec3(0.f, halfSegment, 0.f);
					const vec3 bottomLocal = offset - vec3(0.f, halfSegment, 0.f);
					drawCircleXY(topLocal, shape.Radius, color, worldMatrix);
					drawCircleXY(bottomLocal, shape.Radius, color, worldMatrix);
					DrawLine(vec3(worldMatrix * vec4(topLocal + vec3(shape.Radius, 0.f, 0.f), 1.f)),
						vec3(worldMatrix * vec4(bottomLocal + vec3(shape.Radius, 0.f, 0.f), 1.f)), color);
					DrawLine(vec3(worldMatrix * vec4(topLocal - vec3(shape.Radius, 0.f, 0.f), 1.f)),
						vec3(worldMatrix * vec4(bottomLocal - vec3(shape.Radius, 0.f, 0.f), 1.f)), color);
				}
			}, collider2D.GetShape());
	}

	// 4. JointComponent 3D 연결선 및 앵커 핀 렌더링
	for (auto [entity, joint, tr, flag] : registry.view<JointComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<JointComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;
		const vec3 worldAnchorA = vec3(tr.worldMatrix * vec4(joint.LocalAnchor, 1.0f));
		DrawSphere(worldAnchorA, 0.05f, vec4(1.0f, 0.85f, 0.1f, 1.0f));

		if (joint.ConnectedEntity != entt::null && registry.valid(joint.ConnectedEntity))
		{
			if (const auto* targetTr = registry.try_get<WorldTransformComponent>(joint.ConnectedEntity))
			{
				const vec3 worldAnchorB = vec3(targetTr->worldMatrix * vec4(joint.ConnectedLocalAnchor, 1.0f));
				DrawSphere(worldAnchorB, 0.05f, vec4(1.0f, 0.85f, 0.1f, 1.0f));
				DrawLine(worldAnchorA, worldAnchorB, vec4(1.0f, 0.9f, 0.2f, 0.95f));
			}
		}
	}

	// 5. Joint2DComponent 2D 연결선 및 앵커 핀 렌더링
	for (auto [entity, joint2D, tr, flag] : registry.view<Joint2DComponent, WorldTransformComponent, FlagComponent>().each())
	{
		if (!IsComponentEnabled<Joint2DComponent>(registry, entity)) continue;
		if (!HasFlag(flag.flags, EEntityFlag::Active) || HasFlag(flag.flags, EEntityFlag::Dead)) continue;
		const vec3 worldAnchorA = vec3(tr.worldMatrix * vec4(joint2D.LocalAnchor, 0.0f, 1.0f));
		DrawSphere(worldAnchorA, 0.04f, vec4(1.0f, 0.65f, 0.1f, 1.0f));

		if (joint2D.ConnectedEntity != entt::null && registry.valid(joint2D.ConnectedEntity))
		{
			if (const auto* targetTr = registry.try_get<WorldTransformComponent>(joint2D.ConnectedEntity))
			{
				const vec3 worldAnchorB = vec3(targetTr->worldMatrix * vec4(joint2D.ConnectedLocalAnchor, 0.0f, 1.0f));
				DrawSphere(worldAnchorB, 0.04f, vec4(1.0f, 0.65f, 0.1f, 1.0f));
				DrawLine(worldAnchorA, worldAnchorB, vec4(1.0f, 0.7f, 0.2f, 0.95f));
			}
		}
	}
}

void DebugRenderer::RegisterGameplayDebug(const CameraBuffer& cameraBuffer)
{
	Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return;
	auto& registry = scene->GetRegistry();
	if (!m_DrawColliders)
		TransformSystem::UpdateHierarchy(registry);

	const Frustum frustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
	const auto isVisibleInFrustum = [&](const vec3& localCenter, const vec3& localExtent, const mat4& worldMatrix)
		{
			const BoundingBox localBounds(localCenter - localExtent, localCenter + localExtent);
			BoundingBox worldBounds;
			if (!localBounds.TryTransformToAABB(worldMatrix, worldBounds))
				return true;
			return FrustumCuller::TestBoundingBox(frustum, worldBounds);
		};

	vector<entt::entity> selectedHandles;
	if (SelectionManager::IsCreated())
	{
		const auto selectedEntities = SelectionManager::Get().GetSelectedEntities();
		selectedHandles.reserve(selectedEntities.size());
		for (const Entity selected : selectedEntities)
		{
			if (selected && selected.GetScene() == scene)
				selectedHandles.push_back(selected.GetEntityHandle());
		}
	}
	const auto isSelected = [&](entt::entity entity) -> bool
		{
			return std::find(selectedHandles.begin(), selectedHandles.end(), entity) != selectedHandles.end();
		};

#if BAM_WITH_NAVIGATION_MODULE
	const auto navMesh = Engine::NavigationSystem::GetSceneNavMesh(scene);
	for (auto [entity, link, transform] : registry.view<Engine::NavMeshLinkComponent, Engine::WorldTransformComponent>().each())
	{
		if (!Engine::IsComponentEnabled(registry, entity, link))
			continue;
		const auto* flag = registry.try_get<Engine::FlagComponent>(entity);
		if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, Engine::EEntityFlag::Dead)))
			continue;

		const vec3 start(transform.worldMatrix[3]);
		const vec3 end(transform.worldMatrix * vec4(link.landingOffset, 1.0f));
		const vec3 span = end - start;
		const float length = glm::length(span);
		if (!std::isfinite(length) ||
			!isVisibleInFrustum((start + end) * 0.5f, glm::abs(span) * 0.5f + vec3(0.25f), mat4(1.0f)))
			continue;

		const bool valid = navMesh && navMesh->CanAddMovementLink({ start, end, link.movement, link.duration, link.arcHeight });
		const vec4 color = valid ? vec4(0.2f, 0.9f, 1.0f, 1.0f) : vec4(1.0f, 0.3f, 0.15f, 1.0f);
		const vec3 lift(0.0f, 0.05f, 0.0f);
		DrawSphere(start + lift, isSelected(entity) ? 0.1f : 0.06f, color);
		if (length <= 1e-4f)
			continue;

		const vec3 forward = span / length;
		const vec3 axis = std::abs(forward.y) < 0.9f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
		const float arrowLength = std::min(0.35f, length * 0.35f);
		const vec3 side = glm::normalize(glm::cross(forward, axis)) * (arrowLength * 0.45f);
		const vec3 tip = end + lift;
		const vec3 base = tip - forward * arrowLength;
		DrawLine(start + lift, tip, color);
		DrawLine(tip, base + side, color);
		DrawLine(tip, base - side, color);
		if (link.bidirectional && link.movement == Engine::ENavMeshMovement::Jump)
		{
			const vec3 reverseTip = start + lift;
			const vec3 reverseBase = reverseTip + forward * arrowLength;
			DrawLine(reverseTip, reverseBase + side, color);
			DrawLine(reverseTip, reverseBase - side, color);
		}
	}
#endif

#if BAM_WITH_GAMEPLAY_PACK
	// 1. HitboxComponent 영역 디버그 시각화
	for (auto [entity, hitbox] : registry.view<HitboxComponent>().each())
	{
		if (const auto* flag = registry.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
				continue;
		}

		const bool selected = isSelected(entity);
		const bool isActive = hitbox.active && IsComponentEnabled<HitboxComponent>(registry, entity);
		if (!m_DrawColliders && !isActive && !selected)
			continue;

		const vec4 color = isActive
			? vec4(1.0f, 0.22f, 0.12f, 1.0f)
			: (selected ? vec4(0.75f, 0.35f, 0.20f, 0.55f) : vec4(0.50f, 0.24f, 0.16f, 0.30f));

		const auto* wt = registry.try_get<WorldTransformComponent>(entity);
		const auto* tr = registry.try_get<TransformComponent>(entity);
		const mat4 worldMatrix = wt ? wt->worldMatrix : (tr ? glm::translate(mat4(1.0f), tr->position) : mat4(1.0f));
		const vec3 worldPos = wt ? vec3(wt->worldMatrix[3]) : (tr ? tr->position : vec3(0.0f));
		const f32 maxScale = wt
			? glm::max(glm::max(glm::length(vec3(worldMatrix[0])), glm::length(vec3(worldMatrix[1]))),
				glm::length(vec3(worldMatrix[2])))
			: 1.0f;

		bool drewColliderShape = false;
		if (const auto* collider = registry.try_get<ColliderComponent>(entity))
		{
			const vec3 offset = collider->GetOffset();
			std::visit([&](const auto& shape)
				{
					using ShapeType = std::decay_t<decltype(shape)>;
					if constexpr (std::is_same_v<ShapeType, BoxShape>)
					{
						drewColliderShape = true;
						const vec3 extent = shape.Size * 0.5f;
						if (isVisibleInFrustum(offset, extent, worldMatrix))
							DrawBox(offset, extent, color, worldMatrix);
					}
					else if constexpr (std::is_same_v<ShapeType, SphereShape>)
					{
						drewColliderShape = true;
						const vec3 extent(shape.Radius);
						if (isVisibleInFrustum(offset, extent, worldMatrix))
							DrawSphere(vec3(worldMatrix * vec4(offset, 1.0f)), shape.Radius * maxScale, color);
					}
					else if constexpr (std::is_same_v<ShapeType, CapsuleShape>)
					{
						drewColliderShape = true;
						const f32 halfHeight = shape.Height * 0.5f;
						const vec3 extent(shape.Radius, halfHeight, shape.Radius);
						if (!isVisibleInFrustum(offset, extent, worldMatrix)) return;
						const f32 halfSegment = glm::max(0.0f, halfHeight - shape.Radius);
						const vec3 topLocal = offset + vec3(0.0f, halfSegment, 0.0f);
						const vec3 bottomLocal = offset - vec3(0.0f, halfSegment, 0.0f);
						DrawSphere(vec3(worldMatrix * vec4(topLocal, 1.0f)), shape.Radius * maxScale, color);
						DrawSphere(vec3(worldMatrix * vec4(bottomLocal, 1.0f)), shape.Radius * maxScale, color);
						const vec3 sideOffsets[4] = {
							vec3(shape.Radius, 0.0f, 0.0f), vec3(-shape.Radius, 0.0f, 0.0f),
							vec3(0.0f, 0.0f, shape.Radius), vec3(0.0f, 0.0f, -shape.Radius)
						};
						for (const vec3& side : sideOffsets)
						{
							DrawLine(vec3(worldMatrix * vec4(topLocal + side, 1.0f)),
								vec3(worldMatrix * vec4(bottomLocal + side, 1.0f)), color);
						}
					}
				}, collider->GetShape());
		}

		if (!drewColliderShape && std::isfinite(hitbox.fallbackRadius) && hitbox.fallbackRadius > 0.0f)
		{
			const BoundingBox worldBounds(worldPos - vec3(hitbox.fallbackRadius), worldPos + vec3(hitbox.fallbackRadius));
			if (FrustumCuller::TestBoundingBox(frustum, worldBounds))
				DrawSphere(worldPos, hitbox.fallbackRadius, color);
		}
	}

	// 2. InteractableComponent 상호작용 반경 디버그 시각화
	for (auto [entity, interactable] : registry.view<InteractableComponent>().each())
	{
		if (const auto* flag = registry.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
				continue;
		}

		const bool selected = isSelected(entity);
		if (!m_DrawColliders && !selected)
			continue;

		if (!std::isfinite(interactable.interactRange) || interactable.interactRange <= 0.0f)
			continue;

		const auto* wt = registry.try_get<WorldTransformComponent>(entity);
		const auto* tr = registry.try_get<TransformComponent>(entity);
		const vec3 worldPos = wt ? vec3(wt->worldMatrix[3]) : (tr ? tr->position : vec3(0.0f));

		const BoundingBox worldBounds(worldPos - vec3(interactable.interactRange), worldPos + vec3(interactable.interactRange));
		if (!FrustumCuller::TestBoundingBox(frustum, worldBounds))
			continue;

		const bool available = IsComponentEnabled<InteractableComponent>(registry, entity) && interactable.CanInteract();
		const vec4 sphereColor = available ? vec4(0.15f, 0.88f, 0.70f, 0.85f) : vec4(0.45f, 0.45f, 0.48f, 0.45f);
		const vec4 ringColor = available ? vec4(0.25f, 1.0f, 0.82f, 1.0f) : vec4(0.55f, 0.55f, 0.58f, 0.60f);

		DrawSphere(worldPos, interactable.interactRange, sphereColor);
		DrawCircleXZ(worldPos, interactable.interactRange * 1.01f, ringColor);
	}
#endif

#if BAM_WITH_NAVIGATION_MODULE
	// 3. NavAgentComponent 디버그 시각화 (반경 링, 목적지, 경로 웨이포인트)
	for (auto [entity, navAgent] : registry.view<NavAgentComponent>().each())
	{
		if (const auto* flag = registry.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
				continue;
		}

		if (!IsComponentEnabled<NavAgentComponent>(registry, entity))
			continue;

		const auto* wt = registry.try_get<WorldTransformComponent>(entity);
		const auto* tr = registry.try_get<TransformComponent>(entity);
		const vec3 worldPos = wt ? vec3(wt->worldMatrix[3]) : (tr ? tr->position : vec3(0.0f));

		const float maxRadius = std::max(navAgent.agentRadius, navAgent.stoppingDistance) + 2.0f;
		const BoundingBox agentBounds(worldPos - vec3(maxRadius), worldPos + vec3(maxRadius));
		if (!FrustumCuller::TestBoundingBox(frustum, agentBounds) && !isSelected(entity))
			continue;

		// agentRadius와 stoppingDistance를 XZ 수평 링으로 표시
		if (std::isfinite(navAgent.agentRadius) && navAgent.agentRadius > 0.0f)
		{
			DrawCircleXZ(worldPos, navAgent.agentRadius, vec4(0.2f, 0.75f, 1.0f, 0.85f));
		}
		if (std::isfinite(navAgent.stoppingDistance) && navAgent.stoppingDistance > 0.0f)
		{
			DrawCircleXZ(worldPos, navAgent.stoppingDistance, vec4(1.0f, 0.85f, 0.2f, 0.75f));
		}

		// path 웨이포인트가 존재하면 현재 위치 -> path[currentWaypointIndex] -> ... -> 최종 목적지 경로선 및 마커 시각화
		if (!navAgent.path.empty() && navAgent.currentWaypointIndex < navAgent.path.size())
		{
			const vec4 pathColor(0.2f, 0.95f, 0.35f, 1.0f);
			const vec4 waypointColor(1.0f, 0.9f, 0.2f, 0.95f);
			const vec4 destColor(1.0f, 0.3f, 0.2f, 1.0f);

			vec3 prevPos = worldPos;
			for (size_t i = navAgent.currentWaypointIndex; i < navAgent.path.size(); ++i)
			{
				const vec3 waypoint = navAgent.path[i];
				DrawLine(prevPos, waypoint, pathColor);
				DrawSphere(waypoint, 0.08f, waypointColor);
				prevPos = waypoint;
			}

			const vec3 finalDest = navAgent.path.back();
			DrawSphere(finalDest, 0.15f, destColor);
			DrawCircleXZ(finalDest, navAgent.stoppingDistance > 0.0f ? navAgent.stoppingDistance : 0.25f, destColor);
		}
		else if (navAgent.hasDestination)
		{
			const vec4 destColor(1.0f, 0.35f, 0.2f, 0.95f);
			DrawLine(worldPos, navAgent.targetPosition, vec4(0.9f, 0.9f, 0.3f, 0.65f));
			DrawSphere(navAgent.targetPosition, 0.15f, destColor);
			DrawCircleXZ(navAgent.targetPosition, navAgent.stoppingDistance > 0.0f ? navAgent.stoppingDistance : 0.25f, destColor);
		}
	}

	// 4. AIPerceptionComponent 디버그 시각화 (시야각 FOV, 청각 반경, 타깃 연결선)
	for (auto [entity, aiPerception] : registry.view<AIPerceptionComponent>().each())
	{
		if (const auto* flag = registry.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
				continue;
		}

		if (!IsComponentEnabled<AIPerceptionComponent>(registry, entity))
			continue;

		const auto* wt = registry.try_get<WorldTransformComponent>(entity);
		const auto* tr = registry.try_get<TransformComponent>(entity);
		const vec3 worldPos = wt ? vec3(wt->worldMatrix[3]) : (tr ? tr->position : vec3(0.0f));

		const bool hasTarget = (aiPerception.detectedTarget != entt::null && registry.valid(aiPerception.detectedTarget));
		const float maxRange = std::max(aiPerception.sightRange, aiPerception.hearingRange) + 2.0f;
		const BoundingBox perceptionBounds(worldPos - vec3(maxRange), worldPos + vec3(maxRange));
		if (!FrustumCuller::TestBoundingBox(frustum, perceptionBounds) && !isSelected(entity))
		{
			if (!hasTarget)
				continue;
		}

		// 엔티티 전방 벡터 (WorldTransformComponent 또는 TransformComponent::rotation * vec3(0,0,1))
		vec3 forward(0.0f, 0.0f, 1.0f);
		if (wt && glm::dot(vec3(wt->worldMatrix[2]), vec3(wt->worldMatrix[2])) > 1e-6f)
		{
			forward = glm::normalize(vec3(wt->worldMatrix[2]));
		}
		else if (tr)
		{
			forward = glm::normalize(tr->rotation * vec3(0.0f, 0.0f, 1.0f));
		}
		vec3 forwardXZ(forward.x, 0.0f, forward.z);
		if (glm::dot(forwardXZ, forwardXZ) > 1e-6f)
			forwardXZ = glm::normalize(forwardXZ);
		else
			forwardXZ = vec3(0.0f, 0.0f, 1.0f);

		// 시야각 (FOV) 좌·우 경계선과 호(Arc) 시각화 (타깃 감지 시 적색/주황색, 미감지 시 황색/하늘색)
		const vec4 fovColor = hasTarget ? vec4(1.0f, 0.3f, 0.15f, 0.95f) : vec4(0.2f, 0.85f, 1.0f, 0.85f);
		if (std::isfinite(aiPerception.sightRange) && aiPerception.sightRange > 0.0f &&
			std::isfinite(aiPerception.sightHalfAngleDegrees) && aiPerception.sightHalfAngleDegrees > 0.0f)
		{
			const float halfRad = glm::radians(glm::clamp(aiPerception.sightHalfAngleDegrees, 0.0f, 180.0f));
			const float baseAngle = std::atan2(forwardXZ.x, forwardXZ.z);
			const float leftAngle = baseAngle - halfRad;
			const float rightAngle = baseAngle + halfRad;

			const vec3 leftDir(std::sin(leftAngle), 0.0f, std::cos(leftAngle));
			const vec3 rightDir(std::sin(rightAngle), 0.0f, std::cos(rightAngle));

			const vec3 leftEnd = worldPos + leftDir * aiPerception.sightRange;
			const vec3 rightEnd = worldPos + rightDir * aiPerception.sightRange;

			DrawLine(worldPos, leftEnd, fovColor);
			DrawLine(worldPos, rightEnd, fovColor);
			DrawArcXZ(worldPos, aiPerception.sightRange, leftAngle, rightAngle, fovColor, 24);
		}

		// hearingRange > 0.0f이면 점선 원으로 청각 반경 표시
		if (std::isfinite(aiPerception.hearingRange) && aiPerception.hearingRange > 0.0f)
		{
			const vec4 hearingColor = hasTarget ? vec4(1.0f, 0.55f, 0.2f, 0.65f) : vec4(0.65f, 0.45f, 0.95f, 0.65f);
			constexpr uint32 hearingSegments = 32;
			const float hearingStep = glm::two_pi<float>() / static_cast<float>(hearingSegments);
			for (uint32 i = 0; i < hearingSegments; i += 2)
			{
				const float a0 = hearingStep * static_cast<float>(i);
				const float a1 = hearingStep * static_cast<float>(i + 1);
				const vec3 p0 = worldPos + vec3(std::cos(a0) * aiPerception.hearingRange, 0.0f, std::sin(a0) * aiPerception.hearingRange);
				const vec3 p1 = worldPos + vec3(std::cos(a1) * aiPerception.hearingRange, 0.0f, std::sin(a1) * aiPerception.hearingRange);
				DrawLine(p0, p1, hearingColor);
			}
		}

		// detectedTarget != entt::null이고 유효하면 에이전트 위치에서 타깃 위치까지 감지 연결선 표시
		if (hasTarget)
		{
			const auto* targetWt = registry.try_get<WorldTransformComponent>(aiPerception.detectedTarget);
			const auto* targetTr = registry.try_get<TransformComponent>(aiPerception.detectedTarget);
			const vec3 targetPos = targetWt ? vec3(targetWt->worldMatrix[3]) : (targetTr ? targetTr->position : aiPerception.lastKnownTargetPos);

			const vec4 targetLineColor = aiPerception.hasLineOfSight ? vec4(1.0f, 0.2f, 0.15f, 1.0f) : vec4(1.0f, 0.6f, 0.2f, 0.85f);
			DrawLine(worldPos + vec3(0.0f, 0.3f, 0.0f), targetPos + vec3(0.0f, 0.3f, 0.0f), targetLineColor);
			DrawSphere(targetPos + vec3(0.0f, 0.3f, 0.0f), 0.12f, targetLineColor);
		}
	}
#endif
}

void DebugRenderer::RegisterNavGridDebug(const CameraBuffer& cameraBuffer)
{
#if BAM_WITH_NAVIGATION_MODULE
	Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return;

	std::shared_ptr<Engine::NavGrid> navGrid = Engine::NavigationSystem::GetSceneNavGrid(scene);
	if (!navGrid)
	{
		if (const auto* ctxGrid = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavGrid>>())
		{
			navGrid = *ctxGrid;
		}
	}
	if (!navGrid) return;

	const int32 width = navGrid->GetWidth();
	const int32 height = navGrid->GetHeight();
	const f32 cellSize = navGrid->GetCellSize();
	const vec3 origin = navGrid->GetOrigin();
	const bool is2DXY = navGrid->Is2DXY();
	if (width <= 0 || height <= 0 || cellSize <= 0.0f) return;

	const Frustum frustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
	const mat4 invView = glm::inverse(cameraBuffer.viewMatrix);
	const vec3 camPos = vec3(invView[3]);

	// 카메라 주변 반경 150m 내 셀 순회 (거리별 스트라이드로 원거리 버퍼 절약)
	constexpr f32 c_OverlayRadius = 150.0f;
	constexpr f32 c_NearDistSq = 40.0f * 40.0f;
	constexpr f32 c_MidDistSq = 90.0f * 90.0f;
	int32 camCellX = 0, camCellZ = 0;
	static_cast<void>(navGrid->WorldToCell(camPos, camCellX, camCellZ));
	const int32 radiusCells = static_cast<int32>(c_OverlayRadius / cellSize) + 1;

	const int32 startX = std::max(0, camCellX - radiusCells);
	const int32 endX = std::min(width, camCellX + radiusCells + 1);
	const int32 startZ = std::max(0, camCellZ - radiusCells);
	const int32 endZ = std::min(height, camCellZ + radiusCells + 1);

	const vec4 walkableLineColor(0.1f, 0.85f, 0.45f, 0.35f);
	const vec4 obstacleColor(1.0f, 0.25f, 0.15f, 0.9f);

	for (int32 z = startZ; z < endZ; ++z)
	{
		for (int32 x = startX; x < endX; ++x)
		{
			// 라인 버퍼 상한 도달 시 조기 종료
			if (m_Vertices.size() + 16 >= 2 * static_cast<sizet>(m_MaxLines))
			{
				return;
			}

			const f32 cellWorldX = origin.x + static_cast<f32>(x) * cellSize;
			const f32 cellWorldSecond = (is2DXY ? origin.y : origin.z) + static_cast<f32>(z) * cellSize;
			const f32 dx = cellWorldX - camPos.x;
			const f32 dSecond = cellWorldSecond - (is2DXY ? camPos.y : camPos.z);
			const f32 distSq = dx * dx + dSecond * dSecond;

			int32 stride = 1;
			if (distSq > c_MidDistSq) stride = 4;
			else if (distSq > c_NearDistSq) stride = 2;

			if (stride > 1 && ((x % stride) != 0 || (z % stride) != 0))
			{
				continue;
			}

			const f32 stepSize = cellSize * static_cast<f32>(stride);
			vec3 p00, p10, p11, p01;
			BoundingBox cellBox;
			if (is2DXY)
			{
				const f32 planeZ = origin.z - 0.05f;
				p00 = vec3(cellWorldX, cellWorldSecond, planeZ);
				p10 = vec3(p00.x + stepSize, p00.y, planeZ);
				p11 = vec3(p00.x + stepSize, p00.y + stepSize, planeZ);
				p01 = vec3(p00.x, p00.y + stepSize, planeZ);
				cellBox = BoundingBox(vec3(p00.x, p00.y, planeZ - 0.25f), vec3(p11.x, p11.y, planeZ + 0.25f));
			}
			else
			{
				const f32 groundY = navGrid->GetCellHeight(x, z) + 0.05f;
				p00 = vec3(cellWorldX, groundY, cellWorldSecond);
				p10 = vec3(p00.x + stepSize, groundY, p00.z);
				p11 = vec3(p00.x + stepSize, groundY, p00.z + stepSize);
				p01 = vec3(p00.x, groundY, p00.z + stepSize);
				cellBox = BoundingBox(vec3(p00.x, groundY - 0.2f, p00.z), vec3(p11.x, groundY + 0.5f, p11.z));
			}
			if (!FrustumCuller::TestBoundingBox(frustum, cellBox))
			{
				continue;
			}

			const bool walkable = navGrid->IsWalkable(x, z);
			if (walkable)
			{
				// 보행 가능 셀: 반투명 녹색/청록색 격자 라인
				DrawLine(p00, p10, walkableLineColor);
				DrawLine(p00, p01, walkableLineColor);
				if (x + stride >= endX || !navGrid->IsWalkable(x + 1, z))
					DrawLine(p10, p11, walkableLineColor);
				if (z + stride >= endZ || !navGrid->IsWalkable(x, z + 1))
					DrawLine(p01, p11, walkableLineColor);
			}
			else
			{
				// 장애물 셀: 선명한 적색 바닥 사각형 (근거리에서는 대각선 X자 추가 표시)
				DrawLine(p00, p10, obstacleColor);
				DrawLine(p10, p11, obstacleColor);
				DrawLine(p11, p01, obstacleColor);
				DrawLine(p01, p00, obstacleColor);
				if (stride == 1)
				{
					DrawLine(p00, p11, obstacleColor);
					DrawLine(p10, p01, obstacleColor);
				}
			}
		}
	}
#else
	(void)cameraBuffer;
#endif
}

void DebugRenderer::ReleaseNavMeshBuffers()
{
	Safe_Release(m_NavMeshFillVB);
	Safe_Release(m_NavMeshLineVB);
	m_NavMeshFillVertexCount = 0;
	m_NavMeshLineVertexCount = 0;
	m_CachedNavMeshPtr = nullptr;
	m_CachedNavMeshPolyCount = 0;
	m_CachedNavMeshVertCount = 0;
}

void DebugRenderer::UpdateNavMeshBuffers()
{
#if BAM_WITH_NAVIGATION_MODULE
	Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		ReleaseNavMeshBuffers();
		return;
	}

	std::shared_ptr<Engine::NavMesh> navMesh = Engine::NavigationSystem::GetSceneNavMesh(scene);
	if (!navMesh)
	{
		if (const auto* ctxNavMesh = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavMesh>>())
		{
			navMesh = *ctxNavMesh;
		}
	}
	if (!navMesh || !navMesh->IsValid())
	{
		ReleaseNavMeshBuffers();
		return;
	}

	const auto& data = navMesh->GetData();
	const auto& vertices = data.vertices;
	const auto& polygons = data.polygons;

	if (m_CachedNavMeshPtr == navMesh.get() &&
		m_CachedNavMeshPolyCount == polygons.size() &&
		m_CachedNavMeshVertCount == vertices.size())
	{
		return;
	}

	ReleaseNavMeshBuffers();

	Engine::RHI* rhi = Engine::Renderer::Get().GetRHI();
	if (!rhi) return;

	m_CachedNavMeshPtr = navMesh.get();
	m_CachedNavMeshPolyCount = polygons.size();
	m_CachedNavMeshVertCount = vertices.size();

	constexpr f32 c_FillOffsetY = 0.03f;
	constexpr f32 c_LineOffsetY = 0.04f;
	const vec4 polyFillColor(0.15f, 0.75f, 0.95f, 0.28f);
	const vec4 polyEdgeColor(0.15f, 0.95f, 0.75f, 0.85f);
	const vec4 multiLayerLinkColor(1.0f, 0.5f, 0.1f, 0.95f);

	vector<Engine::DebugVertex> fillVerts;
	vector<Engine::DebugVertex> lineVerts;
	fillVerts.reserve(polygons.size() * 6);
	lineVerts.reserve(polygons.size() * 6);

	for (size_t polyIdx = 0; polyIdx < polygons.size(); ++polyIdx)
	{
		const auto& poly = polygons[polyIdx];
		if (poly.vertexIndices.size() < 3) continue;

		const uint32 idx0 = poly.vertexIndices[0];
		if (idx0 < vertices.size())
		{
			const vec3 v0 = vertices[idx0] + vec3(0.0f, c_FillOffsetY, 0.0f);
			for (size_t i = 1; i + 1 < poly.vertexIndices.size(); ++i)
			{
				const uint32 idx1 = poly.vertexIndices[i];
				const uint32 idx2 = poly.vertexIndices[i + 1];
				if (idx1 >= vertices.size() || idx2 >= vertices.size()) continue;
				fillVerts.push_back({ v0, polyFillColor });
				fillVerts.push_back({ vertices[idx1] + vec3(0.0f, c_FillOffsetY, 0.0f), polyFillColor });
				fillVerts.push_back({ vertices[idx2] + vec3(0.0f, c_FillOffsetY, 0.0f), polyFillColor });
			}
		}

		for (size_t i = 0; i < poly.vertexIndices.size(); ++i)
		{
			if (i < poly.neighbors.size())
			{
				const int32 neighborIdx = poly.neighbors[i];
				if (neighborIdx >= 0 && static_cast<size_t>(neighborIdx) < polyIdx) continue;
			}

			const uint32 idxA = poly.vertexIndices[i];
			const uint32 idxB = poly.vertexIndices[(i + 1) % poly.vertexIndices.size()];
			if (idxA >= vertices.size() || idxB >= vertices.size()) continue;

			const vec3 a = vertices[idxA] + vec3(0.0f, c_LineOffsetY, 0.0f);
			const vec3 b = vertices[idxB] + vec3(0.0f, c_LineOffsetY, 0.0f);
			lineVerts.push_back({ a, polyEdgeColor });
			lineVerts.push_back({ b, polyEdgeColor });
		}

		for (const auto& link : poly.extraLinks)
		{
			if (link.targetPoly < 0 || link.targetPoly <= static_cast<int32>(polyIdx)) continue;
			if (static_cast<size_t>(link.targetPoly) >= polygons.size()) continue;

			const auto& neighbor = polygons[static_cast<size_t>(link.targetPoly)];
			const vec3 pA = poly.center + vec3(0.0f, c_LineOffsetY + 0.03f, 0.0f);
			const vec3 pB = neighbor.center + vec3(0.0f, c_LineOffsetY + 0.03f, 0.0f);
			lineVerts.push_back({ pA, multiLayerLinkColor });
			lineVerts.push_back({ pB, multiLayerLinkColor });
		}
	}

	if (!fillVerts.empty())
	{
		const uint32 fillSize = static_cast<uint32>(fillVerts.size() * sizeof(Engine::DebugVertex));
		m_NavMeshFillVB = rhi->CreateBuffer(fillVerts.data(), fillSize, sizeof(Engine::DebugVertex), ERHIBufferType::Vertex);
		if (m_NavMeshFillVB)
			m_NavMeshFillVertexCount = static_cast<uint32>(fillVerts.size());
	}

	if (!lineVerts.empty())
	{
		const uint32 lineSize = static_cast<uint32>(lineVerts.size() * sizeof(Engine::DebugVertex));
		m_NavMeshLineVB = rhi->CreateBuffer(lineVerts.data(), lineSize, sizeof(Engine::DebugVertex), ERHIBufferType::Vertex);
		if (m_NavMeshLineVB)
			m_NavMeshLineVertexCount = static_cast<uint32>(lineVerts.size());
	}
#else
	ReleaseNavMeshBuffers();
#endif
}

#pragma region Draw Functions
void DebugRenderer::DrawLine(const vec3& start, const vec3& end, const vec4& color)
{
	if (m_Vertices.size() + 2 > 2 * static_cast<sizet>(m_MaxLines)) return;
	m_Vertices.push_back({ start, color });
	m_Vertices.push_back({ end, color });
}

void DebugRenderer::DrawRect(const Rect& rect, const vec4& color)
{
	DrawLine(vec3(rect.left, rect.top, 0.f), vec3(rect.Right(), rect.top, 0.f), color);
	DrawLine(vec3(rect.Right(), rect.top, 0.f), vec3(rect.Right(), rect.Bottom(), 0.f), color);
	DrawLine(vec3(rect.Right(), rect.Bottom(), 0.f), vec3(rect.left, rect.Bottom(), 0.f), color);
	DrawLine(vec3(rect.left, rect.Bottom(), 0.f), vec3(rect.left, rect.top, 0.f), color);
}

void DebugRenderer::DrawBox(const vec3& center, const vec3& extent, const vec4& color, const mat4& transform)
{
	vec3 localCorners[8] = {
		vec3(center.x - extent.x, center.y - extent.y, center.z - extent.z),
		vec3(center.x + extent.x, center.y - extent.y, center.z - extent.z),
		vec3(center.x + extent.x, center.y + extent.y, center.z - extent.z),
		vec3(center.x - extent.x, center.y + extent.y, center.z - extent.z),
		vec3(center.x - extent.x, center.y - extent.y, center.z + extent.z),
		vec3(center.x + extent.x, center.y - extent.y, center.z + extent.z),
		vec3(center.x + extent.x, center.y + extent.y, center.z + extent.z),
		vec3(center.x - extent.x, center.y + extent.y, center.z + extent.z)
	};

	vec3 worldCorners[8];
	for (int i = 0; i < 8; ++i)
		worldCorners[i] = vec3(transform * vec4(localCorners[i], 1.0f));

	// Bottom
	DrawLine(worldCorners[0], worldCorners[1], color); DrawLine(worldCorners[1], worldCorners[2], color);
	DrawLine(worldCorners[2], worldCorners[3], color); DrawLine(worldCorners[3], worldCorners[0], color);
	// Top
	DrawLine(worldCorners[4], worldCorners[5], color); DrawLine(worldCorners[5], worldCorners[6], color);
	DrawLine(worldCorners[6], worldCorners[7], color); DrawLine(worldCorners[7], worldCorners[4], color);
	// Pillars
	DrawLine(worldCorners[0], worldCorners[4], color); DrawLine(worldCorners[1], worldCorners[5], color);
	DrawLine(worldCorners[2], worldCorners[6], color); DrawLine(worldCorners[3], worldCorners[7], color);
}

void DebugRenderer::DrawSphere(const vec3& center, float radius, const vec4& color)
{
	// 원형 근사 (3개 축 기준 원)
	const uint32 segments = 32;
	const float step = glm::two_pi<float>() / (float)segments;

	// XY 평면 (Z축 기준)
	for (uint32 i = 0; i < segments; ++i)
	{
		float a0 = step * i;
		float a1 = step * (i + 1);
		DrawLine(
			center + vec3(cos(a0) * radius, sin(a0) * radius, 0.f),
			center + vec3(cos(a1) * radius, sin(a1) * radius, 0.f), color);
	}
	// XZ 평면 (Y축 기준)
	for (uint32 i = 0; i < segments; ++i)
	{
		float a0 = step * i;
		float a1 = step * (i + 1);
		DrawLine(
			center + vec3(cos(a0) * radius, 0.f, sin(a0) * radius),
			center + vec3(cos(a1) * radius, 0.f, sin(a1) * radius), color);
	}
	// YZ 평면 (X축 기준)
	for (uint32 i = 0; i < segments; ++i)
	{
		float a0 = step * i;
		float a1 = step * (i + 1);
		DrawLine(
			center + vec3(0.f, cos(a0) * radius, sin(a0) * radius),
			center + vec3(0.f, cos(a1) * radius, sin(a1) * radius), color);
	}
}

void DebugRenderer::DrawCircleXZ(const vec3& center, float radius, const vec4& color)
{
	constexpr uint32 segments = 32;
	const float step = glm::two_pi<float>() / static_cast<float>(segments);
	for (uint32 i = 0; i < segments; ++i)
	{
		const float a0 = step * static_cast<float>(i);
		const float a1 = step * static_cast<float>(i + 1);
		DrawLine(
			center + vec3(std::cos(a0) * radius, 0.0f, std::sin(a0) * radius),
			center + vec3(std::cos(a1) * radius, 0.0f, std::sin(a1) * radius), color);
	}
}

void DebugRenderer::DrawArcXZ(const vec3& center, float radius, float startAngleRad, float endAngleRad, const vec4& color, uint32 segments)
{
	if (segments == 0 || radius <= 0.0f) return;
	const float step = (endAngleRad - startAngleRad) / static_cast<float>(segments);
	for (uint32 i = 0; i < segments; ++i)
	{
		const float a0 = startAngleRad + step * static_cast<float>(i);
		const float a1 = startAngleRad + step * static_cast<float>(i + 1);
		DrawLine(
			center + vec3(std::sin(a0) * radius, 0.0f, std::cos(a0) * radius),
			center + vec3(std::sin(a1) * radius, 0.0f, std::cos(a1) * radius), color);
	}
}
#pragma endregion
