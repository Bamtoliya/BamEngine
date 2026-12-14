# 식생 표현 방식 비교와 분기 (2026-12-14)

잔디·식생을 어떤 표현으로 그릴지 비교하고, 잔디 카드 품질 작업(Q1~Q3)의 계약과 다음 분기 선택지를 기록한다. 설계 근거와 대안은 Notion `BamEngine | 37 · Foliage Rendering Strategy`에, 이 문서는 구현 계약과 상태를 기준으로 한다. 배치·거리 솎기·식생 타입의 기본 구조는 [LandscapeFoliageRestructurePlan.md](LandscapeFoliageRestructurePlan.md)를 따른다.

**상태: A안 확정(사용자, 2026-12-14).** 아래 6절. 실행 순서와 뿌리 색의 ColorBake 전환은 [WorldEnvironmentQualityPlan.md](WorldEnvironmentQualityPlan.md)를 따른다.

## 1. 표현 방식 비교

| 방식 | 구성 | 장점 | 한계 |
| --- | --- | --- | --- |
| 블레이드(가닥) 지오메트리 | 잎 한 가닥을 삼각형 3~15개의 리본으로 만든다. 보통 GPU에서 절차 생성한다. | 알파 테스트가 없어 계단·오버드로가 적고 가닥별로 휘어짐을 줄 수 있다. | 가닥 수가 매우 많아야 한다. 이 엔진에는 없다. |
| 클럼프 메쉬 | 덤불 하나를 잎 수십 장의 모델로 만들고 알파 텍스처를 입힌다. 스캔 에셋이 이 형태다. | 근거리 사실감이 가장 높다. | 정점 수백~수천, LOD와 에셋 필요. |
| 카드 | 쿼드 2~3장에 텍스처 한 장을 붙인다. | 정점 4~16개로 싸다. 중거리 담당. | 퀄리티가 텍스처와 알파 처리에 달렸다. |
| 지형 셰이딩 | 메쉬 없이 지형 색과 노멀에 잔디 색을 섞는다(필요하면 빌보드). | 비용이 거의 없다. | 근거리에서는 쓸 수 없다. |

업계는 보통 한 방식만 쓰지 않고 거리별로 섞는다(근거리 클럼프·가닥, 중거리 카드, 원거리 지형 셰이딩). 공통 기법은 인스턴싱과 GPU 컬링, 거리 솎기, 뿌리 지형 색 맞춤, 알파 커버리지 보존 밉·alpha-to-coverage·TAA, 법선 상향 편향, 역광 투과, 뿌리 AO, 바람이다. 게임별 구현(Ghost of Tsushima, Zelda BotW, Unreal Landscape Grass, Unity Terrain Detail)은 일반 지식에 의존한 설명이며 이번에 출처를 다시 확인하지 않았다.

## 2. 엔진 현황 (2026-12-14)

있는 것: 카드 프리셋(CrossQuad, Star3Plane, BentCluster), 식생 타입의 모델 변형(LOD·원본 LOD2 카드·빌보드), 카메라 반경 밀도, 거리 솎기(카드·모델), GPU 컬링, 뿌리 지형 색·높이 AO·역광 투과(카드 한정).

없는 것: 블레이드 지오메트리, 알파 커버리지 보존 밉·alpha-to-coverage, 카드의 아틀라스 UV 지정, 모델 잔디에 대한 뿌리 색·AO·투과, 클럼프에서 카드로 이어지는 중거리 전환.

## 3. 구현 계약

### 3.1 텍스처 평균색
- `.bamtex`의 `Texture` 객체에 선택 필드 `AverageColor`(f32 4개, 선형 RGBA)를 둔다. 필드가 없는 기존 파일도 읽힌다. 형식 버전은 1을 유지한다. 길이가 4가 아니면 `Texture.AverageColor` InvalidValue로 읽기를 거부한다.
- 값은 임포트 시 `DirectXTexCompressor::GetRawCompressedData`가 결과(DDC 캐시 적중 포함)의 가장 작은 밉을 풀어 계산하고 `TextureCompressionResult::AverageColor`로 돌려준다. 에디터 `TextureImporter`와 `BamAssetWorker`가 `Texture::SetAverageColor`로 저장한다. 풀 수 없는 형식은 필드를 쓰지 않는다.
- 소비: `TerrainSystem`의 `GetFoliageTerrainLayerColor`가 평균색을 먼저 쓰고, 없으면 RGBA8/BGRA8 직접 샘플, 그다음 `DefaultLayerTints`로 물러난다. 기존 지형 알베도는 다시 임포트해야 평균색이 생긴다.
- `Texture` 멤버가 늘었으므로 Slime 모듈 DLL을 다시 빌드해야 한다.

