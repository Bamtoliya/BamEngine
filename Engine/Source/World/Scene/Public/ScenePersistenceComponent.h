#pragma once

#include "ComponentAnnotations.h"
#include <string>

namespace Engine
{
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SCENE_PERSISTENCE"), CATEGORY("CATEGORY_CORE"))
	struct ScenePersistenceComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_PERSIST_ACROSS_SCENE_LOADS"), CATEGORY("CATEGORY_CORE"))
		bool persistAcrossSceneLoads = true;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_PERSISTENT_GROUP"), CATEGORY("CATEGORY_CORE"))
		std::string persistentGroup = "Global";
	};
}
