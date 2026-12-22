# 렌더링 분야별 기준선 씬 계획

- 작성일: 2026-12-08
- 목적: 물·랜드스케이프·머티리얼 등 대분류마다 전용 비교 씬을 두고, 같은 조건의 캡처를 회차별로 쌓아 회귀·개선을 판정한다.
- 상태: 2026-12-08 `BL_Material`·`BL_Water`·`BL_Terrain` 씬과 라벨(UI·3D) 구현, `BL_Material` 일부 확인. R0 미촬영. 진행 기록은 7절.
- 관련: [RenderingQualityScorecard.md](RenderingQualityScorecard.md)(고정 조건·판정 척도 상속), [TerrainWaterPlan.md](../Plans/World/TerrainWaterPlan.md), [LandscapeRestructurePlan.md](../Plans/World/LandscapeRestructurePlan.md), [MaterialShaderGraphIntegrationPlan.md](../Plans/Rendering/MaterialShaderGraphIntegrationPlan.md)

## 1. 씬 구성

씬은 분야당 하나씩 둔다. 한 씬은 한 분야만 본다(분야가 섞이면 한 변경이 여러 샷을 흔들어 원인 분리가 안 된다).

**저장 위치 (결정: 2026-12-08)**: `Assets/Samples/BaselineLab/`에 씬·재질·레이어 에셋을 둔다. 씬 파일은 `Tools/Scripts/generate_baseline_lab.py`가 만든다(`generate_shader_graph_lab.py`와 같은 방식). `.gitignore`가 `/Assets/*`를 무시하므로 **씬과 재질 파일은 Git에 남지 않고, 생성 스크립트만 추적된다**. 따라서 다른 PC·커밋에서 같은 씬을 만들려면 스크립트를 실행한다. 스크립트가 만들 수 없는 에디터 작업물(지형 높이·스플랫 `.bamterrain`, 자작 텍스처, 에디터에서 손본 카메라)은 이 폴더에만 남으므로 필요하면 별도로 백업한다. 스크립트는 로컬 전용 에셋(`DXRShadowLab` 씬, `Assets/Material/ReflectionLab` 재질)을 템플릿으로 읽는다.

| 씬 | 파일 |
| --- | --- |
| `BL_Material`, `BL_Water`, `BL_Terrain` | `Assets/Samples/BaselineLab/<이름>.bamscene.json` |

## 2. 공통 규칙

1. 고정 조건(해상도 FHD, TAA 누적, 수동 노출, 후처리 고정 등)과 조명 조건 D1·D2·D3은 [스코어카드 1절](RenderingQualityScorecard.md)을 그대로 쓴다. 분야 씬이 값을 따로 정하지 않는다.
2. 모든 시간 의존 요소(파도, 구름, 바람, 시뮬레이션)는 정지하거나 고정 시드·고정 시각으로 둔다. 고정할 수 없는 요소는 해당 샷을 "정적 비교 불가"로 표시하고 프레임 연속 샷(영상)으로만 본다.
3. 샷은 씬 안의 `Shot_<ID>` 카메라 엔티티로 저장한다. 위치·회전·FOV는 이 문서 4절 표에 기록한다. 카메라를 손으로 다시 맞추지 않는다.
4. 샷 하나는 항목 1~3개만 본다. 항목마다 "실패 증상"을 같이 적는다(스코어카드 형식).
5. 한 씬은 단독으로 열어 샷만 돌리면 되게 한다. 다른 씬·외부 에셋·에디터 전용 상태에 의존하지 않는다.
6. 캡처는 `Saved/QualityRuns/R<n>/<씬>/<샷>_<조건>.png`에 두고 저장소에 커밋하지 않는다. 회차 기록은 스코어카드 4절 양식을 쓰되 씬 열을 추가한다.
7. 씬·재질·카메라를 바꾸면 기준선이 바뀐 것이므로 R0를 다시 찍고 사유를 기록한다. 렌더 코드 변경으로 비교할 때는 씬을 건드리지 않는다.
8. **라벨**: 씬의 `Labels` 캔버스(UI 텍스트 + `UIWorldAnchorComponent`)가 월드 위치에 구분용 글자를 띄운다. 스크린샷 출력에 UI 오버레이가 합성되는지는 확인하지 못했으므로 **촬영 전에 계층 패널에서 `Labels`를 끄고(플래그/컴포넌트 비활성)** 찍는다. 끈 채로 찍은 캡처만 회차 비교에 쓴다.

