# Runtime 공개 헤더 의존성

Notion `ARCH-01`에서 [Runtime 코드 지도](RuntimeCodeMap.md)를 이어서 조사했다. 기준 커밋은 `72e67f12`이며 구조 개편 워크트리의 현재 파일을 읽었다. 이 문서는 `Runtime.h`가 제공하는 타입과 직접 소비자의 의존성까지 다룬다. [Notion 구조 개편 계획](https://app.notion.com/p/43390b2f7c8f8123af64d1003819f7f0)

## 공개 선언에 필요한 정의

[Runtime.h](../../../Engine/Source/Runtime/Public/Runtime.h)의 프로젝트 헤더 직접 포함을 20개에서 4개로 줄였다. 현재 남은 정의와 제약은 다음과 같다.

| 선언 | 현재 공급원과 제약 |
| --- | --- |
| `Runtime : Base`, 싱글톤 선언 | `Base.h`의 완전한 정의와 매크로가 필요하다. |
| `RUNTIMEDESC::RendererDesc` | 값 멤버이므로 [RendererDesc.h](../../../Engine/Source/Render/Public/RendererDesc.h)의 완전한 정의를 포함한다. 그 헤더는 `ERHIType`을 정의하고 포인터로 쓰는 전역 `RHIDesc`를 전방 선언한다. 구체 RHI는 렌더러나 Host가 직접 포함한다. |
| `Update`의 기본 인자 `ESystemPhase::All` | 열거값을 정의하는 [SystemPhase.h](../../../Engine/Source/World/System/Public/SystemPhase.h)를 포함한다. 기존 [System.h](../../../Engine/Source/World/System/Public/System.h)도 같은 헤더를 포함한다. |
| `m_GlobalRegistry`, 경로 값 멤버와 인라인 경로 함수 | `entt::registry`와 `std::filesystem::path`가 값으로 들어가므로 완전한 정의가 필요하다. 레지스트리 헤더를 직접 포함한다. 인라인 `ResolveProjectRelativePath`는 [PlatformPath.h](../../../Engine/Source/Core/Path/Public/PlatformPath.h)의 `Normalize`를 사용한다. |
| Renderer·Time·Input·Resource·Scene 등 서비스 멤버 | 포인터로 보유하는 서비스 타입을 전방 선언한다. 서비스의 완전한 정의는 [Runtime.cpp](../../../Engine/Source/Runtime/Private/Runtime.cpp)에서 직접 포함한다. |

## 의존성 정리 전 직접 소비자 9개

현재 `Engine/Source`에서 `Runtime.h`를 직접 포함하는 파일은 `Runtime.cpp` 하나다. 아래 표는 개편 시작 시점의 비교 자료다.

Engine·Editor·Client·Projects·Tools·Plugins에서 정확히 `#include "Runtime.h"`를 검색했다.

| 소비자 | 확인한 용도 |
| --- | --- |
| [Runtime.cpp](../../../Engine/Source/Runtime/Private/Runtime.cpp) | Runtime 생성·실행·종료와 서비스의 실제 사용 지점. |
| [Application.cpp](../../../Editor/Source/Application/Private/Application.cpp), [ClientGameRuntime.h](../../../Client/Source/Execution/Public/ClientGameRuntime.h) | Editor에서 생성·파괴를 호출한다. Client 헤더는 `Runtime*`와 `RendererDesc` 참조를 선언하고, 구현에서 생성·프레임·파괴를 사용한다. |
| [Editor_Includes.h](../../../Editor/Source/Editor_Includes.h) | Editor PCH가 `Runtime.h`를 공급한다. Editor 소스는 직접 include가 없어도 Runtime을 통해 유입된 타입을 볼 수 있다. |
| [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp), [SDLGPUShader.cpp](../../../Engine/Source/Render/RHI/Platform/SDLGPU/Private/SDLGPUShader.cpp) | 리소스 매니저는 프로젝트 상대 경로의 기준을 `Runtime::GetProjectRoot` 또는 현재 작업 디렉터리에서 선택한다. SDL GPU 셰이더는 Runtime의 프로젝트 상대 경로 변환을 호출한다. 두 곳의 대체 경로는 같은 동작을 보장하는지 따로 확인한다. |
| [ResourceHandleArchiveAdapter.h](../../../Engine/Source/Resource/Public/ResourceHandleArchiveAdapter.h) | 헤더 본문에서 `Runtime`, `RUNTIMEDESC`, `Runtime::Get` 사용이 없다. 경로와 팩 처리는 이미 `ResourceManager.h`가 포함하는 `PlatformPath.h`, `PakArchive.h`를 통해 접근한다. 이 어댑터를 직접 포함하는 경로를 8곳 확인했다. |
| [Texture.cpp](../../../Engine/Source/Render/Texture/Private/Texture.cpp), [RenderTarget.cpp](../../../Engine/Source/Render/RenderTarget/Private/RenderTarget.cpp) | 두 파일에서 Runtime 심볼 사용이 없다. Texture는 `PlatformPath.h`와 `Renderer.h`를 직접 포함하며 RenderTarget은 `Renderer.h`로 RHI에 접근한다. |

## 정적 그래프와 한계

2026-12-12 1차 개편 워크트리에서 `Engine/Source`의 C++ 소스·헤더·인라인 파일 711개를 조사했다. 따옴표 include를 같은 디렉터리, 소스 루트, 경로 끝이 일치하는 유일한 파일 순으로 연결했다. 파일 쌍은 한 번만 센다.

| 정적 지표 | 결과 |
| --- | --- |
| 해석한 직접 연결 | 2,676개. 셰이더·외부·생성 헤더 참조 21건은 제외했다. |
| 여러 파일이 서로 도달하는 강연결 요소 | `ResourceHandle.inl`에서 선언 헤더로 돌아가는 include를 제거한 뒤 0개. 소비자는 `ResourceHandle.h`를 포함한다. |
| Public에서 Private으로 직접 연결 | 0개. Engine 내부 파일 사이의 해석된 연결만 집계했다. |
| 직접 참조를 많이 받는 파일 | Types.h 125개, Engine_API.h 111개, ComponentAnnotations.h 95개 |
| 직접 참조가 많은 파일 | GraphGameplayLibrary.h 43개, DeferredSceneRenderer.cpp 42개, ActionTimelineSystem.cpp 38개 |
| 공통 헤더 의존 | Engine_Includes.h를 직접 포함하는 파일은 구현 파일 4개다. Public의 .h 파일 465개 중 공통 헤더 자체를 제외한 464개에서 직접·간접 경로가 없다. |
| Runtime.h | 초기 조사에서 직접 20개·전이 도달 142개였다. 이번 조사에서는 직접 4개·전이 도달 10개다. 직접 수신은 Engine/Source 내부 1개다. |

조건부 컴파일을 평가하지 않았고 꺾쇠 include, PCH와 Unity 생성 파일은 집계에서 제외했다. 이 수치로 빌드 시간이나 타깃 간 순환 여부를 판단할 수 없다.

[Engine CMakeLists.txt](../../../Engine/CMakeLists.txt)는 Engine의 기본 PCH로 `Engine_Includes.h`를 사용한다. 별도 OBJECT 타깃 세 개와 Engine 안의 ResourceDiagnostics.cpp, SaveGameMigration.cpp, ColliderShapeCodecs.cpp, EntityReferenceCodecs.cpp는 Unity와 PCH 없이 컴파일하도록 지정했다. [Editor](../../../Editor/CMakeLists.txt)는 Editor_Includes.h를 사용하며 [Client](../../../Client/CMakeLists.txt)는 Unity를 끈다.

### 2차 개편의 빌드 경계

- EngineResourceDependencies는 ResourceDependencySnapshot.cpp를 단독 컴파일해 Engine에 한 번만 연결한다. Handle.h가 사용하는 Types.h 때문에 GLM과 엔진의 GLM 컴파일 정의를 공유한다. 스냅샷을 수집하는 ResourceDiagnostics.cpp는 Engine에서 PCH와 Unity를 끄고 컴파일한다.
- 독립 SDK에 그래프 노드 헤더 6개와 ResourceDependencySnapshot.h를 추가했다. 새 헤더의 첫 include 검사와 별도로 생성된 리플렉션에서 그래프 노드가 중복 없이 등록되는지 확인한다.
- 첫 적용 때 엔진 내부 파일 727개와 직접 연결 2,775개를 확인했다. 두 번째 적용 후 같은 방식으로 집계한 결과는 파일 740개, 직접 연결 2,869개다. 해석하지 못한 참조 21건은 제외했다. 두 조사 모두 순환과 Public에서 Private으로 가는 직접 연결은 0건이다.
- 두 번째 적용에서 노드 헤더 10개, GraphGameplayTarget.h와 기존 호환 헤더 GraphGameplayLibrary.h를 SDK 검사 목록에 추가했다. [ReflectionBuild.cmake](../../../Engine/CMake/ReflectionBuild.cmake)는 FUNCTION 표시가 있는 헤더를 직접 수집한다. 노드를 추가할 때는 해당 기능 헤더에 한 번만 선언하고 GraphReflectionCheck에서 등록과 핀을 확인한다.

- 세 번째 적용 후 파일 745개와 직접 연결 2,921개를 집계했다. 해석하지 못한 참조 21건을 제외하면 순환과 Public → Private 직접 연결은 0건이다. 구현 파일이 늘어 전체 연결 수는 증가했다. DeferredSceneRenderer.cpp의 직접 연결은 39개에서 32개로, ActionTimelineSystem.cpp는 38개에서 36개로 줄었다. 빌드 시간은 측정하지 않았다.

## 공개 헤더의 의존성 선택

- 공개 선언에 필요한 타입과 컨테이너는 해당 헤더가 직접 포함한다. 예를 들어 InputManager.h는 SDL 이벤트 정의를 제공하고 LZ4Compressor.cpp가 압축 라이브러리를 포함한다.
- 공통 헤더를 통해 들어오던 이름은 소비자가 직접 지정한다. 게임 모듈은 엔진 타입에 `Engine::`을 붙이고 Windows 함수를 사용하는 위치에서 Windows.h를 포함한다.
- RectTransformComponent.h는 `rotation`의 `f32`를 위해 Types.h를 포함한다. ActionTimelineSystem.h는 ISystem과 같은 `const std::vector<Scene*>&`를 사용한다. 이 두 선언의 회귀는 UILayoutCheck와 ActionTimelinePlaybackCheck 빌드에서도 확인한다.
- [Renderer.h](../../../Engine/Source/Render/Public/Renderer.h)는 `uiCanvas` 초기화에 필요한 `entt::entity`와 `entt::null`을 `<entt/entity/entity.hpp>`에서 가져온다. [RendererHeaderCheck.cpp](../../../Engine/examples/SDKConsumerCheck/RendererHeaderCheck.cpp)는 Renderer.h를 먼저 포함하고 Windows에서는 DXGI 헤더를 뒤에 붙여 RPC의 `byte` 이름 충돌도 검사한다.
- [Delegate.h](../../../Engine/Source/Core/Event/Public/Delegate.h)는 표준 타입에 `std::`를 명시한다. 기존 Engine·Editor 구현에서 생략한 표준 이름은 Engine_Includes.h의 개별 using 선언과 filesystem 별칭으로 제공한다. SDK 소비자는 필요한 표준 헤더를 직접 포함하고 이름을 한정한다.
- Windows에서 ModuleManager.h는 `HMODULE`을 위해 Windows.h를 포함한다. minwindef.h를 단독으로 포함하면 Windows.h가 대상 아키텍처를 설정하기 전에 winnt.h가 처리될 수 있다. SDK 검사 목록의 ModuleManager가 이 헤더를 첫 include로 컴파일한다.
- 구현 파일에서 공통 헤더를 직접 포함하는 곳은 RuntimeSettingsManager.cpp, UIProjection.cpp, UITween.cpp, UISettingsMenuSystem.cpp다. 엔진 기본 PCH도 유지한다.

## 변경과 판정 기준

`ResourceHandleArchiveAdapter.h`에서 `Runtime.h`를 제거하고 어댑터 본문이 사용하는 `PakArchive.h`, `PlatformPath.h`, `Unicode.h`를 직접 포함했다. `Runtime.h`의 직접 소비자는 9개에서 8개가 됐다. Engine·Editor·Client 소스와 관련 검사 소스를 대상으로 따옴표 include 경로를 정적으로 읽었을 때 어댑터의 전이 도달 파일은 147개에서 85개로 줄었다. 이 값은 조건부 분기와 실제 PCH·Unity 적용을 평가한 빌드 측정치가 아니다.

어댑터 직접 소비자 8곳의 심볼을 대조했다. 예를 들어 `SceneArchive.cpp`와 `SceneArchiveCheck.cpp`의 `ReflectionRegistry`는 두 파일이 직접 포함하는 `Scene.h`에서 제공된다. `ImGuiManager.cpp`에는 Editor PCH를 통한 Runtime 경로가 별도로 남는다. 직접 소비자 파일은 수정하지 않았다.

이어서 `Texture.cpp`와 `RenderTarget.cpp`의 `Runtime.h` include를 제거했다. Texture는 파일 경로 처리에 `PlatformPath.h`, 두 구현은 RHI 접근에 `Renderer.h`를 각각 직접 포함한다. 이 변경 후 저장소 내 `Runtime.h` 직접 소비자는 6개다. 동일한 Engine 소스 정적 그래프에서 Texture의 전이 도달 파일은 146개에서 106개, RenderTarget은 143개에서 75개로 줄었다.

`ClientGameRuntime.h`는 `Runtime`과 `RendererDesc`를 전방 선언한다. Runtime과 서비스의 완전한 정의는 `ClientGameRuntime.cpp`에서 직접 포함한다. `Application.cpp`도 실제 호출하는 서비스의 헤더를 포함한다. Editor의 기존 PCH 사용 범위를 유지하기 위해 `Runtime.h`에서 빠진 서비스를 `Editor_Includes.h`에 직접 명시했다.

앞과 같은 정적 그래프 방식으로 비교하면 서비스 헤더를 옮긴 단계에서 `Runtime.h`의 전이 도달 파일은 142개에서 80개, `ClientGameRuntime.h`는 193개에서 110개로 줄었다. 사용자는 그 변경의 빌드와 테스트 통과를 보고했다.

설정 타입 분리 후 `Runtime.h`에서 도달하는 파일은 80개에서 10개로 줄었다. `Renderer.h`, `RHIs.h`, `DirectX12RHI.h`, `System.h`, `Scene.h`로 이어지던 연결이 사라졌다. Runtime·Editor·Client 구현과 Editor PCH에는 이전에 도달하던 프로젝트 헤더가 유지된다. 이 비교는 조건부 설정과 실제 컴파일러 해석을 포함하지 않는다.

설정 타입 분리 후 사용자가 빌드와 테스트 통과를 보고했다. 이 보고의 개별 CTest와 SDK 소비자 빌드 결과는 따로 확인하지 않았다.

### ARCH-03 공개 헤더와 Unity 의존 검사

[SDKConsumerCheck](../../../Engine/examples/SDKConsumerCheck/CMakeLists.txt)는 SDK의 `BamEngine::Engine` 타깃을 사용한다. [Runtime.h](../../../Engine/examples/SDKConsumerCheck/RuntimeHeaderCheck.cpp), [Renderer.h](../../../Engine/examples/SDKConsumerCheck/RendererHeaderCheck.cpp), [RendererDesc.h](../../../Engine/examples/SDKConsumerCheck/RendererDescHeaderCheck.cpp), [RenderCommands.h](../../../Engine/examples/SDKConsumerCheck/RenderCommandsHeaderCheck.cpp), [ShaderReflection.h](../../../Engine/examples/SDKConsumerCheck/ShaderReflectionHeaderCheck.cpp), [SystemPhase.h](../../../Engine/examples/SDKConsumerCheck/SystemPhaseHeaderCheck.cpp)를 각각 별도 소스의 첫 include로 검사한다. 이 타깃에서는 Unity와 PCH를 끄며, ResourceManager 사용 예제는 [main.cpp](../../../Engine/examples/SDKConsumerCheck/main.cpp)에 둔다.

#### World 헤더를 선택하는 기준

| 사용할 기능 | 포함할 헤더 |
| --- | --- |
| 핸들, 약한 참조, 엔티티의 소속 씬 포인터 | `Entity.h` |
| 엔티티 생성, 컴포넌트 추가·조회, 씬 레지스트리 | `Scene.h`와 해당 컴포넌트 헤더 |
| 시스템 상속 또는 등록 | 각각 `System.h`, `SystemManager.h`. 구현에서 씬 멤버를 호출하면 `Scene.h`를 직접 포함한다. |
| 변환 계산과 계층 갱신 | `TransformSystem.h`. 월드 행렬을 직접 읽을 때는 `WorldTransformComponent.h`도 포함한다. |

`System.h`는 Scene을 전방 선언한다. 파생 클래스의 갱신 함수는 `const std::vector<Engine::Scene*>&`를 받는다. 외부 모듈에서 `Engine::f32` 등 엔진 타입을 사용할 때 네임스페이스를 명시한다.

World의 헤더 36개에서 공통 헤더를 직접 포함하는 파일은 없다. 시스템을 모으는 `Systems.h`와 `RuntimeSystemManifest.h`에서도 위 정적 그래프상 간접 경로가 사라졌다. Entity.h, System.h, TransformSystem.h, Scene.h에서 도달하는 엔진 내부 파일은 자기 자신을 제외하고 각각 2개, 8개, 12개, 21개다.

독립 SDK에 Entity, EntityPool, SceneManager, System, SystemManager, TransformSystem, WorldComponents, EventBindingSystem 단독 포함 검사를 추가했다. SceneHeaderCheck는 소비자 타입으로 컴포넌트 템플릿을 인스턴스화한다. 엔진과 에디터 회귀 범위는 SceneArchiveCheck, SceneStreamingCheck, RuntimeSystemManifestCheck, SplineCurveCheck, NetworkRpcCheck, TransformEditorCheck, TransformInheritanceCheck다.

#### Renderer에서 구체 RHI 헤더 분리

일반 렌더러 소비자는 [Renderer.h](../../../Engine/Source/Render/Public/Renderer.h)에서 [공통 RHI 인터페이스](../../../Engine/Source/Render/RHI/Public/RHI.h)를 사용할 수 있다. SDL GPU와 DirectX 12가 필요한 [Renderer 초기화](../../../Engine/Source/Render/Private/Renderer.cpp), [Editor 시작](../../../Editor/Source/Application/Private/Application.cpp), [Client 시작](../../../Client/Source/Main.cpp)은 필요한 백엔드 헤더를 직접 포함한다. [ImGuiManager.cpp](../../../Editor/Source/ImGui/Private/ImGuiManager.cpp)는 공통 RHI와 텍스처 식별에 쓰는 `DirectX12Texture.h`를 직접 포함한다. 기존 `RHIs.h`는 명시적으로 포함하던 SDK 코드를 위해 경로를 유지한다. 기존에 `Renderer.h`를 통해 구체 백엔드 타입을 얻던 외부 코드에는 해당 백엔드 헤더의 직접 include가 필요하다.

구체 RHI를 분리한 단계에서 따옴표 include의 전이 도달 파일은 `Renderer.h`가 75개에서 66개, Editor PCH가 147개에서 138개로 줄었다. 두 경로 모두 `SDLGPURHI.h`와 `DirectX12RHI.h`에 도달하지 않는다.

#### ARCH-05 CSV 데이터 테이블 빌드 경계

[EngineDataTable](../../../Engine/CMakeLists.txt)은 [DataTable.cpp](../../../Engine/Source/Gameplay/Private/DataTable.cpp)를 Unity와 PCH 없이 컴파일한다. [DataTable.h](../../../Engine/Source/Gameplay/Public/DataTable.h)는 내보내기 매크로와 표준 헤더만 사용한다. `int32`와 `f32`의 실제 타입인 `std::int32_t`와 `float`을 직접 적어 GLM과 엔진 공통 헤더 의존성을 제거했다. CSV 형식과 조회 규칙은 유지한다.

두 OBJECT 타깃은 Engine의 일반 소스 목록에서 각각 제외하고 기존 DLL 또는 웹 정적 라이브러리에 한 번씩 포함한다. 셰이더 리플렉션만 SPIRV-Cross와 Reflection에 연결한다. `StrategyRpgHelpers.cpp`는 UI 투영, `ActionCombatHelpers.cpp`는 계층과 타임라인 컴포넌트를 사용하므로 이번 분리에서 제외했다.

`EngineDataTable`과 `EngineShaderReflection`을 먼저 빌드하고 `GameplayCommonCheck`에서 CSV 조회·편집·저장과 세션 초기화를 확인한다. 독립 SDK 구성은 아래 절을 따른다.

#### ARCH-05 셰이더 리플렉션 빌드 경계

vcpkg의 `spirv-cross-c` 타깃이 `include/spirv_cross`를 검색 경로로 제공하므로 구현에서는 `<spirv_cross_c.h>`를 사용한다. Editor의 .spv 임포트와 SDL GPU 셰이더 생성이 이 구현을 사용한다.

[ShaderReflection.cmake](../../../Engine/CMake/ShaderReflection.cmake)의 `EngineShaderReflection`은 [ShaderReflection.cpp](../../../Engine/Source/Render/Shader/Private/ShaderReflection.cpp) 하나를 Unity와 PCH 없이 컴파일한다. 엔진 내부 include 경로는 Core/Public과 Render/Shader/Public 두 곳이다. Reflection 주석과 SPIRV-Cross는 이 타깃이 직접 참조한다.

[Engine/CMakeLists.txt](../../../Engine/CMakeLists.txt)는 같은 구현 파일을 일반 소스 목록에서 빼고 객체를 한 번만 포함한다. 객체만으로 링크 의존성이 전달되지 않으므로 Engine도 `spirv-cross-c`를 PRIVATE로 연결한다. Windows에서는 `ENGINE_EXPORTS`로 기존 Engine.dll에서 `ReflectSPIRV`를 내보낸다. 웹에서는 기존 Engine 정적 라이브러리에 객체를 포함한다. 공개 헤더의 `EShaderType` 등록은 기존 Engine Reflection 생성 경로에 남는다.

[공개 경로 선별 함수](../../../Engine/CMake/EnginePublicIncludes.cmake)는 Engine과 [외부 SDK](../../../Engine/CMake/BamEngineConfig.cmake)가 각자 수집한 헤더 순서를 유지하고 Public 경로에서 Private을 제외한다. 아래 SDK 검사에서 소스 루트나 Private 경로가 노출되면 구성이 실패한다. 링크 시에는 [검사 코드](../../../Engine/examples/SDKConsumerCheck/ShaderReflectionHeaderCheck.cpp)가 DLL의 실제 함수를 참조한다. 실행 시 빈 입력의 기본값을 확인한다. 유효한 바이트코드는 Editor의 ShaderImporter에서 기존 셰이더를 다시 가져와 진입점과 리소스 바인딩을 비교한다.

#### RenderCommands와 ShaderReflection의 공통 헤더 의존 분리

[RenderCommands.h](../../../Engine/Source/Render/Public/RenderCommands.h)는 정점, 경계 상자, 재질 상수, 텍스처 슬롯과 UI 마스크의 정의를 직접 포함한다. [ShaderReflection.h](../../../Engine/Source/Render/Shader/Public/ShaderReflection.h)에는 반사 결과와 `ReflectSPIRV` 선언에 필요한 헤더를 남겼다. [RHI.h](../../../Engine/Source/Render/RHI/Public/RHI.h)는 셰이더 변형 단계 타입의 기존 제공 경로를 유지한다. 공개 RHI·셰이더 구조체와 일부 검사 코드가 공통 헤더의 `using`에 의존하던 위치는 타입 이름을 명시했다. 렌더 제출 데이터, 셰이더 반사 처리와 GPU 상수 버퍼 배치는 기존 정의와 대조했다.

이 변경 후 정적 그래프에서 `Renderer.h`는 66개에서 64개, `RenderCommands.h`는 54개에서 51개로 줄었다. 두 헤더와 `RHI.h`에서 `Engine_Includes.h`로 이어지는 경로가 사라졌다. Engine과 Editor는 내부 빌드에 기존 PCH를 사용한다. 정적 그래프의 파일 수는 실제 컴파일 시간을 나타내지 않는다.

#### 리소스 헤더가 단독으로 컴파일되는지 확인하기

SDK의 `main.cpp`에서 `ResourceManager.h`를 포함하면 `Resources.h`에 나열된 순서에 따라 앞선 선언이 뒤쪽 헤더의 누락을 가릴 수 있다. [SDK 검사 목록](../../../Engine/examples/SDKConsumerCheck/CMakeLists.txt)의 `foreach`에 헤더 이름을 추가하면 해당 헤더만 포함하는 소스가 SDK 빌드 디렉터리에 생성된다. 저장 슬롯 API는 `SaveGameManager.h`, 그래프 호출 API는 `GraphGameplayApi.h`를 첫 헤더로 컴파일한다. 전체 검사 대상은 위 CMake 목록에서 관리한다.

[RHIResource.h](../../../Engine/Source/Render/RHI/Public/RHIResource.h)에서 기하 타입 모음인 `Structs.h`를 제거했다. [RHIPipeline.h](../../../Engine/Source/Render/RHI/Public/RHIPipeline.h)의 입력 레이아웃은 `Vertex.h`, [SpriteAtlas.h](../../../Engine/Source/Sprite/Public/SpriteAtlas.h)의 픽셀 영역은 `Rect.h`가 제공한다. 정적 그래프에서 RHIResource의 전이 도달 파일은 32개에서 21개, Model은 55개에서 45개, RenderCommands는 51개에서 42개로 줄었다.

#### ResourceManager를 사용하는 코드의 include 기준

[ResourceManager.h](../../../Engine/Source/Resource/Public/ResourceManager.h)는 기본 리소스, 핸들, 경로 및 로드 템플릿의 정의를 제공한다. 구체 리소스 헤더 목록은 [Resources.h](../../../Engine/Source/Resource/Public/Resources.h)에 있다. [ResourceLoaders.cpp](../../../Engine/Source/Resource/Private/ResourceLoaders.cpp)와 여러 리소스 타입을 등록하는 [ReflectionPropertyDrawer.cpp](../../../Editor/Source/ImGui/InspectorPanel/Private/ReflectionPropertyDrawer.cpp)는 목록을 직접 포함한다. Editor PCH도 기존 소비자를 위해 목록을 직접 포함한다.

SDK에서 매니저를 생성하고 메트릭을 읽는 예제는 [main.cpp](../../../Engine/examples/SDKConsumerCheck/main.cpp)처럼 `ResourceManager.h`를 먼저 포함한다. `GetResourceHandle<Mesh>`처럼 구체 타입을 쓰는 코드는 `Mesh.h`도 직접 포함한다. 기존에 매니저 헤더를 통해 구체 타입을 사용하던 외부 코드에도 이 변경이 필요하다.

정적 그래프에서 매니저의 전이 도달 파일은 72개에서 24개, `ResourceHandleArchiveAdapter.h`는 77개에서 29개로 줄었다. Editor PCH는 138개다. 중복 파일명으로 해석하지 못한 include와 외부 라이브러리는 이 수치에서 제외했다.

Editor의 [ResourcePicker.h](../../../Editor/Source/ImGui/Public/ResourcePicker.h)는 템플릿에서 직접 캐스트하는 Texture와 Sprite 정의를 포함한다. MaterialInterface·Model·Mesh 정의를 사용하는 [ResourceFieldThumbnail.cpp](../../../Editor/Source/ImGui/Private/ResourceFieldThumbnail.cpp)는 Editor와 [ReflectionInspectorCheck](../../../Editor/CMake/Checks.cmake)가 함께 컴파일한다. 썸네일 요청은 Editor에서 `ResourcePicker.cpp`가 처리하고 검사에서는 `ReflectionInspectorCheck.cpp`가 기록한다. 두 구현은 같은 타깃에 연결하지 않는다.

#### LoadResource에서 읽기 실패를 추적하는 순서

파일로 시작하면 먼저 `LoadFile`이 기존 키와 경로를 조회한다. 새 파일이면 [ResourceLoaders.cpp](../../../Engine/Source/Resource/Private/ResourceLoaders.cpp)의 `RegisterExplicitLoader`에서 등록한 확장자로 타입을 선택한다. 예를 들어 `tree.BamMesh.BeVe`는 `.bammesh`로 메시 로더를 찾고 원래 경로로 BEVE를 읽는다. `.bamphysmat`은 별도로 `PhysicsMaterial::Create → AddResource`를 사용한다.

1. [ResourceManager.inl](../../../Engine/Source/Resource/Public/ResourceManager.inl)의 `LoadResource<T>`는 소유 스레드와 종료 상태를 확인하고 입력에서 등록 키와 경로를 구한다. 키가 캐시에 있으면 핸들의 타입을 검사하고 바로 반환한다.
2. 캐시에 없으면 [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp)의 `TryLoadArchive → ResolveResourceArchiveFormat`이 팩의 JSON·BEVE 표시를 우선한다. 그 외에는 마지막 확장자로 결정한다. `.bamvfx`는 JSON 판정을 먼저 적용하며 그 밖의 `.bam*`은 BEVE로 읽는다.
3. `std::nullopt`이면 호출자가 원본 인자로 `T::Create`를 호출한다. 아카이브 읽기·생성·복원 또는 등록 실패는 유효하지 않은 핸들로 반환한다. 이 경우 원본 생성을 시도하지 않는다.
4. 파일 읽기가 성공하면 `T::CreateEmpty`로 객체를 만든다. 읽기 컨텍스트에는 해석한 파일 경로를 넣고, 복원 실패 시 객체를 해제한다. 성공 시 묶음 참조 여부와 요청 경로를 기록한 뒤 `AddResourceInternal`에 등록을 맡긴다.

JSON·BEVE나 팩 API를 직접 쓰는 SDK 소비자는 각각 `<archive/JsonArchive.h>`, `<archive/BeveArchive.h>`, `"PakArchive.h"`를 포함한다. [ResourceHandleCheck.cpp](../../../Engine/examples/ResourceHandleCheck.cpp)의 `CheckResourceArchiveContext`는 원본 생성과 JSON·BEVE의 누락 파일 실패, 같은 키 재시도, 키·경로 보존, 캐시 재사용과 Reload를 검사한다. 이 검사에서 `missing.json`과 `missing.bamprobe`의 읽기 실패 로그는 의도한 결과다.

저장 시 `SaveToJsonFile`과 `SaveToBeveFile`은 `SaveResourceArchive`에서 읽기 전용 경로, 번들 루트, 기존 번들 참조와 덮어쓰기 대상을 확인한다. 직렬화와 파일 저장이 모두 성공해야 새 번들 참조를 표시한다. 등록 이후의 참조와 해제는 [리소스 수명 지도](ResourceLifetimeCodeMap.md)를 따른다.

`CheckResourceFileKey`은 같은 디렉터리의 `outside-assets.bammesh.json`과 `outside-assets.BamMesh.BeVe`를 각각 인덱스 3개와 6개로 복원하고, 두 핸들이 다르며 BEVE를 다시 요청하면 같은 핸들이 반환되는지 검사한다.

Editor의 `Application`과 `PIEManager`는 `std::unique_ptr<archive::JsonArchive>`로 스냅샷을 소유한다. 생성 도중 예외가 발생하면 이미 생성된 멤버를 정리해야 하므로 생성자에서도 삭제 코드가 필요할 수 있다. 두 클래스 모두 헤더에서 아카이브를 전방 선언하고 생성자와 소멸자는 `<archive/JsonArchive.h>`를 포함한 구현 파일에 정의한다.

#### 실행 순서

워크트리 루트에서 x64 개발자 PowerShell로 실행한다. 다음 명령은 헤더 변경의 영향을 받는 검사 9개를 선별한다. 비-Unity 검증은 아래처럼 별도 디렉터리를 구성하고 기존 PCH를 사용해 번역 단위 사이의 의존성을 확인한다.

```powershell
cmake --preset x64-ninja-debug -B out/build/x64-ninja-debug-no-unity -DCMAKE_UNITY_BUILD=OFF
$engineBuild = 'out/build/x64-ninja-debug-no-unity'
cmake --build $engineBuild --target Editor Client SceneArchiveCheck ResourceHandleCheck AssetReferenceCheck RenderGraphCheck RenderPipelineProfileCheck MeshInstancingCheck MaterialFeatureFlagsCheck ShaderGraphCheck TextureMipmapCheck
ctest --test-dir $engineBuild -R '^(SceneArchiveCheck|ResourceHandleCheck|AssetReferenceCheck|RenderGraphCheck|RenderPipelineProfileCheck|MeshInstancingCheck|MaterialFeatureFlagsCheck|ShaderGraphCheck|TextureMipmapCheck)$' --output-on-failure --no-tests=error
```

기존 Debug 빌드로 빠르게 확인할 때는 구성 명령을 생략하고 `$engineBuild`를 `out/build/x64-ninja-debug`로 지정한다. 위 필터를 사용하면 9개가 실행돼야 한다. 전체 검증에는 모든 대상을 빌드하고 `-R`을 생략한다.

같은 Engine 빌드를 독립 SDK 소비자에 지정한다. [SceneHeaderCheck.cpp](../../../Engine/examples/SDKConsumerCheck/SceneHeaderCheck.cpp)는 SDK 소비자만 아는 타입으로 `Entity::AddComponent`와 `GetComponent`를 인스턴스화한다. [CMake 검사 목록](../../../Engine/examples/SDKConsumerCheck/CMakeLists.txt)은 공개 헤더 110개를 각각 별도 소스 파일의 첫 헤더로 포함한다. 공통 헤더를 제거한 48개와 후속 빌드에서 확인한 RectTransformComponent.h, ActionTimelineSystem.h 등 6개를 포함한다. Windows x64 MSVC용 SDK에서 Unity와 PCH를 끄고 컴파일하며 CTest에서는 실행 파일 하나를 검사한다.

```powershell
$root = (Get-Location).Path
$config = 'Debug'
$sdkBuild = 'out/build/sdk-public-headers'
cmake -S Engine/examples/SDKConsumerCheck -B $sdkBuild -G "Visual Studio 18 2026" -A x64 "-DCMAKE_CONFIGURATION_TYPES=$config" "-DBAMENGINE_ROOT=$root" "-DBAMENGINE_BUILD_DIR=$root/$engineBuild"
cmake --build $sdkBuild --config $config --target SDKConsumerCheck
ctest --test-dir $sdkBuild -C $config --output-on-failure --no-tests=error
```

기존 Release 엔진을 사용할 때는 위 구성 명령 전에 `$engineBuild = 'out/build/x64-ninja-release'`, `$config = 'Release'`, `$sdkBuild = 'out/build/sdk-public-headers-release'`로 지정한다. SDK 구성은 엔진의 빌드 구성과 일치해야 한다.

독립 SDK의 CTest는 가져온 Engine.dll 디렉터리에서 실행한다. `SDKConsumerCheck`가 한 번 실행되고 통과해야 한다. 엔티티 변환 범위 적용 또는 복원 실패는 종료 코드 4, CSV 로드나 정수 조회가 실패하면 3, 빈 SPIR-V 입력의 기본값이 달라지면 2, ResourceManager 생성이 실패하면 1을 반환한다.

[SDK 소비자](../../../Engine/examples/SDKConsumerCheck/main.cpp)는 DLL에서 `GetDependencySnapshot`과 `HasKnownCycle`을 호출한다. 종료 코드 5는 활성 리소스 수와 스냅샷 크기의 불일치, 6은 단독 노드의 순환 오판, 7은 자기 참조 누락이다. 두 함수의 내보내기가 누락되면 실행 전 링크 단계에서 실패한다.

사용자가 ResourceManager 공개 헤더 분리 후 빌드·테스트 통과를 보고했다. 개별 검사와 빌드 구성은 별도로 확인하지 않았다. 아카이브 읽기 분리 후에는 위 검증과 함께 같은 빌드 디렉터리에서 다음 소비자를 확인한다.

```powershell
cmake --build $engineBuild --target BuiltInMeshWindingCheck TilemapCheck ResourcePreloaderCheck CloudResourcesCheck ReflectionInspectorCheck PakArchiveCheck ShortcutManagerCheck
ctest --test-dir $engineBuild -R '^(BuiltInMeshWindingCheck|TilemapCheck|ResourcePreloaderCheck|CloudResourcesCheck|ReflectionInspectorCheck|PakArchiveCheck|ShortcutManagerCheck)$' --output-on-failure --no-tests=error
```

## ResourceManager의 프로젝트 루트 역참조

[Runtime::ConfigurePaths](../../../Engine/Source/Runtime/Private/Runtime.cpp)가 시작 프로젝트 루트를 정규화한 뒤 [RuntimePathScope](../../../Engine/Source/Core/Path/Private/RuntimePathScope.h)에 등록한다. [PlatformPath.cpp](../../../Engine/Source/Core/Path/Private/PlatformPath.cpp)가 이 값과 현재 프로젝트 루트를 별도로 보관한다. 초기화 실패 시 이전 값으로 되돌리고 정상 종료 시 서비스 해제가 끝난 뒤 시작 루트만 비운다. 두 값은 프로세스에서 공유한다. 실행 중 프로젝트를 바꿔도 시작 루트는 바꾸지 않는다.

| 호출 경로 | 기준과 확인할 위치 |
| --- | --- |
| 가상 URI와 Pak | [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp)의 `ToProjectRelativePath`가 가상 URI, 물리 경로의 가상 URI 변환, 마운트한 팩의 URI 순으로 확인한다. |
| 일반 파일의 키 | 시작 루트가 있으면 그 루트, 없거나 canonical 변환이 실패하면 작업 디렉터리 기준이다. `filesystem::relative`가 실패하면 절대 경로 또는 원래 입력을 사용한다. `../`를 포함한 키가 가능하다. |
| 프로젝트 전환 후 일반 상대 경로 | `LoadFile`은 시작 루트와 활성 루트가 다르면 `ResolveFileKey`로 먼저 키를 결정한다. 같은 문자열의 이전 프로젝트 키가 새 파일보다 먼저 선택되는 것을 방지한다. 실제 파일 선택 순서는 `PlatformPath::ResolveUri`에 따른다. |
| 파일 존재 검사 | 가상 키는 URI로 팩과 디스크를 확인한다. 일반 키는 실제 로더에 넘길 물리 경로로 확인한다. |
| [SDL GPU 셰이더](../../../Engine/Source/Render/RHI/Platform/SDLGPU/Private/SDLGPUShader.cpp) | 상대 파일은 시작 루트에 결합하고 절대 파일은 그대로 사용한 뒤 `weakly_canonical`을 적용한다. 시작 루트가 없으면 상대 경로는 작업 디렉터리 기준이다. 파일 입력과 메모리 바이트코드 우선순위, SPIR-V 반사 처리는 그대로다. |

### Editor 프로젝트 전환과 키 충돌 조건

[ProjectSessionManager](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)는 이전 프로젝트의 `Project://`와 `Mount://` 리소스를 정리한 뒤 활성 루트와 마운트를 교체한다. 에셋 디렉터리와 마운트 밖의 일반 파일은 캐시에 남을 수 있다. A에서 시작해 `nested/B`로 전환한 예를 보자.

- A의 `mesh.bammesh.json`과 B의 동명 파일은 각각 `mesh.bammesh.json`, `../nested/B/mesh.bammesh.json`으로 구분한다. B에서 앞의 파일명을 상대 경로로 요청할 때 원문만으로 조회하면 A가 반환될 수 있다.
- B의 캐시 키를 다시 B 기준으로 열면 `nested/nested/B`를 찾게 된다. 파일 존재 검사와 로더는 같은 물리 경로를 사용해야 한다.
- 키를 명시해 이미 등록한 핸들을 찾으려면 `FindHandleByKey`, 파일을 찾으려면 `FindHandleByFilePath`를 사용한다. 전환 후에도 작업 디렉터리나 가상 루트에 동명 파일이 있으면 `ResolveUri`의 기존 탐색 순서가 적용된다.

### 회귀 검사

- [ResourceHandleCheck](../../../Engine/examples/ResourceHandleCheck.cpp)의 `CheckResourceFileKey`는 시작 루트 유무를 나눠 A → B → A를 모사한다. 루트가 있을 때 B의 동명 파일을 상대 경로로 먼저 열고 절대 경로 조회와 비교한다. 두 메시의 인덱스 수, 경로, 키, 핸들과 A 복귀 후 재사용을 확인한다.
- [VirtualPathCheck](../../../Engine/examples/VirtualPathCheck.cpp)는 초기화 실패 복원, 성공 후 활성 루트 교체, 시작 루트 해제를 검사한다. 두 검사 모두 실제 GPU Runtime을 시작하지 않는다.
- 실환경에서는 Editor 허브에서 A → B → A로 전환한다. `Project://`와 외부 마운트가 새 프로젝트를 따르는지, SDL GPU의 상대 셰이더 경로는 시작 루트를 유지하는지 각각 확인한다. 시작 경로·캐시 키 변경으로 얻은 성능 수치는 없다.
