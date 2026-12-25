add_executable(AssetReferenceCheck examples/AssetReferenceCheck.cpp
    Source/AssetManager/Private/AssetReferenceValidator.cpp Source/AssetManager/Private/AssetReferenceMove.cpp
    Source/AssetManager/Private/AssetPathRelocation.cpp
    Source/ImGui/ContentBrowserPanel/Private/ContentBrowserRenameRules.cpp)
target_include_directories(AssetReferenceCheck PRIVATE "${EDITOR_SOURCE_DIR}/AssetManager/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/ContentBrowserPanel/Public")
target_link_libraries(AssetReferenceCheck PRIVATE BamEngine)
set_target_properties(AssetReferenceCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(AssetReferenceCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME AssetReferenceCheck COMMAND AssetReferenceCheck)
endif()

add_executable(AssetIdentityMetadataCheck examples/AssetIdentityMetadataCheck.cpp
    Source/AssetManager/Private/AssetIdentityMetadata.cpp Source/AssetManager/Private/AssetIdentityMetadataFile.cpp
    Source/AssetManager/Private/AssetIdentityIndex.cpp)
target_include_directories(AssetIdentityMetadataCheck PRIVATE "${EDITOR_SOURCE_DIR}/AssetManager/Public")
target_link_libraries(AssetIdentityMetadataCheck PRIVATE BamEngine)
set_target_properties(AssetIdentityMetadataCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(AssetIdentityMetadataCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME AssetIdentityMetadataCheck COMMAND AssetIdentityMetadataCheck)
endif()

add_executable(EditorAssetIdResolverCheck examples/EditorAssetIdResolverCheck.cpp
    Source/Project/Private/ProjectStartupScene.cpp
    Source/AssetManager/Private/EditorAssetIdResolver.cpp
    Source/AssetManager/Private/AssetIdentityMetadata.cpp Source/AssetManager/Private/AssetIdentityMetadataFile.cpp
    Source/AssetManager/Private/AssetIdentityIndex.cpp)
target_include_directories(EditorAssetIdResolverCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/Project/Public"
    "${EDITOR_SOURCE_DIR}/AssetManager/Public" "${EDITOR_SOURCE_DIR}/AssetManager/Private")
target_link_libraries(EditorAssetIdResolverCheck PRIVATE BamEngine)
set_target_properties(EditorAssetIdResolverCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EditorAssetIdResolverCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME EditorAssetIdResolverCheck COMMAND EditorAssetIdResolverCheck)
endif()

if(WIN32)
    add_executable(PanelPluginGeneratorCheck examples/PanelPluginGeneratorCheck.cpp
        Source/Plugin/Private/PanelPluginGenerator.cpp Source/Plugin/Private/PluginDiscovery.cpp
        Source/HotReload/Private/PluginModule.cpp)
    if(BAMENGINE_WITH_EDITOR_AUTOMATION)
        target_sources(PanelPluginGeneratorCheck PRIVATE
            "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeProtocol.cpp"
            "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeCommandRegistry.cpp")
        target_include_directories(PanelPluginGeneratorCheck PRIVATE
            "${EDITOR_SOURCE_DIR}/Automation/Public")
        target_compile_definitions(PanelPluginGeneratorCheck PRIVATE BAM_WITH_EDITOR_AUTOMATION=1)
        set_source_files_properties(
            "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeProtocol.cpp"
            "${EDITOR_SOURCE_DIR}/Automation/Private/EditorBridgeCommandRegistry.cpp"
            PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    else()
        target_compile_definitions(PanelPluginGeneratorCheck PRIVATE BAM_WITH_EDITOR_AUTOMATION=0)
    endif()
    target_include_directories(PanelPluginGeneratorCheck PRIVATE ${EDITOR_PUBLIC_INCLUDE_DIRS}
        "${EDITOR_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/ThirdParty")
    target_link_libraries(PanelPluginGeneratorCheck PRIVATE BamEngine bcrypt)
    target_precompile_headers(PanelPluginGeneratorCheck PRIVATE
        "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
    target_compile_definitions(PanelPluginGeneratorCheck PRIVATE NOMINMAX)
    set_target_properties(PanelPluginGeneratorCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
    if(MSVC)
        target_compile_options(PanelPluginGeneratorCheck PRIVATE /utf-8)
    endif()
    if(BUILD_TESTING)
        add_test(NAME PanelPluginGeneratorCheck COMMAND PanelPluginGeneratorCheck)
    endif()
endif()

add_executable(TransformEditorCheck
    examples/TransformEditorCheck.cpp Source/ImGui/InspectorPanel/Private/TransformPropertyEditor.cpp
)

target_include_directories(TransformEditorCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Public")
target_link_libraries(TransformEditorCheck PRIVATE BamEngine)

add_executable(TransformInheritanceCheck examples/TransformInheritanceCheck.cpp
    Source/AssetManager/Private/AssetPathRelocation.cpp
    Source/ImGui/InspectorPanel/Private/TransformPropertyEditor.cpp
    Source/Command/Private/CommandHistory.cpp Source/Command/Private/SceneEditHistory.cpp
    Source/Command/Private/PropertyDiffTransaction.cpp)
target_include_directories(TransformInheritanceCheck PRIVATE "${EDITOR_SOURCE_DIR}/Command/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Public" ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/ThirdParty")
target_link_libraries(TransformInheritanceCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(TransformInheritanceCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(TransformInheritanceCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(EditorHistoryCheck examples/EditorHistoryCheck.cpp
    Source/ImGui/Private/ResourceEditorTarget.cpp
    Source/Document/Private/EditorSceneSnapshot.cpp
    Source/Document/Private/EditorSceneRetirement.cpp
    Source/AssetManager/Private/AssetPathRelocation.cpp
    Source/Document/Private/SceneDocument.cpp
    Source/Command/Private/CommandHistory.cpp
    Source/Command/Private/SceneEditHistory.cpp
    Source/Command/Private/PropertyDiffTransaction.cpp
    Source/Document/Private/EditorDocumentManager.cpp
    Source/Document/Private/EditorDocumentController.cpp)

target_include_directories(EditorHistoryCheck PRIVATE
    ${EDITOR_PUBLIC_INCLUDE_DIRS} "${EDITOR_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/ThirdParty"
    "${EDITOR_SOURCE_DIR}/Command/Public"
    "${EDITOR_SOURCE_DIR}/Document/Public"
    "${EDITOR_SOURCE_DIR}/FileDialog/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/InspectorPanel/Public")
target_link_libraries(EditorHistoryCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(EditorHistoryCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(EditorHistoryCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(PickingMathCheck examples/PickingMathCheck.cpp)
target_include_directories(PickingMathCheck PRIVATE "${EDITOR_SOURCE_DIR}/Selection/Public")
target_link_libraries(PickingMathCheck PRIVATE BamEngine)
set_target_properties(PickingMathCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(PickingBVHBenchmark examples/PickingBVHBenchmark.cpp)
target_link_libraries(PickingBVHBenchmark PRIVATE BamEngine)
set_target_properties(PickingBVHBenchmark PROPERTIES UNITY_BUILD OFF FOLDER "Benchmarks")

add_executable(CanvasViewCheck examples/CanvasViewCheck.cpp)
target_include_directories(CanvasViewCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/ViewportPanel/Public")
target_link_libraries(CanvasViewCheck PRIVATE BamEngine)
set_target_properties(CanvasViewCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(GraphLayoutCheck examples/GraphLayoutCheck.cpp)
target_include_directories(GraphLayoutCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/GraphCommon/Public")
target_link_libraries(GraphLayoutCheck PRIVATE BamEngine)
set_target_properties(GraphLayoutCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(GraphPaletteCheck examples/GraphPaletteCheck.cpp)
target_include_directories(GraphPaletteCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/GraphPanel/Public")
target_link_libraries(GraphPaletteCheck PRIVATE BamEngine)
set_target_properties(GraphPaletteCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(GraphMessageLocalizationCheck examples/GraphMessageLocalizationCheck.cpp)
target_include_directories(GraphMessageLocalizationCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/GraphPanel/Public")
target_link_libraries(GraphMessageLocalizationCheck PRIVATE BamEngine)
add_dependencies(GraphMessageLocalizationCheck GenerateLocalization)
set_target_properties(GraphMessageLocalizationCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(ShortcutManagerCheck
    examples/ShortcutManagerCheck.cpp
    Source/Shortcut/Private/ShortcutManager.cpp
)
target_include_directories(ShortcutManagerCheck PRIVATE ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}" "${CMAKE_SOURCE_DIR}/ThirdParty")
target_link_libraries(ShortcutManagerCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(ShortcutManagerCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(ShortcutManagerCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(MainMenuBarLayoutCheck examples/MainMenuBarLayoutCheck.cpp)
target_include_directories(MainMenuBarLayoutCheck PRIVATE "${EDITOR_SOURCE_DIR}/ImGui/ToolBar/Public" "${EDITOR_SOURCE_DIR}")
target_link_libraries(MainMenuBarLayoutCheck PRIVATE BamEngine imgui::imgui)
set_target_properties(MainMenuBarLayoutCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(HierarchyEditorCheck examples/HierarchyEditorCheck.cpp
    Source/ImGui/HierarchyPanel/Private/EntityHierarchyView.cpp
    Source/ImGui/Private/EditorUI.cpp
    Source/Shortcut/Private/ShortcutManager.cpp
    Source/Selection/Private/SelectionManager.cpp
)
target_include_directories(HierarchyEditorCheck PRIVATE
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(HierarchyEditorCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(HierarchyEditorCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(HierarchyEditorCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
add_executable(ReflectionInspectorCheck examples/ReflectionInspectorCheck.cpp
    Source/ImGui/InspectorPanel/Private/ReflectionPropertyDrawer.cpp
    Source/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerWidgets.cpp
    Source/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerValues.cpp
    Source/ImGui/InspectorPanel/Private/ReflectionPropertyDrawerContainers.cpp
    Source/ImGui/Private/ResourceFieldThumbnail.cpp
    Source/ImGui/Private/AssetPathPicker.cpp
    Source/ImGui/Private/AssetPickerRegistry.cpp
    Source/ImGui/Private/CurveCanvasWidget.cpp
    Source/ImGui/Private/EditorUI.cpp
    Source/ImGui/Private/PickerAssetCatalog.cpp
    Source/Notification/Private/NotificationManager.cpp)
target_include_directories(ReflectionInspectorCheck PRIVATE
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(ReflectionInspectorCheck PRIVATE BamEngine imgui::imgui)
if(WIN32)
    target_link_libraries(ReflectionInspectorCheck PRIVATE gdi32)
endif()
add_dependencies(ReflectionInspectorCheck GenerateLocalization)
target_precompile_headers(ReflectionInspectorCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(ReflectionInspectorCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
set_target_properties(TransformEditorCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BUILD_TESTING)
    add_test(NAME MainMenuBarLayoutCheck COMMAND MainMenuBarLayoutCheck)
    set_tests_properties(MainMenuBarLayoutCheck PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME ShortcutManagerCheck COMMAND ShortcutManagerCheck)
    add_test(NAME GraphMessageLocalizationCheck COMMAND GraphMessageLocalizationCheck)
    set_tests_properties(GraphMessageLocalizationCheck PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_test(NAME TransformInheritanceCheck COMMAND TransformInheritanceCheck)
    add_test(NAME GraphPaletteCheck COMMAND GraphPaletteCheck)
    add_test(NAME GraphLayoutCheck COMMAND GraphLayoutCheck)
    add_test(NAME EditorHistoryCheck COMMAND EditorHistoryCheck)
    add_test(NAME CanvasViewCheck COMMAND CanvasViewCheck)
    add_test(NAME HierarchyEditorCheck COMMAND HierarchyEditorCheck)
    add_test(NAME PickingMathCheck COMMAND PickingMathCheck)
    add_test(NAME TransformEditorCheck COMMAND TransformEditorCheck)
    add_test(NAME ReflectionInspectorCheck COMMAND ReflectionInspectorCheck)
    set_tests_properties(ReflectionInspectorCheck PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

if(MSVC)
    target_compile_options(MainMenuBarLayoutCheck PRIVATE /utf-8)
    target_compile_options(ShortcutManagerCheck PRIVATE /utf-8)
    target_compile_options(GraphMessageLocalizationCheck PRIVATE /utf-8)
    target_compile_options(TransformInheritanceCheck PRIVATE /utf-8)
    target_compile_options(GraphPaletteCheck PRIVATE /utf-8)
    target_compile_options(EditorHistoryCheck PRIVATE /utf-8)
    target_compile_options(CanvasViewCheck PRIVATE /utf-8)
    target_compile_options(HierarchyEditorCheck PRIVATE /utf-8)
    target_compile_options(PickingMathCheck PRIVATE /utf-8)
    target_compile_options(TransformEditorCheck PRIVATE /utf-8)
    target_compile_options(ReflectionInspectorCheck PRIVATE /utf-8)
endif()

add_executable(EditorSettingsCheck examples/EditorSettingsCheck.cpp)

target_include_directories(EditorSettingsCheck PRIVATE
    "${EDITOR_SOURCE_DIR}"
    "${EDITOR_SOURCE_DIR}/Settings/Public"
)

target_link_libraries(EditorSettingsCheck PRIVATE BamEngine)
set_target_properties(EditorSettingsCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

reflection_generate(
    TARGET EditorSettingsCheck
    MODULE BamEditorSettingsCheck
    CXX_STANDARD 23
    HEADERS "${EDITOR_SOURCE_DIR}/Settings/Public/EditorSettings.h"
    HEADER_INCLUDE_ROOT "${EDITOR_SOURCE_DIR}"
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Generated/SettingsCheck/$<CONFIG>"
    VISIBILITY PRIVATE
)

if(MSVC)
    target_compile_options(EditorSettingsCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()

if(BUILD_TESTING)
    add_test(NAME EditorSettingsCheck COMMAND EditorSettingsCheck
        "${CMAKE_CURRENT_BINARY_DIR}/editor-settings-check")
endif()


add_executable(SpriteSlicingCheck
    examples/SpriteSlicingCheck.cpp
    Source/AssetManager/Private/SpriteSlicingService.cpp
    Source/AssetManager/Private/StbImageImpl.cpp
)
target_include_directories(SpriteSlicingCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/AssetManager/Public"
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(SpriteSlicingCheck PRIVATE BamEngine)
target_precompile_headers(SpriteSlicingCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(SpriteSlicingCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(SpriteSlicingCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME SpriteSlicingCheck COMMAND SpriteSlicingCheck)
    set_tests_properties(SpriteSlicingCheck PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

# ------------------------------------------------------------------------------
# EditorUICheck: 공용 위젯(EditorUI) 4대 불변 계약 검증
# ------------------------------------------------------------------------------
add_executable(EditorUICheck
    examples/EditorUICheck.cpp
    Source/ImGui/Private/EditorStyleArchive.cpp
    Source/ImGui/Private/EditorUI.cpp
    Source/ImGui/RingMenu/Private/RingMenuConfig.cpp
)
target_include_directories(EditorUICheck PRIVATE
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(EditorUICheck PRIVATE BamEngine imgui::imgui)
add_dependencies(EditorUICheck GenerateLocalization)
target_precompile_headers(EditorUICheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h"
)
set_target_properties(EditorUICheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EditorUICheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME EditorUICheck COMMAND EditorUICheck)
    set_tests_properties(EditorUICheck PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
endif()

# AssetOutputRedirectCheck: 읽기 전용 원본의 출력 폴더 재지정 경로 계산 검사
add_executable(AssetOutputRedirectCheck examples/AssetOutputRedirectCheck.cpp Source/AssetManager/Private/AssetOutputRedirect.cpp)
target_include_directories(AssetOutputRedirectCheck PRIVATE "${EDITOR_SOURCE_DIR}/AssetManager/Public")
target_link_libraries(AssetOutputRedirectCheck PRIVATE BamEngine)
set_target_properties(AssetOutputRedirectCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(AssetOutputRedirectCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME AssetOutputRedirectCheck COMMAND AssetOutputRedirectCheck)
endif()

# TextureMapRoleCheck: 파일 이름 접미사 → 텍스처 역할 판정 검사
add_executable(TextureMapRoleCheck examples/TextureMapRoleCheck.cpp Source/AssetManager/Importer/Private/TextureMapRole.cpp)
target_include_directories(TextureMapRoleCheck PRIVATE "${EDITOR_SOURCE_DIR}/AssetManager/Importer/Public")
target_link_libraries(TextureMapRoleCheck PRIVATE BamCoreString)
set_target_properties(TextureMapRoleCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(TextureMapRoleCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME TextureMapRoleCheck COMMAND TextureMapRoleCheck)
endif()

# CommandPaletteCheck: FP-31 명령 팔레트 검색·랭킹·MRU·외부 명령 수명 검사
add_executable(CommandPaletteCheck examples/CommandPaletteCheck.cpp Source/Shortcut/Private/CommandPaletteIndex.cpp)
target_include_directories(CommandPaletteCheck PRIVATE "${EDITOR_SOURCE_DIR}/Shortcut/Public")
target_link_libraries(CommandPaletteCheck PRIVATE BamCoreString)
set_target_properties(CommandPaletteCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(CommandPaletteCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME CommandPaletteCheck COMMAND CommandPaletteCheck)
endif()

# ComponentPresetCheck: FP-34 컴포넌트 프리셋 캡처·Diff·선택 적용·Undo/Redo·비전파 검사
add_executable(ComponentPresetCheck
    examples/ComponentPresetCheck.cpp
    Source/AssetManager/Private/ComponentPresetService.cpp
    Source/AssetManager/Private/AssetPathRelocation.cpp
    Source/Command/Private/CommandHistory.cpp
    Source/Command/Private/SceneEditHistory.cpp
    Source/Command/Private/PropertyDiffTransaction.cpp)
target_include_directories(ComponentPresetCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/AssetManager/Public"
    "${EDITOR_SOURCE_DIR}/Command/Public"
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty")
target_link_libraries(ComponentPresetCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(ComponentPresetCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(ComponentPresetCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(ComponentPresetCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME ComponentPresetCheck COMMAND ComponentPresetCheck)
endif()

# GameTemplateCheck: FP-41 장르별 게임 템플릿 생성·검증·한글 경로·비전파·씬 재로드 검사
add_executable(GameTemplateCheck
    examples/GameTemplateCheck.cpp
    Source/Project/Private/GameTemplateService.cpp
    Source/AssetManager/Private/ComponentPresetService.cpp
    Source/ImGui/Private/EditorLayoutPreset.cpp)
target_include_directories(GameTemplateCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/Project/Public"
    "${EDITOR_SOURCE_DIR}/AssetManager/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/Public"
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty")
target_link_libraries(GameTemplateCheck PRIVATE BamEngine)
target_precompile_headers(GameTemplateCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(GameTemplateCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(GameTemplateCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME GameTemplateCheck COMMAND GameTemplateCheck)
endif()

if(WIN32 AND BAMENGINE_WITH_EDITOR_AUTOMATION)
    add_executable(EditorBridgeCheck
        examples/EditorBridgeCheck.cpp
        Source/Automation/Private/EditorBridgeProtocol.cpp
        Source/Automation/Private/EditorBridgeServer.cpp
        Source/Automation/Private/EditorBridgeCommandRegistry.cpp)
    target_include_directories(EditorBridgeCheck PRIVATE
        "${EDITOR_SOURCE_DIR}/Automation/Public")
    target_link_libraries(EditorBridgeCheck PRIVATE BamEngine bcrypt ws2_32)
    target_compile_definitions(EditorBridgeCheck PRIVATE NOMINMAX)
    set_target_properties(EditorBridgeCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
    if(MSVC)
        target_compile_options(EditorBridgeCheck PRIVATE /utf-8)
    endif()
    if(BUILD_TESTING)
        add_test(NAME EditorBridgeCheck COMMAND EditorBridgeCheck)
    endif()
endif()

add_executable(TerminalBufferCheck
    examples/TerminalBufferCheck.cpp
    Source/Terminal/Private/TerminalBuffer.cpp)
target_include_directories(TerminalBufferCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/Terminal/Public")
target_link_libraries(TerminalBufferCheck PRIVATE libvterm)
set_target_properties(TerminalBufferCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(TerminalBufferCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME TerminalBufferCheck COMMAND TerminalBufferCheck)
endif()

if(WIN32)
    add_executable(ConPtySessionCheck
        examples/ConPtySessionCheck.cpp
        Source/Terminal/Private/TerminalBuffer.cpp
        Source/Terminal/Private/TerminalSession.cpp
        Source/Terminal/Private/Platform/Win32/ConPtyBackend.cpp)
    target_include_directories(ConPtySessionCheck PRIVATE
        "${EDITOR_SOURCE_DIR}/Terminal/Public")
    target_link_libraries(ConPtySessionCheck PRIVATE libvterm)
    target_compile_definitions(ConPtySessionCheck PRIVATE NOMINMAX)
    set_target_properties(ConPtySessionCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
    if(MSVC)
        target_compile_options(ConPtySessionCheck PRIVATE /utf-8)
    endif()
    if(BUILD_TESTING)
        add_test(NAME ConPtySessionCheck COMMAND ConPtySessionCheck)
        set_tests_properties(ConPtySessionCheck PROPERTIES TIMEOUT 30)
    endif()
endif()

# TextureArrayBuilderCheck: AF-48 Texture2DArray 저작기 안정 ID·유효성 진단·매니페스트 JSON 왕복 검사
add_executable(TextureArrayBuilderCheck
    examples/TextureArrayBuilderCheck.cpp
    Source/AssetManager/Private/TextureArrayBuilder.cpp
)
target_include_directories(TextureArrayBuilderCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/AssetManager/Public"
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(TextureArrayBuilderCheck PRIVATE BamEngine)
target_precompile_headers(TextureArrayBuilderCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(TextureArrayBuilderCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(TextureArrayBuilderCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME TextureArrayBuilderCheck COMMAND TextureArrayBuilderCheck)
endif()

# EditorHistoryPerfCheck: Phase 2-B PropertyDiff p95 latency, memory reduction & Prefab override diff check
add_executable(EditorHistoryPerfCheck
    examples/EditorHistoryPerfCheck.cpp
    Source/Command/Private/CommandHistory.cpp
    Source/Command/Private/SceneEditHistory.cpp
    Source/Command/Private/PropertyDiffTransaction.cpp
    Source/ImGui/PrefabEditor/Private/PrefabOverrideDiff.cpp
    Source/AssetManager/Private/AssetPathRelocation.cpp
)
target_include_directories(EditorHistoryPerfCheck PRIVATE
    ${EDITOR_PUBLIC_INCLUDE_DIRS}
    "${EDITOR_SOURCE_DIR}/Command/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/PrefabEditor/Public"
    "${EDITOR_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(EditorHistoryPerfCheck PRIVATE BamEngine imgui::imgui)
target_precompile_headers(EditorHistoryPerfCheck PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Source/Core/Public/Engine_Includes.h")
set_target_properties(EditorHistoryPerfCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EditorHistoryPerfCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME EditorHistoryPerfCheck COMMAND EditorHistoryPerfCheck)
endif()

# EditorViewModelCheck: Phase 2-C 5 headless ViewModel CTest suites (zero ImGui / GPU dependency)
add_executable(EditorViewModelCheck
    examples/EditorViewModelCheck.cpp
    Source/ViewModel/Private/ContentBrowserViewModel.cpp
    Source/ViewModel/Private/PropertyWidgetRegistry.cpp
    Source/ViewModel/Private/InspectorViewModel.cpp
    Source/ViewModel/Private/MaterialEditorViewModel.cpp
    Source/ViewModel/Private/AnimationTimelineViewModel.cpp
    Source/ViewModel/Private/EditorBridgeViewModel.cpp
)
target_include_directories(EditorViewModelCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/ViewModel/Public"
)
set_target_properties(EditorViewModelCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EditorViewModelCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME ContentBrowserViewModelCheck COMMAND EditorViewModelCheck content_browser)
    add_test(NAME InspectorViewModelCheck COMMAND EditorViewModelCheck inspector)
    add_test(NAME MaterialEditorViewModelCheck COMMAND EditorViewModelCheck material_editor)
    add_test(NAME AnimationTimelineViewModelCheck COMMAND EditorViewModelCheck animation_timeline)
    add_test(NAME EditorBridgeViewModelCheck COMMAND EditorViewModelCheck editor_bridge)
endif()

# EditorDiagnosticsToolsCheck: Phase 2-D SizeMap treemap, TimelineProfiler ring buffer, GraphEditorCommon math
add_executable(EditorDiagnosticsToolsCheck examples/EditorDiagnosticsToolsCheck.cpp)
target_include_directories(EditorDiagnosticsToolsCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/ImGui/SizeMapPanel/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/ProfilerPanel/Public"
    "${EDITOR_SOURCE_DIR}/ImGui/GraphCommon/Public"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_compile_definitions(EditorDiagnosticsToolsCheck PRIVATE BAM_GRAPH_COMMON_HEADLESS)
target_link_libraries(EditorDiagnosticsToolsCheck PRIVATE BamEngine)
set_target_properties(EditorDiagnosticsToolsCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EditorDiagnosticsToolsCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME SizeMapLayoutCheck COMMAND EditorDiagnosticsToolsCheck size_map)
    add_test(NAME TimelineProfilerModelCheck COMMAND EditorDiagnosticsToolsCheck timeline_profiler)
    add_test(NAME GraphEditorCommonCheck COMMAND EditorDiagnosticsToolsCheck graph_common)
endif()

# ClientPackageHygieneCheck: v0.1 Alpha legal notice staging, debug/editor artifact leak block & personal path leak check
add_executable(ClientPackageHygieneCheck
    examples/ClientPackageHygieneCheck.cpp
    Source/Build/Private/ClientPackageHygiene.cpp
)
target_include_directories(ClientPackageHygieneCheck PRIVATE
    "${EDITOR_SOURCE_DIR}/Build/Public"
)
target_compile_definitions(ClientPackageHygieneCheck PRIVATE NOMINMAX)
set_target_properties(ClientPackageHygieneCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(ClientPackageHygieneCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME ClientPackageHygieneCheck COMMAND ClientPackageHygieneCheck)
endif()
