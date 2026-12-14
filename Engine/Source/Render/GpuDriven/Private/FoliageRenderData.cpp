#include "FoliageRenderData.h"
#include "Mesh.h"
#include "MotionHistory.h"
#include <cmath>
#include "FrustumCuller.h"

BEGIN(Engine)
namespace
{
	bool IsFiniteAffineFoliageMatrix(const mat4& matrix)
	{
		for (int column = 0; column < 4; ++column)
		{
			for (int row = 0; row < 4; ++row)
			{
				if (!std::isfinite(matrix[column][row]))
					return false;
			}
		}
		return matrix[0][3] == 0.0f && matrix[1][3] == 0.0f &&
			matrix[2][3] == 0.0f && matrix[3][3] == 1.0f;
	}

	bool IsFoliageSphereVisible(const Frustum& frustum, const vec4& sphere)
	{
		if (sphere.w < 0.0f)
			return true;

		const vec3 center(sphere);

		for (const auto& plane : frustum.Planes)
		{
			if (glm::dot(plane.Normal, center) + plane.Distance < -sphere.w)
				return false;
		}

		return true;
	}
}

bool AppendFoliagePartInstances(std::span<const FoliagePartInstanceTarget> targets, const FoliageGpuInstance& instance)
{
	if (targets.empty() || !IsFiniteAffineFoliageMatrix(instance.instance.worldMatrix))
		return false;

	for (std::size_t index = 0; index < targets.size(); ++index)
	{
		const auto& target = targets[index];
		FoliageGpuInstance partInstance = instance;
		const bool validTarget = target.source && !target.source->buffer && IsFiniteAffineFoliageMatrix(target.modelLocalTransform);
		if (validTarget && target.modelLocalTransform != mat4(1.0f))
			partInstance.instance.worldMatrix = instance.instance.worldMatrix * target.modelLocalTransform;
		if (!validTarget || !IsFiniteAffineFoliageMatrix(partInstance.instance.worldMatrix))
		{
			for (std::size_t rollback = index; rollback > 0; --rollback)
				targets[rollback - 1].source->instances.pop_back();
			return false;
		}
		target.source->instances.push_back(partInstance);
	}
	return true;
}

void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands)
{
	AppendFoliageCpuDraws(batch, eye, modelOnly, commands, modelOnly);
}

void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands, bool shadowPass)
{
	AppendFoliageCpuDraws(batch, eye, modelOnly, commands, shadowPass, nullptr);
}