### 3.2 잔디 카드 뿌리 셰이딩 (`foliageCard.hlsli`)
- `BlendGrassCardRoot(grassRoot, height, albedo, normal, ao)`: 카드 높이 `height`(UV.y, 0이 뿌리)가 0.35 미만이면 지형 색에 카드/지형 휘도 비(0.5~1.5 제한)를 곱한 색으로 섞어 줄기 명암을 남긴다. 법선은 인스턴스 상향 벡터 쪽으로 절반만 꺾는다. AO는 높이 0.6까지 0.35→1로 올라가며 환경광에만 곱해진다(`lightingPS`의 `ambientOcclusion`). 상수는 화면 확인 전 시작값이다.
- 호출부: `gbufferPS.hlsl`, Shader Graph 생성 코드(`ShaderGraphCompiler.cpp`). `ShaderGraphCheck`가 호출 문자열을 검사한다.

### 3.3 잔디 역광 투과
- G-Buffer 메시 플래그 `FLAG_FOLIAGE_TRANSMISSION`(0x100, `shading_flags.hlsli`)을 `GrassRoot.w > 0`인 카드가 켠다. `_Normal`이 R16G16B16A16_FLOAT라 정수로 보존된다.
- `lightingPS.hlsl`의 DefaultLit 경로가 방향광에 한해 `CalcFoliageTransmission`(N·L < 0 면, 알베도/π × 0.6, 시선이 빛과 마주할수록 강함)을 더한다. 등진 면은 자기 카드가 섀도맵에서 가려 0이 되므로 캐스케이드 그림자를 −법선으로 다시 읽어 다른 물체의 그림자만 적용하고 구름 그림자도 곱한다. 점·스폿광과 레이트레이싱 그림자는 투과하지 않는다. 모델 잔디(`GrassRoot.w == 0`)는 대상이 아니다.

### 3.4 모델 식생 거리 솎기
- 카드와 같은 규칙(`keep = max(D/d, 0.1)`, 인스턴스 중심 해시, 생존자 1/√keep 확대, 페이드 `clamp(5r/keep − 4)`)을 모델 식생의 모든 부품과 빌보드에 적용한다. 단일 메시 나무는 제외한다.
- 확대 기준은 부품 원점이 아니라 인스턴스 뿌리다(축 열 × s, 이동 = root + (t − root)·s). CPU `AppendFoliageCpuDraws`와 GPU `foliageCullCS`가 같은 식을 쓴다. `TerrainDataCheck`가 오프셋이 있는 부품으로 검사한다.

### 3.5 모델 잔디 셰이딩 (A2, 2026-12-14 작성·사용자 빌드 전)
- 식생 레이어와 `FoliageTypeSettings`의 `UseGrassShading`(모델 레이어에서만 편집)을 켜면 모델 식생도 잔디 경로를 쓴다: 뿌리 색(`pickingData.w`), 뿌리 AO, 역광 투과, 뒷면 법선 보정, 잔디 바람. `EnableTreeWind`나 `UseSphericalCanopyNormals`가 켜져 있으면 무시한다(`IsFoliageModelGrass`). 렌더 전용 설정이라 `ComputeFoliageModelStateHash`만 바뀐다.
- 높이: 모델 UV는 아틀라스라 쓸 수 없어 `BuildFoliageModelDrawSources`가 부품 LOD 메시마다 `shape[lod] = (최소 Y, 1/높이)`를 넣는다. CPU(`FoliageRenderData.cpp`)와 GPU(`GpuDrivenGeometry`·`foliageCullCS`)가 `shape.y > 0`이면 인스턴스 `CustomData`로 넘기고, 셰이더 `GrassHeight`가 로컬 Y를 정규화한다. 카드는 `CustomData`가 0이라 UV.y(G-Buffer)와 로컬 Y(바람)를 그대로 쓴다. `gbufferVS`·`gbufferSkinningVS`·`gbufferPS`에 `CardHeight : TEXCOORD10`을 추가했다(Shader Graph VS는 원래 있었다).
- 식생 인스턴스의 `CustomData`는 엔진 데이터이므로 `GetInstanceMaterialCustomData`가 `PickingData.w != 0`이면 0을 돌려준다(이전에는 나무만 막았다. 카드의 값은 원래 0이라 동작이 같다).
- 한계: 높이는 부품 단위로 정규화한다. 여러 부품으로 된 덤불은 부품마다 기준이 따로다. 구조체 멤버가 늘어 Slime 모듈 DLL을 다시 빌드해야 한다.

