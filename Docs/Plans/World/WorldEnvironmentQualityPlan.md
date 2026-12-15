# 월드 환경 품질 계획: 지형 파생 데이터와 ColorBake (2026-12-14)

지형·식생·물의 품질을 함께 올리기 위한 구조 결정과 실행 순서를 기록한다. 설계 근거는 Notion `BamEngine | 38 · World Environment Quality`에, 이 문서는 결정·계약·완료 기준을 기준으로 한다.

**상태: 방향 확정(사용자, 2026-12-14). CB1·CB2 완료: 사용자 빌드 통과, 굽기 로그 `33x33, average sRGB (102, 84, 53), solid 255/255`, 잔디 뿌리가 지면색을 따라감을 확인. 다음은 2절 3단계(식생 A안). CB3(원거리 지형)은 바인딩 결정 대기.**

## 1. 확정된 결정

| 항목 | 결정 |
| --- | --- |
| 구조 | 랜드스케이프가 만든 **파생 데이터**를 식생·물·지형 셰이딩·게임플레이가 함께 읽는다. 각 기능이 지형 색·수심·물가를 따로 계산하지 않는다. |
| 파생 데이터 | `ColorBake`(지형 최종 알베도), `WaterField`(수심·해안 거리), `EcoMask`(식생 밀도·바이옴·물가·경사). 이 순서로 하나씩 만든다. |
| 식생 분기 | [FoliageRenderingStrategyPlan.md](FoliageRenderingStrategyPlan.md) 6절의 **A안**: 근거리 클럼프 모델, 중거리 카드, 원거리 지형 셰이딩. |
| 보류 | [TerrainWaterPlan.md](TerrainWaterPlan.md) VW4(SPH+SSFR)·VW5(FLIP)는 보류한다. FFT 바다와 지형 VT 본체(V3)는 아래 4·5단계 결과를 측정한 뒤 다시 정한다. |
| 비교 기준 | 고정 카메라·시간대의 룩데브 씬 하나에서 단계마다 같은 스크린샷 세트를 남긴다. 측정하지 않은 품질·비용은 통과로 기록하지 않는다. |

### 왜 이 구조인가

2026-12-14 정적 확인 결과, 같은 질문에 세 경로가 서로 다르게 답한다.
- 잔디 뿌리 색: 인스턴스마다 CPU에서 스플랫 가중치 × 레이어 평균색(`TerrainUtility::SampleFoliageRootColor`, `GetFoliageTerrainLayerColor`). 매크로 타일링·높이 블렌드·절벽 레이어가 빠져 실제 지형 색과 다르다.
- 물 수심·해안 거품: 굴절 위치의 G-Buffer로 화면 공간에서 계산(`waterPS.hlsl` `refractedBottom`, `VerticalDepth`). 화면 가장자리와 가림에서 값이 흔들린다.
- 물가·식생 제외·이동: `ETerrainAttribute::Water`와 개별 규칙.

## 2. 실행 순서

| 단계 | 내용 | 완료 기준 |
| --- | --- | --- |
| 1 | 범위 정리: VW4·VW5 보류 표시, 검증 대기 항목 중 화면에 직접 영향을 주는 것만 사용자 확인 | 이 문서와 관련 계획 상태 줄 갱신 (완료) |
| 2 | **ColorBake** (3절). 첫 소비처는 잔디 뿌리 색, 다음은 원거리 지형 | 3.6절 |
| 3 | 식생 A안: 변형 루트 오프셋 수정, 모델 잔디에 뿌리 색·AO·투과, 덤불별 색 변화(ColorBake 기반), 클럼프↔카드 전환 | FoliageRenderingStrategyPlan에 단계별 기록 (2026-12-15 A1~A4 완료, 모델 잔디 비용 측정 후 보류. 재개 항목은 같은 문서 7절) |
| 4 | 물 렌더링 재작성 (2026-12-15 부분 수정에서 전환). [WaterRenderingRebuildPlan.md](WaterRenderingRebuildPlan.md) | 같은 문서 3절 단계별 기준 |
| 5 | 지형 V0 측정 → V1 레이어 마스크 ([LandscapeRestructurePlan.md](LandscapeRestructurePlan.md) 6.2절) | 같은 카메라 GPU 시간 기록 |
| 6 | VW1 닫힌 수체, FFT 바다, VT 본체 중 측정 근거가 있는 것 | 별도 결정 |

## 3. ColorBake 설계 (CB)

### 3.1 무엇을 굽는가

