#include "FoliageRenderData.h"
#include "Mesh.h"
#include <cmath>

BEGIN(Engine)
void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly,
	std::vector<StaticDrawCommand>& commands)
{
	const auto& source = *batch.source;
	for (const auto& entry : source.instances)
	{
		const vec3 center(entry.centerRadius);
		const vec3 delta = eye ? center - *eye : vec3(0.0f);
		const f32 distanceSq = glm::dot(delta, delta);
		if (source.range.x > 0.0f && distanceSq > source.range.x * source.range.x)
			continue;

		std::array<FoliageLodChoice, 2> choices;
		const uint32 count = SelectFoliageLods(source, std::sqrt(distanceSq), modelOnly, choices);
		for (uint32 i = 0; i < count; ++i)
		{
			const auto& [lod, fade] = choices[i];
			StaticDrawCommand command;
			command.mesh = source.meshes[lod];
			command.material = source.materials[lod];
			command.worldMatrix = entry.instance.worldMatrix;
			command.objectId = batch.tile;
			command.objectId.subId = 0x10000u + static_cast<uint32>(entry.instance.pickingData.x) * 4u + lod;
			command.pickingId = batch.pickingId;
			command.receiveDecals = false;
			command.mirrored = source.mode[lod] == -4.0f ? false : source.mirrored;
			command.distanceFade = fade;
			command.foliageData = source.mode[lod] < 0.0f ? source.mode[lod] : entry.instance.pickingData.w;
			command.customData = source.mode[lod] < 0.0f ? source.shape[lod] : entry.instance.customData;
			if (entry.centerRadius.w >= 0.0f)
				command.worldBounds = BoundingBox(center - vec3(entry.centerRadius.w), center + vec3(entry.centerRadius.w));
			commands.push_back(std::move(command));
		}
	}
}
END
