#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace Editor
{
    struct TimelineKeyframeModel
    {
        std::uint64_t Id = 0;
        float Time = 0.0f;
        std::string Label;
        std::string PayloadJson;
    };

    struct TimelineTrackModel
    {
        std::uint64_t Id = 0;
        std::string Name;
        bool Muted = false;
        bool Locked = false;
        std::vector<TimelineKeyframeModel> Keyframes;
    };

    struct TimelineSnapshot
    {
        std::vector<TimelineTrackModel> Tracks;
        std::uint64_t NextTrackId = 1;
        std::uint64_t NextKeyframeId = 1;
    };

    // Pure C++ ViewModel for AnimationTimelinePanel (zero ImGui dependency).
    class AnimationTimelineViewModel final
    {
    public:
        void SetDuration(float durationSeconds);
        float GetDuration() const { return m_Duration; }

        void SetFrameRate(float fps);
        float GetFrameRate() const { return m_FrameRate; }

        void SetLooping(bool looping) { m_Looping = looping; }
        bool IsLooping() const { return m_Looping; }

        void SetSnapEnabled(bool enabled) { m_SnapEnabled = enabled; }
        bool IsSnapEnabled() const { return m_SnapEnabled; }
        void SetSnapStep(float stepSeconds);
        float GetSnapStep() const { return m_SnapStep; }
        float SnapTime(float timeSeconds) const;

        void Play() { m_Playing = true; }
        void Pause() { m_Playing = false; }
        void TogglePlay() { m_Playing = !m_Playing; }
        void Stop();
        bool IsPlaying() const { return m_Playing; }

        void SetCurrentTime(float timeSeconds);
        float GetCurrentTime() const { return m_CurrentTime; }
        void StepFrame(int frameDelta);
        void Advance(float deltaSeconds);

        std::uint64_t AddTrack(std::string name);
        bool RemoveTrack(std::uint64_t trackId);
        const std::vector<TimelineTrackModel>& GetTracks() const { return m_State.Tracks; }

        std::uint64_t AddKeyframe(std::uint64_t trackId, float timeSeconds, std::string label, std::string payloadJson = {});
        bool RemoveKeyframe(std::uint64_t keyframeId);
        const TimelineKeyframeModel* FindKeyframe(std::uint64_t keyframeId) const;

        void SelectKeyframe(std::uint64_t keyframeId, bool clearOthers = true);
        void SelectRange(float startTime, float endTime);
        void ClearSelection();
        bool IsKeyframeSelected(std::uint64_t keyframeId) const;
        std::size_t GetSelectedCount() const { return m_SelectedKeyframes.size(); }

        std::size_t MoveSelectedKeyframes(float deltaSeconds);
        std::size_t DeleteSelectedKeyframes();

        bool IsDirty() const { return m_Dirty; }
        void MarkClean() { m_Dirty = false; }

        bool CanUndo() const { return !m_UndoStack.empty(); }
        bool CanRedo() const { return !m_RedoStack.empty(); }
        bool Undo();
        bool Redo();
        void Reset();

    private:
        void PushUndoSnapshot();
        void SortTrackKeyframes(TimelineTrackModel& track);
        void PruneInvalidSelection();

        TimelineSnapshot m_State;
        std::vector<TimelineSnapshot> m_UndoStack;
        std::vector<TimelineSnapshot> m_RedoStack;
        std::unordered_set<std::uint64_t> m_SelectedKeyframes;
        std::size_t m_HistoryLimit = 64;

        float m_Duration = 10.0f;
        float m_FrameRate = 30.0f;
        float m_CurrentTime = 0.0f;
        float m_SnapStep = 1.0f / 30.0f;
        bool m_SnapEnabled = true;
        bool m_Looping = true;
        bool m_Playing = false;
        bool m_Dirty = false;
    };
}
