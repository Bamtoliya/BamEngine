# 문서 최신화 및 원본 대응 (2026-12-23 KST)

- 코드 기준: 조사 시작 `b75a19b5`, 커밋 직전 로컬 HEAD `cbddee17` 및 변경 내역 `46e69d63`, `67745743`, `1875392b`, `7f230a2a`, `f498eeae`, `810bff28`, `522b5a27`. Alpha 패키지 정리/위생 검사는 `cbddee17`에 별도 커밋되었으며 릴리즈 완료로 간주하지 않는다.
- 범위: 추적 Markdown 213개 및 사용자 가이드/릴리즈 초안 등 220개 파일의 상대 Markdown 링크 일괄 정적 조사. 파일명이 유일하고 존재하는 대상으로만 1072개 유일 파일명 기반 경로 수정 후 추가 14개 로컬 경로 및 227개 Notion 연구 항목 링크를 연결했다. 과거 SHA 고정 링크 및 결정/이력 원문은 보존했다.
- Notion 설계 DB 00~55, 56개 설계 문서 및 기술 연구 DB 137개 항목의 메타데이터 인벤토리를 확인했다. 설계 DB 22개 활성 페이지, 이전 프로젝트 소개 페이지 1개 및 변경과 직접 관련된 기술 연구 4개(FP-06, FP-14, FP-16, FP-37)를 실제 갱신했다. 나머지 보관·미변경·연구 문서는 본문과 SHA를 일괄 덮어쓰지 않았다.
- 검증: 이번 작업은 문서 및 원본 소스 정적 조사로, 신규 빌드·CTest·전체 UI/Client 실행을 하지 않았다.

## 현재 구현 대조

| 영역 | 현재 원본 | 확인 범위 / 남은 검증 |
|---|---|---|
| 빠른 시작 / 프로젝트 | [사용자 가이드](../UserGuide/README.md), [ProjectManagement](../UserGuide/ProjectManagement.md) | GameTemplateService 4종 템플릿 생성 흐름 정적 확인; 신규 프로젝트 실제 실행 별도 |
| C++/World | [CppDevelopment](../UserGuide/CppDevelopment.md), [SceneEntityCodeMap](../Technical/Core/SceneEntityCodeMap.md) | 값 반환 CreateEntity 예제 수정; SDK 컴파일 미검증 |
| 모듈·플러그인·MCP | [PluginDevelopment](../UserGuide/PluginDevelopment.md), [EditorBridgeAndPluginMcpPlan](../Plans/Editor/EditorBridgeAndPluginMcpPlan.md) | 기존 기록 88개, 재촬영 76개 구성; 프로젝트별 동적 목록 확인 필요 |
| 애니메이션/VFX | [Animation](../UserGuide/Animation.md), [VFX](../UserGuide/VFX.md) | T1~T4 및 M3~M5 반영; 타이밍·커브 UI 전체 재검증 별도 |
| 렌더링/물 | [Rendering](../UserGuide/Rendering.md), [TerrainAndLandscape](../UserGuide/TerrainAndLandscape.md) | 물 개선 커밋 및 깜빡임 진단 0~26; 최신 GPU 재현·근본 원인 미해결 |
| 2D/3D 물리 | [Physics](../UserGuide/Physics.md) | Jolt/Box2D 경로, KCC 경사로 수정; 리그레션 실행 별도 |
| 패키징 | [BuildAndPackaging](../UserGuide/BuildAndPackaging.md), [Alpha 노트](../ReleaseNotes_v0.1_Alpha.md) | 대상 표와 릴리즈 준비 범위, cbddee17 위생 검사 반영; 배포 검증 별도 |
| 시연 | [DemoAndTutorials](../UserGuide/DemoAndTutorials.md) | Nature Game View, 씬 Undo, 파티클 Undo, Material Preview 실제 촬영. GitHub 문서 전용 브랜치 aacee075. |

## 링크 검증 잔여

의도적으로 제거된 구 ProjectSlime 게임 기획 원문에 대한 역사적 상대 .md 링크 8건은 그대로 보존했다. 현재 기획을 공개 Git에 복원하지 않고 별도 Notion 게임 DB를 원본으로 사용한다. 연구 자료 이전분은 [기술 연구 DB](https://app.notion.com/p/43190b2f7c8f8196a4bfd54425508ad9) 및 [설계 대응표](https://app.notion.com/p/43190b2f7c8f818bbca4d9ce11cc4752)에서 원본을 확인해야 한다. 누락 자료를 임의 생성하지 않았다.

| 문서 | 잔여 링크 수 |
|---|---:|
| `Docs/History/ImplementationLog.md` | 8 |

## 이후 운영

전체 문서에 동일 SHA를 강제하지 않는다. 변경된 API/기능 범위만 대조하여 현재 절을 갱신하고, 이력·연구·설계의 당시 기록은 보존한다. 변경 후 상대 링크, 샘플 경로, 검증 상태를 확인하고 Notion 활성 설계에 해당 Git 원본을 연결한다.
