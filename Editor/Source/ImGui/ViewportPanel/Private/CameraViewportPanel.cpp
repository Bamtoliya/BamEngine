#pragma once

#include "CameraViewportPanel.h"
#include "EditorUI.h"
#include <cmath>
#include "EditorCameraController.h"
#include "IconsFontAwesome7.h"
#include "TransformComponent.h"
#include "EditorSettingsService.h"

#pragma region Constructor&Destructor
EResult CameraViewportPanel::OnInitialize(void* arg)
{
	CAST_DESC
	const EResult result = BaseViewportPanel::OnInitialize(static_cast<ViewportPanelDesc*>(desc));
	if (result != EResult::Success)
		return result;

	float defaultFov = 60.0f;
	float defaultSpeed = 100.0f;
	float defaultNear = 0.1f;
	float defaultFar = 1000.0f;
	if (EditorSettingsService::IsCreated())
	{
		const auto& prefs = EditorSettingsService::Get().GetPreferences();
		defaultFov = prefs.CameraFOV;
		defaultSpeed = prefs.CameraSpeed;
		if (EditorPreferences::IsValidClipPlanes(prefs.CameraNearPlane, prefs.CameraFarPlane))
		{
			defaultNear = prefs.CameraNearPlane;
			defaultFar = prefs.CameraFarPlane;
		}
	}

	Engine::CameraComponent cameraSettings{};
	cameraSettings.CameraType = desc->IsPerspective ? Engine::ECameraType::Perspective : Engine::ECameraType::Orthographic;
	cameraSettings.FOV = defaultFov;
	cameraSettings.NearPlane = defaultNear;
	cameraSettings.FarPlane = defaultFar;
	cameraSettings.AspectRatio = static_cast<f32>(desc->RenderTargetWidth) / static_cast<f32>(desc->RenderTargetHeight);
	cameraSettings.OrthographicSize = 10.0f;

	m_CameraController = EditorCameraController::Create(m_Name + L"_Camera", cameraSettings);
	if (m_CameraController)
		m_CameraController->SetCameraSpeed(defaultSpeed);
	m_OwnCamera = (m_CameraController != nullptr);
	return EResult::Success;
}

void CameraViewportPanel::Free()
{
	Safe_Release(m_CameraController);
	m_CameraController = nullptr;
	BaseViewportPanel::Free();
}
#pragma endregion

#pragma region Loop
void CameraViewportPanel::Update(f32 dt)
{
	if (!CalculateRenderResolution(m_PanelWidth, m_PanelHeight))
		return;

	if (m_Open && m_CameraController && m_Focused)
		m_CameraController->HandleInput(dt);

	if (m_CameraController && m_RenderHeight > 0)
	{
		m_CameraController->SetAspectRatio(static_cast<f32>(m_RenderWidth) / static_cast<f32>(m_RenderHeight));
		m_CameraController->RefreshMatrices();
	}

	m_ChannelFilter.SubmitChannelPreviewPass(m_SelectedRTName, m_DisplayRTName);
}

void CameraViewportPanel::Draw()
{
	BaseViewportPanel::Draw();
}
#pragma endregion

#pragma region Custom Draws
void CameraViewportPanel::DrawCustomViewport()
{
	DrawRenderTargetImage(m_DisplayRTName);
}

float CameraViewportPanel::GetCustomOptionsWidth() const
{
	const std::string cameraLabel = std::string(ICON_FA_CAMERA " ") + LOCAL("Viewport.CameraMenu");
	return BaseViewportPanel::GetCustomOptionsWidth() + MeasureOptionLabels({ cameraLabel.c_str() });
}

