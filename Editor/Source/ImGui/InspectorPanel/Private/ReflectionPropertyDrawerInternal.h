#pragma once
#include "ReflectionPropertyDrawer.h"
#include "EditorDesignTokens.h"
#include "EditorUI.h"
#include "InputManager.h"
#include "Functions.h"

#include "IconsFontAwesome7.h"
#include <reflection/Registry.h>
#include <imgui.h>
#include <fmt/format.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Editor_Macros.h"
#include "LocalizationManager.h"
#include "ReflectionRegistry.h"
#include "ReflectionInspectorSupport.h"
#include "EditCondition.h"
#include "PhysicsComponent.h"
#include "PhysicsMaterial.h"
#include "Model.h"
#include "TerrainComponent.h"
#include "FoliageTypeAsset.h"
#include "Resources.h"
#include <imgui_stdlib.h>
#include <archive/Unicode.h>
#include "ResourcePicker.h"
#include "SceneManager.h"
#include "Scene.h"
#include "SceneEntityReference.h"
#include "EventBindingSystem.h"
#include "NativeScriptComponent.h"
#include "NativeScriptRegistry.h"
#include "LuaScriptSettings.h"
#include "AssetPathPicker.h"
#include "PlatformPath.h"
#include "WorldComponents.h"
#include "FloatCurve.h"
#include "UITextComponent.h"
#include "BoneNamePicker.h"
#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#pragma push_macro("new")
#undef new
#include <imgui_internal.h>
#pragma pop_macro("new")


