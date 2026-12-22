#pragma once

#include "LocalizationManager.h"
#include "LocalizationCatalogRegistry.h"
#include "Functions.h"
#include "PlatformPath.h"
#include <fstream>
#include <iterator>
#include <mutex>

namespace
{
	std::mutex& GetLocalizationFileReaderMutex()
	{
		static std::mutex s_Mutex;
		return s_Mutex;
	}

	Engine::LocalizationFileReader& GetLocalizationFileReaderStorage()
	{
		static Engine::LocalizationFileReader s_Reader{};
		return s_Reader;
	}

	bool ExistsLocalizationFile(const std::filesystem::path& resolvedPath)
	{
		std::function<bool(const std::filesystem::path&)> existsFn;
		{
			std::lock_guard<std::mutex> lock(GetLocalizationFileReaderMutex());
			existsFn = GetLocalizationFileReaderStorage().Exists;
		}
		if (existsFn)
			return existsFn(resolvedPath);
		std::error_code ec;
		return std::filesystem::exists(resolvedPath, ec) && !ec;
	}

	Engine::EResult ReadLocalizationFileBytes(const std::filesystem::path& pathOrUri, std::vector<std::uint8_t>& outBytes)
	{
		std::function<Engine::EResult(const std::filesystem::path&, std::vector<std::uint8_t>&)> readFn;
		{
			std::lock_guard<std::mutex> lock(GetLocalizationFileReaderMutex());
			readFn = GetLocalizationFileReaderStorage().ReadBytes;
		}
		if (readFn)
			return readFn(pathOrUri, outBytes);

		const auto resolved = Engine::PlatformPath::ResolveUri(pathOrUri);
		std::ifstream file(resolved, std::ios::binary);
		if (!file)
			return Engine::EResult::FileNotFound;

		outBytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		return file.bad() ? Engine::EResult::Fail : Engine::EResult::Success;
	}

	bool ReadLocalizationCsvRow(std::string_view& text, std::vector<std::string>& row)
	{
		row.clear();
		for (;;)
		{
			std::string field;
			if (!text.empty() && text.front() == '"')
			{
				text.remove_prefix(1);
				for (;;)
				{
					const auto quote = text.find('"');
					if (quote == std::string_view::npos) return false;
					field.append(text.substr(0, quote));
					text.remove_prefix(quote + 1);
					if (text.empty() || text.front() != '"') break;
					field.push_back('"');
					text.remove_prefix(1);
				}
			}
			else
			{
				const auto end = text.find_first_of(",\r\n");
				const auto value = text.substr(0, end);
				if (value.find('"') != std::string_view::npos) return false;
				field.assign(value);
				text.remove_prefix(value.size());
			}
			row.push_back(std::move(field));
			if (text.empty()) return true;

			const char separator = text.front();
			text.remove_prefix(1);
			if (separator == ',') continue;
			if (separator == '\n') return true;
			if (separator != '\r') return false;
			if (!text.empty() && text.front() == '\n') text.remove_prefix(1);
			return true;
		}
	}

	bool IsGraphNodeFormat(std::string_view key)
	{
		return key.starts_with("NODE_REFLECTED_PROPERTY_") || key.starts_with("NODE_VARIABLE_") ||
			key.starts_with("NODE_CUSTOM_FUNCTION") || key.starts_with("NODE_SUBGRAPH_INPUT") || key.starts_with("NODE_SUBGRAPH_CALL");
	}
}

IMPLEMENT_SINGLETON(LocalizationManager)

#pragma region Constructor&Destructor
EResult LocalizationManager::Initialize(void* arg)
{
	m_LocalizationData.resize(static_cast<int>(ELocalizationLanguage::Max));
	m_CurrentLanguage = ELocalizationLanguage::Korean;
	return EResult::Success;
}
#pragma endregion

