#include "AnimationTimelineInternal.h"

void AnimationTimelinePanel::Update(f32 dt)
{
	if (!m_Open) return;

	m_PreviewWidget.BeginFrame(dt);

	const bool showBindPose = m_PreviewWidget.IsBindPoseShown();
	Engine::ActionTimelinePlaybackStep playbackStep;
	bool advanced = false;

	const float playbackDuration = GetPlaybackDuration();
	const float rateScale = Engine::EvaluateTimelinePlaybackRateScale(m_CurveTracks, m_CurrentTime);
	const float effectiveSpeed = m_PlaybackSpeed * rateScale;
	if (m_IsPlaying && !m_IsScrubbing)
	{
		playbackStep = Engine::AdvanceActionTimeline(m_CurrentTime, dt * effectiveSpeed, playbackDuration,
			m_IsLooping, m_NotifyStartPending);
		m_CurrentTime = playbackStep.CurrentTime;
		m_NotifyStartPending = false;
		advanced = true;
		if (playbackStep.LoopCount > 0) ClearPreviewVFX();
		if (playbackStep.Finished) m_IsPlaying = false;
	}

	Engine::AnimatorComponent* animator = nullptr;
	if (m_PreviewModelEntity && m_PreviewWidget.GetScene())
		animator = Engine::TryGetEnabledComponent<Engine::AnimatorComponent>(m_PreviewWidget.GetRegistry(),
			m_PreviewModelEntity.GetEntityHandle());

	auto* model = m_TargetModel.Get();
	auto skeleton = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
	auto anims = model ? model->GetAnimations() : std::vector<Engine::ResourceHandle<Engine::Animation>>();
	auto* skel = skeleton.IsValid() ? skeleton.Get() : nullptr;
	auto* clip = (!showBindPose && m_SelectedClipIndex >= 0 && m_SelectedClipIndex < static_cast<int>(anims.size())) ? anims[m_SelectedClipIndex].Get() : nullptr;
	const float clipLength = GetSelectedClipLength();
	const float clipSampleTime = Engine::EvaluateClipSampleTime(m_ClipTimingWarp, m_CurrentTime, playbackDuration, clipLength);

	if (skel && clip && animator)
	{
		// 노티파이로 시작한 레이어를 작성 클립 포즈 위에 얹어 섞인 모습을 보여 준다. 재생 중일 때만 레이어 시간이 흐른다.
		Engine::AnimationEvaluator::EvaluateLocalPose(*clip, *skel, clipSampleTime, animator->localBonePose, m_IsLooping);
		Engine::AnimationEvaluator::EvaluateMorphWeights(*clip, clipSampleTime, animator->evaluatedMorphWeights, m_IsLooping);
		for (const auto& curveTrack : m_CurveTracks)
		{
			if (curveTrack.IsMuted || curveTrack.TargetName.empty() || curveTrack.Curve.IsEmpty()) continue;
			if (curveTrack.Target == Engine::ETimelineCurveTarget::AnimatorLayerWeight)
			{
				if (auto* layer = animator->FindLayer(curveTrack.TargetName))
				{
					layer->weight = std::clamp(curveTrack.Curve.Evaluate(m_CurrentTime, layer->weight), 0.0f, 1.0f);
					layer->fadeTarget = -1.0f;
					layer->fadeSpeed = 0.0f;
					layer->stopWhenFaded = false;
				}
			}
			else if (curveTrack.Target == Engine::ETimelineCurveTarget::MorphTargetWeight)
			{
				animator->evaluatedMorphWeights[curveTrack.TargetName] =
					std::clamp(curveTrack.Curve.Evaluate(m_CurrentTime, 0.0f), 0.0f, 1.0f);
			}
		}
		Engine::ApplyAnimatorLayers(*animator, *skel, advanced ? dt * effectiveSpeed : 0.0f);
		Engine::AnimationEvaluator::BuildSkinningMatrices(*skel, animator->localBonePose, m_BoneMatrices);
	}
	else if (skel && clip)
		Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skel, clipSampleTime, m_BoneMatrices, m_IsLooping);
	else if (skel)
		Engine::AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skel, m_BoneMatrices);

	if (animator)
		animator->finalBoneMatrices = m_BoneMatrices;

	if (auto* previewScene = m_PreviewWidget.GetScene())
	{
		auto& previewReg = previewScene->GetRegistry();
		for (auto e : previewReg.view<Engine::SkinnedMeshRendererComponent>())
		{
			auto& skinned = previewReg.get<Engine::SkinnedMeshRendererComponent>(e);
			skinned.temporaryEffect.parameterOverride = {};
			skinned.temporaryEffect.isActive = false;
			for (const auto& curveTrack : m_CurveTracks)
			{
				if (curveTrack.IsMuted || curveTrack.TargetName.empty() || curveTrack.Curve.IsEmpty()) continue;
				const float val = curveTrack.Curve.Evaluate(m_CurrentTime, 0.0f);
				if (!std::isfinite(val)) continue;
				if (curveTrack.Target == Engine::ETimelineCurveTarget::MorphTargetWeight)
				{
					skinned.SetMorphWeight(curveTrack.TargetName, std::clamp(val, 0.0f, 1.0f));
				}
				else if (curveTrack.Target == Engine::ETimelineCurveTarget::MaterialScalar)
				{
					const float clamped01 = std::clamp(val, 0.0f, 1.0f);
					if (curveTrack.TargetName == "Roughness" || curveTrack.TargetName == "roughness")
					{
						skinned.temporaryEffect.isActive = true;
						skinned.temporaryEffect.remainingTime = 1.0f;
						skinned.temporaryEffect.parameterOverride.roughness = clamped01;
					}
					else if (curveTrack.TargetName == "Metallic" || curveTrack.TargetName == "metallic")
					{
						skinned.temporaryEffect.isActive = true;
						skinned.temporaryEffect.remainingTime = 1.0f;
						skinned.temporaryEffect.parameterOverride.metallic = clamped01;
					}
					else if (curveTrack.TargetName == "Cavity" || curveTrack.TargetName == "cavity")
					{
						skinned.temporaryEffect.isActive = true;
						skinned.temporaryEffect.remainingTime = 1.0f;
						skinned.temporaryEffect.parameterOverride.cavity = clamped01;
					}
					else if (curveTrack.TargetName == "AO" || curveTrack.TargetName == "ao")
					{
						skinned.temporaryEffect.isActive = true;
						skinned.temporaryEffect.remainingTime = 1.0f;
						skinned.temporaryEffect.parameterOverride.ao = clamped01;
					}
				}
			}
		}
	}

	if (animator)
	{
		// 지속형 레이어 노티파이는 끝 시점(또는 테스트 발동의 남은 시간)에 레이어를 멈춘다.
		for (auto it = m_PreviewLayerStops.begin(); it != m_PreviewLayerStops.end();)
		{
			const bool isTest = it->TestRemaining > -0.5f;
			if (isTest) it->TestRemaining -= dt;
			if (isTest ? it->TestRemaining <= 0.0f : m_CurrentTime >= it->ReleaseTime)
			{
				Engine::ReleaseAnimatorLayerNotify(*animator, it->Notify);
				it = m_PreviewLayerStops.erase(it);
			}
			else ++it;
		}
	}

	if (advanced && !showBindPose)
	{
		for (const auto& track : m_NotifyTracks)
		{
			if (track.IsMuted) continue;
			for (const auto& notify : track.Notifies)
			{
				const std::size_t crossingCount = Engine::CountActionTimelineCrossings(playbackStep, notify.TriggerTime);
				for (std::size_t crossing = 0; crossing < crossingCount; ++crossing)
					TriggerNotify(notify);
			}
		}
	}

	if (auto* scene = m_PreviewWidget.GetScene())
	{
		auto& reg = scene->GetRegistry();
		auto attachView = reg.view<Engine::SocketAttachmentComponent, Engine::TransformComponent>();
		for (auto e : attachView)
		{
			if (!Engine::IsComponentEnabled<Engine::SocketAttachmentComponent>(reg, e)) continue;
			auto& attach = attachView.get<Engine::SocketAttachmentComponent>(e);
			auto& trans = attachView.get<Engine::TransformComponent>(e);
			const auto xform = GetSocketWorldTransform(attach.boneName, attach.offsetPosition, attach.offsetRotation);
			(void)trans.SetLocalPosition(xform.position);
			trans.rotation = xform.rotation;
			(void)trans.SetEulerRotation(glm::degrees(glm::eulerAngles(xform.rotation)));
			(void)trans.SetLocalScale(attach.scale);
		}

		UpdatePreviewHeldVFX(dt);
		const bool timelineFinished = !m_IsLooping && m_CurrentTime >= playbackDuration;
		for (const auto& preview : m_PreviewVFXEntities)
		{
			const bool independentPlayback = preview.IsTest || timelineFinished;
			const float timeScale = independentPlayback ? 1.0f : std::max(0.0f, effectiveSpeed);
			const bool paused = !independentPlayback && (!m_IsPlaying || m_IsScrubbing || timeScale == 0.0f);
			if (auto* vfx = Engine::TryGetEnabledComponent<Engine::CompositeVFXComponent>(reg, preview.Entity))
			{
				vfx->timelineTimeScale = timeScale;
				vfx->SetTimelinePaused(paused);
			}
			else if (!paused)
			{
				auto* particle = Engine::TryGetEnabledComponent<Engine::ParticleEffectComponent>(reg, preview.Entity);
				if (!particle) continue;
				if (const auto* transform = reg.try_get<Engine::WorldTransformComponent>(preview.Entity))
					Engine::ParticleSystem::UpdateEffectComponent(scene, *particle, *transform, dt * timeScale);
			}
		}
		Engine::CompositeVFXSystem::SimulateSceneVFX(scene, dt);

		auto it = m_PreviewVFXEntities.begin();
		while (it != m_PreviewVFXEntities.end())
		{
			entt::entity e = it->Entity;
			if (!reg.valid(e))
			{
				it = m_PreviewVFXEntities.erase(it);
				continue;
			}
			if (const auto* particle = Engine::TryGetEnabledComponent<Engine::ParticleEffectComponent>(reg, e);
				particle && Engine::IsActionTimelineParticleFinished(*particle))
			{
				if (const auto owned = scene->FindEntity(e)) (void)scene->DestroyEntity(owned);
				it = m_PreviewVFXEntities.erase(it);
				continue;
			}
			if (const auto* vfx = Engine::TryGetEnabledComponent<Engine::CompositeVFXComponent>(reg, e))
			{
				if (vfx->isFinished && !vfx->isLooping)
				{
					reg.destroy(e);
					it = m_PreviewVFXEntities.erase(it);
					continue;
				}
			}
			++it;
		}
	}

	if (m_TriggerToastTimer > 0.0f) m_TriggerToastTimer -= dt;

	m_PreviewWidget.Submit(dt);
}

