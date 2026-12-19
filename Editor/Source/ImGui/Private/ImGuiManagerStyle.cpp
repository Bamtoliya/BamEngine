#include "ImGuiManager.h"
#include "ConfigManager.h"
#include "EditorDesignTokens.h"
#include "EditorSettingsService.h"
#include "EditorStyleArchive.h"
#include "IconsFontAwesome7.h"
#include "PlatformPath.h"
#include "Functions.h"
#include "imgui_freetype.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <cmath>

void ImGuiManager::SetUIScale(float scale)
{
	if (!std::isfinite(scale))
		return;
	m_UIScale = EditorDesignTokens::NormalizeUIScale(scale);
	ImGuiStyle& style = ImGui::GetStyle();
	style = m_BaseStyle;
	style.ScaleAllSizes(m_UIScale * m_DisplayScale);
	float fontSize = m_FontSize;
	if (EditorSettingsService::IsCreated())
		fontSize = EditorSettingsService::Get().GetPreferences().FontSize;
	UpdateFontScale(fontSize);
}

void ImGuiManager::ApplyDisplayScale(float displayScale)
{
	const float normalized = EditorDesignTokens::NormalizeDpiScale(displayScale);
	if (std::fabs(normalized - m_DisplayScale) < 0.01f)
		return;
	m_DisplayScale = normalized;
	SetUIScale(m_UIScale);

	const auto metrics = EditorDesignTokens::ComputeMetrics(m_FontSize, m_UIScale, m_DisplayScale);
	if (std::fabs(metrics.FontPixelSize - m_LoadedFontPixelSize) >= 0.5f)
		m_PendingFontRebuild = true;
}

void ImGuiManager::UpdateFontScale(float fontSize)
{
	if (fontSize >= EditorDesignTokens::FontSize::Min && fontSize <= EditorDesignTokens::FontSize::Max)
		m_FontSize = fontSize;
	const float bakedBase = (m_LoadedFontPixelSize > 0.0f)
		? (m_LoadedFontPixelSize / m_DisplayScale) : EditorDesignTokens::FontSize::Base;
	const float fontRatio = (m_FontSize >= EditorDesignTokens::FontSize::Min && m_FontSize <= EditorDesignTokens::FontSize::Max)
		? (m_FontSize / bakedBase) : 1.0f;
	ImGuiStyle& style = ImGui::GetStyle();
	style.FontScaleMain = m_UIScale * fontRatio;
	style.FontScaleDpi = 1.0f;
}

void ImGuiManager::RebuildFonts(float fontSize)
{
	if (fontSize >= EditorDesignTokens::FontSize::Min && fontSize <= EditorDesignTokens::FontSize::Max)
		m_FontSize = fontSize;

	ImGuiIO& io = ImGui::GetIO();
	io.Fonts->Clear();
	io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
	io.Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
	m_MonospaceFont = nullptr;

	const auto metrics = EditorDesignTokens::ComputeMetrics(m_FontSize, m_UIScale, m_DisplayScale);
	const float pixelFontSize = metrics.FontPixelSize;
	const float iconFontSize = metrics.IconFontPixelSize;
	const float monoSize = metrics.MonoFontPixelSize;
	m_LoadedFontPixelSize = pixelFontSize;

	std::filesystem::path fontPath = m_PrimaryFontPath;
	if (fontPath.empty() || !std::filesystem::exists(fontPath))
		fontPath = Engine::PlatformPath::GetSystemFontDirectory() / "malgun.ttf";

	if (std::filesystem::exists(fontPath))
	{
		static ImVector<ImWchar> ranges;
		if (ranges.empty())
		{
			ImFontGlyphRangesBuilder builder;
			builder.AddRanges(io.Fonts->GetGlyphRangesKorean());
			builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
			static const ImWchar ranges_jamo[] = { 0x3131, 0x3163, 0 };
			builder.AddRanges(ranges_jamo);
			builder.BuildRanges(&ranges);
		}

		ImFontConfig fontConfig;
		fontConfig.OversampleH = 1;
		fontConfig.OversampleV = 1;
		fontConfig.PixelSnapH = true;
		fontConfig.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
		const auto utf8FontPath = Engine::PathToUtf8(fontPath);
		io.Fonts->AddFontFromFileTTF(utf8FontPath.c_str(), pixelFontSize, &fontConfig, ranges.Data);
	}
	else
	{
		fmt::print(stderr, "Font file not found: {}\n", fontPath.string());
	}

	const std::filesystem::path iconPaths[] = {
		Engine::PlatformPath::ResolveUri(L"Engine://Fonts/fontawesome-free-7.1.0-desktop/otfs/Font Awesome 7 Free-Solid-900.otf"),
		Engine::PlatformPath::ResolveUri(L"Engine://Fonts/fontawesome-free-7.1.0-desktop/otfs/Font Awesome 7 Free-Regular-400.otf")
	};
	for (const auto& filePath : iconPaths)
	{
		if (std::filesystem::exists(filePath))
		{
			ImFontConfig iconsConfig;
			iconsConfig.MergeMode = true;
			iconsConfig.PixelSnapH = true;
			iconsConfig.GlyphMinAdvanceX = iconFontSize;
			iconsConfig.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
			static const ImWchar icons_ranges[] = { ICON_MIN_FA, ICON_MAX_FA, 0 };
			const auto utf8IconPath = Engine::PathToUtf8(filePath);
			io.Fonts->AddFontFromFileTTF(utf8IconPath.c_str(), iconFontSize, &iconsConfig, icons_ranges);
		}
		else
		{
			fmt::print(stderr, "Icons font file not found: {}\n", filePath.string());
		}
	}

	const std::filesystem::path sysFontDir = Engine::PlatformPath::GetSystemFontDirectory();
	std::filesystem::path monoPath = sysFontDir / "CascadiaMono.ttf";
	if (!std::filesystem::exists(monoPath))
		monoPath = sysFontDir / "consola.ttf";

	if (std::filesystem::exists(monoPath))
	{
		static ImVector<ImWchar> monoRanges;
		if (monoRanges.empty())
		{
			ImFontGlyphRangesBuilder builder;
			builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
			static const ImWchar tuiRanges[] = {
				0x2000, 0x206F, 0x2190, 0x21FF, 0x2500, 0x257F, 0x2580, 0x259F,
				0x25A0, 0x25FF, 0x2600, 0x26FF, 0x2700, 0x27BF, 0x2800, 0x28FF, 0
			};
			builder.AddRanges(tuiRanges);
			builder.BuildRanges(&monoRanges);
		}

		ImFontConfig monoCfg;
		monoCfg.OversampleH = 1;
		monoCfg.OversampleV = 1;
		monoCfg.PixelSnapH = true;
		monoCfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
		const auto utf8MonoPath = Engine::PathToUtf8(monoPath);
		m_MonospaceFont = io.Fonts->AddFontFromFileTTF(utf8MonoPath.c_str(), monoSize, &monoCfg, monoRanges.Data);

		const std::filesystem::path koreanFallback = sysFontDir / "malgun.ttf";
		if (m_MonospaceFont && std::filesystem::exists(koreanFallback))
		{
			static ImVector<ImWchar> monoKoreanRanges;
			if (monoKoreanRanges.empty())
			{
				ImFontGlyphRangesBuilder kBuilder;
				kBuilder.AddRanges(io.Fonts->GetGlyphRangesKorean());
				static const ImWchar kJamo[] = { 0x3131, 0x3163, 0 };
				kBuilder.AddRanges(kJamo);
				kBuilder.BuildRanges(&monoKoreanRanges);
			}
			ImFontConfig mergeCfg;
			mergeCfg.MergeMode = true;
			mergeCfg.OversampleH = 1;
			mergeCfg.OversampleV = 1;
			mergeCfg.PixelSnapH = true;
			mergeCfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
			const auto utf8KorPath = Engine::PathToUtf8(koreanFallback);
			io.Fonts->AddFontFromFileTTF(utf8KorPath.c_str(), monoSize, &mergeCfg, monoKoreanRanges.Data);
		}
	}

	UpdateFontScale(m_FontSize);
}

