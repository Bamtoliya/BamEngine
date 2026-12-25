project(Engine)

# ==============================================================================
# 1. CMake Modules & Dependencies (모듈 및 종속성 세팅)
# ==============================================================================
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/CMake")

include(Dependencies)

# ==============================================================================
# 2. Source Files & Directories (소스 코드 및 경로 수집)
# ==============================================================================
set(ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source")
set(ENGINE_PCH_HEADER "${ENGINE_SOURCE_DIR}/Core/Public/Engine_Includes.h")

# Header-only Core utility interface targets for lightweight standalone targets
add_library(BamCoreString INTERFACE)
target_include_directories(BamCoreString INTERFACE "${ENGINE_SOURCE_DIR}/Core/Public")

add_library(BamCoreMath INTERFACE)
target_include_directories(BamCoreMath INTERFACE "${ENGINE_SOURCE_DIR}/Core/Public")
target_link_libraries(BamCoreMath INTERFACE glm::glm)

# 모든 파일 스캔 (GLOB_RECURSE)
file(GLOB_RECURSE ENGINE_HEADERS CONFIGURE_DEPENDS "${ENGINE_SOURCE_DIR}/*.h")
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS "${ENGINE_SOURCE_DIR}/*.cpp")
file(GLOB_RECURSE ENGINE_INLINE CONFIGURE_DEPENDS "${ENGINE_SOURCE_DIR}/*.inl")

include(ShaderReflection)
include(CoreLeaf)
include(SplineCore)
include(TimeModule)
if(BAMENGINE_WITH_AI_MODULE)
    include(AICore)
endif()
include(InputCore)
include(AudioCore)
include(AnimationCore)
include(RLBenchmarks)
set(_bamengine_need_network_core FALSE)
if(NOT EMSCRIPTEN AND (BAMENGINE_WITH_NETWORK_MODULE OR BAMENGINE_WITH_AVATAR_MODULE))
    set(_bamengine_need_network_core TRUE)
    include(NetworkCore)
endif()
set(ENGINE_DATA_TABLE_SOURCE "${ENGINE_SOURCE_DIR}/Gameplay/Private/DataTable.cpp")
set(ENGINE_DEPENDENCY_SOURCE "${ENGINE_SOURCE_DIR}/Resource/Private/ResourceDependencySnapshot.cpp")
list(REMOVE_ITEM ENGINE_SOURCES
    ${ENGINE_CORE_LEAF_SOURCES}
    ${ENGINE_SPLINE_CORE_SOURCES}
    ${ENGINE_TIME_SOURCES}
    ${ENGINE_INPUT_CORE_SOURCES}
    ${ENGINE_AUDIO_CORE_SOURCES}
    ${ENGINE_ANIMATION_CORE_SOURCES}
    ${ENGINE_RL_BENCHMARK_SOURCES}
    "${ENGINE_DEPENDENCY_SOURCE}"
    "${ENGINE_SHADER_REFLECTION_SOURCE}"
    "${ENGINE_DATA_TABLE_SOURCE}"
)
if(BAMENGINE_WITH_AI_MODULE)
    list(REMOVE_ITEM ENGINE_SOURCES ${ENGINE_AI_CORE_SOURCES})
endif()
if(_bamengine_need_network_core)
    list(REMOVE_ITEM ENGINE_SOURCES ${ENGINE_NETWORK_CORE_SOURCES})
endif()

# CSV parsing and editing use the standard library and the Engine export macro only.
add_library(EngineDataTable OBJECT "${ENGINE_DATA_TABLE_SOURCE}")
target_include_directories(EngineDataTable PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Gameplay/Public"
)
# Dependency queries operate on captured handles, without a live ResourceManager.
add_library(EngineResourceDependencies OBJECT "${ENGINE_DEPENDENCY_SOURCE}")
target_include_directories(EngineResourceDependencies PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Resource/Public"
)
target_link_libraries(EngineResourceDependencies PRIVATE glm::glm)

