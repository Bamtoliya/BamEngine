#include "TestSupport.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace reflection_tests
{
    namespace
    {
        bool Contains(std::string_view text, std::string_view needle)
        {
            return text.find(needle) != std::string_view::npos;
        }

        bool AppearsBefore(std::string_view text, std::string_view first, std::string_view second)
        {
            const std::size_t firstPos = text.find(first);
            const std::size_t secondPos = text.find(second);
            return firstPos != std::string_view::npos &&
                secondPos != std::string_view::npos &&
                firstPos < secondPos;
        }
    }

    bool ValidateGeneratedSchema()
    {
#ifndef REFLECTION_DEMO_SCHEMA_PATH
        std::cerr << "REFLECTION_DEMO_SCHEMA_PATH macro is not defined.\n";
        return false;
#else
        std::ifstream input(REFLECTION_DEMO_SCHEMA_PATH, std::ios::binary);
        if (!input.is_open())
        {
            std::cerr << "Cannot open generated schema file: " << REFLECTION_DEMO_SCHEMA_PATH << '\n';
            return false;
        }

        std::ostringstream buffer;
        buffer << input.rdbuf();
        const std::string content = buffer.str();

        if (content.empty())
        {
            std::cerr << "Generated schema file is empty.\n";
            return false;
        }

        // 기본 헤더 및 최상위 구조 확인
        if (!Contains(content, "\"schemaVersion\": 1") ||
            !Contains(content, "\"module\": \"Demo\"") ||
            !Contains(content, "\"enums\": [") ||
            !Contains(content, "\"types\": [") ||
            !Contains(content, "\"freeFunctions\": ["))
        {
            std::cerr << "Generated schema is missing top-level structure.\n";
            return false;
        }

        // Enum 및 64비트 경계값 보존 확인
        if (!Contains(content, "\"qualifiedName\": \"example::MovementMode\"") ||
            !Contains(content, "\"name\": \"Walk\"") ||
            !Contains(content, "\"qualifiedName\": \"example::SignedBoundary\"") ||
            !Contains(content, "\"value\": -9223372036854775808") ||
            !Contains(content, "\"qualifiedName\": \"example::UnsignedBoundary\"") ||
            !Contains(content, "\"value\": \"18446744073709551615\""))
        {
            std::cerr << "Generated schema failed enum or 64-bit boundary verification.\n";
            return false;
        }

        // Struct/Class, 프로퍼티, 메타데이터, 멤버 함수, 자유 함수 확인
        if (!Contains(content, "\"qualifiedName\": \"example::MovementSettings\"") ||
            !Contains(content, "\"kind\": \"struct\"") ||
            !Contains(content, "\"name\": \"Speed\"") ||
            !Contains(content, "\"Editable\": true") ||
            !Contains(content, "\"RangeMin\": 0") ||
            !Contains(content, "\"RangeMax\": 100") ||
            !Contains(content, "\"qualifiedName\": \"example::Player\"") ||
            !Contains(content, "\"kind\": \"class\"") ||
            !Contains(content, "\"name\": \"m_position\"") ||
            !Contains(content, "\"access\": \"private\"") ||
            !Contains(content, "\"isStatic\": true") ||
            !Contains(content, "\"qualifiedName\": \"example::extra::Counter\"") ||
            !Contains(content, "\"qualifiedName\": \"example::Add\"") ||
            !Contains(content, "\"qualifiedName\": \"example::extra::Twice\""))
        {
            std::cerr << "Generated schema failed type/property/function verification.\n";
            return false;
        }

        // 결정적 오름차순 정렬 확인
        if (!AppearsBefore(content, "\"qualifiedName\": \"example::MovementMode\"", "\"qualifiedName\": \"example::SignedBoundary\"") ||
            !AppearsBefore(content, "\"qualifiedName\": \"example::SignedBoundary\"", "\"qualifiedName\": \"example::UnsignedBoundary\"") ||
            !AppearsBefore(content, "\"qualifiedName\": \"example::MovementSettings\"", "\"qualifiedName\": \"example::Player\"") ||
            !AppearsBefore(content, "\"qualifiedName\": \"example::Player\"", "\"qualifiedName\": \"example::extra::Counter\""))
        {
            std::cerr << "Generated schema ordering is not deterministic.\n";
            return false;
        }

        return true;
#endif
    }
}
