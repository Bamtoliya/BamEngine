#pragma once

#include "ReflectionUnit.h"

#include <string>
#include <string_view>

namespace reflection_codegen
{
    // ReflectionUnit을 결정적 순서의 JSON 스키마(v1) 문자열로 직렬화합니다.
    std::string EmitSchemaJson(const ReflectionUnit& unit, std::string_view moduleName);
}
