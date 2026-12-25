if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "WebGPUCube requires the Emscripten toolchain.")
endif()

add_executable(WebGPUCube main.cpp)

target_include_directories(WebGPUCube PRIVATE "${CMAKE_SOURCE_DIR}/Engine/Source/Render/RHI/Platform/WebGPU/Public")
target_link_libraries(WebGPUCube PRIVATE BamEngine)
target_link_options(WebGPUCube PRIVATE -sALLOW_MEMORY_GROWTH=1)

set_target_properties(WebGPUCube PROPERTIES
    FOLDER "Tools"
    SUFFIX ".html"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/site"
)