ImGuiWindowFlags AnimationTimelinePanel::GetResourceWindowFlags() const
{
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar;
	if (m_IsDraggingItem || m_IsScrubbing || m_IsDraggingHeaderSplitter) flags |= ImGuiWindowFlags_NoMove;
	return flags;
}

bool AnimationTimelinePanel::TrySetTargetModelFromPath(const std::wstring& path)
{
	std::wstring ext = std::filesystem::path(path).extension().wstring();
	std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
	if (ext != L".bammodel" && ext != L".glb" && ext != L".gltf") return false;

	auto& rm = Engine::ResourceManager::Get();
	const auto handle = rm.LoadFile(path);
	if (!dynamic_cast<Engine::Model*>(rm.GetResource(handle))) return false;

	SetTargetModel(Engine::ResourceHandle<Engine::Model>(handle));
	return true;
}

void AnimationTimelinePanel::HandleModelDragDrop()
{
	if (!ImGui::BeginDragDropTarget()) return;
	if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(Editor::ContentBrowser::SingleItemPayload))
	{
		const auto paths = Editor::ContentBrowser::DecodeDragPaths(payload->Data, payload->DataSize);
		if (paths.size() == 1) (void)TrySetTargetModelFromPath(paths.front());
	}
	ImGui::EndDragDropTarget();
}

void AnimationTimelinePanel::DrawBoneHierarchyTree()
{
	ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), ICON_FA_SITEMAP " %s", LOCAL_CSTR("Timeline.BoneHierarchy"));
	ImGui::Separator();
	EditorUI::SearchBar("BoneSearch", m_BoneFilter, sizeof(m_BoneFilter), "Timeline.SearchBones");

	auto* model = m_TargetModel.Get();
	auto skeletonHandle = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
	const Engine::Skeleton* skeleton = skeletonHandle.IsValid() ? skeletonHandle.Get() : nullptr;
	const Engine::uint64 signature = skeleton ? skeleton->GetSkinBindingSignature() : 0;
	if (signature != m_CachedSkeletonSignature || (skeleton && m_BoneNames.size() != skeleton->GetBones().size()))
		RebuildBoneCache(skeleton);
	if (!skeleton || m_BoneNames.empty())
	{
		EditorUI::EmptyState("Timeline.NoSkeletonAvailable");
		return;
	}

	// 깊은 계층에서도 이름이 잘리지 않도록 가로 스크롤을 허용하고 들여쓰기를 줄인다.
	ImGui::BeginChild("##BoneTreeScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
	ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize() * 0.75f);
	const std::string filter = Engine::ToLowerStr(m_BoneFilter);
	if (filter.empty())
	{
		for (uint32 root : m_RootBones) DrawBoneTreeNode(*skeleton, root, false);
	}
	else
	{
		bool found = false;
		for (uint32 i = 0; i < static_cast<uint32>(m_BoneNames.size()); ++i)
		{
			if (m_BoneNamesLower[i].find(filter) == std::string::npos) continue;
			DrawBoneTreeNode(*skeleton, i, true);
			found = true;
		}
		if (!found) EditorUI::EmptyState("Timeline.NoMatchingBones");
	}
	ImGui::PopStyleVar();
	ImGui::EndChild();
}

void AnimationTimelinePanel::RebuildBoneCache(const Engine::Skeleton* skeleton)
{
	m_BoneChildren.clear();
	m_RootBones.clear();
	m_BoneNames.clear();
	m_BoneNamesLower.clear();
	m_SelectedBoneIndex = -1;
	m_CachedSkeletonSignature = skeleton ? skeleton->GetSkinBindingSignature() : 0;
	if (!skeleton) return;

	const auto& bones = skeleton->GetBones();
	const auto count = static_cast<Engine::int32>(bones.size());
	m_BoneChildren.resize(bones.size());
	m_BoneNames.reserve(bones.size());
	m_BoneNamesLower.reserve(bones.size());
	for (Engine::int32 i = 0; i < count; ++i)
	{
		m_BoneNames.push_back(Engine::Unicode::WideToUtf8(bones[i].Name));
		m_BoneNamesLower.push_back(Engine::ToLowerStr(m_BoneNames.back()));
		const Engine::int32 parent = bones[i].ParentIndex;
		if (parent >= 0 && parent < count && parent != i) m_BoneChildren[parent].push_back(static_cast<uint32>(i));
		else m_RootBones.push_back(static_cast<uint32>(i));
	}
}

