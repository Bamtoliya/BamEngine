#include "TextureEditor.h"
#include "AssetPathPicker.h"
#include "EditorUI.h"
#include "FileDialogs.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "Renderer.h"
#include "RHI.h"
#include "RHITexture.h"
#include <stb_image.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <utility>

namespace Editor
{
namespace
{
	bool IsChannelImageFile(const std::filesystem::path& path)
	{
		const auto extension = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.extension().wstring()));
		return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
			extension == ".bmp" || extension == ".tga";
	}

	bool DrawChannelImagePicker(std::filesystem::path& path, bool canEdit)
	{
		static const AssetPathPickerDesc picker{ Detail::GetResourceVisual<Engine::Texture>(""), IsChannelImageFile };
		const auto current = Engine::Unicode::WideToUtf8(path.wstring());
		std::string selected;
		AssetPathPickerOptions options;
		options.Id = "ChannelImagePicker";
		if (DrawInspectorAssetPathPicker(current, selected, picker, canEdit, options) && canEdit)
		{
			path = Engine::Utf8ToPath(selected);
			return true;
		}
		const bool browse = EditorUI::TextButton("##BrowseChannelImage", "TextureEditor.ChannelBrowseExternal");
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("TextureEditor.ChannelBrowseExternalHint"));
		if (browse && canEdit)
		{
			std::wstring selectedFile;
			const std::vector<FileDialogFilter> filters{ { Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ImageFiles")),
				L"*.png;*.jpg;*.jpeg;*.bmp;*.tga" } };
			if (FileDialogs::OpenFileDialog(selectedFile, filters, L"", EFileDialogContext::ResourceOpen))
			{
				path = selectedFile;
				return true;
			}
		}
		return false;
	}

	bool ReadChannelImage(const std::filesystem::path& path, Tools::TextureChannelImage& image, std::string& error)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		const auto length = file.tellg();
		if (!file || length <= 0 || length > (std::numeric_limits<int>::max)())
		{
			error = "Cannot read image or image file is too large";
			return false;
		}
		std::vector<stbi_uc> bytes(static_cast<size_t>(length));
		file.seekg(0);
		if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
		{
			error = "Cannot read image data";
			return false;
		}
		const int size = static_cast<int>(bytes.size());
		if (stbi_is_hdr_from_memory(bytes.data(), size) || stbi_is_16_bit_from_memory(bytes.data(), size))
		{
			error = "HDR and 16-bit images are not supported";
			return false;
		}
		int width = 0, height = 0, channels = 0;
		if (!stbi_info_from_memory(bytes.data(), size, &width, &height, &channels) || width <= 0 || height <= 0 ||
			static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4 > (std::numeric_limits<uint32_t>::max)())
		{
			error = "Unsupported image or invalid dimensions";
			return false;
		}
		std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
			stbi_load_from_memory(bytes.data(), size, &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
		if (!pixels)
		{
			error = stbi_failure_reason() ? stbi_failure_reason() : "Image decoding failed";
			return false;
		}
		if (width <= 0 || height <= 0 ||
			static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4 > (std::numeric_limits<uint32_t>::max)())
		{
			error = "Decoded image dimensions are invalid or too large";
			return false;
		}
		const auto pixelBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
		image = { static_cast<uint32_t>(width), static_cast<uint32_t>(height),
			std::vector<uint8_t>(pixels.get(), pixels.get() + pixelBytes) };
		return true;
	}

	std::wstring TrimTrailingSeparators(std::wstring text)
	{
		while (!text.empty() && (text.back() == L'_' || text.back() == L'-' || text.back() == L'.' || text.back() == L' '))
			text.pop_back();
		return text;
	}

	std::wstring BuildDefaultChannelExportName(int channelMode, const std::vector<std::filesystem::path>& combinePaths,
		const std::filesystem::path& splitSource, int splitChannel, const wchar_t* extension)
	{
		if (channelMode == 1 && !splitSource.empty())
		{
			constexpr const wchar_t* suffixes[] = { L"R", L"G", L"B", L"A" };
			const wchar_t* suffix = (splitChannel >= 0 && splitChannel < 4) ? suffixes[splitChannel] : L"Channel";
			const std::wstring stem = TrimTrailingSeparators(splitSource.stem().wstring());
			if (!stem.empty())
				return stem + L"_" + suffix + L"." + extension;
		}
		else if (channelMode == 0 && !combinePaths.empty())
		{
			std::wstring prefix = combinePaths.front().stem().wstring();
			for (size_t i = 1; i < combinePaths.size() && !prefix.empty(); ++i)
			{
				const std::wstring stem = combinePaths[i].stem().wstring();
				const size_t limit = (std::min)(prefix.size(), stem.size());
				size_t matched = 0;
				while (matched < limit && std::towlower(prefix[matched]) == std::towlower(stem[matched]))
					++matched;
				prefix.resize(matched);
			}
			prefix = TrimTrailingSeparators(std::move(prefix));
			if (!prefix.empty())
				return prefix + L"_Channels." + extension;
		}
		return std::wstring(L"Channels.") + extension;
	}
}

