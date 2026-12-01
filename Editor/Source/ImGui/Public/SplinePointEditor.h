#pragma once

#include "Editor_Includes.h"
#include "CameraBuffer.h"
#include "SplineComponent.h"
#include <imgui.h>
#include <span>
#include <vector>

BEGIN(Editor)

// 스플라인을 일정 개수의 선분으로 샘플링한다(로컬 좌표). 선분 수는 maxSegments 이하이며 점이 2개 미만이거나 평가에 실패하면 false.
bool SampleSplinePolyline(std::span<const Engine::SplinePoint> points, bool closed, size_t maxSegments, std::vector<Engine::vec3>& out);

struct SplinePointEditResult
{
	bool Changed = false;
	bool DragStarted = false;
	bool DragEnded = false;
	bool Using = false;
};

// 뷰포트 위에 스플라인 곡선과 제어점을 그리고, 제어점 선택과 이동 기즈모 편집을 처리한다.
// 씬·엔티티·이력에 의존하지 않는다. Undo는 호출하는 쪽이 Changed/DragEnded로 자기 이력에 연결한다.
// Changed가 true인 프레임에 points가 이미 수정돼 있으므로, 편집 전 상태가 필요하면 Draw를 부르기 전에 저장해 둔다.
class SplinePointEditor
{
public:
	// localToWorld: 제어점 로컬 좌표를 월드로 보내는 행렬. allowInput: 이 프레임에 선택·기즈모 입력을 받을지(뷰포트에 마우스가 있을 때).
	SplinePointEditResult Draw(const char* gizmoId, std::vector<Engine::SplinePoint>& points, bool closed,
		const Engine::mat4& localToWorld, const CameraBuffer& camera, const ImVec2& screenOrigin, const ImVec2& size,
		bool orthographic, bool allowInput);

	void ResetSelection() { m_SelectedIndex = -1; m_WasUsing = false; }
	[[nodiscard]] int GetSelectedIndex() const { return m_SelectedIndex; }

private:
	int m_SelectedIndex = -1;
	bool m_WasUsing = false;
};

END
