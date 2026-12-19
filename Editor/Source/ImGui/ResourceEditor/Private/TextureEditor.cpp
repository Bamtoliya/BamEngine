#include "TextureEditor.h"
#include "AsyncResourceOpenService.h"
#include "SpriteEditor.h"
#include "ResourceEditorPath.h"
#include "EditorUI.h"
#include "Functions.h"
#include "ResourceManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ImGuiManager.h"
#include "AssetCache.h"
#include "AssetManager.h"
#include "AssetOutputRedirect.h"
#include "AssetPathRelocation.h"
#include "AssetWorkerHost.h"
#include "FileDialogs.h"
#include <IconsFontAwesome7.h>
#include <algorithm>
#include <cstring>
#include <utility>
#include <Windows.h>

namespace Editor
{
namespace
{
	bool IsTextureEditorConversionSource(const std::filesystem::path& path)
	{
		const auto ext = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
		return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
	}

	// 읽기 전용 원본의 출력은 프로젝트 애셋 아래 재현 경로로 돌린다(텍스처 인스펙터와 같은 규칙).
	std::filesystem::path TextureEditorOutputPath(const std::filesystem::path& source, const wchar_t* extension)
	{
		auto output = ResolveReadOnlyOutputDirectory(source.parent_path(), L"Texture") / source.filename();
		return output.replace_extension(extension);
	}

	struct TextureEditorStagedFile
	{
		std::filesystem::path Path;
		~TextureEditorStagedFile()
		{
			if (Path.empty()) return;
			std::error_code error;
			if (!std::filesystem::remove(Path, error) && error)
				BAM_LOG(Error, "Editor", "Asset", "Failed to remove staged sprite: {}", error.message());
		}
	};

	bool CreateTextureEditorSprite(const std::filesystem::path& texturePath, const std::filesystem::path& outputPath)
	{
		TextureEditorStagedFile staged;
		if (!AssetWorkerHost::CreateTextureStagingPath(outputPath, staged.Path)) return false;
		auto& manager = Engine::ResourceManager::Get();
		SpriteCreateDesc desc;
		desc.texture = static_cast<ResourceHandle<Engine::Texture>>(manager.LoadFile(texturePath.wstring()));
		if (!desc.texture.IsValid() || !desc.texture.Get() || !desc.texture.Get()->GetRHITexture()) return false;
		desc.Path = outputPath.wstring();
		desc.Key = Engine::PlatformPath::ToProjectRelative(outputPath).wstring();
		auto* sprite = Engine::Sprite::Create(&desc);
		if (!sprite) return false;
		const bool valid = sprite->GetTextureHandle().IsValid() && sprite->GetTextureHandle().Get();
		const auto saved = valid ? manager.SaveToBinaryFile(sprite, staged.Path.wstring()) : EResult::Fail;
		Engine::ResourceManager::DestroyUnregisteredResource(sprite);
		if (saved != EResult::Success) return false;
		if (!MoveFileExW(staged.Path.c_str(), outputPath.c_str(), MOVEFILE_WRITE_THROUGH))
		{
			BAM_LOG(Error, "Editor", "Asset", "Failed to create converted sprite: {}, error={}",
				Engine::Unicode::WideToUtf8(outputPath.wstring()), GetLastError());
			return false;
		}
		if (AssetCache::IsCreated()) AssetCache::Get().RequestInvalidate(outputPath);
		return true;
	}
}

bool TextureEditor::IsSupported(const std::filesystem::path& path) const
{
	const auto ext = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
	return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" ||
		ext == ".dds" || ext == ".hdr" || ext == ".bamtex" ||
		Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamtex.json");
}

bool TextureEditor::IsConversionOutput(const std::filesystem::path& path) const
{
	return m_Conversion->InProgress &&
		((m_Conversion->GeneratedSource && SameResourceEditorPath(path, m_Conversion->SourcePath)) ||
			SameResourceEditorPath(path, m_Conversion->BamtexPath) || SameResourceEditorPath(path, m_Conversion->DdsPath) ||
			SameResourceEditorPath(path, m_Conversion->SpritePath));
}

std::vector<std::filesystem::path> TextureEditor::GetRetainedResourcePaths() const
{
	auto paths = ResourceEditorInterface::GetRetainedResourcePaths();
	if (m_Conversion->InProgress)
	{
		paths.push_back(m_Conversion->SourcePath);
		if (!m_Conversion->BamtexPath.empty()) paths.push_back(m_Conversion->BamtexPath);
		if (!m_Conversion->DdsPath.empty()) paths.push_back(m_Conversion->DdsPath);
		if (!m_Conversion->SpritePath.empty()) paths.push_back(m_Conversion->SpritePath);
	}
	return paths;
}

bool TextureEditor::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
{
	if (m_Conversion->InProgress &&
		(relocation.Affects(m_Conversion->SourcePath) || relocation.Affects(m_Conversion->BamtexPath) ||
			relocation.Affects(m_Conversion->DdsPath) ||
			(!m_Conversion->SpritePath.empty() && relocation.Affects(m_Conversion->SpritePath))))
		return false;

	bool affectsChannelInput = relocation.Affects(m_ChannelSplitPath);
	for (const auto& input : m_ChannelInputs)
		affectsChannelInput |= relocation.Affects(input.Path);
	if (m_ChannelMode == 1 && m_UseCurrentSplitSource)
		affectsChannelInput |= relocation.Affects(m_TargetResourcePath);
	if (affectsChannelInput && m_ChannelJob.valid()) return false;
	bool affectsArrayPaths = relocation.Affects(m_ArrayManifestPath);
	for (const auto& slice : m_ArrayManifest.Slices)
		affectsArrayPaths |= relocation.Affects(slice.SourcePath);
	if (!PrepareTargetPathRelocation(relocation)) return false;
	relocation.Add(m_ChannelSplitPath);
	for (auto& input : m_ChannelInputs) relocation.Add(input.Path);
	relocation.Add(m_ArrayManifestPath);
	for (auto& slice : m_ArrayManifest.Slices) relocation.Add(slice.SourcePath);
	if (affectsChannelInput) relocation.AfterCommit([this] { InvalidateChannelPreview(); });
	if (affectsArrayPaths) relocation.AfterCommit([this] { m_ArrayDiagnosticsDirty = true; });
	return true;
}

TextureEditor::~TextureEditor()
{
	CancelAsyncOpen();
}

void TextureEditor::ReleaseResourceDocument()
{
	CancelAsyncOpen();
	m_TextureHandle.Reset();
	m_ShowConversionConfirmation = false;
	m_PendingSource.clear();
	ResetTextureChannels();
}

void TextureEditor::ApplyLoadedTexture(const std::filesystem::path& path, ResourceHandle<Engine::Texture> handle)
{
	m_TextureHandle.Reset();
	m_ShowConversionConfirmation = false;
	m_PendingSource.clear();
	if (m_ChannelMode == 1 && m_UseCurrentSplitSource && !SameResourceEditorPath(path, m_TargetResourcePath))
		InvalidateChannelPreview();
	m_TargetResourcePath = path;
	m_TextureHandle = std::move(handle);
	if (IsTextureEditorConversionSource(path))
	{
		m_ImportDesc = TextureImporter::GetDefaultImportDesc(path);
		m_ImportDesc.CompressFlags &= ~ECompressFlags::NormalMap;
	}
}

void TextureEditor::SetTargetResource(const std::filesystem::path& path)
{
	CancelAsyncOpen();
	if (IsConversionOutput(path))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ConversionTargetBusy"), ELogLevel::Warn);
		return;
	}
	auto handle = static_cast<ResourceHandle<Engine::Texture>>(Engine::ResourceManager::Get().LoadFile(path.wstring()));
	if (!handle.IsValid() || !handle.Get() || !handle.Get()->GetRHITexture())
	{
		NotificationManager::Get().AddNotification(GetDisplayName(),
			LOCAL_FMT("Notification.ResourceLoadFailed", Engine::Unicode::WideToUtf8(path.filename().wstring())), ELogLevel::Error);
		return;
	}
	ApplyLoadedTexture(path, std::move(handle));
}

