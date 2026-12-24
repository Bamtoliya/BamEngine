#include "EditorBridgeProtocol.h"
#include "Functions.h"

#include <glaze/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <limits>
#include <random>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace Editor
{
    namespace
    {
        std::filesystem::path Utf8ToFsPath(std::string_view utf8)
        {
            const std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
            return std::filesystem::path(u8);
        }

        std::wstring NormalizeForPrefixCompare(const std::filesystem::path& path)
        {
            std::wstring text = path.lexically_normal().generic_wstring();
            while (text.size() > 1 && text.back() == L'/')
            {
                if (text.size() == 3 && text[1] == L':') break;
                text.pop_back();
            }
#if defined(_WIN32)
            for (wchar_t& ch : text)
                ch = static_cast<wchar_t>(std::towlower(ch));
#endif
            return text;
        }
    }

    BridgeRpcResponse BridgeRpcResponse::Ok(BridgeJsonValue value)
    {
        BridgeRpcResponse res;
        res.Succeeded = true;
        res.Result = std::move(value);
        return res;
    }

    BridgeRpcResponse BridgeRpcResponse::Fail(std::string appCode, std::string message, int rpcCode, BridgeJsonObject extraData)
    {
        BridgeRpcResponse res;
        res.Succeeded = false;
        res.JsonRpcErrorCode = rpcCode;
        res.ErrorCode = std::move(appCode);
        res.ErrorMessage = std::move(message);
        res.ErrorData = std::move(extraData);
        return res;
    }

    namespace BridgeJson
    {
        BridgeJsonValue String(std::string value)
        {
            BridgeJsonValue out;
            out.data = std::move(value);
            return out;
        }

        BridgeJsonValue Bool(bool value)
        {
            BridgeJsonValue out;
            out.data = value;
            return out;
        }

        BridgeJsonValue Int(std::int64_t value)
        {
            BridgeJsonValue out;
            out.data = value;
            return out;
        }

        BridgeJsonValue Uint(std::uint64_t value)
        {
            BridgeJsonValue out;
            out.data = value;
            return out;
        }

        BridgeJsonValue Double(double value)
        {
            BridgeJsonValue out;
            out.data = std::isfinite(value) ? value : 0.0;
            return out;
        }

        BridgeJsonValue DoubleArray(std::initializer_list<double> values)
        {
            BridgeJsonArray arr;
            arr.reserve(values.size());
            for (const double v : values)
                arr.push_back(Double(v));
            return Array(std::move(arr));
        }

        BridgeJsonValue Object(BridgeJsonObject value)
        {
            BridgeJsonValue out;
            out.data = std::move(value);
            return out;
        }

        BridgeJsonValue Array(BridgeJsonArray value)
        {
            BridgeJsonValue out;
            out.data = std::move(value);
            return out;
        }

        const BridgeJsonValue* Find(const BridgeJsonObject& object, std::string_view key)
        {
            const auto iter = object.find(key);
            return iter != object.end() ? &iter->second : nullptr;
        }

        std::optional<std::string> GetString(const BridgeJsonObject& object, std::string_view key)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return std::nullopt;
            if (const auto* str = val->get_if<std::string>()) return *str;
            return std::nullopt;
        }

        std::optional<bool> GetBool(const BridgeJsonObject& object, std::string_view key)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return std::nullopt;
            if (const auto* flag = val->get_if<bool>()) return *flag;
            return std::nullopt;
        }

        std::optional<std::uint64_t> GetUint64(const BridgeJsonObject& object, std::string_view key)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return std::nullopt;
            if (const auto* u = val->get_if<std::uint64_t>()) return *u;
            if (const auto* i = val->get_if<std::int64_t>(); i && *i >= 0) return static_cast<std::uint64_t>(*i);
            if (const auto* d = val->get_if<double>(); d && *d >= 0.0 &&
                *d <= static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
            {
                const auto candidate = static_cast<std::uint64_t>(*d);
                if (static_cast<double>(candidate) == *d) return candidate;
            }
            return std::nullopt;
        }

        std::optional<std::int64_t> GetInt64(const BridgeJsonObject& object, std::string_view key, bool* outInvalid)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return std::nullopt;
            if (const auto* i = val->get_if<std::int64_t>()) return *i;
            if (const auto* u = val->get_if<std::uint64_t>(); u && *u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                return static_cast<std::int64_t>(*u);
            if (const auto* d = val->get_if<double>(); d && std::isfinite(*d))
            {
                const double truncated = std::trunc(*d);
                if (truncated == *d &&
                    truncated >= static_cast<double>(std::numeric_limits<std::int64_t>::min()) &&
                    truncated <= static_cast<double>(std::numeric_limits<std::int64_t>::max()))
                    return static_cast<std::int64_t>(truncated);
            }
            if (outInvalid) *outInvalid = true;
            return std::nullopt;
        }

        std::optional<double> GetFiniteDouble(const BridgeJsonObject& object, std::string_view key, bool* outInvalid)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return std::nullopt;
            if (const auto* d = val->get_if<double>())
            {
                if (std::isfinite(*d)) return *d;
                if (outInvalid) *outInvalid = true;
                return std::nullopt;
            }
            if (const auto* i = val->get_if<std::int64_t>()) return static_cast<double>(*i);
            if (const auto* u = val->get_if<std::uint64_t>()) return static_cast<double>(*u);
            if (outInvalid) *outInvalid = true;
            return std::nullopt;
        }

        bool GetFixedDoubleArray(const BridgeJsonObject& object, std::string_view key, double* outValues, std::size_t count,
            bool* outInvalid)
        {
            const BridgeJsonValue* val = Find(object, key);
            if (!val) return false;
            const auto* arr = val->get_if<BridgeJsonArray>();
            if (!arr || arr->size() != count || !outValues)
            {
                if (outInvalid) *outInvalid = true;
                return false;
            }
            for (std::size_t i = 0; i < count; ++i)
            {
                if (const auto* d = (*arr)[i].get_if<double>(); d && std::isfinite(*d))
                    outValues[i] = *d;
                else if (const auto* iv = (*arr)[i].get_if<std::int64_t>())
                    outValues[i] = static_cast<double>(*iv);
                else if (const auto* uv = (*arr)[i].get_if<std::uint64_t>())
                    outValues[i] = static_cast<double>(*uv);
                else
                {
                    if (outInvalid) *outInvalid = true;
                    return false;
                }
            }
            return true;
        }

        bool ValidateInputSchemaJson(std::string_view schemaJson, std::string* outError)
        {
            if (schemaJson.empty())
                return true;
            BridgeJsonValue parsed;
            if (!Parse(schemaJson, parsed) || !parsed.is_object())
            {
                if (outError) *outError = "InputSchemaJson must be a valid JSON object.";
                return false;
            }
            const auto& obj = parsed.get_object();
            if (const auto typeStr = GetString(obj, "type"); typeStr && *typeStr != "object")
            {
                if (outError) *outError = "InputSchemaJson root 'type' must be 'object'.";
                return false;
            }
            if (const auto* props = Find(obj, "properties"); props && !props->is_object())
            {
                if (outError) *outError = "InputSchemaJson 'properties' must be a JSON object.";
                return false;
            }
            return true;
        }

        bool Parse(std::string_view text, BridgeJsonValue& outValue)
        {
            constexpr std::string_view utf8Bom{ "\xEF\xBB\xBF", 3 };
            if (text.starts_with(utf8Bom)) text.remove_prefix(utf8Bom.size());

            std::string copy(text);
            if (glz::validate_json(copy)) return false;

            BridgeJsonValue parsed;
            if (glz::read_json(parsed, copy)) return false;
            outValue = std::move(parsed);
            return true;
        }

        std::string Dump(const BridgeJsonValue& value, bool pretty)
        {
            std::string encoded;
            if (pretty)
            {
                constexpr auto opts = glz::opts{ .prettify = true, .indentation_width = 2 };
                if (glz::write<opts>(value, encoded)) return "{}";
            }
            else
            {
                if (glz::write_json(value, encoded)) return "{}";
            }
            return encoded;
        }
    }

    std::string GenerateBridgeSessionToken()
    {
        std::array<std::uint8_t, 32> bytes{};
        bool filled = false;
#if defined(_WIN32)
        if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0)
        {
            filled = true;
        }
