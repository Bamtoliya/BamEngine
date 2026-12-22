#include "Editor_Includes.h"
#include "CurveCanvasWidget.h"
#include "Editor_Macros.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace EditorUI
{
	namespace
	{
		struct EasingEntry
		{
			Engine::EEasingType Type;
			const char* Key;
		};

		constexpr EasingEntry kEasingEntries[] = {
			{ Engine::EEasingType::Linear, "Engine::EEasingType.Linear" },
			{ Engine::EEasingType::QuadIn, "Engine::EEasingType.QuadIn" },
			{ Engine::EEasingType::QuadOut, "Engine::EEasingType.QuadOut" },
			{ Engine::EEasingType::QuadInOut, "Engine::EEasingType.QuadInOut" },
			{ Engine::EEasingType::CubicIn, "Engine::EEasingType.CubicIn" },
			{ Engine::EEasingType::CubicOut, "Engine::EEasingType.CubicOut" },
			{ Engine::EEasingType::CubicInOut, "Engine::EEasingType.CubicInOut" },
			{ Engine::EEasingType::QuartIn, "Engine::EEasingType.QuartIn" },
			{ Engine::EEasingType::QuartOut, "Engine::EEasingType.QuartOut" },
			{ Engine::EEasingType::QuartInOut, "Engine::EEasingType.QuartInOut" },
			{ Engine::EEasingType::QuintIn, "Engine::EEasingType.QuintIn" },
			{ Engine::EEasingType::QuintOut, "Engine::EEasingType.QuintOut" },
			{ Engine::EEasingType::QuintInOut, "Engine::EEasingType.QuintInOut" },
			{ Engine::EEasingType::SineIn, "Engine::EEasingType.SineIn" },
			{ Engine::EEasingType::SineOut, "Engine::EEasingType.SineOut" },
			{ Engine::EEasingType::SineInOut, "Engine::EEasingType.SineInOut" },
			{ Engine::EEasingType::CircIn, "Engine::EEasingType.CircIn" },
			{ Engine::EEasingType::CircOut, "Engine::EEasingType.CircOut" },
			{ Engine::EEasingType::CircInOut, "Engine::EEasingType.CircInOut" },
			{ Engine::EEasingType::ExpoIn, "Engine::EEasingType.ExpoIn" },
			{ Engine::EEasingType::ExpoOut, "Engine::EEasingType.ExpoOut" },
			{ Engine::EEasingType::ExpoInOut, "Engine::EEasingType.ExpoInOut" },
			{ Engine::EEasingType::ElasticIn, "Engine::EEasingType.ElasticIn" },
			{ Engine::EEasingType::ElasticOut, "Engine::EEasingType.ElasticOut" },
			{ Engine::EEasingType::ElasticInOut, "Engine::EEasingType.ElasticInOut" },
			{ Engine::EEasingType::BackIn, "Engine::EEasingType.BackIn" },
			{ Engine::EEasingType::BackOut, "Engine::EEasingType.BackOut" },
			{ Engine::EEasingType::BackInOut, "Engine::EEasingType.BackInOut" },
			{ Engine::EEasingType::BounceIn, "Engine::EEasingType.BounceIn" },
			{ Engine::EEasingType::BounceOut, "Engine::EEasingType.BounceOut" },
			{ Engine::EEasingType::BounceInOut, "Engine::EEasingType.BounceInOut" }
		};
	}

	CurveCanvasAxisRange ComputeAutoCurveAxisRange(const Engine::FloatCurve& curve, float minSpan)
	{
		CurveCanvasAxisRange range{};
		if (curve.IsEmpty()) return range;

		range.TimeMin = std::min(0.0f, curve.keys.front().time);
		range.TimeMax = std::max(1.0f, curve.keys.back().time);
		range.ValueMin = std::min(0.0f, curve.keys.front().value);
		range.ValueMax = std::max(1.0f, curve.keys.front().value);
		for (const auto& key : curve.keys)
		{
			range.TimeMin = std::min(range.TimeMin, key.time);
			range.TimeMax = std::max(range.TimeMax, key.time);
			range.ValueMin = std::min(range.ValueMin, key.value);
			range.ValueMax = std::max(range.ValueMax, key.value);
		}
		constexpr int probeCount = 32;
		const float probeSpan = std::max(range.TimeMax - range.TimeMin, 1e-4f);
		for (int i = 0; i < probeCount; ++i)
		{
			const float t = range.TimeMin + probeSpan * static_cast<float>(i) / static_cast<float>(probeCount - 1);
			const float v = curve.Evaluate(t, 0.0f);
			if (std::isfinite(v))
			{
				range.ValueMin = std::min(range.ValueMin, v);
				range.ValueMax = std::max(range.ValueMax, v);
			}
		}
		if (range.TimeMax - range.TimeMin < minSpan)
			range.TimeMax = range.TimeMin + minSpan;
		if (range.ValueMax - range.ValueMin < minSpan)
		{
			const float mid = 0.5f * (range.ValueMin + range.ValueMax);
			range.ValueMin = mid - 0.5f * minSpan;
			range.ValueMax = mid + 0.5f * minSpan;
		}
		return range;
	}

	bool DrawCurveCanvas(const char* id, Engine::FloatCurve& curve, int& selectedKeyIndex, ImVec2 size, const CurveCanvasOptions& options)
	{
		ImGui::PushID(id);
		const bool hasExternalScale = options.ExternalTimelineScale.has_value();
		const float padX = hasExternalScale ? 0.0f : (options.Compact ? ImGui::GetFontSize() * 0.5f : options.PaddingX);
		const float padY = options.Compact ? ImGui::GetFontSize() * 0.5f : options.PaddingY;
		const float width = std::max(size.x, padX * 2.0f + 8.0f);
		const float height = std::max(size.y, padY * 2.0f + 8.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 corner(origin.x + width, origin.y + height);
		const float innerW = std::max(width - padX * 2.0f, 4.0f);
		const float innerH = std::max(height - padY * 2.0f, 4.0f);

		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID buttonId = ImGui::GetID("##CurveCanvasButton");
		const ImGuiID rangeIds[4] = { ImGui::GetID("##R_T0"), ImGui::GetID("##R_T1"), ImGui::GetID("##R_V0"), ImGui::GetID("##R_V1") };
		const ImGuiID dragModeId = ImGui::GetID("##DragPart"); // 0: Key, -1: InTangent, 1: OutTangent
		const ImGuiID contextTimeId = ImGui::GetID("##CtxTime");
		const ImGuiID contextValId = ImGui::GetID("##CtxVal");

		CurveCanvasAxisRange range = options.FixedRange.has_value() ? *options.FixedRange : ComputeAutoCurveAxisRange(curve);
		if (!options.FixedRange.has_value() && ImGui::GetActiveID() == buttonId)
		{
			range.TimeMin = storage->GetFloat(rangeIds[0], range.TimeMin);
			range.TimeMax = storage->GetFloat(rangeIds[1], range.TimeMax);
			range.ValueMin = storage->GetFloat(rangeIds[2], range.ValueMin);
			range.ValueMax = storage->GetFloat(rangeIds[3], range.ValueMax);
		}

		const float keyTimeScale = std::max(options.KeyTimeScale, 1e-4f);
		const float tSpan = std::max(range.TimeMax - range.TimeMin, 1e-4f);
		const float vSpan = std::max(range.ValueMax - range.ValueMin, 1e-4f);

		const auto keyTimeToX = [&](float keyTime) -> float
		{
			if (hasExternalScale) return options.ExternalTimelineScale->ToX(keyTime * keyTimeScale);
			return origin.x + padX + ((keyTime - range.TimeMin) / tSpan) * innerW;
		};
		const auto valueToY = [&](float val) -> float
		{
			return corner.y - padY - ((val - range.ValueMin) / vSpan) * innerH;
		};
		const auto toScreen = [&](float keyTime, float val) -> ImVec2
		{
			return ImVec2(keyTimeToX(keyTime), valueToY(val));
		};
		const auto xToKeyTime = [&](float screenX) -> float
		{
			if (hasExternalScale) return options.ExternalTimelineScale->ToTime(screenX) / keyTimeScale;
			return range.TimeMin + std::clamp((screenX - origin.x - padX) / innerW, 0.0f, 1.0f) * tSpan;
		};
		const auto yToValue = [&](float screenY) -> float
		{
			return range.ValueMin + std::clamp((corner.y - padY - screenY) / innerH, 0.0f, 1.0f) * vSpan;
		};

		const float pxPerKeyTime = hasExternalScale
			? std::max(std::abs(options.ExternalTimelineScale->ToX(keyTimeScale) - options.ExternalTimelineScale->ToX(0.0f)), 1.0f)
			: (innerW / tSpan);
		const float pxPerValue = innerH / vSpan;

		ImGui::InvisibleButton("##CurveCanvasButton", ImVec2(width, height), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
		const bool hovered = ImGui::IsItemHovered();
		const bool active = ImGui::IsItemActive();
		if (!active && !options.FixedRange.has_value())
		{
			storage->SetFloat(rangeIds[0], range.TimeMin);
			storage->SetFloat(rangeIds[1], range.TimeMax);
			storage->SetFloat(rangeIds[2], range.ValueMin);
			storage->SetFloat(rangeIds[3], range.ValueMax);
		}
		if (selectedKeyIndex >= static_cast<int>(curve.keys.size())) selectedKeyIndex = -1;

		auto* drawList = ImGui::GetWindowDrawList();
		if (options.Compact)
		{
			drawList->AddRectFilled(origin, corner, ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
		}
		else
		{
			drawList->AddRectFilled(origin, corner, IM_COL32(28, 30, 36, 255), hasExternalScale ? 0.0f : 4.0f);
			drawList->AddRect(origin, corner, IM_COL32(55, 60, 72, 255), hasExternalScale ? 0.0f : 4.0f);
		}
		drawList->PushClipRect(origin, corner, true);

		if (hasExternalScale)
		{
			const auto& ext = *options.ExternalTimelineScale;
			const float safeWidth = std::max(ext.Width, 1.0f);
			const float safeSpan = std::max(ext.Span, 1e-4f);
			const float minTick = safeSpan * ImGui::GetFontSize() / safeWidth;
			float tick = 1.0f / std::max(1.0f, options.TimelineFps);
			while (tick < minTick) tick *= 2.0f;
			float labelStep = tick * 4.0f;
			const float labelWidth = ImGui::CalcTextSize("0000  00.00s").x;
			while ((labelStep / safeSpan) * safeWidth < labelWidth) labelStep *= 2.0f;

			const int firstIdx = static_cast<int>(std::floor(ext.Start / tick));
			const int lastIdx = static_cast<int>(std::ceil((ext.Start + safeSpan) / tick));
			const int majorMultiple = std::max(1, static_cast<int>(std::round(labelStep / tick)));
			for (int idx = firstIdx; idx <= lastIdx; ++idx)
			{
				const float tGrid = static_cast<float>(idx) * tick;
				const float gx = ext.ToX(tGrid);
				if (gx < origin.x || gx > corner.x) continue;
				const bool isMajor = (idx % majorMultiple) == 0;
				drawList->AddLine(ImVec2(gx, origin.y), ImVec2(gx, corner.y), isMajor ? TimelineGridMajor : TimelineGridMinor);
			}
		}

		// 가로·세로 가이드 라인
		if (options.Compact)
		{
			for (const float guide : { 0.0f, 1.0f })
			{
				const float y = valueToY(guide);
				drawList->AddLine(ImVec2(origin.x, y), ImVec2(corner.x, y), ImGui::GetColorU32(ImGuiCol_Border));
			}
		}
		else
		{
			const float midVal = 0.5f * (range.ValueMin + range.ValueMax);
			const std::array<float, 3> vGuides = { range.ValueMin, (range.ValueMin <= 1.0f && range.ValueMax >= 1.0f) ? 1.0f : midVal, range.ValueMax };
			for (const float vGuide : vGuides)
			{
				const float y = valueToY(vGuide);
				drawList->AddLine(ImVec2(origin.x, y), ImVec2(corner.x, y), std::abs(vGuide - 1.0f) < 1e-3f || std::abs(vGuide) < 1e-3f ? IM_COL32(85, 92, 108, 220) : IM_COL32(45, 48, 58, 200));
				if (options.ShowAxisLabels)
				{
					char buf[32];
					std::snprintf(buf, sizeof(buf), "%.2f", vGuide);
					drawList->AddText(ImVec2(origin.x + 4.0f, std::clamp(y - 13.0f, origin.y + 2.0f, corner.y - 15.0f)), IM_COL32(140, 146, 162, 195), buf);
				}
			}
			if (!hasExternalScale)
			{
				for (int step = 0; step <= 4; ++step)
				{
					const float tGuide = range.TimeMin + tSpan * (0.25f * static_cast<float>(step));
					const float x = keyTimeToX(tGuide);
					drawList->AddLine(ImVec2(x, origin.y), ImVec2(x, corner.y), (step == 0 || step == 4) ? IM_COL32(80, 85, 100, 255) : IM_COL32(45, 48, 58, 255));
					if (options.ShowAxisLabels)
					{
						char buf[32];
						std::snprintf(buf, sizeof(buf), "%.2f", tGuide);
						drawList->AddText(ImVec2(x - 12.0f, corner.y - 17.0f), IM_COL32(140, 145, 160, 200), buf);
					}
				}
			}
		}

		// 샘플링 구간 결정 (외부 타임라인 모드에서는 현재 보이는 시간 구간만 고해상도로 샘플링)
		float sampleStart = range.TimeMin;
		float sampleEnd = range.TimeMax;
		if (hasExternalScale)
		{
			sampleStart = options.ExternalTimelineScale->Start / keyTimeScale;
			sampleEnd = (options.ExternalTimelineScale->Start + std::max(options.ExternalTimelineScale->Span, 1e-4f)) / keyTimeScale;
			if (options.ClampKeyTimeToDomain)
			{
				sampleStart = std::clamp(sampleStart, options.DomainTimeMin, options.DomainTimeMax);
				sampleEnd = std::clamp(sampleEnd, options.DomainTimeMin, options.DomainTimeMax);
			}
			if (sampleEnd <= sampleStart + 1e-5f) sampleEnd = sampleStart + 1e-3f;
		}

		constexpr int kSamples = 128;
		std::array<ImVec2, kSamples + 1> curvePoints{};
		const float defaultVal = curve.IsEmpty() ? 0.0f : curve.keys.front().value;
		for (int i = 0; i <= kSamples; ++i)
		{
			const float t = sampleStart + (sampleEnd - sampleStart) * (static_cast<float>(i) / static_cast<float>(kSamples));
			curvePoints[i] = toScreen(t, curve.Evaluate(t, defaultVal));
		}

		if (options.ShowFillSilhouette && !options.Compact)
		{
			const float baseLineVal = std::clamp(0.0f, range.ValueMin, range.ValueMax);
			const float zeroY = valueToY(baseLineVal);
			for (int i = 0; i < kSamples; ++i)
			{
				drawList->AddQuadFilled(ImVec2(curvePoints[i].x, zeroY), curvePoints[i],
					curvePoints[i + 1], ImVec2(curvePoints[i + 1].x, zeroY), options.FillColor);
			}
		}
		const ImU32 polyColor = options.Compact ? ImGui::GetColorU32(ImGuiCol_PlotLines) : options.LineColor;
		drawList->AddPolyline(curvePoints.data(), kSamples + 1, polyColor, ImDrawFlags_None, options.Compact ? 1.6f : 2.1f);

		// 탄젠트 핸들 화면 좌표 계산 헬퍼
		constexpr float kTangentArmLength = 34.0f;
		const auto computeTangentHandle = [&](const ImVec2& keyPos, float slope, float dirSign) -> ImVec2
		{
			const float vx = dirSign * pxPerKeyTime;
			const float vy = -dirSign * slope * pxPerValue;
			const float len = std::sqrt(vx * vx + vy * vy);
			if (len <= 1e-5f) return ImVec2(keyPos.x + dirSign * kTangentArmLength, keyPos.y);
			return ImVec2(keyPos.x + (vx / len) * kTangentArmLength, keyPos.y + (vy / len) * kTangentArmLength);
		};

		auto& input = Engine::InputManager::Get();
		const auto mouse = input.GetScreenMousePosition();
		const float hitRadius = options.Compact ? ImGui::GetFontSize() * 0.5f : 8.0f;

		int hoveredTangentDir = 0;
		if (hovered && options.ShowTangentHandles && !options.Compact &&
			selectedKeyIndex >= 0 && selectedKeyIndex < static_cast<int>(curve.keys.size()))
		{
			const auto& selKey = curve.keys[selectedKeyIndex];
			if (selKey.interpMode == Engine::ECurveInterpMode::CubicBezier)
			{
				const ImVec2 keyPos = toScreen(selKey.time, selKey.value);
				if (selectedKeyIndex > 0)
				{
					const ImVec2 pIn = computeTangentHandle(keyPos, selKey.inTangent, -1.0f);
					if ((pIn.x - mouse.x) * (pIn.x - mouse.x) + (pIn.y - mouse.y) * (pIn.y - mouse.y) <= 49.0f)
						hoveredTangentDir = -1;
				}
				if (hoveredTangentDir == 0 && selectedKeyIndex + 1 < static_cast<int>(curve.keys.size()))
				{
					const ImVec2 pOut = computeTangentHandle(keyPos, selKey.outTangent, 1.0f);
					if ((pOut.x - mouse.x) * (pOut.x - mouse.x) + (pOut.y - mouse.y) * (pOut.y - mouse.y) <= 49.0f)
						hoveredTangentDir = 1;
				}
			}
		}

		int hoveredKey = -1;
		if (hovered && hoveredTangentDir == 0)
		{
			for (int i = 0; i < static_cast<int>(curve.keys.size()); ++i)
			{
				const ImVec2 p = toScreen(curve.keys[i].time, curve.keys[i].value);
				if ((p.x - mouse.x) * (p.x - mouse.x) + (p.y - mouse.y) * (p.y - mouse.y) <= hitRadius * hitRadius)
				{
					hoveredKey = i;
					break;
				}
			}
		}

		bool changed = false;
		if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
		{
			if (hoveredTangentDir != 0)
			{
				storage->SetInt(dragModeId, hoveredTangentDir);
			}
			else
			{
				selectedKeyIndex = hoveredKey;
				storage->SetInt(dragModeId, 0);
			}
		}

		const int activeDragPart = storage->GetInt(dragModeId, 0);
		if (active && selectedKeyIndex >= 0 && selectedKeyIndex < static_cast<int>(curve.keys.size()) &&
			input.IsMouseButtonDragging(Engine::EMouseButton::Left, 0.0f))
		{
			auto& key = curve.keys[selectedKeyIndex];
			if (activeDragPart != 0 && key.interpMode == Engine::ECurveInterpMode::CubicBezier)
			{
				const ImVec2 keyPos = toScreen(key.time, key.value);
				float newSlope = 0.0f;
				if (activeDragPart > 0)
				{
					const float dx = std::max(mouse.x - keyPos.x, 2.0f);
					const float dy = keyPos.y - mouse.y;
					newSlope = std::clamp((dy / pxPerValue) / (dx / pxPerKeyTime), -50.0f, 50.0f);
				}
				else
				{
					const float dx = std::max(keyPos.x - mouse.x, 2.0f);
					const float dy = mouse.y - keyPos.y;
					newSlope = std::clamp((dy / pxPerValue) / (dx / pxPerKeyTime), -50.0f, 50.0f);
				}

				if (key.tangentMode == Engine::ETangentMode::AutoClamped)
					key.tangentMode = Engine::ETangentMode::Aligned;

				if (key.tangentMode == Engine::ETangentMode::Broken || input.IsAltPressed())
				{
					key.tangentMode = Engine::ETangentMode::Broken;
					if (activeDragPart > 0) key.outTangent = newSlope;
					else key.inTangent = newSlope;
				}
				else
				{
					key.inTangent = newSlope;
					key.outTangent = newSlope;
				}
				changed = true;
			}
			else if (activeDragPart == 0)
			{
				const float domainMin = options.ClampKeyTimeToDomain ? options.DomainTimeMin : range.TimeMin;
				const float domainMax = options.ClampKeyTimeToDomain ? options.DomainTimeMax : range.TimeMax;
				const float minT = (selectedKeyIndex > 0) ? std::max(domainMin, curve.keys[selectedKeyIndex - 1].time + 0.001f) : domainMin;
				const float maxT = (selectedKeyIndex + 1 < static_cast<int>(curve.keys.size()))
					? std::min(domainMax, curve.keys[selectedKeyIndex + 1].time - 0.001f) : domainMax;
				const float newT = std::clamp(xToKeyTime(mouse.x), minT, std::max(minT, maxT));
				float newV = yToValue(mouse.y);
				if (options.ClampKeyValue) newV = std::clamp(newV, options.ClampValueMin, options.ClampValueMax);
				if (newT != key.time || newV != key.value)
				{
					key.time = newT;
					key.value = newV;
					curve.RecomputeAutoTangents();
					changed = true;
				}
			}
		}

		// 빈 공간 더블클릭: 키 추가
		if (hovered && hoveredKey < 0 && hoveredTangentDir == 0 && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
		{
			float addT = xToKeyTime(mouse.x);
			if (options.ClampKeyTimeToDomain) addT = std::clamp(addT, options.DomainTimeMin, options.DomainTimeMax);
			float addV = yToValue(mouse.y);
			if (options.ClampKeyValue) addV = std::clamp(addV, options.ClampValueMin, options.ClampValueMax);
			selectedKeyIndex = curve.AddKey(addT, addV, Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
			changed = true;
		}

		// 우클릭 컨텍스트 메뉴 (키 위 / 빈 캔버스)
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
		{
			if (hoveredKey >= 0)
			{
				selectedKeyIndex = hoveredKey;
				ImGui::OpenPopup("##CurveKeyContextMenu");
			}
			else
			{
				float addT = xToKeyTime(mouse.x);
				if (options.ClampKeyTimeToDomain) addT = std::clamp(addT, options.DomainTimeMin, options.DomainTimeMax);
				float addV = yToValue(mouse.y);
				if (options.ClampKeyValue) addV = std::clamp(addV, options.ClampValueMin, options.ClampValueMax);
				storage->SetFloat(contextTimeId, addT);
				storage->SetFloat(contextValId, addV);
				ImGui::OpenPopup("##CurveEmptyContextMenu");
			}
		}

		if (ImGui::BeginPopup("##CurveEmptyContextMenu"))
		{
			if (ImGui::MenuItem(LOCAL_CSTR("Timeline.AddCurveKey")))
			{
				selectedKeyIndex = curve.AddKey(storage->GetFloat(contextTimeId, 0.0f), storage->GetFloat(contextValId, 1.0f),
					Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
				changed = true;
			}
			ImGui::EndPopup();
		}

		if (ImGui::BeginPopup("##CurveKeyContextMenu"))
		{
			if (selectedKeyIndex >= 0 && selectedKeyIndex < static_cast<int>(curve.keys.size()))
			{
				auto& key = curve.keys[selectedKeyIndex];
				if (ImGui::MenuItem(LOCAL_CSTR("EditorCommon.Delete")))
				{
					curve.RemoveKey(static_cast<std::size_t>(selectedKeyIndex));
					selectedKeyIndex = -1;
					changed = true;
				}
				else
				{
					ImGui::Separator();
					if (ImGui::MenuItem(LOCAL_CSTR("Engine::ECurveInterpMode.CubicBezier"), nullptr, key.interpMode == Engine::ECurveInterpMode::CubicBezier))
					{
						key.interpMode = Engine::ECurveInterpMode::CubicBezier;
						curve.RecomputeAutoTangents();
						changed = true;
					}
					if (ImGui::MenuItem(LOCAL_CSTR("Engine::ECurveInterpMode.Linear"), nullptr, key.interpMode == Engine::ECurveInterpMode::Linear))
					{
						key.interpMode = Engine::ECurveInterpMode::Linear;
						changed = true;
					}
					if (ImGui::MenuItem(LOCAL_CSTR("Engine::ECurveInterpMode.Constant"), nullptr, key.interpMode == Engine::ECurveInterpMode::Constant))
					{
						key.interpMode = Engine::ECurveInterpMode::Constant;
						changed = true;
					}
					if (key.interpMode == Engine::ECurveInterpMode::CubicBezier)
					{
						ImGui::Separator();
						if (ImGui::MenuItem(LOCAL_CSTR("Engine::ETangentMode.AutoClamped"), nullptr, key.tangentMode == Engine::ETangentMode::AutoClamped))
						{
							key.tangentMode = Engine::ETangentMode::AutoClamped;
							curve.RecomputeAutoTangents();
							changed = true;
						}
						if (ImGui::MenuItem(LOCAL_CSTR("Engine::ETangentMode.Aligned"), nullptr, key.tangentMode == Engine::ETangentMode::Aligned))
						{
							key.tangentMode = Engine::ETangentMode::Aligned;
							key.outTangent = key.inTangent;
							changed = true;
						}
						if (ImGui::MenuItem(LOCAL_CSTR("Engine::ETangentMode.Broken"), nullptr, key.tangentMode == Engine::ETangentMode::Broken))
						{
							key.tangentMode = Engine::ETangentMode::Broken;
							changed = true;
						}
						if (ImGui::MenuItem(LOCAL_CSTR("VFXEditor.FlattenTangents")))
						{
							key.tangentMode = Engine::ETangentMode::Aligned;
							key.inTangent = 0.0f;
							key.outTangent = 0.0f;
							changed = true;
						}
					}
				}
			}
			ImGui::EndPopup();
		}

		// 선택된 키 탄젠트 핸들 그리기
		if (options.ShowTangentHandles && !options.Compact &&
			selectedKeyIndex >= 0 && selectedKeyIndex < static_cast<int>(curve.keys.size()))
		{
			const auto& selKey = curve.keys[selectedKeyIndex];
			if (selKey.interpMode == Engine::ECurveInterpMode::CubicBezier)
			{
				const ImVec2 keyPos = toScreen(selKey.time, selKey.value);
				const bool isAuto = selKey.tangentMode == Engine::ETangentMode::AutoClamped;
				const ImU32 armCol = isAuto ? IM_COL32(120, 190, 235, 140) : IM_COL32(95, 215, 255, 235);
				if (selectedKeyIndex > 0)
				{
					const ImVec2 pIn = computeTangentHandle(keyPos, selKey.inTangent, -1.0f);
					drawList->AddLine(keyPos, pIn, armCol, 1.5f);
					drawList->AddCircleFilled(pIn, hoveredTangentDir == -1 ? 4.8f : 3.8f, armCol);
				}
				if (selectedKeyIndex + 1 < static_cast<int>(curve.keys.size()))
				{
					const ImVec2 pOut = computeTangentHandle(keyPos, selKey.outTangent, 1.0f);
					drawList->AddLine(keyPos, pOut, armCol, 1.5f);
					drawList->AddCircleFilled(pOut, hoveredTangentDir == 1 ? 4.8f : 3.8f, armCol);
				}
			}
		}

		// 키프레임 점 렌더링
		for (int i = 0; i < static_cast<int>(curve.keys.size()); ++i)
		{
			const ImVec2 p = toScreen(curve.keys[i].time, curve.keys[i].value);
			const bool isSelected = (i == selectedKeyIndex);
			const bool isHovered = (i == hoveredKey);
			if (options.Compact)
			{
				drawList->AddCircleFilled(p, (isSelected || isHovered) ? 5.0f : 3.5f,
					ImGui::GetColorU32((isSelected || isHovered) ? ImGuiCol_PlotLinesHovered : ImGuiCol_Text));
			}
			else
			{
				if (isSelected) drawList->AddCircle(p, 7.2f, IM_COL32(255, 255, 255, 255), 16, 1.8f);
				drawList->AddCircleFilled(p, isSelected ? 5.2f : (isHovered ? 4.8f : 4.0f),
					isSelected ? IM_COL32(255, 230, 80, 255) : (isHovered ? IM_COL32(255, 255, 255, 235) : IM_COL32(205, 212, 228, 225)));
			}
		}

		// 외부 타임라인 플레이헤드 및 현재 평가값 점 표시
		if (hasExternalScale && options.PlayheadTimelineTime.has_value())
		{
			const float playTime = *options.PlayheadTimelineTime;
			const float playX = options.ExternalTimelineScale->ToX(playTime);
			if (playX >= origin.x && playX <= corner.x)
			{
				const float evalVal = curve.Evaluate(playTime / keyTimeScale, defaultVal);
				const float evalY = valueToY(evalVal);
				drawList->AddCircleFilled(ImVec2(playX, evalY), 4.2f, TimelinePlayheadColor);
			}
		}

		if (hoveredKey >= 0 && !active)
			ImGui::SetTooltip("%.3f, %.3f", curve.keys[hoveredKey].time * keyTimeScale, curve.keys[hoveredKey].value);

		drawList->PopClipRect();
		ImGui::PopID();
		return changed;
	}

	bool DrawCurveKeyDetailEditor(const char* id, Engine::FloatCurve& curve, int& selectedKeyIndex, float minTimeBound, float maxTimeBound)
	{
		if (selectedKeyIndex < 0 || selectedKeyIndex >= static_cast<int>(curve.keys.size()))
		{
			TextWrappedDisabled(LOCAL_CSTR("Inspector.CurveEditHint"));
			return false;
		}

		ImGui::PushID(id);
		auto& key = curve.keys[selectedKeyIndex];
		const float minT = (selectedKeyIndex > 0) ? std::max(minTimeBound, curve.keys[selectedKeyIndex - 1].time + 0.001f) : minTimeBound;
		const float maxT = (selectedKeyIndex + 1 < static_cast<int>(curve.keys.size()))
			? std::min(maxTimeBound, curve.keys[selectedKeyIndex + 1].time - 0.001f) : maxTimeBound;

		ImGui::Text(ICON_FA_KEY " %s #%d", LOCAL_CSTR("STRUCT_CURVE_KEY"), selectedKeyIndex + 1);
		ImGui::SameLine(std::max(0.0f, ImGui::GetContentRegionAvail().x - 20.0f));
		if (SmallIconButton("DeleteCurveKey", ICON_FA_TRASH, "EditorCommon.Delete") && curve.RemoveKey(static_cast<std::size_t>(selectedKeyIndex)))
		{
			selectedKeyIndex = -1;
			ImGui::PopID();
			return true;
		}

		bool changed = false;
		if (BeginPropertyTable("CurveKeyDetailTable", InspectorPropertyTableStyle()))
		{
			PropertyRow("PROP_TIME");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##Time", &key.time, 0.01f, minT, std::max(minT, maxT), "%.3f", ImGuiSliderFlags_AlwaysClamp))
			{
				curve.RecomputeAutoTangents();
				changed = true;
			}

			PropertyRow("PROP_VALUE");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::DragFloat("##Value", &key.value, 0.01f, 0.0f, 0.0f, "%.3f"))
			{
				curve.RecomputeAutoTangents();
				changed = true;
			}

			PropertyRow("PROP_INTERP_MODE");
			ImGui::SetNextItemWidth(-FLT_MIN);
			constexpr struct { Engine::ECurveInterpMode Mode; const char* Key; } interpModes[] = {
				{ Engine::ECurveInterpMode::Constant, "Engine::ECurveInterpMode.Constant" },
				{ Engine::ECurveInterpMode::Linear, "Engine::ECurveInterpMode.Linear" },
				{ Engine::ECurveInterpMode::CubicBezier, "Engine::ECurveInterpMode.CubicBezier" }
			};
			const char* currentInterpKey = "EditorCommon.Unknown";
			for (const auto& entry : interpModes) if (entry.Mode == key.interpMode) { currentInterpKey = entry.Key; break; }
			if (ImGui::BeginCombo("##InterpMode", LOCAL_CSTR(currentInterpKey)))
			{
				for (const auto& entry : interpModes)
				{
					const bool isSel = (entry.Mode == key.interpMode);
					if (ImGui::Selectable(LOCAL_CSTR(entry.Key), isSel) && !isSel)
					{
						key.interpMode = entry.Mode;
						curve.RecomputeAutoTangents();
						changed = true;
					}
					if (isSel) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			if (key.interpMode == Engine::ECurveInterpMode::CubicBezier)
			{
				PropertyRow("PROP_TANGENT_MODE");
				ImGui::SetNextItemWidth(-FLT_MIN);
				constexpr struct { Engine::ETangentMode Mode; const char* Key; } tangentModes[] = {
					{ Engine::ETangentMode::AutoClamped, "Engine::ETangentMode.AutoClamped" },
					{ Engine::ETangentMode::Aligned, "Engine::ETangentMode.Aligned" },
					{ Engine::ETangentMode::Broken, "Engine::ETangentMode.Broken" },
					{ Engine::ETangentMode::Free, "Engine::ETangentMode.Free" }
				};
				const char* currentTanKey = "Engine::ETangentMode.Free";
				for (const auto& entry : tangentModes) if (entry.Mode == key.tangentMode) { currentTanKey = entry.Key; break; }
				if (ImGui::BeginCombo("##TangentMode", LOCAL_CSTR(currentTanKey)))
				{
					for (const auto& entry : tangentModes)
					{
						const bool isSel = (entry.Mode == key.tangentMode);
						if (ImGui::Selectable(LOCAL_CSTR(entry.Key), isSel) && !isSel)
						{
							key.tangentMode = entry.Mode;
							if (entry.Mode == Engine::ETangentMode::Aligned) key.outTangent = key.inTangent;
							curve.RecomputeAutoTangents();
							changed = true;
						}
						if (isSel) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}

				const bool autoLocked = (key.tangentMode == Engine::ETangentMode::AutoClamped);
				ImGui::BeginDisabled(autoLocked);
				PropertyRow("PROP_IN_TANGENT");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::DragFloat("##InTan", &key.inTangent, 0.05f, 0.0f, 0.0f, "%.2f"))
				{
					if (key.tangentMode == Engine::ETangentMode::Aligned) key.outTangent = key.inTangent;
					changed = true;
				}

				PropertyRow("PROP_OUT_TANGENT");
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::DragFloat("##OutTan", &key.outTangent, 0.05f, 0.0f, 0.0f, "%.2f"))
				{
					if (key.tangentMode == Engine::ETangentMode::Aligned) key.inTangent = key.outTangent;
					changed = true;
				}
				ImGui::EndDisabled();
			}

			EndPropertyTable();
		}
		ImGui::PopID();
		return changed;
	}

	bool DrawEasingTypeCombo(const char* id, Engine::EEasingType& easingType)
	{
		const char* currentKey = kEasingEntries[0].Key;
		for (const auto& entry : kEasingEntries)
		{
			if (entry.Type == easingType) { currentKey = entry.Key; break; }
		}

		bool changed = false;
		if (ImGui::BeginCombo(id, LOCAL_CSTR(currentKey)))
		{
			for (const auto& entry : kEasingEntries)
			{
				const bool isSelected = (entry.Type == easingType);
				if (ImGui::Selectable(LOCAL_CSTR(entry.Key), isSelected) && !isSelected)
				{
					easingType = entry.Type;
					changed = true;
				}
				if (isSelected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return changed;
	}
}
