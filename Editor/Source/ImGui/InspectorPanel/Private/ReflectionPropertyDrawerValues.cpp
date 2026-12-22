#include "ReflectionPropertyDrawerInternal.h"
#include "AssetPickerRegistry.h"

namespace Editor
{
	bool ReflectionPropertyDrawer::DrawValue(const reflection::PropertyInfo& property,
		const reflection::ObjectView& object, const reflection::Registry* registry,
		ReflectionObjectEditSettings* editSettings)
	{
		ImGui::PushID(property.Name.c_str());

		const auto read = property.TryReadValue(object);

		if (!read)
		{
			ImGui::TextDisabled("%s", LOCAL("Inspector.ValueUnavailable").c_str());
			ImGui::PopID();
			return false;
		}

		const bool editable = GetReflectionDrawerBoolMetadata(property.Metadata, "Editable", false);
		bool readOnly = GetReflectionDrawerBoolMetadata(property.Metadata, "ReadOnly", false);
		if (editSettings)
		{
			const auto vector = editSettings->Vectors.find(property.Name);
			readOnly |= editSettings->ReadOnlyProperties.contains(property.Name) ||
				(vector != editSettings->Vectors.end() && vector->second.Locked);
		}
		const bool canEdit = editable && !readOnly && property.CanWrite() && !object.IsReadOnly();

		bool changed = false;

		if (object.Is<Engine::NativeScriptComponent>() && property.Name == "settingsByType")
		{
			const auto* type = registry ? registry->FindType(object.GetCppType()) : nullptr;
			const auto* current = read.Value.Get<std::unordered_map<std::string, std::string>>();
			if (const auto* managedProperty = type ? type->FindProperty("csharpScriptFile") : nullptr)
			{
				const auto managed = managedProperty->TryReadValue(object);
				const auto* uri = managed.Value.Get<std::string>();
				if (current && uri && !uri->empty())
				{
					changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [&](auto& candidate)
					{
						return DrawFileScriptSettings(*uri, candidate, canEdit, &Engine::ReadCSharpScriptFields);
					});
					ImGui::PopID();
					return changed;
				}
			}
			if (const auto* luaProperty = type ? type->FindProperty("luaScriptFile") : nullptr)
			{
				const auto lua = luaProperty->TryReadValue(object);
				const auto* uri = lua.Value.Get<std::string>();
				if (current && uri && !uri->empty())
				{
					changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [&](auto& candidate)
					{
						return DrawFileScriptSettings(*uri, candidate, canEdit, &Engine::ReadLuaScriptFields);
					});
					ImGui::PopID();
					return changed;
				}
			}
			const auto* binding = type ? type->FindProperty("scriptTypeId") : nullptr;
			const auto bindingValue = binding ? binding->TryReadValue(object).Value : reflection::ValueView{};
			const auto* id = bindingValue.Get<std::string>();
			auto settings = id ? Engine::NativeScriptRegistry::CreateSettings(*id) : Engine::NativeScriptRegistry::SettingsObject{};
			const auto* settingsType = registry && settings.view.IsValid() ? registry->FindType(settings.view.GetCppType()) : nullptr;
			if (id && current && settingsType)
			{
				Engine::NativeScriptComponent script;
				script.scriptTypeId = *id;
				script.settingsByType = *current;
				if (const auto* legacyProperty = type->FindProperty("floatSettings"))
				{
					const auto legacy = legacyProperty->TryReadValue(object);
					if (const auto* values = legacy.Value.Get<decltype(script.floatSettings)>())
						script.floatSettings = *values;
				}
				if (!Engine::NativeScriptRegistry::ReadSettings(script, settings.view))
					ImGui::TextDisabled("%s", LOCAL_CSTR("Inspector.ValueUnavailable"));
				else
					changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [&](auto& candidate)
					{
						if (!DrawPropertyTable(*settingsType, settings.view, registry)) return false;
						std::string json;
						if (!Engine::NativeScriptRegistry::WriteSettings(settings.view, json)) return false;
						candidate.insert_or_assign(*id, std::move(json));
						return true;
					});
			}
			else
				ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));
		}
		else if (const auto* enumeration = registry ? registry->FindEnum(read.Value) : nullptr)
		{
			changed = DrawInspectorEnum(property, object, *enumeration, read.Value, canEdit);
		}
		else if (const auto* current = read.Value.Get<std::string>())
		{
			const bool isUIFontFamily = object.Is<Engine::UITextComponent>() && property.Name == "fontFamily";
			if (object.Is<Engine::NativeScriptComponent>() && property.Name == "csharpScriptFile")
			{
				static const Editor::AssetPathPickerDesc picker{
					{ ICON_FA_FILE_CODE, ImVec4(0.60f, 0.48f, 1.0f, 1.0f), "C#" },
					[](const std::filesystem::path& path)
					{
						if (Engine::ToLowerWStr(path.extension().wstring()) != L".dll" ||
							!Engine::PlatformPath::ToVirtualUri(path).starts_with(L"Project://")) return false;
						auto config = path;
						config.replace_extension(L".runtimeconfig.json");
						std::error_code error;
						return std::filesystem::is_regular_file(config, error);
					}
				};
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[&](std::string& candidate) { return Editor::DrawInspectorAssetPathPicker(*current, candidate, picker, canEdit); });
			}
			else if (object.Is<Engine::NativeScriptComponent>() && property.Name == "luaScriptFile")
			{
				static const Editor::AssetPathPickerDesc picker{
					{ ICON_FA_FILE_CODE, ImVec4(0.50f, 0.70f, 1.0f, 1.0f), "Lua" },
					[](const std::filesystem::path& path)
					{
						return Engine::ToLowerWStr(path.extension().wstring()) == L".lua" &&
							Engine::PlatformPath::ToVirtualUri(path).starts_with(L"Project://");
					}
				};
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[&](std::string& candidate) { return Editor::DrawInspectorAssetPathPicker(*current, candidate, picker, canEdit); });
			}
			else if (object.Is<Engine::NativeScriptComponent>() && property.Name == "scriptTypeId")
			{
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[](std::string& candidate)
					{
						const auto none = LOCAL("EditorCommon.None");
						if (!ImGui::BeginCombo("##Value", candidate.empty() ? none.c_str() : candidate.c_str()))
							return false;
						const auto ids = Engine::NativeScriptRegistry::GetRegisteredIds();
						if (!candidate.empty() && std::find(ids.begin(), ids.end(), candidate) == ids.end())
							EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.NativeScriptUnavailable", candidate).c_str());
						if (ids.empty())
							EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoNativeScriptsRegistered"));
						bool selected = ImGui::Selectable(none.c_str(), candidate.empty());
						if (selected) candidate.clear();
						for (const auto& id : ids)
						{
							if (!ImGui::Selectable(id.c_str(), candidate == id)) continue;
							candidate = id;
							selected = true;
						}
						ImGui::EndCombo();
						return selected;
					});
			}
			else if (object.Is<Engine::EventBinding>() && property.Name == "event")
			{
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [](std::string& candidate)
				{
					return DrawNameChoiceCombo(candidate, Engine::EventBindingSystem::GetRegisteredEvents(), LOCAL("Inspector.EventBindingNoEvents"));
				});
			}
			else if (object.Is<Engine::EventBinding>() && property.Name == "target")
			{
				// 대상 후보는 같은 바인딩의 종류(kind)에 따라 달라진다.
				const auto* type = registry ? registry->FindType(object.GetCppType()) : nullptr;
				const auto* kindProperty = type ? type->FindProperty("kind") : nullptr;
				const auto kindValue = kindProperty ? kindProperty->TryReadValue(object).Value : reflection::ValueView{};
				const auto* kindPointer = kindValue.Get<Engine::EEventBindingKind>();
				const auto kind = kindPointer ? *kindPointer : Engine::EEventBindingKind::Function;
				const auto* targetEntityProperty = type ? type->FindProperty("targetEntity") : nullptr;
				const auto targetEntityValue = targetEntityProperty ? targetEntityProperty->TryReadValue(object).Value : reflection::ValueView{};
				const auto* targetEntity = targetEntityValue.Get<Engine::SceneEntityReference>();
				const std::uint64_t targetId = targetEntity ? targetEntity->PersistentId : 0;
				const auto emptyMessage = kind == Engine::EEventBindingKind::Function ? LOCAL("Inspector.EventBindingNoFunctions") :
					kind == Engine::EEventBindingKind::Script ? LOCAL("Inspector.EventBindingNoScriptMethods") :
					LOCAL("Inspector.EventBindingNoGraphEvents");
				// Graph·Script 후보는 이 바인딩이 붙은 엔티티의 그래프·스크립트에서 오므로 컴포넌트를 그리는 쪽이 준 함수로 얻는다.
				const auto choices = kind != Engine::EEventBindingKind::Function
					? (s_EventBindingGraphTags && *s_EventBindingGraphTags ? (*s_EventBindingGraphTags)(kind, targetId) : std::vector<std::string>{})
					: Engine::EventBindingSystem::GetTargetCandidates(kind);
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [&](std::string& candidate)
				{
					return DrawNameChoiceCombo(candidate, choices, emptyMessage);
				});
				// 콤보를 닫은 상태에서도 보이도록: 값이 있는데 목록에 없거나, 그래프·스크립트 후보가 하나도 없으면 경고한다.
				if (!current->empty() && std::find(choices.begin(), choices.end(), *current) == choices.end())
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), LOCAL_FMT("Inspector.EventBindingUnavailable", *current).c_str());
				else if (choices.empty() && kind != Engine::EEventBindingKind::Function)
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), emptyMessage.c_str());
			}
			else if (isUIFontFamily)
			{
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[](std::string& candidate) { return DrawInspectorFontFamily(candidate); });
			}
			else if (const auto metaPicker = Editor::AssetPickerRegistry::Find(InspectorMetadataText(property.Metadata, "AssetPicker")))
			{
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[&](std::string& candidate) { return Editor::DrawInspectorAssetPathPicker(*current, candidate, *metaPicker, canEdit); });
			}
			else if (s_BoneNameSkeleton != nullptr && GetReflectionDrawerBoolMetadata(property.Metadata, "BoneName", false))
			{
				changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
					[](std::string& candidate) { return DrawBoneNameCombo("##Value", candidate, s_BoneNameSkeleton); });
			}
			else
			{
				changed = DrawValueEditorWithCommit(*current, canEdit, false,
					[canEdit](std::string& candidate) { return DrawInspectorText(candidate, !canEdit); },
					[&](const std::string& candidate)
					{
						const auto error = property.TryWriteValue(object, reflection::ValueView::From(candidate));
						if (error != reflection::PropertyAccessError::None)
						{
							EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.WriteFailed", reflection::ToString(error)).c_str());
							return false;
						}
						return true;
					});
				// 목록으로 고를 수 없는 이유를 알려 준다. 스켈레톤이 없으면 이름을 직접 입력해야 한다.
				if (GetReflectionDrawerBoolMetadata(property.Metadata, "BoneName", false))
					ImGui::SetItemTooltip("%s", LOCAL_CSTR("Inspector.BoneNameNoSkeleton"));
			}
		}
		else if (const auto* current = read.Value.Get<std::wstring>();
			current && object.Is<Engine::TerrainFoliageVariant>() && property.Name == "ModelRoot")
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, DrawFoliageVariantNodeCombo);
		}
		else if (const auto* current = read.Value.Get<std::wstring>();
			current && s_BoneNameSkeleton != nullptr && GetReflectionDrawerBoolMetadata(property.Metadata, "BoneName", false))
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[](std::wstring& candidate)
				{
					auto name = Engine::Unicode::WideToUtf8(candidate);
					if (!DrawBoneNameCombo("##Value", name, s_BoneNameSkeleton)) return false;
					candidate = Engine::Unicode::Utf8ToWide(name);
					return true;
				});
		}
		else if (const auto* current = read.Value.Get<std::wstring>())
		{
			changed = DrawValueEditorWithCommit(*current, canEdit, false,
				[canEdit](std::wstring& candidate) { return DrawInspectorText(candidate, !canEdit); },
				[&](const std::wstring& candidate)
				{
					const auto error = property.TryWriteValue(object, reflection::ValueView::From(candidate));
					if (error != reflection::PropertyAccessError::None)
					{
						EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.WriteFailed", reflection::ToString(error)).c_str());
						return false;
					}
					return true;
				});
		}
		else if (const auto* current = read.Value.Get<std::filesystem::path>())
		{
			changed = DrawValueEditorWithCommit(*current, canEdit, false,
				[canEdit](std::filesystem::path& candidate) { return DrawInspectorPath(candidate, !canEdit); },
				[&](const std::filesystem::path& candidate)
				{
					const auto error = property.TryWriteValue(object, reflection::ValueView::From(candidate));
					if (error != reflection::PropertyAccessError::None)
					{
						EditorUI::TextWrappedDisabled(LOCAL_FMT("Inspector.WriteFailed", reflection::ToString(error)).c_str());
						return false;
					}
					return true;
				});
		}
		else if (const auto* current = read.Value.Get<bool>())
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[](bool& candidate) { return DrawValue(candidate); });
		}
		else if (const auto* current = read.Value.Get<std::int8_t>())
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_S8);
		else if (const auto* current = read.Value.Get<std::uint8_t>())
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_U8);
		else if (const auto* current = read.Value.Get<std::int16_t>())
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_S16);
		else if (const auto* current = read.Value.Get<std::uint16_t>())
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_U16);
		else if (const auto* current = read.Value.Get<std::int32_t>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_S32);
		}
		else if (const auto* current = read.Value.Get<std::uint32_t>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_U32);
		}
		else if (const auto* current = read.Value.Get<std::int64_t>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_S64);
		}
		else if (const auto* current = read.Value.Get<std::uint64_t>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_U64);
		}
		else if (const auto* current = read.Value.Get<float>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_Float);
		}
		else if (const auto* current = read.Value.Get<double>())
		{
			changed = DrawReflectionScalarProperty(property, object, *current, canEdit, ImGuiDataType_Double);
		}
		else if (const auto* current = read.Value.Get<glm::vec2>())
		{
			auto* settings = editSettings ? &editSettings->Vectors[property.Name] : nullptr;
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[&](glm::vec2& candidate)
				{ return DrawVectorComponents(property.Metadata, { glm::value_ptr(candidate), 2 }, settings); });
		}
		else if (const auto* current = read.Value.Get<glm::vec3>())
		{
			auto* vectorSettings = editSettings != nullptr ? &editSettings->Vectors[property.Name] : nullptr;

			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[&property, vectorSettings](glm::vec3& candidate)
				{
					return property.Metadata.Find("Color") ? ImGui::ColorEdit3("##Value", glm::value_ptr(candidate)) :
						DrawVector3(property.Metadata, candidate, vectorSettings);
				});
		}
		else if (const auto* current = read.Value.Get<glm::vec4>())
		{
			auto* vectorSettings = editSettings != nullptr ? &editSettings->Vectors[property.Name] : nullptr;

			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[&property, vectorSettings](glm::vec4& candidate)
				{
					return property.Metadata.Find("Color") ? ImGui::ColorEdit4("##Value", glm::value_ptr(candidate)) :
						DrawVector4(property.Metadata, candidate, vectorSettings);
				});
		}
		else if (const auto* current = read.Value.Get<glm::mat3>())
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[](glm::mat3& candidate) { return DrawInspectorMatrix(candidate); });
		else if (const auto* current = read.Value.Get<glm::mat4>())
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[](glm::mat4& candidate) { return DrawInspectorMatrix(candidate); });
		else if (const auto* current = read.Value.Get<glm::quat>())
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, [](glm::quat& candidate)
			{
				if (!ImGui::DragFloat4("##Value", glm::value_ptr(candidate), 0.01f)) return false;
				const float length = glm::length(candidate);
				if (!std::isfinite(length) || length < 1.0e-6f) return false;
				candidate /= length;
				return true;
			});
		}