void CameraViewportPanel::DrawCustomOptions()
{
	DrawResolutionMenu();
	DrawRenderTargetMenu();
	DrawCameraMenu();
}
void CameraViewportPanel::DrawCameraMenu()
{
	if (!m_CameraController) return;
	auto* transform = m_CameraController->GetTransformComponent();
	auto* camera = m_CameraController->GetCameraComponent();
	if (!transform || !camera) return;

	const string menuTitle = string(ICON_FA_CAMERA " ") + LOCAL("Viewport.CameraMenu") + "###CameraMenu";
	if (ImGui::BeginMenu(menuTitle.c_str()))
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("Viewport.CameraTransform"));
		ImGui::Separator();

		// 1. Position 직접 수치 입력 및 드래그 (X, Y, Z)
		vec3 pos = transform->position;
		vec3 rot = transform->eulerRotation;
		constexpr ImGuiTableFlags CameraTransformFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
		if (EditorUI::BeginSettingsTable("CameraTransformFields", 2, CameraTransformFieldsFlags))
		{
			ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
			ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16.0f);
			EditorUI::PropertyRow("Viewport.CameraPosition");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat3("##CameraPosition", &pos.x, 0.5f))
			{
				if (transform->SetLocalPosition(pos))
					m_CameraController->RefreshMatrices();
			}

			// 2. Rotation 직접 수치 입력 (Pitch, Yaw, Roll)
			EditorUI::PropertyRow("Viewport.CameraRotation");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat3("##CameraRotation", &rot.x, 0.5f))
			{
				m_CameraController->SetControlRotation(rot);
			}
			EditorUI::EndSettingsTable();
		}

		ImGui::Spacing();
		ImGui::TextDisabled("%s", LOCAL_CSTR("Viewport.CameraOptics"));
		ImGui::Separator();

		// 3. FOV 또는 Orthographic Size 조절
		if (camera->CameraType == Engine::ECameraType::Perspective)
		{
			float fov = camera->FOV;
			constexpr ImGuiTableFlags CameraFovFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
			if (EditorUI::BeginSettingsTable("CameraFovFields", 2, CameraFovFieldsFlags))
			{
				ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
				ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16.0f);
				EditorUI::PropertyRow("Viewport.CameraFOV");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::SliderFloat("##CameraFOV", &fov, 10.0f, 140.0f))
				{
					camera->FOV = fov;
					m_CameraController->RefreshMatrices();
				}
				EditorUI::EndSettingsTable();
			}
		}
		else
		{
			float size = camera->OrthographicSize;
			constexpr ImGuiTableFlags CameraOrthoFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
			if (EditorUI::BeginSettingsTable("CameraOrthoFields", 2, CameraOrthoFieldsFlags))
			{
				ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
				ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16.0f);
				EditorUI::PropertyRow("Viewport.CameraOrthographicSize");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::DragFloat("##CameraOrthographicSize", &size, 0.25f, 0.1f, 10000.0f))
				{
					camera->OrthographicSize = size;
					m_CameraController->RefreshMatrices();
				}
				EditorUI::EndSettingsTable();
			}
			ImGui::MenuItem(LOCAL_LABEL("Viewport.PixelPerfectView").c_str(), nullptr, &m_PixelPerfectViewEnabled, IsOrthographic());
		}

		// Near·Far 거리 (m). Near가 작고 Far가 클수록 먼 곳의 깊이 정밀도가 낮아진다.
		constexpr auto clipFlags = ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic;
		float nearPlane = camera->NearPlane;
		float farPlane = camera->FarPlane;
		constexpr ImGuiTableFlags CameraClipFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
		if (EditorUI::BeginSettingsTable("CameraClipFields", 2, CameraClipFieldsFlags))
		{
			ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
			ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 16.0f);
			EditorUI::PropertyRow("Viewport.CameraNearPlane");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##CameraNearPlane", &nearPlane, 0.01f, EditorPreferences::MinCameraNearPlane,
				farPlane - EditorPreferences::MinCameraClipRange, "%.3f m", clipFlags))
				SetCameraClipPlanes(nearPlane, farPlane);
			ImGui::SetItemTooltip("%s", LOCAL_CSTR("Viewport.CameraClipHint"));
			EditorUI::PropertyRow("Viewport.CameraFarPlane");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##CameraFarPlane", &farPlane, std::max(1.0f, farPlane * 0.01f),
				camera->NearPlane + EditorPreferences::MinCameraClipRange, EditorPreferences::MaxCameraFarPlane, "%.1f m", clipFlags))
				SetCameraClipPlanes(camera->NearPlane, farPlane);
			ImGui::SetItemTooltip("%s", LOCAL_CSTR("Viewport.CameraClipHint"));

			// 4. 카메라 이동 속도 조절
			float speed = m_CameraController->GetCameraSpeed();
			EditorUI::PropertyRow("Viewport.CameraSpeed");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::SliderFloat("##CameraSpeed", &speed, 1.0f, 500.0f))
			{
				m_CameraController->SetCameraSpeed(speed);
			}
			EditorUI::EndSettingsTable();
		}

		ImGui::Spacing();
		ImGui::Separator();

		// 5. 빠른 이동 프리셋 버튼 (2D 직교 모드에서는 XY 평면 정면 시점 유지)
		if (EditorUI::TextButton("CameraResetOrigin", "Viewport.CameraResetOrigin"))
		{
			if (IsOrthographic())
			{
				if (transform->SetLocalPosition(vec3(0.0f, 0.0f, -10.0f)))
					m_CameraController->SetControlRotation(vec3(0.0f, 0.0f, 0.0f));
			}
			else if (transform->SetLocalPosition(vec3(0.0f, 5.0f, -10.0f)))
			{
				m_CameraController->SetControlRotation(vec3(15.0f, 0.0f, 0.0f));
			}
		}
		if (IsPerspective())
		{
			EditorUI::TextButtonOptions topViewOpt;
			topViewOpt.SameLine = true;
			if (EditorUI::TextButton("CameraTopView", "Viewport.CameraTopView", topViewOpt))
			{
				if (transform->SetLocalPosition(vec3(pos.x, 50.0f, pos.z)))
					m_CameraController->SetControlRotation(vec3(90.0f, 0.0f, 0.0f));
			}
		}
		ImGui::EndMenu();
	}
}
#pragma endregion

