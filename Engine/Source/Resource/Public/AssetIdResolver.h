#pragma once

#include "AssetId.h"

#include <string>

namespace Engine
{
    enum class AssetIdLookup
    {
        Found,
        NotFound,
        Ambiguous,
        // 색인이 없거나 준비되지 않은 상태. 구형 경로 폴백을 허용하는 유일한 경우다.
        NotReady
    };

    // 에셋 ID와 가상 URI·파일 경로를 연결한다. 에디터는 메타데이터 색인으로, Client는 배포 매니페스트로 구현한다.
    class ENGINE_API IAssetIdResolver
    {
    public:
        virtual ~IAssetIdResolver() = default;
        // ID가 가리키는 현재 에셋의 가상 URI를 찾는다. Found가 아니면 outUri는 바뀌지 않는다.
        [[nodiscard]] virtual AssetIdLookup FindPath(const AssetId& id, std::wstring& outUri) = 0;
        // 경로의 에셋 ID를 찾는다. ID가 없거나 읽을 수 없으면 false이며 outId는 바뀌지 않는다.
        [[nodiscard]] virtual bool FindId(const std::wstring& uriOrPath, AssetId& outId) = 0;
    };

    // 등록은 메인 스레드에서 초기화·종료 때만 한다. nullptr이면 해제한다.
    ENGINE_API void SetAssetIdResolver(IAssetIdResolver* resolver) noexcept;
    [[nodiscard]] ENGINE_API IAssetIdResolver* GetAssetIdResolver() noexcept;
}