### 조명 조건 전환 (결정: A안, 2026-12-08)

씬 안에 D1·D2·D3 프리셋 엔티티 묶음을 두고 `Enable`로 하나만 켠다. 코드 조사(2026-12-08) 결과 아래 제약이 있어 프리셋 구성은 다음과 같이 한다.

확인된 사실 (`SceneEnvironment.cpp`, `SkyAtmosphereComponent.h`):
- 씬 하늘은 활성 `SkyAtmosphereComponent` 중 **뷰 순회 순서상 첫 번째 하나**만 쓴다(`FindEnabledEnvironmentComponent`). 태양도 활성 방향광 중 첫 `Sun`/`Automatic` 하나다. 즉 프리셋 둘이 동시에 켜지면 어느 쪽이 쓰이는지 순서에 의존한다. **한 번에 한 프리셋만 켠다.**
- `AutoSyncDirectionalLight`가 켜져 있으면 태양 방향은 방향광 Transform이 아니라 하늘의 `TimeOfDay`·`Latitude`로 정해진다. 프리셋의 조건 값은 **하늘 컴포넌트에 둔다**(방향광 회전을 돌리지 않는다).
- 태양 고도 = asin(cos(시각각) × cos(위도)). `Latitude`가 기본 45°면 정오 고도가 45°라 D1(약 60°)이 안 나온다. 위도를 30°로 두면 아래 값이 맞는다.

| 조건 | 하늘 `TimeOfDay` | `Latitude` | 나머지 |
| --- | --- | --- | --- |
| D1 | 12.0 (고도 60°) | 30 | `EnableTimeProgression` 끔 |
| D2 | 약 17.4 (고도 약 8°) | 30 | 〃 |
| D3 | 12.0 | 30 | 흐림: 구름·`CustomSunIntensity` 또는 방향광 강도를 낮춘 값. 구체 값은 R0 촬영 때 정하고 이 표에 기록 |

계산값이므로 씬에서 실제 고도(방향광/하늘 디버그)를 확인한 뒤 확정한다. `EnableTimeProgression`이 켜져 있으면 `TimeOfDay`가 `LightSystem`에서 흘러가므로 모든 프리셋에서 끈다.

미확인: 프리셋 전환 직후 IBL·하늘 캡처·구름 시간 누적 이력이 같은 프레임에 갱신되는지는 코드로 확인하지 못했다(이력 `state.Time` 기반 구름 누적이 있음). 촬영 절차에 "전환 후 N프레임 대기"를 두고, 대기 후에도 직전 프리셋 잔상이 남는지 R0 때 확인한다.

## 3. 분야별 샷과 평가 항목

항목 ID 접두어는 스코어카드의 T(안정성)와 겹치지 않게 `LS`(랜드스케이프), `WT`(물), `MA`(머티리얼)를 쓴다.

### 3.1 `BL_Terrain`

구성: `LandscapeComponent` 하나에 타일 2×2(타일 경계 샷용). 높이맵은 고정 시드로 만든 절차 지형 + 직접 그린 급경사 1곳. 식생은 끈다.

조사로 확인한 지형 기능(`TerrainComponent.h`, `TerrainLayerAsset.h`, `terrainLayers.hlsli`):
- 레이어 칸은 최대 8개(`MaxLayers = 8`). 레이어 에셋 필드는 Albedo·Normal·ORMH 텍스처, Roughness, Metallic, Tiling(m), `UseTriplanar`, `UseStochasticTiling`이다.
- 지형 셰이딩 상수: 높이 블렌드 대비(`HeightBlendContrast`), 원거리 매크로 타일링(`MacroTilingScale`·`MacroStart`·`MacroEnd`·`MacroBlendStrength`), 절벽 레이어(`CliffCosStart`·`CliffCosEnd`·`CliffLayerIndex`).
- 청크 LOD는 0~3 네 단계(`MaxLODLevels = 4`)이고 `ProxyLodDistance`로 원거리 프록시로 바꾼다. 프레임 통계(`TerrainChunkStats.LodChunkCounts`)로 LOD별 청크 수를 볼 수 있어 LS-03에서 화면과 같이 기록할 수 있다.
- 젖음은 `SurfaceWetnessComponent.Wetness`(0~1)와 `SurfaceWetnessReceiverComponent`로 제어하고 웅덩이는 `terrainPuddles.hlsli`가 처리한다.
- 현재 `Assets/Terrain/Layers`의 Dirt·Grass·Rock 세 레이어는 모두 `DefaultChecker.png` 하나를 알베도로 쓴다. 비교 가능한 레이어 블렌딩 샷을 만들려면 **서로 대비가 뚜렷한 자작 텍스처 8종(알베도·노멀·ORMH)을 새로 만들어야 한다**. 미확인: 세 레이어 에셋에 Normal·ORMH가 지정되어 있지 않아 노멀 경로가 현재 씬에서 실제로 쓰이는지는 확인하지 못했다.

