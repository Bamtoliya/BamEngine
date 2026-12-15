project(BamTool LANGUAGES CXX)

add_executable(BamTool
    JsonHelpers.h
    SceneCommands.h
    SceneCommands.cpp
    main.cpp
)

target_compile_features(BamTool PRIVATE cxx_std_23)

target_compile_definitions(BamTool PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

target_include_directories(BamTool PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(BamTool PRIVATE
    BamEngine
)

set_target_properties(BamTool PROPERTIES
    FOLDER "Tools"
    UNITY_BUILD OFF
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(BamTool PRIVATE /utf-8 /Zc:preprocessor /MP /EHsc)
endif()

if(WIN32)
    add_custom_command(TARGET BamTool POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<IF:$<CONFIG:Debug>,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmodL.dll,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmod.dll>"
            "$<TARGET_FILE_DIR:BamTool>/"
        COMMENT "Copying FMOD runtime DLL to BamTool output directory"
    )
endif()

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME BamToolCheck
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/BamToolCheck.py"
            $<TARGET_FILE:BamTool> "${CMAKE_SOURCE_DIR}")
    set_tests_properties(BamToolCheck PROPERTIES TIMEOUT 60)
endif()
