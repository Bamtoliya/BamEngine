#pragma once

#include "Engine_API.h"
#include <filesystem>

namespace Engine
{
    // The public getters resolve empty roots. Rollback must preserve lazy lookup as well.
    class RuntimePathScope final
    {
    public:
        ENGINE_API RuntimePathScope();
        ENGINE_API ~RuntimePathScope();
        RuntimePathScope(const RuntimePathScope&) = delete;
        RuntimePathScope& operator=(const RuntimePathScope&) = delete;
        void Commit() noexcept { m_Committed = true; }

        // 프로젝트 전환으로 바뀌는 활성 루트와 구분한다. 런타임이 없으면 빈 경로다.
        static ENGINE_API void SetStartupRoot(const std::filesystem::path& root);
        [[nodiscard]] static ENGINE_API const std::filesystem::path& StartupRoot() noexcept;

    private:
        std::filesystem::path m_StartupRoot;
        std::filesystem::path m_ProjectRoot;
        std::filesystem::path m_ProjectAssetRoot;
        std::filesystem::path m_EngineResourceRoot;
        bool m_ProjectAssetRootExplicit;
        bool m_EngineResourceRootExplicit;
        bool m_Committed = false;
    };
}
