#pragma once

#include "Editor_Includes.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace archive { class JsonArchive; }

BEGIN(Editor)

struct RingMenuDefinition
{
    std::string Id;           // 고유 링 ID (예: "Viewport.Root", "Viewport.View")
    std::string TitleKey;     // 중앙 허브 및 설정 창 표시용 로캘 키
    bool IsSubRing = false;
    std::vector<std::string> DefaultSlots;
};

class RingMenuConfig
{
public:
    static constexpr std::size_t MinSlots = 2;
    static constexpr std::size_t MaxSlots = 8;
    static constexpr std::string_view SubRingPrefix = "SubRing:";

    RingMenuConfig();

    void SetConfigPath(std::filesystem::path path);
    [[nodiscard]] const std::filesystem::path& GetConfigPath() const { return m_ConfigPath; }
    [[nodiscard]] bool CanSave() const { return m_CanSaveConfig && !m_ConfigPath.empty(); }

    [[nodiscard]] const std::vector<RingMenuDefinition>& GetDefinitions() const { return m_Definitions; }
    [[nodiscard]] const RingMenuDefinition* FindDefinition(std::string_view ringId) const;
    [[nodiscard]] const std::vector<std::string>& GetSlots(std::string_view ringId) const;
    [[nodiscard]] bool IsModified(std::string_view ringId) const;

    bool SetSlots(std::string_view ringId, std::vector<std::string> slots);
    bool ResetRing(std::string_view ringId);
    void ResetAll();

    // 순수 직렬화 경로 (헤드리스 단위 테스트에서도 직접 호출 가능)
    [[nodiscard]] bool WriteToArchive(archive::JsonArchive& writer) const;
    [[nodiscard]] bool ReadFromArchive(archive::JsonArchive& reader);

    bool SaveToFile() const;
    bool LoadFromFile();

    [[nodiscard]] static bool IsSubRingCommand(std::string_view commandId) noexcept;
    [[nodiscard]] static std::string ExtractSubRingId(std::string_view commandId);
    [[nodiscard]] static std::string MakeSubRingCommand(std::string_view ringId);

private:
    void RegisterDefaultDefinitions();
    static std::vector<std::string> SanitizeSlots(std::vector<std::string> slots);

private:
    std::vector<RingMenuDefinition> m_Definitions;
    std::unordered_map<std::string, std::vector<std::string>> m_Overrides;
    std::filesystem::path m_ConfigPath;
    bool m_CanSaveConfig = false;
};

END
