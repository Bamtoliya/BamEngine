#pragma once

#include "EditorPanelPluginApi.h"
#include "PluginModule.h"

#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeCommandRegistry.h"
#endif

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Editor
{
    class PluginBridgeSession final
    {
    public:
        using PanelInstanceResolverFn = std::function<bool(std::wstring_view panelId, void*& outPanelInstance)>;

#if BAM_WITH_EDITOR_AUTOMATION
        static bool TryCreateFromApi(
            const PluginBridgeApiV1* api,
            std::string_view ownerPluginId,
            EBridgeCommandOrigin origin,
            PanelInstanceResolverFn panelResolver,
            std::shared_ptr<PluginBridgeSession>& outSession,
            std::string* outError = nullptr)
        {
            outSession.reset();
            if (!api)
                return true;

            if (ownerPluginId.empty() || origin == EBridgeCommandOrigin::Core)
            {
                if (outError)
                    *outError = "Plugin bridge registration requires a non-empty plugin identifier.";
                return false;
            }

            if (api->ApiVersion != 1 ||
                api->StructSize < sizeof(PluginBridgeApiV1) ||
                api->CommandDescSize < sizeof(PluginBridgeCommandDescV1) ||
                (api->CommandCount > 0 && !api->Commands))
            {
                if (outError)
                    *outError = "Incompatible PluginBridgeApiV1 header or null command table.";
                return false;
            }

            if (api->CommandCount == 0)
                return true;

            auto session = std::shared_ptr<PluginBridgeSession>(new PluginBridgeSession());
            session->m_Handles.reserve(api->CommandCount);

            std::unordered_set<std::string> seenMethodsLower;
            const auto* baseBytes = reinterpret_cast<const std::byte*>(api->Commands);

            for (std::uint32_t i = 0; i < api->CommandCount; ++i)
            {
                const auto* descPtr = reinterpret_cast<const PluginBridgeCommandDescV1*>(
                    baseBytes + static_cast<std::size_t>(i) * api->CommandDescSize);

                if (!descPtr->MethodUtf8 || !*descPtr->MethodUtf8 || !descPtr->Invoke)
                {
                    if (outError)
                        *outError = "PluginBridgeCommandDescV1 has an empty MethodUtf8 or null Invoke callback.";
                    return false;
                }

                std::string methodLower;
                for (const char* p = descPtr->MethodUtf8; *p; ++p)
                    methodLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
                if (!seenMethodsLower.insert(std::move(methodLower)).second)
                {
                    if (outError)
                        *outError = std::string("Duplicate plugin bridge command in table: ") + descPtr->MethodUtf8;
                    return false;
                }

                EditorBridgeCommandDescriptor regDesc;
                regDesc.Method = descPtr->MethodUtf8;
                regDesc.Summary = descPtr->SummaryUtf8 ? descPtr->SummaryUtf8 : "";
                regDesc.InputSchemaJson = (descPtr->InputSchemaJsonUtf8 && *descPtr->InputSchemaJsonUtf8)
                    ? descPtr->InputSchemaJsonUtf8
                    : "";
                regDesc.OwnerPluginId = std::string(ownerPluginId);
                regDesc.TargetPanelId = (descPtr->TargetPanelId && *descPtr->TargetPanelId)
                    ? std::wstring(descPtr->TargetPanelId)
                    : std::wstring{};
                regDesc.Origin = origin;
                regDesc.ReadOnly = (descPtr->Flags & PluginBridgeFlagReadOnlyV1) != 0;
                regDesc.SupportsUndo = (descPtr->Flags & PluginBridgeFlagSupportsUndoV1) != 0;

                const InvokePluginBridgeCommandV1Fn invokeFn = descPtr->Invoke;
                void* const userData = descPtr->UserData;
                const std::wstring targetPanelId = regDesc.TargetPanelId;
                PanelInstanceResolverFn resolverCopy = panelResolver;

                regDesc.Handler = [invokeFn, userData, targetPanelId, resolver = std::move(resolverCopy)](
                    const EditorBridgeCommandContext& context,
                    const BridgeJsonObject& params) -> BridgeRpcResponse
                {
                    void* panelInstance = nullptr;
                    if (!targetPanelId.empty())
                    {
                        if (!resolver || !resolver(targetPanelId, panelInstance))
                        {
                            return BridgeRpcResponse::Fail(
                                "PANEL_NOT_OPEN",
                                "Target plugin panel for command '" + std::string(context.Method) + "' is not open.");
                        }
                    }

                    struct ResponseCapture
                    {
                        bool Responded = false;
                        BridgeRpcResponse Response;
                    } capture;

                    const auto writeOk = +[](void* responseCtx, const char* resultUtf8, std::size_t resultLen)
                    {
                        auto* out = static_cast<ResponseCapture*>(responseCtx);
                        if (!out)
                            return;
                        out->Responded = true;
                        if (!resultUtf8 || resultLen == 0)
                        {
                            out->Response = BridgeRpcResponse::Ok(BridgeJson::Object());
                            return;
                        }
                        BridgeJsonValue parsed;
                        if (!BridgeJson::Parse(std::string_view(resultUtf8, resultLen), parsed))
                        {
                            out->Response = BridgeRpcResponse::Fail(
                                "PLUGIN_INVALID_RESULT_JSON",
                                "Plugin command returned malformed UTF-8 JSON.");
                            return;
                        }
                        if (parsed.get_if<BridgeJsonObject>())
                        {
                            out->Response = BridgeRpcResponse::Ok(std::move(parsed));
                        }
                        else
                        {
                            BridgeJsonObject wrapped;
                            wrapped["value"] = std::move(parsed);
                            out->Response = BridgeRpcResponse::Ok(BridgeJson::Object(std::move(wrapped)));
                        }
                    };

                    const auto writeError = +[](
                        void* responseCtx,
                        const char* appErrorCodeUtf8,
                        const char* messageUtf8,
                        std::int32_t jsonRpcCode)
                    {
                        auto* out = static_cast<ResponseCapture*>(responseCtx);
                        if (!out)
                            return;
                        out->Responded = true;
                        const std::string code = (appErrorCodeUtf8 && *appErrorCodeUtf8)
                            ? appErrorCodeUtf8
                            : "PLUGIN_COMMAND_ERROR";
                        const std::string msg = (messageUtf8 && *messageUtf8)
                            ? messageUtf8
                            : "Plugin bridge command failed.";
                        const int rpcCode = (jsonRpcCode != 0) ? static_cast<int>(jsonRpcCode) : -32000;
                        out->Response = BridgeRpcResponse::Fail(code, msg, rpcCode);
                    };

                    const std::string methodStr(context.Method);
                    const std::string paramsJson = BridgeJson::Dump(BridgeJson::Object(params), false);
                    const std::wstring projectRootWide = context.ProjectRoot.wstring();

                    PluginBridgeInvokeV1 call{};
                    call.StructSize = static_cast<std::uint32_t>(sizeof(PluginBridgeInvokeV1));
                    call.MethodUtf8 = methodStr.c_str();
                    call.ParamsJsonUtf8 = paramsJson.c_str();
                    call.ParamsJsonLen = paramsJson.size();
                    call.ProjectRootWide = projectRootWide.c_str();
                    call.PanelInstance = panelInstance;
                    call.UserData = userData;
                    call.ResponseContext = &capture;
                    call.WriteOk = writeOk;
                    call.WriteError = writeError;

                    invokeFn(&call);

                    if (!capture.Responded)
                        return BridgeRpcResponse::Ok(BridgeJson::Object());
                    return std::move(capture.Response);
                };

                const BridgeCommandHandle handle = EditorBridgeCommandRegistry::Register(std::move(regDesc));
                if (handle == InvalidBridgeCommandHandle)
                {
                    if (outError)
                        *outError = std::string("EditorBridgeCommandRegistry rejected command '") + descPtr->MethodUtf8 + "'.";
                    return false; // session 소멸자가 이미 등록된 핸들을 역순 해제하며 이전 세대를 자동 복원한다.
                }

                session->m_Handles.push_back(handle);
            }

            outSession = std::move(session);
            return true;
        }

        static bool TryCreateFromModule(
            const PluginModule& candidate,
            std::string_view ownerPluginId,
            EBridgeCommandOrigin origin,
            PanelInstanceResolverFn panelResolver,
            std::shared_ptr<PluginBridgeSession>& outSession,
            std::string* outError = nullptr)
        {
            outSession.reset();
            const auto sym = candidate.FindSymbol(PluginBridgeEntryPointName);
            if (!sym)
                return true;

            const auto getApi = reinterpret_cast<GetPluginBridgeApiV1Fn>(sym);
            const PluginBridgeApiV1* api = getApi ? getApi() : nullptr;
            if (!api)
            {
                if (outError)
                    *outError = "BamPlugin_GetBridgeApiV1 returned nullptr.";
                return false;
            }

            return TryCreateFromApi(api, ownerPluginId, origin, std::move(panelResolver), outSession, outError);
        }
#else
        static bool TryCreateFromModule(
            const PluginModule&,
            std::string_view,
            int,
            PanelInstanceResolverFn,
            std::shared_ptr<PluginBridgeSession>& outSession,
            std::string* = nullptr)
        {
            outSession.reset();
            return true;
        }
#endif

        ~PluginBridgeSession()
        {
#if BAM_WITH_EDITOR_AUTOMATION
            for (auto it = m_Handles.rbegin(); it != m_Handles.rend(); ++it)
            {
                if (*it != InvalidBridgeCommandHandle)
                    EditorBridgeCommandRegistry::Unregister(*it);
            }
#endif
        }

        PluginBridgeSession(const PluginBridgeSession&) = delete;
        PluginBridgeSession& operator=(const PluginBridgeSession&) = delete;

        [[nodiscard]] std::size_t GetCommandCount() const noexcept
        {
#if BAM_WITH_EDITOR_AUTOMATION
            return m_Handles.size();
#else
            return 0;
#endif
        }

    private:
        PluginBridgeSession() = default;

#if BAM_WITH_EDITOR_AUTOMATION
        std::vector<BridgeCommandHandle> m_Handles;
#endif
    };
}