### 3.6 덤불별 색 변화 (A3, 2026-12-14 작성·사용자 빌드 전)
- 잔디(`GrassRoot.w > 0`: 카드와 잔디 셰이딩 모델)의 VS가 인스턴스 원점을 해시해 `GrassVariation : TEXCOORD11`(nointerpolation, 0~1)로 넘긴다(`GrassClumpVariation`). CPU·인스턴스 데이터는 바꾸지 않는다. 스킨드 VS는 0을 쓴다.
- PS의 `ApplyGrassClumpVariation`이 뿌리 블렌드 전에 잎 전체 알베도에 적용한다: 해시 상위 35% 덤불을 최대 `ClumpDryness`만큼 뿌리 지면색(ColorBake)의 명암 보존 색으로 기울이고(마른 덤불), 밝기를 `1 ± ClumpBrightnessVariation`배로 흔든다. 호출부: `gbufferPS.hlsl`, Shader Graph 생성 코드(`ShaderGraphCheck`가 검사).
- 설정(2026-12-14 추가): 식생 레이어·`FoliageTypeSettings`의 `ClumpDryness`(0~1, 기본 0.35)와 `ClumpBrightnessVariation`(0~0.5, 기본 0.13). `GetGrassClumpVariation`이 범위·유한성을 맞춘 값을 인스턴스 `CustomData.zw`로 넘긴다(카드는 `TerrainSystem`이 인스턴스에, 모델 잔디는 `shape.zw`에). VS의 `BuildGrassClumpVariation`이 (해시, 마른 정도, 밝기 폭)을 `GrassVariation`(float3)으로 PS에 넘긴다. 렌더 전용이라 `ComputeFoliageModelStateHash`만 바뀐다.
- 한계: 해시는 부품 원점 기준이라 여러 부품 덤불은 부품마다 값이 다르고, 거리 솎기로 커지는 부품은 원점이 움직여 값이 바뀔 수 있다(단일 부품·카드는 해당 없음).

### 3.7 근거리 모델·중거리 카드 교체 (A4 A안, 2026-12-14 사용자 빌드·디더 교체 확인)
- 카드 레이어(`CardPreset != None`, 모델 없음)와 `FoliageTypeSettings`에 `StartDistance`(m, 기본 0)를 추가했다. `TerrainSystem`이 카드 소스에 `minDistance = StartDistance`, `billboardFadeInEnd = StartDistance + FadeDistance`(둘 다 최종 페이드 시작 `range.y` 이하로 자름)를 넣는다. 카드는 그 구간에서 기존 빌보드 페이드인 경로(CPU `SelectFoliageLods`, GPU `foliageCullCS`)로 디더링하며 나타난다. 0이면 동작이 같다.
- `IsFoliageFadeConfigurationValid`의 페이드인 조건에서 `mode[0] == -4`(빌보드) 제한을 없앴다. 단일 LOD 소스만 허용하는 조건은 유지한다.
- 교체 설정: 모델 레이어의 `CullDistance = 카드 StartDistance + FadeDistance`, 두 레이어의 `FadeDistance`를 같게 둔다. 그러면 모델의 페이드아웃과 카드의 페이드인이 같은 구간에서 서로 보완하는 디더 임계값을 쓴다. 두 레이어는 따로 배치되므로 같은 위치를 교체하는 것이 아니라 밀도가 이어지는 것이다.
- 한계: 카드 그림자도 `StartDistance` 안쪽에서는 그리지 않는다(근거리는 모델 그림자가 맡는다). 거리 기준은 인스턴스 중심이다.

