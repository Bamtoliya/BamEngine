#include <SDL3/SDL_main.h>
#include "Macro.h"
#include "PlatformPath.h"
#include "ModuleManager.h"
#include "RuntimePluginManager.h"
#include "ProjectDescriptor.h"
#include "Functions.h"
#include "Unicode.h"
#include <SDL3/SDL.h>
#include <memory>
#include <algorithm>
#include <cctype>
#include "InputManager.h"
#include "Logger.h"
#if !BAM_SHIPPING && BAM_WITH_SIMULATION_MODULE
#include "CartPoleEnvironment.h"
#include "SceneRLEnvironment.h"
#include "ArticulatedMotionRLEnvironment.h"
#include "VectorizedRLEnvironment.h"
#include "RLPolicy.h"
#include "RigParameterOptimizer.h"
#include "RLServer.h"
#endif
#include "ClientCliOptions.h"
#if BAM_WITH_AVATAR_MODULE
#include "BroadcastOutput.h"
#endif
#include "ConsoleRegistry.h"
#include "ClientGameRuntime.h"
#include "ClientStartupSplash.h"
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
#if !defined(__EMSCRIPTEN__)
#include "SDLGPURHI.h"
#include "VulkanRHI.h"
#endif
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "RuntimeSettingsManager.h"
#include "TextureReadbackPng.h"
#include "TimeManager.h"
#include <archive/ArchiveValue.h>
#include <glaze/json.hpp>
#include <chrono>
#include <fstream>
#include <vector>
#if defined(_WIN32)
#include "CrashHandler.h"
#endif

BEGIN(Client)

class Application final
{
public:
    Application() = default;
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    ~Application()
    {
#if BAM_WITH_AVATAR_MODULE
        if (m_BroadcastOutput)
        {
            m_BroadcastOutput->Shutdown();
            m_BroadcastOutput.reset();
        }
#endif
        if (Engine::RuntimeSettingsManager::IsCreated())
            Engine::RuntimeSettingsManager::Get().SetHostCallbacks({});

        m_ClientRuntime.Free();

        if (m_Window)
            SDL_DestroyWindow(m_Window);

        if (m_SDLInitialized)
            SDL_Quit();

        if (m_LoggerInitialized)
        {
#if defined(_WIN32)
            Engine::CrashHandler::Shutdown();
#endif
            Engine::Logger::Shutdown();
        }
    }

    Engine::EResult Initialize(const ClientCliOptions& cli = {})
    {
        m_Cli = cli;
        const auto startupBegan = std::chrono::steady_clock::now();
        ClientStartupSplash splash;
        const bool splashVisible = !m_Cli.IsAutomationMode() && splash.Show();

        // 1. 프로젝트 루트를 가장 먼저 확정하고 PlatformPath/CWD를 고정
        m_ProjectRoot = !m_Cli.ProjectRoot.empty()
            ? Engine::PlatformPath::Normalize(std::filesystem::path(Engine::Unicode::Utf8ToWide(m_Cli.ProjectRoot)))
            : ResolveProjectRoot();
        Engine::PlatformPath::SetProjectRoot(m_ProjectRoot);
        std::error_code rootEc;
        if (std::filesystem::exists(m_ProjectRoot / ".bam-client-package", rootEc) && !rootEc)
            Engine::PlatformPath::SetEngineRoot(m_ProjectRoot);
        rootEc.clear();
        std::filesystem::current_path(m_ProjectRoot, rootEc);

        // 2. 로거를 프로젝트 루트 기준으로 안전하게 초기화
        const auto logPath = m_ProjectRoot / "Logs" / "Client.log";
        if (!Engine::Logger::Initialize(logPath))
            return Engine::EResult::Fail;

        m_LoggerInitialized = true;
        if (rootEc)
            BAM_LOG(Warn, "Client", "Startup", "Could not set working directory to {}: {}", m_ProjectRoot.string(), rootEc.message());
        if (!m_Cli.IsAutomationMode() && !splashVisible)
            BAM_LOG(Warn, "Client", "Startup", "The BamEngine startup screen could not be shown.");
#if defined(_WIN32)
        Engine::CrashHandler::Initialize(m_ProjectRoot / "Logs" / "Crashes");
        Engine::CrashHandler::SetCustomContext("Host", "Client");
#endif

        if (!m_Cli.ScenePath.empty())
            m_ClientRuntime.SetStartupSceneOverride(m_Cli.ScenePath);

        if (const auto result = m_ClientRuntime.LoadProject(m_ProjectRoot); result != Engine::EResult::Success)
        {
            BAM_LOG(Error, "Client", "Startup", "LoadProject failed for '{}': {}", m_ProjectRoot.string(), Engine::ResultToString(result));
            return result;
        }

        SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            BAM_LOG(Error, "Client", "Application", "SDL_Init failed: {}", SDL_GetError());
            return Engine::EResult::Fail;
        }

