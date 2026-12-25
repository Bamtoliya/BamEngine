add_executable(SceneReflectionCheck examples/SceneReflectionCheck.cpp)
target_link_libraries(SceneReflectionCheck PRIVATE BamEngine)
set_target_properties(SceneReflectionCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(SceneArchiveCheck examples/SceneArchiveCheck.cpp)
target_link_libraries(SceneArchiveCheck PRIVATE BamEngine)
set_target_properties(SceneArchiveCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BAMENGINE_WITH_TIMELINE_MODULE)
    add_executable(ActionTimelinePlaybackCheck examples/ActionTimelinePlaybackCheck.cpp)
    target_link_libraries(ActionTimelinePlaybackCheck PRIVATE BamEngine)
    set_target_properties(ActionTimelinePlaybackCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
endif()

add_executable(UILayoutCheck examples/UILayoutCheck.cpp)
target_link_libraries(UILayoutCheck PRIVATE BamEngine)
set_target_properties(UILayoutCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(UIInteractionCheck examples/UIInteractionCheck.cpp)
target_link_libraries(UIInteractionCheck PRIVATE BamEngine)
set_target_properties(UIInteractionCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

add_executable(InputManagerCheck examples/InputManagerCheck.cpp)
target_link_libraries(InputManagerCheck PRIVATE BamEngine)
set_target_properties(InputManagerCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BUILD_TESTING)
    add_test(NAME InputManagerCheck COMMAND InputManagerCheck)
    add_test(NAME UIInteractionCheck COMMAND UIInteractionCheck)
    add_test(NAME UILayoutCheck COMMAND UILayoutCheck)
    add_test(NAME SceneReflectionCheck COMMAND SceneReflectionCheck)
    add_test(NAME SceneArchiveCheck COMMAND SceneArchiveCheck)
    if(BAMENGINE_WITH_TIMELINE_MODULE)
        add_test(NAME ActionTimelinePlaybackCheck COMMAND ActionTimelinePlaybackCheck)
    endif()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/scene-archive-check")
    set_tests_properties(SceneArchiveCheck PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/scene-archive-check")
endif()

if(MSVC)
    target_compile_options(UIInteractionCheck PRIVATE /utf-8)
    target_compile_options(UILayoutCheck PRIVATE /utf-8)
    target_compile_options(SceneReflectionCheck PRIVATE /utf-8)
    target_compile_options(SceneArchiveCheck PRIVATE /utf-8 /bigobj)
    if(BAMENGINE_WITH_TIMELINE_MODULE)
        target_compile_options(ActionTimelinePlaybackCheck PRIVATE /utf-8)
    endif()
endif()

foreach(check_target IN ITEMS
    TerrainDataCheck
    Physics2DCheck
    PhysicsJoltCheck
    PhysicsBox2DCheck
    CollisionGeometryCheck
    KinematicCharacterCheck
    WaterSurfaceCheck
    BuiltInMeshWindingCheck
    RaytracedShadowSettingsCheck
    RaytracingBuildPolicyCheck
    RaytracingSkinnedPolicyCheck
    LODSelectionCheck
    SkyLightDirectionCheck
    CloudResourcesCheck
    FluidSmokeCheck
    ParticleFluidCheck
    RHIConformanceCheck
    ShaderLayoutCheck
    DirectionalShadowCascadeCheck
    ShadowLightAssignmentCheck
    LightSourceSizeCheck
    ResourcePreloaderCheck
    GpuHeapPageAllocatorCheck
    StreamingPolicyCheck
    TemporalHistoryCheck
    TemporalAACheck
    AmbientOcclusionCheck
    ProbeGridCheck
    DecalProjectionCheck
    AutoExposureCheck
    DepthOfFieldCheck
    VFXBlendAndPassCheck
    ScreenEffectCheck
    MeshSurfaceSamplerCheck
    NativeScriptApiCheck
    RuntimeSystemManifestCheck
    ResourceHandleCheck
    AssetIdCheck
    ConsoleRegistryCheck
    JobSystemCheck
    GameplayTagCheck
    CameraBlendCheck
    AudioFeatureCheck
    UIMvpFeaturesCheck
    SpriteLighting2DCheck
)
    add_executable(${check_target} examples/${check_target}.cpp)
    target_link_libraries(${check_target} PRIVATE BamEngine)
    set_target_properties(${check_target} PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

    if(MSVC)
        target_compile_options(${check_target} PRIVATE /utf-8 /Zc:preprocessor)
    endif()

    if(BUILD_TESTING)
        add_test(NAME ${check_target} COMMAND ${check_target})
    endif()
endforeach()

set_target_properties(NativeScriptApiCheck RuntimeSystemManifestCheck ConsoleRegistryCheck GameplayTagCheck PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
if(BUILD_TESTING)
    set_tests_properties(RHIConformanceCheck PROPERTIES SKIP_RETURN_CODE 77)
    if(NOT EMSCRIPTEN)
        add_test(NAME RHIConformanceCheck_Vulkan COMMAND RHIConformanceCheck --rhi vulkan)
        set_tests_properties(RHIConformanceCheck_Vulkan PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()

if(BAMENGINE_WITH_GAMEPLAY_PACK)
    foreach(gameplay_check IN ITEMS
        GameplayCommonCheck
        SmartObjectCheck
        GameplayAbilityCheck
        RpgSystemsCheck
        DialogueRuntimeCheck
    )
        add_executable(${gameplay_check} examples/${gameplay_check}.cpp)
        target_include_directories(${gameplay_check} PRIVATE "${CMAKE_SOURCE_DIR}/Projects/Plugins/BamGameplay/Public")
        target_link_libraries(${gameplay_check} PRIVATE BamEngine)
        set_target_properties(${gameplay_check} PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
        if(MSVC)
            target_compile_options(${gameplay_check} PRIVATE /utf-8 /Zc:preprocessor)
        endif()
        if(BUILD_TESTING)
            add_test(NAME ${gameplay_check} COMMAND ${gameplay_check})
        endif()
    endforeach()
endif()

add_executable(BlendTree2DCheck examples/BlendTree2DCheck.cpp)
target_link_libraries(BlendTree2DCheck PRIVATE BamEngine)

if(BUILD_TESTING)
    add_test(NAME BlendTree2DCheck COMMAND BlendTree2DCheck)
endif()

add_executable(AnimationLayerCheck examples/AnimationLayerCheck.cpp)
target_link_libraries(AnimationLayerCheck PRIVATE BamEngine)
set_target_properties(AnimationLayerCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(AnimationLayerCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME AnimationLayerCheck COMMAND AnimationLayerCheck)
endif()

add_executable(AnimationRetargetCheck examples/AnimationRetargetCheck.cpp)
target_link_libraries(AnimationRetargetCheck PRIVATE BamEngine)
set_target_properties(AnimationRetargetCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(AnimationRetargetCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME AnimationRetargetCheck COMMAND AnimationRetargetCheck)
endif()

add_executable(VirtualPathCheck examples/VirtualPathCheck.cpp)
target_include_directories(VirtualPathCheck PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source/Core/Path/Private")
target_include_directories(ResourceHandleCheck PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source/Core/Path/Private")
target_link_libraries(VirtualPathCheck PRIVATE BamEngine)
set_target_properties(VirtualPathCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(VirtualPathCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME VirtualPathCheck COMMAND VirtualPathCheck)
endif()

add_executable(TextureMipmapCheck examples/TextureMipmapCheck.cpp)
target_link_libraries(TextureMipmapCheck PRIVATE BamEngine)
set_target_properties(TextureMipmapCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(TextureMipmapCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME TextureMipmapCheck COMMAND TextureMipmapCheck)
endif()

add_executable(PixelPerfectCameraCheck examples/PixelPerfectCameraCheck.cpp)
target_link_libraries(PixelPerfectCameraCheck PRIVATE BamEngine)
set_target_properties(PixelPerfectCameraCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(PixelPerfectCameraCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME PixelPerfectCameraCheck COMMAND PixelPerfectCameraCheck)
endif()

if(BAMENGINE_WITH_TILEMAP_MODULE)
    add_executable(TilemapCheck examples/TilemapCheck.cpp)
    target_link_libraries(TilemapCheck PRIVATE BamEngine)
    set_target_properties(TilemapCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

    if(MSVC)
        target_compile_options(TilemapCheck PRIVATE /utf-8)
    endif()

    if(BUILD_TESTING)
        add_test(NAME TilemapCheck COMMAND TilemapCheck)
    endif()
endif()

if(BAMENGINE_WITH_SPLINE_MODULE)
    add_executable(SplineCurveCheck examples/SplineCurveCheck.cpp)
    target_link_libraries(SplineCurveCheck PRIVATE BamEngine)
    set_target_properties(SplineCurveCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

    if(MSVC)
        target_compile_options(SplineCurveCheck PRIVATE /utf-8)
    endif()

    if(BUILD_TESTING)
        add_test(NAME SplineCurveCheck COMMAND SplineCurveCheck)
    endif()
endif()

add_executable(SpriteAtlasCheck examples/SpriteAtlasCheck.cpp)
target_link_libraries(SpriteAtlasCheck PRIVATE BamEngine)
set_target_properties(SpriteAtlasCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(SpriteAtlasCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME SpriteAtlasCheck COMMAND SpriteAtlasCheck)
endif()

add_executable(FloatCurveCheck examples/FloatCurveCheck.cpp)
target_link_libraries(FloatCurveCheck PRIVATE BamEngine)
set_target_properties(FloatCurveCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(FloatCurveCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME FloatCurveCheck COMMAND FloatCurveCheck)
endif()

add_executable(RenderPipelineProfileCheck examples/RenderPipelineProfileCheck.cpp)
target_link_libraries(RenderPipelineProfileCheck PRIVATE BamEngine)
set_target_properties(RenderPipelineProfileCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BUILD_TESTING)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/render-pipeline-profile-check")
    add_test(NAME RenderPipelineProfileCheck COMMAND RenderPipelineProfileCheck
        "${CMAKE_CURRENT_SOURCE_DIR}/Resources/RenderPipelines/Deferred.bamrenderpipeline.json")
    set_tests_properties(RenderPipelineProfileCheck PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/render-pipeline-profile-check")
endif()

add_executable(MeshInstancingCheck examples/MeshInstancingCheck.cpp)
target_include_directories(MeshInstancingCheck PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source/Render/Private")
target_link_libraries(MeshInstancingCheck PRIVATE BamEngine)
set_target_properties(MeshInstancingCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(MeshInstancingCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME MeshInstancingCheck COMMAND MeshInstancingCheck)
endif()

add_executable(IBLShadingCheck examples/IBLShadingCheck.cpp)
target_link_libraries(IBLShadingCheck PRIVATE BamEngine)
set_target_properties(IBLShadingCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(IBLShadingCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME IBLShadingCheck COMMAND IBLShadingCheck)
endif()

add_executable(TiledLightingCheck examples/TiledLightingCheck.cpp)
target_link_libraries(TiledLightingCheck PRIVATE BamEngine)
set_target_properties(TiledLightingCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(MSVC)
    target_compile_options(TiledLightingCheck PRIVATE /utf-8)
endif()

if(BUILD_TESTING)
    add_test(NAME TiledLightingCheck COMMAND TiledLightingCheck)
endif()

set(_sprint_c_checks
    PakArchiveCheck
    SaveGameCheck
    AudioMixerCheck
    FootIKCheck
    RagdollCheck
    ArticulatedRigCheck
    MorphTargetCheck
    SceneStreamingCheck
    RuntimeSettingsCheck
)
if(BAMENGINE_WITH_NAVIGATION_MODULE)
    list(APPEND _sprint_c_checks NavigationAICheck)
endif()
if(BAMENGINE_WITH_AI_MODULE AND BAMENGINE_WITH_NAVIGATION_MODULE)
    list(APPEND _sprint_c_checks AIDecisionCheck)
endif()
if(BAMENGINE_WITH_NETWORK_MODULE AND NOT EMSCRIPTEN)
    list(APPEND _sprint_c_checks NetworkRpcCheck)
endif()
if(BAMENGINE_WITH_SIMULATION_MODULE)
    list(APPEND _sprint_c_checks
        ArticulatedMotionRLCheck
        RLPolicyCheck
        RigParameterOptimizerCheck
        RLSimulationCheck
    )
endif()
if(BAMENGINE_WITH_AVATAR_MODULE)
    list(APPEND _sprint_c_checks
        AvatarTrackingCheck
        AvatarSystemsCheck
        AvatarRuntime2DCheck
        AvatarSystemEcsCheck
        Avatar2DRenderBroadcastCheck
        BlendshapePresetCheck
        SpringBoneAutoCheck
        AvatarMicLipSyncCheck
        AvatarPoseSolverCheck
        IFacialMocapCheck
        AvatarPresetOverrideCheck
    )
    if(BAMENGINE_WITH_SIMULATION_MODULE)
        list(APPEND _sprint_c_checks ArticulatedPolicyPlayerCheck)
    endif()
endif()

foreach(sprint_c_check IN LISTS _sprint_c_checks)
    add_executable(${sprint_c_check} examples/${sprint_c_check}.cpp)
    target_link_libraries(${sprint_c_check} PRIVATE BamEngine)
    set_target_properties(${sprint_c_check} PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

    if(MSVC)
        target_compile_options(${sprint_c_check} PRIVATE /utf-8 /Zc:preprocessor)
    endif()

    if(BUILD_TESTING)
        add_test(NAME ${sprint_c_check} COMMAND ${sprint_c_check})
    endif()
endforeach()

if(WIN32 AND TARGET Avatar2DRenderBroadcastCheck)
    target_link_libraries(Avatar2DRenderBroadcastCheck PRIVATE d3d12 d3d11 dxgi)
endif()

if(BAMENGINE_WITH_AI_MODULE AND BAMENGINE_WITH_NAVIGATION_MODULE)
    # B3 FSM·BT 판단 비용 측정. 시간 측정이라 CTest에 넣지 않고 직접 실행한다.
    add_executable(AIDecisionBenchmark examples/AIDecisionBenchmark.cpp)
    target_link_libraries(AIDecisionBenchmark PRIVATE BamEngine)
    set_target_properties(AIDecisionBenchmark PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
    if(MSVC)
        target_compile_options(AIDecisionBenchmark PRIVATE /utf-8 /Zc:preprocessor)
    endif()
endif()

add_executable(EventBusCheck examples/EventBusCheck.cpp)

target_include_directories(EventBusCheck PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Event/Public"
    "${ENGINE_SOURCE_DIR}/Core/Public"
)

set_target_properties(EventBusCheck PROPERTIES
    UNITY_BUILD OFF
    FOLDER "Checks"
)

if(MSVC)
    target_compile_options(EventBusCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()

if(BUILD_TESTING)
    add_test(NAME EventBusCheck COMMAND EventBusCheck)
endif()

add_executable(RenderGraphCheck examples/RenderGraphCheck.cpp)
target_link_libraries(RenderGraphCheck PRIVATE BamEngine)
set_target_properties(RenderGraphCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BUILD_TESTING)
    add_test(NAME RenderGraphCheck COMMAND RenderGraphCheck)
endif()

add_executable(TemporalUpscalingCheck examples/TemporalUpscalingCheck.cpp)
target_link_libraries(TemporalUpscalingCheck PRIVATE BamEngine)
set_target_properties(TemporalUpscalingCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")

if(BUILD_TESTING)
    add_test(NAME TemporalUpscalingCheck COMMAND TemporalUpscalingCheck)
endif()
# MaterialFeatureFlagsCheck: C++ 재질 플래그와 shading_flags.hlsli 비트 일치 검사
add_executable(MaterialFeatureFlagsCheck examples/MaterialFeatureFlagsCheck.cpp)
target_link_libraries(MaterialFeatureFlagsCheck PRIVATE BamEngine)
target_compile_definitions(MaterialFeatureFlagsCheck PRIVATE BAM_SHADING_FLAGS_PATH="${CMAKE_CURRENT_SOURCE_DIR}/Resources/Shader/hlsl/shading_flags.hlsli")
set_target_properties(MaterialFeatureFlagsCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(MaterialFeatureFlagsCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME MaterialFeatureFlagsCheck COMMAND MaterialFeatureFlagsCheck)
endif()

# EntityHandleCheck: 값 타입 EntityHandle(<= 16B, trivially_copyable, EnTT/Scene 세대 검증) 검사
add_executable(EntityHandleCheck examples/EntityHandleCheck.cpp)
target_link_libraries(EntityHandleCheck PRIVATE BamEngine)
set_target_properties(EntityHandleCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(EntityHandleCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME EntityHandleCheck COMMAND EntityHandleCheck)
endif()

# MultiWorldIsolationCheck: 다중 독립 World 동시 생성·병렬 틱·PIE/Preview 무간섭·동시 파괴 검사
add_executable(MultiWorldIsolationCheck examples/MultiWorldIsolationCheck.cpp)
target_link_libraries(MultiWorldIsolationCheck PRIVATE BamEngine)
set_target_properties(MultiWorldIsolationCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(MultiWorldIsolationCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME MultiWorldIsolationCheck COMMAND MultiWorldIsolationCheck)
endif()

# SystemSchedulerCheck: ISystem Read/Write DAG 병렬 실행, 충돌 직렬화, MainThreadOnly, 순서 제약 및 사이클 폴백 검사
add_executable(SystemSchedulerCheck examples/SystemSchedulerCheck.cpp)
target_link_libraries(SystemSchedulerCheck PRIVATE BamEngine)
set_target_properties(SystemSchedulerCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(SystemSchedulerCheck PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_test(NAME SystemSchedulerCheck COMMAND SystemSchedulerCheck)
endif()

# RHIExplicit2Check: Explicit RHI 2.0 (RHIDevice/RHIQueue/RHICommandList/RHIFence, DX12 Enhanced Barriers, Vulkan 1.3 Sync2) 계약 검사
add_executable(RHIExplicit2Check examples/RHIExplicit2Check.cpp)
target_link_libraries(RHIExplicit2Check PRIVATE BamEngine)
if(NOT EMSCRIPTEN)
    target_include_directories(RHIExplicit2Check PRIVATE "${ENGINE_SOURCE_DIR}/Render/RHI/Platform/Vulkan/Public")
    target_link_libraries(RHIExplicit2Check PRIVATE Vulkan::Vulkan)
endif()
if(WIN32 AND NOT EMSCRIPTEN)
    target_include_directories(RHIExplicit2Check PRIVATE "${ENGINE_SOURCE_DIR}/Render/RHI/Platform/DirectX12/Public")
    target_link_libraries(RHIExplicit2Check PRIVATE Microsoft::DirectX-Headers)
endif()
set_target_properties(RHIExplicit2Check PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(RHIExplicit2Check PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME RHIExplicit2Check COMMAND RHIExplicit2Check)
    if(WIN32 AND NOT EMSCRIPTEN)
        add_test(NAME RHIExplicit2Check_DX12 COMMAND RHIExplicit2Check --rhi dx12)
        add_test(NAME RHIExplicit2Check_Vulkan COMMAND RHIExplicit2Check --rhi vulkan)
    endif()
endif()

# RenderPipelineThreadCheck: DoubleBufferedRenderSnapshot 1프레임 파이프라이닝·RenderThread 수명주기·동기 폴백 동등성 검사
add_executable(RenderPipelineThreadCheck examples/RenderPipelineThreadCheck.cpp)
target_link_libraries(RenderPipelineThreadCheck PRIVATE BamEngine)
set_target_properties(RenderPipelineThreadCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(RenderPipelineThreadCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME RenderPipelineThreadCheck COMMAND RenderPipelineThreadCheck)
endif()

# BinaryDDCCheck: BinaryDDC(LZ4·CRC32·LRU·콘텐츠 해시 무효화), PSOPrewarmManager 매니페스트·JobSystem 비동기 프리워밍, 시간 분할 씬 스트리밍 검사
add_executable(BinaryDDCCheck examples/BinaryDDCCheck.cpp)
target_link_libraries(BinaryDDCCheck PRIVATE BamEngine)
set_target_properties(BinaryDDCCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(BinaryDDCCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME BinaryDDCCheck COMMAND BinaryDDCCheck)
endif()

# UnifiedWaterCheck: Stage 3 Step 5 (#43 Water: Unified Water & Liquid Pipeline U0~U4) RenderGraph 순서·AsyncCompute FFT·광학/거품·2D SWE 안정성·WaterQuery 스플래시 결합 검사
add_executable(UnifiedWaterCheck examples/UnifiedWaterCheck.cpp)
target_link_libraries(UnifiedWaterCheck PRIVATE BamEngine)
set_target_properties(UnifiedWaterCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(UnifiedWaterCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME UnifiedWaterCheck COMMAND UnifiedWaterCheck)
endif()

# MeshletVisibilityCheck: Stage 4 Step 1 (Q6-A Meshlet + GPU 2-Pass Hi-Z Occlusion + Visibility Buffer) 검사
add_executable(MeshletVisibilityCheck examples/MeshletVisibilityCheck.cpp)
target_link_libraries(MeshletVisibilityCheck PRIVATE BamEngine)
set_target_properties(MeshletVisibilityCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(MeshletVisibilityCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME MeshletVisibilityCheck COMMAND MeshletVisibilityCheck)
endif()

# VSMCheck: Stage 4 Step 2 (Q6-B Virtual Shadow Maps — 16K 가상 페이지 테이블, LRU 풀, 방향광 클립맵, 동적 부분 무효화, RenderGraph 2.0) 검사
add_executable(VSMCheck examples/VSMCheck.cpp)
target_link_libraries(VSMCheck PRIVATE BamEngine)
set_target_properties(VSMCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(VSMCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME VSMCheck COMMAND VSMCheck)
endif()

# ReSTIRCheck: Stage 4 Step 3 (Q6-C ReSTIR DI / ReSTIR GI — RIS 수렴, Talbot/Pairwise MIS 비편향 에너지, Disocclusion 거부, RenderGraph 2.0 AsyncCompute) 검사
add_executable(ReSTIRCheck examples/ReSTIRCheck.cpp)
target_link_libraries(ReSTIRCheck PRIVATE BamEngine)
set_target_properties(ReSTIRCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(ReSTIRCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME ReSTIRCheck COMMAND ReSTIRCheck)
endif()

# LWCWorldPartitionCheck: Stage 4 Step 4 (Q6-D Large World Coordinates 50km 정밀도·ShiftWorldOrigin·RenderSceneSnapshot 카메라 상대 행렬·WorldPartitionManager 히스테리시스/HLOD) 검사
add_executable(LWCWorldPartitionCheck examples/LWCWorldPartitionCheck.cpp)
target_link_libraries(LWCWorldPartitionCheck PRIVATE BamEngine)
set_target_properties(LWCWorldPartitionCheck PROPERTIES UNITY_BUILD OFF FOLDER "Checks")
if(MSVC)
    target_compile_options(LWCWorldPartitionCheck PRIVATE /utf-8 /Zc:preprocessor)
endif()
if(BUILD_TESTING)
    add_test(NAME LWCWorldPartitionCheck COMMAND LWCWorldPartitionCheck)
endif()

# RuntimePluginSdkCheck: Phase P3-A (plugin.json 다중 모듈, EnabledPlugins, 동적 DLL ABI/언로드 안전 정리, Unknown Component 무손실 왕복) 검사
if(NOT EMSCRIPTEN)
    add_library(RuntimePluginTestFixture SHARED examples/RuntimePluginTestFixture.cpp)
    target_link_libraries(RuntimePluginTestFixture PRIVATE BamEngine)
    set_target_properties(RuntimePluginTestFixture PROPERTIES UNITY_BUILD OFF DISABLE_PRECOMPILE_HEADERS ON FOLDER "Checks")
    if(MSVC)
        target_compile_options(RuntimePluginTestFixture PRIVATE /utf-8 /Zc:preprocessor)
    endif()

    add_executable(RuntimePluginSdkCheck examples/RuntimePluginSdkCheck.cpp)
    target_link_libraries(RuntimePluginSdkCheck PRIVATE BamEngine)
    add_dependencies(RuntimePluginSdkCheck RuntimePluginTestFixture)
    set_target_properties(RuntimePluginSdkCheck PROPERTIES UNITY_BUILD OFF DISABLE_PRECOMPILE_HEADERS ON FOLDER "Checks")
    if(MSVC)
        target_compile_options(RuntimePluginSdkCheck PRIVATE /utf-8 /Zc:preprocessor)
    endif()
    if(BUILD_TESTING)
        add_test(NAME RuntimePluginSdkCheck COMMAND RuntimePluginSdkCheck "$<TARGET_FILE:RuntimePluginTestFixture>")
    endif()
endif()

# BuiltinRuntimePluginsCheck: Phase P3-B (공식 내장 런타임 플러그인 BamAvatar/BamGameplay DLL 탐색·동적 로드·언로드 정리) 검사
if(BAMENGINE_BUILD_BUILTIN_RUNTIME_PLUGINS AND NOT EMSCRIPTEN)
    add_executable(BuiltinRuntimePluginsCheck examples/BuiltinRuntimePluginsCheck.cpp)
    target_link_libraries(BuiltinRuntimePluginsCheck PRIVATE BamEngine)
    if(TARGET BamAvatarRuntimePlugin)
        add_dependencies(BuiltinRuntimePluginsCheck BamAvatarRuntimePlugin)
    endif()
    if(TARGET BamGameplayRuntimePlugin)
        add_dependencies(BuiltinRuntimePluginsCheck BamGameplayRuntimePlugin)
    endif()
    set_target_properties(BuiltinRuntimePluginsCheck PROPERTIES UNITY_BUILD OFF DISABLE_PRECOMPILE_HEADERS ON FOLDER "Checks")
    if(MSVC)
        target_compile_options(BuiltinRuntimePluginsCheck PRIVATE /utf-8 /Zc:preprocessor)
    endif()
    if(BUILD_TESTING)
        add_test(NAME BuiltinRuntimePluginsCheck COMMAND BuiltinRuntimePluginsCheck "$<TARGET_FILE_DIR:Engine>/BuiltinPlugins")
    endif()
endif()
