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
- **결함과 수정(A1, 2026-12-14):** 원본 glTF가 17개 노드를 X축으로 −2.4~3.0m 간격으로 늘어놓아, 변형 루트를 고르면 덤불이 배치 지점에서 최대 3m 떨어져 그려졌다. 이제 `Model::BuildRenderParts(parts, root)`가 루트 노드의 모델 공간 위치를 각 파트에서 뺀다(회전·스케일·자식 상대 위치는 유지, 배치 회전은 그 뒤에 곱한다). 루트를 지정하지 않으면 동작이 같다. 검증: `ResourceHandleCheck`의 변형 기대값을 원점 기준으로 바꾸고, 회전·기울임이 있는 루트에서 위치만 0이 되는지 검사한다. 사용자 빌드·CTest·화면 확인 완료.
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

## 7. 모델 잔디 비용 측정 (2026-12-15 1차 측정, 보류)

목적: 6절 A안의 위험(모델 잔디가 카드보다 무겁다)을 수치로 확인하고, 모델 구간 거리와 중거리 형태를 정한다. 결과가 아래 판단을 바꾼다.

- 비교 대상(같은 GrassHill 지형·바람·샷, `python Tools/Scripts/generate_grass_hill.py [--model near|far]`):
  - **M0** `GrassHill`: 카드만(C2 구성). 셰이더가 A2~A4로 바뀌었으므로 C2 수치를 재사용하지 않고 다시 잰다.
  - **M1** `GrassHillModelNear`: 모델 잔디(GrassModelLab 조정값: 밀도 4, 크기 5, 변형 9개, LOD1 15m, 그림자 20m) 0~33m, 카드는 25m부터 8m 폭으로 교체.
  - **M2** `GrassHillModelFar`: 모델 잔디 0~80m(LOD1 20m, 거리 솎기 20m), 카드는 70m부터 10m 폭으로 교체. 사용자 제안(중거리를 같은 모델의 낮은 LOD로 유지해 형태·색을 잇는다)을 기존 LOD1·솎기로 근사한 구성이다. 엔진은 자동 생성 LOD2를 `UseAuthoredLod2`(카드) 용도로만 쓰므로, 별도 레이어로 LOD2 메시를 지정하려면 코드가 필요하다. M2가 예산 안이면 그 작업은 필요 없다.
- 조건: Release, 1920×1080 Game View, VSync Off, Scene View 닫기. 샷 `GH-Near`·`GH-Mid`·`GH-Far`마다 메트릭 패널 Capture 300프레임(`Saved/PerfCaptures/`).
- 기록: p50/p95의 TotalCPU·TotalGPU·Geometry GPU·Shadow 패스 GPU, `FoliagePrepareCPUMs`(최대값 포함: 셀 교체), `FoliagePassSubmitCPUMs`, 그림자 CPU 명령 수, 지오메트리 GPU 배치 수, 업로드 페이지 피크. 화면: 교체 경계와 원거리 연결.
- 판단 기준(제안): M1의 Geometry+Shadow GPU 증가가 M0 대비 1 ms 이하이고 셀 교체 최대값이 체감되지 않으면 A안 유지. M2가 M1 대비 1 ms 이하로 더 들면 M2(경계를 멀리)를 기본으로 한다. 초과하면 모델 구간을 줄이거나 밀도·크기를 낮춘다. 그림자 CPU 명령이 C2 수준(4,000개 이상)이면 잔디 그림자 GPU 경로를 별도로 검토한다.