bool TextureEditor::BeginAsyncOpen(const std::filesystem::path& path)
{
	if (!IsSupported(path) || IsConversionOutput(path))
		return false;

	CancelAsyncOpen();

	m_AsyncTargetPath = path;
	m_AsyncStartTime = std::chrono::steady_clock::now();
	m_AsyncLoadStart = m_AsyncStartTime;
	m_AsyncLoadDurationMs = 0.0;
	m_AsyncStage = EAsyncStage::WaitingBackground;
	m_AsyncProgress = 0.08f;

	Open();
	Focus();
	return true;
}

bool TextureEditor::StepAsyncOpen(float maxTimeSeconds)
{
	using Clock = std::chrono::steady_clock;
	using Milliseconds = std::chrono::duration<double, std::milli>;
	const auto stepDeadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(
		std::chrono::duration<float>(maxTimeSeconds));

	if (m_AsyncStage == EAsyncStage::WaitingBackground)
	{
		m_AsyncStage = EAsyncStage::LoadingResource;
		m_AsyncProgress = 0.35f;
		m_AsyncLoadStart = Clock::now();
	}

	if (m_AsyncStage == EAsyncStage::LoadingResource)
	{
		if (IsConversionOutput(m_AsyncTargetPath))
		{
			NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ConversionTargetBusy"), ELogLevel::Warn);
			m_AsyncPendingTexture.Reset();
			m_AsyncTargetPath.clear();
			m_AsyncProgress = 0.0f;
			m_AsyncStage = EAsyncStage::None;
			return true;
		}

		auto handle = static_cast<ResourceHandle<Engine::Texture>>(Engine::ResourceManager::Get().LoadFile(m_AsyncTargetPath.wstring()));
		if (!handle.IsValid() || !handle.Get() || !handle.Get()->GetRHITexture())
		{
			NotificationManager::Get().AddNotification(GetDisplayName(),
				LOCAL_FMT("Notification.ResourceLoadFailed", Engine::Unicode::WideToUtf8(m_AsyncTargetPath.filename().wstring())), ELogLevel::Error);
			m_AsyncPendingTexture.Reset();
			m_AsyncTargetPath.clear();
			m_AsyncProgress = 0.0f;
			m_AsyncStage = m_TextureHandle.Get() ? EAsyncStage::None : EAsyncStage::Failed;
			return true;
		}

		m_AsyncPendingTexture = std::move(handle);
		m_AsyncLoadDurationMs = Milliseconds(Clock::now() - m_AsyncLoadStart).count();
		m_AsyncStage = EAsyncStage::Finalizing;
		m_AsyncProgress = 0.75f;

		if (Clock::now() >= stepDeadline)
			return false;
	}

	if (m_AsyncStage == EAsyncStage::Finalizing)
	{
		auto targetPath = std::move(m_AsyncTargetPath);
		auto pendingTexture = std::move(m_AsyncPendingTexture);
		ApplyLoadedTexture(targetPath, std::move(pendingTexture));
		const double totalMs = Milliseconds(Clock::now() - m_AsyncStartTime).count();

		EDITOR_LOG_INFO("[ResourceOpenTiming] Texture {}: resource={:.2f}ms, total={:.2f}ms (async)",
			Engine::Unicode::WideToUtf8(targetPath.wstring()), m_AsyncLoadDurationMs, totalMs);

		m_AsyncProgress = 1.0f;
		m_AsyncStage = EAsyncStage::None;
		return true;
	}

	return true;
}