namespace Editor::ReflectionDrawerDetail
{
    inline const Engine::Skeleton* s_BoneNameSkeleton = nullptr;
    inline const Engine::Model* s_FoliageVariantModel = nullptr;
    inline const std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)>* s_EventBindingGraphTags = nullptr;

    struct FoliageVariantModelScope
    {
        explicit FoliageVariantModelScope(const Engine::Model* model) : previous(s_FoliageVariantModel)
        {
            s_FoliageVariantModel = model;
        }
        ~FoliageVariantModelScope() { s_FoliageVariantModel = previous; }
        const Engine::Model* previous;
    };

    bool DrawInspectorFontFamily(std::string& value);
    void DrawClippedStringTooltip(std::string_view text);
    bool DrawFoliageVariantNodeCombo(std::wstring& value);
    bool DrawInspectorText(std::string& value, bool readOnly = false);
    bool DrawInspectorText(std::wstring& value, bool readOnly = false);
    bool DrawInspectorPath(std::filesystem::path& value, bool readOnly = false);
    bool DrawInspectorEnumValue(const reflection::Metadata& propMetadata, const reflection::EnumInfo& enumeration,
        const reflection::ValueView& current, bool canEdit,
        const std::function<bool(const reflection::EnumValue&)>& onCommit);
    bool DrawInspectorEnum(const reflection::PropertyInfo& property, const reflection::ObjectView& object,
        const reflection::EnumInfo& enumeration, const reflection::ValueView& current, bool canEdit);
    bool DrawInspectorEntityPicker(entt::entity& value, bool canEdit, bool hasMissingReference = false);
    bool DrawInspectorSceneEntityReference(Engine::SceneEntityReference& candidate, bool canEdit);
    bool DrawFileScriptSettings(const std::string& uri, std::unordered_map<std::string, std::string>& settings,
        bool canEdit, bool (*readFields)(const std::string&, std::vector<Engine::LuaScriptField>&));
    std::string FormatReflectionDrawerValue(const reflection::ValueView& value, const reflection::Registry* registry);
    bool GetReflectionDrawerBoolMetadata(const reflection::Metadata& metadata, const char* key, bool fallback);
    double GetReflectionDrawerNumberMetadata(const reflection::Metadata& metadata, const char* key, double fallback);
    bool DrawNameChoiceCombo(std::string& candidate, const std::vector<std::string>& choices, const std::string& emptyMessage);
    bool IsEditConditionMet(const reflection::PropertyInfo& property, const reflection::TypeInfo& type,
        const reflection::ObjectView& object, const reflection::Registry* registry);
    bool DrawContainerPropertySection(const reflection::PropertyInfo& property,
        const reflection::ObjectView& object, const reflection::Registry* registry,
        ReflectionObjectEditSettings* editSettings, const char* fullWidthDisplayName);
    bool DrawFloatCurveField(Engine::FloatCurve& curve);

    template<typename Matrix>
    bool DrawInspectorMatrix(Matrix& value)
    {
        const int columns = value.length();
        const int rows = columns > 0 ? value[0].length() : 0;
        if (columns <= 0 || rows <= 0) return false;

        bool changed = false;
        bool valid = true;
        if (ImGui::BeginTable("##MatrixTable", columns, ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchSame))
        {
            for (int row = 0; row < rows; ++row)
            {
                ImGui::TableNextRow();
                for (int column = 0; column < columns; ++column)
                {
                    ImGui::TableSetColumnIndex(column);
                    ImGui::PushID(row * columns + column);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    changed |= ImGui::DragFloat("##Cell", &value[column][row], 0.01f);
                    ImGui::PopID();
                    if (!std::isfinite(value[column][row])) valid = false;
                }
            }
            ImGui::EndTable();
        }
        return valid && changed;
    }

    template<typename Variant, std::size_t Index = 0>
    void SelectInspectorVariant(Variant& value, std::size_t index)
    {
        if constexpr (Index < std::variant_size_v<Variant>)
        {
            if (index == Index) value.template emplace<Index>();
            else SelectInspectorVariant<Variant, Index + 1>(value, index);
        }
    }


    template<typename Variant>
    bool DrawColliderShape(Variant& value, const reflection::Registry* registry)
    {
        if (registry == nullptr || value.valueless_by_exception()) return false;
        const auto name = std::visit([&](const auto& shape)
        {
            const auto* type = registry->FindType<std::decay_t<decltype(shape)>>();
            return type ? Editor::InspectorMetadataText(type->Metadata, "DisplayName", type->QualifiedName) : "?";
        }, value);
        bool changed = false;
        if (ImGui::BeginCombo("##Shape", Editor::LocalizeInspectorText(name).c_str()))
        {
            [&]<std::size_t... I>(std::index_sequence<I...>)
            {
                ([&]
                {
                    const auto* type = registry->FindType<std::variant_alternative_t<I, Variant>>();
                    const auto key = type ? Editor::InspectorMetadataText(type->Metadata, "DisplayName",
                        type->QualifiedName) : std::to_string(I);
                    const auto label = Editor::LocalizeInspectorText(key);
                    if (ImGui::Selectable(label.c_str(), value.index() == I))
                    {
                        SelectInspectorVariant(value, I);
                        changed = true;
                    }
                }(), ...);
            }(std::make_index_sequence<std::variant_size_v<Variant>>{});
            ImGui::EndCombo();
        }
        changed |= std::visit([&](auto& shape)
        {
            const auto* type = registry->FindType<std::decay_t<decltype(shape)>>();
            return type && Editor::ReflectionPropertyDrawer::DrawPropertyTable(
                *type, reflection::ObjectView::From(shape), registry);
        }, value);
        return changed;
    }

		template<typename T, typename DrawWidget, typename CommitFn>
		bool DrawValueEditorWithCommit(const T& current, bool canEdit, bool disableWhenReadOnly,
			DrawWidget drawWidget, CommitFn commitValue)
		{
			T candidate = current;
			if (disableWhenReadOnly) ImGui::BeginDisabled(!canEdit);
			ImGui::SetNextItemWidth(-1.0f);
			const bool requested = drawWidget(candidate);
			if (disableWhenReadOnly) ImGui::EndDisabled();

			if (!canEdit || !requested || candidate == current) return false;
			return commitValue(candidate);
		}



	template<typename T, typename DrawWidget>
	bool DrawReflectionPropertyEditor(const reflection::PropertyInfo& property, const reflection::ObjectView& object,
		const T& current, bool canEdit, DrawWidget drawWidget)
	{
		T candidate = current;

		ImGui::BeginDisabled(!canEdit);
		ImGui::SetNextItemWidth(-1.0f);
		const bool requested = drawWidget(candidate);
		ImGui::EndDisabled();

		if (!canEdit || !requested || candidate == current)
		{
			return false;
		}
		if constexpr (std::is_floating_point_v<T>)
		{
			if (!std::isfinite(candidate)) return false;
			const auto minimum = GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMin",
				-static_cast<double>((std::numeric_limits<T>::max)()));
			const auto maximum = GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMax",
				static_cast<double>((std::numeric_limits<T>::max)()));
			if (minimum <= maximum) candidate = static_cast<T>(std::clamp(static_cast<double>(candidate), minimum, maximum));
		}

		const auto error = property.TryWriteValue(object, reflection::ValueView::From(candidate));

		if (error != reflection::PropertyAccessError::None)
		{
			const auto message = reflection::ToString(error);
			EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.WriteFailed", message).c_str());
			return false;
		}

		return true;
	}

	template<typename T>
	bool DrawReflectionScalarProperty(const reflection::PropertyInfo& property, const reflection::ObjectView& object,
		const T& current, bool canEdit, ImGuiDataType dataType)
	{
		const bool isFloating = std::is_floating_point_v<T>;
		const double defaultStep = isFloating ? 0.05 : 1.0;
		const float dragSpeed = static_cast<float>(GetReflectionDrawerNumberMetadata(property.Metadata, "Step", defaultStep));

		const bool hasMin = property.Metadata.Find("RangeMin") != nullptr;
		const bool hasMax = property.Metadata.Find("RangeMax") != nullptr;
		const bool isSlider = GetReflectionDrawerBoolMetadata(property.Metadata, "Slider", false);

		T minVal = (std::numeric_limits<T>::lowest)();
		T maxVal = (std::numeric_limits<T>::max)();

		if (hasMin) minVal = static_cast<T>(GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMin", static_cast<double>(minVal)));
		if (hasMax) maxVal = static_cast<T>(GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMax", static_cast<double>(maxVal)));

		const void* pMin = hasMin ? &minVal : nullptr;
		const void* pMax = hasMax ? &maxVal : nullptr;
		const char* format = isFloating ? (dragSpeed < 0.001f ? "%.4f" : "%.3f") : nullptr;

		// [리셋 값 조회]: ResetValue 우선, 없으면 Default 확인, 둘 다 없으면 0.0
		T resetValue = T{};
		bool hasReset = false;
		// 1. 컴포넌트의 CDO에서 C++ 코드 기본값(= 1.2f 등)을 먼저 읽어옴
				// 1. 컴포넌트의 CDO에서 C++ 코드 기본값(= 1.2f 등)을 먼저 읽어옴
		auto& reg = Engine::ReflectionRegistry::Get();
		if (const auto* type = reg.GetRegistry().FindType(object))
		{
			const auto defaultObject = reg.GetDefaultComponentObject(*type);
			if (defaultObject.IsValid())
			{
				const auto readDefault = property.TryReadValue(defaultObject);
				if (readDefault.Succeeded() && readDefault.Value.Is<T>())
				{
					resetValue = *readDefault.Value.Get<T>();
					hasReset = true;
				}
			}
		}
		// 2. 만약 CDO 조회가 안 되었고 RESET_VALUE/DEFAULT 매크로가 있다면 메타데이터 사용
		if (!hasReset && (property.Metadata.Find("ResetValue") || property.Metadata.Find("Default")))
		{
			resetValue = static_cast<T>(GetReflectionDrawerNumberMetadata(property.Metadata, "ResetValue",
				GetReflectionDrawerNumberMetadata(property.Metadata, "Default", 0.0)));
			hasReset = true;
		}
		return DrawReflectionPropertyEditor(property, object, current, canEdit,
			[=, &current](T& candidate)
			{
				bool changed = false;
				if (isSlider && pMin != nullptr && pMax != nullptr)
					changed = ImGui::SliderScalar("##Value", dataType, &candidate, &minVal, &maxVal, format);
				else
					changed = ImGui::DragScalar("##Value", dataType, &candidate, dragSpeed, pMin, pMax, format);
				// 우클릭 시 "Reset to Default" 메뉴 제공
				if (hasReset && ImGui::BeginPopupContextItem("ScalarSettings", ImGuiPopupFlags_MouseButtonRight))
				{
					if (ImGui::MenuItem(LOCAL_CSTR("Inspector.ResetToDefault"), nullptr, false, candidate != resetValue))
					{
						candidate = resetValue;
						changed = true;
					}
					ImGui::EndPopup();
				}
				return changed;
			});
	}

}
namespace Editor
{
    using namespace Editor::ReflectionDrawerDetail;
}
