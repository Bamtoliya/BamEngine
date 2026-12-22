# 머티리얼-셰이더 그래프 통합 및 실시간 3D 프리뷰 개발 계획

- 작성일: 2026-11-19
- 상태: Phase 1~3 및 Step 1~2 구현 완료, Phase 4 중 Custom UV0/1 경로 구현, 이번 변경의 빌드·셰이더 검사·실환경 검증 대기
- 2026-12-06: 셰이더 그래프 개편(노드 확장 지점·출력 구조·POM·샘플러·테셀레이션) 계획을 7절에 추가. G2·G6 방향 확정, 진행 순서는 7.2절.
- 공통 기준: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md), [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md), [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md)
- 선행 기반: [EngineDevelopmentPlan.md](../Roadmap/EngineDevelopmentPlan.md) 9·10절, [GraphFoundation.md](../../Technical/Graph/GraphFoundation.md), [GraphPanel.md](../../Technical/Graph/GraphPanel.md), [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md)
- 통합 우선순위 연결: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) (머티리얼 및 셰이더 그래프 저작 파이프라인 고도화)
- 관련 소스: `MaterialEditor.cpp`, `MaterialEditorCanvas.cpp`, `MaterialEditorShader.cpp`, `MaterialPreviewRenderer.cpp`, `ShaderGraphCompiler.cpp`
- 현재 상태 메모(2026-12-05 코드 확인): 셰이더 그래프 편집은 `MaterialEditor`(`MaterialEditorCanvas.cpp`·`MaterialEditorShader.cpp`)로 이관되었고 `GraphPanel`은 Logic 도메인만 연다(`GraphPanel.FileDomainMismatch`). `GraphPanelShader.cpp`·`GraphPanelMaterial.cpp`는 이관 주석만 남아 있다. 아래 1·2절과 Phase 2의 "GraphPanel Shader 모드" 서술은 이관 전 기록이다. 그래프 편집기 공용화는 [GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md)를 따른다.

---

## 1. 목적과 비전

현재 BamEngine에는 3D PBR 머티리얼을 편집하고 실시간 3D 구체/큐브로 관찰할 수 있는 `MaterialEditor`와, 노드 기반으로 HLSL을 컴파일할 수 있는 `GraphPanel`(Shader 도메인)이 각각 독립적으로 구현되어 있다.
그러나 머티리얼 에디터에서 노드 그래프로 원클릭 진입하는 연결 통로가 없고, 그래프 패널 내부에서는 2D 평면 쿼드 프리뷰만 제공되어 3D PBR 조명 하이라이트·거칠기·메탈릭 특성을 실시간으로 체감하기 어렵다.

본 계획의 목표는 언리얼 엔진(Unreal Engine)의 **머티리얼 에디터(Material Editor)** 및 유니티의 **셰이더 그래프(Unity Shader Graph)** 와 동등한 수준으로,
머티리얼 에디터에서 노드 그래프로 즉시 진입하고, **3D 실시간 프리뷰(Sphere/Cube)를 직접 확인하면서 셰이더 노드를 저작 및 핫스왑하는 통합 파이프라인**을 구축하는 것이다.

> [!IMPORTANT]
> **설계 핵심 원칙:**
> 1. **에셋 참조와 소유권의 명확성:** 머티리얼 에셋(`.bammat.json`)은 소스 셰이더 그래프(`.bamgraph.json`)의 경로를 소유·참조하며, 그래프 에셋 자체는 독립적인 리소스로 관리되어 다른 머티리얼에서도 재사용될 수 있다.
> 2. **실시간 피드백 루프 (Live Feedback Loop):** 노드 연결이나 파라미터가 수정되면 디바운스(Debounce) 타이머를 통해 HLSL 생성 및 DXIL 메모리 컴파일이 백그라운드에서 수행되고, 3D 머티리얼 프리뷰(`MaterialPreviewRenderer`)에 무중단 핫스왑(Hot-swap)된다.
> 3. **안전성 및 Fallback 보장:** 노드 저작 중 구문 오류나 핀 미연결 상태가 발생해도 렌더러가 크래시되지 않으며, 직전 정상 셰이더(`LastGood`)를 유지하고 에디터 진단 패널에 경고를 표시한다.
> 4. **로캘 및 UI/UX 통일성 준수:** `Docs/EngineEditorClientGuidelines.md` 14·19절에 따라 모든 표시 텍스트는 원본 CSV(`Editor.MaterialEditor.csv`, `Editor.GraphPanel.csv`)에 등록하고, UI 패턴(버튼 순서, 툴바 레이아웃, 아이콘)을 통일한다.

---

## 2. 현재 상태와 갭 분석 (Gap Analysis)

### 2.1 이미 구축된 기반 자산
- **3D 머티리얼 프리뷰어 (`MaterialPreviewRenderer`):** `PreviewViewportWidget` 기반의 독립 씬, 카메라 조작(우클릭 회전/휠 줌), PBR 조명, Sphere/Cube/Plane 메쉬 전환, 자동 회전 기능을 완비함 (`MaterialEditor` 좌측에 탑재).
- **노드 그래프 저작 인프라 (`GraphPanel`):** `ax::NodeEditor` 프레임워크 기반 캔버스, 노드 팔레트, 줌/팬, 실행/정렬/주석 기능 완비. `EGraphDomain::Shader` 모드 지원.
- **PBR 머티리얼 코드 생성기 (`ShaderGraphCompiler`):** `GenerateGBufferMaterialHlsl()`을 통해 `Shader.MaterialOutput` 노드의 BaseColor, Metallic, Roughness, Normal, Emissive, AO 핀을 G-Buffer PBR 픽셀 셰이더 HLSL로 컴파일하는 파이프라인 완비.
- **머티리얼 리소스 구조 (`MaterialInterface`):** Reflection 및 아카이브 직렬화 지원, 파이프라인 상태, 텍스처 바인딩, 파라미터 컨스턴트 버퍼 관리 체계 완비.

### 2.2 남은 핵심 과제
1. **머티리얼-그래프 에셋 연결 부재:** 머티리얼 에셋에 소스 셰이더 그래프 경로 필드가 없으며, 머티리얼 에디터에 그래프 진입 액션/버튼이 없음.
2. **그래프 패널의 3D 프리뷰 부재:** `GraphPanel`의 셰이더 모드는 2D 텍스처 쿼드(`GraphShaderPreview`)만 표시하여 입체적인 PBR 특성을 확인하기 어려움.
3. **실시간 핫스왑 파이프라인 부재:** 노드 수정 시 자동으로 셰이더를 재컴파일하여 프리뷰 머티리얼에 즉각 주입하는 디바운스 메커니즘이 없음.
4. **노출 파라미터 연동 부재:** 그래프 내 `ConstantFloat`, `Color`, `Texture2D` 노드를 "Parameter"로 지정했을 때 머티리얼 프로퍼티 창에 슬라이더로 자동 노출되는 시스템이 연결되지 않음.

### 2.3 G-Buffer 그래프 재질의 표현 한계 (2026-12-06 코드 확인)

맵을 따로 받는 실사 재질(Quixel/Megascans)을 그래프로 구성하면서 확인한 한계다. 채널 분리·재조합(`Math.BreakFloat4`/`MakeFloat4`), UV 타일링, 출력 핀(baseColor·normal·roughness·metallic·cavity·ao·emissive·opacityMask)은 갖춰져 있어, 텍스처 4장 안에 들어오는 재질은 표준 재질과 같은 G-Buffer 값을 낼 수 있다.

| 한계 | 근거 | 영향 |
|---|---|---|
| 텍스처 슬롯 4개 (2026-12-06 8개로 확장, 아래 상태 참고) | `ShaderGraphCompiler.cpp` `GraphTextureSlotCount = 4`. 표준 재질의 t0~t3(Albedo·Normal·PBR 묶음·Emissive)에 맞춘 값이며, 바인딩 자체는 `t0-t15, space1`까지 가능 | 분리 맵(Albedo·Normal·Roughness·AO·Metalness·Cavity·Displacement)을 모두 연결할 수 없음. 금속 재질은 AO 대신 Metalness를 쓴다 |
| POM 없음 | 표준 `gbufferPS.hlsl`은 `heightMap`(t4)과 `FLAG_HAS_PARALLAX_HEIGHT`로 POM을 수행하지만, 그래프 PS 템플릿에는 해당 경로와 Height 출력 핀이 없음 | 그래프 재질의 깊이감은 노멀맵으로만 표현. POM 평가는 표준 재질로 한다 |
| 데이터 맵의 sRGB 기본값 | `TextureImporter::GetDefaultImportDesc`는 노멀 접미사가 없는 텍스처를 모두 `BC7 + SRGB`로 임포트 | Roughness·AO·Metalness·Displacement를 그대로 쓰면 값이 감마 디코딩되어 틀어진다(0.5 → 약 0.21). Texture 인스펙터에서 sRGB를 끄고 재임포트해야 한다 |
| 노멀 접미사 판정 | 같은 함수가 `stem.find("_N")`로 판정 | `_Nature`처럼 `_N`으로 시작하는 이름도 노멀맵(BC5)으로 임포트될 수 있음 |

슬롯 확장은 상수 변경만으로 끝나지 않는다. `shading_flags.hlsli`에서 슬롯별 유효 플래그는 비트 0~3이고, `IsBC5MaterialTexture`의 BC5 비트는 `8 + slot`이라 슬롯 4가 `FLAG_HAS_PARALLAX_HEIGHT`(비트 12)와 충돌한다. 확장하려면 `materialFlags` 비트 배치와 C++ 재질 쪽 텍스처 수집(`CollectTextureParameters` 등, 미확인)을 함께 재설계해야 한다.

권장(미확정): 렌더링 품질 R0 기준선은 현재 4슬롯으로 진행하고, 이 한계가 평가 점수를 실제로 깎는 것이 확인되면 슬롯 확장 또는 그래프 POM을 별도 작업으로 계획한다. 관련 평가 기준은 `Docs/RenderingQualityScorecard.md`.

> 2026-12-06 갱신: 분리 맵은 그래프 슬롯이 아니라 **표준 Lit 재질의 슬롯 확장**으로 받기로 결정했다(2.4절). 그래프 4슬롯 한계는 이 절의 내용대로 별개 과제로 남는다.

### 2.4 표준 재질의 분리 맵 슬롯 확장 계획 (2026-12-06 결정·코드 조사)

- 상태: 계획 확정, 구현 전. 아래 코드 근거는 2026-12-06 작업 트리 기준 정적 확인이며 빌드·실행 검증은 하지 않았다.
- 목적: Quixel 등에서 받은 분리 맵(BaseColor·Normal·Roughness·Metalness·AO·Cavity·Displacement)을 **패킹 없이** 표준 Lit 재질에 연결한다. 개발 계획 단계라 원본 맵이 자주 바뀌므로 재패킹 단계를 두지 않는다.
- 결정 사항
  - 채널 패킹이 아니라 슬롯 확장으로 간다. 기존 t2 PBR 묶음 경로(glTF 임포트 등)는 유지한다.
  - POM은 기본 재질의 상수 버퍼를 늘리지 않고 **POM 전용 변형 셰이더·재질**로 제공한다(선택지 A).
  - 레이트레이싱 히트 표면(반사·GI)도 이번 범위에 포함한다.
  - 머티리얼 인스턴스 자동 생성은 Quixel 폴더 전용이 아니라 **접미사 규칙**으로 일반화한다.
  - 텍스처 임포트도 모델처럼 읽기 전용 위치일 때 프로젝트 애셋 폴더로 출력 경로를 돌린다.
- 사용하지 않는 맵: Gloss(= 1 − Roughness, Roughness가 없을 때만 반전 대체 후보), Specular(스펙큘러·글로스 워크플로용, 메탈릭·러프니스에서는 비금속 F0 0.04 고정), Bump(Normal과 중복).

#### 2.4.1 현재 코드 상태

| 항목 | 현재 상태 | 근거 |
|---|---|---|
| 재질 텍스처 자리 | `t0-t15, space1` 중 `gbufferPS`는 t0~t6만 선언. t7~t15 비어 있음 | `gbufferPS.hlsl:57-67`, `BINDING_LAYOUT.md` |
| 샘플러 | `s0-s7, space1`. t0~t3은 공용 `s0`, t4~t6은 전용 `s4~s6` | `gbufferPS.hlsl:63-72` |
| `materialFlags` 빈 비트 | 비트 4~7, 20~23. 0~3 텍스처, 8~15 BC5·Height·모래, 16~19 셰이딩 모델, 24~31 알파 기준값. `FLAG_RECEIVE_SHADOWS` 등 같은 파일의 비트 4~7 상수는 G-Buffer `packedData`용으로 `materialFlags`와 다른 변수 | `shading_flags.hlsli`, `MaterialInterface.h` `EMaterialFeatureFlags` |
| 슬롯별 플래그 | `TextureFeatureFlags`는 슬롯 4~6만 처리하고 7 이상은 0 반환. 인스턴스는 `TextureFeatureFlags(slot, nullptr)`로 기본 재질 플래그를 지우므로 nullptr 입력에도 같은 플래그를 돌려줘야 함 | `MaterialInterface.cpp:803-825`, `MaterialInstance.cpp:76-85` |
| BC5 판정 | `IsBC5MaterialTexture`가 슬롯 2 이상에 `8 + slot` 비트를 써서 슬롯 4 이상과 충돌 | `shading_flags.hlsli` |
| 빈 슬롯 해제 | `slotBound`가 5칸이라 슬롯 0~4만 nullptr로 해제. 재질·인스턴스 두 곳 | `MaterialInterface.cpp` `Bind`, `MaterialInstance.cpp` `Bind` |
| 슬롯 저장 | `MaterialTextureBinding.slot`은 `uint32`로 직렬화되어 7 이상도 저장 가능. 머티리얼 에디터는 번호·이름으로 임의 슬롯 추가 가능 | `MaterialInterface.h:23-40`, `MaterialEditor.cpp:1224-1236` |
| POM | `ParallaxDepth`는 `BAM_GBUFFER_PARALLAX` 변형에서만 상수 버퍼(64바이트)에 존재. 엔진 기본 재질에는 없음. 프로젝트 샘플 `coastalDioramaPomPS`가 유일한 사용처 | `gbufferPS.hlsl:44-46`, `Assets/Samples/EnvironmentLab/CoastalRelief/` |
| 레이트레이싱 | 인스턴스 표 96바이트 중 `PbrTexture` 하나만 PBR 값을 공급. 끝의 `Padding[3]`(오프셋 84~95)이 비어 있음. 히트 표면은 Roughness·Metallic·AO만 쓰고 Cavity는 쓰지 않음 | `RaytracingInstanceData.h`, `raytracing.hlsli:14-71`, `raytracingSurface.hlsli:109-117`, `RaytracingSceneManager.cpp:285-320` |
| 데이터 맵 임포트 | 노멀 접미사가 아니면 모두 `BC7 + SRGB`. `_N` 부분 일치 오판정 | `TextureImporter.cpp:12-29` |
| 텍스처 출력 위치 | 원본 옆(`sourcePath.parent_path()`)에 그대로 출력. 읽기 전용 위치 재지정 없음 | `TextureImporter::ResolveOutputPath`, `AssetManager::ImportAsync` 텍스처 분기, 호출부 `TextureInspector.cpp:177`, `TextureEditor.cpp:483`, `ContentBrowserPanel.cpp:3443-3493` |
| 재지정 선례 | 모델: `ModelImporter::ResolveWritableDestinationDirectory`(Engine·Editor URI의 하위 경로를 프로젝트에 재현, 그 외 `Model`). 범용: `AssetFactory::ResolveWritableDirectory`(고정 하위 폴더) | `ModelImporter.cpp:2069-2098`, `EditorAssetFactory.cpp:131-148` |
| 인스턴스 생성 선례 | `AssetFactory::CreateMaterialInstanceFile`, `MaterialInterface::SetTextureBinding` | `EditorAssetFactory.cpp:361-400`, `ModelImporter.cpp:1300-1330` |

#### 2.4.2 슬롯과 플래그 배치

| 슬롯 | 맵 | 기본 임포트 포맷 | `materialFlags` | 샘플러 |
|---|---|---|---|---|
| t0~t3 | BaseColor·Normal·PBR 묶음·Emissive (변경 없음) | 기존 | 기존 비트 0~3 | `s0` |
| t4 | Displacement / Height | BC4 선형 | 기존 비트 12 `HasParallaxHeight` | `s4` |
| t5·t6 | 모래 색·노멀 (변경 없음) | 기존 | 기존 비트 13~15 | `s5`·`s6` |
| **t7** | Roughness | BC4 선형 | **비트 4** `HasRoughnessMap` | `s0` |
| **t8** | Metalness | BC4 선형 | **비트 5** `HasMetallicMap` | `s0` |
| **t9** | AO | BC4 선형 | **비트 6** `HasAOMap` | `s0` |
| **t10** | Cavity | BC4 선형 | **비트 7** `HasCavityMap` | `s0` |

