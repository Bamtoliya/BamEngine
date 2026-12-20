#include "ReflectionPropertyDrawerInternal.h"

namespace Editor::ReflectionDrawerDetail
{
	bool DrawInspectorSceneEntityReference(Engine::SceneEntityReference& candidate, bool canEdit)
	{
		const auto* scene = Engine::SceneManager::Get().GetCurrentScene();
		if (!scene) return false;
		const auto entity = scene->FindEntityById(candidate.PersistentId);
		auto handle = entity ? entity.GetEntityHandle() : entt::null;
		if (!DrawInspectorEntityPicker(handle, canEdit, candidate.PersistentId != 0 && !entity)) return false;
		const auto* id = scene->GetRegistry().try_get<Engine::IDComponent>(handle);
		candidate.PersistentId = id ? id->id : 0;
		return true;
	}

	bool DrawFileScriptSettings(const std::string& uri, std::unordered_map<std::string, std::string>& settings, bool canEdit,
		bool (*readFields)(const std::string&, std::vector<Engine::LuaScriptField>&))
	{
		struct CachedScriptFields
		{
			std::filesystem::path path;
			std::filesystem::file_time_type modified;
			std::vector<Engine::LuaScriptField> fields;
			bool valid = false;
		};
		static CachedScriptFields cache;
		const auto path = Engine::PlatformPath::ResolveUri(uri);
		std::error_code error;
		const auto modified = std::filesystem::last_write_time(path, error);
		if (!error && (cache.path != path || cache.modified != modified))
		{
			cache.path = path;
			cache.modified = modified;
			cache.valid = readFields(uri, cache.fields);
		}
		Engine::LuaScriptValues values;
		const auto saved = settings.find(uri);
		if (error || !cache.valid || (saved != settings.end() && !values.Read(saved->second)))
		{
			ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.ValueUnavailable"));
			return false;
		}
		if (cache.fields.empty())
			ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));

		bool changed = false;
		for (const auto& field : cache.fields)
		{
			ImGui::PushID(field.name.c_str());
			const auto displayName = field.displayNameKey.empty() ? field.name : Editor::LocalizeInspectorText(field.displayNameKey);
			ImGui::TextUnformatted(displayName.c_str());
			ImGui::SetNextItemWidth(-1.0f);
			if (field.kind == Engine::LuaScriptField::Kind::Float)
			{
				const auto savedValue = values.numbers.find(field.name);
				float value = savedValue == values.numbers.end() ? field.defaultValue : savedValue->second;
				if (ImGui::InputFloat("##Value", &value) && std::isfinite(value))
				{
					values.numbers.insert_or_assign(field.name, value);
					changed = true;
				}
			}
			else
			{
				const auto savedValue = values.entities.find(field.name);
				Engine::SceneEntityReference value{ savedValue == values.entities.end() ? 0 : savedValue->second };
				if (DrawInspectorSceneEntityReference(value, canEdit))
				{
					values.entities.insert_or_assign(field.name, value.PersistentId);
					changed = true;
				}
			}
			ImGui::PopID();
		}
		std::string json;
		if (!changed || !values.Write(json)) return false;
		settings.insert_or_assign(uri, std::move(json));
		return true;
	}

	std::string FormatReflectionDrawerValue(const reflection::ValueView& value, const reflection::Registry* registry)
	{
		if (const auto* text = value.Get<std::string>()) return *text;
		if (const auto* text = value.Get<std::wstring>()) return Engine::Unicode::WideToUtf8(*text);
		if (const auto* path = value.Get<std::filesystem::path>())
			return Engine::PathToUtf8(*path);
		if (const auto* number = value.Get<bool>()) return *number ? "true" : "false";
		if (const auto* entity = value.Get<entt::entity>())
			return *entity == entt::null ? "null" : std::to_string(entt::to_integral(*entity));
		if (const auto* number = value.Get<std::int64_t>()) return std::to_string(*number);
		if (const auto* number = value.Get<std::uint64_t>()) return std::to_string(*number);
		if (const auto* number = value.Get<float>()) return fmt::format("{}", *number);
		if (const auto* number = value.Get<double>()) return fmt::format("{}", *number);

		if (const auto* vector = value.Get<glm::vec3>())
		{
			return fmt::format("({}, {}, {})", vector->x, vector->y, vector->z);
		}
		if (const auto* vector = value.Get<glm::vec4>())
		{
			return fmt::format("({}, {}, {}, {})", vector->x, vector->y, vector->z, vector->w);
		}

		if (const auto* rotation = value.Get<glm::quat>())
		{
			return fmt::format("(w: {}, x: {}, y: {}, z: {})",
				rotation->w, rotation->x, rotation->y, rotation->z);
		}

		const auto* enumeration = registry != nullptr ? registry->FindEnum(value) : nullptr;

		if (enumeration != nullptr)
		{
			const auto number = enumeration->ReadValue(value);

			if (number)
			{
				if (const auto* entry = enumeration->FindEntryByValue(*number))
				{
					return entry->Name;
				}

				return std::visit([](auto stored) { return std::to_string(stored); }, *number);
			}
		}

		return Editor::LocalizeInspectorText("Inspector.ValuePreviewUnavailable");
	}

	bool GetReflectionDrawerBoolMetadata(const reflection::Metadata& metadata, const char* key, bool fallback)
	{
		const auto* value = metadata.Find(key);
		const auto* flag = value != nullptr ? std::get_if<bool>(value) : nullptr;

		return flag != nullptr ? *flag : fallback;
	}

	double GetReflectionDrawerNumberMetadata(const reflection::Metadata& metadata, const char* key, double fallback)
	{
		const auto* value = metadata.Find(key);
		if (value == nullptr) return fallback;

		double result = fallback;
		if (const auto* number = std::get_if<double>(value)) result = *number;
		else if (const auto* number = std::get_if<std::int64_t>(value)) result = static_cast<double>(*number);
		else if (const auto* number = std::get_if<std::uint64_t>(value)) result = static_cast<double>(*number);
		else if (const auto* text = std::get_if<std::string>(value))
		{
			try { result = std::stod(*text); }
			catch (...) { result = fallback; }
		}

		return std::isfinite(result) ? result : fallback;
	}

	// 이름 목록에서 하나를 고르는 콤보(이벤트 바인딩의 이벤트·대상). 저장된 값이 목록에 없으면(모듈 미로드 등) 경고만 보이고 값은 유지한다.
	bool DrawNameChoiceCombo(std::string& candidate, const std::vector<std::string>& choices, const std::string& emptyMessage)
	{
		const auto none = LOCAL("EditorCommon.None");
		if (!ImGui::BeginCombo("##Value", candidate.empty() ? none.c_str() : candidate.c_str()))
			return false;
		if (!candidate.empty() && std::find(choices.begin(), choices.end(), candidate) == choices.end())
			EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.EventBindingUnavailable", candidate).c_str());
		if (choices.empty())
			EditorUI::TextWrappedDisabled(emptyMessage.c_str());
		bool selected = false;
		if (ImGui::Selectable(none.c_str(), candidate.empty()))
		{
			candidate.clear();
			selected = true;
		}
		for (const auto& choice : choices)
		{
			if (!ImGui::Selectable(choice.c_str(), candidate == choice)) continue;
			candidate = choice;
			selected = true;
		}
		ImGui::EndCombo();
		return selected;
	}


	bool IsEditConditionMet(const reflection::PropertyInfo& property, const reflection::TypeInfo& type,
		const reflection::ObjectView& object, const reflection::Registry* registry)
	{
		const auto result = Editor::EvaluateEditCondition(property, type, object, registry);
		if (!result.Error.empty())
		{
			static std::unordered_set<std::string> s_Reported;
			if (s_Reported.insert(type.QualifiedName + "." + property.Name).second)
				EDITOR_LOG_WARN("Invalid EDITCONDITION on {}.{}: {}", type.QualifiedName, property.Name, result.Error);
		}
		return result.Met;
	}
}

