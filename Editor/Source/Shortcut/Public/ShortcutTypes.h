#pragma once

#include "Editor_Includes.h"
#include "ShortcutChord.h"

BEGIN(Editor)

enum class EShortcutContext : uint8
{
    Global,         // 에디터 전역 (텍스트 입력 중이 아닐 때)
    Viewport,       // 3D/2D 뷰포트 패널 활성 시
    GraphEditor,    // 비주얼 스크립트 그래프 에디터 활성 시
    AnimatorGraph,  // 애니메이터 상태 머신 에디터 활성 시
    Hierarchy,      // 씬 하이어라키 패널 활성 시
    AnimationTimeline, // 애니메이션 타임라인 패널 활성 시
    PrefabEditor,
    PluginResource,
    ContentBrowser,
    UIViewport,
    ParticleTimeline,
    CompositeTimeline,
    ModelEditor,
    MaterialEditor,
    SpriteEditor,
    TerrainLayerEditor, // 지형 레이어 에셋 편집기 활성 시
    PhysicsMaterialEditor, // 물리 재질 에셋 편집기 활성 시
    NodeGraph,      // 노드 그래프 편집기(GraphEditor·MaterialEditor·AnimatorGraph·AIGraphEditor) 공용 상위 문맥. 패널이 직접 보고하지 않는다.
    AIGraphEditor,  // AI 상태 머신·Behavior Tree 그래프 편집기 활성 시
    FoliageTypeEditor, // 식생 타입 에셋 편집기 활성 시
    Terminal,       // 내장 ConPTY 터미널 패널 활성 시 (전역 단축키 격리)
    Count
};

// 지역 문맥에서 찾지 못한 단축키를 이어서 찾을 상위 문맥. Global이면 지역 검사를 끝내고 전역 검사로 넘어간다.
inline EShortcutContext GetParentContext(EShortcutContext context)
{
    switch (context)
    {
    case EShortcutContext::GraphEditor:
    case EShortcutContext::MaterialEditor:
    case EShortcutContext::AnimatorGraph:
    case EShortcutContext::AIGraphEditor:
        return EShortcutContext::NodeGraph;
    default:
        return EShortcutContext::Global;
    }
}

struct EditorAction
{
    std::string Id;               // 고유 식별자 (예: "Edit.Undo")
    std::string DisplayNameKey;   // 로캘 키 (예: "Action_Edit_Undo")
    std::string CategoryKey;      // 카테고리 로캘 키 (예: "Category_Edit")
    EShortcutContext Context = EShortcutContext::Global;
    ShortcutChord DefaultChord;   // 기본 단축키
    std::function<void()> ExecuteHandler;
    std::function<bool()> CanExecute; // 실행 가능 여부 (미지정 시 항상 true)
    bool AllowRepeat = false;
    bool WhileHeld = false;
    std::wstring PanelScope;
    bool AllowInModalPreview = false; // 모달 팝업 안의 프리뷰 뷰포트가 대상일 때도 실행 허용
    bool AllowInTerminal = false;     // 터미널 포커스(EShortcutContext::Terminal) 중에도 전역 실행 허용
};

END