| 구성 | 샷 | TotalCPU | TotalGPU | Geometry GPU | Shadow GPU | FoliagePrepare (최대) | FoliagePassSubmit | 그림자 CPU 명령 | 지오메트리 배치 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| M0 | Near | 6.78 / 7.59 | 2.31 / 2.60 | 0.83 / 0.85 | 0.09 | 0.02 (0.05) | 0.02 | 145 | 12 |
| M0 | Mid | 6.77 / 7.69 | 2.40 / 4.32 | 0.81 / 2.49 | 0.12 | 0.02 (0.04) | 0.03 | 187 | 12 |
| M0 | Far* | 6.73 / 7.67 | 2.32 / 3.04 | 0.38 / 0.45 | 0.04 | 0.02 (0.05) | 0.00 | 0 | 6 |
| M1 | Near | 6.81 / 12.54 | 5.51 / 11.69 | 3.49 / 6.46 | 1.53 | 0.03 (0.13) | 0.53 | 2,812 | 40 |
| M1 | Mid | 7.84 / 13.08 | 6.27 / 10.55 | 3.86 / 6.11 | 1.77 | 0.04 (0.06) | 0.75 | 3,658 | 40 |
| M1 | Far | 6.74 / 7.69 | 2.66 / 4.62 | 1.96 / 3.04 | 0.02 | 0.04 (0.09) | 0.01 | 0 | 40 |
| M2 | Near | 13.66 / 14.59 | 6.90 / 11.08 | 4.74 / 7.40 | 1.66 | 0.04 (0.07) | 0.60 | 2,812 | 40 |
| M2 | Mid | 13.62 / 14.60 | 7.44 / 10.56 | 4.86 / 7.14 | 2.05 | 0.04 (0.12) | 0.76 | 3,658 | 40 |
| M2 | Far | 6.73 / 7.58 | 2.88 / 5.56 | 2.15 / 3.51 | 0.02 | 0.03 (0.05) | 0.01 | 0 | 40 |

결과 (2026-12-15, 사용자 Editor, RTX 4090, `build=NDEBUG`, 각 300프레임, 값은 p50 / p95 ms, Shadow GPU는 p50). 캡처: `Saved/PerfCaptures/{M0,Near,Far}-*_20261215_*.csv`. *M0 Far는 파일 이름이 `M0-Mid_20261215_032439`로 저장되었으나 배치 수(6)·그림자 명령(0)이 Far 샷과 맞아 Far로 본다. `Far-Near_20261215_032303`(84프레임)은 중단된 캡처라 제외했다.

- 판단 기준 초과: M1 Near·Mid의 TotalGPU p50이 M0보다 3.2~3.9 ms(Geometry +2.7~3.1, Shadow +1.4~1.7) 많고 p95는 10~12 ms로 두 배 가까이 튄다. M2는 M1보다 GPU가 0.6~1.4 ms 더 들고, TotalCPU p50이 13.6 ms로 M1(6.8~7.8 ms)의 두 배다. CPU 증가분은 `FoliagePassSubmit`(0.6~0.8 ms)·그림자 빌드로 설명되지 않아 원인 미확인이다.
- 그림자 CPU 명령 2,812~3,658개는 모델 그림자 20m 안의 부품 인스턴스이며 4,000개 기준 아래지만 그림자 GPU 1.5~2 ms를 쓴다.
- M0 그림자 명령(145~187)·Geometry(0.83 ms)가 C2(4,309~5,484, 2.35 ms)와 크게 달라, 로컬 `GrassHill`이 C2 이후 바뀐 것으로 보인다(미확인). M1·M2의 카드 레이어는 생성기 기본값(C2 구성)이다.
- 사용자 관찰: M1 Near에서 깜빡임과 픽셀이 거슬리는 계단·점 무늬가 보인다. 사용자 실험(2026-12-15): `UseGrassShading`을 꺼도 남아 측면 디더(`GrassCardCombinedFade`)는 원인이 아니다. AlphaCutoff 0.4와 TAA에서 크게 줄어 주원인은 픽셀보다 가는 잎의 알파 테스트 계단이다. 노멀 GL/DX 전환은 정지 화면에서 차이가 없었다. Game View의 TAA는 Scene View 메뉴가 아니라 그래픽·프로젝트 설정을 따르므로(`ResolveAntiAliasingMode`) 위 캡처는 TAA 꺼짐일 가능성이 크다. TAA·AlphaCutoff 0.4로 맞춘 재측정이 필요하다.
- 마무리(2026-12-15, 사용자 결정): 식생 A안 작업은 여기서 멈추고 다음 작업으로 넘어간다. 재개할 때 할 일:
  1. Game View TAA(그래픽·프로젝트 설정)와 AlphaCutoff 0.4로 맞춰 M0·M1 재측정.
  2. 예산 초과 시 모델 밀도(4→1~1.5)·그림자 거리(20→10m)·모델 구간(33→20m)을 줄여 다시 측정.
  3. M2의 TotalCPU 두 배 원인을 프로파일러로 확인.
  4. 모델 잔디의 은회색 톤(텍스처 자체 색으로 추정, 미확인)과 카드와의 색 차이.
