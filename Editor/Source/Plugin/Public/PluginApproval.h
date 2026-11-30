#pragma once

#include <filesystem>
#include <string>

namespace Editor
{
    struct PluginApproval
    {
        std::string project;
        std::string id;
        std::string version;
        std::string package;
        std::string binary;
        std::string sha256;

        bool operator==(const PluginApproval&) const = default;
    };

    bool HasPluginApproval(const std::filesystem::path& path, const PluginApproval& approval);
    bool SavePluginApproval(const std::filesystem::path& path, const PluginApproval& approval);

    // 개발 편의용 "재빌드 자동 승인". 사용자가 플러그인 관리자에서 켠 (프로젝트, 플러그인 id, 패키지 폴더)는 DLL 지문이 바뀌어도
    // 승인 창 없이 로드한다. 승인이 막으려는 "알 수 없는 DLL 실행"을 풀어 주므로 직접 빌드하는 플러그인에만 켜야 한다.
    // 기존 승인 기록(PluginApprovals.json)과 별개의 파일이다.
    bool IsPluginAutoApproved(const std::filesystem::path& path, const std::string& project, const std::string& id, const std::string& package);
    bool SetPluginAutoApproved(const std::filesystem::path& path, const std::string& project, const std::string& id, const std::string& package, bool enabled);
}
