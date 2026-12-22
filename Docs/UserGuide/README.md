# BamEngine 사용자 가이드

게임 제작자를 위한 시스템별 사용법. 엔진 내부 설계와 구현 계획은 상위 `Docs/`의 기술 문서에서 별도로 관리한다.

- 기준 환경: Windows x64, Visual Studio 2026, CMake/Ninja Debug·Release; DX12 주력, Vulkan 1.3 Preview. [Alpha 문서](../ReleaseNotes_v0.1_Alpha.md)는 릴리즈 준비 상태이며 실제 배포 성공 보증이 아니다.
- 현재 문서 색인·변경 대조 기준: `b75a19b5` (2026-12-23 KST). 개별 가이드의 기존 기준은 보존하며 새로 확인한 범위는 날짜별 갱신 절에서 표시한다.
- 검증 범위: 기존 사용법을 유지하면서 최근 소스·커밋과 구현 기록을 대조했다. 실제 관찰된 시연은 별도 명시하며 최신 전체 빌드·실행 검증은 수행하지 않았다. [문서 동기화 기록](../History/DocumentationSync-2026-12-23.md).

## 처음 시작하는 경우

[시작하기](GettingStarted.md) → [프로젝트 관리](ProjectManagement.md) → [에디터 기본 작업](EditorWorkflow.md) → [에셋과 프리팹](AssetWorkflow.md) → [2D](GameDevelopment2D.md) / [3D](GameDevelopment3D.md) → [빌드 및 패키징](BuildAndPackaging.md)

## 기능별 시연과 실습

[기능별 시연·실습 안내](DemoAndTutorials.md)에서 공개 샘플과 별도 데모 프로젝트의 차이, 따라 할 수 있는 예시, 결과 확인 방법, 시연 자료를 찾을 수 있다. 새로 확인한 예시는 개별 문서에 반영하며 이전 조사 기준 전체를 임의로 갱신하지 않는다.

## 시스템별 문서

| 문서 | 범위 |
|---|---|
| [시작하기](GettingStarted.md) | 사용 절차 및 주의 사항 |
| [프로젝트 관리](ProjectManagement.md) | 사용 절차 및 주의 사항 |
| [에디터 기본 작업](EditorWorkflow.md) | 사용 절차 및 주의 사항 |
| [에셋과 프리팹](AssetWorkflow.md) | 사용 절차 및 주의 사항 |
| [2D 게임 제작](GameDevelopment2D.md) | 사용 절차 및 주의 사항 |
| [3D 게임 제작](GameDevelopment3D.md) | 사용 절차 및 주의 사항 |
| [터레인 및 랜드스케이프](TerrainAndLandscape.md) | 지형 조형·페인트·PBR·절차적 생성·스플라인·멀티타일·식생·편집 레이어 |
| [애니메이션](Animation.md) | 애니메이션 제작 순서 (일부 파일 확인) |
| [물리와 충돌](Physics.md) | 사용 절차 및 주의 사항 |
| [입력 액션](InputActions.md) | 사용 절차 및 주의 사항 |
| [비주얼 스크립팅](VisualScripting.md) | 사용 절차 및 주의 사항 |
| [게임 UI](UIWorkflow.md) | 사용 절차 및 주의 사항 |
| [렌더링](Rendering.md) | 사용 절차 및 주의 사항 |
| [머티리얼 에디터와 셰이더 그래프](MaterialEditor.md) | 화면 구성·그래프 조작·단축키·매개변수·인스턴스·도메인별 사용 |
| [파티클 및 VFX](VFX.md) | 사용 절차 및 주의 사항 |
| [오디오](Audio.md) | 초기 조사 및 검증 안내 |
| [추가 시스템](AdvancedSystems.md) | 기능 목록 및 탐색 시작점 |
| [C++ 프로젝트 개발](CppDevelopment.md) | 사용 절차 및 주의 사항 |
| [플러그인 개발](PluginDevelopment.md) | 확장 경계 및 추가 조사 |
| [터미널, 개발자 콘솔 및 AI(MCP) 연동](TerminalConsoleAndAIGuide.md) | 개발자 콘솔(CVar)·내장 ConPTY 터미널·AI MCP 연결 및 활용 가이드 |
| [PIE, 빌드 및 패키징](BuildAndPackaging.md) | 사용 절차 및 주의 사항 |
| [문제 해결과 검증](Troubleshooting.md) | 사용 절차 및 주의 사항 |
| [소스 및 참고 문서](Sources.md) | 커밋 고정 근거 링크 |

## 상태 표기

이 문서는 엔진 내부 설계 설명보다 실제로 게임을 만드는 순서에 집중한다. 코드에서 진입점과 처리 경로를 확인한 기능과 파일 목록 또는 과거 문서만 확인한 기능을 구분한다.

| 표기 | 의미 |
|---|---|
| 코드 확인 | 소스에서 관련 인터페이스 또는 동작 경로를 직접 확인함. 실행 성공을 보증하지 않음 |
| 문서 확인 | 저장소의 사용자/설계 문서에 설명된 기능. 최신 구현과 일부 차이가 있을 수 있음 |
| 파일 확인 | 컴포넌트 또는 패널 헤더가 존재함. 실제 UI 연동, 기능 완성도는 추가 확인 필요 |
| 제안 | 제작을 위한 예시 구성. 엔진 기본 설정 또는 검증된 프리셋이 아님 |

메뉴 이름은 영어 기준 또는 소스의 의미를 사용한다. 한국어 로캘 및 창 크기에 따라 표시가 달라질 수 있다. 기존 문서에서 2026-11-20 Ninja Debug CTest 44/44 통과가 기록되어 있으나 최신 커밋의 테스트 결과로 간주하지 않는다.

## 유지보수

[문서 관리 규칙](Maintenance.md) · [문제 해결 및 검증 체크리스트](Troubleshooting.md)
