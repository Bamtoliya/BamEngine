#pragma once

#include "Types.h"
#include <entt/entity/fwd.hpp>

namespace Engine
{
	class ActionTimelineAsset;
	struct ActionTimelineComponent;

	namespace TimelineCamera
	{
		void EndCameraOverride(entt::registry& world, ActionTimelineComponent& timeline);
		void EvaluateCameraSequencerTracks(entt::registry& world, entt::entity entity, ActionTimelineComponent& timeline,
			const ActionTimelineAsset& asset, f32 dt);
	}
}
