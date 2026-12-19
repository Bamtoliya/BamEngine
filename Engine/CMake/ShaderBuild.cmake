# --- CMake/ShaderBuild.cmake ---

# ==============================================================================
# region Shader Compilation (Slang 단일 툴체인 -> DXIL, SPIR-V, WGSL)
# ==============================================================================
option(BAMENGINE_LEGACY_DXC "Use legacy DXC compiler instead of Slang for DXIL/SPIR-V compilation" OFF)

file(GLOB VULKAN_SDK_PATHS_FALLBACK "C:/VulkanSDK/*/Bin")

find_program(SLANGC_EXECUTABLE
    NAMES slangc slangc.exe
    HINTS
        "${CMAKE_SOURCE_DIR}/Tools/Slang/bin"
        $ENV{VULKAN_SDK}/Bin
        ${VULKAN_SDK_PATHS_FALLBACK}
    NO_DEFAULT_PATH
)
if(NOT SLANGC_EXECUTABLE)
    find_program(SLANGC_EXECUTABLE NAMES slangc slangc.exe)
endif()

if(BAMENGINE_LEGACY_DXC)
    find_program(DXC_COMPILER
        NAMES dxc dxc.exe
        HINTS
            $ENV{VULKAN_SDK}/Bin
            ${VULKAN_SDK_PATHS_FALLBACK}
        NO_DEFAULT_PATH
    )
    if(NOT DXC_COMPILER)
        find_program(DXC_COMPILER NAMES dxc dxc.exe)
    endif()
    if(NOT DXC_COMPILER)
        message(FATAL_ERROR "BAMENGINE_LEGACY_DXC=ON requires dxc executable.")
    endif()
    message(STATUS "[ShaderBuild] Legacy DXC mode enabled: '${DXC_COMPILER}'")
else()
    if(NOT SLANGC_EXECUTABLE)
        message(FATAL_ERROR "Slang shader compiler (slangc) not found. Expected Tools/Slang/bin/slangc.exe or PATH.")
    endif()
    message(STATUS "[ShaderBuild] Unified Slang toolchain: '${SLANGC_EXECUTABLE}'")
endif()

if(BAMENGINE_BUILD_WGSL_SHADERS)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(NOT (SLANGC_EXECUTABLE AND Python3_Interpreter_FOUND))
        message(FATAL_ERROR "BAMENGINE_BUILD_WGSL_SHADERS requires Slang (Tools/Slang/bin/slangc) and Python3.")
    endif()
endif()

# 2. 셰이더 소스 폴더 세팅 (.hlsl, .slang, .hlsli 스캔)
set(SHADER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Shader")
file(GLOB_RECURSE HLSL_SOURCES CONFIGURE_DEPENDS "${SHADER_SOURCE_DIR}/*.hlsl" "${SHADER_SOURCE_DIR}/*.slang")
file(GLOB_RECURSE HLSL_INCLUDES CONFIGURE_DEPENDS "${SHADER_SOURCE_DIR}/*.hlsli")

# 셰이더 내부의 #include 구문이 변경될 때 CMake가 의존성을 다시 계산하도록 등록
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${HLSL_SOURCES} ${HLSL_INCLUDES})

set(DXIL_OUT_DIR "${SHADER_SOURCE_DIR}/bin/dxil")
set(SPIRV_OUT_DIR "${SHADER_SOURCE_DIR}/bin/spirv")
file(MAKE_DIRECTORY "${DXIL_OUT_DIR}" "${SPIRV_OUT_DIR}")

if(BAMENGINE_BUILD_WGSL_SHADERS)
    set(WGSL_OUT_DIR "${SHADER_SOURCE_DIR}/bin/wgsl")
    file(MAKE_DIRECTORY "${WGSL_OUT_DIR}")
endif()

set(_shader_build_cmake_file "${CMAKE_CURRENT_LIST_FILE}")
set(_wgsl_builder_script "${CMAKE_SOURCE_DIR}/Tools/BuildWGSLShaders.py")
set(_shader_include_dir "${SHADER_SOURCE_DIR}/hlsl")

