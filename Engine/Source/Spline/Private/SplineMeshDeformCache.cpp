#include "SplineMeshDeformCache.h"
#include "ComponentEnable.h"
#include "SplineComponent.h"
#include "SplineMeshComponent.h"
#include "SplineMeshDeformer.h"
#include "WorldComponents.h"
#include "StaticMeshRendererComponent.h"
#include "Mesh.h"
#include "MaterialInterface.h"
#include "MotionHistory.h"
#include "Renderer.h"
#include "RenderDomainHooks.h"
#include <algorithm>
#include <entt/entity/registry.hpp>

namespace
{
	using namespace Engine;

	constexpr size_t MaxSplineDeformedIndexCount = SplineMeshDeformer::MaxVertexCount * 6;

	struct SplineDeformInput
	{
		const SplineComponent* Spline = nullptr;
		const SplineMeshComponent* Settings = nullptr;
		const Mesh* Source = nullptr;
		Handle SourceHandle;
		mat4 ShapeMatrix{ 1.0f };
		mat4 TranslationMatrix{ 1.0f };
	};

	struct CachedSplineDeformation
	{
		Handle SourceHandle;
		uint64 GeometryVersion = 0;
		std::vector<SplinePoint> Points;
		bool Closed = false;
		mat4 ShapeMatrix{ 1.0f };
		vec3 InitialUp{ 0.0f };
		f64 StartDistance = 0.0;
		f64 UVRepeatDistance = 0.0;
		std::shared_ptr<Mesh> Geometry;
		ESplineMeshBuildStatus FailureStatus = ESplineMeshBuildStatus::DeformationFailed;

		bool Matches(const SplineDeformInput& input) const
		{
			return SourceHandle == input.SourceHandle && GeometryVersion == input.Source->GetGeometryVersion() &&
				Points == input.Spline->Points && Closed == input.Spline->Closed && ShapeMatrix == input.ShapeMatrix &&
				InitialUp == input.Settings->InitialUp && StartDistance == input.Settings->StartDistance &&
				UVRepeatDistance == input.Settings->UVRepeatDistance;
		}
	};

	struct SplineDeformSceneCache
	{
		std::unordered_map<entt::entity, CachedSplineDeformation> Entries;
	};

	bool TryReadSplineDeformInput(const entt::registry& world, entt::entity entity, const mat4& worldMatrix,
		SplineDeformInput& input)
	{
		if (!world.valid(entity) || worldMatrix[3].w != 1.0f)
			return false;

		const auto* settings = TryGetEnabledComponent<SplineMeshComponent>(world, entity);
		const auto* spline = TryGetEnabledComponent<SplineComponent>(world, entity);
		const auto* renderer = TryGetEnabledComponent<StaticMeshRendererComponent>(world, entity);

		if (!settings || !settings->DeformToPath || !spline || !spline->IsValid() || !renderer)
			return false;

		if (!std::isfinite(settings->StartDistance) || settings->StartDistance < 0.0 ||
			!std::isfinite(settings->InitialUp.x) || !std::isfinite(settings->InitialUp.y) ||
			!std::isfinite(settings->InitialUp.z))
			return false;

		if (!std::isfinite(settings->UVRepeatDistance) || settings->UVRepeatDistance < 0.0)
			return false;

		const Mesh* source = renderer->meshHandle.Get();
		if (!source)
			return false;

		input.Spline = spline;
		input.Settings = settings;
		input.Source = source;
		input.SourceHandle = renderer->meshHandle.GetRawHandle();
		input.ShapeMatrix = worldMatrix;
		input.ShapeMatrix[3] = vec4(0.0f, 0.0f, 0.0f, 1.0f);
		input.TranslationMatrix[3] = worldMatrix[3];
		return true;
	}

