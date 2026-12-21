project(Editor)

# ==============================================================================
# 1. CMake Modules & Dependencies
# ==============================================================================
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/CMake")

# 외부 라이브러리 및 Python 로드
include(Dependencies)
include(NodeEditor)
include(LibVTerm)

# ==============================================================================
# 2. Source Files & Directories Setup
# ==============================================================================
set(EDITOR_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source")

# 모든 소스 파일 스캔
file(GLOB_RECURSE EDITOR_HEADERS CONFIGURE_DEPENDS "${EDITOR_SOURCE_DIR}/*.h")
file(GLOB_RECURSE EDITOR_SOURCES CONFIGURE_DEPENDS "${EDITOR_SOURCE_DIR}/*.cpp")
file(GLOB_RECURSE EDITOR_INLINE CONFIGURE_DEPENDS "${EDITOR_SOURCE_DIR}/*.inl")
list(FILTER EDITOR_SOURCES EXCLUDE REGEX ".*/ImGui/(ConsolePanel|MetricsPanel|NetworkProfilerPanel|AssetReferencePanel)/Private/.*\\.cpp$")
list(APPEND EDITOR_SOURCES "${EDITOR_SOURCE_DIR}/ImGui/MetricsPanel/Private/PerfCaptureRecorder.cpp")
include(AssetTools)
list(REMOVE_ITEM EDITOR_SOURCES ${EDITOR_ASSET_TOOLS_SOURCES})

# 소스 목록 취합 및 IDE 트리 구조 생성
list(APPEND EDITOR_SOURCES ${EDITOR_INLINE})
source_group(TREE "${EDITOR_SOURCE_DIR}" FILES ${EDITOR_HEADERS} ${EDITOR_SOURCES})

# Public 인클루드 디렉토리 추출
set(EDITOR_PUBLIC_INCLUDE_DIRS "")
foreach(FILE_PATH ${EDITOR_HEADERS} ${EDITOR_INLINE})
    get_filename_component(DIR_PATH "${FILE_PATH}" DIRECTORY)
    if(DIR_PATH MATCHES "/Public$")
        list(APPEND EDITOR_PUBLIC_INCLUDE_DIRS "${DIR_PATH}")
    endif()
endforeach()

if(EDITOR_PUBLIC_INCLUDE_DIRS)
    list(REMOVE_DUPLICATES EDITOR_PUBLIC_INCLUDE_DIRS)
endif()

# ==============================================================================
# 3. Main Target Creation
# ==============================================================================
add_executable(Editor
    ${EDITOR_HEADERS}
    ${EDITOR_SOURCES}
)

target_compile_definitions(Editor PRIVATE NOMINMAX IMGUI_ENABLE_FREETYPE)

if(WIN32)
    target_compile_definitions(Editor PRIVATE "BAM_EDITOR_CMAKE_COMMAND=L\"${CMAKE_COMMAND}\"")
    target_compile_definitions(Editor PRIVATE "BAM_EDITOR_CMAKE_VERSION=\"${CMAKE_VERSION}\"")
    target_link_libraries(Editor PRIVATE bcrypt ws2_32)
    if(CMAKE_GENERATOR MATCHES "^Visual Studio")
        target_compile_definitions(Editor PRIVATE BAM_EDITOR_MSBUILD)
    endif()
endif()

add_subdirectory(Plugins)

# ==============================================================================
# 4. Target Properties & Compilation Settings
# ==============================================================================
set_source_files_properties(
    "${EDITOR_SOURCE_DIR}/Document/Private/EditorSceneRetirement.cpp"
    "${EDITOR_SOURCE_DIR}/Project/Private/ProjectStartupScene.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/EditorSceneLoader.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/EditorStyleArchive.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerAssets.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerDocuments.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerStyle.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerPanels.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerLayout.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ImGuiManagerResourceEditors.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/ResourceEditorTarget.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/Private/MissingResourceRecovery.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeService.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeServiceHelpers.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeSceneCommands.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeViewportCommands.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeRuntimeCommands.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeTelemetry.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeAssetImport.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserPanel.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserFileOperations.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserDeleteAndClipboard.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserGridView.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserGridItem.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Private/ContentBrowserGridItemActions.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/InspectorPanel.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/InspectorPanelProperties.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/ReflectionPropertyDrawer.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerWidgets.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerValues.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerContainers.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ResourceEditor/Private/MaterialEditor.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ResourceEditor/Private/MaterialEditorParams.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ResourceEditor/Private/MaterialEditorDocument.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ResourceEditor/Private/MaterialEditorCanvas.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ResourceEditor/Private/MaterialEditorCanvasInteraction.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/TimelinePanel/Private/AnimationTimelinePanel.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/TimelinePanel/Private/AnimationTimelineUI.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/TimelinePanel/Private/AnimationTimelineTracks.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/MetricsPanel/Private/PerfCaptureRecorder.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/TerminalPanel/Private/TerminalPanel.cpp"
    "${EDITOR_SOURCE_DIR}/ImGui/ConsoleOverlay/Private/ConsoleOverlay.cpp"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

set_source_files_properties(
    "${EDITOR_SOURCE_DIR}/AssetManager/Private/StbImageImpl.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeProtocol.cpp"
    "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeServer.cpp"
    "${EDITOR_SOURCE_DIR}/Terminal/Private/TerminalBuffer.cpp"
    "${EDITOR_SOURCE_DIR}/Terminal/Private/TerminalSession.cpp"
    "${EDITOR_SOURCE_DIR}/Terminal/Private/Platform/Win32/ConPtyBackend.cpp"
    PROPERTIES
        SKIP_UNITY_BUILD_INCLUSION ON
        SKIP_PRECOMPILE_HEADERS ON
)

set_target_properties(Editor PROPERTIES
    FOLDER "Applications"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(Editor PRIVATE
        /Zc:preprocessor
        /utf-8
        /MP
        /bigobj
    )
    target_link_options(Editor PRIVATE
        $<$<CONFIG:Debug>:/INCREMENTAL>
        /STACK:8388608
    )
endif()

# ==============================================================================
# 5. Target Includes & Linking
# ==============================================================================
target_precompile_headers(Editor PRIVATE "${EDITOR_SOURCE_DIR}/Editor_Includes.h")

target_include_directories(Editor
    PUBLIC
        ${EDITOR_PUBLIC_INCLUDE_DIRS}
    PRIVATE
        ${EDITOR_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/ThirdParty/
)

target_link_libraries(Editor
    PRIVATE
        BamEngine
        BamAssetTools
        BamTools::ModelConverter
        TextureConverter
        imgui::imgui
        Freetype::Freetype
        imgui-node-editor
        libvterm
        imguizmo::imguizmo
        assimp::assimp
        efsw::efsw
)

# ==============================================================================
# 6. Custom Build Steps & Checks
# ==============================================================================
include(ReflectionBuild)
include(LocalizationBuild)

add_dependencies(Editor GenerateLocalization)
add_dependencies(Editor GameModule)
add_dependencies(Editor BamAssetWorker)

if(BAMENGINE_BUILD_REFLECTION_CHECK)
    include(Checks)
endif()


if(BAM_ENABLE_QT_EDITOR)
    include(QtBuild)
endif()
