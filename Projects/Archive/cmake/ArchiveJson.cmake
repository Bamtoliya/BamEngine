include(GNUInstallDirs)

if(NOT TARGET glaze::glaze)
    find_package(glaze CONFIG QUIET)
    if(NOT glaze_FOUND AND EXISTS "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows/share/glaze")
        list(APPEND CMAKE_PREFIX_PATH "${CMAKE_BINARY_DIR}/vcpkg_installed/x64-windows")
        find_package(glaze CONFIG REQUIRED)
    elseif(NOT glaze_FOUND)
        find_package(glaze CONFIG REQUIRED)
    endif()
endif()

if(TARGET glaze::glaze AND NOT BAMENGINE_SHIPPING)
    get_target_property(_glaze_opts glaze::glaze INTERFACE_COMPILE_OPTIONS)
    if(_glaze_opts)
        list(FILTER _glaze_opts EXCLUDE REGEX "/GL")
        set_target_properties(glaze::glaze PROPERTIES INTERFACE_COMPILE_OPTIONS "${_glaze_opts}")
    endif()
endif()

file(GLOB_RECURSE _archive_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
add_library(ArchiveJson STATIC ${_archive_sources})
add_library(Archive::Json ALIAS ArchiveJson)

target_include_directories(ArchiveJson PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

target_compile_features(ArchiveJson PUBLIC cxx_std_23)
target_link_libraries(ArchiveJson PUBLIC glaze::glaze)

set_target_properties(ArchiveJson PROPERTIES EXPORT_NAME Json)

if(MSVC)
    target_compile_options(ArchiveJson PUBLIC /utf-8)
endif()