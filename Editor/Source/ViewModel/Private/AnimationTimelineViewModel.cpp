#include "AnimationTimelineViewModel.h"
#include <algorithm>
#include <cmath>

namespace Editor
{
    void AnimationTimelineViewModel::PushUndoSnapshot()
    {
        if (m_UndoStack.size() >= m_HistoryLimit)
            m_UndoStack.erase(m_UndoStack.begin());
        m_UndoStack.push_back(m_State);
        m_RedoStack.clear();
    }

    void AnimationTimelineViewModel::SortTrackKeyframes(TimelineTrackModel& track)
    {
        std::sort(track.Keyframes.begin(), track.Keyframes.end(),
            [](const TimelineKeyframeModel& a, const TimelineKeyframeModel& b)
            {
                if (a.Time != b.Time) return a.Time < b.Time;
                return a.Id < b.Id;
            });
    }

    void AnimationTimelineViewModel::SetDuration(float durationSeconds)
    {
        m_Duration = std::max(0.01f, durationSeconds);
        m_CurrentTime = std::clamp(m_CurrentTime, 0.0f, m_Duration);
    }

    void AnimationTimelineViewModel::SetFrameRate(float fps)
    {
        m_FrameRate = std::max(1.0f, fps);
        m_SnapStep = 1.0f / m_FrameRate;
    }

    void AnimationTimelineViewModel::SetSnapStep(float stepSeconds)
    {
        m_SnapStep = std::max(0.001f, stepSeconds);
    }

    float AnimationTimelineViewModel::SnapTime(float timeSeconds) const
    {
        const float clamped = std::clamp(timeSeconds, 0.0f, m_Duration);
        if (!m_SnapEnabled || m_SnapStep <= 0.0f) return clamped;
        return std::clamp(std::round(clamped / m_SnapStep) * m_SnapStep, 0.0f, m_Duration);
    }

    void AnimationTimelineViewModel::Stop()
    {
        m_Playing = false;
        m_CurrentTime = 0.0f;
    }

    void AnimationTimelineViewModel::SetCurrentTime(float timeSeconds)
    {
        m_CurrentTime = std::clamp(timeSeconds, 0.0f, m_Duration);
    }

    void AnimationTimelineViewModel::StepFrame(int frameDelta)
    {
        const float step = 1.0f / std::max(1.0f, m_FrameRate);
        SetCurrentTime(m_CurrentTime + static_cast<float>(frameDelta) * step);
    }

    void AnimationTimelineViewModel::Advance(float deltaSeconds)
    {
        if (!m_Playing || deltaSeconds <= 0.0f) return;
        float next = m_CurrentTime + deltaSeconds;
        if (next > m_Duration)
        {
            if (m_Looping)
                next = std::fmod(next, m_Duration);
            else
            {
                next = m_Duration;
                m_Playing = false;
            }
        }
        m_CurrentTime = next;
    }

    std::uint64_t AnimationTimelineViewModel::AddTrack(std::string name)
    {
        PushUndoSnapshot();
        const std::uint64_t id = m_State.NextTrackId++;
        m_State.Tracks.push_back({ id, std::move(name), false, false, {} });
        m_Dirty = true;
        return id;
    }

    bool AnimationTimelineViewModel::RemoveTrack(std::uint64_t trackId)
    {
        const auto it = std::find_if(m_State.Tracks.begin(), m_State.Tracks.end(),
            [trackId](const TimelineTrackModel& t) { return t.Id == trackId; });
        if (it == m_State.Tracks.end()) return false;

        PushUndoSnapshot();
        for (const auto& kf : it->Keyframes)
            m_SelectedKeyframes.erase(kf.Id);
        m_State.Tracks.erase(it);
        m_Dirty = true;
        return true;
    }

    std::uint64_t AnimationTimelineViewModel::AddKeyframe(
        std::uint64_t trackId, float timeSeconds, std::string label, std::string payloadJson)
    {
        for (auto& track : m_State.Tracks)
        {
            if (track.Id != trackId || track.Locked) continue;
            PushUndoSnapshot();
            const std::uint64_t id = m_State.NextKeyframeId++;
            track.Keyframes.push_back({ id, SnapTime(timeSeconds), std::move(label), std::move(payloadJson) });
            SortTrackKeyframes(track);
            m_Dirty = true;
            return id;
        }
        return 0;
    }

