#include "AssetIdentityMetadata.h"
#include "PlatformPath.h"

#ifdef _WIN32
#include <Windows.h>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>
#include <vector>
#endif

namespace Editor
{
#ifdef _WIN32
    namespace
    {
        namespace fs = std::filesystem;
        using Result = AssetIdentityMetadataResult;

        struct AssetIdentityHandleCloser
        {
            void operator()(void* handle) const noexcept
            {
                if (handle) CloseHandle(handle);
            }
        };
        using AssetIdentityHandle = std::unique_ptr<void, AssetIdentityHandleCloser>;

        AssetIdentityHandle OpenAssetIdentityHandle(const fs::path& path, DWORD access, DWORD share,
            DWORD disposition, DWORD flags, std::error_code& error)
        {
            HANDLE handle = CreateFileW(path.c_str(), access, share, nullptr, disposition, flags, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
            {
                error = { static_cast<int>(GetLastError()), std::system_category() };
                return {};
            }
            return AssetIdentityHandle(handle);
        }

        bool IsSafeAssetIdentityHandle(HANDLE handle, bool directory, std::error_code& error)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(handle, &info))
            {
                error = { static_cast<int>(GetLastError()), std::system_category() };
                return false;
            }
            const bool isDirectory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (isDirectory != directory || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
                (!directory && info.nNumberOfLinks != 1))
            {
                error = std::make_error_code(std::errc::operation_not_supported);
                return false;
            }
            return true;
        }

        Result LockAssetIdentityPaths(const fs::path& rootPath, const fs::path& assetPath,
            std::vector<AssetIdentityHandle>& locks, fs::path& metadataPath, std::error_code& error)
        {
            if (!rootPath.is_absolute() || !assetPath.is_absolute() || !GetAssetIdentityMetadataPath(assetPath))
                return Result::InvalidPath;
            auto root = rootPath.lexically_normal();
            while (root != root.root_path() && root.filename().empty())
                root = root.parent_path();
            const auto asset = assetPath.lexically_normal();
            auto rootPart = root.begin();
            auto assetPart = asset.begin();
            for (; rootPart != root.end() && assetPart != asset.end(); ++rootPart, ++assetPart)
            {
                if (!Engine::PlatformPath::IsSamePath(*rootPart, *assetPart))
                    return Result::InvalidPath;
            }
            if (rootPart != root.end() || assetPart == asset.end())
                return Result::InvalidPath;

            const auto lockDirectory = [&](const fs::path& directory)
            {
                auto handle = OpenAssetIdentityHandle(directory, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, error);
                if (!handle || !IsSafeAssetIdentityHandle(handle.get(), true, error))
                    return false;
                locks.push_back(std::move(handle));
                return true;
            };

            fs::path current = root.root_path();
            if (current.empty() || !lockDirectory(current))
                return Result::IoError;
            for (const auto& part : root.relative_path())
            {
                current /= part;
                if (!lockDirectory(current))
                    return Result::IoError;
            }
            for (; assetPart != asset.end(); ++assetPart)
            {
                auto next = assetPart;
                ++next;
                if (next == asset.end()) break;
                current /= *assetPart;
                if (!lockDirectory(current))
                    return Result::IoError;
            }

            auto assetHandle = OpenAssetIdentityHandle(asset, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, error);
            if (!assetHandle || !IsSafeAssetIdentityHandle(assetHandle.get(), false, error))
                return Result::IoError;
            locks.push_back(std::move(assetHandle));
            metadataPath = *GetAssetIdentityMetadataPath(asset);
            return Result::Success;
        }

        Result CleanupAssetIdentityStaging(HANDLE file, const fs::path& staging, Result original,
            std::error_code& error, fs::path& recoveryPath)
        {
            FILE_DISPOSITION_INFO disposition{ TRUE };
            if (SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition)))
                return original;
            error = { static_cast<int>(GetLastError()), std::system_category() };
            recoveryPath = staging;
            return Result::CleanupFailed;
        }
    }