void AnimationTimelinePanel::DrawBoneTreeNode(const Engine::Skeleton& skeleton, uint32 boneIndex, bool flat)
{
	const std::string& name = m_BoneNames[boneIndex];
	const bool leaf = flat || m_BoneChildren[boneIndex].empty();
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
	if (m_SelectedBoneIndex == static_cast<Engine::int32>(boneIndex)) flags |= ImGuiTreeNodeFlags_Selected;

	const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<intptr_t>(boneIndex)), flags, "%s %s", ICON_FA_BONE, name.c_str());
	// 19-5절: 단일 클릭은 선택, 더블클릭은 포커스, 우클릭은 컨텍스트 메뉴. 클릭으로 데이터를 바꾸지 않는다.
	if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
		m_SelectedBoneIndex = static_cast<Engine::int32>(boneIndex);
	if (ImGui::IsItemHovered())
	{
		if (Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
			m_PreviewWidget.FocusTarget(GetSocketWorldPosition(name, vec3(0.0f)), 1.2f);
		ImGui::SetTooltip("%s", BuildBonePath(skeleton, boneIndex).c_str());
	}
	if (ImGui::BeginPopupContextItem())
	{
		auto* notify = GetSelectedNotify();
		if (ImGui::MenuItem(LOCAL_CSTR("Timeline.SetAsSocket"), nullptr, false, notify != nullptr) && notify->SocketBoneName != name)
		{
			notify->SocketBoneName = name;
			m_IsDirty = true;
		}
		if (ImGui::MenuItem(LOCAL_CSTR("Timeline.FocusBone")))
			m_PreviewWidget.FocusTarget(GetSocketWorldPosition(name, vec3(0.0f)), 1.2f);
		ImGui::EndPopup();
	}
	if (open && !leaf)
	{
		for (uint32 child : m_BoneChildren[boneIndex]) DrawBoneTreeNode(skeleton, child, false);
		ImGui::TreePop();
	}
}

std::string AnimationTimelinePanel::BuildBonePath(const Engine::Skeleton& skeleton, uint32 boneIndex) const
{
	const auto& bones = skeleton.GetBones();
	const auto count = static_cast<Engine::int32>(bones.size());
	std::string path = m_BoneNames[boneIndex];
	Engine::int32 parent = bones[boneIndex].ParentIndex;
	for (int depth = 0; parent >= 0 && parent < count && depth < 128; ++depth)
	{
		path = m_BoneNames[parent] + " / " + path;
		parent = bones[parent].ParentIndex;
	}
	return path;
}

Engine::AnimNotifyData* AnimationTimelinePanel::GetSelectedNotify()
{
	if (m_Selection.Type != ETimelineSelectionType::NotifyMarker) return nullptr;
	if (m_Selection.TrackIndex < 0 || m_Selection.TrackIndex >= static_cast<int>(m_NotifyTracks.size())) return nullptr;
	auto& notifies = m_NotifyTracks[m_Selection.TrackIndex].Notifies;
	if (m_Selection.ItemIndex < 0 || m_Selection.ItemIndex >= static_cast<int>(notifies.size())) return nullptr;
	return &notifies[m_Selection.ItemIndex];
}

bool AnimationTimelinePanel::DrawBonePickerCombo(const char* label, std::string& boneName)
{
	auto* model = m_TargetModel.Get();
	const auto skeletonHandle = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
	const Engine::Skeleton* skeleton = skeletonHandle.IsValid() ? skeletonHandle.Get() : nullptr;
	// 없는 본 안내는 호출부가 소켓·포커스 문구로 따로 보여 주므로 툴팁은 끈다.
	return DrawBoneNameCombo(label, boneName, skeleton, { "Timeline.RootOrNone", nullptr });
}

void AnimationTimelinePanel::DrawCustomContent()
{
	const float availWidth = ImGui::GetContentRegionAvail().x;
	const float availHeight = ImGui::GetContentRegionAvail().y;
	const float splitter = Editor::GetSplitterExtent();
	const float upperHeight = std::max(120.0f, availHeight - m_TimelineHeight - splitter);
	m_LeftPanelWidth = std::clamp(m_LeftPanelWidth, 140.0f, std::max(140.0f, availWidth * 0.35f));
	m_InspectorWidth = std::clamp(m_InspectorWidth, 180.0f, std::max(180.0f, availWidth * 0.40f));
	const float previewWidth = std::max(150.0f, availWidth - m_LeftPanelWidth - m_InspectorWidth - splitter * 2.0f);

	// ── 상단 좌측: 스켈레톤 본 계층 트리 영역 ──
	ImGui::BeginChild("##LeftPanelRegion", ImVec2(m_LeftPanelWidth, upperHeight), true);
	DrawBoneHierarchyTree();
	ImGui::EndChild();

	// ── [스플리터 1] 좌측 패널 vs 중앙 뷰포트 (2px 슬림) ──
	if (const float drag = Editor::SplitterBar("##VerticalSplitter_Left", ImGuiAxis_X, upperHeight); drag != 0.0f)
		m_LeftPanelWidth = std::clamp(m_LeftPanelWidth + drag, 140.0f,
			std::max(140.0f, availWidth - m_InspectorWidth - splitter * 2.0f - 250.0f));

	// ── 상단 중앙: 3D 오프스크린 뷰포트 영역 ──
	ImGui::BeginChild("##ViewportRegion", ImVec2(previewWidth, upperHeight), false);
	m_PreviewWidget.Draw(ImVec2(previewWidth, upperHeight));
	if (!m_TargetModel.Get()) DrawNoModelHint();
	ImGui::EndChild();
	HandleModelDragDrop();

	// ── [스플리터 2] 중앙 뷰포트 vs 우측 인스펙터 (2px 슬림) ──
	if (const float drag = Editor::SplitterBar("##VerticalSplitter_Inspector", ImGuiAxis_X, upperHeight); drag != 0.0f)
		m_InspectorWidth = std::clamp(m_InspectorWidth - drag, 180.0f,
			std::max(180.0f, availWidth - m_LeftPanelWidth - splitter * 2.0f - 250.0f));

	// ── 상단 우측: 인스펙터 영역 ──
	ImGui::BeginChild("##InspectorRegion", ImVec2(m_InspectorWidth, upperHeight), true);
	DrawInspector();
	ImGui::EndChild();

	// ── [스플리터 3] 상단 영역 vs 하단 타임라인 (2px 슬림) ──
	if (const float drag = Editor::SplitterBar("##HorizontalSplitter_Timeline", ImGuiAxis_Y); drag != 0.0f)
		m_TimelineHeight = std::clamp(m_TimelineHeight - drag, 130.0f, std::max(130.0f, availHeight - splitter - 140.0f));

	// ── 하단: 다중 트랙 타임라인 영역 ──
	DrawTimelineTrackArea();

	// 메뉴·퀵액세스·인스펙터·트랙 행에서 이번 프레임에 끝난 편집을 이력 한 건으로 확정한다.
	CommitDocumentEdit();
}

void AnimationTimelinePanel::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.File").c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("EditorCommon.Open").c_str())) RunWithDiscardConfirmation([this] { OpenTimelineFile(); });
		DrawSaveMenuItem();
		if (ImGui::MenuItem(LOCAL_LABEL("EditorCommon.SaveAs").c_str())) SaveTimelineFileAs();
		ImGui::Separator();
		// 기본 구현의 닫기를 대신하므로 직접 둔다(19-7절).
		DrawCloseMenuItem();
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("AnimationTimeline");
		ImGui::EndMenu();
	}
}

