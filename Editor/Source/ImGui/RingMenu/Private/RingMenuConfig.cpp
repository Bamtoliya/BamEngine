#include "RingMenuConfig.h"
#include "ConfigManager.h"
#include "Editor_Macros.h"
#include <archive/JsonArchive.h>

BEGIN(Editor)

namespace
{
    const std::vector<std::string> kEmptyRingSlots{};
}

RingMenuConfig::RingMenuConfig()
{
    RegisterDefaultDefinitions();
}

void RingMenuConfig::RegisterDefaultDefinitions()
{
    m_Definitions = {
        {
            .Id = "Viewport.Root",
            .TitleKey = "RingMenu.Ring.ViewportRoot",
            .IsSubRing = false,
            .DefaultSlots = {
                "Viewport.GizmoTranslate",
                "Viewport.GizmoRotate",
                "Viewport.GizmoScale",
                "Viewport.GizmoSelect",
                "Viewport.ToggleCoord",
                "SubRing:Viewport.Snap",
                "Viewport.Focus",
                "SubRing:Viewport.View",
            }
        },
        {
            .Id = "Viewport.Snap",
            .TitleKey = "RingMenu.Ring.ViewportSnap",
            .IsSubRing = true,
            .DefaultSlots = {
                "Viewport.ToggleSnap",
                "Viewport.ToggleVertexSnap",
                "Viewport.ToggleSurfaceSnap",
                "Viewport.TogglePivot",
                "Viewport.ToggleLock",
                "Viewport.ToggleRealtime",
            }
        },
        {
            .Id = "Viewport.View",
            .TitleKey = "RingMenu.Ring.ViewportView",
            .IsSubRing = true,
            .DefaultSlots = {
                "RingCmd.Viewport.VisLit",
                "RingCmd.Viewport.VisUnlit",
                "RingCmd.Viewport.VisWireframe",
                "RingCmd.Viewport.VisNormal",
                "RingCmd.Viewport.VisAlbedo",
                "Viewport.ToggleGrid",
                "Viewport.CycleLayout",
                "Viewport.ToggleCameraPiP",
            }
        },
        {
            .Id = "Hierarchy.Root",
            .TitleKey = "RingMenu.Ring.HierarchyRoot",
            .IsSubRing = false,
            .DefaultSlots = {
                "Viewport.Focus",
                "Hierarchy.Rename",
                "Edit.Duplicate",
                "Edit.Copy",
                "Edit.Paste",
                "Edit.PasteAsChild",
                "Edit.Delete",
                "Edit.Deselect",
            }
        },
        {
            .Id = "NodeGraph.Root",
            .TitleKey = "RingMenu.Ring.NodeGraphRoot",
            .IsSubRing = false,
            .DefaultSlots = {
                "Graph.FindNode",
                "Graph.CreateComment",
                "Graph.Duplicate",
                "Graph.ResetView",
                "SubRing:NodeGraph.Align",
                "Graph.Delete",
                "Graph.Validate",
                "Graph.AddNode",
            }
        },
        {
            .Id = "NodeGraph.Align",
            .TitleKey = "RingMenu.Ring.NodeGraphAlign",
            .IsSubRing = true,
            .DefaultSlots = {
                "Graph.AlignTop",
                "Graph.AlignRight",
                "Graph.AlignBottom",
                "Graph.AlignLeft",
                "Graph.DistributeHoriz",
                "Graph.DistributeVert",
            }
        },
        {
            .Id = "Timeline.Root",
            .TitleKey = "RingMenu.Ring.TimelineRoot",
            .IsSubRing = false,
            .DefaultSlots = {
                "Timeline.PlayPause",
                "Timeline.NextFrame",
                "Timeline.NextMarker",
                "Timeline.ToggleSnap",
                "Timeline.ToggleLoop",
                "Timeline.ToggleCurveView",
                "Timeline.PrevMarker",
                "Timeline.PrevFrame",
            }
        },
        {
            .Id = "ContentBrowser.Root",
            .TitleKey = "RingMenu.Ring.ContentBrowserRoot",
            .IsSubRing = false,
            .DefaultSlots = {
                "File.ImportAsset",
                "Edit.Rename",
                "ContentBrowser.CopyFiles",
                "ContentBrowser.PasteFiles",
                "ContentBrowser.CutFiles",
                "ContentBrowser.DeleteFiles",
            }
        },
    };
}

void RingMenuConfig::SetConfigPath(std::filesystem::path path)
{
    m_ConfigPath = std::move(path);
    m_CanSaveConfig = false;
}

const RingMenuDefinition* RingMenuConfig::FindDefinition(std::string_view ringId) const
{
    for (const auto& def : m_Definitions)
    {
        if (def.Id == ringId)
            return &def;
    }
    return nullptr;
}

const std::vector<std::string>& RingMenuConfig::GetSlots(std::string_view ringId) const
{
    const auto it = m_Overrides.find(std::string(ringId));
    if (it != m_Overrides.end())
        return it->second;

    if (const auto* def = FindDefinition(ringId))
        return def->DefaultSlots;

    return kEmptyRingSlots;
}

