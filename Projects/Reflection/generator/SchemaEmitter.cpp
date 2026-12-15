#include "SchemaEmitter.h"

#include <llvm/Support/JSON.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace reflection_codegen
{
    namespace
    {
        const char* AccessToString(AccessKind access)
        {
            switch (access)
            {
            case AccessKind::Public:
                return "public";
            case AccessKind::Protected:
                return "protected";
            case AccessKind::Private:
                return "private";
            case AccessKind::None:
            default:
                return "none";
            }
        }

        llvm::json::Value MetadataValueToJson(const reflection::MetadataValue& value)
        {
            return std::visit(
                [](const auto& item) -> llvm::json::Value
                {
                    using T = std::remove_cvref_t<decltype(item)>;

                    if constexpr (std::is_same_v<T, std::uint64_t>)
                    {
                        if (item <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                        {
                            return llvm::json::Value(static_cast<std::int64_t>(item));
                        }
                        return llvm::json::Value(std::to_string(item));
                    }
                    else
                    {
                        return llvm::json::Value(item);
                    }
                },
                value
            );
        }

        llvm::json::Value DecimalToJsonValue(const std::string& decimalValue)
        {
            std::int64_t signedValue = 0;
            const char* begin = decimalValue.data();
            const char* end = begin + decimalValue.size();
            const auto result = std::from_chars(begin, end, signedValue);

            if (result.ec == std::errc{} && result.ptr == end)
            {
                return llvm::json::Value(signedValue);
            }

            // int64 범위를 초과하는 unsigned enum 값은 정밀도 손실 방지를 위해 문자열로 보존합니다.
            return llvm::json::Value(decimalValue);
        }

        void EmitMetadataObject(llvm::json::OStream& json, const std::vector<reflection::MetadataEntry>& metadata)
        {
            std::vector<const reflection::MetadataEntry*> sorted;
            sorted.reserve(metadata.size());
            for (const auto& entry : metadata)
            {
                sorted.push_back(&entry);
            }

            std::sort(sorted.begin(), sorted.end(), [](const auto* lhs, const auto* rhs)
            {
                return lhs->Key < rhs->Key;
            });

            json.attributeObject("metadata", [&]()
            {
                for (const auto* entry : sorted)
                {
                    json.attribute(entry->Key, MetadataValueToJson(entry->Value));
                }
            });
        }

        void EmitEnumObject(llvm::json::OStream& json, const DeclarationModel& declaration)
        {
            const auto& details = std::get<EnumDetails>(declaration.Details);

            json.object([&]()
            {
                json.attribute("name", declaration.Name);
                json.attribute("qualifiedName", declaration.QualifiedName);
                json.attribute("access", AccessToString(declaration.Access));
                json.attribute("isScoped", details.IsScoped);
                json.attribute("isUnsigned", details.IsUnsigned);
                json.attribute("underlyingType", details.UnderlyingType);
                EmitMetadataObject(json, declaration.Metadata);
                json.attributeArray("entries", [&]()
                {
                    for (const EnumEntry& entry : details.Entries)
                    {
                        json.object([&]()
                        {
                            json.attribute("name", entry.Name);
                            json.attribute("value", DecimalToJsonValue(entry.DecimalValue));
                        });
                    }
                });
            });
        }

        void EmitPropertyObject(llvm::json::OStream& json, const DeclarationModel& declaration)
        {
            const auto& details = std::get<PropertyDetails>(declaration.Details);

            json.object([&]()
            {
                json.attribute("name", declaration.Name);
                json.attribute("qualifiedName", declaration.QualifiedName);
                json.attribute("access", AccessToString(declaration.Access));
                json.attribute("type", details.TypeName);
                json.attribute("canonicalType", details.CanonicalTypeName);
                json.attribute("isBitField", details.IsBitField);
                json.attribute("isReference", details.IsReference);
                json.attribute("isVolatile", details.IsVolatile);
                EmitMetadataObject(json, declaration.Metadata);
            });
        }

        void EmitFunctionObject(llvm::json::OStream& json, const DeclarationModel& declaration)
        {
            const auto& details = std::get<FunctionDetails>(declaration.Details);

            json.object([&]()
            {
                json.attribute("name", declaration.Name);
                json.attribute("qualifiedName", declaration.QualifiedName);
                json.attribute("access", AccessToString(declaration.Access));
                json.attribute("returnType", details.ReturnType);
                json.attribute("canonicalReturnType", details.CanonicalReturnType);
                json.attribute("signature", details.Signature);
                json.attribute("isStatic", details.IsStaticMember);
                json.attribute("isConst", details.IsConstMember);
                json.attributeArray("parameters", [&]()
                {
                    for (const ParameterDetails& parameter : details.Parameters)
                    {
                        json.object([&]()
                        {
                            json.attribute("name", parameter.Name);
                            json.attribute("type", parameter.TypeName);
                            json.attribute("canonicalType", parameter.CanonicalTypeName);
                        });
                    }
                });
                EmitMetadataObject(json, declaration.Metadata);
            });
        }

        void EmitTypeObject(llvm::json::OStream& json, const ReflectedType& reflectedType)
        {
            const auto& declaration = reflectedType.Declaration;
            const auto& details = std::get<TypeDetails>(declaration.Details);

            json.object([&]()
            {
                json.attribute("name", declaration.Name);
                json.attribute("qualifiedName", declaration.QualifiedName);
                json.attribute("kind", details.IsStruct ? "struct" : "class");
                json.attribute("access", AccessToString(declaration.Access));
                json.attribute("isAbstract", details.IsAbstract);
                json.attributeArray("bases", [&]()
                {
                    for (const BaseDetails& base : details.BaseTypes)
                    {
                        json.object([&]()
                        {
                            json.attribute("type", base.TypeName);
                            json.attribute("access", AccessToString(base.Access));
                            json.attribute("isVirtual", base.IsVirtual);
                        });
                    }
                });
                EmitMetadataObject(json, declaration.Metadata);
                json.attributeArray("properties", [&]()
                {
                    for (const DeclarationModel& property : reflectedType.Properties)
                    {
                        EmitPropertyObject(json, property);
                    }
                });
                json.attributeArray("functions", [&]()
                {
                    for (const DeclarationModel& function : reflectedType.Functions)
                    {
                        EmitFunctionObject(json, function);
                    }
                });
            });
        }
    }

    std::string EmitSchemaJson(const ReflectionUnit& unit, std::string_view moduleName)
    {
        std::vector<const DeclarationModel*> sortedEnums;
        sortedEnums.reserve(unit.Enums.size());
        for (const DeclarationModel& item : unit.Enums)
        {
            sortedEnums.push_back(&item);
        }
        std::sort(sortedEnums.begin(), sortedEnums.end(), [](const auto* lhs, const auto* rhs)
        {
            return lhs->QualifiedName < rhs->QualifiedName;
        });

        std::vector<const ReflectedType*> sortedTypes;
        sortedTypes.reserve(unit.Types.size());
        for (const ReflectedType& item : unit.Types)
        {
            sortedTypes.push_back(&item);
        }
        std::sort(sortedTypes.begin(), sortedTypes.end(), [](const auto* lhs, const auto* rhs)
        {
            return lhs->Declaration.QualifiedName < rhs->Declaration.QualifiedName;
        });

        std::vector<const DeclarationModel*> sortedFreeFunctions;
        sortedFreeFunctions.reserve(unit.FreeFunctions.size());
        for (const DeclarationModel& item : unit.FreeFunctions)
        {
            sortedFreeFunctions.push_back(&item);
        }
        std::sort(sortedFreeFunctions.begin(), sortedFreeFunctions.end(), [](const auto* lhs, const auto* rhs)
        {
            if (lhs->QualifiedName != rhs->QualifiedName)
            {
                return lhs->QualifiedName < rhs->QualifiedName;
            }
            const auto& lhsFn = std::get<FunctionDetails>(lhs->Details);
            const auto& rhsFn = std::get<FunctionDetails>(rhs->Details);
            return lhsFn.Signature < rhsFn.Signature;
        });

        std::string result;
        llvm::raw_string_ostream output(result);
        {
            llvm::json::OStream json(output, 2);
            json.object([&]()
            {
                json.attribute("schemaVersion", std::int64_t{ 1 });
                json.attribute("module", llvm::StringRef(moduleName.data(), moduleName.size()));
                json.attributeArray("enums", [&]()
                {
                    for (const DeclarationModel* item : sortedEnums)
                    {
                        EmitEnumObject(json, *item);
                    }
                });
                json.attributeArray("types", [&]()
                {
                    for (const ReflectedType* item : sortedTypes)
                    {
                        EmitTypeObject(json, *item);
                    }
                });
                json.attributeArray("freeFunctions", [&]()
                {
                    for (const DeclarationModel* item : sortedFreeFunctions)
                    {
                        EmitFunctionObject(json, *item);
                    }
                });
            });
        }

        output << '\n';
        output.flush();
        return result;
    }
}
