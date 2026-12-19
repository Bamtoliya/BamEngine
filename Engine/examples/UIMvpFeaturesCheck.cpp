#include "UIDataBinding.h"
#include "UIVirtualizedList.h"
#include "UITheme.h"
#include "UIRichText.h"
#include "RuntimeSettings.h"
#include "ConfigManager.h"
#include "ReflectionRegistry.h"
#include "UITextComponent.h"
#include "UIWidgetComponents.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

namespace
{
    using namespace Engine;

    int Fail(const char* message)
    {
        std::cerr << "[UIMvpFeaturesCheck] " << message << '\n';
        return 1;
    }

    bool ApproxEqual(float a, float b, float eps = 1.0e-4f) noexcept
    {
        return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
    }

    bool ApproxColor(const glm::vec4& a, const glm::vec4& b, float eps = 1.0e-3f) noexcept
    {
        return ApproxEqual(a.r, b.r, eps) && ApproxEqual(a.g, b.g, eps) &&
            ApproxEqual(a.b, b.b, eps) && ApproxEqual(a.a, b.a, eps);
    }

    int CheckDataBinding()
    {
        entt::registry world;
        const entt::entity source = world.create();
        const entt::entity textTarget = world.create();
        const entt::entity progressTarget = world.create();

        auto& slider = world.emplace<UISliderComponent>(source);
        slider.minimum = 0.0f;
        slider.maximum = 100.0f;
        slider.value = 42.5f;

        auto& textComp = world.emplace<UITextComponent>(textTarget);
        auto& progressComp = world.emplace<UIProgressBarComponent>(progressTarget);
        progressComp.minimum = 0.0f;
        progressComp.maximum = 100.0f;
        progressComp.value = 0.0f;

        UIDataBindingRegistry bindings;

        // 1. Reflection 경로 기반 바인딩 (UISliderComponent.value -> UIProgressBarComponent.value)
        UIBindingDescriptor reflDesc;
        reflDesc.sourceEntity = source;
        reflDesc.sourcePropertyPath = "UISliderComponent.value";
        reflDesc.targetEntity = progressTarget;
        reflDesc.targetProperty = EUIBindingTargetProperty::ProgressValue;
        const auto reflId = bindings.Bind(std::move(reflDesc));
        if (reflId == UIDataBindingRegistry::InvalidBindingId)
            return Fail("Failed to bind reflection property path.");

        // 2. Getter 콜백 + 포맷터 기반 바인딩 (UITextComponent.text)
        int hp = 75;
        UIBindingDescriptor getterDesc;
        getterDesc.sourceEntity = source;
        getterDesc.getter = [&](const entt::registry&, entt::entity) -> std::optional<UIBindingValue> {
            return UIBindingValue{ static_cast<std::int64_t>(hp) };
        };
        getterDesc.targetEntity = textTarget;
        getterDesc.targetProperty = EUIBindingTargetProperty::Text;
        getterDesc.formatter = [](const UIBindingValue& v) -> std::string {
            return "HP: " + FormatUIBindingValue(v);
        };
        const auto getterId = bindings.Bind(std::move(getterDesc));
        if (getterId == UIDataBindingRegistry::InvalidBindingId)
            return Fail("Failed to bind getter callback.");

        // 최초 평가: 두 바인딩 모두 반영
        const auto firstStats = bindings.Evaluate(world);
        if (firstStats.updatedCount != 2 || !ApproxEqual(progressComp.value, 42.5f) || textComp.text != "HP: 75")
            return Fail("Initial OneWay binding evaluation failed.");
        if (bindings.GetWriteCount(reflId) != 1 || bindings.GetWriteCount(getterId) != 1)
            return Fail("Initial binding write count mismatch.");

        // 값 미변경 시 타깃 쓰기 스킵
        const auto unchangedStats = bindings.Evaluate(world);
        if (unchangedStats.updatedCount != 0 || unchangedStats.skippedUnchangedCount != 2)
            return Fail("Unchanged values should skip target writes.");
        if (bindings.GetWriteCount(reflId) != 1 || bindings.GetWriteCount(getterId) != 1)
            return Fail("Write count incremented despite unchanged values.");

        // 값 변경 시 해당 바인딩만 갱신
        hp = 90;
        slider.value = 80.0f;
        const auto changedStats = bindings.Evaluate(world);
        if (changedStats.updatedCount != 2 || !ApproxEqual(progressComp.value, 80.0f) || textComp.text != "HP: 90")
            return Fail("Updated source values did not propagate.");

        // 소스 엔티티 삭제 시 크래시 없이 자동 해제
        world.destroy(source);
        const auto prunedStats = bindings.Evaluate(world);
        if (prunedStats.prunedInvalidCount != 2 || bindings.GetBindingCount() != 0)
            return Fail("Destroyed source entity bindings were not safely pruned.");

        // PIE 종료 시나리오: Clear()
        bindings.Clear();
        if (bindings.GetBindingCount() != 0)
            return Fail("Clear() failed to empty bindings.");

        return 0;
    }