namespace
{
	using namespace Editor::ReflectionDrawerDetail;

	template<typename T>
	bool DrawCommonPrimitiveProperties(const reflection::TypeInfo& type,
		std::span<const reflection::ObjectView> objects, const reflection::Registry* registry,
		std::span<const Editor::ReflectionObjectEditSettings* const> editSettings)
	{
		if (objects.empty() || !Editor::ReflectionPropertyDrawer::IsVisible(type)) return false;
		if (!editSettings.empty() && editSettings.size() != objects.size()) return false;

		bool changed = false;
		ImGui::PushID(type.QualifiedName.c_str());

		for (const auto& property : type.Properties)
		{
			if (!property.IsValueType<T>()) continue;
			if (!GetReflectionDrawerBoolMetadata(property.Metadata, "Visible", true)) continue;

			const bool applicable = std::all_of(objects.begin(), objects.end(), [&](const auto& object)
				{
					return IsEditConditionMet(property, type, object, registry);
				});
			if (!applicable) continue;

			ImGui::PushID(property.Name.c_str());
			const auto label = Editor::InspectorPropertyLabel(property);
			bool canEdit = property.CanWrite() &&
				GetReflectionDrawerBoolMetadata(property.Metadata, "Editable", false) &&
				!GetReflectionDrawerBoolMetadata(property.Metadata, "ReadOnly", false);

			std::vector<T> previous;
			previous.reserve(objects.size());
			bool readable = true;

			for (std::size_t i = 0; i < objects.size(); ++i)
			{
				const auto read = property.TryReadValue(objects[i]);
				const auto* value = read.Value.Get<T>();
				if (!read || !value)
				{
					readable = false;
					break;
				}

				previous.push_back(*value);
				canEdit &= !objects[i].IsReadOnly();

				const auto* settings = editSettings.empty() ? nullptr : editSettings[i];
				if (settings)
				{
					const auto vector = settings->Vectors.find(property.Name);
					canEdit &= !settings->ReadOnlyProperties.contains(property.Name) &&
						(vector == settings->Vectors.end() || !vector->second.Locked);
				}
			}

			if (!readable)
			{
				ImGui::TextUnformatted(label.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.ValueUnavailable"));
				ImGui::PopID();
				continue;
			}

			const T first = previous.front();
			const bool mixed = std::any_of(previous.begin(), previous.end(), [&](T value)
				{
					return value != first;
				});

			T candidate = first;
			bool requested = false;
			bool validInput = true;
			const auto widgetLabel = label + "###Value";

			ImGui::BeginDisabled(!canEdit);
			if constexpr (std::is_same_v<T, bool>)
			{
				if (mixed) candidate = false;

				ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
				requested = ImGui::Checkbox(widgetLabel.c_str(), &candidate);
				ImGui::PopItemFlag();

				if (mixed && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", LOCAL_CSTR("Inspector.MixedFlagsHint"));
			}
			else
			{
				char buffer[64]{};
				if (!mixed)
				{
					const auto text = fmt::format("{:.9g}", first);
					std::copy(text.begin(), text.end(), buffer);
				}

				const auto flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll |
					ImGuiInputTextFlags_CharsScientific;
				requested = ImGui::InputTextWithHint(widgetLabel.c_str(), LOCAL_CSTR("Inspector.MixedValues"),
					buffer, sizeof(buffer), flags);

				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", LOCAL_CSTR("Inspector.MultiFloatHint"));

				if (requested && canEdit)
				{
					const char* begin = buffer;
					const char* end = buffer + std::strlen(buffer);
					if (*begin == '+') ++begin;

					validInput = begin != end && !(buffer[0] == '+' && *begin == '-');
					if (validInput)
					{
						const auto parsed = std::from_chars(begin, end, candidate, std::chars_format::general);
						validInput = parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(candidate);
					}

					const double limit = static_cast<double>((std::numeric_limits<float>::max)());
					const double minimum = std::max(-limit,
						GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMin", -limit));
					const double maximum = std::min(limit,
						GetReflectionDrawerNumberMetadata(property.Metadata, "RangeMax", limit));

					validInput &= minimum <= maximum;
					if (validInput)
						candidate = static_cast<float>(std::clamp(static_cast<double>(candidate), minimum, maximum));
				}
			}
			ImGui::EndDisabled();

			auto* storage = ImGui::GetStateStorage();
			const ImGuiID errorId = ImGui::GetID("CommonError");

			if (canEdit && requested)
			{
				if (!validInput)
				{
					storage->SetInt(errorId, 1);
				}
				else
				{
					const auto result = Editor::TryWriteCommonInspectorValue(property, objects, candidate);
					storage->SetInt(errorId, result.Failed ? 2 : 0);
					changed |= result.Changed;
				}
			}

			const int error = storage->GetInt(errorId, 0);
			if (error == 1)
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.InvalidValue"));
			else if (error == 2)
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiPropertyWriteFailed"));

			ImGui::PopID();
		}

		ImGui::PopID();
		return changed;
	}
}

namespace Editor
{
	BoneNameSkeletonScope::BoneNameSkeletonScope(const Engine::Skeleton* skeleton) : m_Previous(s_BoneNameSkeleton)
	{
		s_BoneNameSkeleton = skeleton;
	}

	BoneNameSkeletonScope::~BoneNameSkeletonScope()
	{
		s_BoneNameSkeleton = m_Previous;
	}

	EventBindingGraphTagsScope::EventBindingGraphTagsScope(const std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)>* provider)
		: m_Previous(s_EventBindingGraphTags)
	{
		s_EventBindingGraphTags = provider;
	}

	EventBindingGraphTagsScope::~EventBindingGraphTagsScope()
	{
		s_EventBindingGraphTags = m_Previous;
	}

	bool ReflectionPropertyDrawer::DrawValue(bool& value)
	{
		return ImGui::Checkbox("##Value", &value);
	}

	bool ReflectionPropertyDrawer::DrawValue(std::int64_t& value)
	{
		return ImGui::InputScalar("##Value", ImGuiDataType_S64, &value);
	}

	bool ReflectionPropertyDrawer::DrawValue(float& value, const char* format)
	{
		return ImGui::InputFloat("##Value", &value, 0.0f, 0.0f, format);
	}

	bool ReflectionPropertyDrawer::DrawValue(std::string& value)
	{
		return DrawInspectorText(value);
	}

	bool ReflectionPropertyDrawer::DrawValue(std::span<float> value)
	{
		static const reflection::Metadata metadata;
		return DrawVectorComponents(metadata, value, nullptr);
	}

	bool ReflectionPropertyDrawer::DrawVectorComponents(const reflection::Metadata& metadata, std::span<float> value, ReflectionVectorEditSettings* editSettings)
	{
		const int componentCount = static_cast<int>(value.size());
		static const char* axisNames[] = { "X", "Y", "Z", "W" };
		IM_ASSERT(componentCount >= 2 && componentCount <= IM_ARRAYSIZE(axisNames));
		if (componentCount < 2 || componentCount > IM_ARRAYSIZE(axisNames)) return false;

		static const ImVec4 axisColors[] =
		{
			ImVec4(0.8f, 0.1f, 0.15f, 1.0f),
			ImVec4(0.2f, 0.7f, 0.2f, 1.0f),
			ImVec4(0.1f, 0.3f, 0.8f, 1.0f),
			ImVec4(0.5f, 0.5f, 0.5f, 1.0f)
		};

		ImGui::PushID(componentCount);

		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID snapEnabledId = ImGui::GetID("SnapEnabled");
		const ImGuiID snapStepId = ImGui::GetID("SnapStep");

		bool snapEnabled = editSettings != nullptr ?
			editSettings->SnapEnabled : storage->GetBool(snapEnabledId, false);
		float snapStep = static_cast<float>(GetReflectionDrawerNumberMetadata(metadata, "SnapStep", 1.0));
		float dragSpeed = static_cast<float>(GetReflectionDrawerNumberMetadata(metadata, "Step", 0.1));
		float resetValue = static_cast<float>(GetReflectionDrawerNumberMetadata(metadata, "ResetValue", 0.0));

		if (!std::isfinite(snapStep) || snapStep <= 0.0f) snapStep = 1.0f;
		if (!std::isfinite(dragSpeed) || dragSpeed <= 0.0f) dragSpeed = 0.1f;
		if (!std::isfinite(resetValue)) resetValue = 0.0f;

		if (editSettings != nullptr)
		{
			if (editSettings->SnapStep > 0.0f)
			{
				snapStep = editSettings->SnapStep;
			}
		}
		else
		{
			snapStep = storage->GetFloat(snapStepId, snapStep);
		}

		if (!std::isfinite(snapStep) || snapStep <= 0.0f)
		{
			snapStep = 1.0f;
		}

		const float height = ImGui::GetFrameHeight();
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float innerSpacing = ImGui::GetStyle().ItemInnerSpacing.x;
		const float availableWidth = ImGui::GetContentRegionAvail().x;
		const float horizontalWidth = (availableWidth - spacing * static_cast<float>(componentCount - 1)) / static_cast<float>(componentCount);
		const bool horizontal = horizontalWidth >= height * 2.0f + innerSpacing * 2.0f + 48.0f;
		const float axisWidth = horizontal ? horizontalWidth : availableWidth;
		const float inputWidth = std::max(1.0f, axisWidth - height * 2.0f - innerSpacing * 2.0f);

		bool changed = false;

		ImGui::BeginGroup();

		for (int axis = 0; axis < componentCount; ++axis)
		{
			if (axis != 0 && horizontal)
			{
				ImGui::SameLine(0.0f, spacing);
			}

			ImGui::PushID(axis);
			ImGui::BeginGroup();

			const ImGuiID lockId = ImGui::GetID("Locked");
			const ImGuiID rawId = ImGui::GetID("RawValue");
			const ImGuiID activeId = ImGui::GetID("WasActive");
			const ImGuiID outputId = ImGui::GetID("LastOutput");

			bool locked = editSettings != nullptr ?
				editSettings->LockedAxes[axis] : storage->GetBool(lockId, false);
			const float current = value[axis];
			float candidate = current;
			bool resetRequested = false;

			const bool continueDrag = storage->GetBool(activeId, false) &&
				storage->GetFloat(outputId, current) == current;

			float rawValue = continueDrag ? storage->GetFloat(rawId, current) : current;

			ImGui::BeginDisabled(locked);

			const ImVec4 color = axisColors[axis];
			const ImVec4 hoverColor(std::min(color.x + 0.1f, 1.0f),
				std::min(color.y + 0.1f, 1.0f), std::min(color.z + 0.1f, 1.0f), 1.0f);

			ImGui::PushStyleColor(ImGuiCol_Button, color);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hoverColor);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, color);

			resetRequested = ImGui::Button(axisNames[axis], ImVec2(height, height));

			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%s", LOCAL_FMT("Inspector.AxisReset", axisNames[axis], resetValue).c_str());
			}

			ImGui::PopStyleColor(3);
			ImGui::SameLine(0.0f, innerSpacing);
			ImGui::SetNextItemWidth(inputWidth);

			bool requested = ImGui::DragFloat("##Value", &rawValue, dragSpeed, 0.0f, 0.0f,
				"%.3f", ImGuiSliderFlags_NoRoundToFormat);

			const bool active = ImGui::IsItemActive();
			const bool hovered = ImGui::IsItemHovered();

			if (!locked && hovered)
			{
				// Window의 스크롤 대신 이 입력칸이 휠을 사용합니다.
				ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);

				if (InputManager::Get().GetMouseScrollDeltaY() != 0.0f)
				{
					const float wheelStep = snapEnabled ? snapStep : dragSpeed;
					const float multiplier = InputManager::Get().IsShiftPressed() ? 10.0f : 1.0f;

					rawValue += InputManager::Get().GetMouseScrollDeltaY() * wheelStep * multiplier;
					requested = true;
				}

				if (InputManager::Get().IsMouseButtonDown(EMouseButton::Middle))
				{
					resetRequested = true;
				}
			}

