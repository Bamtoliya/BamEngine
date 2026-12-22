#pragma once

#include "AssetPathPicker.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace Editor
{
	using AssetPickerHandle = std::uint64_t;
	inline constexpr AssetPickerHandle InvalidAssetPickerHandle = 0;

	// 대소문자를 무시하고 파일명이 지정된 접미사 중 하나로 끝나는지 검사한다.
	bool HasAnyLowerAssetSuffix(const std::filesystem::path& path, std::initializer_list<std::string_view> suffixes);

	// Inspector의 META("AssetPicker", "<Kind>") 속성에 대응하는 에셋 피커 규칙 레지스트리.
	// 코어 Inspector가 개별 도메인 확장자(Vrm, Avatar2D, RLPolicy 등)를 하드코딩하지 않도록 분리한다.
	class AssetPickerRegistry
	{
	public:
		static AssetPickerHandle Register(std::string kind, AssetPathPickerDesc desc);
		static bool Unregister(AssetPickerHandle handle);
		static bool UnregisterByKind(std::string_view kind);
		static std::optional<AssetPathPickerDesc> Find(std::string_view kind);
		static std::size_t GetRegisteredCount();
	};

	class ScopedAssetPickerRegistrar final
	{
	public:
		ScopedAssetPickerRegistrar(std::string kind, AssetPathPickerDesc desc);
		~ScopedAssetPickerRegistrar();

		ScopedAssetPickerRegistrar(const ScopedAssetPickerRegistrar&) = delete;
		ScopedAssetPickerRegistrar& operator=(const ScopedAssetPickerRegistrar&) = delete;

		[[nodiscard]] AssetPickerHandle GetHandle() const noexcept { return m_Handle; }

	private:
		AssetPickerHandle m_Handle = InvalidAssetPickerHandle;
	};
}