    bool AnimationTimelineViewModel::RemoveKeyframe(std::uint64_t keyframeId)
    {
        for (auto& track : m_State.Tracks)
        {
            if (track.Locked) continue;
            const auto it = std::find_if(track.Keyframes.begin(), track.Keyframes.end(),
                [keyframeId](const TimelineKeyframeModel& k) { return k.Id == keyframeId; });
            if (it == track.Keyframes.end()) continue;
            PushUndoSnapshot();
            track.Keyframes.erase(it);
            m_SelectedKeyframes.erase(keyframeId);
            m_Dirty = true;
            return true;
        }
        return false;
    }

    const TimelineKeyframeModel* AnimationTimelineViewModel::FindKeyframe(std::uint64_t keyframeId) const
    {
        for (const auto& track : m_State.Tracks)
            for (const auto& kf : track.Keyframes)
                if (kf.Id == keyframeId) return &kf;
        return nullptr;
    }

    void AnimationTimelineViewModel::SelectKeyframe(std::uint64_t keyframeId, bool clearOthers)
    {
        if (clearOthers) m_SelectedKeyframes.clear();
        if (FindKeyframe(keyframeId))
            m_SelectedKeyframes.insert(keyframeId);
    }

    void AnimationTimelineViewModel::SelectRange(float startTime, float endTime)
    {
        const auto [lo, hi] = std::minmax(startTime, endTime);
        m_SelectedKeyframes.clear();
        for (const auto& track : m_State.Tracks)
        {
            if (track.Locked) continue;
            for (const auto& kf : track.Keyframes)
            {
                if (kf.Time >= lo && kf.Time <= hi)
                    m_SelectedKeyframes.insert(kf.Id);
            }
        }
    }

    void AnimationTimelineViewModel::ClearSelection()
    {
        m_SelectedKeyframes.clear();
    }

    bool AnimationTimelineViewModel::IsKeyframeSelected(std::uint64_t keyframeId) const
    {
        return m_SelectedKeyframes.contains(keyframeId);
    }

    std::size_t AnimationTimelineViewModel::MoveSelectedKeyframes(float deltaSeconds)
    {
        if (m_SelectedKeyframes.empty() || deltaSeconds == 0.0f) return 0;
        PushUndoSnapshot();
        std::size_t moved = 0;
        for (auto& track : m_State.Tracks)
        {
            if (track.Locked) continue;
            bool touched = false;
            for (auto& kf : track.Keyframes)
            {
                if (!m_SelectedKeyframes.contains(kf.Id)) continue;
                kf.Time = SnapTime(kf.Time + deltaSeconds);
                touched = true;
                ++moved;
            }
            if (touched) SortTrackKeyframes(track);
        }
        if (moved == 0)
            m_UndoStack.pop_back();
        else
            m_Dirty = true;
        return moved;
    }

    std::size_t AnimationTimelineViewModel::DeleteSelectedKeyframes()
    {
        if (m_SelectedKeyframes.empty()) return 0;
        PushUndoSnapshot();
        std::size_t removed = 0;
        for (auto& track : m_State.Tracks)
        {
            if (track.Locked) continue;
            removed += std::erase_if(track.Keyframes, [this](const TimelineKeyframeModel& kf)
            {
                return m_SelectedKeyframes.contains(kf.Id);
            });
        }
        m_SelectedKeyframes.clear();
        if (removed == 0)
            m_UndoStack.pop_back();
        else
            m_Dirty = true;
        return removed;
    }

    void AnimationTimelineViewModel::PruneInvalidSelection()
    {
        std::erase_if(m_SelectedKeyframes, [this](std::uint64_t id) { return FindKeyframe(id) == nullptr; });
    }

    bool AnimationTimelineViewModel::Undo()
    {
        if (!CanUndo()) return false;
        m_RedoStack.push_back(m_State);
        m_State = std::move(m_UndoStack.back());
        m_UndoStack.pop_back();
        PruneInvalidSelection();
        m_Dirty = true;
        return true;
    }

    bool AnimationTimelineViewModel::Redo()
    {
        if (!CanRedo()) return false;
        m_UndoStack.push_back(m_State);
        m_State = std::move(m_RedoStack.back());
        m_RedoStack.pop_back();
        PruneInvalidSelection();
        m_Dirty = true;
        return true;
    }

    void AnimationTimelineViewModel::Reset()
    {
        m_State = {};
        m_UndoStack.clear();
        m_RedoStack.clear();
        m_SelectedKeyframes.clear();
        m_CurrentTime = 0.0f;
        m_Playing = false;
        m_Dirty = false;
    }
}