void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands, bool shadowPass, const Frustum* frustum)
{
	if (!batch.source || batch.source->instances.empty())
		return;

	const auto& source = *batch.source;

	if (!IsFoliageFadeConfigurationValid(source))
	{
		ENGINE_LOG_WARN("Invalid Foliage fade configuration; the draw source was rejected.");
		return;
	}

	// 모델 전용 패스 및 그림자 패스에서 Billboard 전수 순회를 방지한다.
	if ((modelOnly || shadowPass) && source.mode[0] == -4.0f)
		return;
	if (shadowPass && !source.castShadows)
		return;

	if (frustum && source.bounds &&
		!FrustumCuller::TestBoundingBox(*frustum, *source.bounds))
	{
		return;
	}

	const vec2 range = GetFoliageDistanceRange(source, modelOnly, shadowPass);

	const f32 maxDistanceSq = range.x * range.x;
	const f32 minDistanceSq = source.minDistance * source.minDistance;
	if (eye && range.x > 0.0f && source.bounds && source.bounds->IsValid())
	{
		const vec3 delta = glm::clamp(*eye, source.bounds->min, source.bounds->max) - *eye;
		if (glm::dot(delta, delta) > maxDistanceSq)
			return;
	}

	bool invalidMotionIndexReported = false;
	bool invalidPickingIndexReported = false;

	const bool pickingRangeValid = IsFoliagePickingRangeValid(batch);

	if (!pickingRangeValid)
		ENGINE_LOG_WARN("Invalid Foliage picking range; using the tile picking ID.");
	for (const auto& entry : source.instances)
	{
		const vec3 center(entry.centerRadius);
		const vec3 delta = eye ? center - *eye : vec3(0.0f);
		const f32 distanceSq = glm::dot(delta, delta);

		if (range.x > 0.0f && distanceSq > maxDistanceSq)
			continue;

		if (source.minDistance > 0.0f && distanceSq < minDistanceSq)
			continue;

		FoliageDensityThin thin;
		const f32 distance = std::sqrt(distanceSq);
		if (eye && !ThinFoliageByDistance(source.densityFalloffDistance, center, distance, thin))
			continue;
		const vec4 bounds(center, entry.centerRadius.w * thin.scale);
		// 모델의 부품은 원점이 인스턴스 뿌리와 다르므로 부품 원점이 아니라 뿌리(center)를 기준으로 키운다.
		mat4 worldMatrix = entry.instance.worldMatrix;
		if (thin.scale != 1.0f)
		{
			for (int axis = 0; axis < 3; ++axis) worldMatrix[axis] *= thin.scale;
			worldMatrix[3] = vec4(center + (vec3(worldMatrix[3]) - center) * thin.scale, 1.0f);
		}

		if (frustum && !IsFoliageSphereVisible(*frustum, bounds))
			continue;

		std::array<FoliageLodChoice, 2> choices;

		const uint32 count = SelectFoliageLods(source, distance, modelOnly, choices, shadowPass);

		if (count == 0u)
			continue;

		const f32 instanceIndex = entry.instance.pickingData.x;
		const bool validIndex = source.motionInstanceCount > 0u && std::isfinite(instanceIndex) &&
			instanceIndex >= 0.0f && std::floor(instanceIndex) == instanceIndex &&
			static_cast<double>(instanceIndex) < source.motionInstanceCount;
		const bool validPickingIndex = pickingRangeValid && batch.pickingBase != 0u &&
			std::isfinite(instanceIndex) && instanceIndex >= 0.0f &&
			std::floor(instanceIndex) == instanceIndex && static_cast<double>(instanceIndex) < batch.pickingCount;
		if (pickingRangeValid && batch.pickingBase != 0u && !validPickingIndex && !invalidPickingIndexReported)
		{
			ENGINE_LOG_WARN("Invalid Foliage picking index; using the tile picking ID.");
			invalidPickingIndexReported = true;
		}
		const uint64 instanceBase = validIndex ? static_cast<uint64>(source.motionIdBase) +
			static_cast<uint64>(instanceIndex) * FoliageMotionLodSlots : 0u;
		for (uint32 i = 0; i < count; ++i)
		{
			const auto& [lod, fade] = choices[i];
			StaticDrawCommand command;
			command.mesh = source.meshes[lod];
			command.material = source.materials[lod];
			command.foliageOwner = batch.source;
			command.worldMatrix = worldMatrix;
			command.objectId = batch.tile;
			const uint64 subId = instanceBase + lod;
			if (validIndex && lod < FoliageMotionLodSlots && subId <= (std::numeric_limits<uint32>::max)())
			{
				command.objectId.subId = static_cast<uint32>(subId);
				command.motionStamp = MakeMotionStamp(command.mesh, source.motionInstanceCount);
			}
			else
			{
				command.objectId.sceneId = 0u;
				if (source.motionInstanceCount > 0u && !invalidMotionIndexReported)
				{
					ENGINE_LOG_WARN("Foliage motion ID is invalid; motion tracking is disabled for affected draws.");
					invalidMotionIndexReported = true;
				}
			}
			command.pickingId = validPickingIndex ? batch.pickingBase + static_cast<uint32>(instanceIndex) : batch.pickingId;
			command.receiveDecals = false;
			command.mirrored = source.mode[lod] == -4.0f ? false : source.mirrored;
			command.distanceFade = fade >= 0.0f ? (std::max)(fade, thin.fade) : fade;
			command.foliageData = source.mode[lod] < 0.0f ? source.mode[lod] : entry.instance.pickingData.w;
			command.customData = source.treeSpace ? vec4(vec3(entry.centerRadius), 0.0f) :
				(source.mode[lod] < 0.0f || source.shape[lod].y > 0.0f ? source.shape[lod] : entry.instance.customData);
			if (bounds.w >= 0.0f)
				command.worldBounds = BoundingBox(center - vec3(bounds.w), center + vec3(bounds.w));
			commands.push_back(std::move(command));
		}
	}
}
END