        m_SDLInitialized = true;
        const auto& settings = m_ClientRuntime.GetProjectSettings();
        const auto& runtimeSettings = Engine::RuntimeSettingsManager::Get().GetAppliedSettings();
        const char* title = settings.WindowTitle.empty() ? "BamEngine Client" : settings.WindowTitle.c_str();
        SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
        if (m_Cli.TransparentBackground)
            windowFlags |= SDL_WINDOW_TRANSPARENT;
        if (runtimeSettings.Fullscreen && !m_Cli.IsAutomationMode())
            windowFlags |= SDL_WINDOW_FULLSCREEN;
        const int initialWidth = m_Cli.Width > 0 ? static_cast<int>(m_Cli.Width) : runtimeSettings.ResolutionWidth;
        const int initialHeight = m_Cli.Height > 0 ? static_cast<int>(m_Cli.Height) : runtimeSettings.ResolutionHeight;
        m_Window = SDL_CreateWindow(title, initialWidth, initialHeight, windowFlags);

        if (!m_Window)
        {
            BAM_LOG(Error, "Client", "Application", "SDL_CreateWindow failed: {}", SDL_GetError());
            return Engine::EResult::Fail;
        }

        int width = 0;
        int height = 0;
        if (!SDL_GetWindowSizeInPixels(m_Window, &width, &height) || width <= 0 || height <= 0)
            return Engine::EResult::Fail;

        Engine::ERHIType selectedRhi = Engine::DefaultHostRHIType();
        if (!m_Cli.RhiBackend.empty() && !Engine::ParseRHIType(m_Cli.RhiBackend, selectedRhi))
        {
            BAM_LOG(Error, "Client", "Startup", "Unsupported --rhi backend: '{}'", m_Cli.RhiBackend);
            return Engine::EResult::InvalidArgument;
        }

        const SDL_PropertiesID properties = SDL_GetWindowProperties(m_Window);
        if (!properties)
            return Engine::EResult::Fail;