#pragma region Camera Management
bool CameraViewportPanel::IsPerspective() const
{
	return m_CameraController != nullptr && m_CameraController->IsPerspective();
}

bool CameraViewportPanel::IsOrthographic() const
{
	return m_CameraController != nullptr && m_CameraController->IsOrthographic();
}

void CameraViewportPanel::SetPerspective(bool perspective)
{
	if (m_CameraController != nullptr)
		m_CameraController->SetPerspective(perspective);
}

void CameraViewportPanel::SetOrthographic(bool orthographic)
{
	if (m_CameraController != nullptr)
		m_CameraController->SetOrthographic(orthographic);
}

void CameraViewportPanel::ApplyCameraPreferences(float speed, float fov)
{
	if (!m_CameraController) return;
	m_CameraController->SetCameraSpeed(speed);
	if (auto* camera = m_CameraController->GetCameraComponent())
	{
		camera->FOV = fov;
		if (camera->CameraType == Engine::ECameraType::Perspective)
			m_CameraController->RefreshMatrices();
	}
}

bool CameraViewportPanel::SetCameraClipPlanes(float nearPlane, float farPlane)
{
	auto* camera = m_CameraController ? m_CameraController->GetCameraComponent() : nullptr;
	if (!camera) return true;
	if (!EditorPreferences::IsValidClipPlanes(nearPlane, farPlane)) return false;

	const float previousNear = camera->NearPlane;
	const float previousFar = camera->FarPlane;
	camera->NearPlane = nearPlane;
	camera->FarPlane = farPlane;
	camera->InvalidateCache();
	m_CameraController->RefreshMatrices();
	if (m_CameraController->GetCameraBuffer()) return true;

	camera->NearPlane = previousNear;
	camera->FarPlane = previousFar;
	camera->InvalidateCache();
	m_CameraController->RefreshMatrices();
	return false;
}
#pragma endregion

#pragma region Dimension 
float CameraViewportPanel::GetProjectionButtonsWidth() const
{
	const float width = std::max(EditorUI::GetIconButtonSize("2D", true).x, EditorUI::GetIconButtonSize("3D", true).x);
	return std::ceil(width) * 2.0f;
}