set(_engine_object_targets
    EngineCoreLeaf
    EngineSplineCore
    EngineTime
    EngineInputCore
    EngineAudioCore
    EngineAnimationCore
    EngineShaderReflection
    EngineDataTable
    EngineResourceDependencies
)
if(BAMENGINE_WITH_AI_MODULE)
    list(APPEND _engine_object_targets EngineAICore)
endif()
if(BAMENGINE_WITH_SIMULATION_MODULE AND NOT BAMENGINE_SHIPPING)
    list(APPEND _engine_object_targets EngineRLBenchmarks)
endif()
if(_bamengine_need_network_core)
    list(APPEND _engine_object_targets EngineNetworkCore)
endif()

foreach(object_target IN LISTS _engine_object_targets)
    set_target_properties(${object_target} PROPERTIES
        UNITY_BUILD OFF
        DISABLE_PRECOMPILE_HEADERS ON
        POSITION_INDEPENDENT_CODE ON
    )
    target_compile_definitions(${object_target} PRIVATE ENGINE_EXPORTS)
    if(MSVC)
        target_compile_options(${object_target} PRIVATE /EHsc /utf-8)
    endif()
endforeach()

option(BAMENGINE_BUILD_WGSL_SHADERS "Generate WGSL shader sidecars via Slang" OFF)

if(EMSCRIPTEN)
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Render/RHI/Platform/(DirectX12|SDLGPU|Vulkan)/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Render/RHI/Platform/(DirectX12|SDLGPU|Vulkan)/")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Core/Diagnostics/Private/CrashHandler_Win32\\.cpp$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Render/Shader/Private/ShaderCompiler\\.cpp$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Network/")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Simulation/Private/RLServer\\.cpp$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Physics/Private/(JoltJobSystemBridge|JoltPhysicsWorld|Box2DPhysicsWorld)\\.cpp$")
    if(BAMENGINE_BUILD_WGSL_SHADERS)
        message(FATAL_ERROR "Generate WGSL shader sidecars with a host build, not the Emscripten toolchain.")
    endif()
else()
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Render/RHI/Platform/WebGPU/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Render/RHI/Platform/WebGPU/")
endif()

if(NOT BAMENGINE_WITH_TILEMAP_MODULE)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Tilemap/")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Tilemap/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Tilemap/")
endif()

if(NOT BAMENGINE_WITH_TIMELINE_MODULE)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Timeline/")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/Timeline/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Source/Timeline/")
endif()

if(NOT BAMENGINE_WITH_AI_MODULE)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/AI/|/Graph/Public/GraphAITask\\.h$|/Graph/Libraries/Public/GraphAINodes\\.h$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/AI/|/Graph/Private/GraphAITask\\.cpp$")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Source/AI/")
endif()

if(NOT BAMENGINE_WITH_NETWORK_MODULE OR EMSCRIPTEN)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Graph/Libraries/Public/GraphNetworkNodes\\.h$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/Network/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Source/Network/")
    if(_bamengine_need_network_core)
        # BamAvatar UDP 트래킹(VMC/iFacialMocap)용 Transport 헤더만 유지하고 멀티플레이 세션/컴포넌트 헤더는 제외한다.
        list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Network/Public/(Protocol|Session)/|/Source/Network/Public/[^/]+\\.h$")
    else()
        list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Network/")
    endif()
endif()

if(NOT BAMENGINE_WITH_NAVIGATION_MODULE)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Navigation/|/Graph/Libraries/Public/GraphNavigationNodes\\.h$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/Navigation/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Source/Navigation/")
endif()

