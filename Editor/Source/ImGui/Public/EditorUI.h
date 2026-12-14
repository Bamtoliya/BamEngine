#pragma once

#include <imgui.h>
#include <string>

namespace EditorUI
{
    struct DialogAction
    {
        const char* LabelKey;
        bool Enabled = true;
        bool Destructive = false;
    };

    struct DialogButtonBarOptions
    {
        int CancelIndex = 0; // -1이면 Escape로 선택하지 않는다.
    };

    // 현재 가용 폭에서 줄바꿈을 포함한 버튼 바 높이. 본문 높이 예약에 사용한다.
    float GetDialogButtonBarHeight(const DialogAction* actions, int count);

    // 첫 항목은 취소, 마지막은 기본 확인이다. 반환값은 선택 번호 또는 -1이며 실제 처리는 호출자가 담당한다.
    int DialogButtonBar(const char* id, const DialogAction* actions, int count, const DialogButtonBarOptions& options = {});

    struct IconButtonOptions
    {
        bool Enabled = true;
        bool Active = false;
        bool SameLine = false;
        bool Compact = false; // 표/리스트 행의 작은 버튼.
        bool NoWrap = false;  // 가용 폭 부족 시 자동 개행(NewLine)을 강제 비활성화
        ImVec2 Size = ImVec2(0.0f, 0.0f); // 고정 영역에서 사용할 최소 크기. 아이콘/패딩보다 작아지지 않는다.
        const char* ShortcutHint = nullptr;
    };

    ImVec2 GetIconButtonSize(const char* icon, bool compact = false);
    // 동일한 크기의 아이콘 슬롯을 가용 폭에 맞춰 배치할 때의 전체 크기.
    ImVec2 MeasureIconGrid(ImVec2 buttonSize, int count, float availableWidth);
    bool SmallIconButton(const char* id, const char* icon, const char* tooltipKey, bool enabled = true);
    // 직전 항목 뒤에 필요한 폭이 남아 있을 때만 같은 줄로 이동한다.
    void SameLineIfFits(float width);
    // reservedWidth includes the spacing before and between trailing items.
    float GetLeadingItemWidth(float reservedWidth);
    bool IconButton(const char* id, const char* icon, const char* tooltipKey, const IconButtonOptions& options = {});

    enum class EButtonStyle
    {
        Default,
        Primary,
        Danger
    };

    struct TextButtonOptions
    {
        const char* Icon = nullptr;          // 선택적 선행 아이콘 (예: ICON_FA_PLUS)
        const char* TooltipKey = nullptr;    // 호버 시 표시할 로캘 툴팁 키
        const char* TooltipText = nullptr;   // 이미 번역/포맷된 툴팁 문자열 (TooltipKey보다 우선)
        const char* ShortcutHint = nullptr;  // 툴팁에 함께 표시할 단축키 힌트
        bool Enabled = true;
        bool Active = false;                 // 활성 토글 상태 강조
        bool SameLine = false;               // 직전 항목 뒤에 공간이 남으면 SameLineIfFits 적용
        bool FullWidth = false;              // 가용 너비를 채움 (-FLT_MIN 대체)
        float MinWidth = 0.0f;               // 최소 너비 (텍스트 + 패딩보다 작아지지 않음)
        float MaxWidth = 0.0f;               // 최대 너비 (0 이하면 가용 너비 사용)
        float Height = 0.0f;                 // 0 이하면 일반 IconButton/GetFrameHeight()와 통일
        EButtonStyle Style = EButtonStyle::Default;
    };

    // 이미 번역된 표시 문자열 기준 크기 계산.
    ImVec2 GetTextButtonSize(const char* text, const TextButtonOptions& options = {});
    // 로캘 키(labelKey)를 번역해 표시하는 공통 텍스트 버튼.
    bool TextButton(const char* id, const char* labelKey, const TextButtonOptions& options = {});
    // 이미 번역되었거나 동적으로 조합된 문자열(text)을 표시하는 공통 텍스트 버튼.
    bool TextButtonRaw(const char* id, const char* text, const TextButtonOptions& options = {});

    // Draw 호출마다 지역 객체로 만든다. 입력 상태나 실행 핸들러를 보관하지 않는다.
    class ToolbarLayout
    {
    public:
        bool Icon(const char* id, const char* icon, const char* tooltipKey, const IconButtonOptions& options = {});
        bool Button(const char* id, const char* icon, const char* labelKey);
        void SetNextItemWidth(float preferredWidth);
        void Text(const char* text, bool disabled = true);