	bool TryCopySplineDeformIndices(const Mesh& source, std::vector<uint32>& indices)
	{
		const uint32 count = source.GetIndexCount();
		const uint32 stride = source.GetIndexStride();
		const auto& raw = source.GetRawIndexData();
		const uint32 vertexCount = source.GetVertexCount();

		if (count == 0)
			return raw.empty() && vertexCount % 3 == 0;

		if (count % 3 != 0 || count > MaxSplineDeformedIndexCount ||
			(stride != sizeof(uint16) && stride != sizeof(uint32)) ||
			raw.size() != static_cast<size_t>(count) * stride)
			return false;

		indices.resize(count);
		for (size_t i = 0; i < count; ++i)
		{
			const auto* bytes = raw.data() + i * stride;
			uint32 index = 0;
			if (stride == sizeof(uint16))
			{
				uint16 shortIndex = 0;
				std::memcpy(&shortIndex, bytes, sizeof(shortIndex));
				index = shortIndex;
			}
			else
			{
				std::memcpy(&index, bytes, sizeof(index));
			}

			if (index >= vertexCount)
				return false;

			indices[i] = index;
		}

		return true;
	}

	std::shared_ptr<Mesh> CreateSplineDeformedMesh(const SplineDeformInput& input, ESplineMeshBuildStatus& outFailure)
	{
		static_assert(std::is_trivially_copyable_v<VertexPosition>);
		static_assert(std::is_trivially_copyable_v<VertexMaterial>);

		const Mesh& source = *input.Source;
		const uint32 count = source.GetVertexCount();
		if (count > SplineMeshDeformer::MaxVertexCount || source.GetIndexCount() > MaxSplineDeformedIndexCount)
		{
			outFailure = ESplineMeshBuildStatus::SourceLimitExceeded;
			return {};
		}
		const auto& rawPositions = source.GetRawStreamData(EMeshStream::Position);
		const auto& rawMaterials = source.GetRawStreamData(EMeshStream::Material);

		if (source.IsDynamic() || source.GetTopology() != ETopology::TriangleList ||
			source.GetStreamCount(EMeshStream::SkinData) != 0 ||
			count < 3 || count > SplineMeshDeformer::MaxVertexCount ||
			source.GetStreamCount(EMeshStream::Material) != count ||
			source.GetStreamStride(EMeshStream::Position) != sizeof(VertexPosition) ||
			source.GetStreamStride(EMeshStream::Material) != sizeof(VertexMaterial) ||
			rawPositions.size() != static_cast<size_t>(count) * sizeof(VertexPosition) ||
			rawMaterials.size() != static_cast<size_t>(count) * sizeof(VertexMaterial))
			return {};

		std::vector<uint32> indices;
		if (!TryCopySplineDeformIndices(source, indices))
			return {};

		std::array<vec3, SplineComponent::MaxControlPoints> points{};
		std::array<f32, SplineComponent::MaxControlPoints> rolls{};
		const size_t pointCount = input.Spline->Points.size();

		for (size_t i = 0; i < pointCount; ++i)
		{
			points[i] = input.Spline->Points[i].Position;
			rolls[i] = input.Spline->Points[i].RollDegrees;
		}

		SplineFrameTable frames;
		if (!frames.Build(std::span<const vec3>(points.data(), pointCount), input.Spline->Closed,
			input.ShapeMatrix, input.Settings->InitialUp, std::span<const f32>(rolls.data(), pointCount)))
			return {};

		if (frames.GetLength() == 0.0)
		{
			outFailure = ESplineMeshBuildStatus::InvalidPath;
			return {};
		}

		if (input.Settings->StartDistance >= frames.GetLength())
		{
			outFailure = ESplineMeshBuildStatus::StartDistanceAtOrPastEnd;
			return {};
		}

		std::vector<VertexPosition> positions(count);
		std::vector<VertexMaterial> materials(count);
		std::memcpy(positions.data(), rawPositions.data(), rawPositions.size());
		std::memcpy(materials.data(), rawMaterials.data(), rawMaterials.size());

		SplineDeformedMeshData deformed;
		using DeformFailure = SplineMeshDeformer::Failure;
		DeformFailure failure{};

		if (!SplineMeshDeformer::Build(frames, positions, materials, input.Settings->StartDistance,
			frames.GetLength(), deformed, input.Settings->UVRepeatDistance, failure))
		{
			if (failure == DeformFailure::ZeroSourceZLength)
				outFailure = ESplineMeshBuildStatus::ZeroSourceZLength;
			else if (failure == DeformFailure::FoldedSection)
				outFailure = ESplineMeshBuildStatus::FoldedSection;

			return {};
		}

		MeshCreateDesc desc{};
		desc.Streams[static_cast<uint32>(EMeshStream::Position)] =
		{ deformed.Positions.data(), count, static_cast<uint32>(sizeof(VertexPosition)) };
		desc.Streams[static_cast<uint32>(EMeshStream::Material)] =
		{ deformed.Materials.data(), count, static_cast<uint32>(sizeof(VertexMaterial)) };

		if (!indices.empty())
		{
			desc.IndexData = indices.data();
			desc.IndexCount = static_cast<uint32>(indices.size());
			desc.IndexStride = sizeof(uint32);
		}

		desc.BoundingBoxMin = deformed.Bounds.min;
		desc.BoundingBoxMax = deformed.Bounds.max;
		desc.Flags = EMeshFlag::KeepRawData | EMeshFlag::HasPosition | EMeshFlag::HasNormal |
			EMeshFlag::HasTexCoord | EMeshFlag::HasTangent | EMeshFlag::HasBinormal | EMeshFlag::HasColor;

		Mesh* mesh = Mesh::Create(&desc);
		if (!mesh)
			return {};

		return std::shared_ptr<Mesh>(mesh, [](Mesh* value)
			{
				value->Free();
				delete value;
			});
	}

