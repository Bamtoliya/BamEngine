set(ENGINE_GAMEPLAY_COMBAT_SOURCES
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/ActionCombatHelpers.cpp"
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/Platformer2DHelpers.cpp"
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/StrategyRpgHelpers.cpp"
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/GameplayCombatSystem.cpp"
    "${ENGINE_SOURCE_DIR}/Physics/Private/ThirdPersonControllerSystem.cpp"
)

if(BAMENGINE_WITH_GAMEPLAY_PACK)
    add_library(EngineGameplayCombat OBJECT ${ENGINE_GAMEPLAY_COMBAT_SOURCES})
    set_target_properties(EngineGameplayCombat PROPERTIES
        UNITY_BUILD OFF
        DISABLE_PRECOMPILE_HEADERS ON
        POSITION_INDEPENDENT_CODE ON
    )
    target_compile_definitions(EngineGameplayCombat PRIVATE
        ENGINE_EXPORTS
        BAM_WITH_GAMEPLAY_PACK=1
        $<$<BOOL:${BAMENGINE_WITH_EDITOR}>:BAM_EDITOR=1>
        $<$<NOT:$<BOOL:${BAMENGINE_WITH_EDITOR}>>:BAM_EDITOR=0>
    )
    target_include_directories(EngineGameplayCombat PRIVATE
        ${ENGINE_PUBLIC_INCLUDE_DIRS}
        ${CPPCODEC_INCLUDE_DIRS}
    )
    target_link_libraries(EngineGameplayCombat PRIVATE
        Reflection::Runtime
        ReflectionArchive::Adapter
        EnTT::EnTT
        fmt::fmt
        SDL3::SDL3
        glm::glm
        lz4::lz4
    )
    if(MSVC)
        target_compile_options(EngineGameplayCombat PRIVATE /EHsc /utf-8)
    endif()
endif()
