#include "TextureEditor.h"
#include "AssetCache.h"
#include "AssetManager.h"
#include "AssetWorkerHost.h"
#include "EditorUI.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ResourceEditorPath.h"
#include "ResourceManager.h"
#include "SpriteEditor.h"
#include <stb_image_write.h>
#include <Windows.h>
#include <exception>
#include <fstream>
#include <limits>

namespace Editor
{
namespace
{
	struct ChannelExportStagingFile
	{
		std::filesystem::path Path;
		~ChannelExportStagingFile()
		{
			if (Path.empty()) return;
			std::error_code error;
			if (!std::filesystem::remove(Path, error) && error)
				BAM_LOG(Error, "Editor", "Asset", "Failed to remove channel export staging file: {}", error.message());
		}
	};

	EResult SaveChannelImage(const Tools::TextureChannelImage& image, const std::filesystem::path& output, int format)
	{
		if (!image.Width || !image.Height || image.Width > static_cast<uint32_t>((std::numeric_limits<int>::max)() / 4) ||
			image.Height > static_cast<uint32_t>((std::numeric_limits<int>::max)()) ||
			image.Pixels.size() != static_cast<uint64_t>(image.Width) * image.Height * 4)
		{
			BAM_LOG(Error, "Editor", "Asset", "Channel export has invalid dimensions or pixels.");
			return EResult::Fail;
		}
		ChannelExportStagingFile staged;
		if (!AssetWorkerHost::CreateTextureStagingPath(output, staged.Path))
		{
			BAM_LOG(Error, "Editor", "Asset", "Failed to create channel export staging file.");
			return EResult::Fail;
		}
		std::ofstream stream(staged.Path, std::ios::binary | std::ios::trunc);
		const auto write = [](void* context, void* data, int size) {
			static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
		};
		const int width = static_cast<int>(image.Width);
		const int height = static_cast<int>(image.Height);
		bool encoded = false;
		if (stream)
		{
			switch (format)
			{
			case 0:
			case 4: encoded = stbi_write_png_to_func(write, &stream, width, height, 4, image.Pixels.data(), width * 4) != 0; break;
			case 1: encoded = stbi_write_bmp_to_func(write, &stream, width, height, 4, image.Pixels.data()) != 0; break;
			case 2: encoded = stbi_write_tga_to_func(write, &stream, width, height, 4, image.Pixels.data()) != 0; break;
			case 3: encoded = stbi_write_jpg_to_func(write, &stream, width, height, 4, image.Pixels.data(), 95) != 0; break;
			default: break;
			}
		}
		stream.close();
		if (!encoded || !stream)
		{
			BAM_LOG(Error, "Editor", "Asset", "Failed to encode channel export image.");
			return EResult::Fail;
		}
		if (!MoveFileExW(staged.Path.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			BAM_LOG(Error, "Editor", "Asset", "Failed to publish channel export image: {}", GetLastError());
			return EResult::Fail;
		}
		return EResult::Success;
	}

	bool RefreshChannelOutputs(const std::vector<std::filesystem::path>& paths)
	{
		if (AssetCache::IsCreated())
			for (const auto& path : paths) AssetCache::Get().RequestInvalidate(path);
		if (!Engine::ResourceManager::IsCreated()) return true;

		bool success = true;
		auto& manager = Engine::ResourceManager::Get();
		for (const auto& handle : manager.GetResourceHandles<Engine::Texture>())
		{
			auto* texture = dynamic_cast<Engine::Texture*>(manager.GetResource(handle));
			if (!texture) continue;
			const auto& texturePath = texture->GetPath().empty() ? texture->GetKey() : texture->GetPath();
			for (const auto& path : paths)
			{
				if (!SameResourceEditorPath(texturePath, path)) continue;
				if (!IsSuccess(texture->Reload(path)))
				{
					success = false;
					BAM_LOG(Error, "Editor", "Asset", "Failed to reload channel output: {}", Engine::Unicode::WideToUtf8(path.wstring()));
				}
				break;
			}
		}
		return success;
	}

	void NotifyChannelExport(const std::string& message, ELogLevel level)
	{
		if (NotificationManager::IsCreated())
			NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.TextureTitle"), message, level);
	}
}

void TextureEditor::DrawChannelExportConfirmation()
{
	const auto title = LOCAL_LABEL("TextureEditor.ChannelExportConfirmTitle");
	if (m_ShowChannelExportConfirmation && !ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
	if (!m_ShowChannelExportConfirmation)
	{
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelExportConfirmMessage"));
	const float width = ImGui::GetFontSize() * 34.0f;
	EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(m_ChannelExportPath.wstring()).c_str(), width);
	if (m_ChannelOutputMode == 3)
		ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelJpegWarning"));
	if (m_ChannelOutputMode == 4)
	{
		auto dds = m_ChannelExportPath;
		auto bamtex = m_ChannelExportPath;
		dds.replace_extension(L".dds");
		bamtex.replace_extension(L".bamtex");
		EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(dds.wstring()).c_str(), width);
		EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(bamtex.wstring()).c_str(), width);
		ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelPartialOutput"));
	}
	const EditorUI::DialogAction actions[] = { { "EditorCommon.Cancel" }, { "TextureEditor.ChannelExport", true, true } };
	const int action = EditorUI::DialogButtonBar("ChannelExportActions", actions, IM_ARRAYSIZE(actions));
	if (action >= 0)
	{
		m_ShowChannelExportConfirmation = false;
		if (action == 1) StartChannelExport();
		m_ChannelExportPath.clear();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void TextureEditor::StartChannelExport()
{
	const auto output = Engine::PlatformPath::ResolveUri(m_ChannelExportPath);
	const bool compressed = m_ChannelOutputMode == 4;
	const int format = m_ChannelOutputMode;
	auto dds = output;
	auto bamtex = output;
	dds.replace_extension(L".dds");
	bamtex.replace_extension(L".bamtex");
	const auto extension = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(output.extension().wstring()));
	const bool validExtension = ((format == 0 || format == 4) && extension == ".png") ||
		(format == 1 && extension == ".bmp") || (format == 2 && extension == ".tga") ||
		(format == 3 && (extension == ".jpg" || extension == ".jpeg"));
	if (!m_ChannelPreviewImage || !AssetManager::IsCreated() || m_Conversion->InProgress ||
		!validExtension || Engine::PlatformPath::IsReadOnlyTarget(output) ||
		(compressed && (Engine::PlatformPath::IsReadOnlyTarget(dds) || Engine::PlatformPath::IsReadOnlyTarget(bamtex))) ||
		SameResourceEditorPath(output, m_TargetResourcePath) ||
		(compressed && (SameResourceEditorPath(dds, m_TargetResourcePath) || SameResourceEditorPath(bamtex, m_TargetResourcePath))))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelExportInvalid"), ELogLevel::Error);
		return;
	}
	for (const auto& input : m_ChannelInputs)
	{
		if (m_ChannelMode == 0 && !input.UseConstant && SameResourceEditorPath(output, input.Path))
		{
			NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelExportInputConflict"), ELogLevel::Error);
			return;
		}
	}
	if (m_ChannelMode == 1 && SameResourceEditorPath(output, GetChannelSplitSourcePath()))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelExportInputConflict"), ELogLevel::Error);
		return;
	}
	if (auto* editor = dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor")))
	{
		for (const auto& retained : editor->GetRetainedResourcePaths())
		{
			if (SameResourceEditorPath(retained, output) || (compressed &&
				(SameResourceEditorPath(retained, bamtex) || SameResourceEditorPath(retained, dds))))
			{
				NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ConversionOutputInUse"), ELogLevel::Warn);
				return;
			}
		}
	}

	const auto image = m_ChannelPreviewImage;
	const auto compressionMode = m_ChannelCompressionMode;
	const auto state = m_Conversion;
	state->InProgress = true;
	state->GeneratedSource = true;
	state->SourcePath = output;
	state->BamtexPath = compressed ? bamtex : std::filesystem::path{};
	state->DdsPath = compressed ? dds : std::filesystem::path{};
	state->SpritePath.clear();
	try
	{
		AssetManager::Get().ExecuteAsync([image, output, format] { return SaveChannelImage(*image, output, format); },
			[state, output, dds, bamtex, compressed, compressionMode](EResult result) {
				if (result != EResult::Success)
				{
					state->InProgress = false;
					NotifyChannelExport(LOCAL("TextureEditor.ChannelExportFailed"), ELogLevel::Error);
					return;
				}
				if (!RefreshChannelOutputs({ output }))
					NotifyChannelExport(LOCAL("TextureEditor.ConversionReloadFailed"), ELogLevel::Warn);
				if (!compressed)
				{
					state->InProgress = false;
					NotifyChannelExport(LOCAL_FMT("TextureEditor.ChannelExportSucceeded", Engine::Unicode::WideToUtf8(output.filename().wstring())), ELogLevel::Info);
					return;
				}
				tagTextureImportDesc desc{};
				desc.TargetFormat = Engine::ETextureFormat::BC7_RGBA_UNORM;
				desc.CompressFlags = ApplyTextureCompressionMode(
					ECompressFlags::GenerateMipMaps | ECompressFlags::HighQuality, compressionMode, desc.TargetFormat);
				try
				{
					AssetManager::Get().ImportAsync(output, output.parent_path(), &desc, [state, output, dds, bamtex](EResult importResult) {
						state->InProgress = false;
						if (importResult != EResult::Success)
						{
							NotifyChannelExport(LOCAL("TextureEditor.ChannelCompressionFailed"), ELogLevel::Error);
							return;
						}
						if (!RefreshChannelOutputs({ dds, bamtex }))
							NotifyChannelExport(LOCAL("TextureEditor.ConversionReloadFailed"), ELogLevel::Warn);
						NotifyChannelExport(LOCAL_FMT("TextureEditor.ChannelExportSucceeded", Engine::Unicode::WideToUtf8(output.filename().wstring())), ELogLevel::Info);
					});
				}
				catch (const std::exception& exception)
				{
					state->InProgress = false;
					BAM_LOG(Error, "Editor", "Asset", "Failed to queue channel compression: {}", exception.what());
					NotifyChannelExport(LOCAL("TextureEditor.ChannelCompressionFailed"), ELogLevel::Error);
				}
			});
	}
	catch (const std::exception& exception)
	{
		state->InProgress = false;
		BAM_LOG(Error, "Editor", "Asset", "Failed to start channel export: {}", exception.what());
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelExportFailed"), ELogLevel::Error);
	}
}
}