	SplineDeformedMeshInstance MakeSplineDeformedInstance(const CachedSplineDeformation& entry,
		const mat4& translation)
	{
		if (!entry.Geometry)
			return { .BuildStatus = entry.FailureStatus };

		const BoundingBox bounds(entry.Geometry->GetMin(), entry.Geometry->GetMax());
		BoundingBox worldBounds;
		if (!bounds.TryTransformToAABB(translation, worldBounds))
			return {};

		return { entry.Geometry, translation, worldBounds, ESplineMeshBuildStatus::Ready };
	}
}

namespace Engine
{
	SplineDeformedMeshInstance SplineMeshDeformCache::GetOrBuild(entt::registry& world, entt::entity entity,
		const mat4& worldMatrix)
	{
		SplineDeformInput input;
		if (!TryReadSplineDeformInput(world, entity, worldMatrix, input))
			return {};

		auto& entries = world.ctx().emplace<SplineDeformSceneCache>().Entries;
		const auto found = entries.find(entity);
		if (found != entries.end() && found->second.Matches(input))
			return MakeSplineDeformedInstance(found->second, input.TranslationMatrix);

		if (!Renderer::IsCreated() || !Renderer::Get().GetRHI())
			return {};

		CachedSplineDeformation candidate;
		candidate.SourceHandle = input.SourceHandle;
		candidate.GeometryVersion = input.Source->GetGeometryVersion();
		candidate.Points = input.Spline->Points;
		candidate.Closed = input.Spline->Closed;
		candidate.ShapeMatrix = input.ShapeMatrix;
		candidate.InitialUp = input.Settings->InitialUp;
		candidate.StartDistance = input.Settings->StartDistance;
		candidate.UVRepeatDistance = input.Settings->UVRepeatDistance;
		candidate.Geometry = CreateSplineDeformedMesh(input, candidate.FailureStatus);

		const auto inserted = entries.insert_or_assign(entity, std::move(candidate));
		return MakeSplineDeformedInstance(inserted.first->second, input.TranslationMatrix);
	}

	SplineDeformedMeshInstance SplineMeshDeformCache::Find(const entt::registry& world, entt::entity entity,
		const mat4& worldMatrix)
	{
		const auto* cache = world.ctx().find<SplineDeformSceneCache>();
		if (!cache)
			return {};

		const auto found = cache->Entries.find(entity);
		if (found == cache->Entries.end())
			return {};

		SplineDeformInput input;
		if (!TryReadSplineDeformInput(world, entity, worldMatrix, input) || !found->second.Matches(input))
			return {};

		return MakeSplineDeformedInstance(found->second, input.TranslationMatrix);
	}