#define INSPECTOR_RESOURCE(Type) \
		else if (const auto* current = read.Value.Get<Engine::ResourceHandle<Engine::Type>>()) \
		{ \
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit, \
				[&](auto& candidate) { return Editor::DrawInspectorResourcePicker(candidate, canEdit, true, nullptr, nullptr, &property); }); \
		}
		INSPECTOR_RESOURCE(Texture)
		INSPECTOR_RESOURCE(Sprite)
		INSPECTOR_RESOURCE(Mesh)
		INSPECTOR_RESOURCE(Model)
		INSPECTOR_RESOURCE(Material)
		INSPECTOR_RESOURCE(MaterialInstance)
		INSPECTOR_RESOURCE(MaterialInterface)
		INSPECTOR_RESOURCE(Skeleton)
		INSPECTOR_RESOURCE(Shader)
		INSPECTOR_RESOURCE(Animation)
		INSPECTOR_RESOURCE(AudioClip)
		INSPECTOR_RESOURCE(SpriteAnimation)
		INSPECTOR_RESOURCE(ParticleEffect)
		INSPECTOR_RESOURCE(CompositeEffect)
		INSPECTOR_RESOURCE(TerrainLayerAsset)
		INSPECTOR_RESOURCE(FoliageTypeAsset)
		INSPECTOR_RESOURCE(PhysicsMaterial)
