#include "ReflectionPropertyDrawerInternal.h"
#include "InspectorListRegion.h"

namespace Editor::ReflectionDrawerDetail
{
		template<typename T, typename CommitFn>
		bool DrawInlineScalar(const T& current, bool canEdit, ImGuiDataType dataType, CommitFn commitValue)
		{
			const bool isFloating = std::is_floating_point_v<T>;
			const float dragSpeed = isFloating ? 0.05f : 1.0f;
			const char* format = isFloating ? "%.3f" : nullptr;
			return DrawValueEditorWithCommit(current, canEdit, true,
				[&](T& candidate)
				{
					return ImGui::DragScalar("##Value", dataType, &candidate, dragSpeed, nullptr, nullptr, format);
				},
				[&](const T& candidate)
				{
					if constexpr (std::is_floating_point_v<T>)
					{
						if (!std::isfinite(candidate)) return false;
					}
					return commitValue(reflection::ValueView::From(candidate));
				});
		}

		void DrawReadOnlyCellValue(const reflection::ValueView& value, const reflection::Registry* registry)
		{
			if (const auto* text = value.Get<std::string>())
			{
				std::string copy = *text;
				ImGui::SetNextItemWidth(-1.0f);
				DrawInspectorText(copy, true);
				return;
			}
			if (const auto* text = value.Get<std::wstring>())
			{
				std::wstring copy = *text;
				ImGui::SetNextItemWidth(-1.0f);
				DrawInspectorText(copy, true);
				return;
			}
			if (const auto* path = value.Get<std::filesystem::path>())
			{
				std::filesystem::path copy = *path;
				ImGui::SetNextItemWidth(-1.0f);
				DrawInspectorPath(copy, true);
				return;
			}

			const std::string preview = FormatReflectionDrawerValue(value, registry);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(preview.data(), preview.data() + preview.size());
			DrawClippedStringTooltip(preview);
		}

