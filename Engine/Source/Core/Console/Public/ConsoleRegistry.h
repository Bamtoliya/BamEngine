#pragma once

#include "ConsoleTypes.h"

#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Engine
{
    // 엔진·에디터·비-Shipping 클라이언트·게임 모듈이 공유하는 순수 코어 CVar 및 명령 레지스트리.
    // Core Fan-Out 0, 헤더 SCC 0 원칙을 준수한다.
    class ConsoleRegistry final
    {
    public:
        static constexpr std::size_t MaxHistoryEntries = 200;

        ENGINE_API ConsoleRegistry();
        ~ConsoleRegistry() = default;

        ConsoleRegistry(const ConsoleRegistry&) = delete;
        ConsoleRegistry& operator=(const ConsoleRegistry&) = delete;

        // 프로세스 전역 기본 콘솔 레지스트리 인스턴스
        ENGINE_API static ConsoleRegistry& Get();

        // 등록 및 소유자(핫리로드 모듈 등) 단위 일괄 해제
        ENGINE_API bool RegisterVariable(ConsoleVariableDesc desc);
        ENGINE_API bool RegisterCommand(ConsoleCommandDesc desc);
        ENGINE_API std::size_t UnregisterByOwner(const void* owner);

        // CVar 조회 및 변경
        [[nodiscard]] ENGINE_API bool HasVariable(std::string_view name) const;
        [[nodiscard]] ENGINE_API bool HasCommand(std::string_view name) const;
        [[nodiscard]] ENGINE_API std::optional<CVarValue> GetValue(std::string_view name) const;
        [[nodiscard]] ENGINE_API bool GetBool(std::string_view name, bool fallback = false) const;
        [[nodiscard]] ENGINE_API std::int32_t GetInt(std::string_view name, std::int32_t fallback = 0) const;
        [[nodiscard]] ENGINE_API float GetFloat(std::string_view name, float fallback = 0.0f) const;
        [[nodiscard]] ENGINE_API std::string GetString(std::string_view name, std::string_view fallback = {}) const;

        ENGINE_API ConsoleCommandResult SetValue(std::string_view name, const CVarValue& value);
        ENGINE_API ConsoleCommandResult SetValueFromString(std::string_view name, std::string_view rawValue);
        ENGINE_API ConsoleCommandResult ResetVariable(std::string_view name);

        // 명령줄 및 AutoExec(.cfg) 실행
        ENGINE_API ConsoleCommandResult ExecuteLine(std::string_view line, bool recordHistory = true);
        ENGINE_API ConsoleCommandResult ExecuteFile(const std::filesystem::path& path, bool ignoreMissing = false);

        // 자동완성 (결정적 정렬: 완전 일치 > 접두사 > 부분 문자열 > 사전순)
        [[nodiscard]] ENGINE_API std::vector<ConsoleCompletionItem> GetCompletions(
            std::string_view query, std::size_t maxResults = 16) const;

        // 등록된 CVar 스냅샷 열거 (대소문자 무시 prefix/contains 필터 및 사전순 정렬)
        [[nodiscard]] ENGINE_API std::vector<ConsoleVariableSnapshot> ListVariables(std::string_view prefix = {},
            std::string_view contains = {}, std::size_t maxResults = 200, std::size_t* outTotalMatched = nullptr) const;

        // 히스토리 (최대 200건, 직전 동일 명령 연속 중복 억제)
        [[nodiscard]] ENGINE_API std::vector<std::string> GetHistory() const;
        ENGINE_API void ClearHistory();

        // UI 패널이 'clear' 명령에 반응할 수 있도록 선택적 핸들러를 연결한다.
        ENGINE_API void SetClearHandler(std::function<void()> handler);

        // 단위 테스트에서 Shipping 치트 차단 동작을 검증하기 위한 스위치.
        ENGINE_API void SetShippingModeForTesting(bool shipping);
        [[nodiscard]] ENGINE_API bool IsShippingMode() const noexcept;

    private:
        struct VariableEntry
        {
            std::string CanonicalName;
            std::string Description;
            CVarValue DefaultValue;
            CVarValue CurrentValue;
            ECVarFlags Flags = ECVarFlags::None;
            std::optional<double> MinValue;
            std::optional<double> MaxValue;
            std::function<void(const CVarValue&)> OnChanged;
            const void* Owner = nullptr;
        };

        struct CommandEntry
        {
            std::string CanonicalName;
            std::string Usage;
            std::string Description;
            ECVarFlags Flags = ECVarFlags::None;
            std::function<ConsoleCommandResult(const std::vector<std::string>&)> Handler;
            const void* Owner = nullptr;
        };

        void RegisterBuiltins();
        ConsoleCommandResult ExecuteTokens(const std::vector<std::string>& tokens);
        ConsoleCommandResult ExecuteFileInternal(const std::filesystem::path& path, bool ignoreMissing, int depth);
        std::vector<std::string> CollectSimilarNames(std::string_view query, std::size_t maxCount) const;
        void RecordHistory(std::string_view line);

        mutable std::recursive_mutex m_Mutex;
        std::unordered_map<std::string, VariableEntry> m_Variables;
        std::unordered_map<std::string, CommandEntry> m_Commands;
        std::deque<std::string> m_History;
        std::function<void()> m_ClearHandler;
        bool m_ShippingMode = false;
    };
}