- 별건: 임포트할 때마다 붙는 미사용 `Material_<n>`(Metallic 1)은 Assimp glTF 기본 머티리얼이며 잔디 색과 무관하다(사용자 확인). 임포터 수정은 구현 기록에 따로 남긴다.

## 8. 식생 표현·렌더링 최적화 통합 로드맵 (2026-12-16 확정)

식생 5단계 마감 및 그림자 패스 GPU 인스턴싱(`b651d7e1`) 이후, 잔디·나무의 **GPU 비용 절감(Geometry/Shadow)**과 **표현·상호작용 고도화**를 4단계로 통합 진행한다. 각 단계는 기존 `FoliageTypeAsset`·`foliageCullCS`·`ColorBake` 파이프라인을 재사용하며, 단계별 완료 기준과 실측을 거쳐 다음 단계로 넘어간다.

### Phase 1: 기반 최적화 & 즉시 품질·상호작용 확보 (모든 식생 공통 — 2026-12-16 완료)
1. **1-A. 그림자 GPU 최적화 (CSM 캐스케이드 제한 + 그림자 하위 LOD 강제 — 완료)**
   - `RendererPasses.cpp`: 방향광 CSM 최원거리 캐스케이드(`c >= 2`)에서 식생 그림자 제출 생략(근거리 CSM 0·1 및 Spot·Point 유지).
   - `GpuDrivenGeometry.cpp`: 그림자 패스(`isShadow = true`)에서 다단계 메시 LOD가 있으면(`lodCount > 1 && mode[1] != -4.0f`) `transition.xy = 0`으로 `LOD1`을 바로 선택.
   - 검증(`capture_20261216_175022.csv`, `GrassHillModelFar`, RTX 4090 Debug p50): `ShadowPass.GPU` 8.87→**3.31 ms**(-62.6%), `TotalGPUMs` 24.43→**19.57 ms**, `ShadowPass.CPU` 8.88→**7.09 ms**, `DeltaMs` 38.16→**32.74 ms**.
2. **1-B. Alpha Coverage 보존 밉맵 (`DirectXTexCompressor` — 완료)**
   - `ECompressFlags::PreserveAlphaCoverage (1 << 8)` 추가, `DirectXTexCompressor::GetRawCompressedData`에서 `GenerateMipMaps` 직후 Mip0 `alpha >= 0.5` 비율을 기준으로 Mip1..N-1 이진 탐색(12회) 알파 스케일 보정.
   - `TextureInspector`·`TextureEditor`·`Editor.TextureInspector.csv` UI/로캘 노출, `Tools/AssetWorker/main.cpp`의 8비트 상한(`0xffu`)을 유효 비트마스크 검증으로 수정해 워커 변환 정상화.
3. **1-C. 식생 상호작용 1단계 (`FoliageInteractorComponent` + `foliageWind.hlsli` — 기존 구현 확인 + 버그 수정)**
   - 기존 `ComputeGrassInteraction` + `FoliageInteractorComponent`(최대 8개) 확인. `DeferredSceneRenderer.cpp::CollectFoliageWind`에서 `WindComponent`가 없을 때 인터랙터 수집이 건너뛰어지던 조기 반환 버그 수정.

### Phase 2: Opaque 절차적 잔디 (`Grass Blade`) 도입 (2026-12-16 완료)
1. **2-A. `ETerrainFoliageCardPreset::BladeClump` + Opaque 셰이딩 경로 (완료)**
   - `FoliageTypeAsset.h/.cpp`, `TerrainSystem.h`(`m_FoliageCardMeshes` 3→4), `TerrainUtility::CreateFoliageCardMesh`: 7가닥 × 5삼각형(35삼각형/클럼프) Opaque 3D 리본 메시 구현(황금각 분산, `t²` 곡률, V자 단면 법선, 뿌리→끝단 정점 컬러 그라데이션, `UV.y = t`, `Color.a = t`로 기존 `ColorBake`·`ClumpVariation`·`FLAG_FOLIAGE_TRANSMISSION`·바람·인터랙터·GPU 컬링/그림자 인스턴싱 100% 재사용).
   - `Tools/Scripts/generate_grass_hill.py --blade`, `GrassBladeOpaque.bammat.json`, `GrassHillBlade.bamscene.json` 생성(`GrassInteractor` 포함).
