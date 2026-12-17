# 3D GPU Fluid 기반 볼류메트릭 연기/안개 설계 (VolumetricFluidSmokePlan)

- **작성일**: 2026-12-18 (기준 커밋: `2ca16d66`)
- **상태**: 완료 (`Phase F1~F4` 구현, 빌드·CTest 및 `NatureValley` 라이브 에디터 MCP 실환경 검증 완료)
- **상위 색인**: [Rendering 개발 계획 색인](INDEX.md)

---

## 1. 배경 및 목표

### 1.1 기존 구조와의 역할 분리
- **기존 `LocalFogVolumeComponent` (유지)**:
  - 절차적 3D 노이즈(`SampleFogClumpNoise3D`) + 씬 바람 이류(`WindComponent`) + 풍향 기울기(Plume Tilt) + 3-step 태양 자가 그림자 기반의 경량 안개/정적 연막 볼륨.
  - GPU 텍스처 메모리나 Compute 시뮬레이션 비용이 거의 없어, 씬 내 다수(최대 8개)의 배경 안개·원경 연막에 계속 사용한다.
- **신규 `FluidSmokeVolumeComponent` (본 설계 대상)**:
  - **로컬 3D 오일러 유체 격자(Eulerian Grid, Navier-Stokes Compute Shader)** 기반의 실시간 동적 연기/연막 시뮬레이터.
  - 엔진 코어는 **범용 3D GPU 유체 솔버·컴포넌트·레이마칭·인터랙터/강체 교란**까지 제공하고, 구체적인 연막탄 발사·지속 시간·전술 시야 차단 등 게임플레이 로직은 **클라이언트(게임 모듈) 책임**으로 분리한다.

### 1.2 보존 계약
- 기존 `LocalFogVolumeComponent` 및 `AtmosphereParams` ABI(816B)에 회귀를 주지 않는다.
- 씬에 `FluidSmokeVolumeComponent`가 없으면 Compute Pass와 3D 텍스처 할당을 전혀 수행하지 않는다(비용 0).
- 모든 유체 외력·이류는 `WindComponent.Direction` (`+windDir`) 기준과 일원화한다.

---

## 2. 컴포넌트 및 자원 예산

### 2.1 `FluidSmokeVolumeComponent`
위치 예정: `Engine/Source/Render/Atmosphere/Public/FluidSmokeVolumeComponent.h` (및 `Engine.csv` 로캘 키 등록)

| 속성 | 타입 / 기본값 | 설명 |
| --- | --- | --- |
| `IsEnabled` | `bool = true` | 컴포넌트 활성화 (`ComponentEnableMember`) |
| `GridPreset` | `EFluidGridResolution = Medium` | 해상도 프리셋: `Low (32³)`, `Medium (48³)`, `High (64³)` |
| `BoundsHalfExtents` | `vec3 = (4.0, 4.0, 4.0)` | 로컬 박스 반크기(m). `WorldTransform` 위치·회전 적용 |
| `DensityScale` | `f32 = 1.2` | 렌더링 광학 밀도 배율 |
| `FogColor` | `vec3 = (0.75, 0.78, 0.82)` | 연기 산란 알베도(색상) |
| `SourceOffset` | `vec3 = (0.0, -2.5, 0.0)` | 볼륨 로컬 공간 분출원 중심 |
| `SourceRadius` | `f32 = 1.0` | 분출원 반경(m) |
| `InjectionRate` | `f32 = 1.5` | 초당 밀도/온도 주입량 (`0`이면 기존 연기 소멸만 진행) |
| `Buoyancy` | `f32 = 1.8` | 온도 기반 수직 부력 계수 |
| `Vorticity` | `f32 = 2.5` | 소용돌이 보존(Vorticity Confinement) 세기 |
| `Dissipation` | `f32 = 0.985` | 프레임당 밀도·속도 감쇠율 |
| `UseSceneWind` | `bool = true` | 씬 `WindComponent` 자동 연동 여부 |
| `WindInfluence` | `f32 = 1.0` | 씬 바람 가속도 반영 배율 |
| `EnableInteractors` | `bool = true` | `FoliageInteractorComponent` / 이동 강체 속도 주입 여부 |

