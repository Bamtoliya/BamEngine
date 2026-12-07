#include "ContentBrowserPanel.h"
#include "AssetManager.h"
#include "AssetIdentityMetadata.h"
#include "AssetOutputRedirect.h"
#include "EditorAssetFactory.h"
#include "EditorUI.h"
#include "Editor_Macros.h"
#include "LocalizationManager.h"
#include "MaterialInstance.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ResourceManager.h"
#include "Texture.h"
#include "TextureImporter.h"

#include <algorithm>
#include <cwctype>
#include <memory>

BEGIN(Editor)

namespace
{
	constexpr const wchar_t* ParallaxMaterialUri = L"Engine://Material/ParallaxMaterial.bammat.json";

	bool IsBamtex(const filesystem::path& path)
	{
		std::wstring extension = path.extension().wstring();
		std::ranges::transform(extension, extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
		return extension == L".bamtex";
	}

	std::string GroupDisplayName(const TextureMapGroup& group)
	{
		return group.Prefix.empty() ? Engine::Unicode::WideToUtf8(group.Directory.filename().wstring()) : group.Prefix;
	}

	std::string FileName(const filesystem::path& path)
	{
		return Engine::Unicode::WideToUtf8(path.filename().wstring());
	}

	// 묶음 하나의 임포트 대기와 인스턴스 생성에 필요한 값. 임포트 완료 콜백(에디터 스레드)이 공유한다.
	struct TextureMaterialJob
	{
		std::string Name;
		filesystem::path OutputDirectory;
		std::wstring BaseMaterial;
		std::vector<std::pair<uint32, filesystem::path>> Textures; // 슬롯, .bamtex
		int Remaining = 0;
		bool ImportFailed = false;
	};

	struct TextureConvertJob
	{
		int Remaining = 0;
		int Succeeded = 0;
		int Failed = 0;
	};

	void FinishTextureMaterial(const TextureMaterialJob& job)
	{
		auto& rm = Engine::ResourceManager::Get();
		bool missing = job.ImportFailed;
		const auto created = AssetFactory::CreateMaterialInstanceFile(job.OutputDirectory, job.BaseMaterial,
			Engine::Unicode::Utf8ToWide(job.Name), [&](Engine::MaterialInstance& instance)
			{
				for (const auto& [slot, bamtex] : job.Textures)
				{
					std::error_code ec;
					if (!filesystem::exists(bamtex, ec))
					{
						EDITOR_LOG_WARN("Texture material: imported texture is missing ({})", Engine::Unicode::WideToUtf8(bamtex.wstring()));
						missing = true;
						continue;
					}
					const std::wstring relative = Engine::PlatformPath::ToProjectRelative(bamtex).wstring();
					const auto handle = rm.LoadFile(relative.empty() ? bamtex.wstring() : relative);
					if (!handle.IsValid() || !dynamic_cast<Engine::Texture*>(rm.GetResource(handle)))
					{
						EDITOR_LOG_WARN("Texture material: texture load failed ({})", Engine::Unicode::WideToUtf8(bamtex.wstring()));
						missing = true;
						continue;
					}
					instance.SetTextureBinding(GetMaterialBindingName(slot), slot, Engine::ResourceHandle<Engine::Texture>(handle));
				}
			});

		if (!created)
		{
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.TextureMaterialTitle"),
				LOCAL_FMT("ContentBrowser.TextureMaterialFailed", job.Name), ELogLevel::Error);
			return;
		}
		if (const auto root = Engine::PlatformPath::GetProjectAssetRoot(); !root.empty() &&
			Editor::IssueAssetIdentities(root, *created).Failed != 0)
			EDITOR_LOG_WARN("Texture material: asset ID issue failed ({})", created->string());
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.TextureMaterialTitle"),
			LOCAL_FMT(missing ? "ContentBrowser.TextureMaterialPartial" : "ContentBrowser.TextureMaterialCreated", FileName(*created)),
			missing ? ELogLevel::Warn : ELogLevel::Info);
	}
}