    private:
        bool m_HasItem = false;
    };

    struct SearchBarOptions
    {
        float Width = 0.0f; // 전체 너비. 0 이하면 가용 너비를 사용한다.
        bool FocusOnDraw = false;
    };

    struct SearchBarResult
    {
        bool Changed = false;
        bool Submitted = false;
        bool Cleared = false;
    };

    SearchBarResult DrawSearchBar(const char* id, char* buffer, size_t bufferSize,
        const char* hintKey = "EditorCommon.Search", const SearchBarOptions& options = {});

    // 버퍼는 호출자가 소유한다. 내용 변경 시 true를 반환하며 필터 갱신은 호출자가 담당한다.
    bool SearchBar(const char* id, char* buffer, size_t bufferSize, const char* hintKey = "EditorCommon.Search");

    // 남은 영역 중앙에 로캘 안내를 표시한다. 좁은 폭에서는 문구를 줄바꿈한다.
    void EmptyState(const char* messageKey);

    // 회전하는 원형 로딩 스피너를 그린다. color가 0이면 테마 강조색을 사용한다.
    void LoadingSpinner(const char* id, float radius = 8.0f, float thickness = 2.5f, ImU32 color = 0);

    struct TableStyle
    {
        float PaddingXInFontUnits = 0.6f;
        float PaddingYInFontUnits = 0.4f;
        bool Resizable = true;
    };

    struct PropertyTableStyle : TableStyle
    {
        float LabelWidth = 180.0f;
    };

    // 열 구성은 호출자가 결정한다. 성공한 경우에만 EndSettingsTable을 호출한다.
    bool BeginSettingsTable(const char* id, int columns, ImGuiTableFlags flags, const TableStyle& style = {});
    void EndSettingsTable();

    // true를 반환했을 때만 내용을 그리고 EndPropertyTable을 호출한다.
    bool BeginPropertyTable(const char* id, const PropertyTableStyle& style = {});
    void EndPropertyTable();

    // 새 행의 첫 번째 열에 라벨을 그리고 두 번째 열로 이동한다.
    void PropertyRow(const char* labelKey);

    // 새 행을 시작하고 라벨 열에 번역된 텍스트를 그린다. 잘리면 '...'으로 축약하고 호버 시 전체 이름과 detail을 툴팁으로 보여준다.
    void PropertyLabel(const char* text, const char* detail = nullptr, float reservedRightWidth = 0.0f);

    // UTF-8 안전하게 maxWidth 안에 맞도록 '...'으로 축약한 문자열을 반환한다.
    std::string EllipsizeText(const char* text, float maxWidth, bool* outClipped = nullptr);

    // 가용 폭을 넘는 텍스트를 UTF-8 안전하게 '...'으로 축약해 표시하고, 잘린 경우 호버 시 전체 텍스트를 툴팁으로 보여준다.
    void TextEllipsis(const char* text, float maxWidth = 0.0f, const char* tooltipDetail = nullptr);
    void TextEllipsisDisabled(const char* text, float maxWidth = 0.0f, const char* tooltipDetail = nullptr);
    void TextEllipsisColored(const ImVec4& color, const char* text, float maxWidth = 0.0f, const char* tooltipDetail = nullptr);

    // 가용 폭에 맞춰 자동 줄바꿈되는 비활성/색상 안내 문구 (가로 스크롤 방지).
    void TextWrappedDisabled(const char* text);
    void TextWrappedColored(const ImVec4& color, const char* text);

    // 주어진 사각형 정중앙에 글리프의 실제 잉크 경계(X0..X1, Y0..Y1) 기준으로 아이콘/문자열을 그린다.
    void DrawCenteredGlyph(ImDrawList* drawList, const ImVec2& rectMin, const ImVec2& rectMax,
        const char* text, ImU32 color, float fontSize = 0.0f);

    // 드래그 선택 및 Ctrl+C 복사가 가능한 읽기 전용 텍스트 필드. 내용이 잘리면 호버 시 전체 텍스트를 툴팁으로 보여준다.
    void ReadOnlyTextField(const char* id, const char* text, float width = -FLT_MIN);

    // 같은 행의 값 열로 이동한다.
    void PropertyValue();

    // 인스펙터 계열(리플렉션·리소스 편집기) 속성 표의 공통 스타일. 라벨 폭과 여백을 글꼴 크기에 맞춘다.
    PropertyTableStyle InspectorPropertyTableStyle();
}