### 2.2 동시 활성 볼륨 예산 및 VRAM (64³ 기준)
- 동시 시뮬레이션 상한: **`MaxActiveFluidVolumes = 4`** (카메라 거리·화면 점유율 기반 우선순위 선택, 씬에 활성 볼륨이 있는 경우에만 지연 할당).
- 1개 볼륨당 3D 텍스처 7장(`Texture3D`, UAV + SRV):

| 버퍼 | 포맷 | `64³` VRAM | 용도 |
| --- | --- | --- | --- |
| `VelocityPing` / `VelocityPong` (2장) | `R16G16B16A16_FLOAT` | `2 × 2.0 MB = 4.0 MB` | 3D 속도장 `(vx, vy, vz, unused)` |
| `DensityTempPing` / `DensityTempPong` (2장) | `R16G16_FLOAT` | `2 × 1.0 MB = 2.0 MB` | 연기 밀도 `r` + 온도 `g` |
| `Divergence` (1장) | `R16_FLOAT` | `0.5 MB` | 속도장 발산 $\nabla \cdot \mathbf{u}$ |
| `PressurePing` / `PressurePong` (2장) | `R16_FLOAT` | `2 × 0.5 MB = 1.0 MB` | Jacobi 압력 솔버 핑퐁 |
| **합계 (1볼륨 / `64³`)** | - | **≈ 7.5 MB** | 4볼륨 동시 활성 시 최대 ~30 MB (`48³` 시 ~3.2 MB/볼륨) |

---

## 3. GPU Compute 시뮬레이션 파이프라인 (5-Pass)

모든 Compute Shader는 `Engine/Resources/Shader/hlsl/`에 배치하며, `[numthreads(8, 8, 8)]` (64³ 기준 `8×8×8` 디스패치 = 512 그룹)로 실행한다. 각 패스 사이에 `RHI::ResourceBarrierUAV`를 삽입한다.

1. **`fluidInjectCS.hlsl` (외력·소스·인터랙터 주입)**
   - 분출원(`SourceOffset`, `SourceRadius`) 내부에 밀도/온도 가우시안 주입 (`InjectionRate * dt`).
   - **부력**: $\Delta v_y += \text{Buoyancy} \cdot T \cdot dt$
   - **씬 바람 외력**: `UseSceneWind` 활성 시 `ReadSceneWindMotion`의 `+windDir * speed * strength * WindInfluence`를 볼륨 로컬 좌표계로 변환해 속도장에 가산.
   - **Vorticity Confinement**: $\boldsymbol{\omega} = \nabla \times \mathbf{u}$의 그래디언트 방향 $\mathbf{N} = \nabla|\boldsymbol{\omega}| / |\nabla|\boldsymbol{\omega}||$을 구해 소용돌이 복원력 $\epsilon (\mathbf{N} \times \boldsymbol{\omega}) dt$ 추가(수치 소산으로 사라지는 말림 디테일 유지).
   - **인터랙터/강체 교란**: `FoliageInteractorComponent`의 위치·반경·속도를 볼륨 로컬로 투영해 플레이어/물체가 연기를 통과할 때 연기가 좌우로 갈라지고 와류가 생기도록 속도·밀도 감쇠 주입.
2. **`fluidAdvectCS.hlsl` (이류 및 소산)**
   - Semi-Lagrangian 역추적(1차) + 옵션 BFECC(MacCormack) 보정으로 `Velocity` 및 `DensityTemp` 이류.
   - `Dissipation` 적용으로 자연스러운 소멸.