        void* nativeWindowHandle = nullptr;
#if defined(_WIN32)
        HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(properties, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (!hwnd)
            return Engine::EResult::Fail;
        nativeWindowHandle = hwnd;
        splash.SetBounds(hwnd);
#else
        nativeWindowHandle = m_Window;
#endif

#if defined(_WIN32)
        DirectX12RHIDesc dx12Desc = {};
#endif
#if !defined(__EMSCRIPTEN__)
        SDLGPURHIDesc sdlgpuDesc = {};
#endif
        RHIDesc genericRhiDesc = {};

        Engine::RendererDesc rendererDesc = {};
        rendererDesc.rhiType = selectedRhi;
        switch (selectedRhi)
        {
#if defined(_WIN32)
        case Engine::ERHIType::DirectX12:
            dx12Desc.windowHandle = nativeWindowHandle;
            rendererDesc.rhiDesc = &dx12Desc;
            break;
#endif
#if !defined(__EMSCRIPTEN__)
        case Engine::ERHIType::Vulkan:
            genericRhiDesc.windowHandle = nativeWindowHandle;
            rendererDesc.rhiDesc = &genericRhiDesc;
            break;
        case Engine::ERHIType::SDLGPU:
            sdlgpuDesc.backendType = EGraphicsBackend::Vulkan;
            sdlgpuDesc.windowHandle = m_Window;
            rendererDesc.rhiDesc = &sdlgpuDesc;
            break;
#endif
        default:
            BAM_LOG(Error, "Client", "Startup", "RHI backend '{}' is not supported on this host.",
                Engine::RHITypeToString(selectedRhi));
            return Engine::EResult::NotImplemented;
        }
        rendererDesc.rhiDesc->width = static_cast<Engine::uint32>(width);
        rendererDesc.rhiDesc->height = static_cast<Engine::uint32>(height);
        rendererDesc.rhiDesc->isVSync = runtimeSettings.VSync;
        m_ClientRuntime.SetUIClipboardCallbacks(
            []() -> std::string { char* text = SDL_GetClipboardText(); std::string out = text ? text : ""; SDL_free(text); return out; },
            [](std::string_view text) { std::string copy(text); SDL_SetClipboardText(copy.c_str()); });

        Engine::EResult moduleLoadResult = Engine::EResult::Success;
        const auto initialized = m_ClientRuntime.Initialize(rendererDesc,
            [this, &moduleLoadResult] { moduleLoadResult = LoadGameModule(); },
            [&splash](ClientStartupStage stage) { splash.SetStage(stage); });
        if (Engine::IsFailure(moduleLoadResult))
        {
            BAM_LOG(Error, "Client", "Startup", "Aborting startup because GameModule failed to load: {}",
                Engine::ResultToString(moduleLoadResult));
            return moduleLoadResult;
        }
        if (initialized != Engine::EResult::Success)
            return initialized;

#if BAM_WITH_AVATAR_MODULE
        if (m_Cli.TransparentBackground || !m_Cli.BroadcastSpoutSender.empty())
        {
            Engine::Avatar::BroadcastOutputDesc bDesc{};
            bDesc.backend = !m_Cli.BroadcastSpoutSender.empty()
                ? Engine::Avatar::EBroadcastBackend::Spout2DX12
                : Engine::Avatar::EBroadcastBackend::WindowCapture;
            bDesc.senderName = m_Cli.BroadcastSpoutSender.empty() ? "BamEngineAvatar" : m_Cli.BroadcastSpoutSender;
            bDesc.width = static_cast<Engine::uint32>(width);
            bDesc.height = static_cast<Engine::uint32>(height);
            bDesc.transparentAlpha = m_Cli.TransparentBackground;

            std::string bErr;
            m_BroadcastOutput = Engine::Avatar::CreateBroadcastOutput(bDesc, bErr);
            if (m_BroadcastOutput)
            {
                BAM_LOG(Info, "Client", "Broadcast", "Broadcast output active: backend={}, sender='{}', {}x{}, transparent={}",
                    m_BroadcastOutput->GetBackendName(), bDesc.senderName, bDesc.width, bDesc.height, bDesc.transparentAlpha);
            }
            else
            {
                BAM_LOG(Warn, "Client", "Broadcast", "Requested broadcast backend unavailable ({}); continuing with standard window output.", bErr);
            }
        }
#endif

#if !BAM_SHIPPING
        for (const auto& cmd : m_Cli.ExecCommands)
        {
            const auto execRes = Engine::ConsoleRegistry::Get().ExecuteLine(cmd, false);
            for (const auto& line : execRes.OutputLines)
            {
                if (execRes.Succeeded())
                    BAM_LOG(Info, "Client", "Console", "{}", line);
                else
                    BAM_LOG(Warn, "Client", "Console", "{}", line);
            }
        }
#endif

        if (Engine::RuntimeSettingsManager::IsCreated())
        {
            Engine::RuntimeSettingsHostCallbacks callbacks;
            callbacks.ApplyDisplay = [this](std::int32_t reqWidth, std::int32_t reqHeight, bool fullscreen) -> Engine::EResult
            {
                if (!m_Window)
                    return Engine::EResult::Fail;
                if (!SDL_SetWindowFullscreen(m_Window, fullscreen))
                    return Engine::EResult::Fail;
                if (!fullscreen && !SDL_SetWindowSize(m_Window, reqWidth, reqHeight))
                    return Engine::EResult::Fail;
                return Engine::EResult::Success;
            };
            Engine::RuntimeSettingsManager::Get().SetHostCallbacks(std::move(callbacks));
        }

        splash.SetStage(ClientStartupStage::FirstFrame);
        if (!SDL_ShowWindow(m_Window))
        {
            BAM_LOG(Error, "Client", "Startup", "SDL_ShowWindow failed: {}", SDL_GetError());
            return Engine::EResult::Fail;
        }
#if defined(_WIN32)
        splash.SetBounds(hwnd);
#endif

        if (!SDL_GetWindowSizeInPixels(m_Window, &width, &height) || width <= 0 || height <= 0)
        {
            BAM_LOG(Error, "Client", "Startup", "Could not determine the visible game window size: {}", SDL_GetError());
            SDL_HideWindow(m_Window);
            return Engine::EResult::Fail;
        }

        auto& time = Engine::TimeManager::Get();
        time.ResetFrameClock();
        const auto firstFrame = m_ClientRuntime.RunFrame(static_cast<Engine::uint32>(width),
            static_cast<Engine::uint32>(height), {}, false, false);
        if (firstFrame != Engine::EResult::Success)
        {
            BAM_LOG(Error, "Client", "Startup", "First game frame failed: {}", Engine::ResultToString(firstFrame));
            SDL_HideWindow(m_Window);
            return firstFrame;
        }

        // Keep the splash visible while the initial D3D12 frame finishes on the GPU.
        auto* dx12 = static_cast<Engine::DirectX12RHI*>(Engine::Renderer::Get().GetRHI());
        const auto presented = dx12->WaitForGPU();
        if (presented != Engine::EResult::Success)
        {
            BAM_LOG(Error, "Client", "Startup", "The GPU did not complete the first game frame: {}", Engine::ResultToString(presented));
            SDL_HideWindow(m_Window);
            return presented;
        }

        splash.Hide();
        m_ExecutedFrames = 1;
        SubmitBroadcastFrameIfActive();
        DrainLogs();
        time.ResetFrameClock();
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startupBegan);
        BAM_LOG(Info, "Client", "Startup", "First game frame completed after {} ms.", millis.count());
        return Engine::EResult::Success;
    }

    Engine::EResult Run()
    {
        if (m_Cli.IsAutomationMode())
        {
            const Engine::uint32 targetFrames = m_Cli.EffectiveFrameCount();
            bool shouldQuit = false;
            while (!shouldQuit && m_ExecutedFrames < targetFrames)
            {
                const Engine::EResult result = RunFrame(shouldQuit);
                DrainLogs();
                if (result != Engine::EResult::Success)
                    return result;
                ++m_ExecutedFrames;
            }

            if (auto* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr)
            {
                auto* dx12 = static_cast<Engine::DirectX12RHI*>(rhi);
                const auto waited = dx12->WaitForGPU();
                if (waited != Engine::EResult::Success)
                {
                    BAM_LOG(Error, "Client", "Automation", "WaitForGPU failed before capture: {}", Engine::ResultToString(waited));
                    return waited;
                }
            }

            if (!m_Cli.ScreenshotPath.empty())
            {
                const auto& targetName = m_ClientRuntime.GetRenderPipeline().GetLastColorTargetName();
                auto* rt = (!targetName.empty() && Engine::RenderTargetManager::IsCreated())
                    ? Engine::RenderTargetManager::Get().GetRenderTarget(targetName)
                    : nullptr;
                auto* texture = rt ? rt->GetTexture() : nullptr;
                auto* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
                const std::filesystem::path outPath(Engine::Unicode::Utf8ToWide(m_Cli.ScreenshotPath));
                m_CaptureResult = Engine::SaveTextureToPng(rhi, texture, outPath, true, true);
                if (!m_CaptureResult.Succeeded())
                {
                    BAM_LOG(Error, "Client", "Automation", "Screenshot capture failed ({}): {}",
                        m_Cli.ScreenshotPath, m_CaptureResult.Error);
                    return Engine::EResult::Fail;
                }
                BAM_LOG(Info, "Client", "Automation", "Saved screenshot ({}x{}) to {}",
                    m_CaptureResult.Width, m_CaptureResult.Height, m_Cli.ScreenshotPath);
            }

            if (m_Cli.ExitAfterFrames || !m_Cli.ScreenshotPath.empty())
                return Engine::EResult::Success;
        }

        bool shouldQuit = false;
        while (!shouldQuit)
        {
            const Engine::EResult result = RunFrame(shouldQuit);
            if (result != Engine::EResult::Success)
                return result;
        }

        return Engine::EResult::Success;
    }

    void WriteAutomationLogJsonIfRequested(bool overallOk, Engine::EResult finalResult)
    {
        if (m_Cli.LogJsonPath.empty())
            return;
        if (m_LoggerInitialized)
            DrainLogs();

        using JsonValue = archive::detail::ArchiveValue;
        using JsonObject = JsonValue::object_t;
        using JsonArray = JsonValue::array_t;

        auto makeStr = [](std::string s) { JsonValue v; v.data = std::move(s); return v; };
        auto makeBool = [](bool b) { JsonValue v; v.data = b; return v; };
        auto makeUint = [](std::uint64_t u) { JsonValue v; v.data = u; return v; };
        auto makeObj = [](JsonObject o) { JsonValue v; v.data = std::move(o); return v; };
        auto makeArr = [](JsonArray a) { JsonValue v; v.data = std::move(a); return v; };

        auto levelName = [](Engine::ELogLevel level) -> const char*
        {
            switch (level)
            {
            case Engine::ELogLevel::Trace: return "trace";
            case Engine::ELogLevel::Info: return "info";
            case Engine::ELogLevel::Warn: return "warn";
            case Engine::ELogLevel::Error: return "error";
            case Engine::ELogLevel::Fatal: return "fatal";
            default: return "info";
            }
        };

        std::uint64_t infoCount = 0, warnCount = 0, errorCount = 0, fatalCount = 0;
        JsonArray entries;
        for (const auto& entry : m_CapturedLogs)
        {
            switch (entry.Level)
            {
            case Engine::ELogLevel::Info: ++infoCount; break;
            case Engine::ELogLevel::Warn: ++warnCount; break;
            case Engine::ELogLevel::Error: ++errorCount; break;
            case Engine::ELogLevel::Fatal: ++fatalCount; break;
            default: break;
            }
            if (entry.Level >= Engine::ELogLevel::Warn)
            {
                JsonObject item;
                item["level"] = makeStr(levelName(entry.Level));
                item["source"] = makeStr(entry.Source);
                item["category"] = makeStr(entry.Category);
                item["message"] = makeStr(entry.Message);
                entries.push_back(makeObj(std::move(item)));
            }
        }

        JsonObject screenshotObj;
        screenshotObj["requested"] = makeBool(!m_Cli.ScreenshotPath.empty());
        screenshotObj["succeeded"] = makeBool(m_CaptureResult.Succeeded());
        screenshotObj["path"] = makeStr(m_Cli.ScreenshotPath);
        screenshotObj["width"] = makeUint(m_CaptureResult.Width);
        screenshotObj["height"] = makeUint(m_CaptureResult.Height);
        if (!m_CaptureResult.Error.empty())
            screenshotObj["error"] = makeStr(m_CaptureResult.Error);

        JsonObject logSummary;
        logSummary["info"] = makeUint(infoCount);
        logSummary["warn"] = makeUint(warnCount);
        logSummary["error"] = makeUint(errorCount);
        logSummary["fatal"] = makeUint(fatalCount);
        logSummary["dropped"] = makeUint(m_DroppedLogCount);

        JsonObject root;
        root["ok"] = makeBool(overallOk);
        root["result"] = makeStr(Engine::ResultToString(finalResult));
        root["projectRoot"] = makeStr(Engine::Unicode::WideToUtf8(m_ProjectRoot.wstring()));
        root["scene"] = makeStr(m_Cli.ScenePath.empty() ? m_ClientRuntime.GetProjectSettings().StartupScenePath : m_Cli.ScenePath);
        root["framesExecuted"] = makeUint(m_ExecutedFrames);
        root["screenshot"] = makeObj(std::move(screenshotObj));
        root["logSummary"] = makeObj(std::move(logSummary));
        root["warningsAndErrors"] = makeArr(std::move(entries));

        const std::filesystem::path logOutPath(Engine::Unicode::Utf8ToWide(m_Cli.LogJsonPath));
        if (!logOutPath.parent_path().empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(logOutPath.parent_path(), ec);
        }

        std::string encoded;
        constexpr auto opts = glz::opts{ .prettify = true, .indentation_width = 2 };
        if (!glz::write<opts>(makeObj(std::move(root)), encoded))
        {
            std::ofstream out(logOutPath, std::ios::binary);
            if (out)
                out << encoded << '\n';
        }
    }

    Engine::EResult RunFrame(bool& shouldQuit)
    {
        shouldQuit = false;
        if (!m_Window)
            return Engine::EResult::InvalidArgument;

        SDL_Event event = {};
        while (SDL_PollEvent(&event))
        {
            Engine::InputManager::Get().ProcessEvent(event);

            if (event.type == SDL_EVENT_TEXT_INPUT && event.text.text && m_ClientRuntime.HasFocusedTextInput())
            {
                m_ClientRuntime.ForwardImeComposition("", false);
                m_ClientRuntime.ForwardTextInput(event.text.text);
            }
            else if (event.type == SDL_EVENT_TEXT_EDITING && m_ClientRuntime.HasFocusedTextInput())
            {
                m_ClientRuntime.ForwardImeComposition(event.edit.text ? event.edit.text : "", false);
            }

            if (event.type == SDL_EVENT_QUIT)
                shouldQuit = true;

            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(m_Window))
                shouldQuit = true;
        }

        if (shouldQuit)
            return Engine::EResult::Success;

        if (SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED)
            return m_ClientRuntime.RunFrame(0, 0, {}, false, false);

        int width = 0;
        int height = 0;
        if (!SDL_GetWindowSizeInPixels(m_Window, &width, &height))
            return Engine::EResult::Fail;

        if (width <= 0 || height <= 0)
            return m_ClientRuntime.RunFrame(0, 0, {}, false, false);

        int logicalWidth = 0;
        int logicalHeight = 0;
        if (!SDL_GetWindowSize(m_Window, &logicalWidth, &logicalHeight))
            return Engine::EResult::Fail;

        const auto frameResult = m_ClientRuntime.RunFrame(static_cast<Engine::uint32>(width), static_cast<Engine::uint32>(height),
            glm::vec2(logicalWidth, logicalHeight), SDL_GetKeyboardFocus() == m_Window, SDL_GetMouseFocus() == m_Window);
        if (frameResult == Engine::EResult::Success)
            SubmitBroadcastFrameIfActive();

        const bool uiTextFocused = (SDL_GetKeyboardFocus() == m_Window) && m_ClientRuntime.HasFocusedTextInput();
        if (uiTextFocused)
        {
            if (!SDL_TextInputActive(m_Window))
                SDL_StartTextInput(m_Window);
            glm::vec4 normRect(0.0f);
            if (m_ClientRuntime.TryGetFocusedTextInputNormalizedRect(normRect))
            {
                SDL_Rect area{
                    static_cast<int>(normRect.x * static_cast<float>(logicalWidth)),
                    static_cast<int>(normRect.y * static_cast<float>(logicalHeight)),
                    (std::max)(1, static_cast<int>(normRect.z * static_cast<float>(logicalWidth))),
                    (std::max)(1, static_cast<int>(normRect.w * static_cast<float>(logicalHeight)))
                };
                SDL_SetTextInputArea(m_Window, &area, 0);
            }
        }
        else if (SDL_TextInputActive(m_Window))
        {
            SDL_StopTextInput(m_Window);
        }
        return frameResult;
    }

