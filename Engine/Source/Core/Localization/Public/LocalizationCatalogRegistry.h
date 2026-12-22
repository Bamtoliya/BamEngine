#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Engine)

using LocalizationCatalogHandle = uint64;
inline constexpr LocalizationCatalogHandle InvalidLocalizationCatalogHandle = 0;

struct LocalizationCatalogEntry
{
	std::string ModuleName;
	std::wstring PathOrUri;
	int32 Priority = 0;
};

// 모듈·플러그인이 자신의 .csv / .json 번역 카탈로그를 등록하면
// LocalizationManager::LoadData() / ReloadData() 시 자동으로 병합되도록 하는 레지스트리.
class ENGINE_API LocalizationCatalogRegistry
{
public:
	static LocalizationCatalogHandle RegisterCatalog(std::string moduleName, std::wstring pathOrUri, int32 priority = 0);
	static bool UnregisterCatalog(LocalizationCatalogHandle handle);
	static std::size_t UnregisterByModule(std::string_view moduleName);
	static std::vector<LocalizationCatalogEntry> GetRegisteredCatalogs();
	static std::size_t GetRegisteredCount();
	static bool IsRegistered(std::wstring_view pathOrUri);
};

class ENGINE_API ScopedLocalizationCatalogRegistrar final
{
public:
	ScopedLocalizationCatalogRegistrar(std::string moduleName, std::wstring pathOrUri, int32 priority = 0);
	~ScopedLocalizationCatalogRegistrar();

	ScopedLocalizationCatalogRegistrar(const ScopedLocalizationCatalogRegistrar&) = delete;
	ScopedLocalizationCatalogRegistrar& operator=(const ScopedLocalizationCatalogRegistrar&) = delete;

	[[nodiscard]] LocalizationCatalogHandle GetHandle() const noexcept { return m_Handle; }

private:
	LocalizationCatalogHandle m_Handle = InvalidLocalizationCatalogHandle;
};

END
