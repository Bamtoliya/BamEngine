#include "EditorBridgeViewModel.h"
#include <algorithm>
#include <cctype>

namespace Editor
{
    namespace
    {
        std::string ToLowerAsciiBridge(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (const char ch : text)
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            return out;
        }
    }

    void EditorBridgeViewModel::RegisterHandler(std::string commandName, CommandHandler handler)
    {
        if (commandName.empty() || !handler) return;
        m_Handlers.insert_or_assign(std::move(commandName), std::move(handler));
    }

    void EditorBridgeViewModel::UnregisterHandler(std::string_view commandName)
    {
        m_Handlers.erase(std::string(commandName));
    }

    bool EditorBridgeViewModel::HasHandler(std::string_view commandName) const
    {
        return m_Handlers.contains(std::string(commandName));
    }

    std::vector<std::string> EditorBridgeViewModel::GetRegisteredCommands() const
    {
        std::vector<std::string> names;
        names.reserve(m_Handlers.size());
        for (const auto& [name, fn] : m_Handlers)
            names.push_back(name);
        std::sort(names.begin(), names.end());
        return names;
    }

    BridgeDispatchResult EditorBridgeViewModel::Dispatch(std::string_view commandName, std::string_view argsJson)
    {
        ++m_TotalDispatched;
        m_LastCommand.assign(commandName);

        const auto it = m_Handlers.find(std::string(commandName));
        if (it == m_Handlers.end() || !it->second)
        {
            ++m_TotalFailed;
            return { false, {}, "UNKNOWN_COMMAND", "Command handler is not registered." };
        }

        if (!argsJson.empty() && !IsValidJsonObjectSyntax(argsJson))
        {
            ++m_TotalFailed;
            return { false, {}, "INVALID_ARGS", "Command arguments must be a JSON object." };
        }

        BridgeDispatchResult result = it->second(argsJson);
        if (!result.Success)
            ++m_TotalFailed;
        return result;
    }

    void EditorBridgeViewModel::ResetStats()
    {
        m_TotalDispatched = 0;
        m_TotalFailed = 0;
        m_LastCommand.clear();
    }

    std::string EditorBridgeViewModel::NormalizeSlashes(std::string_view text)
    {
        std::string out(text);
        std::replace(out.begin(), out.end(), '\\', '/');
        return out;
    }

    std::string EditorBridgeViewModel::ClassifyAssetKindFromFilename(std::string_view filenameUtf8)
    {
        const std::string lower = ToLowerAsciiBridge(filenameUtf8);
        if (lower.ends_with(".scene.json")) return "Scene";
        if (lower.ends_with(".bamprefab.json")) return "Prefab";
        if (lower.ends_with(".bammat.json") || lower.ends_with(".mat.json")) return "Material";
        if (lower.ends_with(".bampreset.json")) return "Preset";
        if (lower.ends_with(".bamtimeline.json")) return "Timeline";
        if (lower.ends_with(".bamgraph.json")) return "Graph";
        if (lower.ends_with(".bammodel") || lower.ends_with(".fbx") || lower.ends_with(".gltf") || lower.ends_with(".glb") || lower.ends_with(".obj"))
            return "Model";
        if (lower.ends_with(".png") || lower.ends_with(".jpg") || lower.ends_with(".jpeg") || lower.ends_with(".tga") ||
            lower.ends_with(".dds") || lower.ends_with(".hdr") || lower.ends_with(".exr"))
            return "Texture";
        if (lower.ends_with(".wav") || lower.ends_with(".ogg") || lower.ends_with(".mp3")) return "Audio";
        if (lower.ends_with(".hlsl") || lower.ends_with(".glsl") || lower.ends_with(".shader")) return "Shader";
        return "Other";
    }

    bool EditorBridgeViewModel::IsValidJsonObjectSyntax(std::string_view json)
    {
        while (!json.empty() && std::isspace(static_cast<unsigned char>(json.front())))
            json.remove_prefix(1);
        while (!json.empty() && std::isspace(static_cast<unsigned char>(json.back())))
            json.remove_suffix(1);
        return json.size() >= 2 && json.front() == '{' && json.back() == '}';
    }
}