#pragma region Data Management
EResult LocalizationManager::LoadData()
{
	const auto moduleCatalogs = LocalizationCatalogRegistry::GetRegisteredCatalogs();
	if (m_RegisteredFiles.empty() && moduleCatalogs.empty())
	{
		BAM_LOG(Error, "Engine", "Localization", "No localization files registered.");
		return EResult::Fail;
	}

	const auto loadSingleFile = [this](const wstring& filePath, bool warnOnlyOnMissing)
	{
		std::vector<uint8_t> bytes;
		if (ReadLocalizationFileBytes(filePath, bytes) != EResult::Success)
		{
			if (warnOnlyOnMissing)
				BAM_LOG(Warn, "Engine", "Localization", "Optional module localization file not found: {}", std::filesystem::path(filePath).string());
			else
				BAM_LOG(Error, "Engine", "Localization", "Failed to open localization file: {}", std::filesystem::path(filePath).string());
			return;
		}

		string content(bytes.begin(), bytes.end());
		std::string_view source(content);
		if (source.starts_with("\xEF\xBB\xBF"))
			source.remove_prefix(3);

		const auto extension = ToLowerWStr(std::filesystem::path(filePath).extension().wstring());
		if (extension == L".csv")
		{
			std::vector<std::string> row;
			if (!ReadLocalizationCsvRow(source, row) ||
				row != std::vector<std::string>{ "Group", "Key", "English", "Korean" })
			{
				BAM_LOG(Error, "Engine", "Localization", "Malformed localization CSV header: {}", std::filesystem::path(filePath).string());
				return;
			}

			std::string group;
			while (!source.empty())
			{
				if (!ReadLocalizationCsvRow(source, row))
				{
					BAM_LOG(Error, "Engine", "Localization", "Malformed localization CSV row: {}", std::filesystem::path(filePath).string());
					return;
				}
				if (row.size() == 1 && row.front().empty()) continue;
				if (row.size() != 4 || row[1].empty()) continue;
				if (!row[0].empty()) group = row[0];
				const std::string key = group.empty() ? row[1] : group + "." + row[1];
				if (!row[2].empty())
					m_LocalizationData[static_cast<int>(ELocalizationLanguage::English)][key] = row[2];
				if (!row[3].empty())
					m_LocalizationData[static_cast<int>(ELocalizationLanguage::Korean)][key] = row[3];
			}
			return;
		}

		unordered_map<string, unordered_map<string, string>> rawData;
		auto result = glz::read_json(rawData, source);
		if (result)
		{
			BAM_LOG(Error, "Engine", "Localization", "Error parsing localization file: {} - {}",
				std::filesystem::path(filePath).string(), static_cast<int>(result.ec));
			return;
		}

		for (const auto& [langKey, dataMap] : rawData)
		{
			ELocalizationLanguage lang = ELocalizationLanguage::Max;
			if (langKey == "English")
			{
				lang = ELocalizationLanguage::English;
			}
			else if (langKey == "Korean")
			{
				lang = ELocalizationLanguage::Korean;
			}
			else
			{
				BAM_LOG(Warn, "Engine", "Localization", "Unknown language key in localization file: {}", langKey);
				continue;
			}
			int index = static_cast<int>(lang);
			for (const auto& [key, text] : dataMap)
			{
				m_LocalizationData[index][key] = text;
			}
		}
	};

	for (const wstring& filePath : m_RegisteredFiles)
		loadSingleFile(filePath, false);

	for (const auto& catalog : moduleCatalogs)
		loadSingleFile(catalog.PathOrUri, true);

	m_ReverseMapDirty = true;
	return EResult::Success;
}

EResult LocalizationManager::ReloadData()
{
	for (auto& dataMap : m_LocalizationData)
	{
		dataMap.clear();
	}
	m_ReverseMapDirty = true;
	return LoadData();
}


void LocalizationManager::SetFileReader(LocalizationFileReader reader)
{
	std::lock_guard<std::mutex> lock(GetLocalizationFileReaderMutex());
	GetLocalizationFileReaderStorage() = std::move(reader);
}

