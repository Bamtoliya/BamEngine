#pragma once

#include "Macro.h"
#include "Result.h"
#include <cstdint>

BEGIN(Engine)

// Runtime / EngineContext가 소유하는 비-싱글턴 엔진 서비스를 위한 활성 인스턴스 슬롯.
// CreateInstance()로 독립 인스턴스를 생성하고 BindActiveInstance()로 활성 컨텍스트 조회를 연결한다.
template<typename T>
struct EngineServiceSlot
{
	T* Active = nullptr;

	template<typename CreateFn>
	T* CreateOrGetActive(CreateFn&& createFn)
	{
		if (!Active)
			Active = createFn();
		return Active;
	}

	void Bind(T* instance) noexcept
	{
		Active = instance;
	}

	void Unbind(T* instance) noexcept
	{
		if (Active == instance)
			Active = nullptr;
	}

	[[nodiscard]] bool IsBound() const noexcept
	{
		return Active != nullptr;
	}

	[[nodiscard]] T& GetRequired() const
	{
		BAM_ASSERT(Active != nullptr && "Error: Engine service instance is not active!");
		return *Active;
	}

	int32_t DestroyActive()
	{
		if (!Active)
			return 0;
		const int32_t count = Active->Release();
		if (count == 0)
			Active = nullptr;
		return count;
	}
};

END
