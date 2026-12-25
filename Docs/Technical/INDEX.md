# Technical — 현행 구조·기술 계약

[상위 색인](../INDEX.md). 현재 작업에 필요한 항목만 조회한다.

## Animation

- [AnimationLayerGuide.md](Animation/AnimationLayerGuide.md)

## Core

처음 읽을 때는 [한 프레임의 실행 순서](Core/RuntimeCodeMap.md#한-프레임-따라가기) → [편집 중 게임플레이 차단 사례](Core/RuntimeCodeMap.md#편집-중에-게임플레이가-실행될-때) → [엔티티 하나의 수명](Core/SceneEntityCodeMap.md#엔티티-하나를-따라가기) 순으로 확인한다.

- [Architecture.en.md](Core/Architecture.en.md)
- [Architecture.md](Core/Architecture.md)
- [ArchitectureAuditBaseline.md](Core/ArchitectureAuditBaseline.md)
- [LayerResponsibilityMatrix.md](Core/LayerResponsibilityMatrix.md)
- [엔진 Reflection 등록과 사용](Core/EngineReflectionIntegration.md) · [필드 하나의 저장과 복원 추적](Core/EngineReflectionIntegration.md#필드-하나의-저장과-복원-추적)
- [Runtime 코드 지도](Core/RuntimeCodeMap.md) · [2차 구조 개편 결과](Core/RuntimeCodeMap.md#2차-구조-개편-결과) · [기능별 수정 위치](Core/RuntimeCodeMap.md#2차-개편-후-변경할-파일-찾기)
- [Runtime 공개 헤더 의존성](Core/RuntimeHeaderDependencies.md)
- [게임 API 사용 지도](Core/GameApiCodeMap.md)
- [Scene·Entity·System 코드 지도](Core/SceneEntityCodeMap.md)
- [씬 리소스 참조 코드 지도](Core/SceneResourceReferenceCodeMap.md)
- [리소스 수명 코드 지도](Core/ResourceLifetimeCodeMap.md) · [수거 허용 수와 실제 삭제 수가 다를 때](Core/ResourceLifetimeCodeMap.md#수거-허용-수와-실제-삭제-수가-다를-때)
- [ScenePersistence.en.md](Core/ScenePersistence.en.md)
- [ScenePersistence.md](Core/ScenePersistence.md)

## Editor

- [패널 없는 DLL의 교체와 종료](../UserGuide/PluginDevelopment.md#패널-없는-dll의-교체와-종료)

- [에디터 씬 Undo/Redo](Editor/EditorUndoRedo.md) · [이력 패널에서 여러 단계 이동하기](Editor/EditorUndoRedo.md#이력-패널에서-여러-단계-이동하기)
- [ScenePicking.md](Editor/ScenePicking.md)

## Graph

- [GraphExecution.md](Graph/GraphExecution.md)
- [GraphFoundation.md](Graph/GraphFoundation.md)
- [GraphPanel.md](Graph/GraphPanel.md)
- [GraphReflection.md](Graph/GraphReflection.md)

## Render

- [렌더 패스와 GPU 자원 코드 지도](Core/RenderCodeMap.md) · [버전 오류와 패스 순서](Core/RenderCodeMap.md#버전-오류나-예상-밖의-패스-실행-순서-추적)
- [차세대 렌더링 파이프라인 기술 블로그 (2026-12-25)](Render/NextGenRenderingTechBlog-2026-12-25.md)
- [BuiltInResourcesAndShaders.md](Render/BuiltInResourcesAndShaders.md)
- [GpuDrivenM1Stage1.md](Render/GpuDrivenM1Stage1.md)
- [MaterialGraphSynchronizationAndStageDesign.md](Render/MaterialGraphSynchronizationAndStageDesign.md)
- [MaterialParameterSchemaDesign.md](Render/MaterialParameterSchemaDesign.md)
- [MaterialPrimaryPassTypeDesign.md](Render/MaterialPrimaryPassTypeDesign.md)

## UI

- [UIEditorFoundation.md](UI/UIEditorFoundation.md)
- [UIInteraction.md](UI/UIInteraction.md)
- [UIRenderOrder.md](UI/UIRenderOrder.md)

