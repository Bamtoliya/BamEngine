#pragma once

#include "Base.h"
#include "Macro.h"
#include "Result.h"

#include <chrono>

BEGIN(Engine)

class ENGINE_API TimeManager final : public Base
{
	NO_COPY(TimeManager)
private:
	friend class Runtime;
	static TimeManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(TimeManager* instance) noexcept;
	static void UnbindActiveInstance(TimeManager* instance) noexcept;
public:
	static TimeManager* Create(void* arg = nullptr);
	static TimeManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
#pragma region Constructor&Destructor
private:
	TimeManager() {}
	virtual ~TimeManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Loop
public:
	void Update();
	// Resume frame timing without advancing simulation through the elapsed wall time.
	void ResetFrameClock() noexcept;
	// 고정 단계를 따라잡지 못해 버리는 시간을 총 시간에서도 빼, 총 시간으로 움직이는 파도가 물리보다 앞서지 않게 한다.
	// steppedTime: 누적과 별개로 이번 프레임에 호출자가 진행하는 시뮬레이션 시간(일시정지 중 한 단계 진행).
	void DiscardFixedBacklog(f64 steppedTime = 0.0) noexcept;
	// After at least one fixed step, discard only whole overdue ticks and return the adjusted frame dt.
	f32 DiscardWholeFixedSteps() noexcept;
#pragma endregion

#pragma region Getter
public:
	f32		GetDeltaTime()		const { return m_DeltaTime; }
	f64		GetTotalTime()		const { return m_TotalTime; }
	f32 	GetFixedStep()		const { return m_FixedStep; }
	f32 	GetFixedAccumulator() const { return static_cast<f32>(m_AccTime); }
	uint32	GetTargetFPS()		const { return m_TargetFPS; }
	uint32	GetFPS()			const { return m_FPS; }
	f32		GetTimeScale()		const noexcept { return m_TimeScale; }
#pragma endregion

#pragma region Setter
public:
	void	SetTargetFPS(uint32 fps)	{ m_TargetFPS = fps; }
	bool	SetFixedStep(f32 step);
	bool	SetTimeScale(f32 scale) noexcept;
#pragma endregion

#pragma region Helper
	bool	IsFixedUpdateReady();
	bool	TryConsumeFixedStep(int stepsRan, int maxSteps)
	{
		// IsFixedUpdateReady()는 성공 시 한 틱을 차감하므로 실행 한도를 먼저 확인한다.
		return stepsRan < maxSteps && IsFixedUpdateReady();
	}
#pragma endregion


#pragma region Variables
private:
	static constexpr f32 DefaultFixedStep = 1.f / 60.f;
	static constexpr f32 MinFixedStep = 0.001f;
	static constexpr f64 MaxAccumulatedTime = 0.5;
	static constexpr f32 MinTimeScale = 0.0f;
	static constexpr f32 MaxTimeScale = 10.0f;

	std::chrono::steady_clock::time_point m_LastTime = std::chrono::steady_clock::now();

	//Time
	f32		m_DeltaTime = { 0.f };
	f64		m_TotalTime = { 0.0 };
	f64		m_FrameStartTime = { 0.0 };
	f32		m_TimeScale = { 1.0f };

	//FPS
	uint32	m_FrameCount	= { 0 };
	uint32	m_TargetFPS		= { 60 };
	uint32	m_FPS			= { 0 };
	f32		m_FPSTimer = { 0.f };

	//Fixed Step
	f32		m_FixedStep = { DefaultFixedStep };
	f64 	m_AccTime	= { 0.0 };
#pragma endregion
};

END