void TextureEditor::CancelAsyncOpen()
{
	AsyncResourceOpenService::Get().CancelRequestsForEditor(this);
	m_AsyncStage = EAsyncStage::None;
	m_AsyncProgress = 0.0f;
	m_AsyncTargetPath.clear();
	m_AsyncPendingTexture.Reset();
}

void TextureEditor::DrawAsyncLoadingOverlay()
{
	DrawStandardAsyncLoadingOverlay(m_AsyncTargetPath, m_AsyncProgress,
		m_AsyncStage == EAsyncStage::WaitingBackground, m_AsyncStage == EAsyncStage::Failed);
}

void TextureEditor::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	DrawCopyResourcePath(toolbar);
	ImGui::BeginDisabled(IsAsyncLoading() || !m_TextureHandle.Get() || IsConversionOutput(m_TargetResourcePath));
	if (toolbar.Button("TextureEditor.OpenSpriteEditor", ICON_FA_CROP_SIMPLE, "TextureEditor.OpenSpriteEditor"))
	{
		if (auto* editor = dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor")))
			editor->OpenInSpriteMode(m_TargetResourcePath);
		else
			NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.SpriteEditorUnavailable"), ELogLevel::Error);
	}
	ImGui::EndDisabled();
}

void TextureEditor::DrawCustomContent()
{
	UpdateChannelPreview();
	if (!ImGui::BeginTabBar("##TextureEditorTabs")) return;
	if (ImGui::BeginTabItem(LOCAL_LABEL("TextureEditor.InformationMode").c_str()))
	{
		DrawTextureInformation();
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem(LOCAL_LABEL("TextureEditor.ChannelTools").c_str()))
	{
		DrawTextureChannels();
		ImGui::EndTabItem();
	}
	if (ImGui::BeginTabItem(LOCAL_LABEL("TextureEditor.ArrayBuilderTab").c_str()))
	{
		DrawTextureArrayBuilder();
		ImGui::EndTabItem();
	}
	ImGui::EndTabBar();
}

