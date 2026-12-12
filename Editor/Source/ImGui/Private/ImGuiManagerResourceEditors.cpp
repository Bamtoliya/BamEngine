#include "ImGuiManager.h"
#include "AsyncResourceOpenService.h"
#include "PlatformPath.h"
#include "Resource.h"
#include "ResourceManager.h"
#include "ResourceEditorInterface.h"
#include "ResourceEditorTarget.h"
#include "SelectionManager.h"
#include "Unicode.h"
#include "imgui_internal.h"
#include <algorithm>
#include <chrono>
#include <utility>

ResourceEditorInterface* ImGuiManager::FindResourceEditor(const std::filesystem::path& path) const
{
	for (auto* panel : m_ImGuiPanels)
	{
		auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
		if (editor && editor->IsSupported(path))
			return editor;
	}
	return nullptr;
}

static std::filesystem::path LookupResourcePath(const std::filesystem::path& key)
{
	if (!Engine::ResourceManager::IsCreated())
		return {};

	auto& manager = Engine::ResourceManager::Get();
	const auto handle = manager.FindHandleByKey(key.wstring());
	const auto* resource = handle.IsValid() ? manager.GetResource(handle) : nullptr;
	return resource ? std::filesystem::path(resource->GetPath()) : std::filesystem::path{};
}

std::filesystem::path ImGuiManager::ResolveResourceEditorTarget(const std::filesystem::path& path) const
{
	return Editor::Detail::ResolveEditorTarget(path, LookupResourcePath);
}

std::filesystem::path ImGuiManager::FindOpenableResource(const std::filesystem::path& path) const
{
	const auto target = ResolveResourceEditorTarget(path);
	if (target.empty() || !FindResourceEditor(target))
		return {};
	return target;
}

bool ImGuiManager::CanOpenResourceEditor(const std::filesystem::path& path) const
{
	return !FindOpenableResource(path).empty();
}

bool ImGuiManager::RequestOpenResourceEditor(const std::filesystem::path& path)
{
	const auto effectivePath = FindOpenableResource(path);
	if (effectivePath.empty())
		return false;

	SelectionManager::Get().SetSelectedAsset(effectivePath);
	m_PendingResourceEditorPath = effectivePath;
	return true;
}

void ImGuiManager::OpenPendingResourceEditor()
{
	if (m_PendingResourceEditorPath.empty())
		return;

	const auto path = std::exchange(m_PendingResourceEditorPath, {});
	auto* editor = FindResourceEditor(path);
	if (!editor)
		return;

	const auto& target = editor->GetTargetResource();
	std::error_code error;
	const auto current = Engine::PlatformPath::ResolveProjectRelative(target);
	const bool sameTarget = editor->FocusRetainedResource(path) ||
		(!target.empty() && (current == path || std::filesystem::equivalent(current, path, error)));

	if (sameTarget)
	{
		if (editor->IsAsyncLoading())
		{
			AsyncResourceOpenService::Get().CancelRequestsForEditor(editor);
			editor->CancelAsyncOpen();
		}
	}
	else
	{
		const auto openTarget = [editor, path] {
			const auto started = std::chrono::steady_clock::now();
			if (!AsyncResourceOpenService::Get().RequestOpen(editor, path))
			{
				editor->SetTargetResource(path);
				const auto elapsed = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - started).count();
				EDITOR_LOG_INFO("[ResourceOpenTiming] Editor {}: path={}, attempt={:.2f}ms",
					Engine::Unicode::WideToUtf8(editor->GetName()), Engine::Unicode::WideToUtf8(path.wstring()), elapsed);
			}
		};
		if (editor->HasUnsavedResourceChanges())
		{
			editor->Open();
			FocusResourceEditor(editor);

			editor->RunWithDiscardConfirmation(openTarget);
			return;
		}

		openTarget();
	}
	FocusResourceEditor(editor);
}

void ImGuiManager::FocusResourceEditor(ResourceEditorInterface* editor)
{
	editor->Focus();
	if (auto* window = ImGui::FindWindowByID(editor->m_PanelWindowId))
	{
		ImGui::FocusWindow(window, ImGuiFocusRequestFlags_UnlessBelowModal);
		ImGui::BringWindowToDisplayFront(window);
		ImGuiViewport* viewport = window->Viewport;
		const auto setWindowFocus = ImGui::GetPlatformIO().Platform_SetWindowFocus;
		if (viewport && viewport->PlatformWindowCreated && viewport->PlatformUserData && setWindowFocus)
			setWindowFocus(viewport);
	}
}

bool ImGuiManager::HasUnsavedResourceChanges() const
{
	return !CollectUnsavedResourceEditors().empty();
}

void ImGuiManager::CancelResourceOpens()
{
	m_PendingResourceEditorPath.clear();
	for (auto* panel : m_ImGuiPanels)
	{
		if (auto* editor = dynamic_cast<ResourceEditorInterface*>(panel))
		{
			AsyncResourceOpenService::Get().CancelRequestsForEditor(editor);
			editor->CancelAsyncOpen();
		}
	}
}

bool ImGuiManager::CloseProjectResourceDocuments()
{
	for (auto* panel : m_ImGuiPanels)
	{
		auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
		if (!editor)
			continue;

		// SetOpen(false)는 다음 Draw까지 닫기를 미루므로 전환 중에는 문서를 바로 해제한다.
		if (!editor->IsOpen() && !editor->HasPendingResourceAction() && !editor->HasUnsavedResourceChanges() &&
			!std::ranges::any_of(editor->GetRetainedResourcePaths(), [](const auto& path) { return !path.empty(); }))
			continue;
		if (!editor->CloseResourceDocument())
			return false;
	}
	return !HasUnsavedResourceChanges();
}

vector<ResourceEditorInterface*> ImGuiManager::CollectUnsavedResourceEditors() const
{
	// 닫힌 편집기도 편집 상태를 유지하므로 열림 여부와 관계없이 모은다.
	vector<ResourceEditorInterface*> editors;
	for (auto* panel : m_ImGuiPanels)
	{
		auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
		if (editor && editor->HasUnsavedResourceChanges())
			editors.push_back(editor);
	}
	return editors;
}
