#pragma once

#include "Entity.h"
#include "Engine_API.h"
#include "Macro.h"
#include "Result.h"
#include <string>

BEGIN(archive)
class IArchive;
END

BEGIN(Engine)

class Scene;

// 프리팹 파일(.bamprefab.json 등) 저장·인스턴스화 경계.
// 파일 기반 인스턴스화는 원본 경로 추적을 위해 루트에 PrefabInstanceComponent를 부착한다.
// 순수 서브트리 복제(클립보드·프리팹 격리 편집·썸네일 등)는 Scene::InstantiatePrefabArchive를 직접 사용한다.
namespace PrefabFile
{
	[[nodiscard]] ENGINE_API EResult Save(Scene& scene, archive::IArchive& ar, const std::wstring& filePath, Entity rootEntity);
	[[nodiscard]] ENGINE_API EResult Instantiate(Scene& scene, archive::IArchive& ar, const std::wstring& filePath, Entity& outRootEntity, Entity parent = Entity::Null());
}

END