void ContentBrowserPanel::OpenTextureMaterialModal(const std::vector<filesystem::path>& paths)
{
	std::vector<filesystem::path> sources;
	for (const auto& path : paths)
	{
		std::error_code ec;
		if (!filesystem::is_directory(path, ec))
		{
			if (IsTextureMapFile(path))
				sources.push_back(path);
			continue;
		}
		// 폴더는 직속 이미지·.bamtex만 본다(하위 폴더는 다른 재질일 가능성이 높다).
		for (filesystem::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
		{
			if (it->is_regular_file(ec) && IsTextureMapFile(it->path()))
				sources.push_back(it->path());
		}
	}
	m_TextureMaterialGrouping = GroupTextureMaps(std::move(sources));
	m_TextureMaterialUseParallax = true;
	m_OpenTextureMaterialModal = true;
}

void ContentBrowserPanel::ConvertTexturesToBamtex(const std::vector<filesystem::path>& paths)
{
	std::vector<filesystem::path> sources;
	auto addIfConvertible = [&](const filesystem::path& candidate)
	{
		if (IsTextureMapFile(candidate) && !IsBamtex(candidate) &&
			std::ranges::find(sources, candidate) == sources.end())
			sources.push_back(candidate);
	};

	for (const auto& path : paths)
	{
		std::error_code ec;
		if (!filesystem::is_directory(path, ec))
		{
			addIfConvertible(path);
			continue;
		}
		for (filesystem::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
		{
			if (it->is_regular_file(ec))
				addIfConvertible(it->path());
		}
	}

	if (sources.empty()) return;

	auto job = std::make_shared<TextureConvertJob>();
	job->Remaining = static_cast<int>(sources.size());
	bool notifiedRedirect = false;

	for (const auto& source : sources)
	{
		bool redirected = false;
		const filesystem::path outputDir = ResolveReadOnlyOutputDirectory(source.parent_path(), L"Texture", &redirected);
		if (redirected && !notifiedRedirect)
		{
			notifiedRedirect = true;
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL_FMT("ContentBrowser.ImportRedirected",
				Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(outputDir))), ELogLevel::Warn);
		}
		AssetManager::Get().ImportAsync(source, outputDir, nullptr, [this, job](EResult result)
		{
			if (result == EResult::Success) ++job->Succeeded;
			else ++job->Failed;

			if (--job->Remaining == 0)
			{
				NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
					LOCAL_FMT("ContentBrowser.TextureConvertCompleted", job->Succeeded, job->Failed),
					job->Failed > 0 ? ELogLevel::Warn : ELogLevel::Info, 4.0f);
				RequestRefresh();
			}
		});
	}
}