채널 결정 순서는 **분리 맵 → t2 PBR 묶음 → 재질 상수**다. 분리 맵 플래그가 켜진 채널은 t2 값보다 우선한다. 새 슬롯은 `IsBC5MaterialTexture`를 호출하지 않는다. 비트 20~23은 이후 확장용으로 남긴다.

#### 2.4.3 단계별 계획

**0단계. 텍스처 임포트의 읽기 전용 출력 재지정**
- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. 공용 함수 `Editor::ResolveReadOnlyOutputDirectory`(`AssetOutputRedirect.h/.cpp`), 검사 `AssetOutputRedirectCheck`. 툴바 가져오기(`ToolBar::ImportAsset`)의 모델·텍스처 재지정과 텍스처 편집기의 읽기 전용 안내 문구(`TextureEditor.ReadOnlySourceRedirect`)까지 반영. 기록은 `ImplementationLog.md` 같은 날짜 항목.
- 작업: 원본이 `PlatformPath::IsReadOnlyTarget`이면 프로젝트 애셋 루트 아래로 출력 폴더를 돌리는 함수를 하나 두고 텍스처 임포트 호출부가 모두 쓰게 한다.
  - 모델 함수(`ResolveWritableDestinationDirectory`)처럼 **원본의 상대 경로를 재현**한다. 분리 맵은 `..._Albedo.png`처럼 이름이 겹치기 쉬워, 고정 폴더 하나(`AssetFactory::ResolveWritableDirectory` 방식)에 모으면 충돌한다.
  - 현재 모델 함수는 `Engine://`·`Editor://`만 하위 경로를 재현하고 읽기 전용 `Mount://`는 `Model`로 떨어진다. 공용화하면서 Mount 이름과 하위 경로를 재현하도록 넓히고, 모델·텍스처가 같은 함수를 쓴다.
  - 호출부(`TextureInspector`, `TextureEditor`, 콘텐츠 브라우저 드롭 임포트)는 임포트 뒤 `.bamtex` 경로를 직접 계산해 후처리(스프라이트 생성, 캐시 무효화)에 쓰므로, `AssetManager::ImportAsync` 내부에서만 바꾸지 않고 **호출부가 재지정된 경로를 받아 같은 경로로 후처리**하게 한다.
- 완료 기준: 읽기 전용 위치의 PNG를 임포트하면 `.bamtex`·`.dds`가 프로젝트 애셋 아래 재현 경로에 생기고 원본 폴더에는 아무 파일도 생기지 않는다. 쓰기 가능 위치는 지금처럼 원본 옆에 생긴다. 재지정 사실을 알림으로 표시한다(로캘 CSV).

**1단계. 데이터 맵 선형 임포트와 접미사 규칙**
- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. 접미사 표 `Editor::ClassifyTextureMapRole`(`Importer/Public|Private/TextureMapRole.*`), 검사 `TextureMapRoleCheck`. 선형 대상은 PNG의 sRGB 표시를 무시하고 읽도록 `DirectXTexCompressor`를 고쳤다(아래 "추가 발견").
- 추가 발견: `LoadFromWICFile(WIC_FLAGS_NONE)`은 sRGB 표시가 있는 PNG를 `_SRGB` 형식으로 읽고, 선형 대상(BC4·BC5)으로 압축하면 감마 디코딩된다. 임포트 설정의 sRGB만 끄는 것으로는 데이터 맵이 바로잡히지 않으므로, SRGB 플래그가 없을 때 `WIC_FLAGS_IGNORE_SRGB`로 읽고 DDC 키를 분리했다.
- 작업: `TextureImporter::GetDefaultImportDesc`를 접미사 표 기반으로 바꾼다. 같은 표를 5단계 자동 생성이 재사용한다.
  - 표의 항목: 역할(BaseColor·Normal·Roughness·Metalness·AO·Cavity·Height·ORM 묶음·무시), 대소문자 무시 접미사 목록, 기본 포맷·sRGB 여부.
  - 접미사는 파일 이름 끝의 토큰 단위(`_`·`-`·공백 구분)로 비교해 `_N`이 `_Nature`에 걸리지 않게 한다.
  - 데이터 맵은 BC4 선형, Normal은 BC5, BaseColor·Emissive는 BC7 sRGB.
- 완료 기준: 각 접미사 예시 파일의 `.bamtex` 포맷·sRGB 여부가 표와 같다. `_Nature.png`는 BC7 sRGB로 임포트된다. 순수 함수 검사(접미사 → 역할)를 예제 또는 테스트로 남긴다.
- 확인 필요: BC4 경로가 워커·DDS·RHI까지 끝까지 동작하는지(`main.cpp` 허용 목록에는 `BC4_R_UNORM`이 있다).

**2단계. 플래그·바인딩 (C++과 HLSL 상수 동기화)**
- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. 비트 4~7(`HasRoughnessMap`·`HasMetallicMap`·`HasAOMap`·`HasCavityMap`), `slotBound` 11칸. 정적 검사는 `static_assert` 대신 HLSL 파일을 읽어 비교하는 `MaterialFeatureFlagsCheck`(Engine 예제)로 남겼다.
- 작업: `EMaterialFeatureFlags`와 `shading_flags.hlsli`에 비트 4~7을 추가한다. `TextureFeatureFlags`의 `switch`에 슬롯 7~10을 추가한다(nullptr 입력에도 같은 플래그). `MaterialInterface`·`MaterialInstance`의 `slotBound`를 11칸으로 늘린다.
- 완료 기준: 슬롯 7~10에 텍스처를 묶은 재질·인스턴스의 `materialFlags`에 해당 비트가 켜지고, 인스턴스가 기본 재질의 같은 슬롯을 덮을 때 기본 재질 비트가 지워진다. 정적 검사(`static_assert` 또는 예제)로 C++·HLSL 비트 값 일치를 확인한다.

**3단계. `gbufferPS.hlsl` 샘플링**
- 상태(2026-12-06): 코드 작성 완료, 빌드·화면 미검증. t7~t10은 공용 샘플러 `s0`을 쓴다(재질 샘플러 표는 마지막 샘플러만 믿을 수 있음, `BINDING_LAYOUT.md`). 셰이더 그래프로 만든 재질은 분리 맵을 읽지 않는다.
- 작업: t7~t10을 선언하고 2.4.2의 우선순위로 Roughness·Metallic·AO·Cavity를 정한다. 기존 `pbrSample.b/a > 0.01` 규칙은 t2 묶음에만 적용한다.
- 완료 기준: 같은 값을 t2 묶음으로 준 재질과 분리 맵으로 준 재질의 G-Buffer PBR 출력이 같다. 분리 맵이 없는 재질은 셰이더 변경 전과 출력이 같다.
- 비용: 분리 맵을 모두 쓰면 픽셀당 최대 4번 샘플이 늘어난다. 플래그 분기는 드로우 단위로 균일하다. 실제 GPU 비용은 측정한다(추정만 있음).

**4단계. POM 전용 변형 재질 (선택지 A)**
- 상태(2026-12-06): 파일 작성 완료, 빌드·화면 미검증. 셰이더 `gbufferParallaxPS.hlsl`(키 `Resources/Shader/GBufferParallaxPS`, `02_Shaders.json` 등록), 재질 `Engine://Material/ParallaxMaterial.bammat.json`(`DefaultMaterial` 복사본 + `ParallaxDepth` 기본 0.02, 범위 0~0.1). `04_Materials.json` 사전 로드 목록에는 넣지 않았다(`GlassMaterial` 등과 같이 필요 시 로드). 샘플 `coastalDioramaPomPS`는 그대로 둔다.
- 작업: `Engine/Resources/Shader/hlsl/`에 `BAM_GBUFFER_PARALLAX`를 정의하고 `gbufferPS.hlsl`을 포함하는 엔진 변형 셰이더를 추가하고, `Config/Startup/02_Shaders.json`에 등록한다. 이 셰이더를 쓰고 `ParallaxDepth` 버퍼 레이아웃(64바이트)을 가진 엔진 기본 재질(`.bammat.json`)을 추가한다. 프로젝트 샘플 `coastalDioramaPomPS`·`CoastRelief`의 구성을 따른다.
- 완료 기준: Height가 없으면 일반 Lit과 같은 출력, 있으면 `ParallaxDepth` 0·0.02·0.045에서 깊이 차이가 보인다. 기본 Lit 재질의 상수 버퍼 크기(48바이트)는 변하지 않는다.
- 확인 필요: 스키닝 재질에는 POM 변형을 두지 않는다(정적 메시 전용).

**5단계. 접미사 기반 머티리얼 인스턴스 자동 생성**
- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. 묶기 `Editor::GroupTextureMaps`(`TextureMapRole.*`, 검사 `TextureMapRoleCheck`), 모달 `ContentBrowserTextureMaterial.cpp`, 머티리얼 에디터 슬롯 프리셋. 인스턴스는 원본 PNG가 아니라 임포트된 `.bamtex`를 연결한다(PNG 직접 로드는 압축·sRGB 설정 없이 RGBA8로 읽힘). 노멀 Y 방향은 미결(아래 2.4.5).
- 상태(2026-12-06 추가): 입력으로 `.bamtex`도 받는다(`Editor::IsTextureMapFile`). 이미 임포트된 텍스처는 그 자리의 `.bamtex`를 그대로 연결하고, 같은 폴더에 같은 이름의 원본 이미지가 있으면 원본 쪽을 남긴다(`GroupTextureMaps`). `.dds`는 받지 않는다. 역할별 기본 포맷(1단계) 이전에 임포트한 `.bamtex`는 그때 포맷(예: 노멀이 BC7 sRGB)이 그대로 쓰이므로 다시 임포트해야 한다. 빌드·실행 미검증.
- 셰이더 그래프 텍스처 슬롯 4 → 8(2026-12-06): `GraphTextureSlotCount = 8`(재질 샘플러 표 `s0-s7` 크기가 상한). 생성 코드의 존재 비트를 `MaterialTextureFlag(slot)` 표로 바꿨다(슬롯 4~7 → 비트 12·13·14·4). 슬롯 4·5·7의 BC5 비트 20~22를 추가했다. 머티리얼 에디터 슬롯 입력 상한 7, 오류 문구(`GRAPH_ERROR_SHADER_TEXTURE_SLOT_RANGE`) 0~7. 레이트레이싱 인스턴스 표는 셰이더 그래프 재질이면 슬롯 7~9를 분리 맵으로 읽지 않는다. 빌드·실행 미검증.
- 작업: 콘텐츠 브라우저에서 텍스처 여러 장 또는 폴더를 선택해 "텍스처로 머티리얼 만들기"를 실행한다.
  - 1단계 접미사 표로 역할을 판정하고, 같은 접두어(파일 이름에서 역할 접미사를 뗀 부분)끼리 한 재질로 묶는다.
  - 확인 모달에서 슬롯 배정·무시된 맵(Gloss·Specular·Bump)·충돌(같은 역할 2장)을 보여 주고, Height가 있으면 기본 재질을 4단계 POM 재질로 제안한다.
  - 확인 시 아직 임포트되지 않은 맵은 1·0단계 규칙으로 임포트하고, `CreateMaterialInstanceFile`과 `SetTextureBinding`으로 인스턴스를 만든다. 출력 폴더는 0단계 재지정을 따른다.
  - 머티리얼 에디터의 슬롯 추가에 역할 프리셋(Roughness=7 등)을 넣는다.
  - UI는 지침 19절(모달 `[취소]` `[확인]` 우측 정렬, 빈 상태 안내)과 로캘 CSV를 따른다.
- 완료 기준: Quixel 폴더와 다른 명명 규칙(예: `_Color`·`_Rough`·`_Disp`) 폴더 모두에서 접미사대로 슬롯이 배정된 인스턴스가 생기고, 원본 맵을 교체해 재임포트하면 인스턴스 수정 없이 반영된다.
- 확인 필요: 노멀맵 Y 방향(OpenGL·DirectX). 엔진의 기대 방향을 확인하고, 접미사(`_nor_gl` 등)나 모달 옵션으로 뒤집기를 지원할지 정한다.

**6단계. 레이트레이싱 히트 표면 반영**
- 상태(2026-12-06): 코드 작성 완료, 빌드·화면 미검증. `Padding[3]`을 `RoughnessTexture`·`MetallicTexture`·`AOTexture`(기본값 무효 번호)로 바꾸고 오프셋 84 `static_assert`를 더했다. 무효 번호 기본값은 `RaytracingSkinnedPolicyCheck`가 확인한다.
- 작업: `RaytracingInstanceData`의 `Padding[3]`을 `RoughnessTexture`·`MetallicTexture`·`AOTexture` 번호로 바꾼다(크기 96바이트 유지). `RaytracingSceneManager`가 슬롯 7~9를 채우고, `raytracing.hlsli` 로드와 `raytracingSurface.hlsli`가 G-Buffer와 같은 우선순위로 읽는다. Cavity는 히트 표면에서 쓰지 않으므로 넣지 않는다.
- 완료 기준: `static_assert`(크기 96, 기존 오프셋)와 `RaytracingSkinnedPolicyCheck`가 그대로 통과하고, 분리 맵 재질의 RT 반사에서 Roughness 차이가 보인다.

#### 2.4.4 순서와 범위 밖

- 순서: 0 → 1 → 2 → 3 → 6 → 4 → 5. 0·1은 독립적으로 가치가 있어 먼저 한다. 5는 1의 접미사 표와 4의 POM 재질에 의존한다.
- 범위 밖: Shader Graph 재질의 4슬롯 한계와 그래프 POM(2.3절), 스펙큘러·글로스 워크플로 지원, 오프라인 채널 패킹 도구.
- 각 단계가 끝나면 `ImplementationLog.md`에 변경·검증 결과·미검증 항목을 기록한다(AGENTS.md 13절).

#### 2.4.5 실행 확인 목록 (2026-12-06, 0~6단계 공통)

빌드·CTest는 통과했다(사용자 보고). 아래는 에디터를 실행해서만 확인할 수 있는 항목이다.

1. 0단계 재지정: 읽기 전용 Mount(또는 `Engine://`)의 PNG를 텍스처 인스펙터·텍스처 에디터·콘텐츠 브라우저 드롭·툴바 가져오기로 각각 임포트 → `.bamtex`·`.dds`가 `<Assets>/<Mount 이름>/<하위 경로>`에 생기고 원본 폴더에 새 파일이 없으며 재지정 알림이 뜬다. 쓰기 가능 폴더는 원본 옆에 생긴다.
2. 1단계 포맷: Quixel `_Roughness`·`_AO`·`_Cavity`·`_Displacement`는 BC4(sRGB 아님), `_Normal`은 BC5, `_Albedo`는 BC7 sRGB(텍스처 에디터 표시). `Rock_Nature.png`는 BC7 sRGB.
3. 1단계 값: BC4 Roughness를 텍스처 에디터에서 보면 원본 PNG와 밝기가 같다(감마로 어두워지지 않음). 이전에 임포트한 노멀맵을 재임포트해 경사가 달라지는지 본다.
4. 2·3단계: 머티리얼 에디터 슬롯 프리셋으로 7 Roughness·9 AO에 BC4 맵을 연결 → 뷰포트 거칠기·차폐가 맵대로 바뀌고, 연결을 빼면 상수 값으로 돌아간다. 분리 맵 없는 기존 씬은 이전과 같다.
5. 2단계 인스턴스 덮기: 기본 재질 t2 묶음 + 인스턴스 슬롯 7 → 인스턴스 값이 우선한다. 인스턴스에서 슬롯 7을 지우면 기본 재질 값으로 돌아간다.
6. 6단계 RT: 레이트레이싱 반사·프로브 GI를 켜고 분리 맵 재질을 비춘다 → 반사 속 거칠기 패턴이 G-Buffer와 같다. 스키닝 메시도 확인.
7. 4단계 POM: `ParallaxMaterial`에 Height 없음 → 일반 Lit과 같음. 슬롯 4 BC4 Displacement + `ParallaxDepth` 0·0.02·0.045 → 깊이 차이. 분리 맵(7~10)도 같은 UV로 따라 움직인다. 머티리얼 선택 목록에 보이는지.
8. 5단계 자동 생성: Quixel 폴더 우클릭 → "텍스처로 머티리얼 만들기" → 모달에 슬롯 배정, Gloss·Specular·Bump 제외, (POM) 표시 → 만들기 → 미임포트 맵이 임포트된 뒤 인스턴스가 생기고 알림이 뜬다. 인스턴스를 열어 슬롯 0·1·4·7·9가 `.bamtex`로 연결됐는지 본다.
9. 5단계 다른 명명: `_diff`·`_nor_gl`·`_rough`·`_disp` 폴더, 파일 여러 장 선택(폴더가 아닌 다중 선택), 접두어가 둘인 폴더(인스턴스 2개), 같은 역할 2장(충돌 표시), 접미사 없는 파일(인식 못 함 목록).
10. 5단계 읽기 전용: 읽기 전용 Mount 폴더에서 실행 → 텍스처와 인스턴스가 모두 재지정 폴더에 생긴다.
11. 5단계 재임포트 반영: 원본 Roughness PNG를 바꾸고 재임포트 → 인스턴스 수정 없이 화면에 반영된다.
12. 노멀 Y 방향(미결): 같은 표면을 Quixel 노멀과 Poly Haven `_nor_gl`·`_nor_dx`로 각각 만들어 빛 방향에 대해 요철이 뒤집히는지 본다. 결과에 따라 Y 뒤집기 옵션(접미사 `gl` 자동 또는 모달 체크)을 결정한다.

