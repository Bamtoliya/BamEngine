set(ENGINE_GAMEPLAY_TEMPLATE_SOURCES
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/ActionCombatHelpers.cpp"
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/Platformer2DHelpers.cpp"
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/StrategyRpgHelpers.cpp"
)

if(BAMENGINE_WITH_GAMEPLAY_PACK)
    add_library(EngineGameplayTemplates OBJECT ${ENGINE_GAMEPLAY_TEMPLATE_SOURCES})
    target_include_directories(EngineGameplayTemplates PRIVATE
        "${ENGINE_SOURCE_DIR}/Core/Public"
        "${ENGINE_SOURCE_DIR}/Gameplay/Public"
        "${ENGINE_SOURCE_DIR}/UI/Public"
    )
    target_link_libraries(EngineGameplayTemplates PRIVATE
        glm::glm
        EnTT::EnTT
        Reflection::Runtime
    )
endif()