void TextureEditor::DrawTextureInformation()
{
	if (m_TargetResourcePath.empty())
	{
		EditorUI::EmptyState("ResourceEditor.NoResource");
		return;
	}
	auto* texture = m_TextureHandle.Get();
	auto* rhiTexture = texture ? texture->GetRHITexture() : nullptr;
	AssetCache::ThumbnailView thumbnail{};
	bool useTexture = rhiTexture && rhiTexture->GetDimension() == Engine::ETextureDimension::Texture2D &&
		rhiTexture->GetArraySize() == 1 && rhiTexture->GetWidth() > 0 && rhiTexture->GetHeight() > 0;
	auto* previewTexture = useTexture ? rhiTexture : nullptr;
	auto id = ImGuiManager::Get().GetImGuiTextureID(previewTexture);
	if (id == ImTextureID{})
	{
		useTexture = false;
		thumbnail = AssetCache::Get().GetThumbnailView({}, m_TargetResourcePath);
		previewTexture = thumbnail.Texture;
		id = ImGuiManager::Get().GetImGuiTextureID(previewTexture);
	}
	if (previewTexture && id != ImTextureID{})
	{
		if (useTexture) ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.TexturePreview"));
		else ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.ThumbnailPreview"));
		ImGui::TextUnformatted(LOCAL_CSTR("TextureEditor.PreviewSize"));
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::SliderFloat("##TexturePreviewSize", &m_PreviewSize, 64.0f, 768.0f, "%.0f");
		const float width = useTexture ? static_cast<float>(rhiTexture->GetWidth())
			: static_cast<float>(thumbnail.Texture->GetWidth()) * (thumbnail.UV1.x - thumbnail.UV0.x);
		const float height = useTexture ? static_cast<float>(rhiTexture->GetHeight())
			: static_cast<float>(thumbnail.Texture->GetHeight()) * (thumbnail.UV1.y - thumbnail.UV0.y);
		const float availableWidth = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
		const float scale = (std::min)(m_PreviewSize / (std::max)(1.0f, (std::max)(width, height)),
			availableWidth / (std::max)(1.0f, width));
		ImGui::Image(id, ImVec2(width * scale, height * scale),
			useTexture ? ImVec2(0.0f, 0.0f) : thumbnail.UV0, useTexture ? ImVec2(1.0f, 1.0f) : thumbnail.UV1);
	}
	else
		ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.NoPreviewAvailable"));

	if (EditorUI::BeginPropertyTable("TextureInformation", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("EditorCommon.Path");
		const auto pathText = Engine::Unicode::WideToUtf8(m_TargetResourcePath.wstring());
		const bool clipped = ImGui::CalcTextSize(pathText.c_str()).x > ImGui::GetContentRegionAvail().x;
		ImGui::TextUnformatted(pathText.c_str());
		if (clipped && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", pathText.c_str());
		if (rhiTexture)
		{
			EditorUI::PropertyRow("TextureEditor.Dimensions");
			ImGui::Text(LOCAL_CSTR("TextureEditor.DimensionValue"), rhiTexture->GetWidth(), rhiTexture->GetHeight());
		}
		EditorUI::EndPropertyTable();
	}
	DrawTextureConversion();
	DrawTextureConversionConfirmation();
}

void TextureEditor::DrawCompressionMode(const char* id, ETextureCompressionMode& mode)
{
	constexpr ETextureCompressionMode values[] = { ETextureCompressionMode::GpuBC7,
		ETextureCompressionMode::CpuFast, ETextureCompressionMode::CpuStandard };
	const std::string labels[] = { LOCAL("TextureEditor.CompressionGpu"),
		LOCAL("TextureEditor.CompressionCpuFast"), LOCAL("TextureEditor.CompressionCpuStandard") };
	const char* names[] = { labels[0].c_str(), labels[1].c_str(), labels[2].c_str() };
	int selected = 0;
	for (int i = 0; i < IM_ARRAYSIZE(values); ++i)
		if (values[i] == mode) selected = i;
	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::Combo(id, &selected, names, IM_ARRAYSIZE(names)))
		mode = values[selected];
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("%s", LOCAL_CSTR("TextureEditor.CompressionModeTooltip"));
}

void TextureEditor::DrawTextureConversion()
{
	ImGui::Separator();
	ImGui::TextUnformatted(LOCAL_CSTR("TextureEditor.ConversionSettings"));
	const bool readOnly = Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath);
	if (!IsTextureEditorConversionSource(m_TargetResourcePath))
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.ConversionUnsupported"));
		return;
	}
	if (readOnly) ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ReadOnlySourceRedirect"));
	ImGui::BeginDisabled(m_Conversion->InProgress);
	const Engine::ETextureFormat values[] = {
		Engine::ETextureFormat::BC1_RGBA_UNORM, Engine::ETextureFormat::BC2_RGBA_UNORM,
		Engine::ETextureFormat::BC3_RGBA_UNORM, Engine::ETextureFormat::BC4_R_UNORM,
		Engine::ETextureFormat::BC5_RG_UNORM, Engine::ETextureFormat::BC7_RGBA_UNORM
	};
	const std::string labels[] = { "BC1 (DXT1)", "BC2 (DXT3)", "BC3 (DXT5)",
		LOCAL("TextureInspector.BC4"), LOCAL("TextureInspector.BC5"), LOCAL("TextureInspector.BC7") };
	const char* names[] = { labels[0].c_str(), labels[1].c_str(), labels[2].c_str(),
		labels[3].c_str(), labels[4].c_str(), labels[5].c_str() };
	int format = 0;
	for (int i = 0; i < IM_ARRAYSIZE(values); ++i)
		if (values[i] == m_ImportDesc.TargetFormat) format = i;
	if (EditorUI::BeginPropertyTable("TextureConversionSettings", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("TextureInspector.TargetFormat");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::Combo("##TextureFormat", &format, names, IM_ARRAYSIZE(names)))
		{
			m_ImportDesc.TargetFormat = values[format];
			if (values[format] == Engine::ETextureFormat::BC4_R_UNORM || values[format] == Engine::ETextureFormat::BC5_RG_UNORM)
				m_ImportDesc.CompressFlags &= ~ECompressFlags::SRGB;
		}
		EditorUI::PropertyRow("TextureEditor.CompressionMode");
		const bool isBC7 = m_ImportDesc.TargetFormat == Engine::ETextureFormat::BC7_RGBA_UNORM;
		auto displayedMode = isBC7 ? m_CompressionMode : ETextureCompressionMode::CpuStandard;
		ImGui::BeginDisabled(!isBC7);
		DrawCompressionMode("##TextureCompressionMode", displayedMode);
		ImGui::EndDisabled();
		if (isBC7) m_CompressionMode = displayedMode;
		else
			ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.CompressionNonBc7"));
		const auto drawFlag = [this](const char* label, const char* id, ECompressFlags flag) {
			EditorUI::PropertyRow(label);
			bool enabled = (static_cast<uint32>(m_ImportDesc.CompressFlags) & static_cast<uint32>(flag)) != 0;
			if (ImGui::Checkbox(id, &enabled))
			{
				if (enabled) m_ImportDesc.CompressFlags |= flag;
				else m_ImportDesc.CompressFlags &= ~flag;
			}
		};
		drawFlag("TextureInspector.GenerateMipMaps", "##TextureMipmaps", ECompressFlags::GenerateMipMaps);
		drawFlag("TextureInspector.PreserveAlphaCoverage", "##TexturePreserveAlphaCoverage", ECompressFlags::PreserveAlphaCoverage);
		drawFlag("TextureEditor.ParallelCompression", "##TextureHighQuality", ECompressFlags::HighQuality);
		ImGui::BeginDisabled(m_ImportDesc.TargetFormat == Engine::ETextureFormat::BC4_R_UNORM ||
			m_ImportDesc.TargetFormat == Engine::ETextureFormat::BC5_RG_UNORM);
		drawFlag("TextureInspector.SRGB", "##TextureSRGB", ECompressFlags::SRGB);
		ImGui::EndDisabled();
		EditorUI::PropertyRow("TextureInspector.AutoSprite");
		ImGui::Checkbox("##AutoCreateSprite", &m_AutoCreateSprite);
		EditorUI::EndPropertyTable();
	}
	if (m_AutoCreateSprite) ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.SpriteNoOverwrite"));
	if (Engine::ToLowerStr(Engine::Unicode::WideToUtf8(m_TargetResourcePath.extension().wstring())) == ".tga")
		ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.TgaCodecRequired"));
	if (ImGui::Button(LOCAL_LABEL("TextureEditor.Convert").c_str()))
	{
		m_PendingSource = m_TargetResourcePath;
		m_ShowConversionConfirmation = true;
	}
	ImGui::EndDisabled();
	if (m_Conversion->InProgress) ImGui::TextDisabled("%s", LOCAL_CSTR("TextureInspector.Importing"));
}

