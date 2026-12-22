#pragma once

#include "ImGuiInterface.h"
#include "ResourceReference.h"

BEGIN(Editor)
class AssetPathRelocation;
class PreviewViewportWidget;
class ResourceEditorInterface : public IImGui
{
public:
	virtual ~ResourceEditorInterface();
	virtual bool IsSupported(const std::filesystem::path& assetPath) const = 0;
	virtual bool HasUnsavedResourceChanges() const { return false; }
	bool HasPendingResourceAction() const { return m_PendingDiscardAction || m_ConfirmedResourceAction; }
    virtual void SaveResource() {}
    bool ExecuteSaveResource();
    bool ForceDiscardAndClose();
    virtual PreviewViewportWidget* GetPreviewViewportWidget() { return nullptr; }
    virtual bool CanUndoDocument() const { return false; }
    virtual bool CanRedoDocument() const { return false; }
    virtual void UndoDocument() {}
    virtual void RedoDocument() {}
    static bool IsHistoryGestureActive();
    virtual bool BeginAsyncOpen(const std::filesystem::path& assetPath) { return false; }
    virtual bool StepAsyncOpen(float maxTimeSeconds = 0.002f) { return true; }
    virtual bool IsAsyncLoading() const { return false; }
    virtual void DrawAsyncLoadingOverlay();
    virtual void CancelAsyncOpen() {}
    virtual void SetTargetResource(const std::filesystem::path& assetPath)
    {
        m_TargetResourcePath = assetPath;
    }

    const std::filesystem::path& GetTargetResource() const
    {
        return m_TargetResourcePath;
    }
    virtual std::vector<std::filesystem::path> GetRetainedResourcePaths() const { return { m_TargetResourcePath }; }
    virtual bool PrepareAssetPathRelocation(AssetPathRelocation& relocation);
    EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Assets; }
public:
	void Draw() final;
	void SetOpen(bool open) final;
	void RunWithDiscardConfirmation(std::function<void()> action, bool offerSave = true);
protected:
    bool PrepareTargetPathRelocation(AssetPathRelocation& relocation);
    virtual ImVec2 GetInitialResourceWindowSize() const { return {}; }
    virtual ImGuiWindowFlags GetResourceWindowFlags() const { return ImGuiWindowFlags_None; }
    virtual string GetResourceWindowId() const { return Engine::Unicode::WideToUtf8(GetName()); }
    virtual string BuildResourceWindowTitle() const;
    virtual void DrawCustomToolbar();
    virtual void DrawCustomQuickAccess() {}
    virtual void DrawCustomContent() = 0;
    virtual void OnResourceWindowVisibility(bool) {}
    virtual void ReleaseResourceDocument() {}
    virtual bool RestoreSavedResource() { return true; }
    virtual const char* GetSaveActionId() const { return nullptr; }
    virtual bool SavePendingResourceChanges();
    virtual bool FocusRetainedResource(const std::filesystem::path&) { return false; }
    void RequestResourceClose();
    void DrawCloseMenuItem();
    void DrawSaveMenuItem();
    void DrawSaveButton(EditorUI::ToolbarLayout& toolbar);
    static void DrawHistoryMenuItems(std::string_view actionPrefix);
    static void DrawHistoryButtons(EditorUI::ToolbarLayout& toolbar, std::string_view actionPrefix);
    bool RestoreSavedChanges();

    // A panel can scope its own draw context around this call.
    virtual void DrawResourceFrame();
    void DrawStandardAsyncLoadingOverlay(const std::filesystem::path& targetPath, float progress, bool waitingBackground, bool failed);
    // 같은 툴바 레이아웃에 그려야 뒤따르는 버튼이 같은 줄로 이어진다.
    void DrawCopyResourcePath(EditorUI::ToolbarLayout& toolbar);
    void NotifyMissingResources(const std::filesystem::path& assetPath, const std::vector<Engine::MissingResourceEntry>& entries) const;
    void DrawMissingResourcesBanner(std::vector<Engine::MissingResourceEntry>& entries, std::function<void()> onAutoFix = {});
    static std::filesystem::path FindNearbyReplacementAsset(const std::filesystem::path& ownerAssetPath, const Engine::MissingResourceEntry& entry);
private:
    friend class ImGuiManager;
    void DrawDiscardConfirmation();
    bool CloseResourceDocument();
protected:
    std::filesystem::path m_TargetResourcePath;
private:
    std::function<void()> m_PendingDiscardAction;
    std::function<void()> m_ConfirmedResourceAction;
    bool m_OfferSave = false;
};
END
