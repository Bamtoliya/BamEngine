#pragma once

#include "ResourceBundlePath.h"

#include <archive/ArchiveInterface.h>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>

namespace Engine
{
    struct ResourceBundleReference
    {
        std::uint32_t RootDepth = 0;
        std::filesystem::path RelativePath;
    };
}

namespace archive_resource
{
    inline archive::ArchiveResult CheckBundleReferenceFields(const archive::IArchive& object)
    {
        for (const auto* key : { "AssetKey", "AssetPath", "AssetId" })
        {
            bool exists = false;
            const auto result = object.HasField(key, exists);
            if (!result) return result;
            if (exists) return { archive::ArchiveErrorCode::InvalidValue, key };
        }
        return {};
    }

    inline archive::ArchiveResult WriteBundleReference(archive::IArchive& object,
        const Engine::ResourceBundleReference& reference)
    {
        const auto fields = CheckBundleReferenceFields(object);
        if (!fields) return fields;
        if (!Engine::ValidateResourceBundleRelativePath(reference.RelativePath))
            return { archive::ArchiveErrorCode::InvalidValue, "RelativePath" };
        for (const auto* key : { "Null", "BundleReference" })
        {
            bool exists = false;
            const auto checked = object.HasField(key, exists);
            if (!checked) return checked;
            if (exists) return { archive::ArchiveErrorCode::InvalidValue, key };
        }

        auto result = object.Write("Null", false);
        if (!result) return result;
        return object.WriteObject("BundleReference", reference,
            [](archive::IArchive& nested, const Engine::ResourceBundleReference& value) -> archive::ArchiveResult
            {
                auto written = nested.Write("Version", std::uint32_t{ 1 });
                if (written) written = nested.Write("RootDepth", value.RootDepth);
                if (written) written = nested.Write("RelativePath", value.RelativePath.generic_wstring());
                return written;
            });
    }

    inline archive::ArchiveResult ReadBundleReference(const archive::IArchive& object,
        Engine::ResourceBundleReference& reference)
    {
        const auto fields = CheckBundleReferenceFields(object);
        if (!fields) return fields;
        bool isNull = true;
        auto result = object.Read("Null", isNull);
        if (!result) return result;
        if (isNull) return { archive::ArchiveErrorCode::InvalidValue, "Null" };

        Engine::ResourceBundleReference candidate;
        result = object.ReadObject("BundleReference", candidate,
            [](archive::IArchive& nested, Engine::ResourceBundleReference& value) -> archive::ArchiveResult
            {
                std::uint32_t version = 0;
                auto read = nested.Read("Version", version);
                if (!read) return read;
                if (version != 1) return { archive::ArchiveErrorCode::InvalidValue, "Version" };
                read = nested.Read("RootDepth", value.RootDepth);
                std::wstring relativePath;
                if (read) read = nested.Read("RelativePath", relativePath);
                if (!read) return read;
                value.RelativePath = std::filesystem::path(relativePath);
                if (!Engine::ValidateResourceBundleRelativePath(value.RelativePath))
                    return { archive::ArchiveErrorCode::InvalidValue, "RelativePath" };
                return {};
            });
        if (result) reference = std::move(candidate);
        return result;
    }
}