void TextureEditor::ResetTextureChannels()
{
	InvalidateChannelPreview();
	m_ChannelInputs = {};
	m_ChannelInputs[3].Constant = 255;
	m_ChannelSplitPath.clear();
	m_UseCurrentSplitSource = true;
	m_ChannelMode = 0;
	m_ChannelPreset = 0;
	m_SplitChannel = 0;
	m_ChannelOutputMode = 0;
	m_ChannelCompressionMode = ETextureCompressionMode::GpuBC7;
	m_ShowChannelExportConfirmation = false;
	m_ChannelExportPath.clear();
}

void TextureEditor::InvalidateChannelPreview()
{
	++m_ChannelGeneration;
	m_ChannelPreviewImage.reset();
	m_ChannelPreviewTexture.reset();
}

std::filesystem::path TextureEditor::GetChannelSplitSourcePath() const
{
	return m_UseCurrentSplitSource ? m_TargetResourcePath : m_ChannelSplitPath;
}

TextureEditor::ChannelPreviewResult TextureEditor::BuildChannelPreview(std::array<ChannelInput, 4> inputs,
	bool split, std::filesystem::path splitPath, int splitChannel, uint64_t generation)
{
	ChannelPreviewResult result;
	result.Generation = generation;
	if (split)
	{
		if (splitPath.empty())
		{
			result.Error = "No source image selected for channel extraction";
			return result;
		}
		Tools::TextureChannelImage input;
		if (!ReadChannelImage(splitPath, input, result.Error))
		{
			result.FailedPath = splitPath;
			return result;
		}
		if (Tools::ExtractTextureChannel(input, static_cast<Tools::ETextureChannel>(splitChannel), result.Image) !=
			Tools::ETextureChannelResult::Success)
			result.Error = "Failed to extract channel";
		return result;
	}

	std::vector<Tools::TextureChannelImage> images;
	std::vector<std::filesystem::path> paths;
	std::array<Tools::TextureChannelSource, 4> sources{};
	for (size_t index = 0; index < inputs.size(); ++index)
	{
		const auto& input = inputs[index];
		auto& source = sources[index];
		source.UseConstant = input.UseConstant;
		source.Constant = static_cast<uint8_t>(input.Constant);
		source.Channel = static_cast<Tools::ETextureChannel>(input.Channel);
		if (source.UseConstant) continue;
		if (input.Path.empty())
		{
			result.Error = "An image channel has no source";
			return result;
		}
		const auto existing = std::find(paths.begin(), paths.end(), input.Path);
		if (existing != paths.end())
		{
			source.ImageIndex = static_cast<size_t>(existing - paths.begin());
			continue;
		}
		Tools::TextureChannelImage image;
		if (!ReadChannelImage(input.Path, image, result.Error))
		{
			result.FailedPath = input.Path;
			return result;
		}
		paths.push_back(input.Path);
		source.ImageIndex = images.size();
		images.push_back(std::move(image));
	}
	if (images.empty())
	{
		result.Error = "At least one source image is required";
		return result;
	}
	const auto status = Tools::PackTextureChannels(images[0].Width, images[0].Height, images, sources, result.Image);
	if (status == Tools::ETextureChannelResult::ImageSizeMismatch)
		result.Error = "Source image dimensions do not match";
	else if (status != Tools::ETextureChannelResult::Success)
		result.Error = "Invalid channel source";
	return result;
}