void TextureEditor::DrawTextureConversionConfirmation()
{
	const auto title = LOCAL_LABEL("TextureEditor.ConversionConfirmTitle");
	if (m_ShowConversionConfirmation && !ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
	if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		if (!m_ShowConversionConfirmation)
		{
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}
		const auto bamtex = TextureEditorOutputPath(m_PendingSource, L".bamtex");
		const auto dds = TextureEditorOutputPath(m_PendingSource, L".dds");
		ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ConversionConfirmMessage"));
		const float pathMaxW = ImGui::GetFontSize() * 34.0f;
		EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(bamtex.wstring()).c_str(), pathMaxW);
		EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(dds.wstring()).c_str(), pathMaxW);
		if (m_AutoCreateSprite)
		{
			const auto sprite = TextureEditorOutputPath(m_PendingSource, L".bamsprite");
			EditorUI::TextEllipsis(Engine::Unicode::WideToUtf8(sprite.wstring()).c_str(), pathMaxW);
			ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.SpriteNoOverwrite"));
		}
		const EditorUI::DialogAction actions[] = { { "EditorCommon.Cancel" }, { "TextureEditor.Convert", true, true } };
		const int action = EditorUI::DialogButtonBar("TextureConversionActions", actions, IM_ARRAYSIZE(actions));
		if (action >= 0)
		{
			m_ShowConversionConfirmation = false;
			if (action == 1) StartTextureConversion();
			m_PendingSource.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}

void TextureEditor::StartTextureConversion()
{
	const auto source = Engine::PlatformPath::ResolveUri(m_PendingSource);
	const auto bamtex = TextureEditorOutputPath(source, L".bamtex");
	const auto dds = TextureEditorOutputPath(source, L".dds");
	const auto sprite = TextureEditorOutputPath(source, L".bamsprite");
	std::error_code error;
	if (m_Conversion->InProgress || !SameResourceEditorPath(source, m_TargetResourcePath) ||
		!IsTextureEditorConversionSource(source) || !std::filesystem::is_regular_file(source, error) || error ||
		Engine::PlatformPath::IsReadOnlyTarget(bamtex) ||
		Engine::PlatformPath::IsReadOnlyTarget(dds) || (m_AutoCreateSprite && Engine::PlatformPath::IsReadOnlyTarget(sprite)))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ConversionRequestFailed"), ELogLevel::Error);
		return;
	}
	if (m_AutoCreateSprite && (std::filesystem::exists(sprite, error) || error))
	{
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.SpriteAlreadyExists"), ELogLevel::Error);
		return;
	}
	if (auto* editor = dynamic_cast<SpriteEditor*>(ImGuiManager::Get().GetImGuiPanel(L"Sprite Editor")))
	{
		for (const auto& retained : editor->GetRetainedResourcePaths())
		{
			if (SameResourceEditorPath(retained, bamtex) || SameResourceEditorPath(retained, dds) ||
				(m_AutoCreateSprite && SameResourceEditorPath(retained, sprite)))
			{
				NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ConversionOutputInUse"), ELogLevel::Warn);
				return;
			}
		}
	}
	auto desc = m_ImportDesc;
	desc.CompressFlags = ApplyTextureCompressionMode(desc.CompressFlags, m_CompressionMode, desc.TargetFormat);
	const auto state = m_Conversion;
	state->InProgress = true;
	state->GeneratedSource = false;
	state->SourcePath = source;
	state->BamtexPath = bamtex;
	state->DdsPath = dds;
	state->SpritePath = m_AutoCreateSprite ? sprite : std::filesystem::path{};
	const bool createSprite = m_AutoCreateSprite;
	if (!SameResourceEditorPath(bamtex.parent_path(), source.parent_path()))
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL_FMT("ContentBrowser.ImportRedirected",
			Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(bamtex.parent_path()))), ELogLevel::Warn);
	AssetManager::Get().ImportAsync(source, bamtex.parent_path(), &desc, [state, source, bamtex, dds, sprite, createSprite](EResult result) {
		state->InProgress = false;
		if (result == EResult::Success && AssetCache::IsCreated())
		{
			AssetCache::Get().RequestInvalidate(bamtex);
			AssetCache::Get().RequestInvalidate(dds);
		}
		bool reloadFailed = false;
		if (result == EResult::Success && Engine::ResourceManager::IsCreated())
		{
			auto& manager = Engine::ResourceManager::Get();
			for (const auto& handle : manager.GetResourceHandles<Engine::Texture>())
			{
				auto* texture = dynamic_cast<Engine::Texture*>(manager.GetResource(handle));
				if (!texture) continue;
				const auto& texturePath = texture->GetPath().empty() ? texture->GetKey() : texture->GetPath();
				const auto* output = SameResourceEditorPath(texturePath, bamtex) ? &bamtex
					: SameResourceEditorPath(texturePath, dds) ? &dds : nullptr;
				if (output && !IsSuccess(texture->Reload(*output)))
				{
					reloadFailed = true;
					BAM_LOG(Error, "Editor", "Asset", "Failed to reload converted texture: {}", Engine::Unicode::WideToUtf8(output->wstring()));
				}
			}
		}
		const bool spriteFailed = result == EResult::Success && createSprite &&
			(!Engine::ResourceManager::IsCreated() || !CreateTextureEditorSprite(bamtex, sprite));
		if (NotificationManager::IsCreated())
		{
			NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.TextureTitle"),
				result == EResult::Success ? LOCAL_FMT("TextureEditor.ConversionSucceeded", Engine::Unicode::WideToUtf8(source.filename().wstring()))
					: LOCAL_FMT("TextureEditor.ConversionFailed", Engine::Unicode::WideToUtf8(source.filename().wstring())),
				result == EResult::Success ? ELogLevel::Info : ELogLevel::Error);
			if (reloadFailed) NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.TextureTitle"),
				LOCAL("TextureEditor.ConversionReloadFailed"), ELogLevel::Warn);
			if (spriteFailed) NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.TextureTitle"),
				LOCAL("TextureEditor.SpriteGenerationFailed"), ELogLevel::Error);
			else if (result == EResult::Success && createSprite)
				NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.TextureTitle"),
					LOCAL_FMT("TextureEditor.SpriteGenerationSucceeded", Engine::Unicode::WideToUtf8(sprite.filename().wstring())), ELogLevel::Info);
		}
	});
}

