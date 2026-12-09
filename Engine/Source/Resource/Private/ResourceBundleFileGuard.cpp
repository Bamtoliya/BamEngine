#include "ResourceBundleFileGuard.h"

#include "PlatformPath.h"
#include "ResourceBundlePath.h"

#ifdef _WIN32
#include <Windows.h>
#include <memory>
#include <string_view>
#endif

namespace Engine
{
    ResourceBundleFileGuard::~ResourceBundleFileGuard()
    {
        Release();
    }

    void ResourceBundleFileGuard::Release() noexcept
    {
#ifdef _WIN32
        for (auto handle : m_Handles)
            CloseHandle(handle);
#endif
        m_Handles.clear();
    }

    std::expected<void, ResourceBundleFileError> ResourceBundleFileGuard::Lock(
        const std::filesystem::path& bundleRoot, const std::filesystem::path& documentPath,
        const std::filesystem::path& targetPath)
    {
        if (!m_Handles.empty())
            return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::AlreadyLocked, {}, {} });
        if (!MakeResourceBundlePath(bundleRoot, documentPath, targetPath))
            return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::InvalidPath, targetPath, {} });

#ifdef _WIN32
        namespace fs = std::filesystem;
        const auto isSafeInput = [](const fs::path& path)
        {
            if (!path.is_absolute() || path.native().find(L'\0') != path.native().npos)
                return false;
            const auto rootName = path.root_name().native();
            if (rootName == L"\\\\?" || rootName == L"\\\\." || rootName == L"//?" || rootName == L"//.")
                return false;
            for (const auto& part : path.relative_path())
            {
                const auto& text = part.native();
                if (text.empty() || text == L"." || text == L".." || text.back() == L'.' || text.back() == L' ')
                    return false;
                for (const auto ch : text)
                {
                    if (ch < 32 || std::wstring_view(L"<>:\"|?*").find(ch) != std::wstring_view::npos)
                        return false;
                }
            }
            return true;
        };
        if (!isSafeInput(bundleRoot) || !isSafeInput(documentPath) || !isSafeInput(targetPath) ||
            !documentPath.has_filename() || !targetPath.has_filename())
            return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::InvalidPath, targetPath, {} });

        struct HandleCloser
        {
            void operator()(void* handle) const noexcept { if (handle) CloseHandle(handle); }
        };
        using Handle = std::unique_ptr<void, HandleCloser>;

        const auto lockPath = [&](const fs::path& path, bool directory) -> std::expected<void, ResourceBundleFileError>
        {
            const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
            // Attribute-only handles do not enforce sharing restrictions.
            const DWORD access = FILE_READ_ATTRIBUTES | (directory ? FILE_LIST_DIRECTORY : FILE_READ_DATA);
            HANDLE raw = CreateFileW(path.c_str(), access, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, flags, nullptr);
            if (raw == INVALID_HANDLE_VALUE)
            {
                return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::OpenFailed, path,
                    { static_cast<int>(GetLastError()), std::system_category() } });
            }
            Handle handle(raw);
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(raw, &info))
            {
                return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::OpenFailed, path,
                    { static_cast<int>(GetLastError()), std::system_category() } });
            }
            if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::ReparsePoint, path, {} });
            if (((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory || GetFileType(raw) != FILE_TYPE_DISK)
                return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::WrongFileType, path, {} });
            if (!directory && info.nNumberOfLinks != 1)
                return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::HardLink, path, {} });
            m_Handles.push_back(handle.get());
            handle.release();
            return {};
        };

        const auto lockFileAndParents = [&](const fs::path& input) -> std::expected<void, ResourceBundleFileError>
        {
            const auto path = PlatformPath::Normalize(input);
            auto current = path.root_path();
            auto result = lockPath(current, true);
            if (!result) return result;
            const auto relative = path.relative_path();
            for (auto it = relative.begin(); it != relative.end(); ++it)
            {
                current /= *it;
                auto next = it;
                ++next;
                result = lockPath(current, next != relative.end());
                if (!result) return result;
            }
            return {};
        };

        auto result = lockFileAndParents(documentPath);
        if (result)
            result = lockFileAndParents(targetPath);
        if (!result)
            Release();
        return result;
#else
        return std::unexpected(ResourceBundleFileError{ ResourceBundleFileErrorCode::UnsupportedPlatform, {}, {} });
#endif
    }
}