    int CheckVirtualizedList()
    {
        UIVirtualizedList list;
        list.SetItemCount(10000);
        list.SetViewportHeight(300.0f);
        list.SetItemHeight(30.0f);
        list.SetOverscanCount(2);
        list.SetScrollOffset(0.0f);
        list.SetSelectedIndex(500);
        list.SetFocusedIndex(501);

        std::size_t bindCallbackCount = 0;
        const auto initialRange = list.UpdateSlots([&](const UIVirtualizedSlot&) { ++bindCallbackCount; });

        if (initialRange.firstVisible != 0 || initialRange.lastVisible != 10)
            return Fail("Initial visible range for 10,000 items is incorrect.");
        if (initialRange.firstRender != 0 || initialRange.lastRender != 12)
            return Fail("Initial render range with overscan is incorrect.");

        const std::size_t fixedPoolSize = list.GetSlots().size();
        if (fixedPoolSize == 0 || fixedPoolSize > 20)
            return Fail("Slot pool size must stay bounded regardless of 10,000 item count.");
        if (bindCallbackCount != 12 || list.GetActiveSlotCount() != 12)
            return Fail("Initial bound slot count mismatch.");

        // 500번 항목 위치로 스크롤하여 슬롯 재활용 및 선택/포커스 유지 검증
        list.SetScrollOffset(500.0f * 30.0f);
        const auto midRange = list.UpdateSlots([&](const UIVirtualizedSlot&) { ++bindCallbackCount; });
        if (midRange.firstVisible != 500 || midRange.lastVisible != 510)
            return Fail("Scrolled visible range at offset 15000 is incorrect.");
        if (midRange.firstRender != 498 || midRange.lastRender != 512)
            return Fail("Scrolled render range with overscan is incorrect.");
        if (list.GetSlots().size() != fixedPoolSize)
            return Fail("Slot pool grew unexpectedly after scrolling.");

        const auto* selectedSlot = list.FindSlotForDataIndex(500);
        const auto* focusedSlot = list.FindSlotForDataIndex(501);
        if (!selectedSlot || !selectedSlot->selected || selectedSlot->focused)
            return Fail("Selected slot state mismatch after scrolling.");
        if (!focusedSlot || !focusedSlot->focused || focusedSlot->selected)
            return Fail("Focused slot state mismatch after scrolling.");
        if (selectedSlot->recycleCount < 2)
            return Fail("Expected slot recycling count >= 2 after large scroll jump.");

        // 끝까지 스크롤해도 범위 클램프 및 선택/포커스 안정 유지
        list.SetScrollOffset(999999.0f);
        const auto endRange = list.UpdateSlots();
        if (endRange.lastVisible != 10000 || list.GetSelectedIndex() != 500 || list.GetFocusedIndex() != 501)
            return Fail("End-of-list scroll clamp or selection stability failed.");

        // 앞쪽 항목 삽입 시 selected/focused 인덱스 안정 시프트
        list.NotifyItemsInserted(100, 10);
        if (list.GetSelectedIndex() != 510 || list.GetFocusedIndex() != 511 || list.GetItemCount() != 10010)
            return Fail("NotifyItemsInserted did not shift selected/focused indices stably.");

        return 0;
    }