| 샷 | 보는 것 |
| --- | --- |
| LS-S0 | 전체 개관, D1 |
| LS-S1 | 타일 경계 접사 |
| LS-S2 | 레이어 블렌딩(8레이어 전부, 높이 블렌드 대비 값 2종) |
| LS-S3 | 원경 LOD 전환·매크로 타일링 구간 |
| LS-S4 | 젖음/웅덩이 0·0.5·1 나란히 |
| LS-S5 | D2 저각도 태양에서 노멀·그림자 |
| LS-S6 | 급경사 절벽: Triplanar 켬/끔, 절벽 레이어 |
| LS-S7 | 확률적 타일링 켬/끔(같은 레이어 나란히) |

| ID | 항목 | 샷 | 실패 증상 |
| --- | --- | --- | --- |
| LS-01 | 타일 이음매 | S1 | 높이 틈, 노멀 색 단차, 텍스처 끊김 |
| LS-02 | 레이어·높이 블렌딩 | S2 | 띠, 늘어짐, 레이어 누락 |
| LS-03 | LOD 전환 | S3 | 팝핑, 균열, 밝기 튐 |
| LS-04 | 텍스처 반복감 | S0·S3·S7 | 타일링 패턴이 보임, 매크로 구간 경계 |
| LS-05 | 젖음 반응 | S4 | 값에 비례하지 않음, 알베도·거칠기 불일치 |
| LS-06 | 저각도 조명 | S5 | 노멀 뭉개짐, 그림자 계단 |
| LS-07 | 급경사 투영 | S6 | 평면 투영 늘어짐, 삼각 투영 이음매 |

### 3.2 `BL_Water`

구성: 지형 일부와 만나는 해안 한 곳, 바닥에 체커 패턴이 깔린 얕은 수조(굴절 왜곡·깊이 흡수 확인), 평평한 수면·파도 수면·바다 수면 각 1면, 스플라인 강 1줄, 수면에 뜬 부력 상자 1개(정지 시각 고정).

