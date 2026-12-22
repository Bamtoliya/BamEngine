#include "ContentBrowserGridItemInternal.h"
using Editor::ContentBrowserGridItemDetail::PeekResourceType;

void ContentBrowserGridItem::ContextMenu_Material(ContentBrowserPanel& browser, const std::filesystem::path& path)
{
	std::string filename = path.filename().string();
	for (auto& c : filename) c = static_cast<char>(tolower(c));

	const bool isInstance = filename.ends_with(".bammatinst") || filename.ends_with(".bammatinst.json");
	const bool isBaseMat = !isInstance;

	ImGui::Separator();

	// 1. 수동 Reload Material 메뉴 (공통)
	if (ImGui::MenuItem((ICON_FA_ROTATE " " + LOCAL_LABEL("ContentBrowser.ReloadMaterial")).c_str()))
	{
		Engine::ResourceManager& rm = Engine::ResourceManager::Get();
		std::string targetStem = path.stem().string();
		for (char& c : targetStem) c = static_cast<char>(tolower(c));
		if (targetStem.ends_with(".bammat")) targetStem = targetStem.substr(0, targetStem.length() - 7);
		if (targetStem.ends_with(".bammatinst")) targetStem = targetStem.substr(0, targetStem.length() - 11);

		bool reloaded = false;
		auto tryReload = [&](const auto& handles) {
			for (const auto& handle : handles)
			{
				auto* mat = static_cast<Engine::MaterialInterface*>(rm.GetResource(handle));
				if (!mat) continue;

				std::string keyStem = std::filesystem::path(mat->GetKey()).stem().string();
				for (char& c : keyStem) c = static_cast<char>(tolower(c));
				if (keyStem.ends_with(".bammat")) keyStem = keyStem.substr(0, keyStem.length() - 7);
				if (keyStem.ends_with(".bammatinst")) keyStem = keyStem.substr(0, keyStem.length() - 11);

				std::string fileStem = std::filesystem::path(mat->GetPath()).stem().string();
				for (char& c : fileStem) c = static_cast<char>(tolower(c));
				if (fileStem.ends_with(".bammat")) fileStem = fileStem.substr(0, fileStem.length() - 7);
				if (fileStem.ends_with(".bammatinst")) fileStem = fileStem.substr(0, fileStem.length() - 11);

				if (keyStem == targetStem || fileStem == targetStem)
				{
					if (IsSuccess(mat->Reload(path)))
					{
						reloaded = true;
						NotificationManager::Get().AddNotification(LOCAL("Notification.MaterialReloaded"),
							LOCAL_FMT("Notification.ReloadedFile", path.filename().string()), ELogLevel::Info, 3.0f);
					}
				}
			}
			};

		tryReload(rm.GetResourceHandles<Engine::Material>());
		tryReload(rm.GetResourceHandles<Engine::MaterialInstance>());

		if (!reloaded)
		{
			NotificationManager::Get().AddNotification(LOCAL("Notification.MaterialNotLoaded"),
				LOCAL_FMT("Notification.InactiveFile", path.filename().string()), ELogLevel::Info, 3.0f);
		}
	}

	// 2. Base Material 전용: Material Instance (.bammatinst.json) 생성
	if (isBaseMat)
	{
		if (ImGui::MenuItem((ICON_FA_CLONE " " + LOCAL_LABEL("ContentBrowser.CreateMaterialInstance")).c_str(),
			nullptr, false, browser.CanUseFileCommands()))
		{
			const std::wstring baseStem = Editor::AssetFactory::StripCompoundExtension(path) + L"_Inst";
			const std::filesystem::path targetDir = Editor::AssetFactory::ResolveWritableDirectory(path, L"Material");
			if (const auto instPath = Editor::AssetFactory::CreateMaterialInstanceFile(targetDir, path.wstring(), baseStem))
			{
				browser.QueueCreatedAssetRename(*instPath);
				EDITOR_LOG_INFO("Created Material Instance (JSON): {}", Engine::Unicode::WideToUtf8(instPath->wstring()));
				NotificationManager::Get().AddNotification(LOCAL("Notification.InstanceCreated"),
					Engine::Unicode::WideToUtf8(instPath->filename().wstring()), ELogLevel::Info, 3.0f);
			}
		}
	}

	// 3. Material Instance 전용: Base Material 열기
	if (isInstance)
	{
		if (ImGui::MenuItem((ICON_FA_LINK " " + LOCAL_LABEL("ContentBrowser.OpenBaseMaterial")).c_str()))
		{
			auto& rm = Engine::ResourceManager::Get();
			std::wstring relPath = std::filesystem::relative(path).wstring();
			auto instHandle = rm.GetResourceHandle<Engine::MaterialInstance>(relPath);
			if (!instHandle.IsValid())
			{
				instHandle = static_cast<Engine::ResourceHandle<Engine::MaterialInstance>>(rm.LoadFile(relPath));
			}

			if (instHandle.IsValid() && instHandle.Get() && instHandle.Get()->GetBaseMaterial())
			{
				std::filesystem::path baseMatPath = instHandle.Get()->GetBaseMaterial()->GetPath();
				if (baseMatPath.empty())
					baseMatPath = instHandle.Get()->GetBaseMaterial()->GetKey();

				// 디스크에 .bammat.json 파일이 존재하는지 우선 탐색
				if (!std::filesystem::exists(baseMatPath))
				{
					if (std::filesystem::exists(baseMatPath.string() + ".bammat.json"))
						baseMatPath = baseMatPath.string() + ".bammat.json";
					else if (std::filesystem::exists(baseMatPath.string() + ".json"))
						baseMatPath = baseMatPath.string() + ".json";
				}

				if (std::filesystem::exists(baseMatPath))
				{
					SelectionManager::Get().SetSelectedAsset(baseMatPath);
					ImGuiManager::Get().RequestOpenResourceEditor(baseMatPath);
				}
				else
				{
					NotificationManager::Get().AddNotification(LOCAL("Notification.BaseMaterialNotFound"),
						baseMatPath.string(), ELogLevel::Error, 3.0f);
				}
			}
		}
	}
}