void AnimationTimelinePanel::OpenTimelineFile()
{
	std::wstring selectedPath;
	std::vector<FileDialogFilter> filters = {
		{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ActionTimelineFiles")), L"*.bamtimeline.json;*.actiontimeline.json" },
		{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.AllFiles")), L"*.*" }
	};
	if (FileDialogs::OpenFileDialog(selectedPath, filters, L"", EFileDialogContext::TimelineOpen))
	{
		(void)LoadFromFile(Engine::Unicode::WideToUtf8(selectedPath));
	}
}

void AnimationTimelinePanel::SaveTimelineFile()
{
	if (m_CurrentAssetPath.empty()) SaveTimelineFileAs();
	else (void)SaveToFile(m_CurrentAssetPath);
}

void AnimationTimelinePanel::SaveTimelineFileAs()
{
	std::wstring savePath;
	std::vector<FileDialogFilter> filters = {
		{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ActionTimelineFiles")), L"*.bamtimeline.json;*.actiontimeline.json" }
	};
	// 열린 문서가 있으면 그 파일 이름을, 없으면 클립 이름을 기본값으로 쓴다.
	const std::string baseName = m_CurrentClipName.empty() ? std::string("NewTimeline") : m_CurrentClipName;
	const std::wstring defaultName = m_CurrentAssetPath.empty()
		? Engine::Unicode::Utf8ToWide(baseName) + L".bamtimeline.json"
		: Engine::Utf8ToPath(m_CurrentAssetPath).filename().wstring();
	if (FileDialogs::SaveFileDialog(savePath, filters, defaultName, L"bamtimeline.json", EFileDialogContext::TimelineSave))
		(void)SaveToFile(Engine::Unicode::WideToUtf8(savePath));
}

void AnimationTimelinePanel::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	if (toolbar.Icon("Open", ICON_FA_FOLDER_OPEN, "Timeline.OpenTimeline")) RunWithDiscardConfirmation([this] { OpenTimelineFile(); });
	// 저장·실행 취소·다시 실행은 등록된 액션을 실행해 툴팁에 단축키 힌트가 함께 표시된다(19-7절 3항).
	DrawSaveButton(toolbar);
	DrawHistoryButtons(toolbar, "AnimationTimeline");

	if (toolbar.Button("Sync", ICON_FA_ARROWS_ROTATE, "Timeline.SyncEntity"))
	{
		SyncFromSelectedEntity();
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.SyncTooltip"));

	if (toolbar.Button("SelectModel", ICON_FA_FOLDER_OPEN, "Timeline.SelectModel"))
	{
		std::wstring selectedPath;
		std::vector<FileDialogFilter> filters = {
			{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ModelFiles")), L"*.bammodel;*.glb;*.gltf" },
			{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.AllFiles")), L"*.*" }
		};
		if (FileDialogs::OpenFileDialog(selectedPath, filters, L"Resources/Model"))
			(void)TrySetTargetModelFromPath(selectedPath);
	}

	auto* model = m_TargetModel.Get();
	if (model)
	{
		auto anims = model->GetAnimations();
		if (!anims.empty())
		{
			toolbar.SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
			const std::string clipPreview = m_CurrentClipName.empty() ? LOCAL("EditorCommon.None") : m_CurrentClipName;
			if (ImGui::BeginCombo("##ClipSelect", clipPreview.c_str()))
			{
				for (int i = 0; i < static_cast<int>(anims.size()); ++i)
				{
					auto* clip = anims[i].Get();
					if (!clip) continue;

					const std::string clipNameStr = Engine::Unicode::WideToUtf8(clip->GetName());
					const bool isSelected = (i == m_SelectedClipIndex);
					if (ImGui::Selectable(clipNameStr.c_str(), isSelected) && !isSelected)
					{
						// 클립은 저장되는 문서 바인딩이므로 편집 이력과 미저장 표시에 포함된다.
						SelectClip(i);
						ClearPreviewVFX();
						m_CurrentTime = 0.0f;
						m_NotifyStartPending = true;
						m_TimelineZoom = 1.0f;
						m_ViewStartTime = 0.0f;
						m_IsDirty = true;
					}
					if (isSelected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}
		else
		{
			toolbar.Text(LOCAL_CSTR("Timeline.NoEmbeddedAnimation"), false);
		}
	}
}

void AnimationTimelinePanel::DrawTransportBar()
{
	EditorUI::ToolbarLayout toolbar;
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "FirstFrame", ICON_FA_BACKWARD_FAST, "Action.Timeline.FirstFrame");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "PrevFrame", ICON_FA_BACKWARD_STEP, "Action.Timeline.PrevFrame");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "PlayPause", m_IsPlaying ? ICON_FA_PAUSE : ICON_FA_PLAY, "Action.Timeline.PlayPause");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "NextFrame", ICON_FA_FORWARD_STEP, "Action.Timeline.NextFrame");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "LastFrame", ICON_FA_FORWARD_FAST, "Action.Timeline.LastFrame");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "ToggleLoop", ICON_FA_REPEAT, "Action.Timeline.ToggleLoop", m_IsLooping);

	const int currentFrame = static_cast<int>(m_CurrentTime * m_FPS);
	const int totalFrames = static_cast<int>(m_Duration * m_FPS);
	const std::string timeLabel = LOCAL_FMT("Timeline.TimeCounter", m_CurrentTime, m_Duration);
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3f, 0.9f, 0.5f, 1.0f));
	toolbar.Text(timeLabel.c_str(), false);
	ImGui::PopStyleColor();

	const std::string frameLabel = LOCAL_FMT("Timeline.FrameCounter", currentFrame, totalFrames);
	toolbar.Text(frameLabel.c_str(), false);

	toolbar.SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
	ImGui::SliderFloat("##TransportSpeed", &m_PlaybackSpeed, 0.1f, 2.0f, "%.1fx");
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.PlaybackSpeed"));

	const std::string zoomLabel = LOCAL_FMT("Timeline.ZoomFactor", m_TimelineZoom);
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.8f, 0.4f, 1.0f));
	toolbar.Text(zoomLabel.c_str(), false);
	ImGui::PopStyleColor();

	EditorUI::DrawTimelineAction(toolbar, "Timeline", "ZoomReset", ICON_FA_MAXIMIZE, "Action.Timeline.ZoomReset");
	EditorUI::DrawTimelineSnapToggle(toolbar, "Timeline");
	EditorUI::DrawTimelineAction(toolbar, "Timeline", "ToggleCurveView", ICON_FA_BEZIER_CURVE, "Action.Timeline.ToggleCurveView", m_ShowPoseCurveInline);
	if (toolbar.Icon("LinkNotifies", ICON_FA_LINK, "Timeline.LinkNotifiesOnRetime", { .Active = m_LinkNotifiesOnRetime }))
		m_LinkNotifiesOnRetime = !m_LinkNotifiesOnRetime;

	if (m_SelectedClipIndex < 0)
	{
		toolbar.Text(LOCAL_CSTR("Timeline.Duration"), false);
		toolbar.SetNextItemWidth(ImGui::GetFontSize() * 4.8f);
		if (ImGui::DragFloat("##ManualDuration", &m_Duration, 0.05f, 0.2f, 60.0f, "%.1fs"))
		{
			m_Duration = std::max(0.2f, m_Duration);
			m_IsDirty = true;
		}
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.DurationTooltip"));
	}

	DrawEndPolicyControls(toolbar);

	// 런타임에서 타임라인이 끝난 뒤 원래 애니메이션으로 섞어 넘어가는 시간. 편집 이력·저장 기준점은 문서 스냅샷 비교로 처리된다.
	toolbar.Text(LOCAL_CSTR("Timeline.BlendOut"), false);
	toolbar.SetNextItemWidth(ImGui::GetFontSize() * 4.8f);
	if (ImGui::DragFloat("##BlendOutTime", &m_BlendOutTime, 0.01f, 0.0f, 2.0f, "%.2fs", ImGuiSliderFlags_AlwaysClamp))
	{
		m_BlendOutTime = std::max(0.0f, m_BlendOutTime);
		m_IsDirty = true;
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.BlendOutTooltip"));
}

