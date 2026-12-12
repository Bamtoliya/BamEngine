#include "EditorStyleArchive.h"
#include <archive/JsonArchive.h>
#include <fmt/core.h>
#include <imgui.h>
#include <cmath>
#include <cstdio>

namespace
{
	template<class Style, class Visit>
	void VisitStyleSizes(Style& style, Visit visit)
	{
		visit("WindowRounding", style.WindowRounding);
		visit("ChildRounding", style.ChildRounding);
		visit("FrameRounding", style.FrameRounding);
		visit("PopupRounding", style.PopupRounding);
		visit("ScrollbarRounding", style.ScrollbarRounding);
		visit("GrabRounding", style.GrabRounding);
		visit("TabRounding", style.TabRounding);
		visit("WindowPaddingX", style.WindowPadding.x);
		visit("WindowPaddingY", style.WindowPadding.y);
		visit("FramePaddingX", style.FramePadding.x);
		visit("FramePaddingY", style.FramePadding.y);
		visit("ItemSpacingX", style.ItemSpacing.x);
		visit("ItemSpacingY", style.ItemSpacing.y);
		visit("WindowBorderSize", style.WindowBorderSize, false);
		visit("FrameBorderSize", style.FrameBorderSize, false);
		visit("PopupBorderSize", style.PopupBorderSize, false);
		visit("ScrollbarSize", style.ScrollbarSize);
		visit("GrabMinSize", style.GrabMinSize);
	}
}

bool Editor::Detail::WriteEditorStyle(archive::JsonArchive& writer, const ImGuiStyle& style, float scale)
{
	if (!std::isfinite(scale) || scale <= 0.0f)
		return false;

	const float invScale = 1.0f / scale;
	bool ok = true;
	VisitStyleSizes(style, [&](const char* key, float value, bool scaled = true)
	{
		ok = ok && writer.Write(key, scaled ? value * invScale : value);
	});

	if (!ok || !writer.BeginWriteObject("Colors"))
		return false;
	for (int i = 0; i < ImGuiCol_COUNT; ++i)
	{
		const char* name = ImGui::GetStyleColorName(static_cast<ImGuiCol>(i));
		const ImVec4& c = style.Colors[i];
		const std::string rgba = fmt::format("{:.4f},{:.4f},{:.4f},{:.4f}", c.x, c.y, c.z, c.w);
		if (!writer.Write(name, rgba))
			return false;
	}
	return static_cast<bool>(writer.EndObject());
}

ImGuiStyle Editor::Detail::ReadEditorStyle(archive::JsonArchive& reader)
{
	ImGuiStyle style;
	VisitStyleSizes(style, [&](const char* key, float& value, bool = true)
	{
		float saved = 0.0f;
		if (reader.Read(key, saved))
			value = saved;
	});

	if (reader.BeginReadObject("Colors"))
	{
		for (int i = 0; i < ImGuiCol_COUNT; ++i)
		{
			const char* name = ImGui::GetStyleColorName(static_cast<ImGuiCol>(i));
			std::string rgbaStr;
			if (reader.Read(name, rgbaStr))
			{
				float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
				if (sscanf_s(rgbaStr.c_str(), "%f,%f,%f,%f", &r, &g, &b, &a) == 4)
					style.Colors[i] = ImVec4(r, g, b, a);
			}
		}
		(void)reader.EndObject();
	}
	return style;
}