타일(`TerrainComponent`)마다 **지형을 위에서 본 최종 알베도**를 정점 격자 해상도로 굽는다.
- 해상도: `(Resolution + 1)²`. 스플랫 맵과 같은 격자라 텍셀이 스플랫 텍셀과 정렬된다. 최대 1025².
- 값: 선형 RGB 알베도 + A = 고체 비율(1 − 구멍). 원거리 셰이딩과 같은 상태로 굽는다: 매크로 혼합은 최대(`MacroBlendStrength`), 시차(POM) 없음, 절벽 레이어 포함, 정점 색 곱 없음, 젖음 없음(젖음은 시간에 따라 변하므로 소비처가 따로 적용).
- 텍스처 필터: 각 레이어는 굽는 텍셀 크기(`cellSpacing`)를 발자국으로 `SampleGrad` 한다. 결과는 텍셀 면적의 평균색이 된다.

### 3.2 생산 경로 (CB1)

DX12 Compute 셰이더 `terrainColorBakeCS.hlsl`이 굽는다. 지형 레이어 함수(`terrainLayers.hlsli`)를 그대로 써서 픽셀 셰이더와 같은 색을 낸다.

1. **`terrainLayers.hlsli` 분리(동작 보존 리팩터링 먼저):** `TerrainBeginPixel`을 기울기·거리를 인자로 받는 `TerrainBeginPixelExplicit(worldPos, normal, terrainUV, worldDx, worldDy, cameraDist)`와, 이를 `ddx/ddy`·`commonData.CameraPos`로 부르는 기존 `TerrainBeginPixel`로 나눈다. 스플랫·구멍은 `Sample` 대신 `SampleLevel(…, 0)`로 읽는다(Compute에는 암묵 미분이 없다). 2026-12-14 확인: 암묵 미분·카메라 위치를 쓰는 곳은 `TerrainBeginPixel`(72·73·76·77·92·94행)과 `TerrainPlanarParallaxUV`(349행)뿐이고, 시차는 `CameraDist >= 32`이면 건너뛴다.
   - 스플랫·구멍 텍스처는 `RHITextureDesc` 기본값(`mipLevels = 1`)으로 만든다(`TerrainSystem.cpp` `createTexture`). 따라서 `SampleLevel(0)`은 `Sample`과 결과가 같고, 이 분리는 픽셀 셰이더 결과를 바꾸지 않는다(2026-12-14 확인).
2. **Compute 셰이더:** 스레드 하나가 정점 하나를 맡는다. 높이맵 중앙 차분으로 법선을 구하고, `worldDx = (cellSpacing.x, 0, 0)`, `worldDy = (0, 0, cellSpacing.y)`, `cameraDist = 1e6`으로 `TerrainBeginPixelExplicit`를 부른 뒤 `TerrainBlendLayersPBR`과 절벽 합성을 `terrainPS.hlsl`과 같은 순서로 실행한다. 결과를 `RWStructuredBuffer<uint>`(u0)에 sRGB 인코딩 RGBA8로 쓴다. 출력이 버퍼인 이유는 RHI에 텍스처→버퍼 복사가 없고 `CopyBufferToReadback`만 있기 때문이다.
3. **실행 위치:** 렌더 파이프라인의 G-Buffer 패스 앞, 식생 GPU 컬링과 같은 Compute 구간. `TerrainSystem`은 굽기 요청(타일, 생성 번호)만 큐에 넣고 렌더러가 디스패치한다.
4. **읽어 오기:** 굽기 버퍼를 복사 원본으로 바꾼 뒤 `CopyBufferToReadback`으로 읽기 버퍼에 복사하고, 같은 프레임 슬롯이 다시 기록될 때(2~3프레임 뒤) CPU로 가져와 `TerrainComponent`의 런타임 캐시 `ColorBakeCpu`(uint32 배열)와 `ColorBakeGeneration`에 넣는다.

