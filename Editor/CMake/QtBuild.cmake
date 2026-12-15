find_package(Qt6 CONFIG REQUIRED COMPONENTS Widgets)

target_link_libraries(Editor PRIVATE Qt6::Widgets)
target_compile_definitions(Editor PRIVATE BAM_ENABLE_QT_EDITOR QT_NO_KEYWORDS)
set_target_properties(Editor PROPERTIES AUTOMOC OFF)

set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Application/Private/Main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Application/Private/Application.cpp"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

# Qt6 헤더는 placement new를 사용하므로 Debug PCH의 #define new 매크로와 충돌하지 않도록 PCH를 제외한다.
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtManager.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtDx12ViewportWidget.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtInputBridge.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtEditorShellWindow.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtConsoleDockWidget.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtIconProvider.cpp"
    PROPERTIES
        SKIP_UNITY_BUILD_INCLUSION ON
        SKIP_PRECOMPILE_HEADERS ON
)

if(MSVC)
    target_compile_options(Editor PRIVATE /utf-8)
endif()

# Qt6 런타임 DLL 및 platforms 플러그인 배포 (vcpkg debug/bin 분리 구조와 공식 Qt SDK 모두 무경고 지원)
function(bam_deploy_qt_runtime target_name)
    if(WIN32)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Qt6::Core>"
                "$<TARGET_FILE:Qt6::Gui>"
                "$<TARGET_FILE:Qt6::Widgets>"
                "$<TARGET_FILE_DIR:${target_name}>/"
            COMMENT "Copying Qt6 core DLLs for ${target_name}"
        )
        if(TARGET Qt6::QWindowsIntegrationPlugin)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target_name}>/platforms"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:Qt6::QWindowsIntegrationPlugin>"
                    "$<TARGET_FILE_DIR:${target_name}>/platforms/"
                COMMENT "Copying Qt6 QWindowsIntegrationPlugin for ${target_name}"
            )
        endif()
    endif()
endfunction()

bam_deploy_qt_runtime(Editor)

# Q0/Q1/Q2 스파이크 타깃: QMainWindow + 네이티브 DX12 스왑체인 + 한글 IME + QtInputBridge/ShortcutManager 검증
if(WIN32)
    add_executable(QtViewportSpike
        "${CMAKE_CURRENT_LIST_DIR}/../examples/QtViewportSpike.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtDx12ViewportWidget.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtInputBridge.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Shortcut/Private/ShortcutManager.cpp"
    )
    target_include_directories(QtViewportSpike PRIVATE
        ${EDITOR_PUBLIC_INCLUDE_DIRS}
        "${EDITOR_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/ThirdParty"
    )
    target_link_libraries(QtViewportSpike PRIVATE BamEngine Qt6::Widgets imgui::imgui)
    target_compile_definitions(QtViewportSpike PRIVATE BAM_ENABLE_QT_EDITOR QT_NO_KEYWORDS NOMINMAX)
    set_target_properties(QtViewportSpike PROPERTIES
        AUTOMOC OFF
        UNITY_BUILD OFF
        FOLDER "Spikes"
    )
    if(MSVC)
        target_compile_options(QtViewportSpike PRIVATE /utf-8)
    endif()
    bam_deploy_qt_runtime(QtViewportSpike)

    # Q2 헤드리스 입력 브리지 + ShortcutManager 회귀 테스트
    add_executable(QtInputBridgeCheck
        "${CMAKE_CURRENT_LIST_DIR}/../examples/QtInputBridgeCheck.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtInputBridge.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Shortcut/Private/ShortcutManager.cpp"
    )
    target_include_directories(QtInputBridgeCheck PRIVATE
        ${EDITOR_PUBLIC_INCLUDE_DIRS}
        "${EDITOR_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/ThirdParty"
    )
    target_link_libraries(QtInputBridgeCheck PRIVATE BamEngine Qt6::Widgets imgui::imgui)
    target_compile_definitions(QtInputBridgeCheck PRIVATE BAM_ENABLE_QT_EDITOR QT_NO_KEYWORDS NOMINMAX)
    set_target_properties(QtInputBridgeCheck PROPERTIES
        AUTOMOC OFF
        UNITY_BUILD OFF
        FOLDER "Checks"
    )
    if(MSVC)
        target_compile_options(QtInputBridgeCheck PRIVATE /utf-8)
    endif()
    bam_deploy_qt_runtime(QtInputBridgeCheck)

    # Q3 하이브리드 셸 메뉴·단축키 힌트·레이아웃 저장/복원 회귀 테스트
    add_executable(QtShellCheck
        "${CMAKE_CURRENT_LIST_DIR}/../examples/QtShellCheck.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtEditorShellWindow.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtConsoleDockWidget.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtIconProvider.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Shortcut/Private/ShortcutManager.cpp"
    )
    target_include_directories(QtShellCheck PRIVATE
        ${EDITOR_PUBLIC_INCLUDE_DIRS}
        "${EDITOR_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/ThirdParty"
    )
    target_link_libraries(QtShellCheck PRIVATE BamEngine Qt6::Widgets imgui::imgui)
    target_compile_definitions(QtShellCheck PRIVATE BAM_ENABLE_QT_EDITOR QT_NO_KEYWORDS NOMINMAX)
    set_target_properties(QtShellCheck PROPERTIES
        AUTOMOC OFF
        UNITY_BUILD OFF
        FOLDER "Checks"
    )
    if(MSVC)
        target_compile_options(QtShellCheck PRIVATE /utf-8)
    endif()
    bam_deploy_qt_runtime(QtShellCheck)

    # Q4-1 Console 도킹 패널 회귀 테스트 (중복 접기·레벨/소스/한글 검색 필터·링 버퍼)
    add_executable(QtConsoleDockCheck
        "${CMAKE_CURRENT_LIST_DIR}/../examples/QtConsoleDockCheck.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtConsoleDockWidget.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/../Source/Qt/Private/QtIconProvider.cpp"
    )
    target_include_directories(QtConsoleDockCheck PRIVATE
        ${EDITOR_PUBLIC_INCLUDE_DIRS}
        "${EDITOR_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/ThirdParty"
    )
    target_link_libraries(QtConsoleDockCheck PRIVATE BamEngine Qt6::Widgets)
    target_compile_definitions(QtConsoleDockCheck PRIVATE BAM_ENABLE_QT_EDITOR QT_NO_KEYWORDS NOMINMAX)
    set_target_properties(QtConsoleDockCheck PROPERTIES
        AUTOMOC OFF
        UNITY_BUILD OFF
        FOLDER "Checks"
    )
    if(MSVC)
        target_compile_options(QtConsoleDockCheck PRIVATE /utf-8)
    endif()
    bam_deploy_qt_runtime(QtConsoleDockCheck)

    if(BUILD_TESTING)
        add_test(NAME QtInputBridgeCheck COMMAND QtInputBridgeCheck)
        add_test(NAME QtShellCheck COMMAND QtShellCheck)
        add_test(NAME QtConsoleDockCheck COMMAND QtConsoleDockCheck)
    endif()
endif()
