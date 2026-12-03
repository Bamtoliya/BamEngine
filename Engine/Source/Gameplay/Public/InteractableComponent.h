#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"
#include <string>

namespace Engine
{
	STRUCT(COMPONENT, CATEGORY("CATEGORY_GAMEPLAY"), DISPLAY_NAME("STRUCT_INTERACTABLE"))
	struct InteractableComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, RANGE(0.1f, 1000.0f), CATEGORY("CATEGORY_INTERACTION"), DISPLAY_NAME("PROP_INTERACTION_RANGE"))
		f32 interactRange = 2.5f;

		PROPERTY(EDITABLE, CATEGORY("CATEGORY_INTERACTION"), DISPLAY_NAME("PROP_INTERACTION_TAG"))
		std::string interactTag;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"))
		bool enabled = true;

		static constexpr auto ComponentEnableMember = &InteractableComponent::enabled;

		PROPERTY(EDITABLE, CATEGORY("CATEGORY_INTERACTION"), DISPLAY_NAME("PROP_ONE_SHOT"))
		bool oneShot = false;

		PROPERTY(READONLY, CATEGORY("CATEGORY_RUNTIME_STATE"), DISPLAY_NAME("PROP_INTERACTION_CONSUMED"))
		bool consumed = false;

		bool CanInteract() const
		{
			return enabled && (!oneShot || !consumed);
		}

		bool TryConsume()
		{
			if (!CanInteract())
				return false;
			if (oneShot)
				consumed = true;
			return true;
		}
	};
}
