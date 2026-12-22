set(ENGINE_GAMEPLAY_COMBAT_SOURCES
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/ActionCombatHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/Platformer2DHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/StrategyRpgHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/GameplayCombatSystem.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/ThirdPersonControllerSystem.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/SmartObjectSystem.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/GameplayAbilitySystem.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/RpgInventoryEquipmentQuest.cpp"
    "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Private/DialogueRuntime.cpp"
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
        $<$<BOOL:${BAMENGINE_WITH_TIMELINE_MODULE}>:BAM_WITH_TIMELINE_MODULE=1>
        $<$<NOT:$<BOOL:${BAMENGINE_WITH_TIMELINE_MODULE}>>:BAM_WITH_TIMELINE_MODULE=0>
        $<$<BOOL:${BAMENGINE_WITH_NAVIGATION_MODULE}>:BAM_WITH_NAVIGATION_MODULE=1>
        $<$<NOT:$<BOOL:${BAMENGINE_WITH_NAVIGATION_MODULE}>>:BAM_WITH_NAVIGATION_MODULE=0>
    )
    target_include_directories(EngineGameplayCombat PRIVATE
        "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Public"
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