void AnimationTimelinePanel::DrawInspector()
{
	const char* headerKey = "Timeline.NotifyInspector";
	if (m_Selection.Type == ETimelineSelectionType::ClipTiming) headerKey = "Timeline.ClipTimingInspector";
	else if (m_Selection.Type == ETimelineSelectionType::CurveTrack) headerKey = "Timeline.CurveTrackInspector";

	ImGui::TextColored(ImVec4(0.9f, 0.75f, 0.3f, 1.0f), ICON_FA_SLIDERS " %s", LOCAL_CSTR(headerKey));
	ImGui::Separator();

	if (m_Selection.Type == ETimelineSelectionType::None)
	{
		ImGui::Spacing();
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("%s", LOCAL_CSTR("Timeline.InspectorSelectionHint"));
		ImGui::PopTextWrapPos();
		return;
	}

	if (m_Selection.Type == ETimelineSelectionType::NotifyMarker)
	{
		if (m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_NotifyTracks.size()))
		{
			auto& track = m_NotifyTracks[m_Selection.TrackIndex];
			if (m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(track.Notifies.size()))
			{
				DrawNotifyInspector(track.Notifies[m_Selection.ItemIndex]);
			}
		}
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraShot)
	{
		if (m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraTracks.size()))
		{
			DrawCameraShotInspector(m_CameraTracks[m_Selection.TrackIndex]);
		}
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraCut)
	{
		if (m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraCutTracks.size()))
		{
			DrawCameraCutInspector(m_CameraCutTracks[m_Selection.TrackIndex]);
		}
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraSpline)
	{
		if (m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraSplineTracks.size()))
		{
			DrawCameraSplineInspector(m_CameraSplineTracks[m_Selection.TrackIndex]);
		}
	}
	else if (m_Selection.Type == ETimelineSelectionType::ClipTiming)
	{
		DrawClipTimingInspector();
	}
	else if (m_Selection.Type == ETimelineSelectionType::CurveTrack)
	{
		if (m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CurveTracks.size()))
		{
			DrawCurveTrackInspector(m_Selection.TrackIndex, m_CurveTracks[m_Selection.TrackIndex]);
		}
	}
}

void AnimationTimelinePanel::DrawNotifyInspector(Engine::AnimNotifyData& notify)
{
	const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
	const auto object = reflection::ObjectView::From(notify);
	const auto* type = registry.FindType(object);
	if (!type)
	{
		EditorUI::EmptyState("Inspector.ValueUnavailable");
		return;
	}

	ReflectionObjectEditSettings headerSettings;
	ReflectionObjectEditSettings detailSettings;
	for (const auto& property : type->Properties)
	{
		const bool header = ContainsName(NotifyHeaderProperties, property.Name);
		if (!header) headerSettings.HiddenProperties.insert(property.Name);
		if (header || ContainsName(NotifyCustomProperties, property.Name)) detailSettings.HiddenProperties.insert(property.Name);
	}

	bool changed = false;
	ImGui::PushID("NotifyHeader");
	changed |= ReflectionPropertyDrawer::DrawPropertyTable(*type, object, &registry, &headerSettings);
	ImGui::PopID();

	if (EditorUI::BeginPropertyTable("NotifyReferences", EditorUI::InspectorPropertyTableStyle()))
	{
		// 소켓 본은 스켈레톤이 있어야 고를 수 있다. 현재 스켈레톤에 없는 본이면 루트에서 발동하므로 경고한다.
		EditorUI::PropertyRow("PROP_SOCKET_BONE");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::BeginDisabled(m_BoneNames.empty());
		changed |= DrawBonePickerCombo("##SocketBone", notify.SocketBoneName);
		ImGui::EndDisabled();
		if (m_BoneNames.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.SocketNeedsModel"));
		if (IsMissingSocketBone(notify.SocketBoneName))
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%s", LOCAL_FMT("Timeline.SocketBoneMissing", notify.SocketBoneName).c_str());
			ImGui::PopTextWrapPos();
		}

		const bool isSound = notify.Type == Engine::EAnimNotifyType::Sound;
		if (isSound || notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX)
		{
			std::string& path = isSound ? notify.SoundPath : notify.VFXPath;
			EditorUI::PropertyRow(isSound ? "PROP_SOUND_PATH" : "PROP_VFX_PATH");
			std::string picked;
			if (Editor::DrawInspectorAssetPathPicker(path, picked, isSound ? NotifySoundPicker : NotifyVFXPicker))
			{
				path = std::move(picked);
				changed = true;
			}
		}
		const bool isParticle = notify.Type == Engine::EAnimNotifyType::Particle;
		if (isParticle || notify.Type == Engine::EAnimNotifyType::MeshToParticles)
		{
			auto& path = isParticle ? notify.ParticleEffectPath : notify.MeshParticleEffectPath;
			EditorUI::PropertyRow(isParticle ? "PROP_EFFECT_HANDLE" : "PROP_MESH_TO_PARTICLES_EFFECT");
			std::string picked;
			if (Editor::DrawInspectorAssetPathPicker(path, picked, NotifyParticleEffectPicker))
			{
				path = std::move(picked);
				changed = true;
			}
		}
		if (notify.Type == Engine::EAnimNotifyType::AnimatorLayer)
		{
			// 비워 두면 Animator의 같은 이름 레이어가 가진 클립을 쓴다.
			EditorUI::PropertyRow("PROP_LAYER_CLIP");
			ImGui::SetNextItemWidth(-FLT_MIN);
			const char* clipPreview = notify.LayerClipName.empty() ? LOCAL_CSTR("EditorCommon.None") : notify.LayerClipName.c_str();
			if (ImGui::BeginCombo("##LayerClip", clipPreview))
			{
				if (ImGui::Selectable(LOCAL_CSTR("EditorCommon.None"), notify.LayerClipName.empty()))
				{
					notify.LayerClipName.clear();
					changed = true;
				}
				if (const auto* model = m_TargetModel.Get())
				{
					for (const auto& anim : model->GetAnimations())
					{
						if (!anim.IsValid()) continue;
						const std::string name = Engine::Unicode::WideToUtf8(anim->GetName());
						if (ImGui::Selectable(name.c_str(), name == notify.LayerClipName))
						{
							notify.LayerClipName = name;
							changed = true;
						}
					}
				}
				ImGui::EndCombo();
			}

			// 비워 두면 레이어의 마스크를 그대로 쓴다.
			EditorUI::PropertyRow("PROP_LAYER_MASK_ROOT");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::BeginDisabled(m_BoneNames.empty());
			changed |= DrawBonePickerCombo("##LayerMaskRoot", notify.LayerMaskRoot);
			ImGui::EndDisabled();
		}
		EditorUI::EndPropertyTable();
	}

	ImGui::PushID("NotifyDetail");
	if (notify.Type == Engine::EAnimNotifyType::Particle && (!notify.ParticleEffectPath.empty() || notify.BurstCount == 0))
	{
		for (const auto* property : { "ParticleColor", "ParticleSize", "ParticleSpeed", "ParticleLifetime", "BurstCount" })
			detailSettings.HiddenProperties.insert(property);
	}
	changed |= ReflectionPropertyDrawer::DrawPropertyTable(*type, object, &registry, &detailSettings);
	ImGui::PopID();

	if (changed)
	{
		// 리플렉션 RANGE는 고정값이므로 클립 길이 상한은 여기서 적용한다.
		notify.TriggerTime = std::clamp(notify.TriggerTime, 0.0f, m_Duration);
		notify.Duration = std::clamp(notify.Duration, 0.0f, std::max(0.0f, m_Duration - notify.TriggerTime));
		m_IsDirty = true;
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout actions;
	if (actions.Button("TriggerTest", ICON_FA_PLAY, "Timeline.TriggerTest")) TriggerNotify(notify, true);
	if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX || notify.Type == Engine::EAnimNotifyType::Particle ||
		notify.Type == Engine::EAnimNotifyType::MeshToParticles)
	{
		ImGui::BeginDisabled(!CanOpenNotifyEffectAsset(notify));
		if (actions.Button("OpenEffectEditor", ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE, "Timeline.OpenEffectEditor"))
			(void)TryOpenNotifyEffectEditor(notify);
		ImGui::EndDisabled();
	}
	ImGui::BeginDisabled(!CanDeleteSelected());
	if (actions.Button("DeleteNotify", ICON_FA_TRASH, "Timeline.DeleteNotify")) DeleteSelected();
	ImGui::EndDisabled();
}

