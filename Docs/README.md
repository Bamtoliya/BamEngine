# BamEngine 문서

이 문서는 현재 저장소의 코드와 검증 기록을 바탕으로 정리한 사용·개발 문서의 진입점입니다. 기능이 코드에 있다는 사실과 실제 실행 검증을 통과했다는 사실은 구분합니다.

AI 에이전트 및 개발 작업은 [계층형 색인 INDEX.md](INDEX.md)에서 시작합니다. Notion은 설계 결정·연구·로드맵 확인 시 사용하며, 구현 계약 및 검증 절차는 Git에 유지합니다.

## 사용자 문서

- [사용자 가이드 전체 목차](UserGuide/README.md): 21개 시스템별 사용 절차·설정·문제 해결 안내
- [시작하기](UserGuide/GettingStarted.md): 개발 환경, 의존성 준비, 에디터 구성·빌드·실행
- [에디터 기본 작업](UserGuide/EditorWorkflow.md): 씬, 엔티티, 에셋 탐색, Undo/Redo

## 개발자 기술문서

- [C++ API 레퍼런스](APIReference/README.md): 24개 시스템별 공개 API 문서 및 감사/유지보수 규칙
- [아키텍처 개요](Technical/Core/Architecture.md): CMake 타깃, Editor/Client 진입점, Runtime, 씬·리소스·Reflection 흐름
- [씬 저장·복원 구조](Technical/Core/ScenePersistence.md): 씬 Archive 데이터, Editor 저장 경계, 복원 검증과 제약

## 기존 설계·검증 문서

- [엔진·에디터·클라이언트 지침](Guidelines/EngineEditorClientGuidelines.md)
- [소스 조직 지침](Guidelines/SourceOrganizationGuidelines.md)
- [Reflection / Archive 빌드](Build/ReflectionArchiveBuild.md)
- [셰이더 바인딩 레이아웃](Shader/BINDING_LAYOUT.md)
- [씬 Undo/Redo 사용 범위와 제약](Technical/Editor/EditorUndoRedo.md)
- [에디터 UX 검증 기준](Testing/EditorUXTestGuidelines.md)
- [엔진 그래픽 퀄리티 개선 계획](Plans/Rendering/GraphicsQualityImprovementPlan.md)
- [렌더링 품질 평가표](Testing/RenderingQualityScorecard.md)
- [Render Graph 도입 설계·로드맵](Plans/Rendering/RenderGraphPlan.md)
- [Temporal Upscaling (TSR / FSR / DLSS) 계획](Plans/Rendering/TemporalUpscalingPlan.md)
- [터레인 및 랜드스케이프 고도화 계획](Plans/World/TerrainLandscapeAdvancementPlan.md)
- [AI 의사결정 (FSM · Behavior Tree) 개발 계획](Plans/AI/AIDecisionPlan.md)
- [그래프 편집기 공용 층(GraphCommon) 및 AI 편집기 계획](Plans/Graph/GraphEditorCommonPlan.md)
- [인스펙터 이벤트 바인딩 설계](Plans/Graph/EventBindingPlan.md)
- [네트워크 기반 및 멀티플레이어 개발 계획](Plans/Network/NetworkFoundationPlan.md)
- [에디터 플러그인 아키텍처 설계](Plans/Editor/EditorPluginArchitecturePlan.md)
- [멀티 플랫폼 패키징 · RHI · Web · Slang 계획](Build/MultiPlatformAndRHIExpansionPlan.md)
- [게임 UI 위젯·레이아웃·마스킹 개발 계획](Plans/UI/UIWidgetsAndLayoutPlan.md)
- [Foliage · Tree 및 환경 렌더링 고도화 계획](Plans/World/EnvironmentAndFoliageAdvancementPlan.md)
- [Client 빌드·패키징 계획과 잔여 검증](Build/BuildAndPackagingPlan.md)
- [구현 기록](History/ImplementationLog.md)
- [개발 우선순위](Plans/Roadmap/DevelopmentPriorities.md)

## 상태 표기

- **코드 구현**: 현재 소스에서 경로를 확인했다는 뜻이며, UI·GPU·배포 실행까지 확인했다는 뜻은 아닙니다.
- **자동 검증**: 해당 CTest 또는 자동 검사에서 확인한 범위입니다.
- **사용자 실행 확인**: 구현 기록에 사용자 환경의 실제 실행 결과가 남아 있는 범위입니다.
- **미검증 / 계획**: 실행 결과가 없거나 설계·개발 계획에만 있는 범위입니다.

2026-11-20 구현 기록에는 `x64-ninja-debug` 빌드 및 CTest 44/44 통과가 사용자 확인으로 기록되어 있습니다. 현재 `x64-debug`/`x64-ninja-debug` CMake 구성에는 총 89개 CTest 타깃이 등록되어 있으며 이후 기능별 단위 검사 통과가 누적되어 있으나, 이는 최근 워크트리의 모든 변경, GPU 렌더링, 전체 UI 동작 또는 독립 배포를 일괄 보증하지 않습니다. 각 기능의 최신 상태와 남은 검증은 연결된 계획·구현 기록을 확인하세요.

## English

[English documentation index](README.en.md)
