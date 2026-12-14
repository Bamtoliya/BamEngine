#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "ResourceHandle.h"
#include "Result.h"

BEGIN(Engine)

class Entity;
class MaterialInterface;
class Mesh;
class Model;
class Scene;

// 모델 인스턴스화 및 링크된 모델 파트 동기화·복원 경계.
// Scene의 엔티티/계층 API와 분리된 기능 진입점으로, 기존 Scene::InstantiateModel* 호출을 대체한다.
namespace ModelInstance
{
	[[nodiscard]] ENGINE_API EResult Instantiate(Scene& scene, const Model& model,
		const ResourceHandle<MaterialInterface>& material, Entity*& outRoot);
	[[nodiscard]] ENGINE_API EResult InstantiateLinked(Scene& scene, const ResourceHandle<Model>& sourceModel,
		const ResourceHandle<MaterialInterface>& material, Entity*& outRoot);
	[[nodiscard]] ENGINE_API EResult RefreshLinkedParts(Scene& scene, const Entity& root, bool& changed);
	[[nodiscard]] ENGINE_API EResult RestoreLinkedPartMaterial(Scene& scene, const Entity& part, bool& changed);
	[[nodiscard]] ENGINE_API EResult RestoreLinkedPartMesh(Scene& scene, const Entity& part, bool& changed);
	[[nodiscard]] ENGINE_API EResult ReplaceLinkedSkinnedPartMesh(Scene& scene, const Entity& part,
		const ResourceHandle<Mesh>& replacement);
}

END