void ContentBrowserGridItem::ContextMenu_Model(ContentBrowserPanel& browser, const std::filesystem::path& path)
{
	std::string filename = Engine::ToLowerAscii(path.filename().string());
	std::string ext = Engine::ToLowerAscii(path.extension().string());
	ImGui::Separator();
	if (filename.ends_with(".bammesh") || filename.ends_with(".bammesh.json"))
	{
		if (ImGui::MenuItem((ICON_FA_ROTATE " " + LOCAL_LABEL("ContentBrowser.ReloadMesh")).c_str()))
		{
			Engine::ResourceManager& rm = Engine::ResourceManager::Get();
			auto meshHandles = rm.GetResourceHandles<Engine::Mesh>();

			std::string targetStem = path.stem().string();
			for (char& c : targetStem) c = static_cast<char>(tolower(c));
			if (targetStem.ends_with(".bammesh")) targetStem = targetStem.substr(0, targetStem.length() - 8);

			bool reloaded = false;
			for (const auto& handle : meshHandles)
			{
				auto* mesh = static_cast<Engine::Mesh*>(rm.GetResource(handle));
				if (!mesh) continue;

				std::string keyStem = std::filesystem::path(mesh->GetKey()).stem().string();
				for (char& c : keyStem) c = static_cast<char>(tolower(c));
				if (keyStem.ends_with(".bammesh")) keyStem = keyStem.substr(0, keyStem.length() - 8);

				std::string fileStem = std::filesystem::path(mesh->GetPath()).stem().string();
				for (char& c : fileStem) c = static_cast<char>(tolower(c));
				if (fileStem.ends_with(".bammesh")) fileStem = fileStem.substr(0, fileStem.length() - 8);

				if (keyStem == targetStem || fileStem == targetStem)
				{
					if (IsSuccess(mesh->Reload(path)))
					{
						reloaded = true;
						NotificationManager::Get().AddNotification(LOCAL("Notification.MeshReloaded"),
							LOCAL_FMT("Notification.ReloadedFile", path.filename().string()), ELogLevel::Info, 3.0f);
					}
				}
			}
			if (!reloaded)
			{
				NotificationManager::Get().AddNotification(LOCAL("Notification.MeshNotLoaded"),
					LOCAL_FMT("Notification.InactiveFile", path.filename().string()), ELogLevel::Info, 3.0f);
			}
		}
	}
	else if (ext == ".fbx" || ext == ".obj" || ext == ".gltf" || ext == ".glb" || ext == ".vrm")
	{
		if (ImGui::MenuItem((ICON_FA_FILE_IMPORT " " + LOCAL_LABEL("ContentBrowser.Reimport")).c_str()))
		{
			const auto targetDir = ModelImporter::ResolveWritableDestinationDirectory(path, path.parent_path());
			AssetManager::Get().ImportAsync(path, targetDir);
		}
		if (ImGui::MenuItem((ICON_FA_SLIDERS " " + LOCAL_LABEL("ContentBrowser.ReimportWithOptions")).c_str()))
		{
			if (auto* modal = ModelImportModal::Get())
				modal->Open(path, path.parent_path());
		}
	}
	else if (filename.ends_with(".bammodel") || filename.ends_with(".bammodel.json"))
	{
		if (ImGui::MenuItem((ICON_FA_IMAGES " " + LOCAL_LABEL("ContentBrowser.BakeSpriteSheet")).c_str()))
		{
			browser.OpenSpriteSheetBakeModal(path);
		}
		if (!ImGui::MenuItem((ICON_FA_SLIDERS " " + LOCAL_LABEL("ContentBrowser.ReimportWithOptions")).c_str()))
			return;

		auto modelStem = path.stem();
		if (filename.ends_with(".bammodel.json"))
			modelStem.replace_extension();

		auto& rm = Engine::ResourceManager::Get();
		const Engine::Handle loadedHandle = rm.FindHandleByFilePath(path);
		const auto* model = loadedHandle.IsValid() ? dynamic_cast<Engine::Model*>(rm.GetResource(loadedHandle)) : nullptr;

		std::filesystem::path source;
		std::error_code ec;
		if (model && Engine::PlatformPath::IsProjectUri(model->GetImportSourceUri()))
			source = Engine::PlatformPath::ResolveUri(model->GetImportSourceUri());

		// 이름을 바꾼 모델은 파일명과 원본명이 다를 수 있으므로 ImportSourceUri를 먼저 확인한다
		if (source.empty() && !model)
		{
			model = dynamic_cast<Engine::Model*>(rm.GetResource(rm.LoadFile(path.wstring())));
			if (model && Engine::PlatformPath::IsProjectUri(model->GetImportSourceUri()))
				source = Engine::PlatformPath::ResolveUri(model->GetImportSourceUri());
		}

		// ImportSourceUri가 비어 있는 구형 파일만 같은 폴더의 동명 원본을 폴백 탐색한다
		if (source.empty())
		{
			for (const auto* ext : { L".glb", L".gltf", L".fbx", L".obj" })
			{
				auto candidate = path.parent_path() / modelStem;
				candidate += ext;
				if (std::filesystem::is_regular_file(candidate, ec))
				{
					source = std::move(candidate);
					break;
				}
			}
		}

		if (source.empty() || !std::filesystem::is_regular_file(source, ec))
		{
			NotificationManager::Get().AddNotification(LOCAL("Notification.ReimportFailed"),
				LOCAL_FMT("Notification.ReimportFailedFile", Engine::Unicode::WideToUtf8(path.filename().wstring())),
				ELogLevel::Warn, 3.0f);
			return;
		}

		if (auto* modal = ModelImportModal::Get())
			modal->Open(source, path.parent_path(), path);
	}
}