void CameraViewportPanel::DrawProjectionButtons()
{
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
	EditorUI::IconButtonOptions options;
	options.Compact = true;
	options.Size.x = GetProjectionButtonsWidth() * 0.5f;
	options.Active = IsOrthographic();
	if (EditorUI::IconButton("View2D", "2D", "Viewport.Orthographic", options)) RequestProjectionMode(false);
	options.SameLine = true;
	options.Active = IsPerspective();
	if (EditorUI::IconButton("View3D", "3D", "Viewport.Perspective", options)) RequestProjectionMode(true);
	ImGui::PopStyleVar(2);
}
void CameraViewportPanel::RestoreViewportState(const ViewportWorkspace& state)
{
	BaseViewportPanel::RestoreViewportState(state);

	if (!state.HasCamera || !m_CameraController)
		return;

	auto* transform = m_CameraController->GetTransformComponent();
	auto* camera = m_CameraController->GetCameraComponent();

	if (!transform || !camera)
		return;

	const auto finite = [](const std::array<float, 3>& values)
		{
			return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
		};

	if (!finite(state.CameraPosition) || !finite(state.CameraRotation) ||
		!std::isfinite(state.FOV) || state.FOV <= 0.0f || state.FOV >= 180.0f ||
		!std::isfinite(state.OrthographicSize) || state.OrthographicSize <= 0.0f ||
		!std::isfinite(state.CameraSpeed) || state.CameraSpeed < 1.0f)
	{
		EDITOR_LOG_WARN("Invalid editor camera state: {}", Engine::Unicode::WideToUtf8(m_Name));
		return;
	}

	const auto previousTransform = *transform;
	const auto previousCamera = *camera;
	const float previousSpeed = m_CameraController->GetCameraSpeed();

	auto candidate = previousTransform;
	const vec3 position(state.CameraPosition[0], state.CameraPosition[1], state.CameraPosition[2]);
	const vec3 rotation(state.CameraRotation[0], state.CameraRotation[1], state.CameraRotation[2]);

	if (!candidate.SetLocalPosition(position) || !candidate.SetEulerRotation(rotation))
	{
		EDITOR_LOG_WARN("Editor camera transform restore failed: {}", Engine::Unicode::WideToUtf8(m_Name));
		return;
	}

	*transform = candidate;
	camera->CameraType = state.Perspective ? Engine::ECameraType::Perspective : Engine::ECameraType::Orthographic;
	camera->FOV = state.FOV;
	camera->OrthographicSize = state.OrthographicSize;
	if (EditorPreferences::IsValidClipPlanes(state.NearPlane, state.FarPlane))
	{
		camera->NearPlane = state.NearPlane;
		camera->FarPlane = state.FarPlane;
	}

	m_CameraController->SetCameraSpeed(state.CameraSpeed);
	m_CameraController->SyncControlRotationFromTransform();
	m_CameraController->RefreshMatrices();

	if (!m_CameraController->GetCameraBuffer())
	{
		*transform = previousTransform;
		*camera = previousCamera;

		m_CameraController->SetCameraSpeed(previousSpeed);
		m_CameraController->SyncControlRotationFromTransform();
		m_CameraController->RefreshMatrices();

		EDITOR_LOG_WARN("Editor camera matrices could not be restored: {}", Engine::Unicode::WideToUtf8(m_Name));
	}
}

ViewportWorkspace CameraViewportPanel::CaptureViewportState() const
{
	auto state = BaseViewportPanel::CaptureViewportState();

	if (!m_CameraController)
		return state;

	const auto* transform = m_CameraController->GetTransformComponent();
	const auto* camera = m_CameraController->GetCameraComponent();

	if (!transform || !camera)
		return state;

	state.HasCamera = true;
	state.CameraPosition = { transform->position.x, transform->position.y, transform->position.z };
	state.CameraRotation = { transform->eulerRotation.x, transform->eulerRotation.y, transform->eulerRotation.z };
	state.Perspective = camera->CameraType == Engine::ECameraType::Perspective;
	state.FOV = camera->FOV;
	state.OrthographicSize = camera->OrthographicSize;
	state.CameraSpeed = m_CameraController->GetCameraSpeed();
	state.NearPlane = camera->NearPlane;
	state.FarPlane = camera->FarPlane;

	return state;
}
#pragma endregion