| 샷 | 보는 것 |
| --- | --- |
| WT-S0 | 전체 개관, D1 |
| WT-S1 | 해안선: 깊이 페이드·거품 |
| WT-S2 | 수조 굴절·깊이 흡수 |
| WT-S3 | 낮은 각도 프레넬·반사, D1 |
| WT-S4 | 태양 반짝임, D2 |
| WT-S5 | 수면 나란히: 기존 바다·평평·파도 + 새 경로 바다·평평(2026-12-15) |
| WT-S6 | 수중에서 수면을 올려다봄 |
| WT-S7 | 강 흐름·지형 교차 |
| WT-N0~N4 | 새 물 경로(`OceanSurfaceMaterial`·`WaterSurfaceMaterial`). 같은 번호 WT-S 샷과 x만 다르다(N2 = 굴절 수조). [WaterRenderingRebuildPlan.md](../Plans/World/WaterRenderingRebuildPlan.md) |
| WT-B0 | 부력: 파도 시각을 고정하지 않은 새 바다 위의 상자 4개(잠김 25·50·80%, 납작한 뗏목 50%). PIE에서 상자가 수면과 같이 오르내리는지 본다 |
| WT-U0 | R4a 물속(새 바다, 수심 3 m)에서 위로 35° 올려다본다. 하늘이 약 97° 원(스넬 창) 안에만 굴절돼 보이고 밖은 전반사(깊은 물 색)다. 창 가장자리가 잔물결로 흔들린다. R4b 뒤에는 카메라~수면 경로의 물색 산란이 더해진다 |
| WT-U1 | R4a 물속 수평 시선(수심 1.5 m). 수면 아래쪽이 전반사로 어둡게 보이고, 앞쪽 해안 경사면이 보인다. R4b 뒤에는 전반사 영역이 깊은 물 색으로 차고 먼 지면이 물색으로 사라진다 |
| WT-U2 | R4b 카메라를 평평한 새 수조 수면 높이(y = 0)에 두고 수평으로 본다. 화면 가운데를 가로지르는 수면선 위는 물 위 수면·하늘, 아래는 물속 감쇠·산란이다. 수면선은 수면이 근평면(수 cm)을 가를 때만 보이므로 파도 바다 대신 수조를 쓴다. R4c 뒤에는 수조 바닥에 커스틱이 보인다. 물속 샷(U0~U2)의 밝기는 Auto Exposure를 켜고 판단한다(BL_Water 기본은 꺼짐, 물 위 기준 샷 유지) |
| WT-W0 | R6a 강 수체(`WaterBodyComponent` River + 스플라인, `WaterSurfaceMaterial`). 잔물결·무늬가 스플라인 흐름 방향으로 흐르고 굽은 곳에서 끊기거나 크게 늘어나지 않는다. 파도 시각이 고정되지 않아 움직임은 PIE·연속 캡처로 본다 |
| WT-W1 | R6a 강 물속(바닥 위 0.8 m). 수체 판정으로 물속 매질·감쇠·커스틱이 켜지고 위쪽에 강 수면 아랫면이 보인다. R4d 뒤에는 전반사 영역에 강바닥이 비친다. R6b 뒤에는 강 양옆 옆면(`VolumeDepth` 2 m)에서 물속 매질이 멈추고 그 너머는 물 밖 장면이 감쇠 없이 보인다 |
| WT-W2 | R6a 바다 수체에 평면 VS 머티리얼(`WaterSurfaceMaterial`)을 끼웠다. BodyType Ocean이라 파도가 출렁여야 하고 가장자리 마루가 컬링으로 잘리지 않는다 |
| WT-W3 | R6a 호수 수체에 파도 VS 머티리얼(`OceanSurfaceMaterial`)을 끼웠다. BodyType Lake라 평평해야 하고 바닥 체커가 비친다. R6b 뒤에는 앞 가장자리 아래로 물 옆면(`VolumeDepth` 2.5 m)이 보이고 그 뒤 바닥이 물색으로 감쇠된다(물 없는 바닥 띠가 사라짐) |

| ID | 항목 | 샷 | 실패 증상 |
| --- | --- | --- | --- |
| WT-01 | 해안 거품·깊이 페이드 | S1 | 하드 에지, 거품 단절, 지형이 수면을 뚫음 |
| WT-02 | 굴절·흡수 | S2 | 굴절 경계 깨짐, 깊이에 따른 색 변화 없음 |
| WT-03 | 프레넬·반사 | S3 | 반사가 각도와 무관, 하늘 색 불일치 |
| WT-04 | 하이라이트 | S4 | 깜빡임, 과포화 |
| WT-05 | 수면 종류 일관성 | S5 | 같은 조명에서 수면 3종의 색·밝기 기준이 서로 다름 |
| WT-06 | 수중 | S6 | 수면 아래 안개·산란 없음, 수면 경계 노출 |
| WT-07 | 강·지형 교차 | S7 | 이음매 틈, 흐름 방향 반대 |

**시간 고정 조사 결과 (2026-12-08)**
- 평평한 수면(`waterPS`)과 파도 수면(`wavePS`)은 `commonData.Time`을 쓰고, 이 값은 `TimeManager::GetTotalTime()`(앱 시작 후 누적, 일시정지·고정 수단 없음)이다. 파도 위상, 노멀 스크롤, 거품, 코스틱이 모두 이 값에 따라 움직여 **정지 캡처가 회차 간 같지 않다**.
- 바다 수면(`oceanVS`)만 예외다. `StaticMeshRendererComponent::customData.w`에 **음수 값**(`-t`)을 넣으면 파도 시각이 `t`로 고정된다. 단 `oceanPS`의 거품·리플·코스틱은 같은 고정 시각을 `WaveShading.x`로 받아 쓰므로 바다는 고정된다.
- `ShallowWaterSolver`는 시드가 없는 결정적 격자 계산이지만 `Step(dt)`가 프레임 시간에 의존하므로 정지 상태로 수렴하기 전에는 프레임마다 다르다. 샷은 초기 수심만 두고 `AddWake`·`AddWater`를 쓰지 않거나, 수렴 후 촬영한다.
- 결론: WT-04·WT-05(및 평평한 수면·파도 수면의 모든 샷)를 정지 비교하려면 렌더 시간 고정 수단이 필요하다. 후보는 (a) `ocean`과 같은 방식으로 수면 재질 `customData.w` 고정 시각을 `waterPS`·`wavePS`에도 도입, (b) 전역 렌더 시간 고정 설정. 바다는 이미 가능하므로 `BL_Water` 1차는 **바다 + 지형 접촉 + 굴절·프레넬 샷부터** 시작하고, (a)를 구현한 뒤 평평한/파도 수면 샷을 추가한다.

