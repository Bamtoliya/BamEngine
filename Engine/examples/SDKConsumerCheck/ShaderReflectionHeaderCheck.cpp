#include "ShaderReflection.h"

static_assert(static_cast<std::uint8_t>(EShaderResourceKind::Unknown) == 0);

bool CheckShaderReflectionExport()
{
    const auto info = ReflectSPIRV({});
    return info.DefaultShaderType == EShaderType::Unknown && info.EntryPoints.empty() && info.Resources.empty();
}