bool RingMenuConfig::IsModified(std::string_view ringId) const
{
    const auto it = m_Overrides.find(std::string(ringId));
    if (it == m_Overrides.end())
        return false;

    const auto* def = FindDefinition(ringId);
    return !def || it->second != def->DefaultSlots;
}

std::vector<std::string> RingMenuConfig::SanitizeSlots(std::vector<std::string> slots)
{
    if (slots.size() > MaxSlots)
        slots.resize(MaxSlots);
    while (slots.size() < MinSlots)
        slots.emplace_back();
    return slots;
}

bool RingMenuConfig::SetSlots(std::string_view ringId, std::vector<std::string> slots)
{
    const auto* def = FindDefinition(ringId);
    if (!def)
        return false;

    slots = SanitizeSlots(std::move(slots));
    const std::string key(ringId);
    if (slots == def->DefaultSlots)
        m_Overrides.erase(key);
    else
        m_Overrides[key] = std::move(slots);
    return true;
}

bool RingMenuConfig::ResetRing(std::string_view ringId)
{
    if (!FindDefinition(ringId))
        return false;
    m_Overrides.erase(std::string(ringId));
    return true;
}

void RingMenuConfig::ResetAll()
{
    m_Overrides.clear();
}

bool RingMenuConfig::WriteToArchive(archive::JsonArchive& writer) const
{
    if (!writer.Write("SchemaVersion", 1))
        return false;

    if (!writer.BeginWriteObject("Rings"))
        return false;

    for (const auto& def : m_Definitions)
    {
        const auto it = m_Overrides.find(def.Id);
        if (it == m_Overrides.end() || it->second == def.DefaultSlots)
            continue;

        if (!writer.WriteArray(def.Id, it->second))
            return false;
    }

    return static_cast<bool>(writer.EndObject());
}

bool RingMenuConfig::ReadFromArchive(archive::JsonArchive& reader)
{
    std::unordered_map<std::string, std::vector<std::string>> parsed;

    bool hasRings = false;
    if (!reader.HasField("Rings", hasRings))
        return false;

    if (hasRings)
    {
        if (!reader.BeginReadObject("Rings"))
            return false;

        std::vector<std::string> keys;
        if (!reader.GetFieldNames(keys))
        {
            (void)reader.EndObject();
            return false;
        }

        for (const auto& ringId : keys)
        {
            const auto* def = FindDefinition(ringId);
            if (!def)
                continue;

            std::vector<std::string> slots;
            if (!reader.ReadArray(ringId, slots))
            {
                (void)reader.EndObject();
                return false;
            }

            slots = SanitizeSlots(std::move(slots));
            if (slots != def->DefaultSlots)
                parsed[ringId] = std::move(slots);
        }

        if (!reader.EndObject())
            return false;
    }

    m_Overrides = std::move(parsed);
    return true;
}

bool RingMenuConfig::SaveToFile() const
{
    if (!m_CanSaveConfig || m_ConfigPath.empty())
        return false;

    archive::JsonArchive writer;
    if (!WriteToArchive(writer))
    {
        EDITOR_LOG_ERROR("RingMenuConfig serialization failed.");
        return false;
    }

    const auto result = Engine::ConfigManager::SaveDocument(writer, m_ConfigPath);
    if (!result)
    {
        EDITOR_LOG_ERROR("RingMenuConfig save failed: code={}, filesystem={}",
            static_cast<int>(result.Error.Code), result.FileError.message());
        return false;
    }
    return true;
}

bool RingMenuConfig::LoadFromFile()
{
    m_CanSaveConfig = false;
    if (m_ConfigPath.empty())
        return false;

    std::error_code error;
    const bool exists = std::filesystem::exists(m_ConfigPath, error);
    if (error)
    {
        EDITOR_LOG_WARN("RingMenuConfig lookup failed: {}", error.message());
        return false;
    }

    if (!exists)
    {
        m_Overrides.clear();
        m_CanSaveConfig = true;
        return true;
    }

    archive::JsonArchive reader;
    const auto loadResult = reader.LoadFromFile(m_ConfigPath);
    if (!loadResult)
    {
        EDITOR_LOG_WARN("RingMenuConfig read failed: code={}, field={}",
            static_cast<int>(loadResult.Code), loadResult.Field);
        return false;
    }

    if (!ReadFromArchive(reader))
    {
        EDITOR_LOG_WARN("RingMenuConfig schema parse failed; preserving existing file and using defaults.");
        return false;
    }

    m_CanSaveConfig = true;
    return true;
}

bool RingMenuConfig::IsSubRingCommand(std::string_view commandId) noexcept
{
    return commandId.starts_with(SubRingPrefix) && commandId.size() > SubRingPrefix.size();
}

std::string RingMenuConfig::ExtractSubRingId(std::string_view commandId)
{
    if (!IsSubRingCommand(commandId))
        return {};
    return std::string(commandId.substr(SubRingPrefix.size()));
}

std::string RingMenuConfig::MakeSubRingCommand(std::string_view ringId)
{
    return std::string(SubRingPrefix) + std::string(ringId);
}

END