if(NOT BAMENGINE_WITH_SPLINE_MODULE)
    # SplineComponent/SplineCurve/SplineDistanceTable은 Core(VFX·Timeline·Terrain) 공용 계약으로 유지한다.
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Spline/Public/(SplineFollowSystem|SplineFollowerComponent|SplineFrameTable|SplinePlacement|SplineMeshComponent|SplineMeshDeformer|SplineMeshDeformCache)\\.h$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/Spline/Private/(SplineFollowSystem|SplineFrameTable|SplinePlacement|SplineMeshComponent|SplineMeshDeformer|SplineMeshDeformCache)\\.cpp$")
endif()

if(NOT BAMENGINE_WITH_TERRAIN_MODULE)
    # TerrainComponent/Landscape/Water/TerrainUtility 데이터·에셋 계약은 Core 직렬화·상호운용용으로 유지하고 런타임 시스템과 물리 충돌만 제외한다.
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Source/Terrain/Public/TerrainSystem\\.h$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Source/Terrain/Private/(TerrainSystem|TerrainPhysicsCollision)\\.cpp$")
endif()

if(NOT BAMENGINE_WITH_SIMULATION_MODULE)
    list(FILTER ENGINE_HEADERS EXCLUDE REGEX "/Simulation/")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/Simulation/")
    list(FILTER ENGINE_INLINE EXCLUDE REGEX "/Simulation/")
endif()

# 소스 목록 취합 및 필터 폴더(Tree) 구조 생성
list(APPEND ENGINE_SOURCES ${ENGINE_INLINE})
source_group(TREE "${ENGINE_SOURCE_DIR}" FILES ${ENGINE_HEADERS} ${ENGINE_SOURCES})

include(EnginePublicIncludes)
bamengine_collect_public_includes(ENGINE_PUBLIC_INCLUDE_DIRS ENGINE_HEADERS ENGINE_INLINE)
set(ENGINE_RHI_PLATFORM_INCLUDE_DIRS "")
foreach(_engine_header IN LISTS ENGINE_HEADERS ENGINE_INLINE)
    get_filename_component(_engine_header_dir "${_engine_header}" DIRECTORY)
    if(_engine_header_dir MATCHES "/Render/RHI/Platform/[^/]+/Public(/|$)")
        list(APPEND ENGINE_RHI_PLATFORM_INCLUDE_DIRS "${_engine_header_dir}")
    endif()
endforeach()
list(REMOVE_DUPLICATES ENGINE_RHI_PLATFORM_INCLUDE_DIRS)
if(_bamengine_need_network_core AND NOT BAMENGINE_WITH_NETWORK_MODULE)
    list(APPEND ENGINE_PUBLIC_INCLUDE_DIRS "${ENGINE_SOURCE_DIR}/Network/Public")
endif()
include(GameplayCombat)
list(REMOVE_ITEM ENGINE_SOURCES ${ENGINE_GAMEPLAY_COMBAT_SOURCES})
include(AvatarModule)

# ==============================================================================
# 3. Main Target Creation (엔진 라이브러리 타겟 생성)
# ==============================================================================
if(EMSCRIPTEN)
    add_library(Engine STATIC ${ENGINE_HEADERS} ${ENGINE_SOURCES})
else()
    add_library(Engine SHARED ${ENGINE_HEADERS} ${ENGINE_SOURCES})
endif()
add_library(BamEngine ALIAS Engine)
target_sources(Engine PRIVATE
    $<TARGET_OBJECTS:EngineCoreLeaf>
    $<TARGET_OBJECTS:EngineSplineCore>
    $<TARGET_OBJECTS:EngineTime>
    $<TARGET_OBJECTS:EngineInputCore>
    $<TARGET_OBJECTS:EngineAudioCore>
    $<TARGET_OBJECTS:EngineAnimationCore>
    $<TARGET_OBJECTS:EngineShaderReflection>
    $<TARGET_OBJECTS:EngineDataTable>
    $<TARGET_OBJECTS:EngineResourceDependencies>
)
if(BAMENGINE_WITH_AI_MODULE)
    target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineAICore>)
