#pragma once
#include "ImGuiManager.h"
#include "TerminalPanel.h"
#include "EditorAssetFactory.h"
#include "AssetFileActions.h"
#include "ContentBrowserGridItem.h"
#include "Functions.h"
#include "ContentBrowserDragPayload.h"
#include "SelectionManager.h"
#include "ModelImporter.h"
#include "Mesh.h"
#include <archive/JsonArchive.h>
#include <archive/BeveArchive.h>
#include "SceneManager.h"
#include "PrefabFile.h"
#include "NotificationManager.h"
#include "Application.h"
#include "AssetManager.h"
#include "PluginPanel.h"
#include "HotReloadManager.h"
#include "ShaderHotReloadManager.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "ShortcutManager.h"
#include "ModelImportModal.h"
#include "ContentBrowserPanel.h"
#include "Editor_Macros.h"
#include "SpriteEditor.h"
#if BAM_WITH_TILEMAP_MODULE
#include "TilePalettePanel.h"
#endif
#include "InputManager.h"
#include <algorithm>


namespace Editor::ContentBrowserGridItemDetail
{
inline Engine::EResourceType PeekResourceType(const std::filesystem::path& path)
	{
		std::string ext = Engine::ToLowerAscii(path.extension().string());
		Engine::ResourceBinaryHeader header;
		archive::ArchiveResult res;
		if (ext == ".json")
		{
			archive::JsonArchive ar;
			if (!ar.LoadFromFile(path)) return Engine::EResourceType::Unknown;
			res = ar.ReadObject("AssetHeader", header, [](archive::IArchive& fields, Engine::ResourceBinaryHeader& h) {
				return fields.Read("ResourceType", h.ResourceType);
				});
		}
		else
		{
			archive::BeveArchive ar;
			if (!ar.LoadFromFile(path)) return Engine::EResourceType::Unknown;
			res = ar.ReadObject("AssetHeader", header, [](archive::IArchive& fields, Engine::ResourceBinaryHeader& h) {
				return fields.Read("ResourceType", h.ResourceType);
				});
		}
		return res ? header.ResourceType : Engine::EResourceType::Unknown;
	}
}
