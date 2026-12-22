set(BAM_AVATAR_RUNTIME_DIR "${CMAKE_SOURCE_DIR}/Plugins/BamAvatar/Runtime")
file(GLOB_RECURSE BAM_AVATAR_RUNTIME_HEADERS CONFIGURE_DEPENDS "${BAM_AVATAR_RUNTIME_DIR}/Public/*.h")
file(GLOB_RECURSE BAM_AVATAR_RUNTIME_SOURCES CONFIGURE_DEPENDS "${BAM_AVATAR_RUNTIME_DIR}/Private/*.cpp")

if(BAMENGINE_WITH_AVATAR_MODULE)
    add_library(EngineAvatarModule OBJECT ${BAM_AVATAR_RUNTIME_HEADERS} ${BAM_AVATAR_RUNTIME_SOURCES})
    source_group(TREE "${BAM_AVATAR_RUNTIME_DIR}" PREFIX "Plugins/BamAvatar/Runtime" FILES ${BAM_AVATAR_RUNTIME_HEADERS} ${BAM_AVATAR_RUNTIME_SOURCES})
    set_target_properties(EngineAvatarModule PROPERTIES
        UNITY_BUILD OFF
        DISABLE_PRECOMPILE_HEADERS ON
        POSITION_INDEPENDENT_CODE ON
    )
    target_compile_definitions(EngineAvatarModule PRIVATE
        ENGINE_EXPORTS
        BAM_WITH_AVATAR_MODULE=1
        $<$<BOOL:${BAMENGINE_WITH_SIMULATION_MODULE}>:BAM_WITH_SIMULATION_MODULE=1>
        $<$<NOT:$<BOOL:${BAMENGINE_WITH_SIMULATION_MODULE}>>:BAM_WITH_SIMULATION_MODULE=0>
        $<$<BOOL:${BAMENGINE_WITH_EDITOR}>:BAM_EDITOR=1>
        $<$<NOT:$<BOOL:${BAMENGINE_WITH_EDITOR}>>:BAM_EDITOR=0>
        GLM_FORCE_DEPTH_ZERO_TO_ONE
        GLM_FORCE_LEFT_HANDED
        GLM_ENABLE_EXPERIMENTAL
    )
    if(BAMENGINE_ENABLE_SPOUT2 AND WIN32)
        find_package(Spout2 CONFIG QUIET)
        if(TARGET Spout2::SpoutDX)
            target_link_libraries(EngineAvatarModule PRIVATE Spout2::SpoutDX)
            target_compile_definitions(EngineAvatarModule PRIVATE BAM_HAS_EXTERNAL_SPOUTDX=1)
        elseif(TARGET Spout2::SpoutDX_static)
            target_link_libraries(EngineAvatarModule PRIVATE Spout2::SpoutDX_static)
            target_compile_definitions(EngineAvatarModule PRIVATE BAM_HAS_EXTERNAL_SPOUTDX=1)
        endif()
        target_compile_definitions(EngineAvatarModule PRIVATE BAM_ENABLE_SPOUT2=1)
    else()
        target_compile_definitions(EngineAvatarModule PRIVATE BAM_ENABLE_SPOUT2=0)
    endif()

    target_include_directories(EngineAvatarModule PRIVATE
        "${BAM_AVATAR_RUNTIME_DIR}/Public"
        ${ENGINE_PUBLIC_INCLUDE_DIRS}
        ${CPPCODEC_INCLUDE_DIRS}
        "${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/inc"
    )
    target_link_libraries(EngineAvatarModule PRIVATE
        Reflection::Runtime
        ReflectionArchive::Adapter
        EnTT::EnTT
        fmt::fmt
        SDL3::SDL3
        glm::glm
        lz4::lz4
    )
    if(WIN32)
        target_link_libraries(EngineAvatarModule PRIVATE
            Microsoft::DirectX-Headers
        )
    endif()
    if(MSVC)
        target_compile_options(EngineAvatarModule PRIVATE /EHsc /Zc:preprocessor /utf-8 /bigobj)
    endif()

    set(_avatar_reflection_headers)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BAM_AVATAR_RUNTIME_HEADERS})
    foreach(_header IN LISTS BAM_AVATAR_RUNTIME_HEADERS)
        file(STRINGS "${_header}" _reflection_markers
            LIMIT_COUNT 1
            REGEX "^[ \t]*(CLASS|STRUCT|ENUM|PROPERTY|FUNCTION)[ \t]*\\("
        )
        if(_reflection_markers)
            list(APPEND _avatar_reflection_headers "${_header}")
        endif()
    endforeach()
    list(SORT _avatar_reflection_headers)

    if(_avatar_reflection_headers)
        set(_avatar_parser_options -include "${ENGINE_PCH_HEADER}")
        if(WIN32)
            list(APPEND _avatar_parser_options
                -DWIN32
                -D_WINDOWS
                -D_CRT_SECURE_NO_WARNINGS
                -fms-extensions
                "$<$<CONFIG:Debug>:-D_DEBUG>"
            )
        endif()
        if(EMSCRIPTEN)
            list(APPEND _avatar_parser_options -D__EMSCRIPTEN__)
        endif()

        set(_avatar_generated_directory "${CMAKE_CURRENT_BINARY_DIR}/Generated/BamAvatar/$<CONFIG>")
        reflection_generate(
            TARGET EngineAvatarModule
            MODULE BamAvatar
            TYPE_LIST_METADATA Component
            CXX_STANDARD 23
            HEADERS ${_avatar_reflection_headers}
            HEADER_INCLUDE_ROOT "${BAM_AVATAR_RUNTIME_DIR}"
            OUTPUT_DIRECTORY "${_avatar_generated_directory}"
            COMPILE_OPTIONS ${_avatar_parser_options}
            VISIBILITY PRIVATE
        )
    endif()
endif()