### 3.3 `BL_Material`

구성: 중앙 평탄 바닥 + 샷별 전시대. 모든 전시대에 같은 구체/평면 메시와 같은 조명을 쓰고 재질만 바꾼다.

조사로 확인한 재질 범위(`MaterialInterface.h`, `RHIBlendTypes.h`):
- 셰이딩 모델: DefaultLit, Unlit, Toon, Subsurface, ClearCoat, Cloth, Anisotropic, 프로젝트 모델 8~15(프로젝트 조명 셰이더가 있을 때만).
- 재질 도메인: Surface, Terrain, Decal, PostProcess. 블렌드: Opaque, AlphaBlend, Additive, Masked, Forward, Distortion 등.
- 이미 있는 재질(로컬): `Assets/Material/ReflectionLab/RL_Metal_R004~R060`(거칠기 9단계), `RL_Gold`·`RL_Emissive`·`RL_Cutout`·`RL_Checker`, `Assets/Samples/ShaderGraphLab/Materials`의 Aniso·Glass·DepthFade·Decal·ViewNormal·PostWarm 등. MA-S0의 거칠기 격자는 이 재질을 재사용할 수 있다. **모두 Git 밖**이다. 생성 스크립트가 이 재질을 템플릿으로 읽어 `BaselineLab/Materials`에 새로 만든다.
- 그래프 재질은 셰이더가 비어 있다가 머티리얼 에디터에서 컴파일·저장해야 보인다(`ShaderGraphLab/README.md`). 기준선에 쓰려면 컴파일된 상태로 저장해 둔다.
- 후처리 도메인 재질(`ML_PostWarm`)은 화면 전체에 영향을 주므로 후처리를 고정한다는 공통 규칙과 충돌한다. 이 씬에서는 제외하고 `ShaderGraphLab`에서 별도로 본다.

| 샷 | 보는 것 |
| --- | --- |
| MA-S0 | 거칠기 0.04→0.6 × 금속 0/1 격자(DefaultLit) |
| MA-S1 | 셰이딩 모델 비교: ClearCoat·Cloth·Anisotropic(±)·Subsurface·Toon 구체 나란히 |
| MA-S2 | 노멀 맵·시차 재질 |
| MA-S3 | 투명·유리·DepthFade(굴절, 정렬) |
| MA-S4 | Masked·양면 |
| MA-S5 | 발광 |
| MA-S6 | 그래프 재질 표본(Surface 도메인 3종 이상 + Decal 1종) |
| MA-S7 | 스킨드 재질(Fox) |
| MA-S8 | 천 재질 표현: Cloth 모델의 무늬 없음 vs 직조 텍스처(S1은 모델 단독 비교로 유지). 직조 노멀 맵은 아직 없어 Sponza 천 알베도로 임시 진행 |
| MA-S10 | 스킨드 캐릭터: 임포트한 모델을 에디터에서 배치(생성기는 라벨·샷만). 스키닝 G-Buffer·그림자·모션벡터·SSS 동작 확인 |
| MA-S11 | 피부(SSS): 머리 모델에 Subsurface 피부 재질. 귀·코 역광, 윤곽 번짐, 정반사 분리 확인 |
| MA-S12 | 천 세트: Cloth 구 4개(`BL_FabricSet_0~3`), 텍스처는 사용자가 채움 |
| MA-S9 | 눈(snow): 같은 흰 재질의 DefaultLit와 Subsurface를 구·더미로 비교, 어두운 판 위. 서브서피스 산란(SSSS) 켬/끔은 뷰포트 메뉴로 바꾼다. 역광 점광원은 직접 둔다 |

