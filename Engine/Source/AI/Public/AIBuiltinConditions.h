#pragma once

#include "AITask.h"
#include <string>

namespace Engine
{
	// Entity 키가 살아 있는 엔티티를 가리키는지 판정한다(HasTarget). expected=false면 "대상 없음".
	class ENGINE_API AIHasEntityCondition final : public AICondition
	{
	public:
		explicit AIHasEntityCondition(std::string key, bool expected = true);
		[[nodiscard]] bool Evaluate(const AITaskContext& context) const override;

	private:
		std::string m_Key;
		bool m_Expected = true;
	};

	// Bool 키 값이 expected와 같은지 판정한다(HasLineOfSight 등). 키 누락·타입 불일치는 false.
	class ENGINE_API AIBoolKeyCondition final : public AICondition
	{
	public:
		explicit AIBoolKeyCondition(std::string key, bool expected = true);
		[[nodiscard]] bool Evaluate(const AITaskContext& context) const override;

	private:
		std::string m_Key;
		bool m_Expected = true;
	};

	ENUM()
	enum class EAIDistanceCompare : uint8 { Less, Greater };

	// 자신과 키 위치(Vec3 또는 Entity) 사이 거리를 비교한다. 위치를 해석할 수 없으면 false.
	class ENGINE_API AIDistanceToKeyCondition final : public AICondition
	{
	public:
		AIDistanceToKeyCondition(std::string key, EAIDistanceCompare compare, f32 distance);
		[[nodiscard]] bool Evaluate(const AITaskContext& context) const override;

	private:
		std::string m_Key;
		EAIDistanceCompare m_Compare = EAIDistanceCompare::Less;
		f32 m_Distance = 0.0f;
	};
}