2. **2-B. 성능·품질 비교 측정 (`capture_20261216_181039.csv`, RTX 4090 Debug p50, 밀도 4.0)**:
   - `GrassHillModelFar` 최초(`172654`) 대비 `TotalGPUMs` 19.68→**5.86 ms**(-70.2%), `GeometryPass.GPU` 12.49→**4.82 ms**, `ShadowPass.GPU` 5.19→**0.35 ms**(-93.2%), `FoliagePassSubmitCPUMs` 9.76→**0.009 ms**, GPU 배치 40→**4개**, `DeltaMs` 59.06→**23.38 ms**.
   - MCP `scene` 뷰포트 캡처에서 알파테스트 없이 7가닥 3D 실루엣·그라데이션·뿌리색·덤불 색 변화 정상 확인.

### Phase 3: GPU 오클루전 컬링 & 지속 자국 (오픈월드 가속)
1. **3-A. `foliageCullCS` Hi-Z 오클루전 컬링 (2026-12-16 완료)**:
   - `hizBuildCS.hlsl` + `DeferredSceneRenderer::UpdateFoliageHiZ`: 조명 패스 직전 GBuffer 위치(`sourceNames[4]`, `t0, space3`)에서 8×8 Max-Depth(`R32_FLOAT`)를 단 1회 디스패치로 굽고 `Renderer::SetFoliageOcclusionHiZ`로 등록.
   - `foliageCullCS.hlsl` + `GpuDrivenGeometry::CullFoliage`: `Geometry` 패스(`!isShadow`)에서 이전 프레임 Hi-Z(`t0, space3`)와 `PrevViewProj`로 구 6극점 투영 → 4×4 텍셀 이내 객체가 완전히 가려졌으면(`minZ > maxDepth + 0.0005`) GPU 컬링.
   - 검증(RTX 4090 Debug Game View, 300프레임 p50): `GrassHillModelFar`(`capture_20261216_182741.csv`) `Geometry.GPU` 14.17→**12.35 ms**(-12.8%), `TotalGPUMs` 19.57→**17.73 ms**, `Lighting.GPU`(Hi-Z 포함) 0.45 ms. `GrassHillBlade`(`182753`) `TotalGPUMs` 5.81 ms(p95 7.89→7.13 ms), `DeltaMs` 20.36 ms. 두 씬 모두 오컬링 없음 확인.
2. **3-B. 식생 상호작용 2단계 — 지속 자국 맵 (Foliage Trail Map, 2026-12-16 완료)**:
   - `foliageTrailCS.hlsl` + `DeferredSceneRenderer` + `DeferredSceneLighting` + `Renderer`: 카메라 중심 `64m × 64m` (`256×256`, `0.25m/texel`) `R16G16B16A16_FLOAT` 핑퐁 버퍼로 `FoliageInteractorComponent` 자국(RG: 방향, B: 강도, A: 월드 Y)을 기록하고 `exp(-dt / 6.0)`(6초 복원)으로 감쇠(인터랙터 부재 20초 경과 시 Idle 중단, GPU 비용 0). 기존 유효 자국보다 `0.5m` 이상 높은 공중 인터랙터는 바닥 자국을 덮어쓰지 않도록 보호한다.
   - `foliageWind.hlsli` + `CameraBuffer.h` + `common.hlsli` + `WindComponent.h` + `Engine.csv`: `t23, space3` `g_FoliageTrailMap`을 샘플러 없이 2×2 바이리니어 `Load`로 읽고 `strength` 가중 평균으로 `trailY`를 복원해 `0.4~1.6m` 수직 감쇠를 적용한다. **인스턴스 원점 기준 호의 길이 보존(Arc-Length Preservation) 회전**(`worldH * sin/cos`) 및 눌린 자국 바람 85% 억제로 블레이드 늘어남·찢어짐 없이 선명한 자국과 원복을 구현. `FoliageInteractorComponent`에 `Strength`(0~1, `ALLOW_MISSING`)를 추가해 반경(`Radius`)과 눌림 강도(`Strength`)를 모두 인스펙터에서 조절 가능하도록 연결.
   - 검증: 사용자 `GrassHillBlade` 실환경에서 지속 자국·6초 원복·`instanceOrigin` 호의 길이 보존(찢어짐 해소)·`A` 채널 높이 필터링(공중 무반응·제자리 점프 바닥 자국 유지·착지 눌림) 확인 완료.