3. **`fluidDivergenceCS.hlsl` (발산 계산)**
   - 중앙 차분으로 $\nabla \cdot \mathbf{u}$ 계산.
   - **경계 조건**: 바닥면(`y = 0`)은 Solid No-slip/Slip 반사, 나머지 5면(측면·상단)은 Open 경계(밀도/속도 자연 유출)로 설정해 상자 벽에 연기가 갇히는 현상 방지.
4. **`fluidPressureJacobiCS.hlsl` (압력 투영 반복)**
   - 6-이웃 Jacobi 반복(권장 `12 ~ 16`회, 품질 옵션 최대 `20`회)으로 포아송 방정식 $\nabla^2 p = \nabla \cdot \mathbf{u}$ 근사 풀이.
5. **`fluidProjectCS.hlsl` (비압축성 속도 투영)**
   - $\mathbf{u}_{\text{new}} = \mathbf{u} - \nabla p$ 로 발산 성분을 제거해 질량 보존·와류 흐름 완성.

---

## 4. 렌더링 통합 (`AtmosphereEffect` & `postProcessAtmospherePS.hlsl`)

- **리소스 바인딩**: `AtmosphereEffect`가 활성 `FluidSmokeVolumeComponent`의 `DensityTemp` SRV(최대 4개)를 Bindless SRV 인덱스(`FluidVolumeData` 구조체 배열)로 `AtmosphereParams` 또는 전용 상수 버퍼에 전달한다.
- **레이-박스 교차 & 깊이 클리핑**:
  - 카메라 광선을 볼륨 로컬 좌표로 변환해 OBB/AABB 교차 구간 `[tNear, tFar]`를 구하고, 불투명 깊이(`gPosition`) 및 반투명 깊이(`gTranslucentDepth`)로 `distanceLimit`를 클리핑한다.
- **레이마칭 & 자가 그림자**:
  - `AtmosphereIGN` 지터 기반 `16 ~ 24` 스텝 레이마칭, `Texture3D` 하드웨어 삼선형 보간(`g_BindlessLinearClampSampler`)으로 밀도 샘플링.
  - 기존 `LocalFogVolume`과 동일한 **3-step 태양 방향 광선 마칭 + Dual-lobe Beer-Lambert + Powder 효과**를 `Texture3D` 밀도 샘플에 적용해 유체 말림마다 입체적인 자가 그림자를 표현한다.
- **소프트 에지**: 볼륨 박스 경계(예: 외곽 10%)에서는 부드럽게 감쇠해 박스 절단면이 드러나지 않게 처리한다.

---

## 5. 단계별 마일스톤 및 검증 기준

| 단계 | 범위 | 주요 산출물 및 검증 기준 |
| --- | --- | --- |
| **Phase F1** | 기반 · RHI · 컴포넌트 | **완료** (`DirectX12RHI` Texture3D UAV 바인딩, `FluidSmokeVolumeComponent`·리플렉션·`Engine.csv`, `FluidSmokeCheck` 빌드/CTest 통과) |
| **Phase F2** | 5-Pass Compute 솔버 | **완료** (`FluidSimulationManager` + `fluidInject/Advect/Divergence/PressureJacobi/ProjectCS.hlsl`, `WindComponent` 연동, 셰이더 컴파일·`FluidSmokeCheck` 통과) |
| **Phase F3** | 볼류메트릭 렌더링 통합 | **완료** (`AtmosphereEffect` `t5~t8, space3` + `s1, space1` 연동, `postProcessAtmospherePS.hlsl` OBB 레이마칭·자가 그림자·깊이 클리핑, `NatureValley` MCP 캡처 확인) |
| **Phase F4** | 인터랙션 · LOD · 성능 검증 | **완료** (`FoliageInteractorComponent` 속도 추적·연기 가르기, 난류 분출·MacCormack(BFECC) 보정·디테일 침식, 거리 스텝 LOD `12/18/24`, `FluidSmokeCheck` CTest 통과 및 `NatureValley` MCP `GrassInteractor` 연기 가르기·깊이 클리핑 실환경 검증 완료) |
