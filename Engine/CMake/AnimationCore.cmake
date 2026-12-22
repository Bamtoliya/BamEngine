# Compile pure Animation evaluation, blend trees, retargeting, and timeline event dispatch independently without Unity/PCH.
# Enforces isolation from World/Render/Physics/Gameplay/Runtime.
set(ENGINE_ANIMATION_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/Animation/Private/BlendTree1D.cpp"
    "${ENGINE_SOURCE_DIR}/Animation/Private/BlendTree2D.cpp"
    "${ENGINE_SOURCE_DIR}/Animation/Private/AnimationEvaluator.cpp"
    "${ENGINE_SOURCE_DIR}/Animation/Private/AnimationRetarget.cpp"
    "${ENGINE_SOURCE_DIR}/Animation/Timeline/Private/ActionTimelineEvents.cpp"
)

add_library(EngineAnimationCore OBJECT ${ENGINE_ANIMATION_CORE_SOURCES})
target_include_directories(EngineAnimationCore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Event/Public"
    "${ENGINE_SOURCE_DIR}/Core/Geometry/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Core/Logging/Public"
    "${ENGINE_SOURCE_DIR}/Core/Path/Public"
    "${ENGINE_SOURCE_DIR}/Core/Reflection/Public"
    "${ENGINE_SOURCE_DIR}/Resource/Public"
    "${ENGINE_SOURCE_DIR}/Animation/Public"
    "${ENGINE_SOURCE_DIR}/Animation/Skeleton/Public"
    "${ENGINE_SOURCE_DIR}/Animation/Timeline/Public"
)
target_link_libraries(EngineAnimationCore PRIVATE
    Reflection::Runtime
    Archive::Json
    EnTT::EnTT
    fmt::fmt
    glm::glm
)