---

## 3. 아키텍처 및 워크플로우

```mermaid
flowchart TD
    subgraph MaterialEditor ["Material Editor"]
        ME_Preview["3D Preview Renderer\n(Sphere/Cube/Plane)"]
        ME_Props["Properties Panel\n(Pipeline / Parameters)"]
        ME_Btn["[Open / Create Graph] Button"]
    end

    subgraph GraphPanel ["Graph Panel (Shader Domain)"]
        GP_Canvas["Node Canvas (ax::NodeEditor)\nShader.MaterialOutput"]
        GP_3DPreview["Integrated 3D Material Preview\n(MaterialPreviewRenderer)"]
        GP_Compiler["ShaderGraphCompiler\n(GenerateGBufferMaterialHlsl)"]
    end

    subgraph RHI ["RHI & Resource Pipeline"]
        DXIL["DXIL Compiler (ShaderCompiler)"]
        MatRes["Material Resource\n(m_PixelShaderHandle Hot-Swap)"]
    end

    ME_Btn -->|"1. Open/Focus Graph"| GraphPanel
    GP_Canvas -->|"2. Node Edited (Debounce 0.25s)"| GP_Compiler
    GP_Compiler -->|"3. HLSL Generated"| DXIL
    DXIL -->|"4. Bytecode Update"| MatRes
    MatRes -->|"5. Hot-Reload"| GP_3DPreview
    MatRes -->|"6. Shared Sync"| ME_Preview
```

---

## 4. 단계별 상세 개발 로드맵

### Phase 1. 머티리얼-그래프 에셋 바인딩 및 원클릭 진입 (Entry Point) [구현 완료: 2026-11-19]
- **목적:** 머티리얼이 자신의 원본 소스 그래프 에셋을 참조하도록 하고, 머티리얼 에디터에서 원클릭으로 셰이더 그래프를 열거나 신규 생성하도록 연결한다.
- **세부 내용:**
  - `MaterialInterface.h`:
    - `PROPERTY(EDITABLE, CATEGORY("CATEGORY_SHADER"), DISPLAY_NAME("PROP_SHADER_GRAPH_PATH"))`
      `string m_ShaderGraphPath = "";` 필드 및 접근자(`GetShaderGraphPath`, `SetShaderGraphPath`) 추가.
    - JsonArchive / BinaryArchive 직렬화 자동 지원 확인.
  - `MaterialEditor.cpp`:
    - `DrawCustomQuickAccess()`: 상단 툴바에 `ICON_FA_DIAGRAM_PROJECT` 아이콘의 [Open Shader Graph] 버튼 추가.
    - `DrawShaderSettings()`: 셰이더 헤더 영역에 그래프 바인딩 슬롯 및 상태별 버튼(`[Create New Graph]`, `[Open Graph]`) 배치.
    - 미생성 시 `Assets/Shaders/Graphs/<MaterialName>.bamgraph.json` 템플릿(기본 `Shader.MaterialOutput` 노드 포함) 자동 생성 팝업 지원.
    - `ImGuiManager::Get().OpenResourceEditor(path)`를 호출하여 해당 그래프를 로드하고 타겟 머티리얼 컨텍스트 바인딩.
- **완료 기준:** 머티리얼 에디터에서 버튼 클릭 시 연결된 `.bamgraph.json`이 `GraphPanel`에 열리고, 저장 후 재시작해도 바인딩 경로가 유지된다.

---

### Phase 2. `GraphPanel` 내 3D 머티리얼 프리뷰 위젯 통합 (3D Preview Dock) [구현 완료: 2026-11-19]
- **목적:** 그래프 패널 단독으로도 2D 쿼드 대신 3D 구체/큐브 실시간 뷰포트를 확인하며 노드를 저작할 수 있게 한다.
- **세부 내용:**
  - `GraphPanel.h` / `GraphPanelShader.cpp`:
    - `ShaderBuildState` 구조체에 `MaterialPreviewRenderer Preview3D` 인스턴스 및 `ResourceHandle<Material> PreviewMaterial` 추가.
    - `OnResourceWindowVisibility()` 및 `Update()` 라이프사이클에 3D 프리뷰 제출(`Submit`) 연동.
  - 프리뷰 뷰포트 UI 배치:
    - `DrawShaderBuildDetails()` 또는 우측 스플릿 창에 `Preview3D.DrawUI()` 배치.
    - 3D 뷰포트 상단/컨텍스트 메뉴에 메쉬 전환(Sphere / Cube / Plane), 마우스 우클릭 카메라 궤도 회전, 마우스 휠 줌, 조명 자동 회전 토글 컨트롤 제공.
- **완료 기준:** `GraphPanel`에서 `EGraphDomain::Shader` 모드일 때 우측 창에 실시간 3D 구체 프리뷰가 렌더링되고 마우스로 자유롭게 회전할 수 있다.

---

### Phase 3. 노드 편집 실시간 핫 컴파일 & 머티리얼 핫스왑 (Live Hot-Reload) [구현 완료: 2026-11-19]
- **목적:** 노드를 연결하거나 파라미터를 바꿀 때마다 버튼을 누르지 않아도 자동으로 컴파일되어 3D 프리뷰에 즉각 반영되는 실시간 피드백 루프를 구축한다.
- **세부 내용:**
  - 디바운스(Debounce) 자동 컴파일:
    - 캔버스 수정 카운터(Revision) 변경 감지 시 `m_CompileCooldown = 0.25f` 설정.
    - 입력이 멈춘 후 0.25초 경과 시 백그라운드 컴파일 트리거.
  - 핫스왑 파이프라인:
    - `ShaderGraphCompiler::GenerateGBufferMaterialHlsl`로 HLSL 생성.
    - `ShaderCompiler::Compile`로 메모리 상에서 DXIL 바이트코드 컴파일.
    - 컴파일 성공 시 `PreviewMaterial`의 픽셀 셰이더를 즉시 교체하고 렌더 파이프라인 캐시 무효화.
    - 바인딩된 원본 `Material` 에셋도 동시에 갱신되어, 도킹된 `MaterialEditor`의 3D 프리뷰도 함께 실시간 반응.
  - 안전성 방어:
    - 컴파일 실패 시 크래시를 방지하고 `LastGood` 바이트코드 유지.
    - 상태 텍스트에 빨간색 에러 배지 표시 및 하단 로그 창에 셰이더 컴파일 에러 라인 출력.
- **완료 기준:** `Shader.Color` 노드의 RGB 값을 바꾸거나 `Roughness` 핀에 노드를 연결할 때, 약 0.3초 내에 우측 3D 구체의 색상과 반사광이 실시간으로 갱신된다.

---

### Phase 4. 노출 파라미터 ↔ 머티리얼 프로퍼티 양방향 연동 & VS/PS 통합 [설계 완료 / 부분 구현]
- **목적:** 셰이더 노드 중 외부에 노출할 파라미터를 지정하고, 머티리얼 인스펙터 슬라이더와 양방향 동기화하며, 단일 머티리얼 그래프에서 정점(VS, WPO 등) 및 픽셀(PS, PBR) 셰이더를 통합 제어한다.
- **세부 설계 사양 문서:** [MaterialGraphSynchronizationAndStageDesign.md](../../Technical/Render/MaterialGraphSynchronizationAndStageDesign.md)
- **주요 내용:**
  - **양방향 동기화 모델:** 셰이더 그래프를 인터페이스(Layout/SSOT)로 두고, 머티리얼은 런타임 값 오버라이드로 분리. 머티리얼 인스펙터의 파라미터 값 변경 시 셰이더 재컴파일 없이 GPU 상수 버퍼(`MaterialConstants`)만 즉시 갱신하는 Fast-Path 구현.
  - **다중 그래프 패널 공통화:** `GraphPanel`, `MaterialEditorCanvas`, `AnimatorGraphPanel`의 툴바, 줌/팬 네비게이션, 노드 정렬, 단축키 공통 레이어(`Editor::GraphCommon`) 도입. 미구현이며 [GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md) G1·G2로 이관(2026-12-05).
  - **VS/PS 통합 컴파일:** 단일 마스터 노드에 버텍스 입력 핀(World Position Offset, Custom UV)과 픽셀 입력 핀(PBR)을 함께 배치하고, `ShaderGraphCompiler`에서 `GenerateGBufferVS`와 `GenerateGBufferPS`로 분할 생성하여 한 번에 빌드/바인딩.
  - **2026-11-21 Custom UV0/1 반영:** 각각의 메시 UV와 Float2 연산을 `customUV0/1`에 연결해 VS에서 변환하고, 미연결 시 해당 메시 UV를 각각 `TEXCOORD0/1`로 전달한다. Assimp의 UV1을 임포트하며 채널이 없거나 과거 메시·v3 스냅샷인 경우 UV0으로 대체한다. 과거 에셋의 실제 UV1은 재임포트해야 한다. GBuffer·ForwardTransparent 그래프 PS의 diffuse 슬롯 0은 계속 UV0을 사용한다. `ShaderGraphCheck`에 두 좌표의 폴백·변환과 인터페이스 검사를 추가했다. 범용 Texture Sample 노드는 미구현이며, 변경 후 빌드·CTest·Editor 프리뷰는 사용자 확인이 필요하다.

---

### Phase 5. 머티리얼 기본 렌더 패스(Primary Pass Type) 도입 및 셰이더 정합성 [설계 완료]
- **목적:** 머티리얼의 기본 셰이더가 디퍼드 `Geometry` 패스를 암묵적으로 전제하는 구조를 해소하고, `ForwardTransparent`(반투명), `UI`, `PostProcess` 등 주 렌더 패스를 머티리얼이 직접 결정할 수 있도록 확장한다.
- **세부 설계 사양 문서:** [MaterialPrimaryPassTypeDesign.md](../../Technical/Render/MaterialPrimaryPassTypeDesign.md)
- **주요 내용:**
  - `MaterialInterface`에 `m_PrimaryPassType` 속성 추가 및 리플렉션 등록.
  - `GetVertexShader()` / `GetPixelShader()` Fallback 정합성 개선.
  - 에디터 파이프라인 설정 상단에 기본 패스 타입 선택 콤보 추가 및 `BlendMode` 권장 프리셋 연동.
  - 셰이더 그래프 컴파일러의 타깃 렌더 패스(GBuffer vs Forward단일 타깃) 코드 생성 연동.

---

## 5. 로캘 키 및 UI/UX 통일성 지침 (지침 14·19절 준수)

규칙에 따라 생성 파일인 JSON 번역본을 직접 수정하지 않고, 원본 CSV 파일에 행을 추가하여 관리한다.

### 5.1 `Editor/Resources/Data/Localization/Editor.MaterialEditor.csv`
```csv
Key,SourceString,Korean,Description
MaterialEditor.OpenShaderGraph,"Open Shader Graph","셰이더 그래프 열기","머티리얼과 연계된 셰이더 그래프를 엽니다."
MaterialEditor.CreateShaderGraph,"Create Shader Graph","새 셰이더 그래프 생성","머티리얼용 새 셰이더 그래프를 생성합니다."
MaterialEditor.ShaderGraphPath,"Shader Graph","셰이더 그래프","머티리얼에 연결된 셰이더 그래프 파일 경로"
MaterialEditor.CreateGraphPrompt,"A shader graph asset does not exist. Do you want to create a new one?","연결된 셰이더 그래프 에셋이 없습니다. 새로 생성하시겠습니까?","그래프 생성 안내 팝업"
```

### 5.2 `Editor/Resources/Data/Localization/Editor.GraphPanel.csv`
```csv
Key,SourceString,Korean,Description
GraphPanel.Preview3D,"3D Material Preview","3D 머티리얼 프리뷰","셰이더 그래프의 3D 머티리얼 실시간 프리뷰"
GraphPanel.LivePreview,"Live Preview","실시간 프리뷰","노드 수정 시 실시간 컴파일 및 프리뷰 갱신 토글"
GraphPanel.TargetMaterial,"Target Material","대상 머티리얼","현재 그래프와 동기화 중인 머티리얼 에셋"
```

---

### 5.3 그래프 노드 표시 정합

`MaterialEditorCanvas`는 `NodeEditorUI::CreateDefaultEditor`와 `BeginNodeHeader`를 사용하고, 입력·출력 핀은 공용 `DrawNodeBorderPins` 규격으로 노드 경계에 표시한다. 입력과 출력은 GraphPanel과 같은 좌·우 열 배치를 사용하며, 셰이더 데이터 노드는 같은 헤더 팔레트와 140px 최소 폭을 따른다. 노드·핀 표시 이름은 GraphPanel과 같은 로캘 조회 경로를 사용한다. 모든 그래프 에디터의 핀은 연결 여부와 무관하게 불투명한 타입 색으로 표시하고, 연결 상태는 와이어로 구분한다. 주석 박스와 리라우트도 GraphPanel의 그룹·투명 핀 스타일에 맞춘다. 주석 박스 크기는 그래프 입력값에 저장하고 문서 이력에 반영한다. Animator Graph는 시각 규격 정합을 위한 공용 헬퍼 호출만 조정하며, 노드 구조와 동작은 변경하지 않는다.

### 5.4 원본 머티리얼 탐색과 진단 표시

머티리얼 인스턴스의 좌측 설정 상단에는 원본 머티리얼 파일명과 열기 버튼을 표시한다. 버튼은 공통 리소스 열기 경로를 사용해 미저장 확인 후 원본 문서로 전환한다. 우측 셰이더 진단은 패널의 가용 폭에서 줄바꿈하고 복사 버튼은 원문을 복사한다.

### 5.5 노드 팔레트와 머티리얼 입력

- 그래프와 머티리얼 편집기는 같은 검색·분류 트리를 사용한다. 분류 ID는 번역 키를 기준으로 하고 기존 물리 키 두 종류는 하나로 합친다. 리라우트는 정리 아래에서 핀 타입별로 고른다.
- 빈 캔버스의 매개변수 노드 만들기는 이름과 Float 계열 타입을 받아 그래프 변수와 읽기 노드를 한 번에 만든다. 값은 머티리얼 매개변수에 표시되며 기존 동적 상수 버퍼를 사용한다.
- 텍스처 샘플은 좌측 텍스처 바인딩의 슬롯 0~7에 연결한다(2026-12-06 확장, 이전 0~3). UV 미연결 시 UV0을 쓰고 좌표 노드나 그래프 연산으로 UV를 바꿀 수 있다. 출력은 Float4이며 픽셀 경로에서 쓴다. 미할당 슬롯은 흰색을 반환한다. Base Color에서 슬롯 0을 명시적으로 샘플링하면 기존 자동 슬롯 0 곱셈을 생략한다.

## 6. 검증 및 테스트 계획

### 그래프 입력 편집과 기본 패스 적용

- 텍스처 샘플의 선택 창·오른쪽 노드 속성과 왼쪽 바인딩은 같은 슬롯을 사용한다. 노드의 슬롯 번호는 참조할 바인딩을 바꾸고, 텍스처 피커는 해당 슬롯의 리소스만 바꾼다. 인스턴스는 원본 슬롯을 볼 수 있고, 재정의를 제거하면 원본 값으로 돌아간다.
- 그래프 머티리얼에서 왼쪽 매개변수 추가와 캔버스의 매개변수 노드 만들기는 같은 변수 선언을 사용한다. 기존 수동 값을 그래프에 노출할 때 현재 값을 보존하고, 읽기 노드의 오른쪽 속성에서 기본값과 현재 값을 확인할 수 있다. 인스턴스에서 상속한 그래프는 원본 문서에서 편집한다.
- 그래프 셰이더는 Geometry와 ForwardTransparent에 적용한다. 두 스테이지가 모두 준비된 뒤 현재 패스에 바인딩한다. 이전 그래프 패스는 공용 상수 버퍼 레이아웃이 일치할 때 재사용한다. 레이아웃이 달라져 제거된 그래프 패스는 다시 컴파일해야 한다. 수동 패스는 별도 VS/PS를 고른다.
- 사용자 확인은 텍스처를 양쪽에서 교체해 저장·재열기, 원본과 인스턴스 재정의·복원, 매개변수 선언과 오른쪽 값 편집, Geometry/ForwardTransparent 왕복 및 일부러 실패한 컴파일에서 기존 셰이더 유지 순으로 진행한다.
- 샘플 노드에서 썸네일을 계속 표시하고 아래 버튼에서 공용 리소스 피커를 사용한다. 팝업 폭은 열린 동안 유지한다. 매개변수 행의 마지막 열에 읽기 노드 추가·그래프에서 보기·감추기·삭제를 모은다. 감추기는 현재 문서의 표시 설정이며 그래프 매개변수 삭제는 관련 노드와 링크를 함께 제거하는 확인 작업이다.
- 주석 박스는 선택 노드를 감싸며 제목을 더블클릭해 수정한다. 그래프 저장 오류는 단계와 세부 원인을 표시하며 그래프 저장이 실패하면 해당 저장 요청에서 머티리얼 파일 기록을 건너뛴다.