	void SplineMeshDeformCache::Prune(entt::registry& world)
	{
		auto* cache = world.ctx().find<SplineDeformSceneCache>();
		if (!cache)
			return;

		std::erase_if(cache->Entries, [&world](const auto& item)
			{
				const entt::entity entity = item.first;
				if (!world.valid(entity) ||
					!world.all_of<SplineComponent, StaticMeshRendererComponent, WorldTransformComponent, FlagComponent>(entity) ||
					!IsComponentEnabled<SplineComponent, StaticMeshRendererComponent>(world, entity))
					return true;

				const auto* settings = TryGetEnabledComponent<SplineMeshComponent>(world, entity);
				const auto& renderer = world.get<StaticMeshRendererComponent>(entity);
				return !settings || !settings->DeformToPath || !renderer.meshHandle.IsValid();
			});
	}

	namespace
	{
		struct SplineMeshRenderCache
		{
			std::vector<SplinePoint> Points;
			bool Closed = false;
			mat4 WorldMatrix{ 1.0f };
			SplineMeshComponent Settings;

			bool Attempted = false;
			bool Ready = false;
			uint64 Revision = 0;

			std::vector<mat4> Matrices;
			std::vector<StaticDrawCommand> Commands;
		};

		struct SplineMeshSceneCache
		{
			std::unordered_map<entt::entity, SplineMeshRenderCache> Entries;
		};

		bool PrepareSplineMeshCommands(SplineMeshRenderCache& cache, const SplineComponent& spline,
			const SplineMeshComponent& settings, const mat4& worldMatrix,
			Mesh& mesh, MaterialInterface& material, uint32 pickingId)
		{
			cache.Commands.clear();

			if (!spline.IsValid() || mesh.IsDynamic() || mesh.IsSkinned())
				return false;

			const bool sameLayout = cache.Attempted &&
				cache.Points == spline.Points && cache.Closed == spline.Closed &&
				cache.Settings.Spacing == settings.Spacing &&
				cache.Settings.StartDistance == settings.StartDistance &&
				cache.Settings.InitialUp == settings.InitialUp &&
				cache.Settings.InstanceScale == settings.InstanceScale;
			const bool unchanged = sameLayout && cache.WorldMatrix == worldMatrix;

			if (!sameLayout)
				++cache.Revision;

			if (!unchanged)
			{
				cache.Points = spline.Points;
				cache.Closed = spline.Closed;
				cache.WorldMatrix = worldMatrix;
				cache.Settings = settings;
				cache.Attempted = true;
				cache.Ready = settings.BuildMatrices(spline, worldMatrix, cache.Matrices);
			}

			if (!cache.Ready)
				return false;

			const BoundingBox localBounds(mesh.GetMin(), mesh.GetMax());
			cache.Commands.reserve(cache.Matrices.size());

			for (const auto& matrix : cache.Matrices)
			{
				BoundingBox worldBounds;
				if (!localBounds.TryTransformToAABB(matrix, worldBounds))
				{
					cache.Commands.clear();
					return false;
				}

				StaticDrawCommand command;
				command.mesh = &mesh;
				command.material = &material;
				command.worldMatrix = matrix;
				command.worldBounds = worldBounds;
				command.pickingId = pickingId;
				command.motionStamp = MakeMotionStamp(&mesh, cache.Revision);
				cache.Commands.push_back(command);
			}

			return true;
		}