| ID | 항목 | 샷 | 실패 증상 |
| --- | --- | --- | --- |
| MA-01 | PBR 격자 연속성 | S0 | 거칠기 구간에서 급변, 금속 에너지 손실 |
| MA-02 | 셰이딩 모델 구분 | S1 | 모델 간 차이가 안 보임, 하이라이트 방향 오류(Aniso ±) |
| MA-03 | 노멀·시차 | S2 | 방향 뒤집힘, 시차 가장자리 늘어짐 |
| MA-04 | 투명 정렬·굴절 | S3 | 정렬 오류, 깜빡임 |
| MA-05 | Masked 가장자리 | S4 | 가장자리 앨리어싱, 반짝임 |
| MA-06 | 발광·블룸 | S5 | 색 틀어짐, 번짐 과다 |
| MA-07 | 그래프 재질 일치 | S6 | 에디터 미리보기와 Game View, 패키지 Client가 다름 |
| MA-08 | 스킨드 재질 | S7 | 변형 중 음영 깨짐 |
| MA-09 | 서브서피스 산란(SSSS) | S1, S9 | 켰을 때 윤곽 밖으로 번짐, 검은 테두리, 끄면 이전과 다름, 정반사 하이라이트까지 번짐 |

MA-07은 에디터 Game View와 패키지 Client(`Client.exe`) 두 곳에서 같은 샷을 찍어 비교하는 유일한 항목이다.

## 4. 샷 카메라 기록 (씬 제작 후 채움)

| 씬 | 샷 | 위치 | 회전 | FOV | 상태 |
| --- | --- | --- | --- | --- | --- |
| BL_Terrain | LS-S0 ~ S7 | | | | 미제작 |
| BL_Water | WT-S0 ~ S7 | | | | 미제작 |
| BL_Material | MA-S0 ~ S7 | | | | 미제작 |

## 5. 진행 순서

1. 조명 전환은 A안으로 결정(2절). 남은 선행 작업: 평평한/파도 수면의 시간 고정 수단 도입(3.2절 (a)), D2·D3 실제 값 확정.
2. 씬 3개 제작(에디터에서). 분야 순서는 변경 빈도가 높은 `BL_Water` → `BL_Terrain` → `BL_Material`.
3. 샷 카메라 기록(4절)을 채우고 이 문서를 갱신.
4. 현재 HEAD에서 R0 촬영(D1·D2·D3 × 샷). 회차 표에 커밋 해시와 작업 트리 변경 여부를 적는다.
5. 이후 렌더·재질·지형 변경 PR마다 해당 분야 씬만 다시 촬영해 개선/동일/회귀를 기록한다.

## 6. 범위 밖

- 이미지 자동 차이 검출·CI 연동: 수동 비교로 R0~R2를 돌려 보고, 반복 비용이 확인되면 별도 계획으로 둔다.
- 성능 측정은 스코어카드 동반 기록(샷별 GPU ms)을 따른다. 이 문서는 화질 비교 씬만 정한다.

## 7. 진행 기록과 검증 결과 (2026-12-08)

### 구현한 것
- **생성기**: `Tools/Scripts/generate_baseline_lab.py`. 씬 3개와 재질, 지형 레이어 에셋을 `Assets/Samples/BaselineLab/`에 만든다. 다시 실행하면 씬을 덮어쓰므로 에디터에서 손본 씬이 있으면 실행하지 않는다.
- **조명 프리셋 D1·D2·D3**: `Preset_D*` 그룹 중 하나만 Active로 켠다(2절 표).
- **구분용 글자 두 벌**: `Labels`(UI 텍스트 + `UIWorldAnchorComponent`)와 `Labels3D`(`WorldTextComponent`). 비교 결과 3D 쪽이 더 낫다고 판단했다(사용자 확인). 촬영 전에 둘 다 끈다.
- **엔진 추가**:
  - `UIWorldAnchorComponent`(`Engine/Source/UI/Public/`): `UIRenderSystem::OnSubmit`이 뷰포트 카메라로 월드 위치를 투영한다. UI 오버레이 패스에 카메라를 전달하려고 `Renderer::RegisterUIPass`를 추가하고 Game View, Scene View, Client가 사용한다.
  - `WorldTextComponent`(`Engine/Source/Sprite/Public/`): 문자열이 바뀌면 글자 비트맵을 다시 만들어 월드 빌보드 쿼드로 그린다. `SpriteRenderSystem::SubmitWorldText`가 제출하며, UI 텍스트의 비트맵 생성기를 `CreateUITextTexture`로 공개해 재사용한다. 빌보드 계산은 `ApplyBillboard`로 뽑아 스프라이트와 공유한다.
  - 로캘 키는 `Engine/Resources/Data/Localization/Engine.csv`에 추가했다.

