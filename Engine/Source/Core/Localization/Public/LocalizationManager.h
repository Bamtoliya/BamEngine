#pragma once

#include "Base.h"
#include <cstdint>
#include <vector>
#include <string>
#include <functional>
#include <filesystem>
#include <string_view>
#include <unordered_map>

enum class ELocalizationLanguage : std::uint8_t
{
	English = 0,
	Korean,
	Max
};

BEGIN(Engine)

class ENGINE_API LocalizedText final
{
	friend class LocalizationManager;

private:
	LocalizedText(const string* text, std::string_view key) : m_Text(text)
	{
		if (!text) m_Fallback.assign(key);
	}

public:
	const char* c_str() const { return m_Text ? m_Text->c_str() : m_Fallback.c_str(); }

private:
	const string* m_Text = nullptr;
	string m_Fallback;
};

struct LocalizationFileReader
{
	std::function<bool(const std::filesystem::path&)> Exists;
	std::function<EResult(const std::filesystem::path&, std::vector<std::uint8_t>&)> ReadBytes;
};

class ENGINE_API LocalizationManager : public Base
{
	DECLARE_SINGLETON(LocalizationManager)

#pragma region Constructor&Destructor
private:
	LocalizationManager() {}
	virtual ~LocalizationManager() {}
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() {}
#pragma endregion

#pragma region Localization Management
public:
	ELocalizationLanguage GetCurrentLanguage() const { return m_CurrentLanguage; }
	EResult SetCurrentLanguage(ELocalizationLanguage language)
	{
		if (language >= ELocalizationLanguage::Max)
			return EResult::InvalidArgument;

		m_CurrentLanguage = language;
		return EResult::Success;
	}
#pragma endregion

#pragma region Data Management
public:
	EResult LoadData();
	EResult ReloadData();

	static constexpr const wchar_t* ProjectCatalogDirectory = L"Project://Data/Localization";
	// Apply project CSV and JSON catalogs as a single transaction on the host thread.
	EResult ReloadProjectData();
	const std::vector<std::filesystem::path>& GetProjectCatalogFiles() const { return m_ProjectCatalogFiles; }

	EResult RegisterLocalizationData(const wstring& filePath);
	// Core 계층이 Resource(PakArchive)에 직접 의존하지 않도록 파일 존재/읽기 경로를 외부에서 주입한다.
	static void SetFileReader(LocalizationFileReader reader);
private:
	const string* FindText(std::string_view key) const;
public:
	string GetText(std::string_view key) const;
	string GetText(std::string_view key, std::string_view fallback) const;
	string GetText(const wstring& key) const;
	LocalizedText GetTextForDisplay(std::string_view key) const;
	LocalizedText GetTextForDisplay(const wstring& key) const;
	EResult AddText(ELocalizationLanguage lang, const string& key, const string& text);
	std::string TranslateLogMessage(std::string_view message, ELocalizationLanguage targetLang) const;

#pragma endregion

#pragma region Variables
private:
	struct TemplatePattern
	{
		std::string SourcePrefix;
		std::string SourceSuffix;
		std::string TargetPrefix;
		std::string TargetSuffix;
	};

	void RebuildReverseMaps() const;

	ELocalizationLanguage m_CurrentLanguage = ELocalizationLanguage::English;
	struct TextKeyHash
	{
		using is_transparent = void;

		std::size_t operator()(std::string_view key) const noexcept
		{
			return std::hash<std::string_view>{}(key);
		}
	};

	using TextMap = std::unordered_map<string, string, TextKeyHash, std::equal_to<>>;
	std::vector<TextMap> m_LocalizationData;
	std::vector<TextMap> m_ProjectLocalizationData;
	std::vector<std::filesystem::path> m_ProjectCatalogFiles;
	std::vector<wstring> m_RegisteredFiles;

	mutable bool m_ReverseMapDirty = true;
	mutable std::unordered_map<std::string, std::string> m_KoreanToEnglish;
	mutable std::unordered_map<std::string, std::string> m_EnglishToKorean;
	mutable std::vector<TemplatePattern> m_KorToEngTemplates;
	mutable std::vector<TemplatePattern> m_EngToKorTemplates;
#pragma endregion

	
};
END