## 4. 에셋 `grass_medium_01_4k` 분석 (Poly Haven 계열 클럼프 모델)

- 메쉬 변형 17개(tiny·small·mid·large·tall). 높이 5~32cm, 정점 30~7044개. 임포터가 LOD1·LOD2를 자동 생성했다. 텍스처 한 장(4K, BC7)에 잎을 펼친 UV 아틀라스가 들어 있고 알파는 디퓨즈에 합쳐져 있다(평균 알파 0.14). 노멀은 GL·DX 둘 다, 러프니스·AO·ARM·마른 잎 디퓨즈가 있다. 베이스 머티리얼은 `GrassMasked`, AlphaCutoff 0.1.
- 카드 프리셋은 텍스처 한 장 전체를 붙이므로 이 아틀라스를 카드로 쓸 수 없다. 식생 타입의 모델 변형으로 등록해야 한다.
- **결함과 수정(A1, 2026-12-14):** 원본 glTF가 17개 노드를 X축으로 −2.4~3.0m 간격으로 늘어놓아, 변형 루트를 고르면 덤불이 배치 지점에서 최대 3m 떨어져 그려졌다. 이제 `Model::BuildRenderParts(parts, root)`가 루트 노드의 모델 공간 위치를 각 파트에서 뺀다(회전·스케일·자식 상대 위치는 유지, 배치 회전은 그 뒤에 곱한다). 루트를 지정하지 않으면 동작이 같다. 검증: `ResourceHandleCheck`의 변형 기대값을 원점 기준으로 바꾸고, 회전·기울임이 있는 루트에서 위치만 0이 되는지 검사한다. 사용자 빌드·CTest·화면 확인 전.
- AlphaCutoff 0.1은 잎 주변 반투명 영역까지 그릴 수 있어 0.3~0.5부터 시험한다. 노멀 Y 방향(GL/DX)은 엔진 기대가 미결이다(`MaterialShaderGraphIntegrationPlan.md` 154행).

## 5. 사용자 확인과 평가 (2026-12-14)

- 사용자 확인: Q1 적용을 확인했다(지형 알베도를 다시 임포트한 뒤 뿌리 평균색 적용).
- 스크린샷 평가(GrassCardLab 4장): 뿌리가 위로 갈수록 밝아지는 Q2 효과가 보이고 뿌리 민트색 현상은 사라졌다. 화면 품질의 가장 큰 한계는 임시 카드 텍스처의 디테일 부족이고, 덤불마다 색 변화가 없어 카펫처럼 보인다. Q3 투과는 역광 샷이 없어 판단하지 못했다.
- 빌드·CTest는 이 문서 작성 시점에 사용자 보고 전이다.

## 6. 분기 선택지 (A안 확정, 2026-12-14)

| 안 | 내용 | 필요한 작업 |
| --- | --- | --- |
| A (추천) | 근거리 클럼프(모델 식생) + 중거리 카드 + 원거리 지형 | 변형 루트 위치 보정, 모델 잔디에 Q 계열 적용, 중거리 대체(카드 또는 LOD) 정리 |
| B | 카드 중심 | 카드 UV 영역(아틀라스) 지정 추가. 이 에셋의 텍스처는 카드 한 장에 맞지 않는다. |
| C | 블레이드 지오메트리 | GPU 절차 생성 경로 신설. 가장 큰 작업이며 알파 문제를 근본적으로 피한다. |

A를 추천하는 이유: 에셋과 엔진 경로(식생 타입의 모델 변형)가 이미 있고, Q1~Q3 개선을 이어 가져갈 수 있으며, C로 가더라도 클럼프 경로를 공유할 수 있다. 위험: 모델 잔디는 카드보다 훨씬 무거워 한 구역을 먼저 측정해야 한다. 자동 생성 LOD가 얇은 잎을 망가뜨리는지는 확인하지 않았다.

후속 후보(결정 전): 덤불별 색조·밝기 변화(인스턴스 뿌리 위치 해시), 알파 커버리지 보존 밉, 모델 빌보드 방향(계획 9절 A안), 빌보드 거리 검증 안내.
