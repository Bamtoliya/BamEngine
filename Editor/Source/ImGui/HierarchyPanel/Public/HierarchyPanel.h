#pragma once

#include "Base.h"
#include "Entity.h"
#include "ImGuiInterface.h"
#include "Editor_Includes.h"
#include "EntityHierarchyView.h"

BEGIN(Editor)

class HierarchyPanel : public IImGui
{

#pragma region Constructor&Destructor
public:
	HierarchyPanel() { m_Name = L"Hierarchy Panel"; m_DisplayNameKey = "Hierarchy.Title"; }
	virtual ~HierarchyPanel() = default;
	virtual void Free() override { m_EntityTree.ResetDrag(); __super::Free(); }
#pragma endregion

#pragma region Draw
public:
	virtual void Draw() override;
private:
	void DrawSceneTitle(class Scene* scene);
private:
	template<typename T>
	bool DrawRenameBox(T* target, ImGuiTreeNodeFlags flags, bool isSelected,
		function<void()> onDragDrop = nullptr,
		function<void()> onContextMenu = nullptr);
private:
	void DrawSceneContextMenu(class Scene* scene);
	void DrawEntityCreationMenu(class Scene* scene);
private:
	void DrawEntityHierarchy(class Scene* scene);
	void DrawEntityName(const wstring& name, bool isSelected);
	void DrawEntityRenameBox(Engine::Entity entity, bool isSelected);
private:
	void DrawEntityContextMenu(Engine::Entity entity);
#pragma endregion

#pragma region Getter
public:
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::SceneEditing; }
	virtual EShortcutContext GetShortcutContext() const override { return EShortcutContext::Hierarchy; }
	static bool DeleteSelectedEntities(class Engine::Scene* scene);
	// 계층 패널과 씬 뷰 컨텍스트 메뉴가 함께 쓰는 엔티티 생성 메뉴. 생성은 실행 취소 이력에 기록한다.
	static void DrawCreationMenu(class Engine::Scene* scene, const std::function<void(Engine::Entity)>& onCreated, const std::function<void()>& onFailed,
		const std::optional<Engine::vec3>& spawnPosition = std::nullopt);
	void TriggerSelectedEntityRename();
#pragma endregion	
	


#pragma region Variables
private:
	EntityHierarchyView m_EntityTree;
	Engine::Scene* m_LastHierarchyScene = nullptr;
	entt::entity m_LastHierarchyPrimary = entt::null;
	entt::entity m_RevealEntity = entt::null;
	std::string m_HierarchyMessage;
	void* m_RenamingId = { nullptr };
	char m_RenameBuffer[256] = "";
	char m_SearchFilter[128] = "";
#pragma endregion
};
END