머티리얼 핀에서 우클릭하면 연결할 수 있는 셰이더 노드 추가, 해당 핀의 와이어 해제, 미연결 입력값 복원을 실행할 수 있다. 한 핀의 연결을 해제한 뒤 같은 노드의 다른 핀과 Undo 복원을 확인한다.

### 6.1 정적 분석 및 안정성 검증

- `Texture Sample`의 `Normal` 출력은 선택한 슬롯의 텍스처를 접선 공간 법선으로 디코딩한다. `Material Output`의 `Normal`에 연결한다. BC5에서는 R·G에서 Z를 복원하고 RGB에서는 XYZ를 직접 읽는다. 기존 `RGB`, `RGBA` 및 개별 채널 출력은 원본 샘플 값을 전달한다.

- 셰이더와 비주얼 스크립트의 공용 노드는 리플렉션 실행 바인딩을 등록할 때 기존 입력 기본값을 이어받는다. `GraphExecutionCheck`는 공용 노드를 로직 그래프에 로드할 수 있는지 검증하고, `ShaderGraphCheck`는 테스트 전용 미지원 노드로 컴파일 거부 경로를 검증한다.
- `MaterialInterface`에 `m_ShaderGraphPath` 추가 후 기존 머티리얼 JSON 에셋과의 하위 호환성 검증 (필드 누락 시 빈 문자열 기본값 처리).
- `GraphPanel` 닫힘 및 도메인 전환 시 `MaterialPreviewRenderer::Free()` 정상 호출 및 GPU 리소스 누수 방지 확인.

### 6.2 사용자 직접 실행 검증 시나리오 (AGENTS.md 2절)
1. **진입 흐름 검증:**
   - 머티리얼 에디터 실행 -> 툴바의 [Open Shader Graph] 클릭 -> 신규 그래프 생성 팝업 -> `GraphPanel`이 열리고 템플릿 노드가 로드되는지 확인.
2. **실시간 3D 프리뷰 검증:**
   - `GraphPanel` 우측의 3D 구체 프리뷰 확인 -> `Shader.Color` 노드의 색상 슬라이더 조절 -> 약 0.3초 후 3D 구체의 색상이 즉시 변경되는지 확인.
3. **오류 내구성 검증:**
   - 노드 링크를 끊어 유효하지 않은 상태를 만들었을 때 크래시 없이 직전 셰이더가 유지되고 진단 로그 창에 컴파일 에러가 표시되는지 확인.
4. **저장 및 재열기 검증:**
   - 그래프와 머티리얼을 저장한 뒤 에디터를 재시작하여 머티리얼을 열었을 때, 연결된 그래프 경로가 온전히 유지되는지 확인.

---

## 7. 셰이더 그래프 개편 계획 (2026-12-06 작성·결정, G0~G2 코드 작성)

### 7.0 목표와 원칙

