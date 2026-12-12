#include "ImGuiManager.h"
#include "ConfigManager.h"
#include "EditorSettingsService.h"
#include "EditorStyleArchive.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <cmath>

void ImGuiManager::SetUIScale(float scale)
{
	if (!std::isfinite(scale))
		return;
	m_UIScale = std::clamp(scale, 0.5f, 3.0f);
	ImGuiStyle& style = ImGui::GetStyle();
	style = m_BaseStyle;
	style.ScaleAllSizes(m_UIScale);
	float fontSize = 18.0f;
	if (EditorSettingsService::IsCreated())
		fontSize = EditorSettingsService::Get().GetPreferences().FontSize;
	UpdateFontScale(fontSize);
}

void ImGuiManager::UpdateFontScale(float fontSize)
{
	const float baseSize = 18.0f;
	const float fontRatio = (fontSize >= 10.0f && fontSize <= 48.0f) ? (fontSize / baseSize) : 1.0f;
	ImGui::GetIO().FontGlobalScale = m_UIScale * fontRatio; // 실시간 폰트 크기 즉각 반영
}

static void ApplyThemeLayout(ImGuiStyle& style)
{
	style.WindowRounding = 5.0f;
	style.FrameRounding = 4.0f;
	style.PopupRounding = 4.0f;
	style.WindowPadding = ImVec2(8.0f, 8.0f);
	style.FramePadding = ImVec2(5.0f, 3.0f);
	style.ItemSpacing = ImVec2(8.0f, 4.0f);
}

void ImGuiManager::SetCustomStyle()
{
	ImGuiStyle newStyle;                  // 1. 항상 1.0f 기준의 깨끗한 새 스타일 인스턴스로 시작
	ImGui::StyleColorsDark(&newStyle);    // 2. ImGui 기본 다크 색상으로 전체 초기화
	ApplyThemeLayout(newStyle);
	newStyle.GrabRounding = 4.0f;
	newStyle.TabRounding = 4.0f;
	newStyle.ScrollbarSize = 12.0f;
	// BamEngine 고유 Modern Dark 색상 팔레트 적용
	ImVec4* colors = newStyle.Colors;
	colors[ImGuiCol_Text] = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
	colors[ImGuiCol_TextDisabled] = ImVec4(0.36f, 0.42f, 0.47f, 1.00f);
	colors[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.12f, 0.13f, 1.00f);
	colors[ImGuiCol_ChildBg] = ImVec4(0.15f, 0.18f, 0.22f, 1.00f);
	colors[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.08f, 0.08f, 0.94f);
	colors[ImGuiCol_Border] = ImVec4(0.08f, 0.10f, 0.12f, 1.00f);
	colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
	colors[ImGuiCol_Header] = ImVec4(0.22f, 0.29f, 0.41f, 1.00f);
	colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
	colors[ImGuiCol_HeaderActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
	colors[ImGuiCol_TitleBg] = ImVec4(0.09f, 0.10f, 0.11f, 1.00f);
	colors[ImGuiCol_TitleBgActive] = ImVec4(0.13f, 0.14f, 0.16f, 1.00f);
	colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.00f, 0.00f, 0.00f, 0.51f);
	colors[ImGuiCol_MenuBarBg] = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
	colors[ImGuiCol_Button] = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
	colors[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
	colors[ImGuiCol_ButtonActive] = ImVec4(0.06f, 0.53f, 0.98f, 1.00f);
	colors[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.21f, 0.22f, 0.54f);
	colors[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
	colors[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
	colors[ImGuiCol_Tab] = ImVec4(0.15f, 0.18f, 0.22f, 0.86f);
	colors[ImGuiCol_TabHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
	colors[ImGuiCol_TabActive] = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
	colors[ImGuiCol_TabUnfocused] = ImVec4(0.15f, 0.18f, 0.22f, 0.97f);
	colors[ImGuiCol_TabUnfocusedActive] = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
	colors[ImGuiCol_CheckMark] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
	colors[ImGuiCol_SliderGrab] = ImVec4(0.24f, 0.52f, 0.88f, 1.00f);
	colors[ImGuiCol_SliderGrabActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
	colors[ImGuiCol_Separator] = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
	colors[ImGuiCol_SeparatorHovered] = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
	colors[ImGuiCol_SeparatorActive] = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
	colors[ImGuiCol_ResizeGrip] = ImVec4(0.26f, 0.59f, 0.98f, 0.20f);
	colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
	colors[ImGuiCol_ResizeGripActive] = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);
	m_BaseStyle = newStyle;   // 1.0f 기준 순수 스타일을 원본으로 저장
	SetUIScale(m_UIScale);    // 현재 UIScale에 맞춰 1회만 정확하게 스케일링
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