    int CheckTheme()
    {
        UITheme theme;
        const std::uint64_t v0 = theme.GetVersion();

        const glm::vec4 defaultColor{ 0.1f, 0.1f, 0.1f, 1.0f };
        const glm::vec4 tokenColor{ 0.2f, 0.4f, 0.8f, 1.0f };
        const glm::vec4 baseStyleColor{ 0.3f, 0.6f, 0.3f, 1.0f };
        const glm::vec4 childStyleColor{ 0.9f, 0.5f, 0.1f, 1.0f };
        const glm::vec4 localColor{ 1.0f, 0.0f, 0.5f, 1.0f };

        // 1. Default
        if (!ApproxColor(theme.ResolveColor("bg", {}, nullptr, defaultColor), defaultColor))
            return Fail("Theme default fallback failed.");

        // 2. Theme Token
        theme.SetColorToken("bg", tokenColor);
        theme.SetFloatToken("radius", 6.0f);
        theme.SetFontSizeToken("body.size", 18.0f);
        if (theme.GetVersion() <= v0)
            return Fail("Theme version did not increment on token updates.");
        if (!ApproxColor(theme.ResolveColor("bg", {}, nullptr, defaultColor), tokenColor))
            return Fail("Theme token resolution failed.");
        if (!ApproxEqual(theme.ResolveFloat("radius"), 6.0f))
            return Fail("Theme float token resolution failed.");
        if (!ApproxEqual(theme.ResolveFontSize("body.size", {}, nullptr, 14.0f, 1.5f), 27.0f))
            return Fail("Theme font size resolution with accessibility scale failed.");

        // 3. Style 상속 (BaseStyle -> ChildStyle)
        UIStyle baseStyle;
        baseStyle.name = "Button";
        baseStyle.properties["bg"] = UIThemeValue::MakeColor(baseStyleColor);
        baseStyle.properties["padding"] = UIThemeValue::MakeFloat(8.0f);
        theme.RegisterStyle(baseStyle);

        UIStyle childStyle;
        childStyle.name = "PrimaryButton";
        childStyle.parentStyleName = "Button";
        childStyle.properties["bg"] = UIThemeValue::MakeColor(childStyleColor);
        theme.RegisterStyle(childStyle);

        if (!ApproxColor(theme.ResolveColor("bg", "Button", nullptr, defaultColor), baseStyleColor))
            return Fail("Base style resolution failed.");
        if (!ApproxColor(theme.ResolveColor("bg", "PrimaryButton", nullptr, defaultColor), childStyleColor))
            return Fail("Child style override failed.");
        if (!ApproxEqual(theme.ResolveFloat("padding", "PrimaryButton"), 8.0f))
            return Fail("Inherited parent style property resolution failed.");

        // 4. Local Override > Style > Theme Token > Default
        UIStyleLocalOverrides local;
        local.SetColor("bg", localColor);
        if (!ApproxColor(theme.ResolveColor("bg", "PrimaryButton", &local, defaultColor), localColor))
            return Fail("Local override priority failed.");

        // 5. 순환 상속 안전성
        UIStyle cycleA;
        cycleA.name = "CycleA";
        cycleA.parentStyleName = "CycleB";
        UIStyle cycleB;
        cycleB.name = "CycleB";
        cycleB.parentStyleName = "CycleA";
        theme.RegisterStyle(cycleA);
        theme.RegisterStyle(cycleB);
        if (!ApproxColor(theme.ResolveColor("missing", "CycleA", nullptr, defaultColor), defaultColor))
            return Fail("Cyclic style inheritance did not safely fall back to default.");

        // 6. Hot-Reload 버전 증가 확인
        const std::uint64_t beforeReload = theme.GetVersion();
        UITheme replacement;
        replacement.SetColorToken("bg", glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
        theme.ApplyHotReload(replacement);
        if (theme.GetVersion() <= beforeReload ||
            !ApproxColor(theme.ResolveColor("bg"), glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)))
            return Fail("Theme hot-reload failed.");

        return 0;
    }

