#pragma once

#include <cstddef>
#include <cstdint>

struct ImGuiContext;

namespace Editor
{
    using PanelImGuiMemAllocFuncV2 = void* (*)(std::size_t size, void* userData);
    using PanelImGuiMemFreeFuncV2 = void (*)(void* memory, void* userData);

    inline constexpr std::uint32_t PluginReferenceTimingKindCountV2 = 8;

    struct PluginReferenceTimingV2
    {
        std::uint64_t Samples;
        double LastMs;
        double TotalMs;
        double PeakMs;
    };

    struct PluginReferenceScanTimingV2
    {
        std::uint32_t Kind;
        std::int32_t Frame;
        std::uint64_t Directories;
        std::uint64_t Documents;
        std::uint64_t References;
        std::uint64_t Issues;
        double TraversalMs;
        double ReadParseMs;
        double ResolveMs;
        double RefreshViewMs;
    };

    struct PluginEngineTaskMetricsV2
    {
        std::uint32_t Size;
        std::uint64_t Outstanding;
        std::uint64_t Succeeded;
        std::uint64_t Failed;
        std::uint64_t ActiveSceneCount;
        std::uint64_t RegisteredPassCount;
        std::int32_t LastFrame;
        double LastFrameMs;
        double PeakFrameMs;
        PluginReferenceScanTimingV2 LastScan;
        PluginReferenceTimingV2 ByKind[PluginReferenceTimingKindCountV2];
    };

    struct PanelHostServicesV2
    {
        bool (*IsRightMouseButtonDown)();
        void (*GetEngineTaskMetrics)(PluginEngineTaskMetricsV2* metrics);
        void (*ResetAssetReferenceTimings)();
        bool (*SetGpuDrivenGeometry)(bool enabled);
        // level은 Engine::ELogLevel 값(Info=1, Warn=2, Error=3)이며 title과 message는 플러그인이 현지화한 UTF-8이다.
        void (*Notify)(const char* title, const char* message, std::uint32_t level);
        void (*OpenAsset)(const wchar_t* path);
        void (*RevealAsset)(const wchar_t* path);
        bool (*CanRepairAssetReferenceSource)(const wchar_t* path);
        // startTicks는 std::chrono::steady_clock::time_point::time_since_epoch().count()이다. scan은 null일 수 있다.
        void (*RecordAssetReferenceTiming)(std::uint32_t kind, std::int32_t frame, std::int64_t startTicks,
            const PluginReferenceScanTimingV2* scan);
    };

    // 에셋 이동 준비 중에만 유효하다. 경로 소유자(user)는 AfterCommit 실행이 끝날 때까지 살아 있어야 한다.
    struct PanelRelocationV2
    {
        void* Context;
        // 이동이 커밋되면 새 경로로 onRelocated를 호출한다. 이동 대상이 아니면 호출하지 않는다.
        void (*TrackPath)(void* context, const wchar_t* path, void (*onRelocated)(void* user, const wchar_t* path), void* user);
        void (*AfterCommit)(void* context, void (*action)(void* user), void* user);
    };

    enum class PanelCommandV2 : std::uint32_t
    {
        ShowReferences = 1,       // paths[0]의 참조 목록을 표시한다.
        RefreshReferenceScan = 2, // paths는 변경된 문서, flags 비트 0은 전체 스캔 요구이다.
    };

    inline constexpr std::uint32_t PanelCommandFullScanV2 = 1;

    // 패널 없는 Blank Editor 모듈 및 Runtime 모듈용 경량 라이프사이클 진입점 계약
    struct PluginLifecycleApiV1
    {
        std::uint32_t ApiVersion;   // 1
        bool (*Startup)();          // 모듈 로드 시 1회 호출 (nullptr 허용)
        void (*Shutdown)();         // 모듈 언로드/교체 전 1회 호출 (nullptr 허용)
    };

    inline constexpr const char* PluginLifecycleEntryPointName = "BamPlugin_GetLifecycleApiV1";
    using GetPluginLifecycleApiV1Fn = const PluginLifecycleApiV1* (*)();

    // 외부 패널/라이프사이클 DLL이 V1/V2 ABI 크기를 바꾸지 않고 MCP 조작 명령을 노출하는 선택적 C ABI 계약.
    // DLL 경계 밖으로 STL 컨테이너나 힙 포인터를 넘기지 않고 UTF-8 바이트 슬라이스 콜백만 사용한다.
    using PluginBridgeWriteOkFn = void (*)(void* responseContext, const char* resultJsonUtf8, std::size_t resultLen);
    using PluginBridgeWriteErrorFn = void (*)(
        void* responseContext,
        const char* appErrorCodeUtf8,
        const char* messageUtf8,
        std::int32_t jsonRpcCode);

    struct PluginBridgeInvokeV1
    {
        std::uint32_t StructSize;          // sizeof(PluginBridgeInvokeV1)
        const char* MethodUtf8;            // 호출된 메서드 이름
        const char* ParamsJsonUtf8;        // 직렬화된 JSON object 문자열 ("{...}")
        std::size_t ParamsJsonLen;
        const wchar_t* ProjectRootWide;    // 현재 프로젝트 루트 경로
        void* PanelInstance;               // TargetPanelId가 지정된 경우 해당 V2 패널의 CreatePanelV2 인스턴스 포인터 (없으면 nullptr)
        void* UserData;                    // 명령 등록 시 플러그인이 넘긴 컨텍스트
        void* ResponseContext;             // WriteOk / WriteError 호출 시 그대로 전달할 불투명 포인터
        PluginBridgeWriteOkFn WriteOk;
        PluginBridgeWriteErrorFn WriteError;
    };

    using InvokePluginBridgeCommandV1Fn = void (*)(const PluginBridgeInvokeV1* call);

