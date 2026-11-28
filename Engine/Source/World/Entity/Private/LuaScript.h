#pragma once

#include "ScriptableEntity.h"
#include <memory>
#include <string>

namespace Engine
{
    std::shared_ptr<ScriptableEntity> CreateLuaScript(const std::string& assetUri);
}
