project(Client)

set(CLIENT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source")

if(EMSCRIPTEN)
    set(BAM_WEB_PROJECT_ROOT "${CMAKE_SOURCE_DIR}" CACHE PATH "Project root for Wasm Client")
    set(BAM_WEB_STARTUP_SCENE "Scenes/BuildSmokeTest.bamscene.json" CACHE STRING "Startup scene relative to project Assets directory")
    file(REAL_PATH "${BAM_WEB_STARTUP_SCENE}" _bam_web_scene_file BASE_DIRECTORY "${BAM_WEB_PROJECT_ROOT}/Assets")
    if(NOT EXISTS "${_bam_web_scene_file}" OR IS_DIRECTORY "${_bam_web_scene_file}")
        message(FATAL_ERROR "Wasm Client startup scene not found: ${_bam_web_scene_file}")
    endif()

    add_executable(Client "${CLIENT_SOURCE_DIR}/Web/WebMain.cpp")
    target_include_directories(Client PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Source/Render/RHI/Platform/WebGPU/Public")
    target_link_libraries(Client PRIVATE BamEngine)
    target_link_options(Client PRIVATE
        -sALLOW_MEMORY_GROWTH=1
        -sASSERTIONS=1
        --preload-file "${_bam_web_scene_file}@/assets/StartupScene.bamscene.json"
    )
    set_target_properties(Client PROPERTIES
        FOLDER "Applications"
        UNITY_BUILD OFF
        SUFFIX ".html"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/site"
    )
    return()
endif()

file(GLOB_RECURSE CLIENT_HEADERS CONFIGURE_DEPENDS "${CLIENT_SOURCE_DIR}/*.h")
file(GLOB_RECURSE CLIENT_SOURCES CONFIGURE_DEPENDS "${CLIENT_SOURCE_DIR}/*.cpp")
list(FILTER CLIENT_HEADERS EXCLUDE REGEX "/Web/")
list(FILTER CLIENT_SOURCES EXCLUDE REGEX "/Web/")

add_executable(Client ${CLIENT_HEADERS} ${CLIENT_SOURCES})

target_include_directories(Client PRIVATE
    "${CLIENT_SOURCE_DIR}"
    "${CLIENT_SOURCE_DIR}/Execution/Public"
)

if(WIN32)
    if(BAMENGINE_SHIPPING)
        set_property(TARGET Client PROPERTY WIN32_EXECUTABLE TRUE)
    else()
        set_property(TARGET Client PROPERTY WIN32_EXECUTABLE "$<CONFIG:Release>")
    endif()
    target_link_libraries(Client PRIVATE user32 gdi32)
endif()

target_link_libraries(Client PRIVATE
    BamEngine
)

set_target_properties(Client PROPERTIES
    FOLDER "Applications"
    UNITY_BUILD OFF
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(Client PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<NOT:$<BOOL:${BAMENGINE_SHIPPING}>>>:/ZI>
        $<$<CONFIG:Debug>:/FS>
        /Zc:preprocessor
        /utf-8
        /MP
    )
    target_link_options(Client PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<NOT:$<BOOL:${BAMENGINE_SHIPPING}>>>:/INCREMENTAL>
        $<$<BOOL:${BAMENGINE_SHIPPING}>:/INCREMENTAL:NO>
        $<$<BOOL:${BAMENGINE_SHIPPING}>:/OPT:REF>
        $<$<BOOL:${BAMENGINE_SHIPPING}>:/OPT:ICF>
    )
endif()

# FMOD 런타임 DLL 복사
add_custom_command(TARGET Client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<IF:$<CONFIG:Debug>,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmodL.dll,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmod.dll>"
        "$<TARGET_FILE_DIR:Client>/"
    COMMENT "Copying FMOD runtime DLL to Client output directory"
)

if(BUILD_TESTING AND NOT BAMENGINE_SHIPPING)
    add_executable(ClientStartupCheck
        examples/ClientStartupCheck.cpp
        Source/ClientRenderPipeline.cpp
        Source/Execution/Private/ClientGameRuntime.cpp
    )
    target_include_directories(ClientStartupCheck PRIVATE
        "${CLIENT_SOURCE_DIR}"
        "${CLIENT_SOURCE_DIR}/Execution/Public"
    )
    target_link_libraries(ClientStartupCheck PRIVATE BamEngine)
    set_target_properties(ClientStartupCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
    if(WIN32)
        target_link_libraries(ClientStartupCheck PRIVATE user32 gdi32)
    endif()
    if(MSVC)
        target_compile_options(ClientStartupCheck PRIVATE /utf-8 /Zc:preprocessor)
    endif()
    add_test(NAME ClientStartupCheck COMMAND ClientStartupCheck)
endif()
