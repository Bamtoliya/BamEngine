# Phase P3-B: 공식 내장 런타임 플러그인(BamAvatar, BamGameplay) DLL 타깃 및 BuiltinPlugins/ 스테이징

option(BAMENGINE_BUILD_BUILTIN_RUNTIME_PLUGINS
    "Build official built-in runtime plugin DLLs (BamAvatarRuntimePlugin, BamGameplayRuntimePlugin)" ON)

if(BAMENGINE_BUILD_BUILTIN_RUNTIME_PLUGINS AND NOT EMSCRIPTEN)
    set(_builtin_plugins_stage_root "$<TARGET_FILE_DIR:Engine>/BuiltinPlugins")

    if(BAMENGINE_WITH_AVATAR_MODULE)
        add_library(BamAvatarRuntimePlugin SHARED
            "${CMAKE_SOURCE_DIR}/Plugins/BamAvatar/Runtime/PluginEntry/BamAvatarRuntimePlugin.cpp"
        )
        target_include_directories(BamAvatarRuntimePlugin PRIVATE
            "${CMAKE_SOURCE_DIR}/Plugins/BamAvatar/Runtime/Public"
        )
        target_link_libraries(BamAvatarRuntimePlugin PRIVATE BamEngine)
        set_target_properties(BamAvatarRuntimePlugin PROPERTIES
            UNITY_BUILD OFF
            DISABLE_PRECOMPILE_HEADERS ON
            FOLDER "Plugins/Runtime"
        )
        if(MSVC)
            target_compile_options(BamAvatarRuntimePlugin PRIVATE /EHsc /utf-8 /Zc:preprocessor)
        endif()

        add_custom_command(TARGET BamAvatarRuntimePlugin POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "${_builtin_plugins_stage_root}/com.bam.avatar/Binaries"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/Plugins/BamAvatar/plugin.json"
                "${_builtin_plugins_stage_root}/com.bam.avatar/plugin.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:BamAvatarRuntimePlugin>"
                "${_builtin_plugins_stage_root}/com.bam.avatar/Binaries/$<TARGET_FILE_NAME:BamAvatarRuntimePlugin>"
            COMMENT "Staging built-in runtime plugin com.bam.avatar to BuiltinPlugins/"
        )
    endif()

    if(BAMENGINE_WITH_GAMEPLAY_PACK)
        add_library(BamGameplayRuntimePlugin SHARED
            "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/PluginEntry/BamGameplayRuntimePlugin.cpp"
        )
        target_include_directories(BamGameplayRuntimePlugin PRIVATE
            "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Public"
        )
        target_link_libraries(BamGameplayRuntimePlugin PRIVATE BamEngine)
        set_target_properties(BamGameplayRuntimePlugin PROPERTIES
            UNITY_BUILD OFF
            DISABLE_PRECOMPILE_HEADERS ON
            FOLDER "Plugins/Runtime"
        )
        if(MSVC)
            target_compile_options(BamGameplayRuntimePlugin PRIVATE /EHsc /utf-8 /Zc:preprocessor)
        endif()

        add_custom_command(TARGET BamGameplayRuntimePlugin POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "${_builtin_plugins_stage_root}/com.bam.gameplay/Binaries"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/plugin.json"
                "${_builtin_plugins_stage_root}/com.bam.gameplay/plugin.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:BamGameplayRuntimePlugin>"
                "${_builtin_plugins_stage_root}/com.bam.gameplay/Binaries/$<TARGET_FILE_NAME:BamGameplayRuntimePlugin>"
            COMMENT "Staging built-in runtime plugin com.bam.gameplay to BuiltinPlugins/"
        )
    endif()
endif()