void ContentBrowserPanel::DrawTextureMaterialModal()
{
	constexpr const char* kPopupId = "TextureMaterialPopup";
	const std::string modalTitle = LOCAL("ContentBrowser.TextureMaterialTitle") + "###" + kPopupId;
	if (m_OpenTextureMaterialModal)
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_OpenTextureMaterialModal = false;
	}

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(560.0f, 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(560.0f, 0.0f), ImVec2(560.0f, FLT_MAX));

	bool open = true;
	ImVec4 modalBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
	modalBg.w = 1.0f;
	ImGui::PushStyleColor(ImGuiCol_PopupBg, modalBg);
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::PopStyleColor();
		return;
	}

	const auto& grouping = m_TextureMaterialGrouping;
	const bool anyHeight = std::ranges::any_of(grouping.Groups, [](const auto& group) { return group.HasSlot(4); });
	ImGui::BeginDisabled(!anyHeight);
	ImGui::Checkbox(LOCAL_CSTR("ContentBrowser.TextureMaterialUseParallax"), &m_TextureMaterialUseParallax);
	ImGui::EndDisabled();

	const ImVec4 warningColor(0.95f, 0.75f, 0.30f, 1.0f);
	if (ImGui::BeginChild("##TextureMaterialGroups", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 16.0f), ImGuiChildFlags_Borders))
	{
		if (grouping.Groups.empty())
			EditorUI::EmptyState("ContentBrowser.TextureMaterialEmpty");

		for (size_t index = 0; index < grouping.Groups.size(); ++index)
		{
			const auto& group = grouping.Groups[index];
			const bool parallax = m_TextureMaterialUseParallax && group.HasSlot(4);
			ImGui::PushID(static_cast<int>(index));
			const std::string header = GroupDisplayName(group) + (parallax ? "  (POM)" : "");
			if (ImGui::TreeNodeEx("##Group", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", header.c_str()))
			{
				for (const auto& [slot, source] : group.Slots)
				{
					const std::string row = std::to_string(slot) + " " + GetMaterialBindingName(slot) + ": " + FileName(source);
					EditorUI::TextEllipsis(row.c_str());
				}
				for (const auto& source : group.Skipped)
					EditorUI::TextEllipsisDisabled(LOCAL_FMT("ContentBrowser.TextureMaterialSkipped", FileName(source)).c_str());
				for (const auto& source : group.Conflicts)
					EditorUI::TextEllipsisColored(warningColor, LOCAL_FMT("ContentBrowser.TextureMaterialConflict", FileName(source)).c_str());
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		if (!grouping.Unrecognized.empty() &&
			ImGui::TreeNodeEx("##Unrecognized", ImGuiTreeNodeFlags_SpanAvailWidth, "%s",
				LOCAL_FMT("ContentBrowser.TextureMaterialUnrecognized", grouping.Unrecognized.size()).c_str()))
		{
			for (const auto& source : grouping.Unrecognized)
				EditorUI::TextEllipsisDisabled(FileName(source).c_str());
			ImGui::TreePop();
		}
	}
	ImGui::EndChild();

	ImGui::Spacing();
	ImGui::Separator();
	const EditorUI::DialogAction actions[] = {
		{ "ContentBrowser.Cancel", true, false },
		{ "ContentBrowser.TextureMaterialConfirm", !grouping.Groups.empty() && CanUseFileCommands(), false }
	};
	const int clicked = EditorUI::DialogButtonBar("TextureMaterialFooter", actions, 2);
	if (clicked == 1)
		CreateTextureMaterials();
	if (clicked >= 0 || !open)
	{
		m_TextureMaterialGrouping = {};
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
	ImGui::PopStyleColor();
}

void ContentBrowserPanel::CreateTextureMaterials()
{
	for (const auto& group : m_TextureMaterialGrouping.Groups)
	{
		auto job = std::make_shared<TextureMaterialJob>();
		job->Name = GroupDisplayName(group);
		bool redirected = false;
		job->OutputDirectory = ResolveReadOnlyOutputDirectory(group.Directory, L"Texture", &redirected);
		job->BaseMaterial = m_TextureMaterialUseParallax && group.HasSlot(4) ? ParallaxMaterialUri : AssetFactory::DefaultMaterialUri;
		if (redirected)
			NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL_FMT("ContentBrowser.ImportRedirected",
				Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(job->OutputDirectory))), ELogLevel::Warn);

		// 이미 임포트된 맵은 그대로 쓰고, 없는 맵만 접미사 기본 설정(1단계)으로 임포트한 뒤 인스턴스를 만든다.
		std::vector<filesystem::path> pendingSources;
		for (const auto& [slot, source] : group.Slots)
		{
			if (IsBamtex(source))
			{
				job->Textures.emplace_back(slot, source); // 이미 임포트된 텍스처는 그 자리의 것을 그대로 참조한다
				continue;
			}
			filesystem::path bamtex = TextureImporter::ResolveOutputPath(source, job->OutputDirectory);
			bamtex.replace_extension(".bamtex");
			std::error_code ec;
			if (!filesystem::exists(bamtex, ec))
				pendingSources.push_back(source);
			job->Textures.emplace_back(slot, std::move(bamtex));
		}

		job->Remaining = static_cast<int>(pendingSources.size());
		if (pendingSources.empty())
		{
			FinishTextureMaterial(*job);
			continue;
		}
		for (const auto& source : pendingSources)
		{
			AssetManager::Get().ImportAsync(source, job->OutputDirectory, nullptr, [job](EResult result)
			{
				if (result != EResult::Success)
					job->ImportFailed = true;
				if (--job->Remaining == 0)
					FinishTextureMaterial(*job);
			});
		}
	}
}

END