static void ApplyThemeLayout(ImGuiStyle& style)
{
	EditorDesignTokens::ApplyLayout(style, 1.0f);
}

void ImGuiManager::SetCustomStyle()
{
	ImGuiStyle newStyle;
	ImGui::StyleColorsDark(&newStyle);
	ApplyThemeLayout(newStyle);
	newStyle.GrabRounding = EditorDesignTokens::Rounding::Grab;
	newStyle.TabRounding = EditorDesignTokens::Rounding::Tab;
	newStyle.ScrollbarSize = EditorDesignTokens::Spacing::ScrollbarSize;
	EditorDesignTokens::ApplyDarkColors(newStyle);
	m_BaseStyle = newStyle;
	SetUIScale(m_UIScale);
}
std::filesystem::path ImGuiManager::GetCustomStylePath() const
{
	if (EditorSettingsService::IsCreated())
	{
		const auto& prefPath = EditorSettingsService::Get().GetPreferencesPath();
		if (!prefPath.empty())
			return prefPath.parent_path() / "EditorStyle.json";
	}
	return std::filesystem::path();
}

void ImGuiManager::ApplyDefaultDarkStyle()
{
	SetCustomStyle();
}

void ImGuiManager::ApplyTheme(const std::string& theme)
{
	if (theme == "Light" || theme == "Classic")
	{
		ImGuiStyle newStyle;
		if (theme == "Light")
			ImGui::StyleColorsLight(&newStyle);
		else
			ImGui::StyleColorsClassic(&newStyle);
		ApplyThemeLayout(newStyle);
		m_BaseStyle = newStyle;
		SetUIScale(m_UIScale);
	}
	else if (theme == "Custom")
	{
		const auto customPath = GetCustomStylePath();
		if (customPath.empty() || !LoadCustomStyle(customPath))
			ApplyDefaultDarkStyle();
	}
	else
	{
		ApplyDefaultDarkStyle();
	}
}

bool ImGuiManager::SaveCustomStyle(const std::filesystem::path& path)
{
	return SaveCustomStyle(path, ImGui::GetStyle(), m_UIScale);
}

bool ImGuiManager::SaveCustomStyle(const std::filesystem::path& path, const ImGuiStyle& style, float styleScale)
{
	if (path.empty())
		return false;

	archive::JsonArchive writer;
	if (!Editor::Detail::WriteEditorStyle(writer, style, styleScale))
		return false;

	const auto saveResult = Engine::ConfigManager::SaveDocument(writer, path);
	if (!saveResult)
	{
		BAM_LOG(Error, "Editor", "Style", "Failed to save custom style to {}", path.string());
		return false;
	}

	BAM_LOG(Info, "Editor", "Style", "Saved custom style to {}", path.string());
	return true;
}

bool ImGuiManager::LoadCustomStyle(const std::filesystem::path& path)
{
	if (path.empty() || !std::filesystem::exists(path))
		return false;
	archive::JsonArchive reader;
	const auto loadResult = reader.LoadFromFile(path);
	if (!loadResult)
	{
		BAM_LOG(Warn, "Editor", "Style", "Failed to load custom style from {}", path.string());
		return false;
	}
	m_BaseStyle = Editor::Detail::ReadEditorStyle(reader);
	SetUIScale(m_UIScale);
	BAM_LOG(Info, "Editor", "Style", "Loaded custom style from {}", path.string());
	return true;
}
