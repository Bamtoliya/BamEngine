#pragma once

#include "Editor_Includes.h"
#include "EditorSceneSnapshot.h"

BEGIN(Editor)

enum class EPlayState : uint8 { Edit, Play, Pause };

class PIEManager final : public Base
{
    DECLARE_SINGLETON(PIEManager)

private:
    PIEManager();
    ~PIEManager() override;
	EResult Initialize(void* arg = nullptr) { return EResult::Success; }
public:
    void Free() override;

    void StartPlay();
    void Pause();
    void Resume();
    void Stop();
    void ForceStopForShutdown();
    void RequestSingleStep();
    [[nodiscard]] bool ConsumeSingleStepRequest();
    // 플레이 전에 시작한 베이크가 플레이 중 끝나면 정지 후 복원되는 씬에도 남긴다.
    void KeepNavMeshAfterPlay(const Engine::NavMesh& navMesh) { m_Snapshot.SetNavMesh(navMesh); }

    [[nodiscard]] EPlayState GetState() const { return m_State; }
    [[nodiscard]] bool IsPlaying() const { return m_State == EPlayState::Play; }
    [[nodiscard]] bool IsPaused() const { return m_State == EPlayState::Pause; }
    [[nodiscard]] bool IsEditing() const { return m_State == EPlayState::Edit; }
    [[nodiscard]] bool CanEdit() const { return m_State == EPlayState::Edit || m_State == EPlayState::Pause; }

private:
    void FinishPlaySession();

    EPlayState m_State = EPlayState::Edit;
    bool m_SingleStepRequested = false;
    EditorSceneSnapshot m_Snapshot;
};

END