		struct RenderSplineHooksAutoRegister
		{
			RenderSplineHooksAutoRegister()
			{
				RenderSplineHooks hooks{};
				hooks.IsSplineMeshEntity = [](const entt::registry& world, entt::entity entity) -> bool
				{
					return TryGetEnabledComponent<SplineMeshComponent>(world, entity) != nullptr;
				};
				hooks.TryPickSplineMesh = [](const entt::registry& world, entt::entity entity, Mesh* mesh, const mat4& worldMatrix,
					const std::function<void(const Mesh*, const mat4&)>& testMesh) -> bool
				{
					const auto* splineMesh = TryGetEnabledComponent<SplineMeshComponent>(world, entity);
					if (!splineMesh)
						return false;

					if (splineMesh->DeformToPath)
					{
						const auto instance = SplineMeshDeformCache::Find(world, entity, worldMatrix);
						testMesh(instance.Geometry.get(), instance.WorldMatrix);
					}
					else
					{
						const auto* spline = TryGetEnabledComponent<SplineComponent>(world, entity);
						std::vector<mat4> matrices;
						if (mesh && !mesh->IsDynamic() && !mesh->IsSkinned() && spline &&
							splineMesh->BuildMatrices(*spline, worldMatrix, matrices))
						{
							const BoundingBox localBounds(mesh->GetMin(), mesh->GetMax());
							const bool validBounds = std::all_of(matrices.begin(), matrices.end(),
								[&localBounds](const mat4& matrix)
								{
									BoundingBox worldBounds;
									return localBounds.TryTransformToAABB(matrix, worldBounds);
								});
							if (validBounds)
							{
								for (const auto& matrix : matrices)
									testMesh(mesh, matrix);
							}
						}
					}
					return true;
				};
				hooks.PruneSplineMeshes = [](entt::registry& sceneWorld)
				{
					SplineMeshDeformCache::Prune(sceneWorld);
					auto& splineMeshes = sceneWorld.ctx().emplace<SplineMeshSceneCache>();
					std::erase_if(splineMeshes.Entries, [&sceneWorld](const auto& item)
					{
						return !sceneWorld.valid(item.first) ||
							!sceneWorld.all_of<SplineComponent, SplineMeshComponent, StaticMeshRendererComponent,
							WorldTransformComponent, FlagComponent>(item.first) ||
							!IsComponentEnabled<SplineComponent, SplineMeshComponent, StaticMeshRendererComponent>(sceneWorld, item.first) ||
							sceneWorld.get<SplineMeshComponent>(item.first).DeformToPath;
					});
				};
				hooks.TryBuildSplineMeshCommands = [](entt::registry& sceneWorld, entt::entity entity, const mat4& worldMatrix,
					Mesh* baseMesh, MaterialInterface* material, uint32 pickingId, std::vector<StaticDrawCommand>& outCommands) -> bool
				{
					auto* splineMesh = TryGetEnabledComponent<SplineMeshComponent>(sceneWorld, entity);
					if (!splineMesh)
						return false;

					using BuildStatus = ESplineMeshBuildStatus;
					const auto finishBuild = [&](BuildStatus status, uint32 count = 0)
					{
						splineMesh->LastBuildStatus = status;
						splineMesh->GeneratedCount = count;
						splineMesh->HasBuildError = status != BuildStatus::Ready && status != BuildStatus::NoOutput;
					};

					const auto* spline = TryGetEnabledComponent<SplineComponent>(sceneWorld, entity);
					if (!spline) { finishBuild(BuildStatus::InvalidPath); return false; }
					if (!baseMesh) { finishBuild(BuildStatus::MissingSourceMesh); return false; }
					if (!material) { finishBuild(BuildStatus::MissingMaterial); return false; }

					if (splineMesh->DeformToPath)
					{
						auto instance = SplineMeshDeformCache::GetOrBuild(sceneWorld, entity, worldMatrix);
						if (!instance.Geometry)
						{
							finishBuild(spline->IsValid() ? instance.BuildStatus : BuildStatus::InvalidPath);
							return false;
						}
						StaticDrawCommand deformedCommand;
						deformedCommand.ownedMesh = std::move(instance.Geometry);
						deformedCommand.mesh = deformedCommand.ownedMesh.get();
						deformedCommand.material = material;
						deformedCommand.worldMatrix = instance.WorldMatrix;
						deformedCommand.worldBounds = instance.WorldBounds;
						deformedCommand.pickingId = pickingId;
						outCommands.push_back(std::move(deformedCommand));
					}
					else
					{
						auto& splineMeshes = sceneWorld.ctx().emplace<SplineMeshSceneCache>();
						auto& cache = splineMeshes.Entries[entity];
						if (!PrepareSplineMeshCommands(cache, *spline, *splineMesh, worldMatrix, *baseMesh, *material, pickingId))
						{
							finishBuild(spline->IsValid() ? BuildStatus::PlacementFailed : BuildStatus::InvalidPath);
							return false;
						}
						outCommands.assign(cache.Commands.begin(), cache.Commands.end());
					}

					finishBuild(outCommands.empty() ? BuildStatus::NoOutput : BuildStatus::Ready, static_cast<uint32>(outCommands.size()));
					return !outCommands.empty();
				};
				RenderDomainHooks::SetSplineHooks(hooks);
			}
		};
		RenderSplineHooksAutoRegister g_RenderSplineHooksAutoRegister;
	}
}