		bool DrawInlineValueView(const reflection::ValueView& value, const reflection::Registry* registry, bool canEdit,
			const std::function<bool(const reflection::ValueView&)>& commitValue,
			const std::function<bool(const reflection::EnumValue&)>& commitEnum)
		{
			if (const auto* enumeration = registry ? registry->FindEnum(value) : nullptr)
			{
				static const reflection::Metadata emptyMetadata;
				return DrawInspectorEnumValue(emptyMetadata, *enumeration, value, canEdit, commitEnum);
			}
			if (const auto* current = value.Get<std::string>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, false,
					[canEdit](std::string& candidate) { return DrawInspectorText(candidate, !canEdit); },
					[&](const std::string& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<std::wstring>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, false,
					[canEdit](std::wstring& candidate) { return DrawInspectorText(candidate, !canEdit); },
					[&](const std::wstring& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<std::filesystem::path>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, false,
					[canEdit](std::filesystem::path& candidate) { return DrawInspectorPath(candidate, !canEdit); },
					[&](const std::filesystem::path& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<bool>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[](bool& candidate) { return ReflectionPropertyDrawer::DrawValue(candidate); },
					[&](const bool& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<std::int8_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_S8, commitValue);
			if (const auto* current = value.Get<std::uint8_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_U8, commitValue);
			if (const auto* current = value.Get<std::int16_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_S16, commitValue);
			if (const auto* current = value.Get<std::uint16_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_U16, commitValue);
			if (const auto* current = value.Get<std::int32_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_S32, commitValue);
			if (const auto* current = value.Get<std::uint32_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_U32, commitValue);
			if (const auto* current = value.Get<std::int64_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_S64, commitValue);
			if (const auto* current = value.Get<std::uint64_t>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_U64, commitValue);
			if (const auto* current = value.Get<float>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_Float, commitValue);
			if (const auto* current = value.Get<double>()) return DrawInlineScalar(*current, canEdit, ImGuiDataType_Double, commitValue);
			if (const auto* current = value.Get<glm::vec2>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[](glm::vec2& candidate) { return ImGui::DragFloat2("##Value", glm::value_ptr(candidate), 0.05f); },
					[&](const glm::vec2& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<glm::vec3>())
			{
				static const reflection::Metadata emptyMetadata;
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[](glm::vec3& candidate) { return Editor::ReflectionPropertyDrawer::DrawVector3(emptyMetadata, candidate); },
					[&](const glm::vec3& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<glm::vec4>())
			{
				static const reflection::Metadata emptyMetadata;
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[](glm::vec4& candidate) { return Editor::ReflectionPropertyDrawer::DrawVector4(emptyMetadata, candidate); },
					[&](const glm::vec4& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<glm::quat>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[](glm::quat& candidate)
					{
						if (!ImGui::DragFloat4("##Value", glm::value_ptr(candidate), 0.01f)) return false;
						const float length = glm::length(candidate);
						if (!std::isfinite(length) || length < 1.0e-6f) return false;
						candidate /= length;
						return true;
					},
					[&](const glm::quat& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
#define INLINE_RESOURCE(Type) \
			if (const auto* current = value.Get<Engine::ResourceHandle<Engine::Type>>()) \
			{ \
				static constexpr char kInlineResourceId = 0; \
				return DrawValueEditorWithCommit(*current, canEdit, true, \
					[canEdit](auto& candidate) { return Editor::DrawInspectorResourcePicker(candidate, canEdit, true, nullptr, nullptr, &kInlineResourceId); }, \
					[&](const auto& candidate) { return commitValue(reflection::ValueView::From(candidate)); }); \
			}
			INLINE_RESOURCE(Texture)
			INLINE_RESOURCE(Sprite)
			INLINE_RESOURCE(Mesh)
			INLINE_RESOURCE(Model)
			INLINE_RESOURCE(Material)
			INLINE_RESOURCE(MaterialInstance)
			INLINE_RESOURCE(MaterialInterface)
			INLINE_RESOURCE(Skeleton)
			INLINE_RESOURCE(Shader)
			INLINE_RESOURCE(Animation)
			INLINE_RESOURCE(AudioClip)
			INLINE_RESOURCE(SpriteAnimation)
			INLINE_RESOURCE(ParticleEffect)
			INLINE_RESOURCE(CompositeEffect)
			INLINE_RESOURCE(TerrainLayerAsset)
			INLINE_RESOURCE(FoliageTypeAsset)
			INLINE_RESOURCE(PhysicsMaterial)
#undef INLINE_RESOURCE
			if (const auto* current = value.Get<entt::entity>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[canEdit](entt::entity& candidate) { return DrawInspectorEntityPicker(candidate, canEdit); },
					[&](const entt::entity& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}
			if (const auto* current = value.Get<Engine::SceneEntityReference>())
			{
				return DrawValueEditorWithCommit(*current, canEdit, true,
					[canEdit](Engine::SceneEntityReference& candidate)
					{
						const auto* scene = Engine::SceneManager::Get().GetCurrentScene();
						if (!scene) return false;
						const auto entity = scene->FindEntityById(candidate.PersistentId);
						entt::entity handle = entity ? entity.GetEntityHandle() : entt::null;
						if (!DrawInspectorEntityPicker(handle, canEdit, candidate.PersistentId != 0 && !entity)) return false;
						const auto* id = scene->GetRegistry().try_get<Engine::IDComponent>(handle);
						candidate.PersistentId = id ? id->id : 0;
						return true;
					},
					[&](const Engine::SceneEntityReference& candidate) { return commitValue(reflection::ValueView::From(candidate)); });
			}

			DrawReadOnlyCellValue(value, registry);
			return false;
		}

		const char* GetContainerKindLabel(const reflection::PropertyInfo& property)
		{
			switch (property.GetValueKind())
			{
			case reflection::PropertyValueKind::Vector: return "Vector";
			case reflection::PropertyValueKind::Array: return "Array";
			case reflection::PropertyValueKind::Set:
			case reflection::PropertyValueKind::UnorderedSet: return "Set";
			case reflection::PropertyValueKind::Map:
			case reflection::PropertyValueKind::UnorderedMap: return "Map";
			default: return "Container";
			}
		}

		bool SupportsTextParsedKey(std::type_index type)
		{
			return type == typeid(std::string) || type == typeid(std::wstring) ||
				type == typeid(std::filesystem::path) ||
				type == typeid(std::int32_t) || type == typeid(std::uint32_t) ||
				type == typeid(std::int64_t) || type == typeid(std::uint64_t) ||
				type == typeid(float) || type == typeid(double);
		}

		template<typename Fn>
		bool WithParsedValue(std::type_index type, const std::string& text, Fn&& fn)
		{
			if (type == typeid(std::string)) return fn(reflection::ValueView::From(text));
			if (type == typeid(std::wstring))
			{
				std::wstring wide;
				if (text.empty() || !Engine::Unicode::TryUtf8ToWide(text, wide)) return false;
				return fn(reflection::ValueView::From(wide));
			}
			if (type == typeid(std::filesystem::path))
			{
				const std::filesystem::path path = Engine::Utf8ToPath(text);
				return fn(reflection::ValueView::From(path));
			}
			try
			{
				if (type == typeid(std::int32_t))
				{
					const auto v = static_cast<std::int32_t>(std::stoi(text));
					return fn(reflection::ValueView::From(v));
				}
				if (type == typeid(std::uint32_t))
				{
					const auto v = static_cast<std::uint32_t>(std::stoul(text));
					return fn(reflection::ValueView::From(v));
				}
				if (type == typeid(std::int64_t))
				{
					const auto v = static_cast<std::int64_t>(std::stoll(text));
					return fn(reflection::ValueView::From(v));
				}
				if (type == typeid(std::uint64_t))
				{
					const auto v = static_cast<std::uint64_t>(std::stoull(text));
					return fn(reflection::ValueView::From(v));
				}
				if (type == typeid(float))
				{
					const float v = std::stof(text);
					return std::isfinite(v) && fn(reflection::ValueView::From(v));
				}
				if (type == typeid(double))
				{
					const double v = std::stod(text);
					return std::isfinite(v) && fn(reflection::ValueView::From(v));
				}
			}
			catch (...)
			{
				return false;
			}
			return false;
		}

		bool TryInsertDefaultMapEntryWithKey(const reflection::PropertyInfo& property,
			const reflection::ObjectView& object, const reflection::ValueView& key)
		{
			if (property.CanEmplaceMapValueObject())
				return property.TryEmplaceMapValueObject(object, key).Succeeded();
			if (!property.CanInsertMapEntry()) return false;

			const auto insertDefault = [&]<typename T>(const T& defaultValue)
			{
				return property.TryInsertMapEntry(object, key, reflection::ValueView::From(defaultValue)) ==
					reflection::PropertyAccessError::None;
			};

			const std::type_index mappedType = property.GetMapValueType();
			if (mappedType == typeid(std::string)) return insertDefault(std::string{});
			if (mappedType == typeid(std::wstring)) return insertDefault(std::wstring{});
			if (mappedType == typeid(std::filesystem::path)) return insertDefault(std::filesystem::path{});
			if (mappedType == typeid(bool)) return insertDefault(false);
			if (mappedType == typeid(std::int32_t)) return insertDefault(std::int32_t{ 0 });
			if (mappedType == typeid(std::uint32_t)) return insertDefault(std::uint32_t{ 0 });
			if (mappedType == typeid(std::int64_t)) return insertDefault(std::int64_t{ 0 });
			if (mappedType == typeid(std::uint64_t)) return insertDefault(std::uint64_t{ 0 });
			if (mappedType == typeid(float)) return insertDefault(0.0f);
			if (mappedType == typeid(double)) return insertDefault(0.0);
			if (mappedType == typeid(glm::vec2)) return insertDefault(glm::vec2(0.0f));
			if (mappedType == typeid(glm::vec3)) return insertDefault(glm::vec3(0.0f));
			if (mappedType == typeid(glm::vec4)) return insertDefault(glm::vec4(0.0f));
			return false;
		}

		const reflection::PropertyInfo* GetSingleInlinableProperty(const reflection::TypeInfo& elementType,
			const ReflectionObjectEditSettings* editSettings)
		{
			const reflection::PropertyInfo* candidate = nullptr;
			for (const auto& prop : elementType.Properties)
			{
				if (editSettings && editSettings->HiddenProperties.contains(prop.Name)) continue;
				if (!GetReflectionDrawerBoolMetadata(prop.Metadata, "Visible", true)) continue;
				if (prop.IsContainer() || prop.Metadata.Find("EditCondition") != nullptr) return nullptr;
				if (candidate != nullptr) return nullptr;
				candidate = &prop;
			}
			return candidate;
		}

		std::string BuildObjectSummary(const reflection::TypeInfo& type, const reflection::ObjectView& object,
			const reflection::Registry* registry)
		{
			std::string summary;
			int count = 0;
			const std::string unavailable = LocalizeInspectorText("Inspector.ValuePreviewUnavailable");
			for (const auto& prop : type.Properties)
			{
				const auto read = prop.TryReadValue(object);
				if (!read) continue;
				const std::string formatted = FormatReflectionDrawerValue(read.Value, registry);
				if (formatted.empty() || formatted == unavailable) continue;
				if (!summary.empty()) summary += ", ";
				summary += formatted;
				if (++count >= 2) break;
			}
			return summary;
		}

		std::string ShortTypeName(const std::string& qualifiedName)
		{
			if (const auto pos = qualifiedName.rfind("::"); pos != std::string::npos)
				return qualifiedName.substr(pos + 2);
			return qualifiedName;
		}

		bool DrawContainerPropertySection(const reflection::PropertyInfo& property,
			const reflection::ObjectView& object, const reflection::Registry* registry,
			ReflectionObjectEditSettings* editSettings, const char* fullWidthDisplayName)
		{
			const Engine::Model* foliageModel = s_FoliageVariantModel;
			// 식생 레이어와 식생 타입 편집기 모두 같은 객체의 ModelHandle에서 노드 후보를 얻는다.
			if ((object.Is<Engine::TerrainFoliageLayer>() || object.Is<Engine::FoliageTypeSettings>()) && property.Name == "ModelVariants")
			{
				foliageModel = nullptr;
				const auto* layerType = registry ? registry->FindType(object.GetCppType()) : nullptr;
				const auto* modelProperty = layerType ? layerType->FindProperty("ModelHandle") : nullptr;
				if (modelProperty)
				{
					const auto modelValue = modelProperty->TryReadValue(object);
					if (modelValue)
						if (const auto* handle = modelValue.Value.Get<Engine::ResourceHandle<Engine::Model>>())
							foliageModel = handle->Get();
				}
			}
			const FoliageVariantModelScope modelScope(foliageModel);

			const bool editable = GetReflectionDrawerBoolMetadata(property.Metadata, "Editable", false);
			bool readOnly = GetReflectionDrawerBoolMetadata(property.Metadata, "ReadOnly", false);
			if (editSettings)
			{
				const auto vector = editSettings->Vectors.find(property.Name);
				readOnly |= editSettings->ReadOnlyProperties.contains(property.Name) ||
					(vector != editSettings->Vectors.end() && vector->second.Locked);
			}
			const bool canEdit = editable && !readOnly && property.CanWrite() && !object.IsReadOnly();

			const auto sizeResult = property.TryGetSize(object);
			const std::size_t count = sizeResult ? sizeResult.Size : 0;
			const auto preview = sizeResult ? LOCAL_FMT("Inspector.ElementCount", count) : LOCAL("Inspector.SizeUnavailable");
			const char* kindLabel = GetContainerKindLabel(property);

			const bool isSet = property.IsSet();
			const bool isMap = property.IsMap();
			const bool canAddSequence = !isSet && !isMap && property.CanResize();
			const bool canAddSet = isSet && property.CanInsertSetElement() && SupportsTextParsedKey(property.GetElementCppType());
			const bool canAddMap = isMap && (property.CanInsertMapEntry() || property.CanEmplaceMapValueObject()) &&
				SupportsTextParsedKey(property.GetMapKeyType());
			const bool showAdd = canEdit && (canAddSequence || canAddSet || canAddMap);

			const std::string treeLabel = fullWidthDisplayName != nullptr
				? fmt::format("{}  [{}] {}###ContainerTree_{}", fullWidthDisplayName, kindLabel, preview, property.Name)
				: fmt::format("[{}] {}###ContainerTree_{}", kindLabel, preview, property.Name);

			const float rowStartX = ImGui::GetCursorPosX();
			const float rowAvailW = ImGui::GetContentRegionAvail().x;
			const float addBtnW = EditorUI::GetIconButtonSize(ICON_FA_PLUS, true).x;

			const bool nodeOpen = ImGui::TreeNodeEx(treeLabel.c_str(),
				ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap);
			if (fullWidthDisplayName != nullptr && ImGui::IsItemHovered() && !property.TypeName.empty())
				ImGui::SetTooltip("%s", property.TypeName.c_str());

			bool changed = false;
			if (showAdd)
			{
				if (rowAvailW > addBtnW + 8.0f)
					ImGui::SameLine(rowStartX + rowAvailW - addBtnW);
				else
					ImGui::SameLine();

				if (EditorUI::IconButton(("Add_" + property.Name).c_str(), ICON_FA_PLUS, "EditorCommon.Add",
					{ .Compact = true, .NoWrap = true }))
				{
					if (canAddSequence)
					{
						if (property.TryResize(object, count + 1) == reflection::PropertyAccessError::None)
							changed = true;
					}
					else
					{
						ImGui::OpenPopup("AddContainerEntry");
					}
				}
			}

			if (ImGui::BeginPopup("AddContainerEntry"))
			{
				static std::string s_FallbackInput;
				auto& text = editSettings ? editSettings->TextBuffers[property.Name] : s_FallbackInput;
				const bool submitted = ImGui::InputText("##NewEntry", &text, ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::SameLine();
				if ((submitted || ImGui::Button(LOCAL_CSTR("EditorCommon.Add"))) && canEdit)
				{
					bool inserted = false;
					if (isSet)
					{
						inserted = WithParsedValue(property.GetElementCppType(), text, [&](const reflection::ValueView& val)
						{
							return property.TryInsertSetElement(object, val) == reflection::PropertyAccessError::None;
						});
					}
					else if (isMap)
					{
						inserted = WithParsedValue(property.GetMapKeyType(), text, [&](const reflection::ValueView& key)
						{
							return TryInsertDefaultMapEntryWithKey(property, object, key);
						});
					}
					if (inserted)
					{
						changed = true;
						text.clear();
						ImGui::CloseCurrentPopup();
					}
				}
				ImGui::EndPopup();
			}

			if (nodeOpen)
			{
				const float fontSize = ImGui::GetFontSize();
				const float indentW = fullWidthDisplayName != nullptr ? fontSize * 0.75f : 0.0f;
				if (indentW > 0.0f) ImGui::Indent(indentW);

				// Terrain/spline/animation entries may each expand into many controls even
				// in a short list. A bounded auto-height region caps real height, not just count.
				const auto* owner = registry ? registry->FindType(object.GetCppType()) : nullptr;
				const auto ownerName = owner ? std::string_view(owner->QualifiedName) : std::string_view{};
				const bool richList =
					((ownerName == "Engine::TerrainComponent" || ownerName == "Engine::LandscapeComponent") &&
					 (property.Name == "Layers" || property.Name == "FoliageLayers")) ||
					((ownerName == "Engine::TerrainFoliageLayer" || ownerName == "Engine::FoliageTypeSettings") && property.Name == "ModelVariants") ||
					(ownerName == "Engine::AnimatorComponent" && property.Name == "layers") ||
					(ownerName == "Engine::SplineComponent" && property.Name == "Points");
				const bool scroll = fullWidthDisplayName != nullptr && (count > 8 || (richList && count > 0));
				if (Editor::ScopedInspectorListRegion list("ContainerList", scroll); list)
				{
					if (count == 0)
					{
						ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));
					}
					else
					{
						constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
							ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
						const float deleteWidth = EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x + fontSize * 0.4f;
						const std::string tableId = fmt::format("##ContainerTable_{}", property.Name);

						if (isSet)
						{
							const bool canErase = canEdit && property.CanEraseSetElement();
							const int columns = canErase ? 3 : 2;
							ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(fontSize * 0.3f, fontSize * 0.15f));
							if (ImGui::BeginTable(tableId.c_str(), columns, tableFlags))
							{
								ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, fontSize * 2.4f);
								ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Value"), ImGuiTableColumnFlags_WidthStretch);
								if (canErase)
									ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, deleteWidth);
								ImGui::TableHeadersRow();

								std::size_t toRemoveIndex = std::numeric_limits<std::size_t>::max();
								(void)property.TryForEachElement(object, [&](std::size_t index, const reflection::ValueView& elem) -> bool
								{
									ImGui::TableNextRow();
									ImGui::PushID(static_cast<int>(index));

									ImGui::TableSetColumnIndex(0);
									ImGui::AlignTextToFramePadding();
									ImGui::Text("[%zu]", index);

									ImGui::TableSetColumnIndex(1);
									DrawReadOnlyCellValue(elem, registry);

									if (canErase)
									{
										ImGui::TableSetColumnIndex(2);
										if (EditorUI::SmallIconButton("DelElem", ICON_FA_TRASH, "EditorCommon.Delete"))
											toRemoveIndex = index;
									}

									ImGui::PopID();
									return true;
								});

								ImGui::EndTable();

								if (canErase && toRemoveIndex < count)
								{
									(void)property.TryForEachElement(object, [&](std::size_t index, const reflection::ValueView& elem) -> bool
									{
										if (index != toRemoveIndex) return true;
										if (property.TryEraseSetElement(object, elem) == reflection::PropertyAccessError::None)
											changed = true;
										return false;
									});
								}
							}
							ImGui::PopStyleVar();
						}
						else if (isMap)
						{
							const bool canErase = canEdit && property.CanEraseMapEntry();
							const auto* valueType = registry ? registry->FindType(property.GetMapValueType()) : nullptr;
							const reflection::PropertyInfo* singleValueProp = valueType != nullptr
								? GetSingleInlinableProperty(*valueType, editSettings) : nullptr;
							const bool isMultiFieldObjectMap = (valueType != nullptr) && (singleValueProp == nullptr);

							if (isMultiFieldObjectMap)
							{
								const std::string shortName = ShortTypeName(valueType->QualifiedName);
								const float delBtnW = EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x;
								std::size_t toRemoveIndex = std::numeric_limits<std::size_t>::max();

								for (std::size_t i = 0; i < count; ++i)
								{
									const auto keyRead = property.TryReadMapKey(object, i);
									if (!keyRead) continue;

									ImGui::PushID(static_cast<int>(i));
									auto valueObj = (canEdit && property.CanEditMapValueObject())
										? property.TryEditMapValueObject(object, keyRead.Value).Object
										: [&]()
										{
											const auto valRead = property.TryReadMapValue(object, i);
											return valRead ? valueType->AsObject(valRead.Value) : reflection::ObjectView{};
										}();

									const std::string keyText = FormatReflectionDrawerValue(keyRead.Value, registry);
									const std::string summary = valueObj.IsValid() ? BuildObjectSummary(*valueType, valueObj, registry) : std::string{};
									const std::string entryLabel = summary.empty()
										? fmt::format("[{}] {}###MapObj_{}", keyText, shortName, i)
										: fmt::format("[{}] {} — {}###MapObj_{}", keyText, shortName, summary, i);

									const float entryX = ImGui::GetCursorPosX();
									const float entryAvailW = ImGui::GetContentRegionAvail().x;
									const bool entryOpen = ImGui::TreeNodeEx(entryLabel.c_str(),
										ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap);

									if (canErase)
									{
										if (entryAvailW > delBtnW + 8.0f)
											ImGui::SameLine(entryX + entryAvailW - delBtnW);
										else
											ImGui::SameLine();
										if (EditorUI::IconButton("DelElem", ICON_FA_TRASH, "EditorCommon.Delete",
											{ .Compact = true, .NoWrap = true }))
										{
											toRemoveIndex = i;
										}
									}

									if (entryOpen)
									{
										if (valueObj.IsValid())
											changed |= ReflectionPropertyDrawer::DrawPropertyTable(*valueType, valueObj, registry, editSettings);
										ImGui::TreePop();
									}
									ImGui::PopID();
								}

								if (canErase && toRemoveIndex < count)
								{
									if (const auto keyRead = property.TryReadMapKey(object, toRemoveIndex))
									{
										if (property.TryEraseMapEntry(object, keyRead.Value) == reflection::PropertyAccessError::None)
											changed = true;
									}
								}
							}
							else
							{
								const int columns = canErase ? 3 : 2;
								const std::string valueHeader = singleValueProp != nullptr
									? Editor::InspectorPropertyLabel(*singleValueProp)
									: LOCAL("EditorCommon.Value");
								ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(fontSize * 0.3f, fontSize * 0.15f));
								if (ImGui::BeginTable(tableId.c_str(), columns, tableFlags))
								{
									ImGui::TableSetupColumn(LOCAL_CSTR("Inspector.MapKey"), ImGuiTableColumnFlags_WidthStretch, 0.35f);
									ImGui::TableSetupColumn(valueHeader.c_str(), ImGuiTableColumnFlags_WidthStretch, 0.65f);
									if (canErase)
										ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, deleteWidth);
									ImGui::TableHeadersRow();

									std::size_t toRemoveIndex = std::numeric_limits<std::size_t>::max();
									for (std::size_t i = 0; i < count; ++i)
									{
										const auto keyRead = property.TryReadMapKey(object, i);
										if (!keyRead) continue;

										ImGui::TableNextRow();
										ImGui::PushID(static_cast<int>(i));

										ImGui::TableSetColumnIndex(0);
										ImGui::PushID("MapKey");
										DrawReadOnlyCellValue(keyRead.Value, registry);
										ImGui::PopID();

										ImGui::TableSetColumnIndex(1);
										ImGui::PushID("MapValue");
										if (valueType != nullptr && singleValueProp != nullptr)
										{
											auto valueObj = (canEdit && property.CanEditMapValueObject())
												? property.TryEditMapValueObject(object, keyRead.Value).Object
												: [&]()
												{
													const auto valRead = property.TryReadMapValue(object, i);
													return valRead ? valueType->AsObject(valRead.Value) : reflection::ObjectView{};
												}();
											if (valueObj.IsValid())
												changed |= ReflectionPropertyDrawer::DrawValue(*singleValueProp, valueObj, registry, editSettings);
										}
										else if (const auto valRead = property.TryReadMapValue(object, i))
										{
											const bool canEditVal = canEdit && property.CanWriteMapValue();
											changed |= DrawInlineValueView(valRead.Value, registry, canEditVal,
												[&](const reflection::ValueView& newVal)
												{
													return property.TryWriteMapValue(object, keyRead.Value, newVal) ==
														reflection::PropertyAccessError::None;
												},
												[](const reflection::EnumValue&) { return false; });
										}
										ImGui::PopID();

										if (canErase)
										{
											ImGui::TableSetColumnIndex(2);
											if (EditorUI::SmallIconButton("DelElem", ICON_FA_TRASH, "EditorCommon.Delete"))
												toRemoveIndex = i;
										}

										ImGui::PopID();
									}

									ImGui::EndTable();

									if (canErase && toRemoveIndex < count)
									{
										if (const auto keyRead = property.TryReadMapKey(object, toRemoveIndex))
										{
											if (property.TryEraseMapEntry(object, keyRead.Value) == reflection::PropertyAccessError::None)
												changed = true;
										}
									}
								}
								ImGui::PopStyleVar();
							}
						}
						else
						{
							const auto* elementType = registry ? registry->FindType(property.GetElementCppType()) : nullptr;
							const bool isObjectSequence = (elementType != nullptr) && property.CanEditElementObject();
							const reflection::PropertyInfo* singleElemProp = elementType != nullptr
								? GetSingleInlinableProperty(*elementType, editSettings) : nullptr;
							const bool isMultiFieldObjectSeq = (elementType != nullptr) && (singleElemProp == nullptr);
							const bool canErase = canEdit && property.CanErase();

							if (isMultiFieldObjectSeq)
							{
								const std::string shortName = ShortTypeName(elementType->QualifiedName);
								const float delBtnW = EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x;
								std::size_t toRemoveIndex = std::numeric_limits<std::size_t>::max();

								for (std::size_t i = 0; i < count; ++i)
								{
									ImGui::PushID(static_cast<int>(i));
									auto elemObj = (canEdit && isObjectSequence)
										? property.TryEditElementObject(object, i).Object
										: [&]()
										{
											const auto elemRead = property.TryReadElement(object, i);
											return elemRead ? elementType->AsObject(elemRead.Value) : reflection::ObjectView{};
										}();

									const std::string summary = elemObj.IsValid() ? BuildObjectSummary(*elementType, elemObj, registry) : std::string{};
									const std::string elementLabel = summary.empty()
										? fmt::format("[{}] {}###Element_{}", i, shortName, i)
										: fmt::format("[{}] {} — {}###Element_{}", i, shortName, summary, i);

									const float elemX = ImGui::GetCursorPosX();
									const float elemAvailW = ImGui::GetContentRegionAvail().x;
									const bool elemOpen = ImGui::TreeNodeEx(elementLabel.c_str(),
										ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap);

									if (canErase)
									{
										if (elemAvailW > delBtnW + 8.0f)
											ImGui::SameLine(elemX + elemAvailW - delBtnW);
										else
											ImGui::SameLine();
										if (EditorUI::IconButton("DelElem", ICON_FA_TRASH, "EditorCommon.Delete",
											{ .Compact = true, .NoWrap = true }))
										{
											toRemoveIndex = i;
										}
									}

									if (elemOpen)
									{
										if (elemObj.IsValid())
											changed |= ReflectionPropertyDrawer::DrawPropertyTable(*elementType, elemObj, registry, editSettings);
										ImGui::TreePop();
									}
									ImGui::PopID();
								}

								if (canErase && toRemoveIndex < count)
								{
									if (property.TryErase(object, toRemoveIndex) == reflection::PropertyAccessError::None)
										changed = true;
								}
							}
							else
							{
								const int columns = canErase ? 3 : 2;
								const std::string valueHeader = singleElemProp != nullptr
									? Editor::InspectorPropertyLabel(*singleElemProp)
									: LOCAL("EditorCommon.Value");
								ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(fontSize * 0.3f, fontSize * 0.15f));
								if (ImGui::BeginTable(tableId.c_str(), columns, tableFlags))
								{
									ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, fontSize * 2.4f);
									ImGui::TableSetupColumn(valueHeader.c_str(), ImGuiTableColumnFlags_WidthStretch);
									if (canErase)
										ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, deleteWidth);
									ImGui::TableHeadersRow();

									std::size_t toRemoveIndex = std::numeric_limits<std::size_t>::max();
									for (std::size_t i = 0; i < count; ++i)
									{
										ImGui::TableNextRow();
										ImGui::PushID(static_cast<int>(i));

										ImGui::TableSetColumnIndex(0);
										ImGui::AlignTextToFramePadding();
										ImGui::Text("[%zu]", i);

										ImGui::TableSetColumnIndex(1);
										if (elementType != nullptr && singleElemProp != nullptr)
										{
											auto elemObj = (canEdit && isObjectSequence)
												? property.TryEditElementObject(object, i).Object
												: [&]()
												{
													const auto elemRead = property.TryReadElement(object, i);
													return elemRead ? elementType->AsObject(elemRead.Value) : reflection::ObjectView{};
												}();
											if (elemObj.IsValid())
												changed |= ReflectionPropertyDrawer::DrawValue(*singleElemProp, elemObj, registry, editSettings);
										}
										else if (const auto elemRead = property.TryReadElement(object, i))
										{
											const bool canEditElem = canEdit && (property.CanWriteElement() ||
												(registry && registry->FindEnum(elemRead.Value) != nullptr));
											changed |= DrawInlineValueView(elemRead.Value, registry, canEditElem,
												[&](const reflection::ValueView& newVal)
												{
													return property.TryWriteElement(object, i, newVal) ==
														reflection::PropertyAccessError::None;
												},
												[&](const reflection::EnumValue& newEnum)
												{
													return property.TryWriteEnumElement(object, i, newEnum) ==
														reflection::PropertyAccessError::None;
												});
										}

										if (canErase)
										{
											ImGui::TableSetColumnIndex(2);
											if (EditorUI::SmallIconButton("DelElem", ICON_FA_TRASH, "EditorCommon.Delete"))
												toRemoveIndex = i;
										}

										ImGui::PopID();
									}

									ImGui::EndTable();

									if (canErase && toRemoveIndex < count)
									{
										if (property.TryErase(object, toRemoveIndex) == reflection::PropertyAccessError::None)
											changed = true;
									}
								}
								ImGui::PopStyleVar();
							}
						}
					}

				}
				if (indentW > 0.0f) ImGui::Unindent(indentW);
				ImGui::TreePop();
			}

			return changed;
		}
}