namespace
{
	std::string FormatTextureArrayDiagnostic(const TextureArrayDiagnostic& diag)
	{
		const std::string sliceLabel = diag.SliceIndex >= 0
			? "#" + std::to_string(diag.SliceIndex) + " (ID " + std::to_string(diag.SliceId) + ")"
			: LOCAL("TextureEditor.ArrayManifestScope");
		switch (diag.Code)
		{
		case ETextureArrayDiagnosticCode::EmptySlices:
			return LOCAL("TextureEditor.ArrayDiagEmptySlices");
		case ETextureArrayDiagnosticCode::InvalidTargetSize:
			return LOCAL("TextureEditor.ArrayDiagInvalidTargetSize");
		case ETextureArrayDiagnosticCode::EmptyPath:
			return LOCAL_FMT("TextureEditor.ArrayDiagEmptyPath", sliceLabel);
		case ETextureArrayDiagnosticCode::MissingFile:
			return LOCAL_FMT("TextureEditor.ArrayDiagMissingFile", sliceLabel);
		case ETextureArrayDiagnosticCode::UnsupportedFormat:
			return LOCAL_FMT("TextureEditor.ArrayDiagUnsupportedFormat", sliceLabel);
		case ETextureArrayDiagnosticCode::UnreadableDimensions:
			return LOCAL_FMT("TextureEditor.ArrayDiagUnreadableDimensions", sliceLabel);
		case ETextureArrayDiagnosticCode::SizeMismatch:
			return LOCAL_FMT("TextureEditor.ArrayDiagSizeMismatch", sliceLabel, diag.ActualWidth, diag.ActualHeight);
		case ETextureArrayDiagnosticCode::WillResize:
			return LOCAL_FMT("TextureEditor.ArrayDiagWillResize", sliceLabel, diag.ActualWidth, diag.ActualHeight);
		case ETextureArrayDiagnosticCode::DuplicateSliceId:
			return LOCAL_FMT("TextureEditor.ArrayDiagDuplicateSliceId", sliceLabel, diag.SliceId);
		}
		return diag.Message;
	}

	std::filesystem::path EnsureTextureArrayManifestExtension(std::filesystem::path path)
	{
		if (TextureArrayBuilder::IsManifestPath(path)) return path;
		const auto ext = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
		if (ext == ".json")
			path.replace_extension(L".bamtexarray.json");
		else
			path += L".bamtexarray.json";
		return path;
	}
}

void TextureEditor::RefreshTextureArrayDiagnostics()
{
	m_ArrayDiagnostics = TextureArrayBuilder::Validate(m_ArrayManifest);
	m_ArrayDiagnosticsDirty = false;
}

void TextureEditor::OpenTextureArrayManifest(const std::filesystem::path& path)
{
	TextureArrayManifest loaded;
	const auto result = TextureArrayBuilder::LoadManifest(path, loaded);
	if (!result)
	{
		BAM_LOG(Error, "Editor", "Asset", "Failed to load Texture2DArray manifest: {}, {}",
			Engine::Unicode::WideToUtf8(path.wstring()), result.Error);
		NotificationManager::Get().AddNotification(GetDisplayName(),
			LOCAL_FMT("TextureEditor.ArrayLoadFailed", Engine::Unicode::WideToUtf8(path.filename().wstring())), ELogLevel::Error);
		return;
	}
	m_ArrayManifest = std::move(loaded);
	m_ArrayManifestPath = path;
	m_ArrayDiagnosticsDirty = true;
	RefreshTextureArrayDiagnostics();
	NotificationManager::Get().AddNotification(GetDisplayName(),
		LOCAL_FMT("TextureEditor.ArrayLoadSucceeded", Engine::Unicode::WideToUtf8(path.filename().wstring())), ELogLevel::Info);
}

void TextureEditor::SaveTextureArrayManifest()
{
	std::wstring selected;
	const std::wstring defaultName = m_ArrayManifestPath.empty()
		? L"TextureArray.bamtexarray.json" : m_ArrayManifestPath.filename().wstring();
	const std::vector<FileDialogFilter> filters{
		{ Engine::Unicode::Utf8ToWide(LOCAL("TextureEditor.ArrayManifestFilter")), L"*.bamtexarray.json" }
	};
	if (!FileDialogs::SaveFileDialog(selected, filters, defaultName, L"json", EFileDialogContext::General))
		return;
	const auto outputPath = EnsureTextureArrayManifestExtension(selected);
	const auto result = TextureArrayBuilder::SaveManifest(outputPath, m_ArrayManifest);
	if (!result)
	{
		BAM_LOG(Error, "Editor", "Asset", "Failed to save Texture2DArray manifest: {}, {}",
			Engine::Unicode::WideToUtf8(outputPath.wstring()), result.Error);
		NotificationManager::Get().AddNotification(GetDisplayName(),
			LOCAL_FMT("TextureEditor.ArraySaveFailed", Engine::Unicode::WideToUtf8(outputPath.filename().wstring())), ELogLevel::Error);
		return;
	}
	m_ArrayManifestPath = outputPath;
	NotificationManager::Get().AddNotification(GetDisplayName(),
		LOCAL_FMT("TextureEditor.ArraySaveSucceeded", Engine::Unicode::WideToUtf8(outputPath.filename().wstring())), ELogLevel::Info);
}