    int CheckRichText()
    {
        const glm::vec4 white{ 1.0f, 1.0f, 1.0f, 1.0f };
        const glm::vec4 red{ 1.0f, 0.0f, 0.0f, 1.0f };

        // 1. 정상 마크업
        const auto normal = UIRichTextParser::Parse("HP: <color=#FF0000><b>100</b></color> <icon=heart/>", white);
        if (normal.hadFallback || normal.spans.size() != 4)
            return Fail("Normal rich text parse span count or fallback flag mismatch.");
        if (normal.spans[0].text != "HP: " || normal.spans[0].bold || !ApproxColor(normal.spans[0].color, white))
            return Fail("Rich text span[0] mismatch.");
        if (normal.spans[1].text != "100" || !normal.spans[1].bold || !ApproxColor(normal.spans[1].color, red))
            return Fail("Rich text span[1] color/bold mismatch.");
        if (normal.spans[2].text != " " || normal.spans[2].bold || !ApproxColor(normal.spans[2].color, white))
            return Fail("Rich text span[2] mismatch.");
        if (!normal.spans[3].isIcon || normal.spans[3].iconName != "heart")
            return Fail("Rich text icon span mismatch.");

        // 2. 이스케이프
        const auto escaped = UIRichTextParser::Parse(R"(\<color=#FF0000\>literal\</color\>)", white);
        if (escaped.hadFallback || escaped.spans.size() != 1 ||
            escaped.spans[0].text != "<color=#FF0000>literal</color>")
            return Fail("Rich text escape handling mismatch.");

        // 3. 잘못된 태그/미닫힘 태그 폴백 (크래시 금지 + literal 보존)
        const auto malformed = UIRichTextParser::Parse("<color=#ZZZZ>bad</color> <unknown>x</unknown> <unclosed", white);
        if (!malformed.hadFallback || malformed.spans.empty())
            return Fail("Malformed rich text should trigger literal fallback.");
        if (UIRichTextParser::StripMarkup("<color=#ZZZZ>bad</color> <unknown>x</unknown> <unclosed") !=
            "<color=#ZZZZ>bad</color> <unknown>x</unknown> <unclosed")
            return Fail("Malformed rich text did not preserve literal text.");

        return 0;
    }

