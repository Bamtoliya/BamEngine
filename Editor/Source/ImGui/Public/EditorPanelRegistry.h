#pragma once

#include "ImGuiInterface.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Editor)

using EditorPanelHandle = uint64;
inline constexpr EditorPanelHandle InvalidEditorPanelHandle = 0;

struct EditorPanelRegistration
{
	std::wstring Id;
	EPanelMenuCategory Category = EPanelMenuCategory::Other;
	int32 Priority = 0;
	bool DefaultOpen = false;
	std::function<IImGui*()> Factory;
	std::string OwnerPluginId;
};

// ImGuiManagerPanels가 개별 도메인 패널 헤더를 직접 포함하지 않도록
// 모듈·플러그인이 자신의 IImGui 패널 팩토리와 메뉴 카테고리를 등록하는 레지스트리.
class EditorPanelRegistry
{
public:
	static EditorPanelHandle Register(EditorPanelRegistration registration);
	static bool Unregister(EditorPanelHandle handle);
	static std::vector<EditorPanelRegistration> GetSnapshot();
	[[nodiscard]] static std::vector<std::wstring> GetPanelIdsByOwner(std::string_view ownerPluginId);
	[[nodiscard]] static std::string FindPanelOwner(std::wstring_view panelId);
	static std::size_t GetRegisteredCount();
	static bool IsRegistered(std::wstring_view id);
};

class ScopedEditorPanelRegistrar final
{
public:
	explicit ScopedEditorPanelRegistrar(EditorPanelRegistration registration);
	~ScopedEditorPanelRegistrar();

	ScopedEditorPanelRegistrar(const ScopedEditorPanelRegistrar&) = delete;
	ScopedEditorPanelRegistrar& operator=(const ScopedEditorPanelRegistrar&) = delete;

	[[nodiscard]] EditorPanelHandle GetHandle() const noexcept { return m_Handle; }

private:
	EditorPanelHandle m_Handle = InvalidEditorPanelHandle;
};

END
