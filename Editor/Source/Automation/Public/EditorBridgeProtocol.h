#pragma once

#include <archive/ArchiveValue.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace Editor
{
    using BridgeJsonValue = archive::detail::ArchiveValue;
    using BridgeJsonObject = BridgeJsonValue::object_t;
    using BridgeJsonArray = BridgeJsonValue::array_t;

    struct ParsedBridgeRpcRequest
    {
        bool Valid = false;
        int HttpStatus = 200;
        std::string HttpStatusText = "OK";
        int JsonRpcErrorCode = 0;
        std::string ErrorCode;
        std::string ErrorMessage;

        BridgeJsonValue Id;
        std::string Method;
        BridgeJsonObject Params;
    };

    struct BridgeRpcResponse
    {
        bool Succeeded = false;
        BridgeJsonValue Result;
        int JsonRpcErrorCode = -32000;
        std::string ErrorCode;
        std::string ErrorMessage;
        BridgeJsonObject ErrorData;

        static BridgeRpcResponse Ok(BridgeJsonValue value);
        static BridgeRpcResponse Fail(std::string appCode, std::string message, int rpcCode = -32000, BridgeJsonObject extraData = {});
    };

    namespace BridgeJson
    {
        BridgeJsonValue String(std::string value);
        BridgeJsonValue Bool(bool value);
        BridgeJsonValue Int(std::int64_t value);
        BridgeJsonValue Uint(std::uint64_t value);
        BridgeJsonValue Double(double value);
        BridgeJsonValue DoubleArray(std::initializer_list<double> values);
        BridgeJsonValue Object(BridgeJsonObject value = {});
        BridgeJsonValue Array(BridgeJsonArray value = {});

        const BridgeJsonValue* Find(const BridgeJsonObject& object, std::string_view key);
        std::optional<std::string> GetString(const BridgeJsonObject& object, std::string_view key);
        std::optional<bool> GetBool(const BridgeJsonObject& object, std::string_view key);
        std::optional<std::uint64_t> GetUint64(const BridgeJsonObject& object, std::string_view key);
        std::optional<std::int64_t> GetInt64(const BridgeJsonObject& object, std::string_view key, bool* outInvalid = nullptr);
        std::optional<double> GetFiniteDouble(const BridgeJsonObject& object, std::string_view key, bool* outInvalid = nullptr);
        bool GetFixedDoubleArray(const BridgeJsonObject& object, std::string_view key, double* outValues, std::size_t count,
            bool* outInvalid = nullptr);
        bool ValidateInputSchemaJson(std::string_view schemaJson, std::string* outError = nullptr);

        bool Parse(std::string_view text, BridgeJsonValue& outValue);
        std::string Dump(const BridgeJsonValue& value, bool pretty = false);
    }

    // 256-bit 무작위 hex 세션 토큰(64자)을 생성합니다.
    std::string GenerateBridgeSessionToken();

    // 상수 시간 비교로 Bearer 토큰을 검증합니다.
    bool ValidateBridgeToken(std::string_view expectedToken, std::string_view providedToken) noexcept;

    // 요청 경로가 projectRoot 하위인지 검증하고 정규화 경로를 반환합니다(상위 탈출 거부).
    bool ResolveProjectSafePath(const std::filesystem::path& projectRoot, std::string_view requestedPathUtf8,
        std::filesystem::path& outResolved);

    // HTTP/1.1 POST /rpc 요청을 파싱하고 Bearer 토큰과 JSON-RPC 2.0 봉투를 검증합니다.
    ParsedBridgeRpcRequest ParseHttpJsonRpcRequest(std::string_view rawHttpRequest, std::string_view expectedToken);

    std::string BuildJsonRpcSuccessBody(const BridgeJsonValue& id, BridgeJsonValue result);
    std::string BuildJsonRpcErrorBody(const BridgeJsonValue& id, int rpcCode, std::string_view message,
        std::string_view appCode, BridgeJsonObject extraData = {});
    std::string BuildHttpJsonResponse(int httpStatus, std::string_view statusText, std::string_view jsonBody);
    std::string BuildBridgeDiscoveryJson(std::uint32_t pid, std::uint16_t port, std::string_view token,
        std::string_view projectRootUtf8, std::string_view startedAtUtc);
}
