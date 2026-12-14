# Compile core AI runtime primitives (Blackboard, StateMachine, BehaviorTree) independently without Unity/PCH.
# Enforces isolation from World/Scene/Navigation/Render systems.
set(ENGINE_AI_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/AI/Private/AIBlackboard.cpp"
    "${ENGINE_SOURCE_DIR}/AI/Private/AIStateMachine.cpp"
    "${ENGINE_SOURCE_DIR}/AI/Private/AIBehaviorTree.cpp"
)

add_library(EngineAICore OBJECT ${ENGINE_AI_CORE_SOURCES})
target_include_directories(EngineAICore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Core/Logging/Public"
    "${ENGINE_SOURCE_DIR}/Core/Reflection/Public"
    "${ENGINE_SOURCE_DIR}/AI/Public"
)
target_link_libraries(EngineAICore PRIVATE
    Reflection::Runtime
    EnTT::EnTT
    fmt::fmt
    glm::glm
)