			if (!locked && requested)
			{
				double result = static_cast<double>(rawValue);

				if (snapEnabled)
				{
					const double step = static_cast<double>(snapStep);
					result = std::round(result / step) * step;
				}

				const float converted = static_cast<float>(result);

				if (std::isfinite(converted))
				{
					candidate = converted;
				}
			}

			if (!locked && resetRequested)
			{
				// 초기화 값은 스냅 간격과 관계없이 그대로 적용합니다.
				candidate = resetValue;
				rawValue = resetValue;
			}

			storage->SetFloat(rawId, std::isfinite(rawValue) ? rawValue : current);
			storage->SetFloat(outputId, candidate);
			storage->SetBool(activeId, !locked && active);

			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, innerSpacing);

			
			EditorUI::IconButtonOptions axisLockOptions;
			axisLockOptions.Compact = true;
			axisLockOptions.NoWrap = true;
			axisLockOptions.Size = ImVec2(height, height);
			if (EditorUI::IconButton("AxisLock", locked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN, nullptr, axisLockOptions))
			{
				locked = !locked;

				if (editSettings != nullptr)
				{
					editSettings->LockedAxes[axis] = locked;
				}
				else
				{
					storage->SetBool(lockId, locked);
				}
			}

			if (ImGui::IsItemHovered())
			{
				const char* tooltipKey = locked ? "Inspector.UnlockAxis" : "Inspector.LockAxis";
				ImGui::SetTooltip("%s", LOCAL_FMT(tooltipKey, axisNames[axis]).c_str());
			}

			if (candidate != current)
			{
				value[axis] = candidate;
				changed = true;
			}

			ImGui::EndGroup();
			ImGui::PopID();
		}

		ImGui::EndGroup();

		if (ImGui::BeginPopupContextItem("VectorSettings", ImGuiPopupFlags_MouseButtonRight))
		{
			ImGui::TextUnformatted(LOCAL_CSTR("Inspector.EditSettings"));
			ImGui::Separator();

			ImGui::Checkbox(LOCAL_LABEL("Inspector.Snap").c_str(), &snapEnabled);

			float editedStep = snapStep;
			constexpr ImGuiTableFlags SnapStepFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
			if (EditorUI::BeginSettingsTable("SnapStepFields", 2, SnapStepFieldsFlags))
			{
				ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
				ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 8.0f);
				EditorUI::PropertyRow("Inspector.SnapStep");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::InputFloat("##SnapStep", &editedStep) &&
					std::isfinite(editedStep) && editedStep > 0.0f)
				{
					snapStep = editedStep;
				}
				EditorUI::EndSettingsTable();
			}

			ImGui::Separator();
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.WheelHint"));
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.FastWheelHint"));
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.AxisResetHint"));

			ImGui::EndPopup();
		}

		if (editSettings != nullptr)
		{
			editSettings->SnapEnabled = snapEnabled;
			editSettings->SnapStep = snapStep;
		}
		else
		{
			storage->SetBool(snapEnabledId, snapEnabled);
			storage->SetFloat(snapStepId, snapStep);
		}

		ImGui::PopID();
		return changed;
	}

	bool ReflectionPropertyDrawer::DrawVector3(const reflection::Metadata& metadata, glm::vec3& value,
		ReflectionVectorEditSettings* editSettings)
	{
		return DrawVectorComponents(metadata, std::span<float>(glm::value_ptr(value), 3), editSettings);
	}

	bool ReflectionPropertyDrawer::DrawVector4(const reflection::Metadata& metadata, glm::vec4& value,
		ReflectionVectorEditSettings* editSettings)
	{
		return DrawVectorComponents(metadata, std::span<float>(glm::value_ptr(value), 4), editSettings);
	}

	bool ReflectionPropertyDrawer::DrawCommonBoolProperties(const reflection::TypeInfo& type,
		std::span<const reflection::ObjectView> objects, const reflection::Registry* registry,
		std::span<const ReflectionObjectEditSettings* const> editSettings)
	{
		return DrawCommonPrimitiveProperties<bool>(type, objects, registry, editSettings);
	}

	bool ReflectionPropertyDrawer::DrawCommonFloatProperties(const reflection::TypeInfo& type,
		std::span<const reflection::ObjectView> objects, const reflection::Registry* registry,
		std::span<const ReflectionObjectEditSettings* const> editSettings)
	{
		return DrawCommonPrimitiveProperties<float>(type, objects, registry, editSettings);
	}

	bool ReflectionPropertyDrawer::IsVisible(const reflection::TypeInfo& type)
	{
		return GetReflectionDrawerBoolMetadata(type.Metadata, "Visible", true);
	}

	bool ReflectionPropertyDrawer::DrawObject(const reflection::TypeInfo& type, const reflection::ObjectView& object,
		const reflection::Registry* registry, ReflectionObjectEditSettings* editSettings,
		const ComponentHeaderActions* actions, bool* outIsOpen)
	{
		if (!IsVisible(type))
		{
			if (outIsOpen) *outIsOpen = false;
			return false;
		}

		ImGui::PushID(type.QualifiedName.c_str());

		const std::string displayName = Editor::InspectorDisplayName(type.Metadata, type.QualifiedName);
		bool open = false;
		if (actions)
		{
			const auto& style = ImGui::GetStyle();
			const auto padding = style.FramePadding;
			const float headerHeight = ImGui::GetFrameHeight();
			const float menuWidth = std::max(headerHeight, ImGui::CalcTextSize(ICON_FA_ELLIPSIS_VERTICAL).x + padding.x * 2.0f);
			const bool hasMenu = static_cast<bool>(actions->DrawMenu);
			const float spacing = style.ItemInnerSpacing.x;
			const float controlsWidth = headerHeight + (hasMenu ? spacing + menuWidth : 0.0f) + padding.x;
			const float headerStartX = ImGui::GetCursorPosX();
			const float headerAvailX = ImGui::GetContentRegionAvail().x;
			const float titleMaxW = std::max(1.0f, headerAvailX - controlsWidth - ImGui::GetTreeNodeToLabelSpacing() - padding.x);
			bool titleClipped = false;
			const std::string headerLabel = EditorUI::EllipsizeText(displayName.c_str(), titleMaxW, &titleClipped) + "###ObjectHeader";

			ImGui::SetNextItemAllowOverlap();
			open = ImGui::CollapsingHeader(headerLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
			if (titleClipped && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", displayName.c_str());
			if (hasMenu) ImGui::OpenPopupOnItemClick("##HeaderContextMenu", ImGuiPopupFlags_MouseButtonRight);

			const float controlsX = headerStartX + std::max(0.0f, headerAvailX - controlsWidth);
			ImGui::SameLine(controlsX);
			const bool canToggle = static_cast<bool>(actions->SetEnabled);
			bool enabled = actions->Enabled;
			ImGui::BeginDisabled(!canToggle);
			if (ImGui::Checkbox("##ComponentEnabled", &enabled) && canToggle) actions->SetEnabled(enabled);
			ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", LOCAL_CSTR(actions->EnableTooltipKey));
			if (hasMenu)
			{
				constexpr ImVec4 transparent(0.f, 0.f, 0.f, 0.f);
				ImGui::SameLine(0.f, spacing);
				ImGui::PushStyleColor(ImGuiCol_Button, transparent);
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
				EditorUI::IconButtonOptions menuOptions;
				menuOptions.Compact = true;
				menuOptions.NoWrap = true;
				menuOptions.Size = ImVec2(menuWidth, headerHeight);
				const bool pressed = EditorUI::IconButton("ComponentMenu", ICON_FA_ELLIPSIS_VERTICAL, "Inspector.ComponentMenu", menuOptions);
				ImGui::PopStyleVar();
				ImGui::PopStyleColor();
				if (pressed) ImGui::OpenPopup("##HeaderContextMenu");
			}
			if (hasMenu && ImGui::BeginPopup("##HeaderContextMenu"))
			{
				actions->DrawMenu();
				ImGui::EndPopup();
			}
		}
		else
		{
			const float titleMaxW = std::max(1.0f, ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x * 2.0f);
			bool titleClipped = false;
			const std::string headerLabel = EditorUI::EllipsizeText(displayName.c_str(), titleMaxW, &titleClipped) + "###ObjectHeader";
			open = ImGui::CollapsingHeader(headerLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
			if (titleClipped && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", displayName.c_str());
		}

		if (outIsOpen) *outIsOpen = open;
		const bool changed = open && DrawPropertyTable(type, object, registry, editSettings,
			actions ? actions->EnableProperty : nullptr);
		ImGui::PopID();
		return changed;
	}

	bool ReflectionPropertyDrawer::DrawPropertyTable(const reflection::TypeInfo& type,
		const reflection::ObjectView& object, const reflection::Registry* registry,
		ReflectionObjectEditSettings* editSettings, const reflection::PropertyInfo* headerProperty)
	{
		if (!IsVisible(type)) return false;

		ImGui::PushID(type.QualifiedName.c_str());

		bool changed = false;
		constexpr std::string_view generalCategory = "EditorCommon.General";

		const auto isPropertyShown = [&](const reflection::PropertyInfo& property)
			{
				if (&property == headerProperty) return false;
				if (editSettings && editSettings->HiddenProperties.contains(property.Name)) return false;
				if (!GetReflectionDrawerBoolMetadata(property.Metadata, "Visible", true)) return false;
				return IsEditConditionMet(property, type, object, registry);
			};
		const auto categoryOf = [](const reflection::PropertyInfo& property) { return InspectorMetadataText(property.Metadata, "Category", "EditorCommon.General"); };

		// 한 카테고리의 속성 행을 표로 그리며, 컨테이너는 전체 폭 블록으로 분리한다.
		const auto drawCategoryRows = [&](const std::string& category)
			{
				bool tableOpen = false;
				int tableIndex = 0;
				const auto ensureTableOpen = [&]()
					{
						if (tableOpen) return true;
						auto tableStyle = EditorUI::InspectorPropertyTableStyle();
						const float availWidth = ImGui::GetContentRegionAvail().x;
						if (availWidth > 0.0f)
							tableStyle.LabelWidth = std::min(tableStyle.LabelWidth, std::max(80.0f, availWidth * 0.38f));
						const std::string tableId = tableIndex == 0 ? std::string("Properties") : fmt::format("Properties_{}", tableIndex);
						++tableIndex;
						tableOpen = EditorUI::BeginPropertyTable(tableId.c_str(), tableStyle);
						return tableOpen;
					};
				const auto closeTable = [&]()
					{
						if (!tableOpen) return;
						EditorUI::EndPropertyTable();
						tableOpen = false;
					};

				for (const auto& property : type.Properties)
				{
					if (!isPropertyShown(property) || categoryOf(property) != category) continue;
					const std::string displayName = Editor::InspectorPropertyLabel(property);

					const bool isNativeScriptSettings = object.Is<Engine::NativeScriptComponent>() && property.Name == "settingsByType";
					if (property.IsContainer() && !isNativeScriptSettings)
					{
						closeTable();
						ImGui::PushID(property.Name.c_str());
						changed |= DrawContainerPropertySection(property, object, registry, editSettings, displayName.c_str());
						ImGui::PopID();
						continue;
					}

					if (!ensureTableOpen()) continue;

					const bool isOverridden = (editSettings != nullptr && editSettings->OverriddenProperties.contains(property.Name));
					const bool hasLock = (editSettings != nullptr && (editSettings->Vectors.contains(property.Name) || type.QualifiedName == "Engine::TransformComponent"));
					const float btnWidth = ImGui::GetFrameHeight() * 0.85f;
					const float rightPadding = 4.0f;
					const float reservedRightWidth = hasLock ? (btnWidth + rightPadding + ImGui::GetStyle().ItemSpacing.x) : 0.0f;

					if (isOverridden)
					{
						ImGui::PushStyleColor(ImGuiCol_Text, EditorDesignTokens::Colors::PrefabOverrideAccent);
						EditorUI::PropertyLabel(displayName.c_str(), property.TypeName.c_str(), reservedRightWidth);
						const ImVec2 itemMin = ImGui::GetItemRectMin();
						const ImVec2 itemMax = ImGui::GetItemRectMax();
						const ImU32 accentCol = ImGui::GetColorU32(EditorDesignTokens::Colors::PrefabOverrideAccent);
						const float barW = EditorDesignTokens::Spacing::OverrideBarWidth;
						ImGui::GetWindowDrawList()->AddRectFilled(
							ImVec2(itemMin.x - barW - 2.0f, itemMin.y), ImVec2(itemMin.x - 2.0f, itemMax.y), accentCol);
						ImGui::GetWindowDrawList()->AddText(
							ImVec2(itemMin.x + 0.5f, itemMin.y), accentCol, displayName.c_str());
						ImGui::PopStyleColor();

						if ((editSettings->OnRevertOverride || editSettings->OnApplyOverride) &&
							ImGui::BeginPopupContextItem(property.Name.c_str()))
						{
							if (editSettings->OnRevertOverride && ImGui::MenuItem(LOCAL_CSTR("Prefab.RevertProperty")))
								editSettings->OnRevertOverride(property.Name);
							if (editSettings->OnApplyOverride && ImGui::MenuItem(LOCAL_CSTR("Prefab.ApplyProperty")))
								editSettings->OnApplyOverride(property.Name);
							ImGui::EndPopup();
						}
					}
					else
					{
						EditorUI::PropertyLabel(displayName.c_str(), property.TypeName.c_str(), reservedRightWidth);
					}

					if (hasLock)
					{
						auto& vectorSettings = editSettings->Vectors[property.Name];
						const char* lockIcon = vectorSettings.Locked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN;
						ImGui::SameLine();
						const float avail = ImGui::GetContentRegionAvail().x;
						if (avail > (btnWidth + rightPadding))
							ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - btnWidth - rightPadding);
						ImGui::PushID(property.Name.c_str());
						const bool wasLocked = vectorSettings.Locked;
						if (wasLocked) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.4f, 0.1f, 0.8f));
						EditorUI::IconButtonOptions propLockOptions;
						propLockOptions.Compact = true;
						propLockOptions.NoWrap = true;
						if (EditorUI::IconButton("PropLock", lockIcon, vectorSettings.Locked ? "Inspector.UnlockProperty" : "Inspector.LockProperty", propLockOptions))
						{
							vectorSettings.Locked = !vectorSettings.Locked;
							if (vectorSettings.Locked) editSettings->ReadOnlyProperties.insert(property.Name);
							else editSettings->ReadOnlyProperties.erase(property.Name);
						}
						if (wasLocked) ImGui::PopStyleColor();
						ImGui::PopID();
					}

					EditorUI::PropertyValue();
					const bool propChanged = DrawValue(property, object, registry, editSettings);
					if (propChanged)
					{
						changed = true;
						if (editSettings != nullptr)
							editSettings->LastEditedProperty = property.Name;
					}
				}
				closeTable();
			};

		bool hasGeneral = false;
		std::vector<std::string> categories;
		for (const auto& property : type.Properties)
		{
			if (!isPropertyShown(property)) continue;
			auto category = categoryOf(property);
			if (category == generalCategory) { hasGeneral = true; continue; }
			if (std::ranges::find(categories, category) == categories.end()) categories.push_back(std::move(category));
		}

		// 1. 카테고리가 없는 속성은 머리글 없이 맨 위에 펼쳐 그린다.
		//    ID 경로(타입/General/Properties)를 기존과 같게 유지해 저장된 열 너비를 보존한다.
		if (hasGeneral)
		{
			ImGui::PushID(generalCategory.data());
			drawCategoryRows(std::string(generalCategory));
			ImGui::PopID();
		}

		// 2. 명시적 카테고리만 접을 수 있는 노드로 묶는다.
		for (const auto& category : categories)
		{
			ImGui::PushID(category.c_str());
			const auto categoryLabel = LocalizeInspectorText(category) + "###PropertyCategory";
			if (ImGui::TreeNodeEx(categoryLabel.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
			{
				drawCategoryRows(category);
				ImGui::TreePop();
			}
			ImGui::PopID();
		}

		ImGui::PopID();
		return changed;
	}

}