    int CheckAccessibilitySettings()
    {
        RuntimeSettings defaults{};
        if (!defaults.HasValidValues() ||
            !ApproxEqual(defaults.AccessibilityTextScale, 1.0f) ||
            defaults.AccessibilityHighContrast ||
            defaults.AccessibilityReducedMotion ||
            !defaults.AccessibilitySubtitles)
            return Fail("RuntimeSettings accessibility defaults mismatch.");

        if (!HasFlag(ERuntimeSettingField::All, ERuntimeSettingField::Accessibility))
            return Fail("ERuntimeSettingField::All must include Accessibility.");

        // 유효성 검사 및 클램프
        RuntimeSettings invalid = defaults;
        invalid.AccessibilityTextScale = 0.5f;
        if (!HasFlag(invalid.ValidateFields(), ERuntimeSettingField::Accessibility) || invalid.HasValidValues())
            return Fail("Out-of-range low AccessibilityTextScale was not flagged.");
        invalid.ClampAccessibility();
        if (!ApproxEqual(invalid.AccessibilityTextScale, RuntimeSettings::MinAccessibilityTextScale))
            return Fail("Low AccessibilityTextScale clamp failed.");

        invalid.AccessibilityTextScale = 3.5f;
        if (!HasFlag(invalid.ValidateFields(), ERuntimeSettingField::Accessibility))
            return Fail("Out-of-range high AccessibilityTextScale was not flagged.");
        invalid.ClampAccessibility();
        if (!ApproxEqual(invalid.AccessibilityTextScale, RuntimeSettings::MaxAccessibilityTextScale))
            return Fail("High AccessibilityTextScale clamp failed.");

        invalid.AccessibilityTextScale = std::numeric_limits<float>::quiet_NaN();
        if (!HasFlag(invalid.ValidateFields(), ERuntimeSettingField::Accessibility))
            return Fail("NaN AccessibilityTextScale was not flagged.");
        invalid.ClampAccessibility();
        if (!ApproxEqual(invalid.AccessibilityTextScale, 1.0f))
            return Fail("NaN AccessibilityTextScale clamp did not reset to 1.0f.");

        // DiffFields 확인
        RuntimeSettings modified = defaults;
        modified.AccessibilityTextScale = 1.5f;
        modified.AccessibilityHighContrast = true;
        modified.AccessibilityReducedMotion = true;
        modified.AccessibilitySubtitles = false;
        if (!HasFlag(defaults.DiffFields(modified), ERuntimeSettingField::Accessibility))
            return Fail("DiffFields did not detect accessibility changes.");

        // JSON 저장/로드 왕복 및 하위 호환 검증
        const auto& reg = ReflectionRegistry::Get().GetRegistry();
        const std::filesystem::path tempDir =
            std::filesystem::temp_directory_path() / "BamEngine_UIMvpFeaturesCheck";
        std::error_code ec;
        std::filesystem::remove_all(tempDir, ec);
        std::filesystem::create_directories(tempDir, ec);
        struct TempGuard
        {
            std::filesystem::path dir;
            ~TempGuard()
            {
                std::error_code removeEc;
                std::filesystem::remove_all(dir, removeEc);
            }
        } tempGuard{ tempDir };

        const std::filesystem::path roundTripPath = tempDir / "RuntimeSettings_Accessibility.json";
        if (!ConfigManager::Save(modified, roundTripPath, reg))
            return Fail("Failed to save RuntimeSettings with accessibility fields.");

        RuntimeSettings loaded{};
        const auto loadRes = ConfigManager::Load(loaded, roundTripPath, reg);
        if (loadRes.Status != EConfigLoadStatus::Loaded || loaded != modified)
            return Fail("RuntimeSettings accessibility JSON round-trip mismatch.");

        // 구버전 JSON (Accessibility 필드 누락) 하위 호환 로드
        const std::filesystem::path legacyPath = tempDir / "RuntimeSettings_Legacy.json";
        {
            std::ofstream ofs(legacyPath, std::ios::binary);
            ofs << R"({"Settings":{"SchemaVersion":1,"ResolutionWidth":1600,"ResolutionHeight":900,"Language":"Korean"}})";
        }
        RuntimeSettings legacyLoaded{};
        const auto legacyRes = ConfigManager::Load(legacyLoaded, legacyPath, reg);
        if (legacyRes.Status != EConfigLoadStatus::Loaded ||
            legacyLoaded.ResolutionWidth != 1600 ||
            legacyLoaded.Language != "Korean" ||
            !ApproxEqual(legacyLoaded.AccessibilityTextScale, 1.0f) ||
            legacyLoaded.AccessibilityHighContrast ||
            legacyLoaded.AccessibilityReducedMotion ||
            !legacyLoaded.AccessibilitySubtitles)
            return Fail("Legacy RuntimeSettings JSON backward compatibility failed.");

        return 0;
    }
}

int main()
{
    using namespace Engine;

    if (!ReflectionRegistry::Create())
        return Fail("ReflectionRegistry::Create failed.");
    struct ReflectionGuard
    {
        ~ReflectionGuard() { ReflectionRegistry::Destroy(); }
    } reflectionGuard;

    if (const int rc = CheckDataBinding(); rc != 0)
        return rc;
    if (const int rc = CheckVirtualizedList(); rc != 0)
        return rc;
    if (const int rc = CheckTheme(); rc != 0)
        return rc;
    if (const int rc = CheckRichText(); rc != 0)
        return rc;
    if (const int rc = CheckAccessibilitySettings(); rc != 0)
        return rc;

    std::cout << "[UIMvpFeaturesCheck] All UI MVP feature checks passed.\n";
    return 0;
}