function(add_wgsl_shader_output HLSL_SOURCE SHADER_DEPS OUT_VARIABLE)
    get_filename_component(_shader_name "${HLSL_SOURCE}" NAME_WE)
    set(_wgsl_output "${WGSL_OUT_DIR}/${_shader_name}.wgsl")
    add_custom_command(
        OUTPUT "${_wgsl_output}"
        COMMAND "${Python3_EXECUTABLE}" "${_wgsl_builder_script}" --slangc "${SLANGC_EXECUTABLE}" --include-dir "${_shader_include_dir}" --single "${HLSL_SOURCE}" "${_wgsl_output}"
        DEPENDS ${SHADER_DEPS} "${_wgsl_builder_script}" "${_shader_build_cmake_file}"
        COMMENT "Compiling ${_shader_name} (Slang -> normalized WGSL)..."
        VERBATIM
    )
    set(${OUT_VARIABLE} "${_wgsl_output}" PARENT_SCOPE)
endfunction()

# 특정 셰이더 파일이 직접/간접적으로 #include 하는 헤더(.hlsli) 목록만 추출하는 함수
function(collect_hlsl_dependencies ENTRY_FILE OUT_DEPENDENCIES)
    set(_visited "${ENTRY_FILE}")
    set(_queue "${ENTRY_FILE}")

    while(_queue)
        list(POP_FRONT _queue _current_file)
        get_filename_component(_current_dir "${_current_file}" DIRECTORY)

        file(STRINGS "${_current_file}" _include_lines
            REGEX "^[ \t]*#[ \t]*include[ \t]+\"[^\"]+\""
        )

        foreach(_line IN LISTS _include_lines)
            if(_line MATCHES "^[ \t]*#[ \t]*include[ \t]+\"([^\"]+)\"")
                get_filename_component(_inc_path "${_current_dir}/${CMAKE_MATCH_1}" ABSOLUTE)
                if(EXISTS "${_inc_path}")
                    list(FIND _visited "${_inc_path}" _already_visited)
                    if(_already_visited EQUAL -1)
                        list(APPEND _visited "${_inc_path}")
                        list(APPEND _queue "${_inc_path}")
                    endif()
                endif()
            endif()
        endforeach()
    endwhile()

    set(${OUT_DEPENDENCIES} ${_visited} PARENT_SCOPE)
endfunction()

set(ALL_SHADER_OUTPUTS "")

set(SPIRV_SHIFT_FLAGS -fvk-b-shift 0 all -fvk-t-shift 16 all -fvk-s-shift 48 all -fvk-u-shift 64 all)

