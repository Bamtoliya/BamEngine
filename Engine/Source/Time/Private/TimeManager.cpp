#include "TimeManager.h"
#include "EngineServiceSlot.h"
#include <algorithm>
#include <cmath>
#include <thread>

BEGIN(Engine)

namespace { EngineServiceSlot<TimeManager> s_TimeManagerSlot; }

TimeManager* TimeManager::CreateInstance(void* arg)
{
	auto* instance = new TimeManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void TimeManager::BindActiveInstance(TimeManager* instance) noexcept { s_TimeManagerSlot.Bind(instance); }
void TimeManager::UnbindActiveInstance(TimeManager* instance) noexcept { s_TimeManagerSlot.Unbind(instance); }
TimeManager* TimeManager::Create(void* arg) { return s_TimeManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
TimeManager& TimeManager::Get() { return s_TimeManagerSlot.GetRequired(); }
int32_t TimeManager::Destroy() { return s_TimeManagerSlot.DestroyActive(); }
bool TimeManager::IsCreated() noexcept { return s_TimeManagerSlot.IsBound(); }

#pragma region Constructor&Destructor
EResult TimeManager::Initialize(void* arg)
{
    ResetFrameClock();
    m_TotalTime = 0.0;
    m_TimeScale = 1.0f;

    m_TargetFPS = 0;
    m_FixedStep = DefaultFixedStep;

    m_FPS = 0;
    m_FrameCount = 0;
    m_FPSTimer = 0.0;

    return EResult::Success;
}

void TimeManager::Free()
{
}
#pragma endregion

#pragma region Loop
void TimeManager::ResetFrameClock() noexcept
{
    m_LastTime = std::chrono::steady_clock::now();
    m_DeltaTime = 0.0f;
    m_AccTime = 0.0;
}

void TimeManager::DiscardFixedBacklog(f64 steppedTime) noexcept
{
    // 이번 프레임에 더한 시간보다 많이 버리면 총 시간이 뒤로 가 항적·거품 이력이 초기화되므로, 일시정지 중에는 1단계 미만 나머지를 남긴다.
    const f64 dropped = (std::min)(m_AccTime, m_TotalTime - m_FrameStartTime);
    m_TotalTime -= dropped - steppedTime;
    m_AccTime -= dropped;
}

f32 TimeManager::DiscardWholeFixedSteps() noexcept
{
    const f64 remainder = std::fmod(m_AccTime, static_cast<f64>(m_FixedStep));
    const f64 dropped = m_AccTime - remainder;
    m_AccTime = remainder;
    m_TotalTime -= dropped;
    return static_cast<f32>((std::max)(0.0, static_cast<f64>(m_DeltaTime) - dropped));
}

void TimeManager::Update()
{
    auto currentTime = std::chrono::steady_clock::now();
    f32 elapsedTime = std::chrono::duration<f32>(currentTime - m_LastTime).count();
    if (m_TargetFPS > 0)
    {
        const f32 targetFrameTime = 1.0f / static_cast<f32>(m_TargetFPS);
        if (elapsedTime < targetFrameTime)
        {
            const auto sleepDuration = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(targetFrameTime - elapsedTime));
            std::this_thread::sleep_for(sleepDuration);
            currentTime = std::chrono::steady_clock::now();
            elapsedTime = std::chrono::duration<f32>(currentTime - m_LastTime).count();
        }
    }

    const f32 rawDt = elapsedTime;
    // 긴 멈춤(로딩·캡처) 뒤 한 프레임이 가변 dt 시스템을 크게 건너뛰지 않게 누적 상한으로 자른다.
    const f32 scaledDt = rawDt * m_TimeScale;
    m_DeltaTime = (std::min)(scaledDt, static_cast<f32>(MaxAccumulatedTime));
    m_LastTime = currentTime;

    m_FrameStartTime = m_TotalTime;
    m_TotalTime += static_cast<f64>(m_DeltaTime);
    m_AccTime += static_cast<f64>(m_DeltaTime);

    if (m_AccTime > MaxAccumulatedTime)
    {
        m_TotalTime -= m_AccTime - MaxAccumulatedTime;
        m_AccTime = MaxAccumulatedTime;
    }

    m_FrameCount++;
    m_FPSTimer += rawDt;
    if (m_FPSTimer >= 1.0f)
    {
        m_FPS = m_FrameCount;
        m_FrameCount = 0;
        m_FPSTimer -= 1.0f;
    }
}

#pragma endregion

#pragma region Setter
bool TimeManager::SetFixedStep(f32 step)
{
    if (!std::isfinite(step) || step < MinFixedStep ||
        static_cast<f64>(step) > MaxAccumulatedTime)
        return false;

    m_FixedStep = step;
    return true;
}

bool TimeManager::SetTimeScale(f32 scale) noexcept
{
    if (!std::isfinite(scale) || scale < MinTimeScale || scale > MaxTimeScale)
        return false;

    m_TimeScale = scale;
    return true;
}
#pragma endregion


#pragma region Helper
bool TimeManager::IsFixedUpdateReady()
{
	if (m_AccTime >= m_FixedStep)
	{
		m_AccTime -= m_FixedStep;
		return true;
	}
	return false;
}
#pragma endregion

END






