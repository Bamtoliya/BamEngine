include(FetchContent)

# ------------------------------------------------------------------------------
# libvterm 0.3.3 (MIT License — Paul "LeoNerd" Evans)
# VT100/xterm terminal emulator core used by Editor/Source/Terminal (Track B).
# Official release tarball bundles pre-generated encoding/*.inc & fullwidth.inc.
# ------------------------------------------------------------------------------
FetchContent_Declare(bam_libvterm
    URL      https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz
    URL_HASH SHA256=09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(bam_libvterm)

if(NOT TARGET libvterm)
    set(_libvterm_src_dir "${bam_libvterm_SOURCE_DIR}/src")
    set(_libvterm_inc_dir "${bam_libvterm_SOURCE_DIR}/include")

    # Fallback: generate encoding/*.inc from *.tbl via Python3 if absent.
    file(GLOB _libvterm_tbl_files "${_libvterm_src_dir}/encoding/*.tbl")
    foreach(_tbl_file ${_libvterm_tbl_files})
        get_filename_component(_tbl_name "${_tbl_file}" NAME_WE)
        set(_inc_file "${_libvterm_src_dir}/encoding/${_tbl_name}.inc")
        if(NOT EXISTS "${_inc_file}")
            execute_process(
                COMMAND "${Python3_EXECUTABLE}" -c
                    "import pathlib, re, sys; src = pathlib.Path(sys.argv[1]); dst = pathlib.Path(sys.argv[2]); name = src.stem; rows = []; [rows.append(f'    [0x{int(m.group(1))*16+int(m.group(2)):02x}] = 0x{m.group(3)},') for line in src.read_text(encoding='utf-8').splitlines() if (m := re.match(r'^\\s*(\\d+)/(\\d+)\\s*=\\s*U\\+([0-9A-Fa-f]+)', line))]; dst.write_text('static const struct StaticTableEncoding encoding_' + name + ' = {\\n  { &init_static_table, &decode_static_table },\\n  {\\n' + '\\n'.join(rows) + '\\n  }\\n};\\n', encoding='utf-8')"
                    "${_tbl_file}" "${_inc_file}"
                RESULT_VARIABLE _tbl_res
            )
            if(NOT _tbl_res EQUAL 0)
                message(FATAL_ERROR "Failed to generate ${_inc_file} from ${_tbl_file}")
            endif()
        endif()
    endforeach()

    add_library(libvterm STATIC
        "${_libvterm_src_dir}/encoding.c"
        "${_libvterm_src_dir}/keyboard.c"
        "${_libvterm_src_dir}/mouse.c"
        "${_libvterm_src_dir}/parser.c"
        "${_libvterm_src_dir}/pen.c"
        "${_libvterm_src_dir}/screen.c"
        "${_libvterm_src_dir}/state.c"
        "${_libvterm_src_dir}/unicode.c"
        "${_libvterm_src_dir}/vterm.c"
    )

    target_include_directories(libvterm
        PUBLIC  "${_libvterm_inc_dir}"
        PRIVATE "${_libvterm_src_dir}"
    )

    set_target_properties(libvterm PROPERTIES
        FOLDER "ThirdParty"
        UNITY_BUILD OFF
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
    )

    if(MSVC)
        target_compile_definitions(libvterm PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(libvterm PRIVATE
            /WX-
            /wd4018
            /wd4090
            /wd4100
            /wd4244
            /wd4245
            /wd4267
            /wd4389
            /wd4996
        )
    endif()
endif()
