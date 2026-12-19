#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace Engine
{
	inline std::filesystem::path Utf8ToPath(std::string_view utf8Str)
	{
		return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8Str.data()), utf8Str.size()));
	}

	[[nodiscard]] inline std::string PathToUtf8(const std::filesystem::path& path)
	{
		const auto u8 = path.u8string();
		return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
	}

	inline std::wstring NormalizePath(std::wstring path)
	{
		std::replace(path.begin(), path.end(), L'\\', L'/');
		return path;
	}

	inline std::string NormalizePath(std::string path)
	{
		std::replace(path.begin(), path.end(), '\\', '/');
		return path;
	}

	inline std::string ToLowerStr(std::string str)
	{
		for (char& c : str) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return str;
	}

	inline std::wstring ToLowerWStr(std::wstring str)
	{
		for (wchar_t& c : str) c = static_cast<wchar_t>(std::towlower(c));
		return str;
	}

	[[nodiscard]] inline std::string ToLowerAscii(std::string_view input)
	{
		std::string result(input);
		for (char& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return result;
	}

	[[nodiscard]] inline std::string ToUpperAscii(std::string_view input)
	{
		std::string result(input);
		for (char& c : result) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		return result;
	}

	[[nodiscard]] inline std::string_view TrimAscii(std::string_view input) noexcept
	{
		while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front())) != 0)
			input.remove_prefix(1);
		while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back())) != 0)
			input.remove_suffix(1);
		return input;
	}

	[[nodiscard]] inline std::string TrimAsciiCopy(std::string_view input)
	{
		return std::string(TrimAscii(input));
	}

	[[nodiscard]] inline bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
	{
		if (a.size() != b.size()) return false;
		for (std::size_t i = 0; i < a.size(); ++i)
		{
			if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
				return false;
		}
		return true;
	}

	[[nodiscard]] inline bool ContainsCaseInsensitiveAscii(std::string_view haystack, std::string_view needle) noexcept
	{
		if (needle.empty()) return true;
		if (needle.size() > haystack.size()) return false;
		for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i)
		{
			if (EqualsIgnoreCaseAscii(haystack.substr(i, needle.size()), needle))
				return true;
		}
		return false;
	}

	// FNV-1a 64-bit Hash Function for compile-time string hashing
	consteval std::uint64_t CompileTimeHash(std::string_view str) noexcept
	{
		std::uint64_t hash = 14695981039346656037ull;
		for (char c : str)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	consteval std::uint64_t CompileTimeHash(std::wstring_view str) noexcept
	{
		std::uint64_t hash = 14695981039346656037ull;
		for (wchar_t c : str)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	constexpr std::uint64_t RunTimeHash(std::string_view str) noexcept
	{
		std::uint64_t hash = 14695981039346656037ull;
		for (char c : str)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	constexpr std::uint64_t RunTimeHash(std::wstring_view str) noexcept
	{
		std::uint64_t hash = 14695981039346656037ull;
		for (wchar_t c : str)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= 1099511628211ull;
		}
		return hash;
	}
}