- 목적: 실사 재질을 그래프로 표준 재질 이상 품질로 만들 수 있게 노드·출력 구조·형상 변위를 보강한다.
- 범용성 원칙([EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 7·8절): 기능을 엔진 핵심에 계속 추가하지 않고, **클라이언트 개발자가 엔진 소스를 고치지 않고 셰이더 노드·출력을 추가할 수 있는 확장 지점**을 먼저 만든다. 엔진이 기본 제공하는 노드도 같은 확장 지점으로 등록한다(내장 노드와 사용자 노드의 경로가 같아야 확장 지점이 실제로 검증된다).
- 결정 사항(2026-12-06 사용자 확정):
  - G2 POM UV: **명시적 `ParallaxUV` 노드**. 컴파일러가 UV를 자동으로 바꾸지 않는다.
  - G6 DX12 재질 샘플러: **재질별 연속 샘플러 표(가)**. 슬롯별 샘플러 설정을 유지한다.
- 공통 완료 규칙: 각 단계는 `ShaderGraphCheck`(생성 HLSL 검사)를 보강하고, 기존 그래프 파일은 변환 없이 같은 HLSL을 생성해야 한다. 노드·핀·오류 이름은 `Engine.csv`, 에디터 문구는 `Editor.MaterialEditor.csv`에 넣는다(JSON 직접 수정 금지).

### 7.1 현재 코드 상태 (2026-12-06 확인)

| 항목 | 현재 | 근거 |
|---|---|---|
| 셰이더 노드 정의 | `GraphRegistry::RegisterBuiltins`에 `Shader.*` 13종과 공용 `Math.*`·`Core.*` | `GraphRegistry.cpp` |
| 셰이더 노드 컴파일 | 허용 목록(`IsSupportedShaderNode`)과 `static const` 표현식 표(`ShaderExpressions()`)가 컴파일러 안에 고정. 특수 노드(TextureSample·Fresnel 등)는 생성 코드에 개별 분기 | `ShaderGraphCompiler.cpp:227~290, 697` |
| 사용자 노드 | 로직 그래프는 리플렉션으로 사용자 코드가 노드를 추가(`RegisterReflectedGraphNodes`). 셰이더 그래프에는 해당 경로가 없음 | `GraphReflection.h` |
| 레지스트리 인스턴스 | `MaterialEditor`·`GraphPanel`·`GraphSystem`·`GraphExecutor`가 각자 `GraphRegistry`를 소유하고, `EditorAssetFactory`는 임시로 만든다 | 각 헤더 |
| 컴파일 위치 | 셰이더 그래프 → HLSL 생성은 에디터(`MaterialEditorShader.cpp`)에서만 호출. Engine 런타임은 생성된 셰이더를 쓴다 | grep |
| 출력 노드 | `ColorOutput`·`MaterialOutput` 중 정확히 하나(`GRAPH_ERROR_SHADER_SINGLE_OUTPUT`). 모든 생성기가 같은 노드를 `outputNode->Id`로 직접 읽음 | `ValidateShaderGraph`, `ShaderGraphCompiler.cpp:1135~1476` |
| 패스 선택 | 출력 노드가 아니라 머티리얼 기본 패스(`primaryPass`)와 지형 도메인이 생성기를 고름 | `MaterialEditorShader.cpp:187~203` |
| 텍스처 | 슬롯 0~7, 슬롯별 `s<slot>` 샘플러 선언, `Sample`만 생성 | 2.4절 이후 변경 |
| DX12 재질 샘플러 | `BindTextureSampler`가 마지막에 묶은 슬롯의 샘플러 하나를 `s0-s7, space1` 표의 시작으로 설정. `s1` 이상은 힙의 다음 칸을 읽음 | `DirectX12RHI.cpp:1675~1691` |
| 테셀레이션 | `RHIPipelineDesc`의 `hullShader`·`domainShader` 필드만 있고 DX12·Vulkan 파이프라인 생성에서 쓰지 않음. `ETopology`에 Patch 없음. SDLGPU에는 테셀레이션 단계 없음 | `RHIPipeline.h:34-35`, `RHIPipelineTypes.h:46` |

### 7.2 단계 요약

| 단계 | 내용 | 선행 | 범용성 관점 |
|---|---|---|---|
| **G0** | 셰이더 노드 등록 확장 지점 | 없음 | 사용자 노드 추가 경로 |
| **G1** | 출력 구조 1차: 활성 출력·용도별 출력 | G0(출력 노드도 등록 정의로) | 출력 종류도 등록 가능 |
| **G2** | `ParallaxUV` 노드와 샘플링 방식 | G0 | 첫 등록 노드 사례 |
| **G3** | 노멀·트라이플래너·입력·노이즈·높이 블렌드 노드 | G0 | 기본 노드 라이브러리 |
| **G4** | 서브그래프·정적 스위치·커스텀 HLSL | G1 | 그래프 단위 재사용·탈출구 |
| **G5** | 출력 구조 2차: 패스별 출력·커스텀 출력 | G1, G4 | 사용자 출력 |
| **G6** | DX12 재질별 샘플러 표 | 없음(G2·G3 노드별 샘플러 사용 전 권장) | 기존 샘플러 설정 기능 보장 |
| **G7** | 테셀레이션 실험(DX12) | G1, G6 | 실험. 범용 기능 확정은 결과 후 |
| **G8** | G-Buffer 재설계·확장 셰이딩 모델 | 별도 설계 문서 | 엔진 핵심 |
| **G9** | 반투명 재질(IOR·두께·흡수·흐린 굴절) | 없음 | 엔진 제공(7.13) |
| **G10** | 그래프 입력 노드·텍스처 종류(큐브·배열·3D) | 없음 | 엔진 제공(7.13) |
| **G11** | 그래프 도메인(데칼·후처리) | G10 | 엔진 제공(7.13) |
| **G12** | 이방성(RT5 16F, 법선 재배치 안 함) | G8 | 엔진 제공(7.13) |
| **G13** | 셰이딩 모델 등록 확장 지점(HLSL 훅) | G8 | 확장 지점(7.13) |

G0~G2가 최우선 묶음이다. G3·G6은 G0 이후 병행할 수 있다.

### 7.3 G0. 셰이더 노드 등록 확장 지점

- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. `Engine::ShaderNodeLibrary`(`Graph/Shader/Public|Private/ShaderNodeLibrary.*`)와 `ShaderNodeDefinition`.
  - 식 템플릿 하나로 두 생성 방식을 다룬다: 출력 핀별 템플릿 + `Functions`(한 번만 넣는 HLSL) + `Includes`. 자리표시 `{핀}`, `{슬롯핀.texture|sampler|bound}`, 미연결 입력의 `DefaultExpressions`, `PixelOnly`, `Hoist`(main 앞 지역 변수로 한 번 계산).
  - `ShaderExpressions()` 고정 표를 라이브러리로 옮겼다(생성 HLSL 동일). 출력 노드·`TextureSample`·이항 연산 등 컴파일러 내부 처리 노드는 그대로다. 출력 노드의 용도·핀을 등록 정보로 정의하는 부분은 하지 않았다(G5에서).
  - `GraphRegistry::RegisterBuiltins`가 라이브러리 스키마를 함께 등록한다. 플러그인은 레지스트리가 만들어지기 전에 등록해야 한다(이미 만든 레지스트리에는 들어가지 않음).
  - 검사: `ShaderGraphCheck` G0 블록(외부 노드 등록·컴파일, 중복·잘못된 템플릿 거부). 팔레트 표시와 플러그인 셰이더 include 경로 등록은 미확인·미구현.

- 목적: 노드 정의(핀·카테고리·로캘 키)와 **HLSL 생성 규칙**을 한 곳에서 등록한다. 엔진 기본 노드와 플러그인 노드가 같은 API를 쓴다.
- 구성(제안, 이름은 착수 시 확정):
  - 등록 정보 `ShaderNodeDefinition`: `GraphNodeDefinition`(기존 핀 정의) + 단계 허용(VS/PS/둘 다) + 생성 방식 + 필요한 include 목록 + 사용하는 리소스(텍스처 슬롯 등).
  - 생성 방식 두 종류: (1) **식 템플릿** — 지금 `ShaderExpressions()`의 `"{a} + {b}"` 형식. 대부분의 수학·유틸 노드. (2) **함수 템플릿** — 노드가 HLSL 함수 본문을 제공하고 컴파일러가 한 번만 선언한 뒤 호출식을 만든다. 반복문·여러 출력 핀이 필요한 노드(`ParallaxUV`, 트라이플래너, 노이즈).
  - 등록 저장소: 프로세스 하나에 하나인 셰이더 노드 라이브러리. 각 `GraphRegistry`(머티리얼 에디터·에셋 팩토리 등)는 생성 시 라이브러리에서 셰이더 노드 정의를 가져온다. 지금처럼 인스턴스마다 `RegisterBuiltins`만 부르면 플러그인 노드가 일부 레지스트리에서 빠진다.
  - 컴파일러: `IsSupportedShaderNode`·`ShaderExpressions()` 고정 표 대신 라이브러리를 조회한다. 출력 노드·`TextureSample`처럼 컴파일러 구조와 묶인 노드는 내부 처리로 남기고, 그 외 기존 노드를 등록 방식으로 옮긴다.
- 배포: 셰이더 그래프는 에디터에서 HLSL로 생성되므로 노드 등록은 에디터(또는 쿠킹 도구) 시점에만 필요하다. 노드가 쓰는 `.hlsli`는 셰이더 컴파일 경로(플러그인 셰이더 폴더 포함)에서 찾을 수 있어야 하고, 클라이언트 실행 파일에는 생성된 셰이더만 들어간다. 플러그인 셰이더 include 경로 등록 방식은 착수 시 확인한다(미확인).
- 오류: 중복 노드 ID, 존재하지 않는 핀을 가리키는 템플릿, 허용되지 않은 단계에서 사용, include 누락은 등록 또는 컴파일 시 노드·핀을 식별하는 진단으로 거부한다.
- 완료 기준:
  - 기존 셰이더 노드 전부가 등록 경로를 거치고 기존 그래프의 생성 HLSL이 바뀌지 않는다(문자열 비교 검사).
  - 엔진 소스를 고치지 않은 외부 예제(Engine `examples` 또는 플러그인 예제)가 노드 하나를 등록하고, 머티리얼 에디터 팔레트에 나타나며 컴파일된다.

### 7.4 G1. 출력 구조 1차 (활성 출력·용도별 출력)

블렌더는 출력 노드를 여러 개 두고 **활성 출력** 하나를 쓰며, 출력 노드에 Surface·Volume·Displacement 입력을 나누고, 임의 값은 AOV Output으로 별도 패스에 쓴다. 이 엔진에서는 G1에서 활성·용도별 출력을, G5에서 패스별·커스텀 출력을 만든다.

- 상태(2026-12-06): 코드 작성 완료, 빌드·실행 미검증. 출력 노드에 `active`(연결 불가 bool, 기본 켜짐). `Shader.SurfaceOutput`·`Shader.VertexOutput`·`Shader.DisplacementOutput` 추가. `DisplacementOutput`은 `displacement` 핀 하나(`displacementScale`은 G7에서 필요하면 추가)이고 아직 읽는 생성기가 없다. 컴파일러는 `ShaderOutputs`(용도별 활성 출력 표)와 `ResolveLinkedOutput`(핀 이름으로 담당 출력 찾기)를 쓴다. 오류 키 `GRAPH_ERROR_SHADER_MULTIPLE_ACTIVE_OUTPUTS`·`GRAPH_ERROR_SHADER_OUTPUT_CONFLICT`. 에디터 우클릭 "활성 출력으로 지정"·비활성 흐림·미사용 노드 경고는 미구현(지금은 핀 체크박스로 고른다).

**O1. 활성 출력**
- 같은 용도의 출력 노드를 여러 개 허용한다. 노드 속성 `active`(링크 불가 bool 입력값)로 하나를 고른다.
- 규칙: 같은 용도·같은 대상 안에서 활성은 하나. 활성 표시가 없고 노드가 하나뿐이면 그 노드를 쓴다(기존 파일 호환). 활성 중복은 오류.
- 에디터: 출력 노드 우클릭 "활성 출력으로 지정", 활성 노드 강조, 비활성 출력은 흐리게. 비활성 출력에만 연결된 노드는 생성 코드에 들어가지 않고 진단에 경고로 표시한다.

**O2. 용도별 출력**
- 기존 `Shader.MaterialOutput`은 호환용으로 유지하고 새 노드를 추가한다.
  - `Shader.SurfaceOutput`: `baseColor`·`roughness`·`metallic`·`cavity`·`ao`·`emissive`·`normal`·`opacityMask`. G8 이후 확장 셰이딩 핀이 붙는다.
  - `Shader.VertexOutput`: `worldPositionOffset`·`customUV0/1`.
  - `Shader.DisplacementOutput`: `displacement`(G7 테셀레이션 변위, m)·`displacementScale`. POM은 G2 결정에 따라 이 노드를 쓰지 않는다.
- 규칙: 같은 용도에 `MaterialOutput`과 새 노드가 함께 활성이면 오류. 용도 출력이 없으면 해당 기능을 생성하지 않는다.
- 컴파일러: `ValidateShaderGraph`가 "출력 노드 하나" 대신 "용도별 활성 출력 표"를 돌려준다. 생성기의 `outputNode->Id` 직접 참조를 "용도 + 핀 이름으로 입력식을 찾는 함수" 하나로 바꾼다. 출력 노드의 용도·핀도 G0 등록 정보로 정의해 G5 커스텀 출력이 같은 틀을 쓴다.
- 완료 기준: 기존 그래프의 생성 HLSL 불변. 출력 노드 두 개 중 활성 노드만 반영. `SurfaceOutput`+`VertexOutput`이 `MaterialOutput` 하나와 같은 HLSL을 생성. 활성 중복·용도 충돌은 로캘 오류.

### 7.5 G2. `ParallaxUV` 노드와 샘플링 방식 (결정: 명시적 연결)

- 상태(2026-12-06): 코드 작성 완료, 빌드·화면 미검증. `Shader.ParallaxUV`는 `ShaderNodeLibrary` 기본 노드(입력 `heightSlot` 기본 4·`uv` 미연결 시 `input.TexCoord`·`depth` 기본 0.05, 출력 `result`)로, `parallaxOcclusion.hlsli`의 `GraphParallaxUV`를 부르고 Hoist로 한 번만 추적한다. 채널은 R 고정, 단계 수는 표준 POM과 같은 24→8 고정이다(아래 입력 목록 중 채널·단계 수는 미구현). `TextureSample`에 `mode`(0 Sample·1 SampleLevel·2 SampleGrad)·`lod`·`ddx`·`ddy`. 방식 0의 생성 HLSL은 바뀌지 않는다. 정점 단계 텍스처 샘플은 정점 셰이더에 재질 텍스처가 묶이지 않으므로 G7로 미뤘다(지금은 모든 방식이 픽셀 전용). 색상 출력 생성기의 `PS_INPUT`에는 `Tangent`가 없어 `ParallaxUV`를 쓸 수 없다.
- `Shader.ParallaxUV`(G0 함수 템플릿 노드):
  - 입력: 높이 텍스처 슬롯(상수), 채널(R/G/B/A), `uv`, `depth`(m 또는 UV 비율, 착수 시 표준 `ParallaxDepth`와 단위 맞춤), 최소·최대 단계 수.
  - 출력: 옮긴 `uv`. 필요하면 `depthOffset`(G8 픽셀 깊이 오프셋용)을 후속으로 추가.
  - 생성: 표준 `gbufferPS`의 POM(`BAM_GBUFFER_PARALLAX` 구간)과 같은 방식. 반복문 안의 높이 샘플은 원래 UV의 미분으로 `SampleGrad`를 쓴다. 픽셀 단계 전용.
  - 높이 입력은 처음에는 **텍스처 슬롯 + 채널로 제한**한다. 임의 그래프 식을 반복문 안에서 평가하는 것은 비용과 생성 복잡도 때문에 범위 밖.
- 사용: 옮긴 UV를 바꿀 샘플에 사용자가 직접 연결한다. 디테일 타일링(출력 UV × 4), 트라이플래너와의 조합, 서브그래프 안 사용이 그래프에 보이는 그대로 동작한다. 컴파일러는 UV를 자동으로 바꾸지 않는다.
- `TextureSample` 확장: `mode` 입력(Sample / SampleLevel / SampleGrad)과 `lod`·`ddx`·`ddy` 핀. 정점 단계에서는 `SampleLevel`만 허용(G7 변위에서 사용).
- 완료 기준: 같은 높이 맵·깊이에서 그래프 재질과 표준 `ParallaxMaterial`의 결과가 같은 경향(정면·비스듬한 각도 캡처 비교). 연결하지 않은 샘플은 UV가 바뀌지 않음을 생성 HLSL로 검사.

### 7.6 G3. 기본 노드 라이브러리 확장

G0 등록 경로로 추가한다.
- 노멀: 노멀 강도, 노멀 블렌드(RNM), 디테일 노멀.
- 투영: 트라이플래너 샘플(색·노멀). 지형의 `terrainLayers.hlsli` 함수 재사용을 검토한다.
- 입력: 정점 색, 탄젠트·바이탄젠트, 오브젝트 위치·스케일, 카메라 거리.
- 절차적: 노이즈(값·그레디언트·셀룰러).
- 합성: 높이 기반 블렌드(두 재질을 높이 맵으로 섞기).
- 완료 기준: 노드마다 생성 HLSL 검사 1건, 팔레트 분류·로캘 표시 확인.
- 상태(2026-12-06): 코드 작성 완료, 빌드·화면 미검증. 모두 `ShaderNodeLibrary` 정의(`RegisterLibraryNodes`)이며 컴파일러 특수 처리는 없다. 함수는 `shaderGraphNodes.hlsli`(정점 단계에도 들어감)와 `shaderGraphTriplanar.hlsli`(텍스처 샘플, 픽셀 전용)에 있다. 검사 `ShaderGraphCheck` G3 블록.
  - 입력: `VertexColor`·`WorldTangent`·`WorldBitangent`·`CameraDistance`(픽셀 전용). 탄젠트는 출력 노드 normal 변환과 같은 직교화 결과다.
  - 노멀: `NormalStrength`, `NormalBlend`(RNM). 디테일 노멀은 별도 노드 없이 TextureSample 두 개 + NormalBlend로 만든다.
  - 투영: `TriplanarSample`(색), `TriplanarNormal`(whiteout 블렌드 후 탄젠트 공간으로 돌려줘 출력 노드 normal에 바로 연결). 샘플러는 슬롯의 재질 샘플러이고 Sampler 노드는 받지 않는다. 템플릿 자리표시 `{슬롯 핀.index}`를 추가했다.
  - 절차적: `ValueNoise`·`GradientNoise`·`CellularNoise`(2D, uv 미연결 시 TexCoord0, 픽셀 전용). 3D 노이즈·셀 ID 출력은 없다.
  - 합성: `HeightBlend`(`result` = a·b 혼합, `weight` = b 비율로 다른 채널도 같은 비율로 섞는다).
  - 범위 밖: 오브젝트 위치·스케일 노드(PS에 인스턴스 행렬이 없음). 색상 미리보기 생성기(`GenerateColorHlsl`)의 `PS_INPUT`에 `Tangent`·`Color`를 더해 이 노드들의 미리보기 HLSL도 컴파일되게 했다.

### 7.7 G4. 서브그래프·정적 스위치·커스텀 HLSL

- 진행 순서(2026-12-07 사용자 확정): **G4a 커스텀 HLSL → G4b 정적 스위치 → G4c 서브그래프**. 서브그래프는 외부 파일 참조·에셋 ID·재컴파일 표시가 필요해 가장 크다.
- G4a 상태(2026-12-07): 코드 작성 완료, 빌드·`ShaderGraphCheck` 통과 및 에디터 실환경 검증(함수 삭제 확인 모달 폭 수정 포함) 완료. 결정: **문서 단위 정의**(사용자 확정). 노드 하나에 고정 핀을 두는 방식 대신, 변수처럼 그래프 문서가 함수 정의를 들고 문서 레지스트리에 노드 타입을 등록한다.
  - 데이터: `GraphCustomFunction`(`Name`, `Inputs[{Name, Type}]`, `OutputType`, `Code`)를 `GraphData.CustomFunctions`(`ALLOW_MISSING`, 예전 파일 호환)에 저장한다. 셰이더 그래프 전용이다.
  - 등록: `Graph::RegisterDocumentNodes`(이전 `RegisterVariableNodes`)가 변수 노드와 함께 `Custom.<Name>` 노드(입력 핀 = 입력 이름, 기본값 0, 출력 `result`)를 등록한다. 표시 이름 `NODE_CUSTOM_FUNCTION: <Name>`, 분류 `CATEGORY_CUSTOM_FUNCTIONS`.
  - 편집 API: `SetCustomFunction`(추가·교체 후 `Reconcile`로 지운 핀의 값·연결 정리), `RemoveCustomFunction`(그 함수를 쓰는 노드·연결 함께 삭제). 이름은 노드 타입이라 기존 함수의 이름 변경은 막는다.
  - 검증(등록·불러오기 공통): 이름·입력은 64자 이하 HLSL 식별자, 입력 이름 중복과 `result` 금지, 입력 16개 이하, 타입 Bool·Int·Float~Float4, 본문 중괄호 짝. HLSL 문법 오류는 셰이더 컴파일 진단으로 드러난다.
  - 생성: 노드가 있는 함수만 `<출력> GraphCustom_<Name>(<입력>) { <Code> }` 형태로 `BuildGraphNodeHlsl`에 넣고(정점·픽셀 공통), 노드는 `GraphCustom_<Name>(인자식…)` 호출식이 된다.
  - 에디터: 머티리얼 에디터 좌측 `커스텀 HLSL 함수` 섹션(추가·편집·삭제 확인), 편집 창(이름·출력 타입·입력 목록·코드), 노드 인스펙터의 `함수 편집` 버튼. 지운 함수의 노드 정의는 레지스트리에 남으므로 노드 팔레트에서 문서에 없는 `Custom.*`를 거른다.
  - 검사: `ShaderGraphCheck` G4a 블록(생성·미사용 함수 제외·잘못된 정의 거부·로직 그래프 거부·내보내기/불러오기·입력 삭제 시 연결 정리·함수 삭제 시 노드 삭제).
  - 미확인·제약: 정점 셰이더에도 함수 정의가 들어가므로 픽셀 전용 내장 함수(`ddx` 등)를 쓴 함수가 정점 컴파일에서 오류를 내는지 확인 필요. HLSL 예약어 이름은 등록 단계에서 막지 않는다(컴파일 오류로 드러남).
- G4b 상태(2026-12-07): 코드 작성 완료, 빌드·`ShaderGraphCheck` 통과 및 에디터 실환경 확인 완료(툴바 인스턴스 생성 시 `AsyncResourceOpenService::RequestOpen` 누락으로 22%에서 멈추던 문제 수정 포함). 결정(사용자 확정): **정적 Bool 매개변수 + 인스턴스 재컴파일**.
  - 데이터: `GraphVariable.Static`(`ALLOW_MISSING`). 셰이더 그래프의 Bool이고 기본값이 Bool일 때만 허용한다(`AddVariable`·`ImportData`, `GRAPH_ERROR_STATIC_VARIABLE_INVALID`). 값 변경은 `Graph::SetVariableDefault`.
  - 노드: `Shader.StaticSwitchFloat`~`Float4`(`condition`·`true`·`false`→`result`). 생성기는 조건을 컴파일 시 값으로 구해 고른 입력만 만든다. 조건으로 정적 변수·`Core.Bool`·`Logic.Not`·Bool 리루트·연결 없는 상수를 받고, 그 밖(동적 Bool 매개변수 등)은 `GRAPH_ERROR_STATIC_SWITCH_NOT_CONSTANT`로 거부한다.
  - 정적 변수는 머티리얼 상수 버퍼(`BuildMaterialBufferLayout`)에 들어가지 않고 `Variable.Get`이 `1u`/`0u` 상수가 된다.
  - 머티리얼 에디터(원본): 매개변수 추가 타입에 `정적 Bool`. 값의 원본은 그래프 기본값이고 머티리얼 매개변수는 그 값을 따라간다(`SyncParametersFromGraph`). 체크박스를 바꾸면 그래프 편집으로 기록하고 다시 컴파일한다.
  - 인스턴스: 물려받은 그래프를 읽어 두고(`m_InheritedGraph`), 인스턴스가 덮어쓴 정적 값이 원본과 다르면 그 조합으로 셰이더 쌍을 만들어 인스턴스 기본 패스 셰이더로 쓴다(`RefreshInstanceStaticVariant`). 같아지면 그래프로 만든 인스턴스 셰이더를 지워 원본 셰이더를 쓴다. 버퍼 레이아웃·텍스처는 정적 값과 무관해 원본 것을 쓰고, 샘플러 설명만 인스턴스 셰이더 기준으로 둔다. 생성·컴파일·등록은 원본과 같은 `BuildGraphShaderPair`(이전 `LiveHotReloadShader` 본문을 분리).
  - 조합 비용: 덮어쓴 인스턴스마다 셰이더 쌍 하나(정점+픽셀). 조합 캐시가 없어 같은 조합의 인스턴스도 각자 컴파일한다. 원본 머티리얼의 셰이더 수는 늘지 않는다.
  - 제약(미해결): 원본 그래프가 바뀌면 열지 않은 인스턴스의 조합 셰이더는 옛 그래프로 남는다(인스턴스를 에디터에서 열 때 다시 만든다). 원본이 매개변수를 추가해 버퍼 레이아웃이 바뀌면 옛 조합 셰이더는 잘못된 오프셋을 읽을 수 있으므로, 원본 변경 후에는 조합 인스턴스를 열어 저장해야 한다. 같은 조합 공유 캐시와 원본 변경 시 자동 재컴파일은 후속 과제다.
  - 검사: `ShaderGraphCheck` G4b 블록(고른 입력만 생성·상수 버퍼 제외·값 변경 시 생성 전환·타입 유지·내보내기/불러오기·Float 정적 거부·로직 그래프 거부·동적 조건 거부·Not 반전).
- G4c 상태(2026-12-07): 빌드 및 에디터 실환경 검증 진행. 서브그래프 삭제 모달 폭·인터페이스 요약 UI·텍스처 선택 팝업 폭·`t_HoistedLocals` 종료 시 누수 보고를 수정함. **미해결 제약**: 서브그래프 내부 `TextureSample`의 기본 텍스처를 상위 그래프에 자동 반영하는 동작(`defaultTexture` 핀 + `DefaultTextureUri`)은 실환경에서 기대대로 동작하지 않아 후속 조사가 필요함. 결정(사용자 확정): **인라인 펼침**, **텍스처·샘플러·Hoist 노드도 첫 버전부터 허용**, **문서 단위 입력·출력 목록**.
  - 데이터(`GraphSubgraph.h`, 모두 `ALLOW_MISSING`): `GraphData.SubgraphInputs`·`SubgraphOutputs`(이 문서를 서브그래프로 쓸 때의 인터페이스, `GraphSubgraphPin` = 이름·타입·기본값)와 `Subgraphs`(호출하는 서브그래프 참조 = 이름·경로·인터페이스 사본). 이름은 두 목록 전체에서 고유한 HLSL 식별자, 각 16개 이하, 타입 Bool·Int·Float~Float4.
  - 노드: `Subgraph.Input.<이름>`(출력 `value`), `Subgraph.Output`(출력마다 입력 핀, 문서당 하나), `Subgraph.Call.<참조 이름>`(참조 인터페이스대로 핀). 참조 사본 덕분에 파일을 읽지 않고도 불러오기·검증이 된다.
  - 펼치기(`Graph::ExpandSubgraphs`): 컴파일러 공개 함수가 호출이 있으면 펼친 그래프로 자신을 다시 부른다. 서브그래프 노드를 새 ID로 복사하고 입력·출력 경계에 `Core.Reroute.<타입>` 노드를 둔다(연결 없는 호출 입력은 호출 노드 값, 연결 없는 출력은 출력 노드 값). 펼친 그래프는 한 장짜리라 텍스처 슬롯 수집·샘플러 계획·Hoist 이름·정적 스위치·커스텀 함수 생성이 바뀌지 않는다. 텍스처 슬롯은 호출하는 머티리얼의 슬롯을 함께 쓴다.
  - 오류: 읽지 않은 참조(`GRAPH_ERROR_SUBGRAPH_NOT_LOADED`), 경로 순환·깊이 16 초과(`_CYCLE`), 참조 사본과 파일 인터페이스 불일치(`_INTERFACE_CHANGED`, 새로 고침 필요), 매개변수가 있는 서브그래프(`_VARIABLES_UNSUPPORTED`, 값은 입력으로 넘긴다), 이름이 같고 내용이 다른 커스텀 함수(`_CUSTOM_FUNCTION_CONFLICT`), 출력 노드 둘 이상(`_SINGLE_OUTPUT`). 중첩 오류는 바깥 문서의 호출 노드를 가리킨다.
  - 단독 미리보기: 서브그래프 문서도 미리보기용 머티리얼에 연결해 편집한다. 단독 컴파일에서 `Subgraph.Input`은 기본값 상수이고 `Subgraph.Output`은 쓰이지 않는다(미리보기는 `MaterialOutput`으로 한다).
  - 에디터: 좌측 `서브그래프` 섹션 — 이 그래프의 입력·출력 편집 창, 호출할 그래프 추가(셰이더 그래프 피커, 출력 없는 파일 거부, 이름은 파일 이름에서), 참조 행의 상태(파일 없음·입력·출력 바뀜)와 새로 고침·제거(확인 창). 그래프를 열 때·인스턴스가 물려받은 그래프를 읽을 때 참조 파일을 재귀로 읽어 연결한다(`ResolveSubgraphs`). 팔레트는 이 문서의 인터페이스·참조에 있는 서브그래프 노드만 보인다.
  - 제약(미해결): 서브그래프 파일을 바꿔도 이를 호출하는 열린 머티리얼은 새로 고침(또는 다시 열기) 전까지 옛 내용을 쓴다. 열지 않은 머티리얼의 셰이더는 다시 열어 컴파일할 때까지 그대로다. 참조는 경로 문자열이라 파일을 옮기면 끊긴다(에셋 ID 참조는 후속). 입력·출력 기본값은 편집 창에서 바꾸지 않고 타입의 0이다(호출 노드 핀 값은 노드마다 바꿀 수 있다). 같은 출력을 여러 번 쓰면 식이 중복 생성된다.
  - 검사: `ShaderGraphCheck` G4c 블록(읽지 않은 참조 거부·인라인 생성·서브그래프 텍스처 슬롯 수집·호출 문서 불변·연결 없는 입력 기본값·단독 미리보기·인터페이스 불일치·매개변수 거부·A→B→A 순환·내보내기/불러오기·입력 삭제 시 노드 삭제·이름 고유·로직 그래프 거부·참조 삭제 시 호출 노드 삭제).

- 서브그래프: 별도 그래프 파일 참조, 그룹 입력·출력 노드, 순환 참조 거부, 원본 변경 시 참조한 머티리얼 재컴파일 표시. 그룹 출력은 G1의 "이름·타입 출력" 정의를 공유한다.
- 정적 스위치: 컴파일 시 분기를 제거한다. 머티리얼 인스턴스에서 바꾸면 그 조합을 다시 컴파일한다. 조합 수가 늘어나는 비용(셰이더 캐시 크기)을 기록한다.
- 커스텀 HLSL 노드: 입력 핀 목록 + 코드 문자열 + 출력 타입. 생성 코드에 함수로 넣는다. 그래프 한 장 안의 탈출구이며, 여러 프로젝트가 재사용할 노드는 G0 등록을 쓴다.

### 7.8 G5. 출력 구조 2차 (패스별 출력·커스텀 출력)

- 상태(2026-12-07): 빌드 및 에디터 실환경 검증 진행. 출력 미리보기(O4) 정상 동작 확인. `MaterialOutput`(All)과 패스 전용 `VertexOutput`(ShadowDepth) 병용 시 발생하던 `GRAPH_ERROR_SHADER_OUTPUT_CONFLICT` 수정(같은 `Target`일 때만 충돌, `ShaderOutputs::Owner`에서 패스 전용 `Surface`/`Vertex` 우선) 및 대상 패스 드롭다운 버튼 폭(`CalcTextSize` 기반) 수정.
  - O3: `MaterialOutput`·`SurfaceOutput`·`VertexOutput`·`DisplacementOutput`에 연결 불가 Int 핀 `target`(`EShaderOutputTarget` 0 All·1 GBuffer·2 ForwardTransparent·3 ShadowDepth, 에디터 enum 콤보). 저장값이 없는 기존 그래프는 All. `ValidateShaderGraph(…, pass)`가 용도마다 "그 패스 대상의 활성 출력 → All 대상의 활성 출력 → 그 패스가 쓸 수 있는 출력이 하나면 그것" 순으로 고른다. 같은 대상에 활성 출력이 둘이면 패스와 무관하게 오류, 범위 밖 target은 `GRAPH_ERROR_SHADER_OUTPUT_TARGET`. G-Buffer·지형·Color·Unlit 생성기는 GBuffer, 반투명 PS는 ForwardTransparent, 그림자 VS는 ShadowDepth로 고른다. `GenerateGBufferMaterialVS`에 `target` 인자(기본 GBuffer, 에디터는 반투명 머티리얼에 ForwardTransparent)를 두고, 함께 만드는 그림자 VS는 `GenerateShadowDepthMaterialVS`로 따로 만든다(전에는 같은 WPO 식을 재사용). `HasShadowVertexMismatch`가 그림자와 주 패스의 WPO 연결이 다르면 true이고, 에디터는 컴파일 성공 상세에 경고를 남긴다.
  - O4: `Shader.CustomOutputFloat`~`Float4`(연결 불가 문자열 `name`, `value`). 일반 생성기는 읽지 않는다. `GenerateAovPreviewHlsl(graph, registry, node)`는 G-Buffer PS와 같되 기본 색 = 그 값(Float는 회색조, Float2는 RG), 발광 0, 셰이딩 모델 `SHADING_MODEL_UNLIT`(라이팅 패스가 albedo+emission을 그대로 낸다). 에디터 좌측 `출력 미리보기` 콤보(커스텀 출력이 있을 때만)로 고르면 라이브 셰이더를 이 변형으로 바꾸고, 저장 직전·그래프 다시 읽기·노드 삭제 때 표면으로 되돌린다.
  - 제약: AOV 값은 톤매핑 등 후처리를 거쳐 보이므로 정확한 수치 확인용은 아니다. 지형·반투명 머티리얼과 인스턴스는 미리보기를 지원하지 않는다. 그림자 PS(알파 테스트)는 그래프로 만들지 않아 ShadowDepth 대상의 `opacityMask`는 아직 쓰이지 않는다. `DisplacementOutput`의 target은 읽는 생성기가 없다(G7). 엔진·클라이언트가 읽는 커스텀 채널(O4-2)과 출력 종류의 등록 정보화는 G8 이후. 그림자 불일치 경고는 상태 상세(툴팁)에만 보인다.
  - 검사: `ShaderGraphCheck` G5 블록(반투명 대상 우선·G-Buffer는 All·같은 대상 활성 둘 거부·범위 밖 target 거부·그림자 전용 정점 출력·불일치 감지·커스텀 출력이 일반 셰이더를 바꾸지 않음·AOV Unlit 생성·비커스텀 노드 거부).

**O3. 패스별 출력**
- 출력 노드에 `target`: All(기본) / GBuffer / ForwardTransparent / ShadowDepth. 생성기는 자기 패스 대상의 활성 출력을 먼저 찾고 없으면 All을 쓴다.
- 쓰임: 그림자에는 단순한 `opacityMask`를 쓰거나 반투명 전용 색 계산을 두는 경우. 블렌더의 EEVEE/Cycles 대상 지정과 같은 역할이다.
- 정점 계열(WPO·변위)을 패스별로 다르게 연결하면 그림자가 표면에서 어긋나므로 경고한다.

**O4. 커스텀 출력**
- `Shader.CustomOutput`: 이름과 타입(Float~Float4).
  1. **AOV 미리보기(에디터 전용)**: 머티리얼 에디터 프리뷰에서 선택한 커스텀 출력 값을 화면에 그대로 표시한다. 별도 렌더 타깃 없이 디버그용 PS 변형으로 만들고 게임 빌드에는 넣지 않는다.
  2. **엔진·클라이언트가 읽는 커스텀 채널**: 예약 이름의 출력을 특정 패스나 클라이언트 렌더 패스가 읽는다. G-Buffer에 빈 채널이 없으므로 G8 이후로 미룬다. 그전에는 렌더 타깃을 추가하지 않는다.
- 출력 종류 자체도 G0 등록 정보로 정의해, 클라이언트가 자기 렌더 패스용 출력 노드를 추가할 수 있게 한다(G8 이후 실제 채널 연결).

### 7.9 G6. DX12 재질별 샘플러 표 (결정: 연속 표)

- 상태(2026-12-06): 코드 작성 완료, 빌드·화면 미검증. `DirectX12RHI::BindSamplerTables`(작업 1~3). 표는 `D3D12_SAMPLER_DESC` 8개 내용으로 캐시하므로 샘플러 파괴·GPU 완료 대기와 무관해 무효화·해제를 두지 않았다(작업 2 대신). 대신 표를 지우지 않으므로 조합이 약 240개를 넘으면 오류가 난다(코드 `shortcut:` 주석). 샘플러 힙 128 → 2048. 재질 슬롯 8~15는 `s0`을 공유하고, 패스 슬롯은 이전처럼 마지막 샘플러가 `s0, space3`이다(`BINDING_LAYOUT.md`). 작업 4: SDLGPU는 `SDL_BindGPUFragmentSamplers`로 슬롯별 바인딩이라 해당 없음, Vulkan·Metal 백엔드에는 `BindTextureSampler` 구현이 없다(확인).
- 문제: 7.1의 DX12 샘플러 표. 슬롯별 샘플러(그래프 `s1`~`s7`, `gbufferPS`의 `s4`~`s6`)와 텍스처별 커스텀 샘플러(`SetSamplerDescBySlot`)가 의도대로 동작한다고 보장할 수 없다.
- 방식: 재질이 쓰는 샘플러 8개(빈 슬롯은 기본 샘플러)를 셰이더가 보는 샘플러 힙의 연속 8칸에 복사하고, 표 시작을 한 번 설정한다. 같은 조합은 해시로 캐시해 재사용한다.
- 작업:
  1. `BindTextureSampler`의 의미를 "슬롯별 샘플러 기록"으로 바꾸고, 드로우 직전에 재질 표를 확정해 설정한다(묶는 순서와 무관).
  2. 조합 캐시와 수명: 샘플러 객체가 파괴되거나 설정이 바뀌면 해당 표를 무효화한다. 프레임 중 사용 중인 표는 GPU 완료 후 해제.
  3. 힙 상한(셰이더가 보는 샘플러 힙 2048개) 관리와 초과 시 진단.
  4. Vulkan·SDLGPU·Metal 백엔드가 같은 의미(슬롯별 독립 샘플러)를 이미 만족하는지 확인하고, 아니면 같은 단계에서 맞춘다(미확인).
- 완료 기준: 슬롯마다 다른 래핑(반복·클램프)과 필터(점·선형)를 준 검사 재질에서 각 슬롯이 자기 설정대로 샘플링된다(화면 확인 + 가능하면 GPU 읽기 검사). 묶는 순서를 바꿔도 결과가 같다.

### 7.9.1 G6b. 샘플러 노드 (결정: 별도 Sampler 노드 연결, 2026-12-06)

- 목적: 그래프 안에서 샘플러를 보고 고른다(블렌더 Interpolation·Extension, UE·Unity Sampler State). 같은 텍스처를 서로 다른 샘플러로 읽을 수 있게 한다.
- 결정: 새 핀 타입 대신 Object 핀(`ObjectType = ShaderSamplerObjectType`)을 쓴다. 셰이더 도메인에서 Object 핀은 이 타입만 허용한다(`GraphRegistry`). 연결 검사는 기존 `ObjectType` 일치 규칙을 쓴다.
- 구성: `Shader.Sampler`(상수 `filter`·`wrapU`·`wrapV`·`maxAnisotropy` → `sampler`), `TextureSample.sampler`(미연결이면 슬롯의 재질 샘플러 = 인스턴스에서 바꿀 수 있음).
- 레지스터: `s0`과 그래프가 쓰는 슬롯 k의 `s_k`는 그대로 두고, 연결된 Sampler 노드(같은 설정은 합침)에 남은 번호를 작은 것부터 준다. 넘치면 `GRAPH_ERROR_SHADER_SAMPLER_LIMIT`. Sampler 노드가 없는 그래프의 HLSL·바인딩은 바뀌지 않는다. 연결된 샘플은 `SampleGraphTexture{방식}{슬롯}S(graphNodeSamplerN, ...)`를 부른다.
- 런타임: 컴파일 결과 `MaterialSamplerDescriptor`(레지스터·`SamplerDesc`)를 `MaterialInterface::m_SamplerDescriptors`에 저장하고, `Bind`가 텍스처 뒤에 `RHI::BindMaterialSampler`로 묶는다. 인스턴스는 자기 픽셀 셰이더가 없으면 기반 재질 목록을 쓴다.
- 상태(2026-12-06): 구현 완료. 사용자가 빌드 후 에디터에서 확인(Point·Clamp 연결/해제, 서로 다른 샘플러 두 개, 저장 후 재시작 유지). 검사 `ShaderGraphCheck` G6b 블록. 미연결 `TextureSample.sampler`가 필수 입력 오류에 걸려 핀 공용 플래그 `GraphPin::Optional`을 추가했다. 노드 안 enum 목록은 캔버스 좌표로 뜨지 않도록 `ed::Suspend` 구간에서 화면 좌표로 연다. 에디터: enum 핀 콤보(샘플러 filter·wrap, TextureSample mode), 미연결 `sampler` 핀에 슬롯 샘플러 요약 표시.
- 제약: `BindMaterialSampler`는 DX12만 구현했다(SDLGPU 등은 `NotImplemented` → 슬롯 샘플러로 남음, 경고 없음). 재질 바인딩을 거치지 않고 텍스처를 직접 묶는 패스(`DeferredSceneRenderer`의 일부 그림자·알파 경로)는 Sampler 노드 설정을 쓰지 않는다. Sampler 노드 값의 인스턴스 재정의·매개변수화는 없다. 레지스터 계산이 노드 설정 기본값을 `GraphRegistry` 스키마와 별도로 들고 있다(`GraphSamplerDesc`).

### 7.10 G7. 테셀레이션 실험

- 범위: DX12만. 대상은 지형 또는 단일 불투명 재질. SDLGPU·Metal은 테셀레이션 없는 대체 경로(POM 또는 변위 없음)로 그린다. Vulkan은 백엔드 확인 후 결정.
- 작업:
  1. RHI: `ETopology`에 Patch(3 제어점), HS/DS 셰이더 로드, DX12 파이프라인 생성에 HS/DS 연결, 지원 여부를 기능 정보로 노출.
  2. 생성기: 그래프 VS를 VS → HS(거리·화면 크기 기반 분할 계수와 상한) → DS(`DisplacementOutput.displacement`를 `SampleLevel`로 평가해 법선 방향 이동)로 나눈 변형을 만든다.
  3. 패스 일치: G-Buffer·그림자·깊이·모션 벡터·피킹이 같은 DS를 쓴다.
  4. 균열 방지: UV 이음새·하드 엣지에서 변위 방향이 갈라지지 않도록 위치 기준 평균 법선을 정점 스트림에 두거나 이음새 정점의 변위를 맞춘다.
  5. 컬링: 변위 최대치만큼 경계 상자를 키운다.
  6. 레이트레이싱: BLAS는 변위 전 메시. 반사·RT 그림자 차이를 허용 범위로 기록하거나 별도 처리를 계획한다.
- 완료 기준: 같은 장면에서 `ParallaxUV` 대비 GPU 비용·화질 기록([RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md)), 모든 패스의 형상 일치, 균열 없음.
- 판단: [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md)의 M5(메시렛)·L1(가상 지오메트리)과 겹친다. 범용 그래프 기능으로 확정할지는 이 실험 결과로 다시 판단한다.

### 7.11 G8. G-Buffer 재설계 (별도 문서)

클리어코트·이방성·시트·서브서피스 색·Specular Level·엔진/클라이언트가 읽는 커스텀 출력은 모두 G-Buffer 빈 채널이 필요하다. `MaterialConstants` 48바이트 고정과 그래프 파라미터 버퍼 오프셋(2026-12-06 Specular Level 보류 기록)도 함께 다룬다. 착수 시 별도 설계 문서를 만든다.

- 설계 문서: [GBufferRedesignPlan.md](GBufferRedesignPlan.md). 2026-12-07 추천안으로 결정하고 0~3단계 코드 작성(미검증): 셰이딩 데이터 RT5(RGBA8, a = Specular Level, rgb = 모델별), `MaterialConstants` 64바이트(이전 오프셋 48 레이아웃은 그대로 기록), ClearCoat·Cloth 모델과 Subsurface 색, 그래프 핀 `specular`·`subsurfaceColor`·`clearCoat`·`clearCoatRoughness`·`sheenColor`. 이방성·커스텀 채널은 뒤로. 상세는 그 문서 7절.

### 7.12 범위 밖과 남은 확인

- 범위 밖: 볼륨 출력(블렌더 Volume), 런타임(클라이언트)에서 그래프를 컴파일하는 기능, 셰이더 노드의 실행 중 DLL 교체.
- 착수 전 확인: 플러그인이 에디터 레지스트리·셰이더 include 경로에 등록하는 실제 경로(G0), Vulkan·SDLGPU·Metal의 샘플러 바인딩 의미(G6), Vulkan 테셀레이션 지원 상태(G7).

### 7.13 재질 표현 확장 계획 (G9~G13, 2026-12-07 작성, 2026-12-08 사용자 확인 완료)

- 2026-12-08 사용자 확인(`Assets/Samples/ShaderGraphLab`): 빌드·전체 테스트 통과. G9 맑은·흐린 굴절(OIT 켠 상태 포함), G10 뷰 공간 법선·깊이 페이드, G11a 그래프 데칼, G11b 후처리 Warm, G12 이방성 하이라이트 방향, G13 프로젝트 모델 8(랩 툰) 통과. 확인 중 고친 것: 반투명·후처리 전용 노드 그래프를 다시 열면 거짓 컴파일 실패, 씬 뷰 예전 경로에 G9 피라미드 없음, OIT 합성이 알파 1 표면을 0.93으로 덮음(`ImplementationLog` 2026-12-08). OIT 반투명 판 겹침·G8 이후 기존 씬 화면도 통과(6차). 첫 실행에서 프로젝트 셰이더 컴파일이 조명 파이프라인 생성보다 늦어 DefaultLit로 보이는 제약을 확인했다(`.cso` 삭제 후 재시작). 패키징된 클라이언트에서도 G9·G10·G13이 에디터와 같게 나온다(7차, 머티리얼 다시 저장 후).

- 목적: 다양한 재질(차량 도장·천·피부·유리·액체·브러시드 메탈·스타일라이즈드)을 그래프로 만들 수 있게, 엔진만 할 수 있는 기능은 엔진이 제공하고 프로젝트마다 다른 것은 확장 지점으로 받는다.
- 담당 구분 기준([EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 3·7절): 클라이언트가 엔진 수정 없이 할 수 없고 여러 프로젝트가 공통으로 쓰면 **엔진 제공**, 할 수 없지만 프로젝트마다 형태가 다르면 **엔진은 확장 지점·내용은 클라이언트**, 엔진 기능의 조합으로 되면 **클라이언트**.
- 현재 근거(2026-12-07 코드 확인): 조명 패스는 `lightingPS` 하나가 셰이딩 모델을 고정 분기로 처리한다(클라이언트가 추가할 수 없음). `Subsurface`는 감싸기 조명과 투과 근사이고 산란 색이 `알베도 × (1, 0.55, 0.40)`로 고정이다. `glassPS` 굴절은 화면 UV를 법선 방향으로 `0.04 × (1 − 거칠기 × 0.5)`만큼 미는 근사이고 IOR·두께·흡수가 없다. 그래프 텍스처는 2D(`TextureSample`)만, 그래프 도메인은 `Surface`·`Terrain`만 있다. 표면 계산은 G0 노드 등록·G4a 커스텀 HLSL·G4c 서브그래프로 클라이언트가 이미 확장할 수 있다.

| 단계 | 내용 | 담당 | 선행 |
|---|---|---|---|
| **G8** | G-Buffer·재질 상수, Specular Level, ClearCoat·Cloth, Subsurface 색, 셰이딩 모델 번호 예약 | 엔진 | — ([GBufferRedesignPlan.md](GBufferRedesignPlan.md)). 2026-12-07 1~3단계 구현, 빌드·전체 테스트 통과(화면 비교 미검증) |
| **G9** | 반투명 재질: IOR·두께·흡수 색, 거칠기에 따른 흐린 굴절 | 엔진 | 없음(G8과 병행 가능). 2026-12-07 전 항목 코드 작성, 미검증(G9 절 진행 기록) |
| **G10** | 그래프 입력 노드와 텍스처 종류: 카메라·오브젝트 정보, 장면 깊이·깊이 페이드, 벡터 변환, 큐브·배열·3D 텍스처 | 엔진 | 없음. 2026-12-07 전 항목 코드 작성, 미검증(G10 절 진행 기록) |
| **G11** | 그래프 도메인: 데칼, 후처리 | 엔진 | G10(깊이 입력), 데칼은 G8 후 권장. 2026-12-07 데칼·후처리(효과 스택) 코드 작성, 미검증, 후처리 정식 UI 미착수 |
| **G12** | 이방성(Anisotropic 모델 6) | 엔진 | G8. 2026-12-07 RT5 16F안(B)으로 코드 작성, 미검증(G12 절 진행 기록) |
| **G13** | 셰이딩 모델 등록 확장 지점(툰·머리카락·눈 등 프로젝트 모델) | 엔진은 확장 지점, 모델은 클라이언트 | G8(번호 예약). 2026-12-07 A안(HLSL 훅)으로 코드 작성, 미검증(G13 절 진행 기록) |

권장 순서: G8 1~2단계 → G10(작고 효과가 큼) → G8 3단계 → G9 → G11 → G12 → G13. 각 단계는 7.0의 공통 완료 규칙(기존 그래프의 생성 HLSL 불변, `ShaderGraphCheck` 보강, 로캘 CSV)을 따른다.

#### G9. 반투명 재질

- 작업:
  1. 그래프 반투명 출력(`MaterialOutput`·`SurfaceOutput`)에 `ior`(기본 1.5), `thickness`(m, 기본 0 = 얇은 면), `absorptionColor`(기본 흰색) 핀. 반투명 생성기만 읽는다.
  2. 굴절 오프셋을 `(1 − 1/ior) × thickness`와 화면 투영으로 계산하고, 흡수는 Beer 법칙 `exp(−(1 − absorptionColor) × thickness × k)`로 장면 색에 곱한다. `glassPS`도 같은 함수(공용 hlsli)를 쓴다.
  3. 흐린 굴절: 반투명 패스 전 장면 색 복사본에 밉 체인을 만들고 거칠기로 밉을 고른다(렌더 파이프라인 작업).
- 완료 기준: 기본값(IOR 1.5·두께 0·흰 흡수)에서 지금 화면과 같다. 두께가 늘면 굴절·색이 짙어지고, 거칠기 0→1에서 굴절이 흐려진다. 반투명 패스 GPU 시간을 전후로 기록한다.
- 확인 필요: 장면 색 복사본의 현재 형식·밉 유무, OIT 경로와 굴절의 관계.
- 진행 기록(2026-12-07, 1~3번 코드 작성·미검증):
  - 확인 결과: 장면 색 복사본은 프로필 반투명 패스의 `<패스>_SceneColorCopy`(`R16G16B16A16_FLOAT`, 밉 1단, `prePassCopy`로 반투명 패스 직전 1회 복사)이고 `t0, space3`(slot 16)에 묶인다. OIT를 켜면 누적 패스가 같은 복사본·G-Buffer 입력을 받으므로 그래프 굴절은 두 경로에서 같은 배경을 읽는다(OIT는 가중 평균이라 겹친 투과 표면의 순서는 근사). 일반 경로의 다층 굴절 재복사(`Renderer::RefractsSceneColor`)는 셰이더 키 이름(glass·water·wave·ocean)으로만 켜지므로, 그래프 투과 표면 뒤의 다른 반투명은 굴절 배경에 없다(OIT는 재복사가 없다). RHI는 밉 단위 렌더 타깃(RTV)이 없지만 SRV는 전체 밉을 노출하고, Compute UAV는 밉 단위로 묶을 수 있다(`BindComputeStorageTexture(texture, slot, mip)`).
  - 1번: `MaterialOutput`·`SurfaceOutput`에 `ior`(1.5)·`thickness`(m, 0)·`absorptionColor`(흰색) 핀. ForwardTransparent 생성기만 읽으며 **`thickness`를 연결한 그래프만** 투과 코드를 만든다(연결 없는 그래프의 생성 HLSL 불변, `ior`·`absorptionColor`는 연결이 없으면 1.5·흰색).
  - 2번: `transmission.hlsli`의 `RefractedScreenUV`(굴절 광선 `refract(-V, N, 1/ior)`을 두께만큼 진행한 점을 `ViewProjection`으로 투영. ior 1·두께 0이면 오프셋 0, 전반사면 굴절 없음)와 `BeerTransmittance`(`exp(-(1 − c) × 두께 × 100)`, k = 100/m이라 `absorptionColor`는 1cm 기준 색). 투과 표면은 `lerp(굴절·흡수한 배경, 조명한 표면색, alpha)`를 알파 1로 내고, 알파 0 픽셀을 버리지 않는다. 화면 밖 굴절 UV는 원래 화면 UV로 되돌린다.
  - `glassPS`는 바꾸지 않았다: 두께 매개변수가 없어 공용 함수를 써도 기본값(두께 0)에서 굴절이 사라지므로 화면이 바뀐다. 손 셰이더 유리를 옮기려면 재질 매개변수 추가가 필요하다(후속).
  - 3번 방향 결정(사용자, A'안 "진짜 밉 체인"): 위 확인으로 RHI 변경 없이 기존 밉 단위 UAV를 쓴다. 장면 색 복사본 자체에 밉을 붙이면 한 리소스를 SRV(원본 밉)와 UAV(작은 밉)로 동시에 써야 해 서브리소스 단위 상태 추적이 필요하므로, 별도 피라미드 텍스처를 둔다.
  - 3번 구현: 프로필 반투명 패스마다 `<패스>_SceneColorMips`(장면 1/2 크기, 한 변 최소 8, `R16G16B16A16_FLOAT`, 밉 4단, Sampler·ComputeReadWrite, DX12·Compute 지원 시만). `RenderPassDesc::prePassCopyMipsRT`가 있으면 `Renderer`가 색 복사 직후(첫 복사·다층 굴절 재복사·OIT 누적 패스 모두) `sceneColorMipsCS`를 한 번 Dispatch해 밉 0~3(원본의 1/2~1/16)을 2×2 평균으로 만든다(그룹당 밉 0의 16×16, groupshared로 밉 2·3). 반투명 패스와 OIT 누적 패스는 피라미드를 `t18, space3`에 묶는다.
  - 생성 PS(`thickness` 연결 시만): `SampleSceneColorRough(uv, screenUV, roughness)` — `lod = saturate(roughness) × 밉 수`, 0~1은 원본과 피라미드 밉 0을 섞고 그 위는 피라미드를 3선형으로 읽는다. 거칠기는 `roughness` 핀(미연결이면 `gMaterial.roughness`). 피라미드가 없으면(null SRV, 밉 수 < 2) 원본만 쓴다.
  - 제약: 박스 필터 체인이라 HDRP 색 피라미드(가우시안)보다 거친 밉에서 블록이 보일 수 있다. 가장 흐린 단계는 1/16 해상도까지다. 피라미드 생성은 반투명 패스마다(OIT 켜면 누적 패스에서 한 번 더) 실행되며 투과 그래프가 없어도 돈다(비용 측정 필요). 셰이더 바이너리가 없으면 한 번 로그를 남기고 끈다.

#### G10. 그래프 입력 노드와 텍스처 종류

- 작업:
  1. 엔진 데이터가 이미 셰이더에 있는 노드(G0 라이브러리 노드로 추가): `CameraPosition`(`commonData.CameraPos`), `ObjectPosition`(인스턴스 `WorldMatrix`의 이동 성분). 픽셀 단계에서 인스턴스를 읽으려면 VS→PS 전달 값이 필요한지 확인한다.
  2. `TransformVector`(로컬·월드·뷰 사이 방향·위치 변환).
  3. `SceneDepth`·`DepthFade`: 반투명 생성기에서만 허용(불투명 G-Buffer 패스는 자기 깊이를 읽을 수 없다). 기존 `forwardParticlePS`·물 셰이더의 깊이 페이드 방식을 공용 함수로 옮겨 재사용한다.
  4. `ObjectBounds`: 인스턴스 데이터에 경계가 없다(`InstanceData` = `WorldMatrix`·`PickingData`·`CustomData`). 추가할지, 머티리얼 매개변수로 받을지 결정한다.
  5. 텍스처 종류: `TextureSampleCube`·`TextureSampleArray`·`TextureSample3D`. 컴파일러의 슬롯 선언·`CollectTextureDescriptors`, 머티리얼 텍스처 바인딩, RHI SRV 차원을 함께 바꾼다.
- 완료 기준: 각 노드의 생성 HLSL 검사, 큐브맵 반사·텍스처 배열 레이어 선택·3D 노이즈 예시 그래프의 화면 확인. 반투명이 아닌 도메인에서 `SceneDepth`는 컴파일 오류(로캘 메시지).
- 진행 기록(2026-12-07, 코드 작성·미검증):
  - 저장소 노드: `Shader.CameraPosition`(`commonData.CameraPos`), `Shader.TransformVector`(space 0 월드→뷰, 1 뷰→월드, `isPosition`이면 이동 포함. 로컬 공간은 인스턴스 행렬이 픽셀 단계에 없어 뺐다), `Shader.TextureSampleCube`(방향 미연결이면 카메라 반사 벡터), `Shader.TextureSample3D`(uvw 미연결이면 월드 위치).
  - 컴파일러 특수 노드: `Shader.ObjectPosition`은 정점 단계 전용(인스턴스 행렬 이동 성분, 픽셀·지형에서는 `GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY`). `Shader.SceneDepth`·`Shader.DepthFade`는 ForwardTransparent 픽셀 전용이며 패스 텍스처 G-Buffer 위치(`t4, space3`)를 읽는다(하늘 = 1e6 m). 기존 `forwardParticlePS`의 깊이 페이드 코드는 손 셰이더라 옮기지 않았다.
  - 텍스처 종류: `ShaderNodeDefinition::TextureType`으로 슬롯 선언 형식을 정한다. 큐브·3D·배열은 슬롯 1~7, 같은 슬롯에 다른 종류를 섞으면 `GRAPH_ERROR_SHADER_TEXTURE_SLOT_TYPE_CONFLICT`. 자산은 DDS(큐브·볼륨·DX10 헤더 2D 배열)로 읽는다.
  - `Shader.TextureSampleArray`(uv, layer): DDS 로더가 DX10 헤더의 큐브가 아닌 `arraySize > 1`을 `Texture2DArray`로 읽고, 텍스처 헤더 검사·D3D12 업로드(슬라이스별 전체 업로드, 부분 업로드 불가)·바인딩 SRV(`TEXTURE2DARRAY`)가 이를 받는다. 6장 배열이 큐브로 잘못 보이던 바인딩 판정도 고쳤다. Vulkan·SDLGPU 경로는 바꾸지 않았다(그래프 셰이더는 D3D12 전용).
  - `Shader.ObjectBounds`(4번 결정, 2026-12-07): 상용 엔진(Unreal 프리미티브 데이터, Unity `UnityPerDraw`)처럼 드로우 단위 데이터로 둔다. 렌더러가 정적 메시 드로우(CPU 인스턴스 `flushBatch`·GPU Driven)마다 메시 로컬 경계 32바이트를 `b0, space2`에 묶는다(스키닝 메시 제외). 출력 `localMin`·`localMax`·`localSize`는 정점·픽셀 모두, `worldCenter`·`worldExtents`(인스턴스 월드 행렬로 변환, 반크기는 `abs(3x3) × 로컬 반크기`)는 정점 전용. 지형(이 슬롯을 지형 상수로 씀)과 데칼(G11)은 `GRAPH_ERROR_SHADER_NODE_DOMAIN_UNSUPPORTED`. 인스턴스 데이터(96바이트)는 바꾸지 않았다.
  - 빈 큐브·3D·배열 슬롯에는 지금처럼 2D null SRV가 묶이며, 셰이더가 bound 플래그로 샘플을 건너뛰므로 읽지는 않는다.

#### G11. 그래프 도메인: 데칼·후처리

- 데칼: `EMaterialDomain::Decal`. 그래프가 `decalPS`의 RT0~2(알베도·법선·PBR과 각 블렌드 알파)를 만든다. 데칼 투영 UV·페이드·법선 사전 복사본은 엔진 공용 코드로 두고 그래프는 표면 값만 낸다. RT5 셰이딩 데이터는 쓰지 않는다(G8 결정).
- 후처리: 렌더 파이프라인 프로필의 후처리 패스에서 그래프 PS를 쓴다. 입력은 장면 색·깊이·G-Buffer(읽기 전용)이다. → 2026-12-07 결정으로 `PostProcessPipeline` 효과 스택에 넣는다(아래 G11b 진행 기록).
- 완료 기준: 그래프 데칼이 기존 데칼과 같은 블렌드·페이드 동작, 후처리 그래프가 프로필에 넣고 빼는 것으로 켜고 꺼진다.
- 진행 기록(2026-12-07, G11a 데칼 코드 작성·미검증):
  - `EMaterialDomain::Decal`(저장값 2). `DecalComponent::Material`(ALLOW_MISSING)에 데칼 도메인 머티리얼을 넣으면 데칼 패스가 같은 `decalVS`·블렌드(RGB 쓰기, 안쪽 면)로 머티리얼의 Geometry 픽셀 셰이더를 쓴다. 도메인이 다르거나 셰이더가 없으면 기존 텍스처 경로로 그린다. 컴포넌트의 색 틴트·불투명도·수명 페이드는 계속 곱하고, 텍스처·법선·표면 값은 쓰지 않는다.
  - 투영·페이드·접선 틀은 `decalProjection.hlsli`(`ProjectDecalPixel`, `DecalTangentToWorld`)로 옮겨 `decalPS`와 생성 PS가 같이 쓴다(`decalPS` 결과 불변이 목표).
  - `ShaderGraphCompiler::GenerateDecalMaterialHlsl`: MaterialOutput·SurfaceOutput의 `baseColor`(a = 불투명도), `normal`(데칼 접선 공간), `roughness`·`metallic`·`cavity`, `opacityMask`. 연결한 출력의 타깃만 섞는다(RT0 색, RT1 법선, RT2 PBR. 연결이 없으면 알파 0). 그래프의 TexCoord0·1은 데칼 UV, WorldPosition·법선은 G-Buffer 표면이다. 인스턴스 값(InstanceCustomData·ObjectBounds)과 정점 전용·반투명 전용 노드는 오류다. 에미시브·RT5는 쓰지 않는다.
  - 에디터: 데칼 도메인은 지형처럼 엔진 정점 셰이더(`decalVS`)를 쓰고 Geometry 패스만 허용한다. 출력 미리보기는 끈다. 메시에 붙은 데칼 머티리얼은 `Renderer::PrepareMeshPipelineDesc`가 거부해 그리지 않는다.
  - 제약: 그래프 텍스처 샘플은 데칼 텍스처 경로의 기울기 자르기(`MAX_UV_GRADIENT`)를 받지 않아 깊이가 끊기는 가장자리에서 밉이 튈 수 있다. 머티리얼 미리보기 구는 데칼을 그리지 않는다.
- 진행 기록(2026-12-07, G11b 후처리 코드 작성·미검증):
  - 방향 결정(사용자, B안): 렌더 파이프라인 프로필의 후처리 패스(프로필 UI 없음, "종류당 한 패스", ScenePostProcess가 마지막) 대신 기존 `PostProcessPipeline` 효과 스택에 `PostProcessMaterialEffect`로 넣는다. 완료 기준의 "프로필에 넣고 빼기"는 "스택에 넣고 빼기·켜고 끄기"로 바꿔 읽는다.
  - `EMaterialDomain::PostProcess`(저장값 3). 주 패스는 PostProcess여야 하며, 다른 도메인의 PostProcess 패스는 그래프로 만들지 않는다(`MaterialEditor.PostProcessNeedsPass`). 정점 셰이더는 엔진 `FullscreenQuadVS`. 메시에 붙으면 `Renderer::PrepareMeshPipelineDesc`가 거부한다.
  - `ShaderGraphCompiler::GeneratePostProcessMaterialHlsl`: 출력 = `ColorOutput.color` 또는 `MaterialOutput.baseColor`의 rgb(음수는 0, a = 1). 연결이 없으면 장면 색 그대로. 입력은 장면 색(`t0, space3`), G-Buffer 위치(`t1`)·법선(`t2, space3`)으로 채운 `WorldPosition`·`Normal`, 화면 UV(`TexCoord0·1`). `SceneColor`·`ScreenUV`·`SceneDepth`를 쓸 수 있고, 인스턴스 값(InstanceCustomData·ObjectBounds)·정점 전용·`DepthFade`(그릴 표면이 없다)는 오류다. 장면 색·깊이 HLSL 헬퍼는 반투명 생성기와 `SceneSamplingHlsl`로 공유한다.
  - 실행: 그래프 후처리 머티리얼 효과는 `WritesHdr()`(톤매핑 전 HDR 타깃 R16G16B16A16)이고, 재질 상수·텍스처를 `MaterialInterface::Bind(2)`로 묶는다(기존 손 셰이더 머티리얼 효과의 원시 매개변수 버퍼 경로는 그대로). 장면 입력이 없는 프레임은 위치·법선에 null SRV를 묶어 하늘(0)로 읽는다. 에디터가 그래프를 다시 컴파일해 PS가 바뀌면 다음 제출에서 파이프라인을 다시 만든다.
  - 스택: `PostProcessPipeline::AddMaterialEffect`(톤매핑 앞에 켜서 삽입, 같은 머티리얼 중복·다른 도메인 거부), `RemoveEffect`(추가한 머티리얼 효과만), `IsMaterialEffect`. 효과 이름 = `Material:` + 머티리얼 경로. 프리셋(`WriteArchive`)에 `Material` 경로를 남기고 `ReadArchive`가 다시 만들며, 프리셋에 없는 머티리얼 효과는 지운다. `CopySettingsFrom`도 머티리얼 효과를 맞춘다. 순서·켜기·매개변수는 내장 효과와 같은 경로로 저장된다.
  - 임시 최소 UI: 후처리 패널 효과 목록에 콘텐츠 브라우저의 후처리 도메인 머티리얼을 끌어 놓으면 추가, 인스펙터의 `제거`(Danger) 버튼으로 삭제.
  - 제약: 그래프 후처리는 톤매핑 앞(HDR) 한 위치만 지원한다. 톤매핑 뒤(LDR)·FXAA 뒤에 두면 HDR 타깃에 쓰므로 톤매핑 상태가 꺼져 FXAA가 빠진다. 장면 깊이는 G-Buffer 위치 기반이라 반투명·파티클은 깊이에 없다. 머티리얼 미리보기 구는 그리지 않는다.
  - 정식 UI 계획(후속 작업, 미착수):
    1. 효과 목록 하단에 `[+ 머티리얼 효과]` 버튼과 `AssetPathPicker`(후처리 도메인 머티리얼만 `Accepts`) 팝업을 둔다. 끌어 놓기는 유지하되 목록 전체에 드롭 강조 테두리를 그린다(19절 패턴).
    2. 목록 행: 머티리얼 효과는 이름 열에 머티리얼 아이콘과 파일 이름(전체 경로는 툴팁), 우클릭 컨텍스트 메뉴에 `머티리얼 열기`(더블클릭과 같음)·`제거`·`복제`. 제거는 단축키 `Delete`를 ShortcutManager 액션(문맥: 후처리 패널)으로 등록한다.
    3. 삽입 위치: 효과마다 `톤매핑 전(HDR)`·`톤매핑 후(LDR)` 위치 속성을 두고, LDR이면 R8 파이프라인·FXAA 전으로 실행한다. 지금은 순서로만 정해져 톤매핑 뒤로 옮기면 FXAA가 빠지는 문제가 있다(위 제약). `PostProcessMaterialEffect::WritesHdr`가 위치 속성을 읽도록 바꾸고 아카이브에 저장한다.
    4. 매개변수: 그래프 머티리얼의 노출 매개변수를 인스펙터 행으로 그린다(지금도 `GetParameters` 경로로 보이지만, 텍스처 매개변수와 매개변수 그룹·정렬 메타데이터는 안 보인다). 머티리얼 자산 값과 스택 효과 값이 같은 객체를 공유하므로, 효과별 값을 원하면 머티리얼 인스턴스를 만들어 넣는다.
    5. 누락 머티리얼: 프리셋 경로가 없으면 지금은 건너뛰어 다음 저장 때 사라진다. 정식 UI에서는 빨간 "없음" 행으로 남기고 경로 재지정을 받는다.
    6. 검증: `EditorUXTestGuidelines.md`의 정적·헤드리스·실환경 항목(추가·제거·순서·저장·되살리기, 중복·다른 도메인 드롭 경고)을 만든다.

#### G12. 이방성과 법선 재배치

> 2026-12-07 사용자 결정: 아래 원안(팔면체 법선) 대신 **B안 — `_Normal`은 그대로, RT5 `_ShadingData`를 RGBA8 → RGBA16F**로 진행했다. 원안은 법선 읽는 곳 약 20곳 수정과 겹치는 데칼 법선 블렌드 손실이 있고, B안은 +4바이트/픽셀(40→44, 1920×1080 약 8.3MB)만 든다. 아래 원안은 기록으로 남긴다.

- (원안) `_Normal`을 팔면체 법선(RG) + 법선 둘레 접선 회전각(B, 16비트) + 셰이딩 데이터(A)로 바꾸고, 이방성 세기는 `_ShadingData`에 둔다(Anisotropic 모델).
- 법선을 읽는 셰이더(AO·RT 그림자 2·RT 반사·외곽선·조명)를 공용 디코드 함수로 바꾼다. 데칼의 법선 알파 블렌드는 팔면체 값을 직접 섞을 수 없으므로 디코드→블렌드→인코드로 바꾼다.
- 완료 기준: 이방성 없는 재질의 화면 불변(법선 정밀도 비교), 브러시드 메탈 비교 장면, 데칼 법선 블렌드 결과 불변.

**G12 진행 기록 (2026-12-07, B안, 코드 작성·미검증)**

- 형식: RT5 `R16G16B16A16_FLOAT`(`DeferredProfilePasses.cpp`, 에디터 `ViewportDeferredPipeline.cpp`). RGBA8이 저장 때 하던 0~1 고정은 `lightingPS`가 읽을 때 한다(이방성 r만 부호 유지). RT5를 읽는 곳은 `lightingPS`뿐이다.
- 모델: `EShadingModel::Anisotropic = 6` / `SHADING_MODEL_ANISOTROPIC`. RT5 r = 세기(-1~1, 양수면 접선 방향으로 하이라이트가 늘어남), g = 접선 회전각(바퀴 수 0~1), b = 0, a = Specular Level.
- 회전각: `anisotropy.hlsli`의 `BuildNormalBasis`(법선만으로 정하는 정규직교 틀, Duff 2017)에 대한 각. G-Buffer에 접선을 따로 두지 않는다. 16F 0~1의 간격은 최대 2^-11바퀴(약 0.18°)다.
- 조명: `CalcLight`에 기본값 인수 `anisotropy`·`anisotropyTangent` 추가, 0이 아니면 분포만 이방성 GGX(Burley 2012, α_t = α(1+k), α_b = α(1-k)). 가시성은 등방 Smith를 그대로 쓴다(근사). 환경광은 굽은 법선(Filament)으로 반사 방향을 바꾼다(`specularNormal`, 프리필터·하늘 반구 세 곳). 다른 모델은 세기 0이라 `specularNormal == normal`이다.
- 쓰는 쪽: `gbufferPS`는 메시 접선, 생성기는 `anisotropyDirection` 핀(접선 공간, 미연결이면 메시 접선)을 `EncodeAnisotropyAngle`로 RT5 g에 쓴다. 재질 매개변수 `Anisotropy`(기본 0). 그래프 `MaterialOutput`·`SurfaceOutput`에 `anisotropy`·`anisotropyDirection` 핀.
- 검사: `ShaderGraphCheck`(미연결·연결 핀 생성 HLSL), `MaterialFeatureFlagsCheck`(모델 6 번호 일치).
- 제약: 툰·스프라이트·지형·데칼은 모델 6을 쓰지 않는다. RT 반사 히트 셰이딩·프로브 GI·반투명은 이방성을 모른다(등방으로 그림). 접선이 없는 메시는 회전각 0(법선 기준 틀의 t축)이 된다.
- 보완(2026-12-07, G13 작업 중): 재질 에디터 셰이딩 모델 콤보에 Anisotropic이 빠져 있어 추가했다.
- 미검증: 빌드·테스트, 브러시드 메탈 비교 장면, 이방성 없는 장면 화면 불변(RT5 16F로 Specular Level 0.5가 RGBA8의 0.502 대신 정확히 0.5가 되어 F0가 0.4% 낮아진다), GPU 시간·메모리 전후.

#### G13. 셰이딩 모델 등록 확장 지점

- 목표: 플러그인·프로젝트가 엔진 소스 수정 없이 셰이딩 모델(번호 8~15)과 조명 함수 HLSL을 등록한다. 툰 변형(MToon류)·머리카락·눈·잎 투과는 이 경로로 만든다.
- 구성(안): 등록 정보 = 번호·이름 키·직접광 함수·환경광 함수 HLSL include. 조명 셰이더를 등록된 모델 분기로 다시 생성·컴파일한다. `_ShadingData` rgb의 해석은 모델이 정한다.
- 제약: 반투명·레이트레이싱 반사 히트 셰이딩은 등록 모델을 모르면 DefaultLit로 그린다(차이를 문서화). 셰이더 재생성 시점(빌드·에디터 시작)과 플러그인 해제 시 처리가 필요하다.
- 착수 조건: G8 완료와 실제 프로젝트 모델 요구(예: 아바타 툰·머리카락). 그전에는 G8의 번호 예약만 한다.

**G13 진행 기록 (2026-12-07, A안, 코드 작성·미검증)**

- 결정(사용자): 위 "구성(안)"의 C++ 등록 + 조명 셰이더 런타임 생성(B안) 대신 **HLSL 훅(A안)**. B안은 패키징된 클라이언트에도 런타임 dxc·컴파일 캐시가 필요하고 플러그인 로드·해제 시 재생성이 필요하다. A안은 기존 프로젝트 셰이더 컴파일(에디터 시작 시 `Project://Shader/hlsl` → `Project://Shader/bin`)과 `.cso` 패키징을 그대로 쓴다. 실제 프로젝트 모델 요구는 아직 없다(착수 조건 미충족을 알고 진행).
- 프로젝트가 만드는 파일:
  ```hlsl
  // Project://Shader/hlsl/projectLightingPS.hlsl
  #define BAM_PROJECT_SHADING_MODELS "projectShadingModels.hlsli"
  #include "lightingPS.hlsl"

  // Project://Shader/hlsl/projectShadingModels.hlsli (번호 8~15만 호출된다)
  float3 ProjectDirectLight(uint model, ProjectShadingInput s, Light light, float shadowFactor);
  void ProjectAmbientLight(uint model, ProjectShadingInput s, inout float3 diffuseIBL, inout float3 specularIBL);
  ```
  예시: 엔진 `shadingModelExample.hlsli`(모델 8 = 감싸는 확산광). 엔진 빌드가 `shadingModelExamplePS.hlsl`로 훅을 컴파일 검사한다(패키징 제외).
- `lightingPS`: 매크로가 있을 때만 `ProjectShadingInput`(위치·법선·시선·알베도·거칠기·금속성·F0·RT5 원본·픽셀 위치)을 채우고, 직접광 분기와 환경광(ClearCoat 처리 뒤, 그림자 바닥값·프로브 GI·RT 반사 앞)에서 프로젝트 함수를 부른다. 매크로가 없으면 8~15는 지금처럼 DefaultLit다. `SHADING_MODEL_PROJECT_FIRST = 8`.
- 엔진: `GetLightingPixelShader()`(`DeferredProfileShaders`)가 `Project://Shader/bin/<dxil|spirv|wgsl>/projectLightingPS.*`가 있으면 그것을(키 = 핫 리로드와 같은 `Project://Shader/hlsl/projectLightingPS.hlsl`), 없으면 `LightingPS`를 준다. `DeferredSceneRenderer`·`ThumbnailRenderer`가 쓴다.
- 재질: `EShadingModel::Project8`~`Project15`, 플래그 기록 범위를 15까지. 재질 상수 `shadingParams` 기본값은 0이고 해석은 모델이 정한다. 재질 에디터 셰이딩 모델 콤보에 Anisotropic(G12 누락 보완)과 "프로젝트 모델 8~15"를 추가했다(7은 고를 수 없음). 로캘 `MaterialEditor.ShadingAnisotropic`·`ShadingProject`.
- 검사: `MaterialFeatureFlagsCheck`(`SHADING_MODEL_PROJECT_FIRST` ↔ `Project8`), 빌드 시 `shadingModelExamplePS` 컴파일.
- 제약:
  - 모델 이름은 "프로젝트 모델 N"으로만 보인다(이름 등록 없음).
  - 반투명·RT 반사 히트·프로브 GI는 프로젝트 모델을 모른다(DefaultLit).
  - 그래프 생성기의 RT5 rgb는 프로젝트 모델이면 재질 상수(`gMaterial.shadingParams`)를 그대로 쓴다. 모델별 그래프 핀은 없다.
  - 재시작 없이 반영(2026-12-08 수정): 쓰고 있는 프로젝트 조명 셰이더를 고치면 핫 리로드의 `Shader::UpdateBytecode`가 파이프라인을 다시 만든다. 실행 중에 처음 만들거나 시작 시 컴파일(`CompileStaleProjectShaders`)이 조명 파이프라인보다 늦은 경우는 `InvalidateLightingPixelShader()`가 세대 값을 올리고, `DeferredSceneRenderer::SubmitLightingPass`가 값이 바뀌면 PS를 다시 골라 파이프라인을 만든다(실패하면 이전 것 유지). 이전 제약: `.cso`가 없는 첫 실행은 `LightingPS`(2026-12-08 사용자 확인). 남은 제약: 프로젝트 셰이더 파일을 지워도 실행 중에는 `LightingPS`로 돌아가지 않는다. 썸네일 렌더러는 시작 때 고른 PS를 계속 쓴다.
  - `lightingPS` 내부 함수(`CalcLight`, `GetLightIncidence` 등)를 프로젝트가 직접 부를 수 있지만 안정된 API로 보장하지 않는다.
- 재질 매개변수 `ShadingParams`(float3): 프로젝트 모델(8~15)이면 RT5 rgb에 그대로 쓴다(2026-12-07 랩 작업 중 추가. 없으면 프로젝트 모델 재질이 RT5 값을 정할 방법이 없었다).
- 확인 랩: `Assets/Samples/ShaderGraphLab`(G9~G13, 생성 스크립트 `Tools/Scripts/generate_shader_graph_lab.py`, 확인 절차는 랩의 `README.md`).
- 2026-12-08 확인 완료(7.13 머리 참고). 툰처럼 밝기를 끊는 모델은 RT 그림자의 shadow terminator가 삼각형 계단으로 드러나며 그림자 바이어스로는 없어지지 않는다. 랩 예제는 경계 근처(N·L < 0.3)에서 그림자를 무시한다(사용자 확인). 사용법은 [사용자 가이드](../../UserGuide/MaterialEditor.md#81-프로젝트-셰이딩-모델815).
- 미검증: 빌드(예시 셰이더 포함)·테스트, 프로젝트 조명 셰이더가 있을 때 에디터·패키징된 클라이언트에서 모델 8 렌더링, 패키징에 `projectLightingPS.cso` 포함 여부.

#### 클라이언트(프로젝트) 범위와 엔진 예시

- 클라이언트: 개별 재질(차량 도장·벨벳·피부 프리셋·젖은 자국·녹), 재질 라이브러리(서브그래프 묶음), 프로젝트 노드(G0), 커스텀 채널을 읽는 게임 전용 렌더 패스(G8 3.3), 등록 셰이딩 모델(G13).
- 엔진: 위 재질을 내장하지 않는다. 각 단계 완료 검증용 예시 재질만 엔진 예제로 둔다(G8: 도장·천·피부, G9: 색유리·액체, G10: 큐브맵 반사, G11: 데칼, G12: 브러시드 메탈).
