cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()

project(SDKConsumerCheck LANGUAGES CXX)

if(NOT DEFINED BAMENGINE_ROOT)
    message(FATAL_ERROR "BAMENGINE_ROOT is required.")
endif()

find_package(BamEngine CONFIG REQUIRED
    PATHS "${BAMENGINE_ROOT}/Engine/CMake"
    NO_DEFAULT_PATH
)

set(_source_root "${BAMENGINE_ROOT}/Engine/Source")
get_target_property(_sdk_includes BamEngine::Engine INTERFACE_INCLUDE_DIRECTORIES)
foreach(_dir IN LISTS _sdk_includes)
    cmake_path(IS_PREFIX _source_root "${_dir}" NORMALIZE _inside_engine)
    if(_inside_engine)
        file(RELATIVE_PATH _relative "${_source_root}" "${_dir}")
        if(_relative STREQUAL "" OR _relative STREQUAL "." OR _relative MATCHES "(^|/)Private(/|$)")
            message(FATAL_ERROR "SDK exposes an internal Engine include directory: ${_dir}")
        endif()
    endif()
endforeach()

add_executable(SDKConsumerCheck
    main.cpp
    RuntimeHeaderCheck.cpp
    SceneHeaderCheck.cpp
    RendererHeaderCheck.cpp
    RendererDescHeaderCheck.cpp
    RenderCommandsHeaderCheck.cpp
    ShaderReflectionHeaderCheck.cpp
    SystemPhaseHeaderCheck.cpp
)
set_target_properties(SDKConsumerCheck PROPERTIES
    UNITY_BUILD OFF
    DISABLE_PRECOMPILE_HEADERS ON
)

target_link_libraries(SDKConsumerCheck PRIVATE BamEngine::Engine)

enable_testing()
add_test(NAME SDKConsumerCheck COMMAND SDKConsumerCheck
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:BamEngine::Engine>")

# Compile each public header without declarations from earlier includes.
foreach(header IN ITEMS Entity EntityPool SceneManager PrefabFile ModelInstance System SystemManager TransformSystem
        EngineContext RuntimeLifecycleHooks RuntimeSystemRegistry RuntimeSettingsManager LocalizationManager LocalizationCatalogRegistry TimeManager FloatCurve DebugDraw
        AIBlackboard AIStateMachine AIBehaviorTree
        WorldComponents EventBindingSystem EntityIdRemapContext SceneEntityReference SaveGameManager GraphGameplayApi
        GraphAnimationNodes GraphProgressNodes GraphNavigationNodes GraphAudioNodes GraphSceneNodes GraphUINodes
        GraphAINodes GraphAnimatorNodes GraphAudioPlaybackNodes GraphCombatNodes GraphControllerNodes
        GraphEventNodes GraphInputNodes GraphNetworkNodes GraphPhysicsNodes GraphVFXNodes GraphGameplayTarget GraphGameplayLibrary
        ResourceHandle ResourceDependencySnapshot Skeleton Model MaterialInstance Sprite SpriteAnimation SpriteAtlas RHIPipeline
        ScriptableEntity NativeScriptRegistry NativeScriptComponent
        ActionCombatHelpers GameplayCombatSystem Platformer2DHelpers StrategyRpgHelpers
        CollisionCallbackComponent KinematicCharacterSystem PhysicsSystem SpatialBroadphase
        TriggerEvent TriggerCallbackComponent CharacterControllerComponent
        ActionTimelineSystem ActionTimelineEvents ActionTimelinePlayback Animation Bone
        AnimatorComponent AnimationEvaluator AnimationIK AnimationRetarget
        AnimatorStateMachine BlendTree1D BlendTree2D BoneMask RootMotion
        SplineComponent SplineCurve SplineDistanceTable SplineFollowerComponent
        SplineMeshComponent SplineMeshDeformCache SplinePlacement SplineFollowSystem SplineFrameTable SplineMeshDeformer
        PickingManager PostProcessInterface PostProcessTypes AutoExposure
        UILayout UIProjection UITextTexture UITween UISettingsMenuSystem
        RectTransformComponent UILayoutGroupComponent SpringArmComponent ThirdPersonControllerComponent
        AIBehaviorTreeAsset AIStateMachineAsset AIDecisionSystem NavigationSystem
        SpringArmSystem LZ4Compressor ModuleManager GraphAITask GraphSystem
        InputMap KeyChord InputManager AudioMixer
        NetworkAddress SocketTransport PacketStream PacketDispatcher NetworkConnection NetworkDriver
        NetworkRpc NetworkInterpolation NetworkPrediction
        ModelSubfolderHelper StartupResourceLoader CompositeVFXSystem
        ShaderCompiler PostProcessPipeline ScenePostProcessSettings SDLGPUTypes SDLGPURHI
        DirectX12Types DirectX12RHI DirectX12DescriptorAllocator DirectX12Texture)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/${header}HeaderCheck.cpp")
    file(GENERATE OUTPUT "${source}" CONTENT "#include \"${header}.h\"\n")
    target_sources(SDKConsumerCheck PRIVATE "${source}")
endforeach()

get_property(_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)

if(_multi_config)
    list(GET CMAKE_CONFIGURATION_TYPES 0 _config)
else()
    set(_config "${CMAKE_BUILD_TYPE}")
endif()

string(TOUPPER "${_config}" _config_upper)

get_target_property(_implib BamEngine::Engine
    "IMPORTED_IMPLIB_${_config_upper}")

get_target_property(_dll BamEngine::Engine
    "IMPORTED_LOCATION_${_config_upper}")

get_target_property(_definitions BamEngine::Engine
    INTERFACE_COMPILE_DEFINITIONS)

if(NOT EXISTS "${_implib}")
    message(FATAL_ERROR "Missing Engine import library: ${_implib}")
endif()

if(NOT EXISTS "${_dll}")
    message(FATAL_ERROR "Missing Engine DLL: ${_dll}")
endif()

message(STATUS "[SDK Check] Import library: ${_implib}")
message(STATUS "[SDK Check] DLL: ${_dll}")
message(STATUS "[SDK Check] Definitions: ${_definitions}")