void ContentBrowserGridItem::ContextMenu_Sprite(const std::filesystem::path& path)
{
	ImGui::Separator();
	if (ImGui::MenuItem((ICON_FA_CROP_SIMPLE " " + LOCAL_LABEL("ContentBrowser.OpenInSpriteEditor")).c_str()))
	{
		if (auto* spriteEditor = dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor")))
			spriteEditor->OpenInSpriteMode(path);
	}
#if BAM_WITH_TILEMAP_MODULE
	if (ImGui::MenuItem((ICON_FA_BORDER_ALL " " + LOCAL_LABEL("ContentBrowser.AddToTilePalette")).c_str()))
	{
		if (auto* tilePalette = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette")))
		{
			tilePalette->Open();
			tilePalette->Focus();
			tilePalette->AddAssetToPalette(path);
		}
	}
#endif
}

void ContentBrowserGridItem::ContextMenu_Texture(ContentBrowserPanel& browser, const std::filesystem::path& path)
{
	ImGui::Separator();
	if (ImGui::MenuItem((ICON_FA_CROP_SIMPLE " " + LOCAL_LABEL("ContentBrowser.OpenInSpriteEditor")).c_str()))
	{
		if (auto* spriteEditor = dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor")))
			spriteEditor->OpenInSpriteMode(path);
	}
#if BAM_WITH_TILEMAP_MODULE
	if (ImGui::MenuItem((ICON_FA_BORDER_ALL " " + LOCAL_LABEL("ContentBrowser.AddToTilePalette")).c_str()))
	{
		if (auto* tilePalette = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette")))
		{
			tilePalette->Open();
			tilePalette->Focus();
			tilePalette->AddAssetToPalette(path);
		}
	}
#endif
	if (ImGui::MenuItem((ICON_FA_ROTATE " " + LOCAL_LABEL("ContentBrowser.ReloadTexture")).c_str()))
	{
		Engine::ResourceManager& rm = Engine::ResourceManager::Get();
		auto texHandles = rm.GetResourceHandles<Engine::Texture>();
		std::string targetStem = path.stem().string();
		for (char& c : targetStem) c = static_cast<char>(tolower(c));
		bool reloaded = false;
		for (const auto& handle : texHandles)
		{
			auto* tex = static_cast<Engine::Texture*>(rm.GetResource(handle));
			if (!tex) continue;
			std::string keyStem = std::filesystem::path(tex->GetKey()).stem().string();
			for (char& c : keyStem) c = static_cast<char>(tolower(c));
			std::string fileStem = std::filesystem::path(tex->GetPath()).stem().string();
			for (char& c : fileStem) c = static_cast<char>(tolower(c));
			if (keyStem == targetStem || fileStem == targetStem)
			{
				if (IsSuccess(tex->Reload(path)))
				{
					reloaded = true;
					NotificationManager::Get().AddNotification(LOCAL("Notification.TextureReloaded"),
						LOCAL_FMT("Notification.ReloadedFile", path.filename().string()), ELogLevel::Info, 3.0f);
				}
			}
		}
		if (!reloaded)
		{
			NotificationManager::Get().AddNotification(LOCAL("Notification.TextureNotLoaded"),
				LOCAL_FMT("Notification.InactiveFile", path.filename().string()), ELogLevel::Info, 3.0f);
		}
	}
	if (ImGui::MenuItem((ICON_FA_IMAGE " " + LOCAL_LABEL("ContentBrowser.CreateSprite")).c_str(),
		nullptr, false, browser.CanUseFileCommands()))
	{
		const std::filesystem::path targetDir = Editor::AssetFactory::ResolveWritableDirectory(path, L"Sprites");
		if (const auto spritePath = Editor::AssetFactory::CreateSpriteFile(targetDir, path))
		{
			browser.QueueCreatedAssetRename(*spritePath);
			EDITOR_LOG_INFO("Successfully created sprite: {}", Engine::Unicode::WideToUtf8(spritePath->wstring()));
		}
	}
}

void ContentBrowserGridItem::ContextMenu_Shader(const std::filesystem::path& path)
{
	std::string ext = path.extension().string();
	for (auto& c : ext) c = static_cast<char>(tolower(c));

	ImGui::Separator();

	if (ext == ".hlsli")
	{
		if (ImGui::MenuItem((ICON_FA_ROTATE " " + LOCAL_LABEL("ContentBrowser.RecompileAllShaders")).c_str()))
		{
			HotReloadManager::Get().GetShaderReloader().RequestRecompileAll();
		}
	}
	else
	{
		if (ImGui::MenuItem((ICON_FA_CODE " " + LOCAL_LABEL("ContentBrowser.RecompileShader")).c_str()))
		{
			HotReloadManager::Get().GetShaderReloader().RecompileFile(path);
		}
	}
}

bool ContentBrowserGridItem::ConvertJsonToBinary(const std::filesystem::path& path)
{
	// 1. 파일 헤더로부터 실제 리소스 타입 감지 (파일명 무관)
	Engine::EResourceType assetType = PeekResourceType(path);

	// 2. 해당 타입에 맞는 표준 바이너리 확장자 결정
	std::string binExt = Engine::GetResourceBinaryExtension(assetType);

	// 3. 출력 경로 결정 (Wood.json -> Wood.bammat, foo.bammat.json -> foo.bammat)
	std::string baseStem = path.stem().string();
	if (baseStem.ends_with(binExt))
		baseStem = baseStem.substr(0, baseStem.length() - binExt.length());

	std::filesystem::path outPath = path.parent_path() / (baseStem + binExt);

	auto& rm = Engine::ResourceManager::Get();
	std::wstring relPath = std::filesystem::relative(path).wstring();
	Engine::Handle handle = rm.LoadFile(relPath);
	Engine::Resource* res = rm.GetResource(handle);
	if (!res)
	{
		NotificationManager::Get().AddNotification(LOCAL("Notification.BakeFailed"),
			LOCAL_FMT("Notification.JsonLoadFailed", path.filename().string()), ELogLevel::Error, 3.0f);
		return false;
	}

	const EResult result = rm.SaveToBeveFile(res, outPath.wstring());
	if (IsSuccess(result))
	{
		NotificationManager::Get().AddNotification(LOCAL("Notification.BakeSucceeded"),
			LOCAL_FMT("Notification.CreatedFile", outPath.filename().string()), ELogLevel::Info, 3.0f);
		EDITOR_LOG_INFO("[Asset Baking] Baked {} (Type: {}) -> {}",
			path.string(), static_cast<uint32>(assetType), outPath.string());
		return true;
	}

	NotificationManager::Get().AddNotification(LOCAL("Notification.BakeFailed"),
		LOCAL_FMT("Notification.BinarySaveFailed", outPath.filename().string()), ELogLevel::Error, 3.0f);
	return false;
}

bool ContentBrowserGridItem::ConvertBinaryToJson(const std::filesystem::path& path)
{
	std::filesystem::path outPath = path.parent_path() / (path.filename().wstring() + L".json");

	auto& rm = Engine::ResourceManager::Get();
	std::wstring relPath = std::filesystem::relative(path).wstring();
	Engine::Handle handle = rm.LoadFile(relPath);
	Engine::Resource* res = rm.GetResource(handle);
	if (!res)
	{
		NotificationManager::Get().AddNotification(LOCAL("Notification.ExportFailed"),
			LOCAL_FMT("Notification.BinaryLoadFailed", path.filename().string()), ELogLevel::Error, 3.0f);
		return false;
	}

	const EResult result = rm.SaveToJsonFile(res, outPath.wstring());
	if (IsSuccess(result))
	{
		NotificationManager::Get().AddNotification(LOCAL("Notification.ExportSucceeded"),
			LOCAL_FMT("Notification.CreatedFile", outPath.filename().string()), ELogLevel::Info, 3.0f);
		EDITOR_LOG_INFO("[Asset Export] Successfully exported binary to JSON: {} -> {}",
			path.string(), outPath.string());
		return true;
	}

	NotificationManager::Get().AddNotification(LOCAL("Notification.ExportFailed"),
		LOCAL_FMT("Notification.JsonSaveFailed", outPath.filename().string()), ELogLevel::Error, 3.0f);
	return false;
}