void TextureEditor::DrawTextureArrayBuilder()
{
	if (m_ArrayDiagnosticsDirty)
		RefreshTextureArrayDiagnostics();

	EditorUI::TextWrappedDisabled(LOCAL_CSTR("TextureEditor.ArrayBuilderHelp"));

	EditorUI::TextButtonOptions addOpt;
	addOpt.Icon = ICON_FA_PLUS;
	if (EditorUI::TextButton("##ArrayAddSlice", "TextureEditor.ArrayAddSlice", addOpt))
	{
		std::wstring selected;
		const std::vector<FileDialogFilter> filters{
			{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ImageFiles")), L"*.png;*.jpg;*.jpeg;*.bmp;*.tga" }
		};
		if (FileDialogs::OpenFileDialog(selected, filters, L"", EFileDialogContext::ResourceOpen))
		{
			TextureArrayBuilder::AddSlice(m_ArrayManifest, selected);
			m_ArrayDiagnosticsDirty = true;
		}
	}

	const bool canAddCurrent = !m_TargetResourcePath.empty() &&
		TextureArrayBuilder::IsSupportedSourceExtension(m_TargetResourcePath);
	EditorUI::TextButtonOptions addCurrentOpt;
	addCurrentOpt.Icon = ICON_FA_PLUS;
	addCurrentOpt.SameLine = true;
	addCurrentOpt.Enabled = canAddCurrent;
	if (EditorUI::TextButton("##ArrayAddCurrent", "TextureEditor.ArrayAddCurrent", addCurrentOpt))
	{
		TextureArrayBuilder::AddSlice(m_ArrayManifest, m_TargetResourcePath);
		m_ArrayDiagnosticsDirty = true;
	}

	EditorUI::TextButtonOptions loadOpt;
	loadOpt.Icon = ICON_FA_FOLDER_OPEN;
	loadOpt.SameLine = true;
	if (EditorUI::TextButton("##ArrayLoadManifest", "TextureEditor.ArrayLoadManifest", loadOpt))
	{
		std::wstring selected;
		const std::vector<FileDialogFilter> filters{
			{ Engine::Unicode::Utf8ToWide(LOCAL("TextureEditor.ArrayManifestFilter")), L"*.bamtexarray.json" }
		};
		if (FileDialogs::OpenFileDialog(selected, filters, L"", EFileDialogContext::ResourceOpen))
			OpenTextureArrayManifest(selected);
	}

	EditorUI::TextButtonOptions saveOpt;
	saveOpt.Icon = ICON_FA_FLOPPY_DISK;
	saveOpt.SameLine = true;
	saveOpt.Style = EditorUI::EButtonStyle::Primary;
	if (EditorUI::TextButton("##ArraySaveManifest", "TextureEditor.ArraySaveManifest", saveOpt))
		SaveTextureArrayManifest();

	EditorUI::TextButtonOptions validateOpt;
	validateOpt.Icon = ICON_FA_CHECK;
	validateOpt.SameLine = true;
	if (EditorUI::TextButton("##ArrayValidate", "TextureEditor.ArrayValidate", validateOpt))
		m_ArrayDiagnosticsDirty = true;

	EditorUI::TextButtonOptions clearOpt;
	clearOpt.Icon = ICON_FA_TRASH;
	clearOpt.SameLine = true;
	clearOpt.Style = EditorUI::EButtonStyle::Danger;
	clearOpt.Enabled = !m_ArrayManifest.Slices.empty();
	if (EditorUI::TextButton("##ArrayClearSlices", "TextureEditor.ArrayClearSlices", clearOpt))
	{
		m_ArrayManifest.Slices.clear();
		m_ArrayDiagnosticsDirty = true;
	}

	ImGui::Separator();

	if (EditorUI::BeginPropertyTable("TextureArraySettings", EditorUI::InspectorPropertyTableStyle()))
	{
		if (!m_ArrayManifestPath.empty())
		{
			EditorUI::PropertyRow("TextureEditor.ArrayManifestPath");
			const auto manifestText = Engine::Unicode::WideToUtf8(m_ArrayManifestPath.wstring());
			EditorUI::TextEllipsis(manifestText.c_str());
		}

		EditorUI::PropertyRow("TextureEditor.ArrayTargetWidth");
		int targetWidth = static_cast<int>(m_ArrayManifest.TargetWidth);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##ArrayTargetWidth", &targetWidth, 16, 64))
		{
			m_ArrayManifest.TargetWidth = static_cast<uint32_t>((std::max)(0, targetWidth));
			m_ArrayDiagnosticsDirty = true;
		}

		EditorUI::PropertyRow("TextureEditor.ArrayTargetHeight");
		int targetHeight = static_cast<int>(m_ArrayManifest.TargetHeight);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputInt("##ArrayTargetHeight", &targetHeight, 16, 64))
		{
			m_ArrayManifest.TargetHeight = static_cast<uint32_t>((std::max)(0, targetHeight));
			m_ArrayDiagnosticsDirty = true;
		}

		EditorUI::PropertyRow("TextureEditor.ArrayColorSpace");
		const char* colorSpaceItems[] = { "sRGB", "Linear" };
		int colorSpaceIndex = m_ArrayManifest.ColorSpace == ETextureArrayColorSpace::Linear ? 1 : 0;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::Combo("##ArrayColorSpace", &colorSpaceIndex, colorSpaceItems, IM_ARRAYSIZE(colorSpaceItems)))
		{
			m_ArrayManifest.ColorSpace = colorSpaceIndex == 1 ? ETextureArrayColorSpace::Linear : ETextureArrayColorSpace::SRGB;
			m_ArrayDiagnosticsDirty = true;
		}

		EditorUI::PropertyRow("TextureEditor.ArrayResizePolicy");
		const std::string policyLabels[] = {
			LOCAL("TextureEditor.ArrayPolicyValidate"),
			LOCAL("TextureEditor.ArrayPolicyResize")
		};
		const char* policyItems[] = { policyLabels[0].c_str(), policyLabels[1].c_str() };
		int policyIndex = m_ArrayManifest.ResizePolicy == ETextureArrayResizePolicy::ResizeToTarget ? 1 : 0;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::Combo("##ArrayResizePolicy", &policyIndex, policyItems, IM_ARRAYSIZE(policyItems)))
		{
			m_ArrayManifest.ResizePolicy = policyIndex == 1
				? ETextureArrayResizePolicy::ResizeToTarget : ETextureArrayResizePolicy::ValidateMatch;
			m_ArrayDiagnosticsDirty = true;
		}

		EditorUI::EndPropertyTable();
	}

	ImGui::Separator();
	ImGui::TextUnformatted(LOCAL_CSTR("TextureEditor.ArraySlicesHeader"));

	if (m_ArrayManifest.Slices.empty())
	{
		EditorUI::EmptyState("TextureEditor.ArrayEmptySlices");
	}
	else if (EditorUI::BeginSettingsTable("TextureArraySlices", 5,
		ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 2.5f);
		ImGui::TableSetupColumn(LOCAL_CSTR("TextureEditor.ArraySliceId"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
		ImGui::TableSetupColumn(LOCAL_CSTR("TextureEditor.ArraySliceName"), ImGuiTableColumnFlags_WidthStretch, 0.35f);
		ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Path"), ImGuiTableColumnFlags_WidthStretch, 0.65f);
		ImGui::TableSetupColumn(LOCAL_CSTR("TextureEditor.ArrayActions"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.5f);
		ImGui::TableHeadersRow();

		size_t moveFrom = m_ArrayManifest.Slices.size();
		size_t moveTo = m_ArrayManifest.Slices.size();
		size_t removeIndex = m_ArrayManifest.Slices.size();
		const size_t count = m_ArrayManifest.Slices.size();

		for (size_t i = 0; i < count; ++i)
		{
			auto& slice = m_ArrayManifest.Slices[i];
			const std::string rowId = std::to_string(slice.SliceId);
			ImGui::PushID(rowId.c_str());
			ImGui::TableNextRow();

			ImGui::TableSetColumnIndex(0);
			ImGui::Text("%zu", i);

			ImGui::TableSetColumnIndex(1);
			ImGui::Text("%llu", static_cast<unsigned long long>(slice.SliceId));

			ImGui::TableSetColumnIndex(2);
			char nameBuffer[256]{};
			const size_t copyLen = (std::min)(slice.Name.size(), sizeof(nameBuffer) - 1);
			std::memcpy(nameBuffer, slice.Name.data(), copyLen);
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::InputText("##SliceName", nameBuffer, sizeof(nameBuffer)))
				slice.Name = nameBuffer;

			ImGui::TableSetColumnIndex(3);
			const auto pathText = Engine::Unicode::WideToUtf8(slice.SourcePath.wstring());
			EditorUI::TextEllipsis(pathText.c_str());

			ImGui::TableSetColumnIndex(4);
			if (EditorUI::SmallIconButton("MoveUp", ICON_FA_ARROW_UP, "TextureEditor.ArrayMoveUp", i > 0))
			{
				moveFrom = i;
				moveTo = i - 1;
			}
			ImGui::SameLine();
			if (EditorUI::SmallIconButton("MoveDown", ICON_FA_ARROW_DOWN, "TextureEditor.ArrayMoveDown", i + 1 < count))
			{
				moveFrom = i;
				moveTo = i + 1;
			}
			ImGui::SameLine();
			if (EditorUI::SmallIconButton("RemoveSlice", ICON_FA_TRASH, "TextureEditor.ArrayRemoveSlice", true))
				removeIndex = i;

			ImGui::PopID();
		}
		EditorUI::EndSettingsTable();

		if (removeIndex < count)
		{
			TextureArrayBuilder::RemoveSliceAt(m_ArrayManifest, removeIndex);
			m_ArrayDiagnosticsDirty = true;
		}
		else if (moveFrom < count && moveTo < count)
		{
			TextureArrayBuilder::MoveSlice(m_ArrayManifest, moveFrom, moveTo);
			m_ArrayDiagnosticsDirty = true;
		}
	}

	ImGui::Separator();
	ImGui::TextUnformatted(LOCAL_CSTR("TextureEditor.ArrayDiagnosticsHeader"));
	if (m_ArrayDiagnostics.empty())
	{
		const std::string okText = std::string(ICON_FA_CIRCLE_CHECK " ") + LOCAL("TextureEditor.ArrayDiagnosticsOk");
		EditorUI::TextWrappedColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), okText.c_str());
	}
	else
	{
		for (const auto& diag : m_ArrayDiagnostics)
		{
			const bool isError = diag.Severity == ETextureArrayDiagnosticSeverity::Error;
			const bool isWarning = diag.Severity == ETextureArrayDiagnosticSeverity::Warning;
			const ImVec4 color = isError ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
				: isWarning ? ImVec4(0.95f, 0.75f, 0.25f, 1.0f) : ImVec4(0.65f, 0.80f, 0.95f, 1.0f);
			const char* icon = isError ? ICON_FA_CIRCLE_XMARK : isWarning ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_CHECK;
			const std::string line = std::string(icon) + " " + FormatTextureArrayDiagnostic(diag);
			EditorUI::TextWrappedColored(color, line.c_str());
		}
	}
}
}
