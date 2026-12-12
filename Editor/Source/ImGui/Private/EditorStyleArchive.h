#pragma once

struct ImGuiStyle;
namespace archive { class JsonArchive; }

namespace Editor::Detail
{
	bool WriteEditorStyle(archive::JsonArchive& writer, const ImGuiStyle& style, float scale);
	ImGuiStyle ReadEditorStyle(archive::JsonArchive& reader);
}