EResult LocalizationManager::RegisterLocalizationData(const wstring& filePath)
{
	const auto resolved = PlatformPath::ResolveUri(filePath);
	if (!ExistsLocalizationFile(resolved)) return EResult::FileNotFound;
	const auto norm = PlatformPath::Normalize(resolved).wstring();
	if (std::find(m_RegisteredFiles.begin(), m_RegisteredFiles.end(), norm) != m_RegisteredFiles.end())
		return EResult::Success;
	m_RegisteredFiles.push_back(norm);
	return EResult::Success;
}

const string* LocalizationManager::FindText(std::string_view key) const
{
	if (key.empty()) return nullptr;

	const auto find = [&](const std::vector<TextMap>& catalog) -> const string*
	{
		if (catalog.empty()) return nullptr;
		const auto& current = catalog[static_cast<std::size_t>(m_CurrentLanguage)];
		const auto translated = current.find(key);
		if (translated != current.end()) return &translated->second;
		if (m_CurrentLanguage == ELocalizationLanguage::English) return nullptr;

		const auto& fallback = catalog[static_cast<std::size_t>(ELocalizationLanguage::English)];
		const auto english = fallback.find(key);
		return english != fallback.end() ? &english->second : nullptr;
	};
	// Project files provide game strings without replacing Engine or Editor labels.
	if (const auto* text = find(m_LocalizationData)) return text;
	return find(m_ProjectLocalizationData);
}

string LocalizationManager::GetText(std::string_view key) const
{
	return GetText(key, key);
}

string LocalizationManager::GetText(std::string_view key, std::string_view fallback) const
{
	if (const string* text = FindText(key))
		return *text;

	// Graph diagnostics and generated node labels carry runtime text after their key.
	const bool isNodeFormat = IsGraphNodeFormat(key);
	if (isNodeFormat || key.starts_with("GRAPH_ERROR_"))
	{
		const auto separator = key.find(": ");
		if (separator != std::string_view::npos)
		{
			if (const string* format = FindText(key.substr(0, separator)))
			{
				if (!isNodeFormat) return *format + string(key.substr(separator));
				string label = *format;
				const auto placeholder = label.find("{}");
				if (placeholder == string::npos) return label;
				const auto subject = key.substr(separator + 2);
				const auto* translation = key.starts_with("NODE_REFLECTED_PROPERTY_") ? FindText(subject) : nullptr;
				label.replace(placeholder, 2, translation ? std::string_view(*translation) : subject);
				return label;
			}
		}
	}

	return string(fallback);
}

string LocalizationManager::GetText(const wstring& key) const
{
	return GetText(Engine::Unicode::WideToUtf8(key));
}

LocalizedText LocalizationManager::GetTextForDisplay(std::string_view key) const
{
	if (IsGraphNodeFormat(key) && key.find(": ") != std::string_view::npos)
		return LocalizedText(nullptr, GetText(key));
	return LocalizedText(FindText(key), key);
}

LocalizedText LocalizationManager::GetTextForDisplay(const wstring& key) const
{
	return GetTextForDisplay(Engine::Unicode::WideToUtf8(key));
}

EResult LocalizationManager::AddText(ELocalizationLanguage lang, const string& key, const string& text)
{
	if (lang >= ELocalizationLanguage::Max) return EResult::InvalidArgument;
	int index = static_cast<int>(lang);
	m_LocalizationData[index][key] = text;
	m_ReverseMapDirty = true;
	return EResult::Success;
}

