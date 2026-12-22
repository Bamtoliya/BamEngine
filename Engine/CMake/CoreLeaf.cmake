# Compile pure Core leaf implementations independently without Unity/PCH.
# Only Core Public headers and direct leaf third-party targets are visible here,
# preventing accidental upward dependencies from Core into World/Resource/Render/Runtime.
set(ENGINE_CORE_LEAF_SOURCES
    "${ENGINE_SOURCE_DIR}/Core/Archive/Private/LZ4Compressor.cpp"
    "${ENGINE_SOURCE_DIR}/Core/Console/Private/ConsoleRegistry.cpp"
    "${ENGINE_SOURCE_DIR}/Core/Diagnostics/Private/DebugDraw.cpp"
    "${ENGINE_SOURCE_DIR}/Core/Geometry/Private/Easing.cpp"
    "${ENGINE_SOURCE_DIR}/Core/Geometry/Private/FloatCurve.cpp"
    "${ENGINE_SOURCE_DIR}/Core/Private/GameplayTag.cpp"
)

add_library(EngineCoreLeaf OBJECT ${ENGINE_CORE_LEAF_SOURCES})
target_include_directories(EngineCoreLeaf PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Core/Archive/Public"
    "${ENGINE_SOURCE_DIR}/Core/Console/Public"
    "${ENGINE_SOURCE_DIR}/Core/Diagnostics/Public"
    "${ENGINE_SOURCE_DIR}/Core/Geometry/Public"
    "${ENGINE_SOURCE_DIR}/Core/Logging/Public"
    "${ENGINE_SOURCE_DIR}/Core/Reflection/Public"
)
# TARGET_OBJECTS carries only compiled object files; Engine links runtime libraries itself.
target_link_libraries(EngineCoreLeaf PRIVATE
    Reflection::Runtime
    fmt::fmt
    lz4::lz4
    glm::glm
)