#endif
        if (!filled)
        {
            std::random_device rd;
            for (auto& byte : bytes)
                byte = static_cast<std::uint8_t>(rd() & 0xFFu);
        }

        static constexpr char kHex[] = "0123456789abcdef";
        std::string token;
        token.reserve(bytes.size() * 2);
        for (const std::uint8_t byte : bytes)
        {
            token.push_back(kHex[(byte >> 4) & 0x0Fu]);
            token.push_back(kHex[byte & 0x0Fu]);
        }
        return token;
    }

    bool ValidateBridgeToken(std::string_view expectedToken, std::string_view providedToken) noexcept
    {
        if (expectedToken.empty() || expectedToken.size() != providedToken.size())
            return false;

        unsigned char diff = 0;
        for (std::size_t i = 0; i < expectedToken.size(); ++i)
        {
            diff |= static_cast<unsigned char>(expectedToken[i] ^ providedToken[i]);
        }
        return diff == 0;
    }

    bool ResolveProjectSafePath(const std::filesystem::path& projectRoot, std::string_view requestedPathUtf8,
        std::filesystem::path& outResolved)
    {
        if (projectRoot.empty() || requestedPathUtf8.empty())
            return false;

        std::error_code ec;
        std::filesystem::path normRoot = std::filesystem::weakly_canonical(projectRoot, ec);
        if (ec || normRoot.empty()) normRoot = projectRoot.lexically_normal();

        std::filesystem::path req = Utf8ToFsPath(requestedPathUtf8);
        std::filesystem::path candidate = req.is_absolute() ? req : (normRoot / req);
        ec.clear();
        std::filesystem::path normCandidate = std::filesystem::weakly_canonical(candidate, ec);
        if (ec || normCandidate.empty()) normCandidate = candidate.lexically_normal();

        const std::wstring rootKey = NormalizeForPrefixCompare(normRoot);
        const std::wstring candKey = NormalizeForPrefixCompare(normCandidate);
        if (rootKey.empty() || candKey.size() < rootKey.size())
            return false;

        if (candKey.compare(0, rootKey.size(), rootKey) != 0)
            return false;

        if (candKey.size() > rootKey.size() && candKey[rootKey.size()] != L'/')
            return false;

        outResolved = std::move(normCandidate);
        return true;
    }

    ParsedBridgeRpcRequest ParseHttpJsonRpcRequest(std::string_view rawHttpRequest, std::string_view expectedToken)
    {
        ParsedBridgeRpcRequest out;
        const std::size_t headerEnd = rawHttpRequest.find("\r\n\r\n");
        if (headerEnd == std::string_view::npos)
        {
            out.HttpStatus = 400;
            out.HttpStatusText = "Bad Request";
            out.JsonRpcErrorCode = -32600;
            out.ErrorCode = "MALFORMED_HTTP";
            out.ErrorMessage = "HTTP header terminator not found.";
            return out;
        }

        const std::string_view headerBlock = rawHttpRequest.substr(0, headerEnd);
        const std::string_view body = rawHttpRequest.substr(headerEnd + 4);

        const std::size_t firstLineEnd = headerBlock.find("\r\n");
        const std::string_view requestLine = firstLineEnd == std::string_view::npos
            ? headerBlock
            : headerBlock.substr(0, firstLineEnd);

        const std::size_t sp1 = requestLine.find(' ');
        const std::size_t sp2 = sp1 == std::string_view::npos ? std::string_view::npos : requestLine.find(' ', sp1 + 1);
        if (sp1 == std::string_view::npos || sp2 == std::string_view::npos)
        {
            out.HttpStatus = 400;
            out.HttpStatusText = "Bad Request";
            out.JsonRpcErrorCode = -32600;
            out.ErrorCode = "MALFORMED_REQUEST_LINE";
            out.ErrorMessage = "Invalid HTTP request line.";
            return out;
        }

        const std::string_view httpMethod = requestLine.substr(0, sp1);
        const std::string_view target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
        if (httpMethod != "POST" || (target != "/rpc" && target != "/"))
        {
            out.HttpStatus = 404;
            out.HttpStatusText = "Not Found";
            out.JsonRpcErrorCode = -32600;
            out.ErrorCode = "UNSUPPORTED_ENDPOINT";
            out.ErrorMessage = "Only POST /rpc is supported.";
            return out;
        }

        std::string authHeaderValue;
        std::size_t lineStart = firstLineEnd == std::string_view::npos ? headerBlock.size() : firstLineEnd + 2;
        while (lineStart < headerBlock.size())
        {
            std::size_t lineEnd = headerBlock.find("\r\n", lineStart);
            if (lineEnd == std::string_view::npos) lineEnd = headerBlock.size();
            const std::string_view line = headerBlock.substr(lineStart, lineEnd - lineStart);
            const std::size_t colon = line.find(':');
            if (colon != std::string_view::npos)
            {
                const std::string key = Engine::ToLowerAscii(Engine::TrimAscii(line.substr(0, colon)));
                if (key == "authorization")
                {
                    authHeaderValue = Engine::TrimAsciiCopy(line.substr(colon + 1));
                }
            }
            lineStart = lineEnd + 2;
        }

        std::string_view providedToken;
        if (authHeaderValue.size() > 7 && Engine::ToLowerAscii(std::string_view(authHeaderValue).substr(0, 7)) == "bearer ")
        {
            providedToken = Engine::TrimAscii(std::string_view(authHeaderValue).substr(7));
        }

        if (!ValidateBridgeToken(expectedToken, providedToken))
        {
            out.HttpStatus = 401;
            out.HttpStatusText = "Unauthorized";
            out.JsonRpcErrorCode = -32001;
            out.ErrorCode = "UNAUTHORIZED";
            out.ErrorMessage = "Missing or invalid Bearer session token.";
            return out;
        }

        BridgeJsonValue payload;
        if (!BridgeJson::Parse(body, payload) || !payload.is_object())
        {
            out.HttpStatus = 400;
            out.HttpStatusText = "Bad Request";
            out.JsonRpcErrorCode = -32700;
            out.ErrorCode = "PARSE_ERROR";
            out.ErrorMessage = "Request body is not a valid JSON object.";
            return out;
        }

        const BridgeJsonObject& obj = payload.get_object();
        if (const BridgeJsonValue* idVal = BridgeJson::Find(obj, "id"))
        {
            out.Id = *idVal;
        }

        const auto version = BridgeJson::GetString(obj, "jsonrpc");
        const auto method = BridgeJson::GetString(obj, "method");
        if (!version || *version != "2.0" || !method || method->empty())
        {
            out.HttpStatus = 400;
            out.HttpStatusText = "Bad Request";
            out.JsonRpcErrorCode = -32600;
            out.ErrorCode = "INVALID_REQUEST";
            out.ErrorMessage = "JSON-RPC 2.0 request requires 'jsonrpc': '2.0' and non-empty 'method'.";
            return out;
        }

        if (const BridgeJsonValue* paramsVal = BridgeJson::Find(obj, "params"))
        {
            if (paramsVal->is_object())
            {
                out.Params = paramsVal->get_object();
            }
            else if (!paramsVal->is_null())
            {
                out.HttpStatus = 400;
                out.HttpStatusText = "Bad Request";
                out.JsonRpcErrorCode = -32602;
                out.ErrorCode = "INVALID_PARAMS";
                out.ErrorMessage = "'params' must be a JSON object.";
                return out;
            }
        }

        out.Valid = true;
        out.Method = *method;
        return out;
    }

    std::string BuildJsonRpcSuccessBody(const BridgeJsonValue& id, BridgeJsonValue result)
    {
        BridgeJsonObject root;
        root["jsonrpc"] = BridgeJson::String("2.0");
        root["id"] = id;
        root["result"] = std::move(result);
        return BridgeJson::Dump(BridgeJson::Object(std::move(root)), false);
    }

    std::string BuildJsonRpcErrorBody(const BridgeJsonValue& id, int rpcCode, std::string_view message,
        std::string_view appCode, BridgeJsonObject extraData)
    {
        extraData["code"] = BridgeJson::String(std::string(appCode));

        BridgeJsonObject errObj;
        errObj["code"] = BridgeJson::Int(rpcCode);
        errObj["message"] = BridgeJson::String(std::string(message));
        errObj["data"] = BridgeJson::Object(std::move(extraData));

        BridgeJsonObject root;
        root["jsonrpc"] = BridgeJson::String("2.0");
        root["id"] = id;
        root["error"] = BridgeJson::Object(std::move(errObj));
        return BridgeJson::Dump(BridgeJson::Object(std::move(root)), false);
    }

    std::string BuildHttpJsonResponse(int httpStatus, std::string_view statusText, std::string_view jsonBody)
    {
        std::string response;
        response.reserve(jsonBody.size() + 160);
        response += "HTTP/1.1 ";
        response += std::to_string(httpStatus);
        response += ' ';
        response += statusText;
        response += "\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: ";
        response += std::to_string(jsonBody.size());
        response += "\r\nConnection: close\r\n\r\n";
        response += jsonBody;
        return response;
    }

    std::string BuildBridgeDiscoveryJson(std::uint32_t pid, std::uint16_t port, std::string_view token,
        std::string_view projectRootUtf8, std::string_view startedAtUtc)
    {
        BridgeJsonObject root;
        root["protocolVersion"] = BridgeJson::Uint(1);
        root["pid"] = BridgeJson::Uint(pid);
        root["host"] = BridgeJson::String("127.0.0.1");
        root["port"] = BridgeJson::Uint(port);
        root["token"] = BridgeJson::String(std::string(token));
        root["projectRoot"] = BridgeJson::String(std::string(projectRootUtf8));
        root["startedAtUtc"] = BridgeJson::String(std::string(startedAtUtc));
        return BridgeJson::Dump(BridgeJson::Object(std::move(root)), true) + "\n";
    }
}