private:
    void SubmitBroadcastFrameIfActive()
    {
#if BAM_WITH_AVATAR_MODULE
        if (!m_BroadcastOutput)
            return;
        const auto& targetName = m_ClientRuntime.GetRenderPipeline().GetLastColorTargetName();
        auto* rt = (!targetName.empty() && Engine::RenderTargetManager::IsCreated())
            ? Engine::RenderTargetManager::Get().GetRenderTarget(targetName)
            : nullptr;
        auto* texture = rt ? rt->GetTexture() : nullptr;
        const double nowSec = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetTotalTime() : 0.0;
        (void)m_BroadcastOutput->SubmitFrame(texture, ++m_BroadcastFrameCounter, nowSec);
#endif
    }

    Engine::EResult LoadGameModule()
    {
        const auto exeDir = Engine::PlatformPath::GetExecutableDirectory();
        std::error_code ec;

        // 1. .bamproject에 선언된 프로젝트 전용 Runtime 모듈 우선 로드
        auto projectFile = Engine::ProjectDescriptor::FindProjectFile(m_ProjectRoot);
        if (projectFile.empty() && m_ProjectRoot != exeDir)
            projectFile = Engine::ProjectDescriptor::FindProjectFile(exeDir);

        Engine::ProjectDescriptor desc;
        const bool hasProjectDescriptor = !projectFile.empty() &&
            Engine::ProjectDescriptor::LoadFromFile(projectFile, desc);

        // 0. .bamproject에 선언된 EnabledPlugins 런타임 플러그인 자동 로드
        if (hasProjectDescriptor && !desc.EnabledPlugins.empty())
        {
            const auto summary = Engine::RuntimePluginManager::Get().LoadEnabledPlugins(
                m_ProjectRoot, desc.EnabledPlugins, { exeDir / L"Plugins", exeDir / L"BuiltinPlugins" });
            if (!summary.FailedPluginErrors.empty())
            {
                for (const auto& err : summary.FailedPluginErrors)
                    BAM_LOG(Error, "Client", "Plugin", "Runtime plugin load error: {}", err);
                return Engine::EResult::Fail;
            }
        }

        if (hasProjectDescriptor && !desc.Modules.empty())
        {
            const bool packaged = std::filesystem::is_regular_file(
                m_ProjectRoot / ".bam-client-package", ec);

            ec.clear();

            const auto engineRoot = Engine::PlatformPath::GetEngineRoot();

            const bool isEngineRootProject = !engineRoot.empty() &&
                Engine::PlatformPath::Normalize(m_ProjectRoot) ==
                Engine::PlatformPath::Normalize(engineRoot);

            for (const auto& mod : desc.ResolveModules(m_ProjectRoot))
            {
                std::string lowerType = mod.Type;

                std::transform(lowerType.begin(), lowerType.end(), lowerType.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

                if (!lowerType.empty() && lowerType != "runtime")
                    continue;

                const std::wstring modNameW = Engine::Unicode::Utf8ToWide(mod.Name);
                const std::filesystem::path dllName = modNameW + L".dll";

                const std::filesystem::path modulePath =
                    (packaged || isEngineRootProject)
                    ? (exeDir / dllName)
                    : mod.BinaryPath;

                ec.clear();

                if (!std::filesystem::is_regular_file(modulePath, ec))
                {
                    BAM_LOG(Error, "Client", "Module",
                        "Required project module '{}' was not found: {}",
                        mod.Name, modulePath.string());

                    return Engine::EResult::FileNotFound;
                }

                const Engine::EResult result = Engine::ModuleManager::Get().LoadModule(modNameW, modulePath);

                if (Engine::IsFailure(result))
                {
                    BAM_LOG(Error, "Client", "Module",
                        "Failed to load project module '{}' from {}: {}",
                        mod.Name, modulePath.string(), Engine::ResultToString(result));

                    return result;
                }

                BAM_LOG(Info, "Client", "Module",
                    "Loaded project module '{}' from {}",
                    mod.Name, modulePath.string());
            }

            return Engine::EResult::Success;
        }

        // 2. 하위 호환: 기본 GameModule.dll 로드
        std::filesystem::path modulePath = exeDir / L"GameModule.dll";
        bool exists = std::filesystem::exists(modulePath, ec);
        if (ec)
        {
            BAM_LOG(Error, "Client", "Module", "Failed to inspect GameModule path {}: {}", modulePath.string(), ec.message());
            return Engine::EResult::Fail;
        }

        if (!exists && m_ProjectRoot != exeDir)
        {
            modulePath = m_ProjectRoot / L"GameModule.dll";
            exists = std::filesystem::exists(modulePath, ec);
            if (ec)
            {
                BAM_LOG(Error, "Client", "Module", "Failed to inspect GameModule path {}: {}", modulePath.string(), ec.message());
                return Engine::EResult::Fail;
            }
        }

        if (!exists)
        {
            BAM_LOG(Warn, "Client", "Module", "GameModule.dll not found (optional); continuing without game module.");
            return Engine::EResult::Success;
        }

        const Engine::EResult result = Engine::ModuleManager::Get().LoadModule(L"GameModule", modulePath);
        if (Engine::IsFailure(result))
        {
            BAM_LOG(Error, "Client", "Module", "Failed to load GameModule from {}: {}",
                modulePath.string(), Engine::ResultToString(result));
            return result;
        }

        BAM_LOG(Info, "Client", "Module", "Loaded GameModule from {}", modulePath.string());
        return Engine::EResult::Success;
    }

private:
    std::filesystem::path ResolveProjectRoot() const
    {
        auto exeDir = Engine::PlatformPath::GetExecutableDirectory();
        while (!exeDir.empty() && exeDir != exeDir.root_path() && exeDir.filename().empty())
            exeDir = exeDir.parent_path();

        std::error_code ec;
        // 1. 배포 환경: 실행 파일 옆에 패키지 마커(.bam-client-package) 또는 Config/Project.json이 있는 경우
        if (std::filesystem::exists(exeDir / ".bam-client-package", ec) ||
            std::filesystem::exists(exeDir / "Config" / "Project.json", ec))
        {
            return exeDir;
        }
        // 2. 개발 환경: 상위 부모 디렉터리를 거슬러 올라가며 마커(Config/Project.json 또는 .bam) 탐색
        std::filesystem::path cur = exeDir;
        for (int i = 0; i < 7; ++i)
        {
            ec.clear();
            if (std::filesystem::exists(cur / "Config" / "Project.json", ec) ||
                std::filesystem::exists(cur / ".bam", ec))
            {
                return cur;
            }
            if (!cur.has_parent_path() || cur.parent_path() == cur) break;
            cur = cur.parent_path();
        }
        return exeDir;
    }
    void DrainLogs()
    {
        auto batch = Engine::Logger::DrainPendingEntries();
        m_DroppedLogCount += batch.DroppedCount;
        for (auto& entry : batch.Entries)
            m_CapturedLogs.push_back(std::move(entry));
    }

private:
    SDL_Window* m_Window = nullptr;
    ClientGameRuntime m_ClientRuntime;
    ClientCliOptions m_Cli;
#if BAM_WITH_AVATAR_MODULE
    std::unique_ptr<Engine::Avatar::IBroadcastOutput> m_BroadcastOutput;
    Engine::uint64 m_BroadcastFrameCounter = 0;
#endif
    Engine::TexturePngCaptureResult m_CaptureResult;
    std::vector<Engine::LogEntry> m_CapturedLogs;
    std::uint64_t m_DroppedLogCount = 0;
    Engine::uint32 m_ExecutedFrames = 0;
    bool m_SDLInitialized = false;
    bool m_LoggerInitialized = false;
    std::filesystem::path m_ProjectRoot;
};