#endif

    AssetIdentityMetadataResult ReadAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, Engine::AssetId& outId, std::error_code& outError)
    {
        outError.clear();
#ifdef _WIN32
        std::vector<AssetIdentityHandle> locks;
        std::filesystem::path metadataPath;
        const auto locked = LockAssetIdentityPaths(root, assetPath, locks, metadataPath, outError);
        if (locked != Result::Success) return locked;

        auto file = OpenAssetIdentityHandle(metadataPath, GENERIC_READ, FILE_SHARE_READ,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, outError);
        if (!file || !IsSafeAssetIdentityHandle(file.get(), false, outError))
            return Result::IoError;
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.get(), &size))
        {
            outError = { static_cast<int>(GetLastError()), std::system_category() };
            return Result::IoError;
        }
        if (size.QuadPart < 0 || size.QuadPart > 1024)
            return Result::InvalidFormat;
        std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        if (!ReadFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &read, nullptr))
        {
            outError = { static_cast<int>(GetLastError()), std::system_category() };
            return Result::IoError;
        }
        if (read != text.size())
        {
            outError = std::make_error_code(std::errc::io_error);
            return Result::IoError;
        }
        return DecodeAssetIdentityMetadata(text, outId);
#else
        outError = std::make_error_code(std::errc::operation_not_supported);
        return AssetIdentityMetadataResult::UnsupportedPlatform;
#endif
    }

    AssetIdentityMetadataResult CreateAssetIdentityMetadataFile(const std::filesystem::path& root,
        const std::filesystem::path& assetPath, const Engine::AssetId& id, std::error_code& outError,
        std::filesystem::path& outRecoveryPath)
    {
        outError.clear();
        outRecoveryPath.clear();
#ifdef _WIN32
        std::string text;
        const auto encoded = EncodeAssetIdentityMetadata(id, text);
        if (encoded != Result::Success) return encoded;
        std::vector<AssetIdentityHandle> locks;
        std::filesystem::path metadataPath;
        const auto locked = LockAssetIdentityPaths(root, assetPath, locks, metadataPath, outError);
        if (locked != Result::Success) return locked;

        Engine::AssetId stagingId;
        if (!Engine::AssetId::Generate(stagingId, outError))
            return Result::IoError;
        const auto suffix = stagingId.ToString();
        const auto staging = metadataPath.parent_path() / (L".bamassetid-staging-" + std::wstring(suffix.begin(), suffix.end()));
        const auto& destination = metadataPath.native();
        constexpr auto renameHeaderBytes = offsetof(FILE_RENAME_INFO, FileName);
        if (destination.size() > ((std::numeric_limits<DWORD>::max)() - renameHeaderBytes - sizeof(wchar_t)) / sizeof(wchar_t))
        {
            outError = std::make_error_code(std::errc::filename_too_long);
            return Result::IoError;
        }
        const auto nameBytes = destination.size() * sizeof(wchar_t);
        const auto renameBytes = renameHeaderBytes + nameBytes + sizeof(wchar_t);
        std::vector<std::max_align_t> renameStorage(
            renameBytes / sizeof(std::max_align_t) + (renameBytes % sizeof(std::max_align_t) != 0));
        auto* rename = std::construct_at(reinterpret_cast<FILE_RENAME_INFO*>(renameStorage.data()));
        rename->ReplaceIfExists = FALSE;
        rename->RootDirectory = nullptr;
        rename->FileNameLength = static_cast<DWORD>(nameBytes);
        std::memcpy(rename->FileName, destination.c_str(), nameBytes + sizeof(wchar_t));

        auto file = OpenAssetIdentityHandle(staging, GENERIC_WRITE | DELETE, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, outError);
        if (!file) return Result::IoError;

        DWORD written = 0;
        if (!WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr))
        {
            outError = { static_cast<int>(GetLastError()), std::system_category() };
            return CleanupAssetIdentityStaging(file.get(), staging, Result::IoError, outError, outRecoveryPath);
        }
        if (written != text.size())
        {
            outError = std::make_error_code(std::errc::io_error);
            return CleanupAssetIdentityStaging(file.get(), staging, Result::IoError, outError, outRecoveryPath);
        }
        if (!FlushFileBuffers(file.get()))
        {
            outError = { static_cast<int>(GetLastError()), std::system_category() };
            return CleanupAssetIdentityStaging(file.get(), staging, Result::IoError, outError, outRecoveryPath);
        }
        if (!SetFileInformationByHandle(file.get(), FileRenameInfo, rename, static_cast<DWORD>(renameBytes)))
        {
            const DWORD error = GetLastError();
            outError = { static_cast<int>(error), std::system_category() };
            const auto result = error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS
                ? Result::AlreadyExists : Result::IoError;
            return CleanupAssetIdentityStaging(file.get(), staging, result, outError, outRecoveryPath);
        }
        return Result::Success;
#else
        outError = std::make_error_code(std::errc::operation_not_supported);
        return AssetIdentityMetadataResult::UnsupportedPlatform;
#endif
    }
}
