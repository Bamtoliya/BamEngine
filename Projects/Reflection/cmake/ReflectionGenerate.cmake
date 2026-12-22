include_guard(GLOBAL)

function(reflection_generate)
    set(_single_value_arguments
        TARGET MODULE GENERATOR RESOURCE_DIR VISIBILITY TYPE_LIST_METADATA CXX_STANDARD
        HEADER_INCLUDE_ROOT OUTPUT_DIRECTORY REGISTRY_HEADER REGISTRY_TYPE SCHEMA_OUTPUT
    )

    cmake_parse_arguments(PARSE_ARGV 0 arg
        ""
        "${_single_value_arguments}"
        "HEADERS;INCLUDE_DIRECTORIES;COMPILE_OPTIONS"
    )

    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "Invalid arguments to reflection_generate()")
    endif()

    if(NOT DEFINED arg_CXX_STANDARD)
        set(arg_CXX_STANDARD 20)
    endif()

    if(NOT arg_CXX_STANDARD MATCHES "^(20|23)$")
        message(FATAL_ERROR "CXX_STANDARD must be 20 or 23")
    endif()

    if(NOT DEFINED arg_VISIBILITY)
        set(arg_VISIBILITY PRIVATE)
    endif()

    if(NOT arg_VISIBILITY STREQUAL "PRIVATE" AND NOT arg_VISIBILITY STREQUAL "PUBLIC")
        message(FATAL_ERROR "VISIBILITY must be PRIVATE or PUBLIC")
    endif()

    if(NOT arg_TARGET OR NOT TARGET "${arg_TARGET}")
        message(FATAL_ERROR "TARGET must name an existing build target")
    endif()

    get_target_property(_target_type "${arg_TARGET}" TYPE)
    get_target_property(_target_imported "${arg_TARGET}" IMPORTED)
    get_target_property(_target_alias "${arg_TARGET}" ALIASED_TARGET)

    if(_target_imported OR _target_alias OR
       NOT _target_type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
        message(FATAL_ERROR "TARGET must be a local executable or compiled library")
    endif()

    if(NOT arg_MODULE MATCHES "^[A-Za-z][A-Za-z0-9_]*$" OR arg_MODULE MATCHES "__")
        message(FATAL_ERROR "Invalid reflection module name: ${arg_MODULE}")
    endif()

    if(NOT arg_HEADERS)
        message(FATAL_ERROR "HEADERS must contain at least one reflection header")
    endif()

    if(NOT TARGET Reflection::Runtime)
        message(FATAL_ERROR "Call find_package(Reflection CONFIG REQUIRED) or add_subdirectory() before reflection_generate()")
    endif()

    get_target_property(_registered_modules "${arg_TARGET}" REFLECTION_MODULES)
    if(arg_MODULE IN_LIST _registered_modules)
        message(FATAL_ERROR "Module ${arg_MODULE} is already attached to ${arg_TARGET}")
    endif()

    set(_registry_arguments)
    set(_registry_dependency)

    if((arg_REGISTRY_HEADER AND NOT arg_REGISTRY_TYPE) OR
       (arg_REGISTRY_TYPE AND NOT arg_REGISTRY_HEADER))
        message(FATAL_ERROR "REGISTRY_HEADER and REGISTRY_TYPE must be provided together")
    endif()

    if(arg_REGISTRY_TYPE)
        if(NOT arg_REGISTRY_TYPE MATCHES "^([A-Za-z_][A-Za-z0-9_]*::)*[A-Za-z_][A-Za-z0-9_]*$")
            message(FATAL_ERROR "Invalid REGISTRY_TYPE: ${arg_REGISTRY_TYPE}")
        endif()

        get_target_property(_registry_owner "${arg_TARGET}" REFLECTION_REGISTRY_OWNER)
        if(_registry_owner)
            message(FATAL_ERROR "A registry bootstrap is already attached to ${arg_TARGET}")
        endif()

        get_filename_component(_registry_header "${arg_REGISTRY_HEADER}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

        if(NOT EXISTS "${_registry_header}" OR IS_DIRECTORY "${_registry_header}")
            message(FATAL_ERROR "Registry header does not exist: ${_registry_header}")
        endif()

        if(_registry_header MATCHES "[\"\r\n]")
            message(FATAL_ERROR "Unsupported registry header path: ${_registry_header}")
        endif()

        list(APPEND _registry_arguments
            --registry-header "${_registry_header}"
            --registry-type "${arg_REGISTRY_TYPE}"
        )
        set(_registry_dependency "${_registry_header}")
    endif()

    if(arg_GENERATOR)
        set(_generator "${arg_GENERATOR}")
    elseif(TARGET ReflectionGenerator)
        set(_generator ReflectionGenerator)
    else()
        set(_generator "${REFLECTION_GENERATOR_EXECUTABLE}")
    endif()

    if(NOT _generator)
        message(FATAL_ERROR "Build ReflectionGenerator or provide GENERATOR")
    endif()

    if(TARGET "${_generator}")
        get_target_property(_generator_type "${_generator}" TYPE)
        if(NOT _generator_type STREQUAL "EXECUTABLE")
            message(FATAL_ERROR "GENERATOR target must be an executable")
        endif()

        set(_generator_command "$<TARGET_FILE:${_generator}>")
        set(_generator_dependency "${_generator}")
    else()
        get_filename_component(_generator_path "${_generator}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

        if(NOT EXISTS "${_generator_path}" OR IS_DIRECTORY "${_generator_path}")
            message(FATAL_ERROR "Generator executable does not exist: ${_generator_path}")
        endif()

        set(_generator_command "${_generator_path}")
        set(_generator_dependency "${_generator_path}")
    endif()

    if(arg_RESOURCE_DIR)
        set(_resource_dir "${arg_RESOURCE_DIR}")
    else()
        set(_resource_dir "${REFLECTION_CLANG_RESOURCE_DIR}")
    endif()

    if(NOT IS_ABSOLUTE "${_resource_dir}" OR
       NOT EXISTS "${_resource_dir}/include/stddef.h")
        message(FATAL_ERROR "RESOURCE_DIR must identify a Clang resource directory")
    endif()

    set(_runtime_includes
        "$<TARGET_PROPERTY:Reflection::Runtime,INTERFACE_INCLUDE_DIRECTORIES>"
    )

    set(_header_paths)
    foreach(_header IN LISTS arg_HEADERS)
        get_filename_component(_absolute_header "${_header}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

        if(NOT EXISTS "${_absolute_header}" OR IS_DIRECTORY "${_absolute_header}")
            message(FATAL_ERROR "Reflection header does not exist: ${_absolute_header}")
        endif()

        if(_absolute_header MATCHES "[\"\r\n]")
            message(FATAL_ERROR "Unsupported header path: ${_absolute_header}")
        endif()

        list(APPEND _header_paths "${_absolute_header}")
    endforeach()
    list(REMOVE_DUPLICATES _header_paths)

    if(arg_HEADER_INCLUDE_ROOT)
        get_filename_component(_header_include_root "${arg_HEADER_INCLUDE_ROOT}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

        if(NOT IS_DIRECTORY "${_header_include_root}")
            message(FATAL_ERROR "HEADER_INCLUDE_ROOT must identify an existing directory")
        endif()
    endif()

    set(_header_arguments)
    set(_input_content "")

    if(arg_REGISTRY_TYPE)
        string(APPEND _input_content "#include \"${_registry_header}\"\n")
    endif()

    foreach(_header IN LISTS _header_paths)
        set(_include_header "${_header}")

        if(arg_HEADER_INCLUDE_ROOT)
            file(RELATIVE_PATH _include_header "${_header_include_root}" "${_header}")

            if(IS_ABSOLUTE "${_include_header}" OR _include_header MATCHES "^\\.\\./")
                message(FATAL_ERROR "Header is outside HEADER_INCLUDE_ROOT: ${_header}")
            endif()
        endif()

        # 생성 코드에 출력할 include 경로
        list(APPEND _header_arguments --header "${_include_header}")

        # Clang 분석용 입력은 절대 경로 유지
        string(APPEND _input_content "#include \"${_header}\"\n")
    endforeach()

    set(_target_includes "$<TARGET_PROPERTY:${arg_TARGET},INCLUDE_DIRECTORIES>")
    set(_target_definitions "$<TARGET_PROPERTY:${arg_TARGET},COMPILE_DEFINITIONS>")

    set(_include_arguments
        "$<$<BOOL:${_runtime_includes}>:-I$<JOIN:${_runtime_includes},;-I>>"
        "$<$<BOOL:${_target_includes}>:-I$<JOIN:${_target_includes},;-I>>"
    )
    set(_definition_arguments
        "$<$<BOOL:${_target_definitions}>:-D$<JOIN:${_target_definitions},;-D>>"
    )
    foreach(_include IN LISTS arg_INCLUDE_DIRECTORIES)
        get_filename_component(_absolute_include "${_include}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND _include_arguments "-I${_absolute_include}")
    endforeach()

    if(arg_HEADER_INCLUDE_ROOT)
        list(APPEND _include_arguments "-I${_header_include_root}")
    endif()

    set(_base_directory "${CMAKE_CURRENT_BINARY_DIR}/reflection/${arg_TARGET}/${arg_MODULE}")

    if(arg_OUTPUT_DIRECTORY)
        get_filename_component(_generated_directory "${arg_OUTPUT_DIRECTORY}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    else()
        set(_generated_directory "${_base_directory}/$<CONFIG>")
    endif()

    set(_input_cpp "${_base_directory}/ReflectionInput.cpp")
    set(_schema_output)
    set(_schema_arguments)

    if(arg_SCHEMA_OUTPUT)
        get_filename_component(_schema_output "${arg_SCHEMA_OUTPUT}" ABSOLUTE
            BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

        if(_schema_output MATCHES "[\"\r\n]")
            message(FATAL_ERROR "Unsupported schema output path: ${_schema_output}")
        endif()

        list(APPEND _schema_arguments --schema-output "${_schema_output}")
    endif()

    set(_generated_cpp "${_generated_directory}/${arg_MODULE}.gen.cpp")
    set(_generated_header "${_generated_directory}/${arg_MODULE}.gen.h")
    set(_depfile "${_generated_directory}/${arg_MODULE}.gen.d")
    set(_metadata_json "${_generated_directory}/${arg_MODULE}.gen.metadata.json")
    set(_log_file "${_generated_directory}/${arg_MODULE}.gen.log")
    set(_runner_script "${_base_directory}/RunReflectionGenerator.cmake")

    set(_runner_content [===[
set(_cmd)
set(_found_separator FALSE)
math(EXPR _last_index "${CMAKE_ARGC} - 1")
foreach(_i RANGE 0 ${_last_index})
    set(_arg "${CMAKE_ARGV${_i}}")
    if(_found_separator)
        string(REPLACE ";" "\\;" _arg_escaped "${_arg}")
        list(APPEND _cmd "${_arg_escaped}")
    elseif(_arg STREQUAL "--")
        set(_found_separator TRUE)
    endif()
endforeach()

if(NOT _cmd)
    message(FATAL_ERROR "[Reflection] No generator command provided for module '${MODULE_NAME}'.")
endif()

execute_process(
    COMMAND ${_cmd}
    RESULT_VARIABLE _exit_code
    OUTPUT_FILE "${LOG_FILE}"
    ERROR_FILE "${LOG_FILE}"
)

if(NOT _exit_code STREQUAL "0")
    file(TO_NATIVE_PATH "${LOG_FILE}" _native_log_file)
    message(FATAL_ERROR "[Reflection] Failed to generate '${MODULE_NAME}' (exit code: ${_exit_code}). See log: ${_native_log_file}")
endif()
]===])

    file(GENERATE OUTPUT "${_input_cpp}" CONTENT "${_input_content}")
    file(GENERATE OUTPUT "${_runner_script}" CONTENT "${_runner_content}")

    add_custom_command(
        OUTPUT "${_generated_cpp}" "${_generated_header}" "${_metadata_json}"

        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_generated_directory}"

        COMMAND "${CMAKE_COMMAND}"
            "-DLOG_FILE=${_log_file}"
            "-DMODULE_NAME=${arg_MODULE}"
            -P "${_runner_script}"
            --
            "${_generator_command}"
            --module "${arg_MODULE}"
            "--type-list-metadata=${arg_TYPE_LIST_METADATA}"
            ${_header_arguments}
            ${_registry_arguments}
            ${_schema_arguments}
            --output "${_generated_cpp}"
            --depfile "${_depfile}"
            "${_input_cpp}"
            --
            "-std=c++${arg_CXX_STANDARD}"
            "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"
            "${_definition_arguments}"
            "${_include_arguments}"
            "-resource-dir=${_resource_dir}"
            ${arg_COMPILE_OPTIONS}

        DEPENDS
            ${_generator_dependency}
            "${_input_cpp}"
            "${_runner_script}"
            ${_header_paths}
            ${_registry_dependency}

        DEPFILE "${_depfile}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generating ${arg_MODULE} reflection registration"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )

    target_sources("${arg_TARGET}" PRIVATE "${_generated_cpp}" "${_generated_header}")
    set_source_files_properties("${_generated_cpp}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    target_include_directories("${arg_TARGET}" ${arg_VISIBILITY}
        "$<BUILD_INTERFACE:${_generated_directory}>")
    if(arg_HEADER_INCLUDE_ROOT)
        target_include_directories("${arg_TARGET}" ${arg_VISIBILITY}
            "$<BUILD_INTERFACE:${_header_include_root}>")
    endif()
    target_link_libraries("${arg_TARGET}" ${arg_VISIBILITY} Reflection::Runtime)
    set_property(TARGET "${arg_TARGET}" APPEND PROPERTY
        REFLECTION_MODULES "${arg_MODULE}")
    set_property(TARGET "${arg_TARGET}" APPEND PROPERTY
        REFLECTION_METADATA_FILES "${_metadata_json}")
    if(_schema_output)
        set_property(TARGET "${arg_TARGET}" APPEND PROPERTY
            REFLECTION_SCHEMA_FILES "${_schema_output}")
    endif()

    if(arg_REGISTRY_TYPE)
        set_property(TARGET "${arg_TARGET}" PROPERTY REFLECTION_REGISTRY_OWNER "${arg_REGISTRY_TYPE}")
    endif()
endfunction()
