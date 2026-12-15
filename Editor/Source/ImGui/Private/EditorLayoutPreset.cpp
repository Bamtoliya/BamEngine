#include "EditorLayoutPreset.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace Editor
{
    std::span<const EditorLayoutPresetInfo> EditorLayoutPresets::GetAll()
    {
        static const std::vector<EditorLayoutPresetInfo> s_Presets = {
            {
                EEditorLayoutPreset::Default,
                "default",
                "Layout.Preset.Default",
                "Action.Layout.Preset.Default",
                { L"Scene View", L"Game View", L"Hierarchy Panel", L"Inspector", L"Content Browser", L"Console" }
            },
            {
                EEditorLayoutPreset::TwoD,
                "2d_tilemap",
                "Layout.Preset.TwoD",
                "Action.Layout.Preset.TwoD",
                { L"Scene View", L"Game View", L"UI View", L"Hierarchy Panel", L"Inspector", L"Tile Palette", L"Content Browser" }
            },
            {
                EEditorLayoutPreset::WideViewport,
                "wide_viewport",
                "Layout.Preset.WideViewport",
                "Action.Layout.Preset.WideViewport",
                { L"Scene View", L"Game View", L"Hierarchy Panel", L"Inspector", L"Content Browser" }
            },
            {
                EEditorLayoutPreset::ScriptingGraph,
                "scripting_graph",
                "Layout.Preset.ScriptingGraph",
                "Action.Layout.Preset.ScriptingGraph",
                { L"Scene View", L"Game View", L"Graph", L"Animator Graph", L"Hierarchy Panel", L"Inspector", L"Content Browser", L"Console" }
            }
        };
        return s_Presets;
    }

    const EditorLayoutPresetInfo& EditorLayoutPresets::GetInfo(EEditorLayoutPreset preset)
    {
        const auto all = GetAll();
        for (const auto& info : all)
        {
            if (info.Preset == preset)
                return info;
        }
        return all.front();
    }

    bool EditorLayoutPresets::IsPanelOpenInPreset(EEditorLayoutPreset preset, std::wstring_view panelName)
    {
        const auto& panels = GetInfo(preset).OpenPanels;
        return std::ranges::any_of(panels, [&](const std::wstring& name) { return name == panelName; });
    }

    EEditorLayoutPreset EditorLayoutPresets::ResolveForTemplateId(std::string_view templateId)
    {
        if (templateId == "platformer_2d")
            return EEditorLayoutPreset::TwoD;
        return EEditorLayoutPreset::Default;
    }

    EEditorLayoutPreset EditorLayoutPresets::ResolveForProjectRoot(const std::filesystem::path& projectRoot)
    {
        if (projectRoot.empty())
            return EEditorLayoutPreset::Default;

        const std::filesystem::path manifestPath = projectRoot / L"Config" / L"TemplateManifest.json";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(manifestPath, ec) || ec)
            return EEditorLayoutPreset::Default;

        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs.is_open())
            return EEditorLayoutPreset::Default;

        const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        archive::JsonArchive ar;
        if (!ar.Parse(text))
            return EEditorLayoutPreset::Default;

        std::string templateId;
        if (!ar.Read("TemplateId", templateId))
            return EEditorLayoutPreset::Default;

        return ResolveForTemplateId(templateId);
    }
}