    inline constexpr std::uint32_t PluginBridgeFlagReadOnlyV1     = 1u << 0;
    inline constexpr std::uint32_t PluginBridgeFlagSupportsUndoV1 = 1u << 1;

    struct PluginBridgeCommandDescV1
    {
        const char* MethodUtf8;            // 예: "plugin.user_panel_test.set_filter"
        const char* SummaryUtf8;           // MCP 툴 설명 (UTF-8)
        const char* InputSchemaJsonUtf8;   // JSON Schema 문자열 (nullptr이면 빈 object 스키마)
        const wchar_t* TargetPanelId;      // 특정 패널 인스턴스와 바인딩할 경우 PanelRegistrationV2::Id (모듈 전역이면 nullptr)
        std::uint32_t Flags;               // PluginBridgeFlag* 비트마스크
        InvokePluginBridgeCommandV1Fn Invoke;
        void* UserData;
    };

    struct PluginBridgeApiV1
    {
        std::uint32_t ApiVersion;          // 1
        std::uint32_t StructSize;          // sizeof(PluginBridgeApiV1)
        std::uint32_t CommandDescSize;     // sizeof(PluginBridgeCommandDescV1)
        std::uint32_t CommandCount;
        const PluginBridgeCommandDescV1* Commands;
    };

    inline constexpr const char* PluginBridgeEntryPointName = "BamPlugin_GetBridgeApiV1";
    using GetPluginBridgeApiV1Fn = const PluginBridgeApiV1* (*)() noexcept;

    struct PanelDrawContextV1
    {
        std::uint32_t FrameNumber;
        void (*TextInteger)(const char* labelKey, std::uint32_t value);
    };

    using DrawPanelV1 = void (*)(const PanelDrawContextV1&);

    struct PanelRegistrationV1
    {
        const wchar_t* Id;
        const char* TitleKey;
        DrawPanelV1 Draw;
    };

    struct PluginApiV1
    {
        std::uint32_t Size;
        std::uint32_t PanelSize;
        std::uint32_t DrawContextSize;
        std::uint32_t PanelCount;
        const PanelRegistrationV1* Panels;
    };

    using GetPluginApiV1 = const PluginApiV1* (*)() noexcept;

    struct PanelDrawContextV2
    {
        std::uint32_t FrameNumber;
        const PanelHostServicesV2* Host;
        ImGuiContext* ImGui;
        PanelImGuiMemAllocFuncV2 Allocate;
        PanelImGuiMemFreeFuncV2 Free;
        void* AllocatorData;
    };

    using CreatePanelV2 = void* (*)(const void* state, std::uint64_t stateSize);
    using DestroyPanelV2 = void (*)(void* instance);
    using GetPanelStateSizeV2 = std::uint64_t (*)(const void* instance);
    using CapturePanelStateV2 = bool (*)(const void* instance, void* state, std::uint64_t stateSize);
    using UpdatePanelV2 = void (*)(void* instance, float dt);
    using DrawPanelV2 = void (*)(void* instance, const PanelDrawContextV2& context);
    using SetWorkspaceFloatV2 = void (*)(void* context, const char* key, float value);
    using GetWorkspaceFloatV2 = float (*)(const void* context, const char* key, float defaultValue);

    struct PanelRegistrationV2
    {
        const wchar_t* Id;
        const char* TitleKey;
        float InitialWidth;
        float InitialHeight;
        std::uint32_t WindowFlags;
        std::uint32_t StateVersion;
        CreatePanelV2 Create;
        DestroyPanelV2 Destroy;
        GetPanelStateSizeV2 GetStateSize;
        CapturePanelStateV2 CaptureState;
        UpdatePanelV2 Update;
        DrawPanelV2 Draw;
        void (*SaveWorkspace)(const void* instance, void* context, SetWorkspaceFloatV2 setFloat);
        void (*RestoreWorkspace)(void* instance, const void* context, GetWorkspaceFloatV2 getFloat);
        // 아래 두 콜백은 선택 사항이며 null이면 호스트가 해당 기능을 건너뛴다.
        bool (*Command)(void* instance, PanelCommandV2 command, const wchar_t* const* paths, std::uint32_t pathCount,
            std::uint32_t flags);
        void (*PrepareRelocation)(void* instance, const PanelRelocationV2* relocation);
    };

    struct PluginApiV2
    {
        std::uint32_t Size;
        std::uint32_t PanelSize;
        std::uint32_t DrawContextSize;
        std::uint32_t HostServicesSize;
        std::uint32_t PanelCount;
        const PanelRegistrationV2* Panels;
    };

    using GetPluginApiV2 = const PluginApiV2* (*)() noexcept;
#if defined(_WIN32) && defined(_M_X64) && defined(_MSC_VER) && !defined(__clang__)
#define BAM_PLUGIN_SDK_STRING_IMPL(value) #value
#define BAM_PLUGIN_SDK_STRING(value) BAM_PLUGIN_SDK_STRING_IMPL(value)

#if defined(_DEBUG)
    inline constexpr char PluginSdkCompatibility[] = "bam-panel-v1-win64-msvc-"
        BAM_PLUGIN_SDK_STRING(_MSC_VER) "-debug";
#else
    inline constexpr char PluginSdkCompatibility[] = "bam-panel-v1-win64-msvc-"
        BAM_PLUGIN_SDK_STRING(_MSC_VER) "-release";
#endif

#undef BAM_PLUGIN_SDK_STRING
#undef BAM_PLUGIN_SDK_STRING_IMPL
#else
    inline constexpr char PluginSdkCompatibility[] = "";
#endif
    inline constexpr char PluginEntryV1[] = "BamGetPluginV1";
    inline constexpr char PluginEntryV2[] = "BamGetPluginV2";
}