END

int main(int argc, char* argv[])
{
    Client::ClientCliOptions cliOptions;
#if !BAM_SHIPPING
    std::string cliError;
    if (!Client::ParseClientCliOptions(argc, argv, cliOptions, cliError))
    {
        fmt::print(stderr, "Client CLI error: {}\n", cliError);
        return 1;
    }

    // ── 강화학습 헤드리스 모드 (--rl 또는 --headless-rl) ──
    if (cliOptions.HeadlessRL)
    {
#if !BAM_WITH_SIMULATION_MODULE
        fmt::print(stderr, "Headless RL mode (--rl) requires BAMENGINE_WITH_SIMULATION_MODULE=ON.\n");
        return 1;
#else
        Engine::RLServer server;
        auto makeArticulatedConfig = [](bool dynamicBalance) -> Engine::ArticulatedMotionRLConfig
        {
            Engine::ArticulatedMotionRLConfig cfg{};
            if (dynamicBalance)
            {
                cfg.Name = "ArticulatedBalance-v0";
                cfg.Mode = Engine::EArticulatedTaskMode::DynamicBalance;
                cfg.RootIsStatic = false;
            }
            return cfg;
        };

        if (!cliOptions.RLOptimizeRigOutPath.empty())
        {
            const bool isBalance = (cliOptions.RLEnv == "articulated_balance");
            Engine::ArticulatedMotionRLConfig baseCfg = makeArticulatedConfig(isBalance);

            std::unique_ptr<Engine::IRLPolicy> policy;
            if (!cliOptions.RLEvalPolicyPath.empty())
            {
                std::string policyErr;
                policy = Engine::LoadRLPolicyFromFile(cliOptions.RLEvalPolicyPath, policyErr);
                if (!policy)
                {
                    fmt::print(stderr, "Failed to load RL policy '{}': {}\n", cliOptions.RLEvalPolicyPath, policyErr);
                    return 1;
                }
            }

            Engine::RigOptimizationSettings optSettings{};
            optSettings.evalSeed = cliOptions.RLSeed;
            optSettings.evalSteps = static_cast<Engine::int32>(cliOptions.RLSteps);
            optSettings.iterations = static_cast<Engine::int32>(cliOptions.RLOptIterations);

            const Engine::RigOptimizationComparisonReport report =
                Engine::RigParameterOptimizer::OptimizeAndCompare(baseCfg, policy.get(), optSettings);
            if (!report.succeeded)
            {
                fmt::print(stderr, "Rig parameter optimization failed: {}\n", report.errorMessage);
                return 1;
            }

            std::string saveErr;
            if (!report.overrideAsset.SaveToFile(cliOptions.RLOptimizeRigOutPath, saveErr))
            {
                fmt::print(stderr, "Failed to save rig override '{}': {}\n", cliOptions.RLOptimizeRigOutPath, saveErr);
                return 1;
            }

            const auto& bestJ = report.overrideAsset.jointOverrides.front();
            fmt::print("=====================================================\n");
            fmt::print("  BamEngine Rig PD Parameter Optimization Comparison\n");
            fmt::print("  Env: {} | Policy: {} | Iters: {} | Seed: {}\n", baseCfg.Name,
                policy ? cliOptions.RLEvalPolicyPath : "(Baseline PD Reference Tracker)", cliOptions.RLOptIterations, cliOptions.RLSeed);
            fmt::print("  [Baseline ] reward={:.3f}, poseErr={:.4f} rad, torqueCost={:.4f}, score={:.3f}\n",
                report.baseline.totalReward, report.baseline.meanPoseError, report.baseline.meanTorqueCost, report.baseline.objectiveScore);
            fmt::print("  [Optimized] reward={:.3f}, poseErr={:.4f} rad, torqueCost={:.4f}, score={:.3f} (improved={})\n",
                report.optimized.totalReward, report.optimized.meanPoseError, report.optimized.meanTorqueCost, report.optimized.objectiveScore,
                report.improved ? "true" : "false");
            fmt::print("  Best Joint PD: freq={:.2f} Hz, damp={:.2f}, maxTorque={:.1f} Nm\n",
                bestJ.frequency, bestJ.damping, bestJ.maxTorque);
            fmt::print("  Saved non-destructive override: {}\n", cliOptions.RLOptimizeRigOutPath);
            fmt::print("=====================================================\n");
            return 0;
        }

        if (!cliOptions.RLEvalPolicyPath.empty())
        {
            std::shared_ptr<Engine::IRLEnvironment> env;
            if (cliOptions.RLEnv == "scene_nav")
                env = std::make_shared<Engine::SceneRLEnvironment>();
            else if (cliOptions.RLEnv == "articulated_track")
                env = std::make_shared<Engine::ArticulatedMotionRLEnvironment>(makeArticulatedConfig(false));
            else if (cliOptions.RLEnv == "articulated_balance")
                env = std::make_shared<Engine::ArticulatedMotionRLEnvironment>(makeArticulatedConfig(true));
            else
                env = std::make_shared<Engine::CartPoleEnvironment>();

            env->Initialize();

            std::string policyErr;
            auto policy = Engine::LoadRLPolicyFromFile(cliOptions.RLEvalPolicyPath, policyErr);
            if (!policy)
            {
                fmt::print(stderr, "Failed to load RL policy '{}': {}\n", cliOptions.RLEvalPolicyPath, policyErr);
                return 1;
            }

            const Engine::RLPolicyEvalReport report = Engine::EvaluateRLPolicy(
                *env, *policy, cliOptions.RLSeed, static_cast<Engine::int32>(cliOptions.RLSteps));
            if (!report.succeeded)
            {
                fmt::print(stderr, "RL policy evaluation failed: {}\n", report.errorMessage);
                return 1;
            }

            fmt::print("=====================================================\n");
            fmt::print("  BamEngine C++ RL Policy Playback\n");
            fmt::print("  Env: {} | Backend: {} | Policy: {}\n", env->GetName(), policy->GetBackendName(), cliOptions.RLEvalPolicyPath);
            fmt::print("  Seed: {} | Steps: {} | Reward: {:.3f} | MeanPoseErr: {:.4f} rad\n",
                cliOptions.RLSeed, report.stepsExecuted, report.totalReward, report.meanPoseError);
            fmt::print("  Inference: mean={:.4f} ms, p95={:.4f} ms | SimThroughput: {:.1f} steps/s\n",
                report.meanInferenceMs, report.p95InferenceMs, report.stepsPerSecond);
            fmt::print("=====================================================\n");
            return 0;
        }

        if (cliOptions.RLNumEnvs > 1u)
        {
            std::shared_ptr<Engine::VectorizedRLEnvironment> vecEnv;
            if (cliOptions.RLEnv == "scene_nav")
                vecEnv = Engine::VectorizedRLEnvironment::CreateSceneNavigation(cliOptions.RLNumEnvs, true);
            else if (cliOptions.RLEnv == "articulated_track")
                vecEnv = Engine::VectorizedRLEnvironment::CreateArticulatedMotion(cliOptions.RLNumEnvs, makeArticulatedConfig(false), true);
            else if (cliOptions.RLEnv == "articulated_balance")
                vecEnv = Engine::VectorizedRLEnvironment::CreateArticulatedMotion(cliOptions.RLNumEnvs, makeArticulatedConfig(true), true);
            else
                vecEnv = Engine::VectorizedRLEnvironment::CreateCartPole(cliOptions.RLNumEnvs, true);

            if (!vecEnv)
            {
                fmt::print(stderr, "Failed to create vectorized RL environment: {}\n", cliOptions.RLEnv);
                return 1;
            }
            vecEnv->Initialize();
            server.SetVectorizedEnvironment(std::move(vecEnv));
        }
        else
        {
            std::shared_ptr<Engine::IRLEnvironment> env;
            if (cliOptions.RLEnv == "scene_nav")
                env = std::make_shared<Engine::SceneRLEnvironment>();
            else if (cliOptions.RLEnv == "articulated_track")
                env = std::make_shared<Engine::ArticulatedMotionRLEnvironment>(makeArticulatedConfig(false));
            else if (cliOptions.RLEnv == "articulated_balance")
                env = std::make_shared<Engine::ArticulatedMotionRLEnvironment>(makeArticulatedConfig(true));
            else
                env = std::make_shared<Engine::CartPoleEnvironment>();

            env->Initialize();
            server.SetEnvironment(std::move(env));
        }

        if (!server.Start(cliOptions.RLPort))
        {
            fmt::print(stderr, "Failed to start BamEngine RLServer on 127.0.0.1:{}\n", cliOptions.RLPort);
            return 1;
        }

        fmt::print("=====================================================\n");
        fmt::print("  BamEngine RLServer running on 127.0.0.1:{}\n", cliOptions.RLPort);
        fmt::print("  Env: {} | NumEnvs: {} | Mode: {}\n", cliOptions.RLEnv, cliOptions.RLNumEnvs,
            cliOptions.RLNumEnvs > 1u ? "vectorized" : "single");
        fmt::print("  Waiting for Python gymnasium client... (Ctrl+C to stop)\n");
        fmt::print("=====================================================\n");

        while (server.IsRunning())
        {
            if (server.AcceptClient())
                server.ServeClient();
        }
        return 0;
#endif
    }
#else
    (void)argc;
    (void)argv;
#endif

    SDL_SetMainReady();

    Client::Application application;
    Engine::EResult result = application.Initialize(cliOptions);

    if (result == Engine::EResult::Success)
        result = application.Run();

    application.WriteAutomationLogJsonIfRequested(result == Engine::EResult::Success, result);

    if (result != Engine::EResult::Success)
    {
        fmt::print(stderr, "Client failed: {}\n", Engine::ResultToString(result));
        return 1;
    }

    return 0;
}