### Phase 4: 대규모 숲·나무 표현 고도화
1. **4-A. 정점 컬러 기반 3단계 나무 바람 (경량 SpeedTree — 2026-12-16 완료)**:
   - `foliageWind.hlsli` + `gbufferVS.hlsl` + `shadowDepthMaskedVS.hlsl`: `ComputeFoliageWindOffset`에 `vertexColor = float4(1,1,1,1)` 기본 인자 추가(깊이 전용 VS 호환). 정점 컬러(`R=줄기 굽힘, G=가지 위상, B=잎 떨림`) 우선 적용 + 미페인트 모델은 높이·수평 반경·방위각 기반 3단계 자동 추정.
   - 1차 관찰(초당 6.6회 고주파 경련·그림자 지글거림) 수정: 줄기(주기 6~8초, 진폭 0.55) → 가지(주기 3~4초, 진폭 0.12) → 잎(초당 ~1회, 진폭 0.015~0.06)으로 안정화.
   - `Tools/Scripts/generate_grass_hill.py --forest`: `GrassHillForest.bamscene.json`(Opaque `BladeClump` 잔디 + `SampleTree.bammodel` 나무 숲) 생성.
   - **병행 안정화(셀 단위 독립 GPU 버퍼 · 안 B, 2026-12-16 완료)**: `TerrainComponent`에 `FoliageCellDrawSources`·`FoliageCellDrawBuilt`를 추가하고 `FoliageCellSize = 64.0f`, 히스테리시스 `1.5×size`, 프레임당 1셀 예산, `SubmitFoliage` 사전 거리 컬링(`shadowRange`/`range`)을 적용. `GrassHillForest` RTX 4090 Debug p50(`capture_20261216_190739.csv` → `191437.csv`): `DeltaMs` 91.65→**38.32 ms**(-58.2%), `GeometryPass.CPU` 60.91→**19.96 ms**, `ShadowPass.GPU` 2.67→**0.56 ms**(-79.2%), `GeometryPass.GpuBatches` 192→**48**, `ShadowPass.GpuBatches` 192→**18**, 셀 교체 스파이크 해소(`FoliagePrepareCPUMs` 0.047 ms).
2. **4-B. Octahedral Impostor (8면체 임포스터 베이커 & 셰이더 — 2026-12-16 완료)**:
   - `ModelEditor.h/.cpp` + `PreviewViewportWidget.h/.cpp` + `Editor.ModelEditor.csv`: 64프레임 비차단 8×8 반구 8면체 베이커 구현. UI 창 크기·비율·사용자 FOV와 무관하게 `SetBakeViewportOverride(512, 512, 60°)`로 고정 캡처(2×2 SSAA → 256×256 셀, 2048×2048 아틀라스)하고, 각 셀 내부 8패스 Alpha Dilation(Edge Padding) 후 `_Impostor_Albedo.png`, `_Impostor_Normal.png`, `_Impostor.bammat.json` 생성.
   - `impostorOctahedralPS.hlsl` + `DeferredProfileShaders.cpp` + `foliageTree.hlsli` + `gbufferVS.hlsl`: 구면 빌보드 기저, `GBufferVS`의 인스턴스 Yaw·미러 기저 전달 및 로컬 공간 8면체 샘플링/노멀 역회전, `SampleGrad` 셀 내부 기울기 제한(밉 블리드 차단), 3셀 무게중심 가중치 샤프닝(`w^2.5`), 구형 수관 법선 65% 블렌딩(`+Y` 바이어스 0.20), `FLAG_FOLIAGE_TRANSMISSION` 적용 및 `FLAG_APPLY_SSAO` 제외.
   - 검증: 사용자 `CompileShaders` + `Editor` 빌드 후 `SampleTree` 임포스터 베이크 및 `GrassHillForest` MCP `scene` 뷰포트 연속 캡처로 3D 나무 ↔ 임포스터 밝기·색감·입체감·Yaw 정렬·아티팩트 해소 확인(미세 참고: 원근 베이킹 특성상 매우 가까운 전환 거리에서는 임포스터가 미세하게 크게 보일 수 있어 필요 시 `foliageTree.hlsli`의 `halfExtent` 계수로 0.90~0.95 미세 조정 가능).