void TextureEditor::StartChannelPreview()
{
	m_ChannelPreviewImage.reset();
	m_ChannelPreviewTexture.reset();
	const bool split = m_ChannelMode == 1;
	const auto splitPath = split ? Engine::PlatformPath::ResolveUri(GetChannelSplitSourcePath()) : std::filesystem::path{};
	auto inputs = m_ChannelInputs;
	for (auto& input : inputs)
		if (!input.Path.empty()) input.Path = Engine::PlatformPath::ResolveUri(input.Path);
	try
	{
		m_ChannelJob = std::async(std::launch::async, &TextureEditor::BuildChannelPreview,
			std::move(inputs), split, splitPath, m_SplitChannel, m_ChannelGeneration);
	}
	catch (const std::exception& exception)
	{
		BAM_LOG(Error, "Editor", "Asset", "Failed to start channel preview: {}", exception.what());
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelPreviewFailed"), ELogLevel::Error);
	}
}

void TextureEditor::UpdateChannelPreview()
{
	const bool working = m_ChannelJob.valid() &&
		m_ChannelJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
	if (m_ChannelJob.valid() && !working)
	{
		try
		{
			auto result = m_ChannelJob.get();
			if (result.Generation == m_ChannelGeneration)
			{
				if (!result.Error.empty())
				{
					BAM_LOG(Error, "Editor", "Asset", "Channel preview failed: {}, {}",
						result.Error, Engine::Unicode::WideToUtf8(result.FailedPath.wstring()));
					NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelPreviewFailed"), ELogLevel::Error);
				}
				else
				{
					auto* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
					RHITextureDesc desc{};
					desc.width = result.Image.Width;
					desc.height = result.Image.Height;
					desc.format = Engine::ETextureFormat::R8G8B8A8_UNORM;
					desc.dimension = Engine::ETextureDimension::Texture2D;
					desc.usage = Engine::ETextureUsage::Sampler;
					desc.data = result.Image.Pixels.data();
					desc.dataSize = static_cast<uint32_t>(result.Image.Pixels.size());
					auto* texture = rhi ? rhi->CreateTexture(desc) : nullptr;
					if (texture)
					{
						auto previewTexture = std::shared_ptr<Engine::RHITexture>(texture,
							[](Engine::RHITexture* value) { Engine::Safe_Release(value); });
						m_ChannelPreviewImage = std::make_shared<const Tools::TextureChannelImage>(std::move(result.Image));
						m_ChannelPreviewTexture = std::move(previewTexture);
					}
					else
					{
						BAM_LOG(Error, "Editor", "Asset", "Failed to create channel preview texture.");
						NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelPreviewFailed"), ELogLevel::Error);
					}
				}
			}
		}
		catch (const std::exception& exception)
		{
			BAM_LOG(Error, "Editor", "Asset", "Channel preview worker failed: {}", exception.what());
			NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("TextureEditor.ChannelPreviewFailed"), ELogLevel::Error);
		}
	}
}