endif()
if(BAMENGINE_WITH_SIMULATION_MODULE AND NOT BAMENGINE_SHIPPING)
    target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineRLBenchmarks>)
endif()
if(BAMENGINE_WITH_GAMEPLAY_PACK)
    target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineGameplayCombat>)
endif()
if(BAMENGINE_WITH_AVATAR_MODULE)
    target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineAvatarModule>)
endif()
if(_bamengine_need_network_core)
    target_sources(Engine PRIVATE $<TARGET_OBJECTS:EngineNetworkCore>)
endif()

# ==============================================================================
# 4. Target Properties & Compile Options (타겟 속성 및 컴파일 플래그)
# ==============================================================================
# Unity Build 여부는 타깃 생성 시 CMAKE_UNITY_BUILD를 따른다.
set_source_files_properties(
    "${ENGINE_SOURCE_DIR}/Runtime/Private/EngineReflectionBindings.cpp"
    "${ENGINE_SOURCE_DIR}/Runtime/Private/ConsoleBindings.cpp"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

set_source_files_properties(
    "${ENGINE_SOURCE_DIR}/Gameplay/Private/SaveGameMigration.cpp"
    "${ENGINE_SOURCE_DIR}/Resource/Private/ResourceDiagnostics.cpp"
    "${ENGINE_SOURCE_DIR}/Physics/Private/ColliderShapeCodecs.cpp"
    "${ENGINE_SOURCE_DIR}/Physics/Private/JoltJobSystemBridge.cpp"
    "${ENGINE_SOURCE_DIR}/Physics/Private/JoltPhysicsWorld.cpp"
    "${ENGINE_SOURCE_DIR}/Physics/Private/Box2DPhysicsWorld.cpp"
    "${ENGINE_SOURCE_DIR}/World/Entity/Private/EntityReferenceCodecs.cpp"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON
)

# 컴파일 정의 (전처리기 매크로)
target_compile_definitions(Engine PRIVATE
    ENGINE_EXPORTS
    BAM_ENGINE_INTERNAL_RHI_HEADERS=1
)

if(BAMENGINE_WITH_EDITOR)
    target_compile_definitions(Engine PUBLIC BAM_EDITOR=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_EDITOR=0)
endif()

if(BAMENGINE_WITH_GAMEPLAY_PACK)
    target_compile_definitions(Engine PUBLIC BAM_WITH_GAMEPLAY_PACK=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_GAMEPLAY_PACK=0)
endif()

if(BAMENGINE_WITH_TILEMAP_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_TILEMAP_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_TILEMAP_MODULE=0)
endif()

if(BAMENGINE_WITH_TIMELINE_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_TIMELINE_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_TIMELINE_MODULE=0)
endif()

if(BAMENGINE_WITH_AI_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_AI_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_AI_MODULE=0)
endif()

if(BAMENGINE_WITH_NETWORK_MODULE AND NOT EMSCRIPTEN)
    target_compile_definitions(Engine PUBLIC BAM_WITH_NETWORK_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_NETWORK_MODULE=0)
endif()

if(BAMENGINE_WITH_NAVIGATION_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_NAVIGATION_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_NAVIGATION_MODULE=0)
endif()

if(BAMENGINE_WITH_SPLINE_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_SPLINE_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_SPLINE_MODULE=0)
endif()

if(BAMENGINE_WITH_TERRAIN_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_TERRAIN_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_TERRAIN_MODULE=0)
endif()

if(BAMENGINE_WITH_AVATAR_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_AVATAR_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_AVATAR_MODULE=0)
endif()

if(BAMENGINE_WITH_SIMULATION_MODULE)
    target_compile_definitions(Engine PUBLIC BAM_WITH_SIMULATION_MODULE=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_WITH_SIMULATION_MODULE=0)
endif()

if(BAMENGINE_WITH_SIMULATION_MODULE AND BAMENGINE_ENABLE_ONNX)
    find_package(onnxruntime CONFIG REQUIRED)
    target_link_libraries(Engine PRIVATE onnxruntime::onnxruntime)
    target_compile_definitions(Engine PUBLIC BAM_ENABLE_ONNX=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_ENABLE_ONNX=0)
endif()

if(BAMENGINE_WITH_AVATAR_MODULE AND BAMENGINE_ENABLE_SPOUT2 AND WIN32)
    find_package(Spout2 CONFIG QUIET)
    if(TARGET Spout2::SpoutDX)
        target_link_libraries(Engine PRIVATE Spout2::SpoutDX)
        target_compile_definitions(Engine PRIVATE BAM_HAS_EXTERNAL_SPOUTDX=1)
    elseif(TARGET Spout2::SpoutDX_static)
        target_link_libraries(Engine PRIVATE Spout2::SpoutDX_static)
        target_compile_definitions(Engine PRIVATE BAM_HAS_EXTERNAL_SPOUTDX=1)
    endif()
    target_link_libraries(Engine PRIVATE d3d11 dxgi d3d12)
    target_compile_definitions(Engine PUBLIC BAM_ENABLE_SPOUT2=1)
else()
    target_compile_definitions(Engine PUBLIC BAM_ENABLE_SPOUT2=0)
endif()

set(_engine_glm_definitions
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_LEFT_HANDED
    GLM_ENABLE_EXPERIMENTAL
)

target_compile_definitions(Engine PUBLIC ${_engine_glm_definitions})
target_compile_definitions(EngineCoreLeaf PRIVATE ${_engine_glm_definitions})
target_compile_definitions(EngineSplineCore PRIVATE ${_engine_glm_definitions})
target_compile_definitions(EngineTime PRIVATE ${_engine_glm_definitions})
if(BAMENGINE_WITH_AI_MODULE)
    target_compile_definitions(EngineAICore PRIVATE ${_engine_glm_definitions})
endif()
target_compile_definitions(EngineInputCore PRIVATE ${_engine_glm_definitions})
target_compile_definitions(EngineAudioCore PRIVATE ${_engine_glm_definitions})
target_compile_definitions(EngineAnimationCore PRIVATE ${_engine_glm_definitions})
target_compile_definitions(EngineResourceDependencies PRIVATE ${_engine_glm_definitions})
if(_bamengine_need_network_core)
    target_compile_definitions(EngineNetworkCore PRIVATE ${_engine_glm_definitions})
endif()

# MSVC 전용 컴파일러 옵션
if(MSVC)
    # Public Engine headers expose EnTT; all consumers must use the same exception configuration.
    target_compile_options(Engine PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:/EHsc>")
    target_compile_options(Engine PRIVATE
        /MP
        /bigobj
        /Zc:preprocessor
        /utf-8
    )
    target_link_options(Engine PRIVATE
        $<$<CONFIG:Debug>:/INCREMENTAL>
    )
endif()

# ==============================================================================
# 5. Target Includes & Linking (헤더 참조 및 외부 라이브러리 링크)
# ==============================================================================
# 프리컴파일드 헤더(PCH) 적용
target_precompile_headers(Engine PRIVATE ${ENGINE_PCH_HEADER})

# 인클루드 디렉토리 연결
target_include_directories(Engine
    PUBLIC
        ${ENGINE_PUBLIC_INCLUDE_DIRS}
        ${CPPCODEC_INCLUDE_DIRS}
        $<$<BOOL:${BAMENGINE_WITH_GAMEPLAY_PACK}>:${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Public>
        $<$<BOOL:${BAMENGINE_WITH_AVATAR_MODULE}>:${CMAKE_SOURCE_DIR}/Plugins/BamAvatar/Runtime/Public>
    PRIVATE
        ${ENGINE_SOURCE_DIR}
        ${ENGINE_RHI_PLATFORM_INCLUDE_DIRS}
        "${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/inc"
)

# 외부 라이브러리 연결
target_link_libraries(Engine
    PUBLIC
        Reflection::Runtime
        ReflectionArchive::Adapter
        EnTT::EnTT
        fmt::fmt
        SDL3::SDL3
        glm::glm
        lz4::lz4
    PRIVATE
        meshoptimizer::meshoptimizer
)

if(MSVC AND WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    find_program(BAMENGINE_DOTNET_EXECUTABLE dotnet)
    if(BAMENGINE_DOTNET_EXECUTABLE)
        get_filename_component(_dotnet_root "${BAMENGINE_DOTNET_EXECUTABLE}" DIRECTORY)
        file(GLOB _dotnet_host_packs LIST_DIRECTORIES true
            "${_dotnet_root}/packs/Microsoft.NETCore.App.Host.win-x64/*")
        list(SORT _dotnet_host_packs COMPARE NATURAL ORDER DESCENDING)
        foreach(_host_pack IN LISTS _dotnet_host_packs)
            set(_host_native "${_host_pack}/runtimes/win-x64/native")
            if(EXISTS "${_host_native}/nethost.dll" AND EXISTS "${_host_native}/hostfxr.h")
                target_compile_definitions(Engine PRIVATE BAMENGINE_HAS_DOTNET=1)
                target_include_directories(Engine PRIVATE "${_host_native}")
                add_custom_command(TARGET Engine POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_host_native}/nethost.dll" "$<TARGET_FILE_DIR:Engine>/nethost.dll"
                    VERBATIM)
                break()
            endif()
        endforeach()
    endif()
endif()

if(NOT EMSCRIPTEN)
    target_compile_definitions(Engine PRIVATE
        BAMENGINE_HAS_LUA=1
        BAMENGINE_HAS_JOLT=1
        BAMENGINE_HAS_BOX2D=1
    )
    target_include_directories(Engine PRIVATE ${LUA_INCLUDE_DIR})
    target_link_libraries(Engine PRIVATE
        ${LUA_LIBRARIES}
        spirv-cross-c
        enkiTS::enkiTS
        Jolt::Jolt
        box2d::box2d
        Vulkan::Vulkan
    )
endif()

if(WIN32)
    target_link_libraries(Engine PRIVATE
        ole32.lib
        Microsoft::DirectX-Headers
        d3d12.lib
        dxgi.lib
        dxguid.lib
        ws2_32.lib
        dbghelp.lib
        gdi32.lib
        $<$<CONFIG:Debug>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmodL_vc.lib>
        $<$<NOT:$<CONFIG:Debug>>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmod_vc.lib>
    )

    option(BAMENGINE_WITH_FSR "Enable AMD FidelityFX FSR temporal upscaler integration" ON)
    set(BAMENGINE_FSR_ROOT "${CMAKE_SOURCE_DIR}/ThirdParty/FidelityFX" CACHE PATH "Path to AMD FidelityFX SDK")
    set(BAMENGINE_FSR_ENABLED FALSE)
    if(BAMENGINE_WITH_FSR)
        set(_fsr_kit_candidates
            "${BAMENGINE_FSR_ROOT}/FidelityFX-SDK-2.4.0/Kits/FidelityFX"
            "${BAMENGINE_FSR_ROOT}/Kits/FidelityFX"
            "${BAMENGINE_FSR_ROOT}"
        )
        foreach(_fsr_kit IN LISTS _fsr_kit_candidates)
            if(EXISTS "${_fsr_kit}/api/include/ffx_api.h" AND
               EXISTS "${_fsr_kit}/upscalers/include/ffx_upscale.h" AND
               EXISTS "${_fsr_kit}/signedbin/amd_fidelityfx_loader_dx12.lib")
                set(BAMENGINE_FSR_ENABLED TRUE)
                set(BAMENGINE_FSR_BIN_DIR "${_fsr_kit}/signedbin")
                target_compile_definitions(Engine PUBLIC BAMENGINE_WITH_FSR=1)
                target_include_directories(Engine PRIVATE
                    "${_fsr_kit}/api/include"
                    "${_fsr_kit}/upscalers/include"
                )
                target_link_libraries(Engine PRIVATE "${BAMENGINE_FSR_BIN_DIR}/amd_fidelityfx_loader_dx12.lib")
                message(STATUS "BamEngine: AMD FidelityFX SDK enabled (${BAMENGINE_FSR_BIN_DIR})")
                break()
            endif()
        endforeach()
        if(NOT BAMENGINE_FSR_ENABLED)
            target_compile_definitions(Engine PUBLIC BAMENGINE_WITH_FSR=0)
            message(STATUS "BamEngine: AMD FidelityFX SDK not found under '${BAMENGINE_FSR_ROOT}'. Using NativeTSR fallback.")
        endif()
    else()
        target_compile_definitions(Engine PUBLIC BAMENGINE_WITH_FSR=0)
    endif()
elseif(EMSCRIPTEN)
    target_compile_options(Engine PUBLIC --use-port=emdawnwebgpu)
    target_link_options(Engine PUBLIC --use-port=emdawnwebgpu)
    target_link_libraries(Engine PUBLIC
        $<$<CONFIG:Debug>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/w32/fmodL_wasm.a>
        $<$<CONFIG:Debug>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/w32/fmodL_bindings.a>
        $<$<NOT:$<CONFIG:Debug>>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/w32/fmod_wasm.a>
        $<$<NOT:$<CONFIG:Debug>>:${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/w32/fmod_bindings.a>
    )
endif()

# ==============================================================================
# 6. Custom Build Steps & Checks
# ==============================================================================
if(NOT EMSCRIPTEN)
    include(ShaderBuild)
endif()
include(ReflectionBuild)

if(NOT EMSCRIPTEN)
    include(LocalizationExport)
    add_dependencies(Engine CompileShaders)
endif()

if(NOT EMSCRIPTEN)
    include(BuiltinRuntimePlugins)
endif()

if(BAMENGINE_BUILD_REFLECTION_CHECK)
    include(Checks)
endif()

option(BAMENGINE_BUILD_GRAPH_CHECK "Build graph document and connection validation check" OFF)
if(BAMENGINE_BUILD_GRAPH_CHECK)
    include(GraphChecks)
endif()

# ==============================================================================
# 7. Post-Build FMOD DLL Copy
# ==============================================================================
if(WIN32)
    # POST_BUILD는 Engine이 다시 링크될 때만 돌아, 출력 폴더의 DLL이 지워지거나 SDK를 교체해도 복사되지 않았다.
    # 출력이 없는 사용자 정의 타깃은 매 빌드 실행되고, copy_if_different가 같은 파일이면 건너뛴다.
    # 깨끗한 빌드에서는 Engine보다 먼저 돌아 출력 폴더가 아직 없으므로 만든다.
    add_custom_target(EngineFmodRuntime
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Engine>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<IF:$<CONFIG:Debug>,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmodL.dll,${CMAKE_SOURCE_DIR}/ThirdParty/FMOD/lib/x64/fmod.dll>"
            "$<TARGET_FILE_DIR:Engine>/"
        COMMENT "Copying FMOD runtime DLL to target output directory"
    )
    add_dependencies(Engine EngineFmodRuntime)
    if(BAMENGINE_FSR_ENABLED)
        add_custom_command(TARGET Engine POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${BAMENGINE_FSR_BIN_DIR}/amd_fidelityfx_loader_dx12.dll"
                "$<TARGET_FILE_DIR:Engine>/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${BAMENGINE_FSR_BIN_DIR}/amd_fidelityfx_upscaler_dx12.dll"
                "$<TARGET_FILE_DIR:Engine>/"
            COMMENT "Copying AMD FidelityFX runtime DLLs to target output directory"
        )
    endif()
endif()
