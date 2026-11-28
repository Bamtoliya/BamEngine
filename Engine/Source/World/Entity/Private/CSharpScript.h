#pragma once

#include "ScriptableEntity.h"
#include <memory>
#include <string>

namespace Engine
{
    std::shared_ptr<ScriptableEntity> CreateCSharpScript(const std::string& assetUri);
}