void LocalizationManager::RebuildReverseMaps() const
{
	m_KoreanToEnglish.clear();
	m_EnglishToKorean.clear();
	m_KorToEngTemplates.clear();
	m_EngToKorTemplates.clear();

	const auto buildFromCatalog = [this](const std::vector<TextMap>& catalog)
	{
		if (catalog.size() <= static_cast<std::size_t>(ELocalizationLanguage::Korean))
			return;

		const auto& engMap = catalog[static_cast<std::size_t>(ELocalizationLanguage::English)];
		const auto& korMap = catalog[static_cast<std::size_t>(ELocalizationLanguage::Korean)];

		for (const auto& [key, korText] : korMap)
		{
			if (korText.empty() || IsGraphNodeFormat(key)) continue;
			auto it = engMap.find(key);
			if (it == engMap.end() || it->second.empty()) continue;

			const std::string& engText = it->second;

			const auto engPos = engText.find("{}");
			const auto korPos = korText.find("{}");
			if (engPos != std::string::npos && korPos != std::string::npos &&
				engText.find("{}", engPos + 2) == std::string::npos &&
				korText.find("{}", korPos + 2) == std::string::npos)
			{
				TemplatePattern ke;
				ke.SourcePrefix = korText.substr(0, korPos);
				ke.SourceSuffix = korText.substr(korPos + 2);
				ke.TargetPrefix = engText.substr(0, engPos);
				ke.TargetSuffix = engText.substr(engPos + 2);
				m_KorToEngTemplates.push_back(std::move(ke));

				TemplatePattern ek;
				ek.SourcePrefix = engText.substr(0, engPos);
				ek.SourceSuffix = engText.substr(engPos + 2);
				ek.TargetPrefix = korText.substr(0, korPos);
				ek.TargetSuffix = korText.substr(korPos + 2);
				m_EngToKorTemplates.push_back(std::move(ek));
			}
			else if (engPos == std::string::npos && korPos == std::string::npos)
			{
				m_KoreanToEnglish.emplace(korText, engText);
				m_EnglishToKorean.emplace(engText, korText);
			}
		}
	};

	buildFromCatalog(m_LocalizationData);
	buildFromCatalog(m_ProjectLocalizationData);
	m_ReverseMapDirty = false;
}

std::string LocalizationManager::TranslateLogMessage(std::string_view message, ELocalizationLanguage targetLang) const
{
	if (message.empty() || targetLang >= ELocalizationLanguage::Max)
		return std::string(message);

	if (m_ReverseMapDirty)
		RebuildReverseMaps();

	const bool toEnglish = (targetLang == ELocalizationLanguage::English);
	const auto& exactMap = toEnglish ? m_KoreanToEnglish : m_EnglishToKorean;
	const auto& templates = toEnglish ? m_KorToEngTemplates : m_EngToKorTemplates;

	const auto translatePhrase = [&](std::string_view phrase) -> std::string
	{
		const std::string s(phrase);
		auto it = exactMap.find(s);
		if (it != exactMap.end())
			return it->second;

		for (const auto& tmpl : templates)
		{
			if (s.size() >= tmpl.SourcePrefix.size() + tmpl.SourceSuffix.size() &&
				s.starts_with(tmpl.SourcePrefix) &&
				s.ends_with(tmpl.SourceSuffix))
			{
				const auto argLen = s.size() - tmpl.SourcePrefix.size() - tmpl.SourceSuffix.size();
				const auto arg = s.substr(tmpl.SourcePrefix.size(), argLen);
				return tmpl.TargetPrefix + arg + tmpl.TargetSuffix;
			}
		}
		return s;
	};

	// 1. Direct exact or template match
	std::string direct = translatePhrase(message);
	if (direct != message)
		return direct;

	// 2. "Title: Message" compound match (e.g., from NotificationManager)
	const auto colonPos = message.find(": ");
	if (colonPos != std::string_view::npos)
	{
		const auto prefix = message.substr(0, colonPos);
		const auto suffix = message.substr(colonPos + 2);
		std::string transPrefix = translatePhrase(prefix);
		std::string transSuffix = translatePhrase(suffix);
		if (transPrefix != prefix || transSuffix != suffix)
			return transPrefix + ": " + transSuffix;
	}

	return std::string(message);
}
#pragma endregion