**확인이 필요한 사항 (구현 착수 전):**
- 저장 버퍼를 복사 원본으로 전환하는 RHI 함수가 없다. 현재는 `TransitionBufferToIndirectArgument`(간접 인자 버퍼 전용)만 `COPY_SOURCE`를 켠다. `TransitionStorageBufferToCopySource`를 DX12에 추가하거나 굽기 버퍼를 `IndirectArgs` 형식으로 만든다. 전자가 의미가 맞다.
- (확인됨) DX12 Compute 디스패치는 루트 1(머티리얼 SRV, 레이어 알베도 `t8–t15, space1` 포함)과 루트 7(패스 SRV `t0–t23, space3`)을 `SetComputeRootDescriptorTable`로 묶고, 두 테이블은 `D3D12_SHADER_VISIBILITY_ALL`이다(`DirectX12RHI.cpp` 2732·2733행). 샘플러는 Compute에서 `s0, space1`이라 `terrainSampler`와 같다. 따라서 지형 드로우와 같은 슬롯에 텍스처를 묶으면 셰이더 선언을 그대로 쓴다.
- Vulkan·Metal·SDLGPU는 Compute 디스패치가 없다. 이 백엔드에서는 굽지 않고 기존 레이어 평균색 경로를 쓴다.

### 3.3 갱신과 무효화

