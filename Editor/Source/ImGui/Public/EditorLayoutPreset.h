#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    enum class EEditorLayoutPreset : std::uint8_t
    {
        Default = 0,
        TwoD = 1,
        WideViewport = 2,
        ScriptingGraph = 3
    };

    struct EditorLayoutPresetInfo
    {
        EEditorLayoutPreset Preset = EEditorLayoutPreset::Default;
        std::string Id;
        std::string ActionId;
        std::string DisplayNameKey;
        std::vector<std::wstring> OpenPanels;
    };

    struct CustomEditorLayoutInfo
    {
        std::string Name;
        std::filesystem::path FilePath;
    };

    class EditorLayoutPresets
    {
    public:
        [[nodiscard]] static std::span<const EditorLayoutPresetInfo> GetAll();
        [[nodiscard]] static const EditorLayoutPresetInfo& GetInfo(EEditorLayoutPreset preset);
        [[nodiscard]] static bool IsPanelOpenInPreset(EEditorLayoutPreset preset, std::wstring_view panelName);
        [[nodiscard]] static EEditorLayoutPreset ResolveForTemplateId(std::string_view templateId);
        [[nodiscard]] static EEditorLayoutPreset ResolveForProjectRoot(const std::filesystem::path& projectRoot);
    };
}
