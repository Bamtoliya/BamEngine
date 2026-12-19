# Compile separately, but export ReflectSPIRV from the existing Engine binary.
set(ENGINE_SHADER_REFLECTION_SOURCE "${ENGINE_SOURCE_DIR}/Render/Shader/Private/ShaderReflection.cpp")
add_library(EngineShaderReflection OBJECT "${ENGINE_SHADER_REFLECTION_SOURCE}")
target_include_directories(EngineShaderReflection PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Render/Shader/Public"
)
# TARGET_OBJECTS carries only objects. Engine links the SPIRV-Cross runtime itself.
target_link_libraries(EngineShaderReflection PRIVATE Reflection::Runtime)
if(NOT EMSCRIPTEN)
    target_link_libraries(EngineShaderReflection PRIVATE spirv-cross-c)
endif()