- 굽기 해시: 높이·스플랫·구멍 데이터 변경(`MarkHeightDirty`·`MarkSplatDirty`), 레이어 에셋·텍스처·타일링·색 배율·PBR 플래그, `shadingParams`·`shadingExtra`, 절벽 설정, 해상도. 해시가 바뀐 타일만 다시 굽는다.
- 첫 구현은 타일 전체를 다시 굽는다(DirtyRect 부분 굽기는 측정 후). 한 프레임에 굽는 타일 수를 제한한다(시작값 2개). 페인트 중에는 같은 타일을 0.25초에 한 번 이하로 굽는다. 두 값은 측정 후 조정한다.
- 읽어 온 결과가 들어오면 `ColorBakeGeneration`이 오른다. `ComputeFoliageModelStateHash`에 이 값을 넣어 배치는 유지하고 `RebuildFoliageDrawSources`만 실행한다([식생 갱신 경계](LandscapeFoliageRestructurePlan.md#3단계-갱신-경계-2026-12-13)).
- 타일이 스트리밍으로 내려가면 GPU 버퍼·읽기 버퍼·CPU 캐시를 함께 해제한다. 저장하지 않는다(파생 데이터는 원본에서 언제든 다시 만든다).

### 3.4 첫 소비처: 잔디 뿌리 색 (CB2)

- `TerrainUtility::SampleFoliageRootColor`가 `ColorBakeCpu`가 있으면 인스턴스 로컬 위치에서 쌍선형으로 읽고, 없으면 지금처럼 스플랫 × 레이어 평균색을 쓴다. 셰이더·인스턴스 데이터(`pickingData.w`)는 바꾸지 않는다.
- 결과가 들어오기 전 몇 프레임은 기존 색으로 그려진다. 허용한다.
- 같은 값을 3단계에서 모델 잔디의 뿌리 색과 덤불별 색 변화에 쓴다.

### 3.5 다음 소비처: 원거리 지형 (CB3, 설계만)

원거리(예: `MacroBlendEndDistance` 밖) 픽셀이 8레이어 합성 대신 ColorBake 한 번을 읽게 한다. 반복 무늬가 사라지고 GPU 비용이 준다. 다만 **지형 패스의 `t0–t23, space3` 24칸이 모두 쓰여 있어**(노멀 0–7, 높이 8, 스플랫 9·10, 구멍 11, 이웃 노멀 12–15, ORMH 16–23) 빈 슬롯이 없다. 패스 SRV 테이블 확장 또는 슬롯 재배치가 필요하며, `BINDING_LAYOUT.md`·RHI 4종을 함께 바꾸는 별도 결정이다. CB3에서는 GPU 텍스처 출력(RWTexture2D + 밉)도 추가해야 한다.

### 3.6 검증 (CB1·CB2)

- `TerrainDataCheck`: 굽기 해시가 3.3절 입력에서만 바뀐다. 굽기 결과가 없을 때 `SampleFoliageRootColor`가 기존 결과와 같다. 쌍선형 샘플이 텍셀 중심에서 원값을 돌려준다.
- 실환경(DX12, 사용자): GrassCardLab에서 매크로 타일링이 강한 레이어 위 잔디 뿌리가 지면 얼룩을 따라가는지 비교 스크린샷. 페인트 중 뿌리 색이 따라 바뀌고 멈춤이 없는지. 타일 1개 굽기 GPU 시간과 읽기 지연 프레임 수를 기록.
- Vulkan 등 비DX12 백엔드에서 기존 색으로 동작하고 오류 로그가 없는지.

### 3.7 CB1 2단계 구현 (2026-12-14 작성)

- `TerrainColorBake`(`RenderCommands.h`): `TerrainComponent::ColorBake`가 소유하고 `HeightfieldDrawData::colorBake`로 렌더러에 전달한다. `TerrainSystem`은 `requestedKey`만 쓰고 결과 필드는 `Renderer`가 쓴다(같은 스레드).
- 키: `RequestTerrainColorBake`(`TerrainSystem.cpp`)가 텍스처 포인터, `ColorBakeDataVersion`(높이·스플랫·구멍 제자리 업로드마다 증가), 월드 행렬, 칸 간격·최대 높이, 레이어 텍스처·타일링·색 배율·PBR, `shadingParams`·`shadingExtra`를 FNV-1a로 섞는다.
- 디스패치: `Renderer::BakeTerrainColors`(`RendererTerrainBake.cpp`)를 Geometry 패스의 메시 드로우 직전에 부르고, 기록했으면 패스 상태를 다시 묶는다. 한 프레임 최대 2타일, 읽기를 기다리는 타일(`inFlight`)은 다시 굽지 않는다. 셰이더 바이너리는 `BuildSceneColorMips`처럼 직접 등록한다.
- 읽기: `Renderer::BeginFrame`의 `CompleteTerrainColorBakes`가 같은 프레임 슬롯이 돌아온 결과를 `pixels`로 옮기고 `completedKey`·`generation`을 올린다.
- 셰이더 그래프 Terrain 도메인 지형도 기본 레이어 합성으로 굽는다. 그래프 출력과 다를 수 있다(4절 미결).
- 이 단계에는 소비처가 없어 화면이 바뀌지 않는다. 3단계에서 `SampleFoliageRootColor`가 `pixels`를 읽는다.

### 3.8 CB2 구현 (2026-12-14 작성)

- `TerrainUtility::SampleFoliageRootColor`: `ColorBake`의 `axisCount`가 현재 `Resolution + 1`과 같고 `pixels` 크기가 맞으면, 인스턴스 위치에서 sRGB를 선형으로 풀어 쌍선형으로 읽는다. 아니면 기존 스플랫 × 레이어 평균색을 쓴다.
- `ComputeFoliageModelStateHash`에 `ColorBake::generation`을 넣었다. 새 결과가 들어오면 배치는 유지하고 드로우 소스만 다시 만든다.
- `TerrainDataCheck`: 정점 위치에서 구운 색, 두 정점 사이의 선형 보간, 결과가 들어올 때만 해시 변화, 해상도가 다른 결과 무시.

## 3A. 물 기본 품질 진단 (2026-12-15, 종료)

BL_Water에서 `WATER_DETAIL_CAPTURE_MASK`(1 잔물결 노멀, 2 거품, 4 커스틱, 8 반짝임. 8은 이번에 추가)를 바꿔 캡처했지만 화면이 거의 바뀌지 않았다. 엔진 물 머티리얼 3종은 텍스처 바인딩이 비어 잔물결 노멀이 돌지 않으므로 노멀 밉·러프니스 가설은 이 장면에서 검증할 수 없었다. 보인 문제는 얕은 곳의 반복 커스틱 그물과 `wavePS` 마루 거품의 대각선 흰 줄이다. BL_Water 지면이 수면과 겹쳐 바다를 가리던 문제는 생성기에서 지면을 −9m로 내려 고쳤다. E2 원경 줄무늬는 이 장면에서 재현되지 않았다.

결론: 부분 수정 대신 재작성. [WaterRenderingRebuildPlan.md](WaterRenderingRebuildPlan.md)

## 4. 미결 사항

| 항목 | 결정 시점 |
| --- | --- |
| 굽기 버퍼 복사 원본 전환 API 이름과 범위 | CB1 착수 시 |
| 원거리 지형 소비의 바인딩 방식 | CB3 착수 전 |
| `WaterField`의 해상도·저장 여부, 해안 거리 계산(점프 플러딩 등) | 결정(2026-12-15): 런타임 전용, CPU 정확 거리 변환, 물 셰이더에는 정점 속성으로 전달. 생산은 보류(2026-12-16): 첫 소비처인 파도 수심 감쇠는 지형 높이 샘플링으로 충분해, 해안 거리 소비처(EcoMask 물가 등)가 생길 때 만든다. [WaterRenderingRebuildPlan.md](WaterRenderingRebuildPlan.md) 3.17절 |
| 셰이더 그래프 Terrain 도메인 머티리얼을 쓰는 지형의 굽기 | CB1은 그래프와 관계없이 기본 레이어 합성으로 굽는다. 그래프 출력과 차이가 문제로 확인되면 별도 결정 |