# 3. 모든 .hlsl/.slang 파일을 순회하며 실제 참조하는 헤더만 DEPENDS에 연결
foreach(SHADER_FILE ${HLSL_SOURCES})
    get_filename_component(SHADER_NAME_WE "${SHADER_FILE}" NAME_WE)
    string(TOUPPER "${SHADER_NAME_WE}" UPPER_NAME)

    collect_hlsl_dependencies("${SHADER_FILE}" _shader_dependencies)

    set(_shader_profile "")
    set(_shader_tag "")
    set(_is_rtcs OFF)

    if(UPPER_NAME MATCHES "VS$" OR UPPER_NAME MATCHES "_VS$")
        set(_shader_profile "vs_6_0")
        set(_shader_tag "VS")
    elseif(UPPER_NAME MATCHES "PS$" OR UPPER_NAME MATCHES "_PS$")
        set(_shader_profile "ps_6_0")
        set(_shader_tag "PS")
    elseif(UPPER_NAME MATCHES "RTCS$")
        set(_shader_profile "cs_6_5")
        set(_shader_tag "RT CS")
        set(_is_rtcs ON)
    elseif(UPPER_NAME MATCHES "CS$" OR UPPER_NAME MATCHES "_CS$")
        set(_shader_profile "cs_6_0")
        set(_shader_tag "CS")
    else()
        message(WARNING "Shader '${SHADER_NAME_WE}' does not end with 'VS', 'PS', 'CS', or 'RTCS'. Skipping compilation.")
        continue()
    endif()

    set(DXIL_OUT "${DXIL_OUT_DIR}/${SHADER_NAME_WE}.cso")
    set(SPIRV_OUT "${SPIRV_OUT_DIR}/${SHADER_NAME_WE}.spv")

    if(BAMENGINE_LEGACY_DXC)
        set(_dxc_spv_extra "")
        if(_is_rtcs)
            set(_dxc_spv_extra -fspv-target-env=vulkan1.3)
        endif()
        add_custom_command(
            OUTPUT "${DXIL_OUT}"
            COMMAND "${DXC_COMPILER}" -D _DX12_=1 -T ${_shader_profile} -E main -Fo "${DXIL_OUT}" "${SHADER_FILE}"
            DEPENDS ${_shader_dependencies} "${_shader_build_cmake_file}"
            COMMENT "Compiling ${SHADER_NAME_WE} (DXC DXIL, ${_shader_tag})..."
            VERBATIM
        )
        add_custom_command(
            OUTPUT "${SPIRV_OUT}"
            COMMAND "${DXC_COMPILER}" -spirv ${_dxc_spv_extra} ${SPIRV_SHIFT_FLAGS} -T ${_shader_profile} -E main -Fo "${SPIRV_OUT}" "${SHADER_FILE}"
            DEPENDS ${_shader_dependencies} "${_shader_build_cmake_file}"
            COMMENT "Compiling ${SHADER_NAME_WE} (DXC SPIR-V, ${_shader_tag})..."
            VERBATIM
        )
    else()
        # Workaround: Slang 2025.23.2 direct SPIR-V emitter produces an undefined SSA ID on InterlockedExchange.
        set(_slang_spv_extra "")
        if(SHADER_NAME_WE STREQUAL "pbfHashBuildCS")
            set(_slang_spv_extra -emit-spirv-via-glsl)
        endif()

        add_custom_command(
            OUTPUT "${DXIL_OUT}"
            COMMAND "${SLANGC_EXECUTABLE}" "${SHADER_FILE}" -I "${_shader_include_dir}" -target dxil -profile ${_shader_profile} -entry main -D _DX12_=1 -o "${DXIL_OUT}"
            DEPENDS ${_shader_dependencies} "${_shader_build_cmake_file}"
            COMMENT "Compiling ${SHADER_NAME_WE} (Slang DXIL, ${_shader_tag})..."
            VERBATIM
        )
        add_custom_command(
            OUTPUT "${SPIRV_OUT}"
            COMMAND "${SLANGC_EXECUTABLE}" "${SHADER_FILE}" -I "${_shader_include_dir}" -target spirv -profile ${_shader_profile} -entry main -D __spirv__=1 -fvk-use-dx-layout ${SPIRV_SHIFT_FLAGS} ${_slang_spv_extra} -o "${SPIRV_OUT}"
            DEPENDS ${_shader_dependencies} "${_shader_build_cmake_file}"
            COMMENT "Compiling ${SHADER_NAME_WE} (Slang SPIR-V, ${_shader_tag})..."
            VERBATIM
        )
    endif()

    list(APPEND ALL_SHADER_OUTPUTS "${DXIL_OUT}" "${SPIRV_OUT}")
    if(BAMENGINE_BUILD_WGSL_SHADERS AND NOT _is_rtcs AND NOT SHADER_NAME_WE STREQUAL "generateReactiveMaskCS")
        add_wgsl_shader_output("${SHADER_FILE}" "${_shader_dependencies}" WGSL_OUT)
        list(APPEND ALL_SHADER_OUTPUTS "${WGSL_OUT}")
    endif()
endforeach()

# 4. 하나의 통합 타겟으로 생성 (빌드 종속성 추가)
add_custom_target(CompileShaders ALL DEPENDS ${ALL_SHADER_OUTPUTS})
# endregion
# ==============================================================================