#undef INSPECTOR_RESOURCE
		else if (const auto* current = read.Value.Get<entt::entity>())
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[&](entt::entity& candidate) { return DrawInspectorEntityPicker(candidate, canEdit); });
		}
		else if (const auto* current = read.Value.Get<Engine::SceneEntityReference>())
		{
			changed = DrawReflectionPropertyEditor(property, object, *current, canEdit,
				[&](Engine::SceneEntityReference& candidate) { return DrawInspectorSceneEntityReference(candidate, canEdit); });
		}
		else if (read.Value.Is<Engine::ColliderShape>() || read.Value.Is<Engine::Collider2DShape>())
		{
			ImGui::BeginDisabled(!canEdit);
			const auto edit = [&]<typename T>()
			{
				auto candidate = *read.Value.Get<T>();
				if (!DrawColliderShape(candidate, registry) || !canEdit) return false;
				return property.TryWriteValue(object, reflection::ValueView::From(candidate)) ==
					reflection::PropertyAccessError::None;
			};
			changed = read.Value.Is<Engine::ColliderShape>() ? edit.operator()<Engine::ColliderShape>() :
				edit.operator()<Engine::Collider2DShape>();
			ImGui::EndDisabled();
		}
		else if (const auto* curveValue = read.Value.Get<Engine::FloatCurve>())
		{
			ImGui::BeginDisabled(!canEdit);
			auto candidate = *curveValue;
			if (DrawFloatCurveField(candidate) && canEdit)
				changed = property.TryWriteValue(object, reflection::ValueView::From(candidate)) == reflection::PropertyAccessError::None;
			ImGui::EndDisabled();
		}
		else if (const auto* nested = registry ? registry->FindType(read.Value) : nullptr)
		{
			const auto view = canEdit ? property.TryEditObject(object).Object : nested->AsObject(read.Value);
			changed = view.IsValid() && DrawPropertyTable(*nested, view, registry, nullptr);
		}
		else if (property.IsContainer())
		{
			changed = DrawContainerPropertySection(property, object, registry, editSettings, nullptr);
		}
		else
		{
			const std::string preview = FormatReflectionDrawerValue(read.Value, registry);
			ImGui::TextUnformatted(preview.data(), preview.data() + preview.size());
			DrawClippedStringTooltip(preview);
		}

		ImGui::PopID();
		return changed;
	}
}