### 실제로 확인한 것 (사용자 실행)
- 새 컴포넌트를 포함해 빌드한 에디터에서 `BL_Material` 로드 성공(이전 로드 오류 두 건은 원인 수정 후 해소: 다른 빌드 구성으로 실행, `SceneEntityReference`는 숫자로 저장).
- `Labels`가 월드 위치를 따라가고, `Labels3D`가 보인다.
- `BL_Material`에 사용자가 `BL_DefaultMaterial`, `BL_ParallaxMaterial` 인스턴스(Quixel 브릭)를 입혔다. 기본 `ParallaxDepth` 0.02에서는 시차 차이가 작게 느껴졌다.
- `MA-S1` 캡처 한 장 확인(아래).

### MA-S1 캡처 판정 (D1, 정지, `Saved/Screenshots/Game View_20261208_100600_604.png`)
정식 R0 캡처가 아니라 점검용이며, 사진 한 장으로 본 인상이다.

| 구체(왼→오) | 판정 | 비고 |
| --- | --- | --- |
| DefaultLit | 정상 | 비교 기준 |
| ClearCoat | 차이 작음 | 위쪽에 작은 하이라이트 점만 생김. 코트 세기·거칠기 조정 필요 |
| Cloth | 의심 | 빨강이 사라지고 분홍·연보라로 보임. 시트 색 `[0.8,0.8,0.95]`가 너무 밝아 베이스를 덮은 것으로 추정(미확인) |
| Aniso +0.8 / −0.8 | 방향 반전 확인 | 하이라이트가 고리형과 세로 줄로 서로 다르게 늘어남. 회색·흰색으로 보이는 건 하늘만 반사하는 환경 때문으로 추정 |
| Subsurface | 구분 불명 | DefaultLit과 거의 같음. 아래쪽에 계단형 경계가 있으나 효과인지 그림자 아티팩트인지 미확인 |
| Toon | 정상 | 2단 음영과 딱딱한 스펙큘러가 구분됨 |

- 양 끝 구체가 가로로 늘어나 보이는 것은 FOV 60°의 광각 왜곡이다. 같은 재질이 위치에 따라 다르게 보이므로 FOV를 줄이고 카메라를 뒤로 뺀다.
- 바닥과 하늘이 비슷하게 밝아 그림자와 구체가 배경에 묻힌다. 비교용으로는 대비가 부족하다.

### 미해결·결정 필요
- 바닥 재질을 18% 회색 정도로 낮출지(세 씬 공통 기준으로 기록), `MA-S1`의 FOV·카메라 위치, Cloth·Subsurface·ClearCoat 파라미터 값.
- `MA-S2`: `ParallaxDepth`를 0.06~0.1로 올리고 큐브를 비스듬히 본다. 생성기의 S2 구성(큐브 yaw 35°, 가까운 카메라)은 코드에만 반영했고 씬에는 적용하지 않았다.
- `MA-S6`(그래프 재질), `MA-S7`(Fox)는 비어 있다. `ShaderGraphLab` 재질 컴파일과 Fox 배치가 필요하다.
- D3(흐림)의 태양 세기는 임시값 0.15이다.
- 샷 카메라(4절 표)는 초기값이며 구도 확인과 기록이 남았다.
- `BL_Water`: 평평한 수면·파도 수면의 렌더 시간 고정 수단이 없다(3.2절). `BL_Terrain`: 높이·스플랫이 비어 있고 레이어 알베도는 임시 `DefaultChecker`이다.

### 미검증
- `BL_Water`, `BL_Terrain` 씬을 에디터에서 열어 보지 않았다.
- `WorldTextComponent`의 문자열 변경 후 재생성, 크기·색 변경, 컴포넌트 복제·되돌리기에서의 텍스처 캐시 동작.
- Masked 스프라이트가 디퍼드 3D 뷰에서 정상 합성되는지의 세부 확인(보이는 것은 확인됨).
- `Labels`가 F11 스크린샷에 합성되는지(끄고 촬영하는 규칙으로 회피 중).
- 편집 모드에서 `UIWorldAnchorComponent`의 좌표 방향(상하 반전 여부), `UIViewportPanel`·머티리얼 프리뷰의 UI 패스는 앵커 미적용.
- 빌드(`Editor`, `Client`), `GenerateLocalization`, 관련 CTest는 AI가 실행하지 않았다.
