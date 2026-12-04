#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "ReflectionMacro.h"
#include <entt/entity/registry.hpp>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace Engine
{
	// 순서는 AIBlackboardValue의 대안 순서와 같아야 한다. 에셋에 저장되므로 기존 값의 순서를 바꾸지 않는다.
	ENUM()
	enum class EAIBlackboardType : uint8 { Bool, Int, Float, Vec3, Entity };

	using AIBlackboardValue = std::variant<bool, int32, f32, vec3, entt::entity>;

	// 엔티티별 typed 키-값 저장소. 키 타입은 AddKey 시점에 고정되며 이후 다른 타입 쓰기·읽기는 실패한다.
	class ENGINE_API AIBlackboard
	{
	public:
		bool AddKey(const std::string& name, AIBlackboardValue initialValue);
		[[nodiscard]] bool HasKey(const std::string& name) const { return m_Values.contains(name); }
		// 경고 없이 키 타입만 조회한다. 키가 없으면 nullopt.
		[[nodiscard]] std::optional<EAIBlackboardType> GetKeyType(const std::string& name) const;
		bool Set(const std::string& name, const AIBlackboardValue& value);

		template<typename T>
		[[nodiscard]] const T* Get(const std::string& name) const
		{
			const AIBlackboardValue* value = Find(name, TypeOf<T>());
			return value ? std::get_if<T>(value) : nullptr;
		}

		// 삭제된 엔티티는 값이 없는 것으로 취급해 entt::null을 반환한다.
		[[nodiscard]] entt::entity GetValidEntity(const entt::registry& world, const std::string& name) const;

		template<typename T>
		static constexpr EAIBlackboardType TypeOf()
		{
			if constexpr (std::is_same_v<T, bool>) return EAIBlackboardType::Bool;
			else if constexpr (std::is_same_v<T, int32>) return EAIBlackboardType::Int;
			else if constexpr (std::is_same_v<T, f32>) return EAIBlackboardType::Float;
			else if constexpr (std::is_same_v<T, vec3>) return EAIBlackboardType::Vec3;
			else
			{
				static_assert(std::is_same_v<T, entt::entity>, "Unsupported AIBlackboard value type.");
				return EAIBlackboardType::Entity;
			}
		}

		static EAIBlackboardType TypeOf(const AIBlackboardValue& value) { return static_cast<EAIBlackboardType>(value.index()); }

		// 디버그 표시용 읽기 전용 접근.
		[[nodiscard]] const std::unordered_map<std::string, AIBlackboardValue>& GetValues() const { return m_Values; }

	private:
		// 키가 없거나 타입이 다르면 경고를 남기고 nullptr를 반환한다.
		const AIBlackboardValue* Find(const std::string& name, EAIBlackboardType expected) const;

		std::unordered_map<std::string, AIBlackboardValue> m_Values;
	};
}
