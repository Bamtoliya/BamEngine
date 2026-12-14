# Compile Input key mapping and chord evaluation independently without Unity/PCH.
# Enforces isolation from World/Render/Resource/Runtime.
set(ENGINE_INPUT_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/Input/Private/InputMap.cpp"
    "${ENGINE_SOURCE_DIR}/Input/Private/KeyChord.cpp"
)

add_library(EngineInputCore OBJECT ${ENGINE_INPUT_CORE_SOURCES})
target_include_directories(EngineInputCore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Core/Logging/Public"
    "${ENGINE_SOURCE_DIR}/Input/Public"
)
target_link_libraries(EngineInputCore PRIVATE
    Reflection::Runtime
    SDL3::SDL3
    fmt::fmt
    glm::glm
)