void AnimationTimelinePanel::DrawCameraShotInspector(Engine::TimelineCameraTrack& camShot)
{
	const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
	const auto object = reflection::ObjectView::From(camShot);
	const auto* type = registry.FindType(object);
	if (!type)
	{
		EditorUI::EmptyState("Inspector.ValueUnavailable");
		return;
	}

	// 포커스 본은 본 목록 검색이 필요하므로 공용 표에서 빼고 같은 표 스타일로 직접 그린다.
	ReflectionObjectEditSettings settings;
	settings.HiddenProperties.insert("FocusBoneName");
	bool changed = ReflectionPropertyDrawer::DrawPropertyTable(*type, object, &registry, &settings);

	if (EditorUI::BeginPropertyTable("CameraShotReferences", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PROP_FOCUS_BONE");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::BeginDisabled(m_BoneNames.empty());
		changed |= DrawBonePickerCombo("##FocusBone", camShot.FocusBoneName);
		ImGui::EndDisabled();
		if (m_BoneNames.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.SocketNeedsModel"));
		if (IsMissingSocketBone(camShot.FocusBoneName))
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%s", LOCAL_FMT("Timeline.SocketBoneMissing", camShot.FocusBoneName).c_str());
			ImGui::PopTextWrapPos();
		}
		EditorUI::EndPropertyTable();
	}

	if (changed)
	{
		// 리플렉션 RANGE는 고정값이므로 클립 길이 상한은 여기서 적용한다.
		camShot.StartTime = std::clamp(camShot.StartTime, 0.0f, m_Duration);
		m_IsDirty = true;
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout actions;
	ImGui::BeginDisabled(!CanDeleteSelected());
	if (actions.Button("DeleteCameraShot", ICON_FA_TRASH, "EditorCommon.Delete")) DeleteSelected();
	ImGui::EndDisabled();
}

void AnimationTimelinePanel::DrawCameraCutInspector(Engine::TimelineCameraCutSection& cutSection)
{
	ImGui::PushID("CameraCutInspector");
	bool changed = false;

	if (EditorUI::BeginPropertyTable("CameraCutProperties", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PROP_NAME");
		char nameBuf[128];
		strncpy_s(nameBuf, cutSection.TrackName.c_str(), sizeof(nameBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputText("##CutTrackName", nameBuf, sizeof(nameBuf)))
		{
			cutSection.TrackName = nameBuf;
			changed = true;
		}

		EditorUI::PropertyRow("PROP_ENABLED");
		if (ImGui::Checkbox("##CutIsActive", &cutSection.IsActive)) changed = true;

		EditorUI::PropertyRow("PROP_START_TIME");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##CutStartTime", &cutSection.StartTime, 0.01f, 0.0f, cutSection.EndTime, "%.2fs"))
		{
			cutSection.StartTime = std::clamp(cutSection.StartTime, 0.0f, cutSection.EndTime);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.EndTime");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##CutEndTime", &cutSection.EndTime, 0.01f, cutSection.StartTime, m_Duration, "%.2fs"))
		{
			cutSection.EndTime = std::clamp(cutSection.EndTime, cutSection.StartTime, m_Duration);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.BlendIn");
		ImGui::SetNextItemWidth(-FLT_MIN);
		const float maxBlend = std::max(0.0f, cutSection.EndTime - cutSection.StartTime);
		if (ImGui::DragFloat("##CutBlendIn", &cutSection.BlendInDuration, 0.01f, 0.0f, maxBlend, "%.2fs"))
		{
			cutSection.BlendInDuration = std::clamp(cutSection.BlendInDuration, 0.0f, maxBlend);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.TargetCamera");
		char camBuf[128];
		strncpy_s(camBuf, cutSection.TargetCameraName.c_str(), sizeof(camBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint("##CutTargetCamera", LOCAL_CSTR("Timeline.MainCameraHint"), camBuf, sizeof(camBuf)))
		{
			cutSection.TargetCameraName = camBuf;
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.UseLocalOffset");
		bool useOffset = (cutSection.LocalPositionOffset != vec3(0.0f) || cutSection.LocalEulerRotationOffset != vec3(0.0f));
		if (ImGui::Checkbox("##CutUseOffset", &useOffset))
		{
			if (!useOffset)
			{
				cutSection.LocalPositionOffset = vec3(0.0f);
				cutSection.LocalEulerRotationOffset = vec3(0.0f);
			}
			changed = true;
		}

		if (useOffset)
		{
			EditorUI::PropertyRow("Timeline.PositionOffset");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat3("##CutPosOffset", &cutSection.LocalPositionOffset.x, 0.05f, -100.0f, 100.0f, "%.2f"))
			{
				changed = true;
			}

			EditorUI::PropertyRow("Timeline.RotationOffset");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat3("##CutRotOffset", &cutSection.LocalEulerRotationOffset.x, 0.5f, -180.0f, 180.0f, "%.1f deg"))
			{
				changed = true;
			}
		}

		EditorUI::PropertyRow("Timeline.OverrideFOV");
		bool overrideFOV = (cutSection.TargetFOV > 0.0f);
		if (ImGui::Checkbox("##CutOverrideFOV", &overrideFOV))
		{
			cutSection.TargetFOV = overrideFOV ? 60.0f : 0.0f;
			changed = true;
		}

		if (overrideFOV)
		{
			EditorUI::PropertyRow("PROP_TARGET_FOV");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::SliderFloat("##CutTargetFOV", &cutSection.TargetFOV, 15.0f, 120.0f, "%.1f deg"))
			{
				changed = true;
			}
		}

		EditorUI::EndPropertyTable();
	}

	if (changed)
	{
		cutSection.StartTime = std::clamp(cutSection.StartTime, 0.0f, m_Duration);
		cutSection.EndTime = std::clamp(cutSection.EndTime, cutSection.StartTime, m_Duration);
		cutSection.BlendInDuration = std::clamp(cutSection.BlendInDuration, 0.0f, std::max(0.0f, cutSection.EndTime - cutSection.StartTime));
		m_IsDirty = true;
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout actions;
	ImGui::BeginDisabled(!CanDeleteSelected());
	if (actions.Button("DeleteCameraCut", ICON_FA_TRASH, "EditorCommon.Delete")) DeleteSelected();
	ImGui::EndDisabled();

	ImGui::PopID();
}

void AnimationTimelinePanel::DrawCameraSplineInspector(Engine::TimelineCameraSplineSection& splineSection)
{
	ImGui::PushID("CameraSplineInspector");
	bool changed = false;

	if (EditorUI::BeginPropertyTable("CameraSplineProperties", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PROP_NAME");
		char nameBuf[128];
		strncpy_s(nameBuf, splineSection.TrackName.c_str(), sizeof(nameBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputText("##SplineTrackName", nameBuf, sizeof(nameBuf)))
		{
			splineSection.TrackName = nameBuf;
			changed = true;
		}

		EditorUI::PropertyRow("PROP_ENABLED");
		if (ImGui::Checkbox("##SplineIsActive", &splineSection.IsActive)) changed = true;

		EditorUI::PropertyRow("PROP_START_TIME");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##SplineStartTime", &splineSection.StartTime, 0.01f, 0.0f, splineSection.EndTime, "%.2fs"))
		{
			splineSection.StartTime = std::clamp(splineSection.StartTime, 0.0f, splineSection.EndTime);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.EndTime");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::DragFloat("##SplineEndTime", &splineSection.EndTime, 0.01f, splineSection.StartTime, m_Duration, "%.2fs"))
		{
			splineSection.EndTime = std::clamp(splineSection.EndTime, splineSection.StartTime, m_Duration);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.BlendIn");
		ImGui::SetNextItemWidth(-FLT_MIN);
		const float maxBlend = std::max(0.0f, splineSection.EndTime - splineSection.StartTime);
		if (ImGui::DragFloat("##SplineBlendIn", &splineSection.BlendInDuration, 0.01f, 0.0f, maxBlend, "%.2fs"))
		{
			splineSection.BlendInDuration = std::clamp(splineSection.BlendInDuration, 0.0f, maxBlend);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.SplineEntity");
		char splineBuf[128];
		strncpy_s(splineBuf, splineSection.SplineEntityName.c_str(), sizeof(splineBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint("##SplineEntityName", LOCAL_CSTR("Timeline.SplineEntityHint"), splineBuf, sizeof(splineBuf)))
		{
			splineSection.SplineEntityName = splineBuf;
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.StartT");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::SliderFloat("##SplineStartT", &splineSection.StartT, 0.0f, 1.0f, "%.2f"))
		{
			splineSection.StartT = std::clamp(splineSection.StartT, 0.0f, splineSection.EndT);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.EndT");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::SliderFloat("##SplineEndT", &splineSection.EndT, 0.0f, 1.0f, "%.2f"))
		{
			splineSection.EndT = std::clamp(splineSection.EndT, splineSection.StartT, 1.0f);
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.ClosedLoop");
		ImGui::TextDisabled("%s", LOCAL_CSTR("Timeline.InSplineComponent"));

		EditorUI::PropertyRow("Timeline.LookAtTarget");
		char lookAtBuf[128];
		strncpy_s(lookAtBuf, splineSection.LookAtTargetName.c_str(), sizeof(lookAtBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputTextWithHint("##SplineLookAtTarget", LOCAL_CSTR("Timeline.LookAtTargetHint"), lookAtBuf, sizeof(lookAtBuf)))
		{
			splineSection.LookAtTargetName = lookAtBuf;
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.FollowTangent");
		if (ImGui::Checkbox("##SplineFollowTangent", &splineSection.FollowTangent)) changed = true;
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.FollowTangentTooltip"));

		EditorUI::PropertyRow("Timeline.OverrideFOV");
		bool overrideFOV = (splineSection.TargetFOV > 0.0f);
		if (ImGui::Checkbox("##SplineOverrideFOV", &overrideFOV))
		{
			splineSection.TargetFOV = overrideFOV ? 60.0f : 0.0f;
			changed = true;
		}

		if (overrideFOV)
		{
			EditorUI::PropertyRow("PROP_TARGET_FOV");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::SliderFloat("##SplineTargetFOV", &splineSection.TargetFOV, 15.0f, 120.0f, "%.1f deg"))
			{
				changed = true;
			}
		}

		EditorUI::EndPropertyTable();
	}

	if (changed)
	{
		splineSection.StartTime = std::clamp(splineSection.StartTime, 0.0f, m_Duration);
		splineSection.EndTime = std::clamp(splineSection.EndTime, splineSection.StartTime, m_Duration);
		splineSection.BlendInDuration = std::clamp(splineSection.BlendInDuration, 0.0f, std::max(0.0f, splineSection.EndTime - splineSection.StartTime));
		m_IsDirty = true;
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout actions;
	ImGui::BeginDisabled(!CanDeleteSelected());
	if (actions.Button("DeleteCameraSpline", ICON_FA_TRASH, "EditorCommon.Delete")) DeleteSelected();
	ImGui::EndDisabled();

	ImGui::PopID();
}

void AnimationTimelinePanel::DrawClipTimingInspector()
{
	ImGui::PushID("ClipTimingInspector");
	bool changed = false;

	if (EditorUI::BeginPropertyTable("ClipTimingWarpProps", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PROP_WARP_MODE");
		ImGui::SetNextItemWidth(-FLT_MIN);
		constexpr struct { Engine::ETimelineWarpMode Mode; const char* Key; } warpModes[] = {
			{ Engine::ETimelineWarpMode::None, "Engine::ETimelineWarpMode.None" },
			{ Engine::ETimelineWarpMode::Sections, "Engine::ETimelineWarpMode.Sections" },
			{ Engine::ETimelineWarpMode::CustomCurve, "Engine::ETimelineWarpMode.CustomCurve" }
		};
		const char* currentModeKey = warpModes[0].Key;
		for (const auto& entry : warpModes) if (entry.Mode == m_ClipTimingWarp.Mode) { currentModeKey = entry.Key; break; }
		if (ImGui::BeginCombo("##WarpModeCombo", LOCAL_CSTR(currentModeKey)))
		{
			for (const auto& entry : warpModes)
			{
				const bool isSel = (entry.Mode == m_ClipTimingWarp.Mode);
				if (ImGui::Selectable(LOCAL_CSTR(entry.Key), isSel) && !isSel)
				{
					m_ClipTimingWarp.Mode = entry.Mode;
					if (entry.Mode == Engine::ETimelineWarpMode::CustomCurve)
					{
						if (m_ClipTimingWarp.CustomCurve.IsEmpty())
							m_ClipTimingWarp.CustomCurve = Engine::FloatCurve::CreateLinear(0.0f, 1.0f);
						m_ShowPoseCurveInline = true;
					}
					changed = true;
				}
				if (isSel) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		EditorUI::PropertyRow("PROP_ALLOW_REVERSE");
		if (ImGui::Checkbox("##WarpAllowReverse", &m_ClipTimingWarp.AllowReverse))
		{
			Engine::NormalizeClipTimingWarp(m_ClipTimingWarp, GetPlaybackDuration(), GetSelectedClipLength());
			changed = true;
		}

		EditorUI::PropertyRow("Timeline.LinkNotifiesOnRetime");
		ImGui::Checkbox("##LinkNotifiesToggle", &m_LinkNotifiesOnRetime);

		EditorUI::EndPropertyTable();
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout pinToolbar;
	if (pinToolbar.Button("AddPinBtn", ICON_FA_PLUS, "Action.Timeline.AddTimingPin"))
		AddTimingPinOrKeyAtPlayhead();
	ImGui::BeginDisabled(m_ClipTimingWarp.Mode != Engine::ETimelineWarpMode::Sections || m_ClipTimingWarp.Pins.empty());
	if (pinToolbar.Button("BakeCurveBtn", ICON_FA_BEZIER_CURVE, "Action.Timeline.BakeTimingToCurve"))
		BakeClipTimingToCurve();
	ImGui::EndDisabled();
	ImGui::BeginDisabled(m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::None && m_ClipTimingWarp.Pins.empty());
	if (pinToolbar.Button("ResetTimingBtn", ICON_FA_ROTATE_LEFT, "Timeline.ResetClipTiming"))
	{
		m_ClipTimingWarp = {};
		m_ShowPoseCurveInline = false;
		m_SelectedPoseCurveKeyIndex = -1;
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
		changed = true;
	}
	ImGui::EndDisabled();

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections)
	{
		if (m_ClipTimingWarp.Pins.empty())
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Timeline.NoTimingPinsHint"));
		}
		else if (m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(m_ClipTimingWarp.Pins.size()))
		{
			const int pinIdx = m_Selection.ItemIndex;
			auto& pin = m_ClipTimingWarp.Pins[pinIdx];
			const float maxT = std::max(m_Duration, GetPlaybackDuration());
			const float rawClip = GetSelectedClipLength();
			const float maxC = rawClip > 0.0f ? rawClip : maxT;
			const float minPinC = (!m_ClipTimingWarp.AllowReverse && pinIdx > 0) ? m_ClipTimingWarp.Pins[pinIdx - 1].ClipTime : 0.0f;
			const float maxPinC = (!m_ClipTimingWarp.AllowReverse && pinIdx + 1 < static_cast<int>(m_ClipTimingWarp.Pins.size()))
				? m_ClipTimingWarp.Pins[pinIdx + 1].ClipTime : maxC;

			ImGui::TextUnformatted(LOCAL_FMT("Timeline.TimingPinIndex", pinIdx + 1).c_str());
			if (EditorUI::BeginPropertyTable("SelectedPinProps", EditorUI::InspectorPropertyTableStyle()))
			{
				EditorUI::PropertyRow("PROP_TIMELINE_TIME");
				ImGui::SetNextItemWidth(-FLT_MIN);
				float editedPinT = pin.TimelineTime;
				if (ImGui::DragFloat("##PinTimelineT", &editedPinT, 0.005f, 0.0f, maxT, "%.3fs"))
				{
					MoveTimingPinWithRipple(pinIdx, editedPinT);
					changed = true;
				}

				EditorUI::PropertyRow("PROP_CLIP_TIME");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::DragFloat("##PinClipT", &pin.ClipTime, 0.005f, minPinC, std::max(minPinC, maxPinC), "%.3fs", ImGuiSliderFlags_AlwaysClamp))
				{
					changed = true;
				}

				EditorUI::PropertyRow("PROP_EASING_TYPE");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (EditorUI::DrawEasingTypeCombo("##PinEaseCombo", pin.EaseToNext))
				{
					changed = true;
				}

				EditorUI::EndPropertyTable();
			}

			ImGui::Spacing();
			EditorUI::ToolbarLayout delBar;
			if (delBar.Button("DeleteSelectedPin", ICON_FA_TRASH, "Timeline.DeleteTimingPin"))
				DeleteSelected();
		}
		else
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Timeline.NoTimingPinsHint"));
		}
	}
	else if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve)
	{
		if (EditorUI::DrawCurveKeyDetailEditor("##PoseCustomCurveKeyDetail", m_ClipTimingWarp.CustomCurve, m_SelectedPoseCurveKeyIndex, 0.0f, 1.0f))
		{
			Engine::NormalizeClipTimingWarp(m_ClipTimingWarp, GetPlaybackDuration(), GetSelectedClipLength());
			changed = true;
		}
	}

	if (changed) m_IsDirty = true;
	ImGui::PopID();
}

void AnimationTimelinePanel::DrawCurveTrackInspector(int curveIdx, Engine::TimelineFloatCurveTrack& curveTrack)
{
	ImGui::PushID(curveIdx);
	bool changed = false;

	if (EditorUI::BeginPropertyTable("CurveTrackProps", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PROP_NAME");
		char nameBuf[128];
		strncpy_s(nameBuf, curveTrack.TrackName.c_str(), sizeof(nameBuf) - 1);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::InputText("##CurveTrackName", nameBuf, sizeof(nameBuf)))
		{
			curveTrack.TrackName = nameBuf;
			changed = true;
		}

		EditorUI::PropertyRow("PROP_IS_MUTED");
		if (ImGui::Checkbox("##CurveTrackMuted", &curveTrack.IsMuted)) changed = true;

		EditorUI::PropertyRow("PROP_CURVE_TARGET");
		ImGui::SetNextItemWidth(-FLT_MIN);
		constexpr struct { Engine::ETimelineCurveTarget Target; const char* Key; } targets[] = {
			{ Engine::ETimelineCurveTarget::PlaybackRate, "Engine::ETimelineCurveTarget.PlaybackRate" },
			{ Engine::ETimelineCurveTarget::AnimatorLayerWeight, "Engine::ETimelineCurveTarget.AnimatorLayerWeight" },
			{ Engine::ETimelineCurveTarget::MorphTargetWeight, "Engine::ETimelineCurveTarget.MorphTargetWeight" },
			{ Engine::ETimelineCurveTarget::CameraFOVOffset, "Engine::ETimelineCurveTarget.CameraFOVOffset" },
			{ Engine::ETimelineCurveTarget::CameraShakeScale, "Engine::ETimelineCurveTarget.CameraShakeScale" },
			{ Engine::ETimelineCurveTarget::MaterialScalar, "Engine::ETimelineCurveTarget.MaterialScalar" }
		};
		const char* currentTargetKey = targets[0].Key;
		for (const auto& entry : targets) if (entry.Target == curveTrack.Target) { currentTargetKey = entry.Key; break; }
		if (ImGui::BeginCombo("##CurveTargetCombo", LOCAL_CSTR(currentTargetKey)))
		{
			for (const auto& entry : targets)
			{
				const bool isSel = (entry.Target == curveTrack.Target);
				if (ImGui::Selectable(LOCAL_CSTR(entry.Key), isSel) && !isSel)
				{
					curveTrack.Target = entry.Target;
					changed = true;
				}
				if (isSel) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		const bool needsTargetName = (curveTrack.Target == Engine::ETimelineCurveTarget::AnimatorLayerWeight ||
			curveTrack.Target == Engine::ETimelineCurveTarget::MorphTargetWeight ||
			curveTrack.Target == Engine::ETimelineCurveTarget::MaterialScalar);
		if (needsTargetName)
		{
			EditorUI::PropertyRow("PROP_TARGET_NAME");
			char targetBuf[128];
			strncpy_s(targetBuf, curveTrack.TargetName.c_str(), sizeof(targetBuf) - 1);
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::InputTextWithHint("##CurveTargetName", LOCAL_CSTR("Timeline.TargetNameHint"), targetBuf, sizeof(targetBuf)))
			{
				curveTrack.TargetName = targetBuf;
				changed = true;
			}
		}

		EditorUI::EndPropertyTable();
	}

	ImGui::Spacing();
	EditorUI::ToolbarLayout presetBar;
	if (presetBar.Button("CurvePresetConst1", ICON_FA_BEZIER_CURVE, "Timeline.CurvePresetConstant1"))
	{
		curveTrack.Curve = Engine::FloatCurve::CreateConstant(1.0f);
		if (m_Duration > 0.01f) curveTrack.Curve.AddKey(m_Duration, 1.0f);
		m_Selection.ItemIndex = 0;
		changed = true;
	}
	if (presetBar.Button("CurvePresetSlowDip", ICON_FA_HOURGLASS_HALF, "Timeline.CurvePresetSlowMoDip"))
	{
		const float mid = std::max(0.1f, m_Duration * 0.45f);
		curveTrack.Curve = Engine::FloatCurve();
		curveTrack.Curve.AddKey(0.0f, 1.0f);
		curveTrack.Curve.AddKey(std::max(0.02f, mid - 0.08f), 1.0f);
		curveTrack.Curve.AddKey(mid, 0.15f);
		curveTrack.Curve.AddKey(std::min(m_Duration, mid + 0.14f), 1.25f);
		curveTrack.Curve.AddKey(m_Duration, 1.0f);
		m_Selection.ItemIndex = 2;
		SetCurveTrackExpanded(curveIdx, true);
		changed = true;
	}

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	int selectedKey = m_Selection.ItemIndex;
	if (EditorUI::DrawCurveKeyDetailEditor("##CurveTrackKeyDetail", curveTrack.Curve, selectedKey, 0.0f, std::max(m_Duration, 0.05f)))
	{
		m_Selection.ItemIndex = selectedKey;
		changed = true;
	}

	if (changed) m_IsDirty = true;

	ImGui::Spacing();
	EditorUI::ToolbarLayout actions;
	if (actions.Button("DeleteCurveTrackBtn", ICON_FA_TRASH, "EditorCommon.Delete"))
	{
		if (curveIdx < static_cast<int>(m_CurveTrackExpanded.size()))
			m_CurveTrackExpanded.erase(m_CurveTrackExpanded.begin() + curveIdx);
		m_CurveTracks.erase(m_CurveTracks.begin() + curveIdx);
		m_Selection = {};
		m_IsDirty = true;
	}

	ImGui::PopID();
}