void TextureEditor::DrawTextureChannels()
{
	const bool working = m_ChannelJob.valid();
	const bool canEdit = !working && !m_Conversion->InProgress;
	ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelSupport"));
	ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelLayoutHelp"));
	ImGui::BeginDisabled(!canEdit);
	bool changed = false;
	const std::string modeLabels[] = { LOCAL("TextureEditor.ChannelPack"), LOCAL("TextureEditor.ChannelSplit") };
	const char* modes[] = { modeLabels[0].c_str(), modeLabels[1].c_str() };
	const std::string presetLabels[] = { LOCAL("TextureEditor.ChannelCustom"), LOCAL("TextureEditor.ChannelPbr"),
		LOCAL("TextureEditor.ChannelOrmh") };
	const char* presets[] = { presetLabels[0].c_str(), presetLabels[1].c_str(), presetLabels[2].c_str() };
	const char* channels[] = { "R", "G", "B", "A" };
	if (EditorUI::BeginPropertyTable("ChannelSettings", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("TextureEditor.ChannelOperation");
		ImGui::SetNextItemWidth(-FLT_MIN);
		changed |= ImGui::Combo("##ChannelMode", &m_ChannelMode, modes, IM_ARRAYSIZE(modes));
		if (m_ChannelMode == 0)
		{
			EditorUI::PropertyRow("TextureEditor.ChannelPreset");
			ImGui::SetNextItemWidth(-FLT_MIN);
			changed |= ImGui::Combo("##ChannelPreset", &m_ChannelPreset, presets, IM_ARRAYSIZE(presets));
			const char* const labels[3][4] = {
				{ "TextureEditor.ChannelR", "TextureEditor.ChannelG", "TextureEditor.ChannelB", "TextureEditor.ChannelA" },
				{ "TextureEditor.ChannelRoughness", "TextureEditor.ChannelMetallic", "TextureEditor.ChannelCavity", "TextureEditor.ChannelAO" },
				{ "TextureEditor.ChannelAO", "TextureEditor.ChannelRoughness", "TextureEditor.ChannelMetallic", "TextureEditor.ChannelHeight" }
			};
			for (int index = 0; index < 4; ++index)
			{
				ImGui::PushID(index);
				const auto label = LOCAL_FMT("TextureEditor.ChannelLayoutLabel", channels[index], LOCAL(labels[m_ChannelPreset][index]));
				EditorUI::PropertyLabel(label.c_str());
				EditorUI::PropertyValue();
				auto& input = m_ChannelInputs[index];
				const std::string sourceLabels[] = { LOCAL("TextureEditor.ChannelConstant"), LOCAL("TextureEditor.ChannelImage") };
				const char* sourceModes[] = { sourceLabels[0].c_str(), sourceLabels[1].c_str() };
				int sourceMode = input.UseConstant ? 0 : 1;
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::Combo("##SourceMode", &sourceMode, sourceModes, IM_ARRAYSIZE(sourceModes)))
				{
					input.UseConstant = sourceMode == 0;
					changed = true;
				}
				if (input.UseConstant)
				{
					ImGui::SetNextItemWidth(-FLT_MIN);
					changed |= ImGui::SliderInt("##Constant", &input.Constant, 0, 255);
				}
				else
				{
					changed |= DrawChannelImagePicker(input.Path, canEdit);
					ImGui::SetNextItemWidth(-FLT_MIN);
					changed |= ImGui::Combo("##InputChannel", &input.Channel, channels, IM_ARRAYSIZE(channels));
				}
				ImGui::PopID();
			}
		}
		else
		{
			EditorUI::PropertyRow("TextureEditor.ChannelSource");
			auto source = GetChannelSplitSourcePath();
			if (m_UseCurrentSplitSource && !source.empty())
				ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.ChannelUsingCurrent"));
			if (DrawChannelImagePicker(source, canEdit))
			{
				m_ChannelSplitPath = std::move(source);
				m_UseCurrentSplitSource = false;
				changed = true;
			}
			ImGui::BeginDisabled(m_TargetResourcePath.empty() || m_UseCurrentSplitSource);
			if (EditorUI::TextButton("##UseCurrentImage", "TextureEditor.ChannelUseCurrent"))
			{
				m_ChannelSplitPath.clear();
				m_UseCurrentSplitSource = true;
				changed = true;
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", LOCAL_CSTR("TextureEditor.ChannelUseCurrentHint"));
			ImGui::EndDisabled();
			EditorUI::PropertyRow("TextureEditor.ChannelExtract");
			ImGui::SetNextItemWidth(-FLT_MIN);
			changed |= ImGui::Combo("##SplitChannel", &m_SplitChannel, channels, IM_ARRAYSIZE(channels));
		}
		EditorUI::EndPropertyTable();
	}
	if (changed)
		InvalidateChannelPreview();
	const bool missingSplitSource = m_ChannelMode == 1 && GetChannelSplitSourcePath().empty();
	if (missingSplitSource) ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelSelectSplitSource"));
	ImGui::BeginDisabled(missingSplitSource);
	if (EditorUI::TextButton("##BuildChannelPreview", "TextureEditor.ChannelBuildPreview"))
		StartChannelPreview();
	ImGui::EndDisabled();
	if (m_ChannelPreviewImage)
	{
		const std::string outputLabels[] = { LOCAL("TextureEditor.ChannelPngOutput"), LOCAL("TextureEditor.ChannelBmpOutput"),
			LOCAL("TextureEditor.ChannelTgaOutput"), LOCAL("TextureEditor.ChannelJpegOutput"), LOCAL("TextureEditor.ChannelCompressedOutput") };
		const char* outputs[] = { outputLabels[0].c_str(), outputLabels[1].c_str(), outputLabels[2].c_str(),
			outputLabels[3].c_str(), outputLabels[4].c_str() };
		if (EditorUI::BeginPropertyTable("ChannelOutput", EditorUI::InspectorPropertyTableStyle()))
		{
			EditorUI::PropertyRow("TextureEditor.ChannelOutput");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::Combo("##OutputMode", &m_ChannelOutputMode, outputs, IM_ARRAYSIZE(outputs));
			if (m_ChannelOutputMode == 4)
			{
				EditorUI::PropertyRow("TextureEditor.CompressionMode");
				DrawCompressionMode("##ChannelCompressionMode", m_ChannelCompressionMode);
			}
			EditorUI::EndPropertyTable();
		}
		if (m_ChannelOutputMode == 3)
			ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelJpegWarning"));
		if (m_ChannelOutputMode == 4)
			ImGui::TextWrapped("%s", LOCAL_CSTR("TextureEditor.ChannelCompressedHelp"));
		if (EditorUI::TextButton("##ExportChannels", "TextureEditor.ChannelExport"))
		{
			std::wstring selected;
			const wchar_t* extensions[] = { L"png", L"bmp", L"tga", L"jpg", L"png" };
			const wchar_t* patterns[] = { L"*.png", L"*.bmp", L"*.tga", L"*.jpg;*.jpeg", L"*.png" };
			std::vector<std::filesystem::path> combinePaths;
			for (const auto& input : m_ChannelInputs)
				if (!input.UseConstant && !input.Path.empty())
					combinePaths.push_back(input.Path);
			const auto defaultName = BuildDefaultChannelExportName(
				m_ChannelMode, combinePaths, GetChannelSplitSourcePath(), m_SplitChannel, extensions[m_ChannelOutputMode]);
			const std::vector<FileDialogFilter> filters{ { Engine::Unicode::Utf8ToWide(outputLabels[m_ChannelOutputMode]),
				patterns[m_ChannelOutputMode] } };
			if (FileDialogs::SaveFileDialog(selected, filters, defaultName, extensions[m_ChannelOutputMode], EFileDialogContext::General))
			{
				m_ChannelExportPath = selected;
				m_ShowChannelExportConfirmation = true;
			}
		}
	}
	ImGui::EndDisabled();
	if (working) ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.ChannelWorking"));
	if (m_Conversion->InProgress && m_Conversion->GeneratedSource)
		ImGui::TextDisabled("%s", LOCAL_CSTR("TextureEditor.ChannelSaving"));
	if (m_ChannelPreviewTexture && m_ChannelPreviewImage)
	{
		const auto id = ImGuiManager::Get().GetImGuiTextureID(m_ChannelPreviewTexture.get());
		if (id != ImTextureID{})
		{
			const float width = static_cast<float>(m_ChannelPreviewImage->Width);
			const float height = static_cast<float>(m_ChannelPreviewImage->Height);
			const float scale = (std::min)(m_PreviewSize / (std::max)(width, height),
				(std::max)(1.0f, ImGui::GetContentRegionAvail().x) / width);
			ImGui::Image(id, ImVec2(width * scale, height * scale));
		}
	}
	DrawChannelExportConfirmation();
}
}
