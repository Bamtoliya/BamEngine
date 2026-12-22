# Temporal Upscaling (TSR / FSR / DLSS) 개발 계획

- 작성일: 2026-12-05
- 상태: **Phase 1·2·3 (AMD FidelityFX SDK 2.4.0 DX12 실연동) 및 Phase 4 Dynamic Resolution 구현·실환경 확인 완료 (2026-12-05) / DLSS 선택적 플러그인 대기**
- 관련 문서:
  - [RenderGraphPlan.md](RenderGraphPlan.md)
  - [RenderPipelineProfilePlan.md](RenderPipelineProfilePlan.md)
  - [RenderingDevelopmentPlan.md](RenderingDevelopmentPlan.md)
  - [BamEngineFeatureExpansionPlans-2026-11-26.md](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md) (`FP-15`)

---

## 1. 목적 및 현재 기반 분석

저해상도(예: 67% Quality, 50% Performance)로 씬을 렌더링한 뒤, 이전 프레임 히스토리·깊이(Depth)·모션 벡터(Motion Vector)·서브픽셀 지터(Halton Jitter)를 결합해 출력 해상도로 복원함으로써 **GPU 프레임 시간을 대폭 절감하면서 네이티브에 근접한 화질**을 얻는 것이 목표다.

### 1.1 이미 구축된 BamEngine 기반
- **Halton(2, 3) Jitter & 투영 행렬**: `Engine/Source/Render/Pipeline/Public/TemporalAA.h` (`HaltonSequence`, `TemporalJitterPixels`, `MakeJitteredCamera`, `SupportsTemporalAA`)
- **Temporal History**: `Engine/Source/Render/Pipeline/Public/TemporalHistory.h` (Ping-pong 인덱스, 씬/해상도 변경 및 카메라 텔레포트 시 자동 리셋)
- **Motion Vector**: `Renderer::RenderMotionVectors()` (`MotionVectorInfo`, 정적·스킨드·지형·반투명 대응)
- **내부 해상도 분리**: `RenderPipelineProfile::InternalWidth` / `InternalHeight` 및 `DeferredProfilePasses::Resize()`
- **RHI 배리어 배치**: `IRHI::ResourceBarriers()` + `DirectX12RHI::ResourceBarriers()`

### 1.2 도입을 위해 보강할 핵심 계약
1. **동적 Jitter Phase 수**: 업스케일 비율 $s = \text{DisplayWidth} / \text{RenderWidth}$에 따라 $\text{PhaseCount} = \text{clamp}(\lceil 8 \cdot s^2 \rceil, 8, 64)$로 확장.
2. **Mipmap LOD Bias 보정**: $\text{MipBias} = \log_2(\text{RenderWidth} / \text{DisplayWidth}) - 1.0$ (Native 100%일 때는 `0.0`).
3. **공통 추상화 (`IUpscaler`)**: `NativeTSR`, `FSR`, `DLSS`를 동일 인터페이스로 캡슐화하고, SDK 미설치·하드웨어 미지원 시 자동 폴백(`DLSS -> FSR -> NativeTSR -> Off`).
4. **UI 해상도 분리**: 게임 UI와 에디터 오버레이는 항상 출력(Display) 해상도에서 합성한다.

---

## 2. 아키텍처 설계

```mermaid
flowchart LR
    LowRes["저해상도 렌더링\n(RenderWidth x RenderHeight)\nHDR Color + Depth + MotionVector"] --> Upscale["IUpscaler::Dispatch\n(NativeTSR / FSR / DLSS)"]
    History["출력 해상도 History\n(DisplayWidth x DisplayHeight)"] --> Upscale
    Upscale --> Post["톤매핑 / 후처리\n(Display 해상도)"]
    Post --> UI["UI & 에디터 오버레이\n(Display 해상도)"]
```

### 핵심 타입 (`Engine/Source/Render/Pipeline/Public/TemporalUpscaling.h`)
- `EUpscalerBackend`: `Off`, `NativeTSR`, `FSR`, `DLSS`
- `EUpscalingQuality`: `Native` (1.00), `Quality` (0.67), `Balanced` (0.59), `Performance` (0.50), `UltraPerformance` (0.33), `Custom`
- `UpscalerDispatchDesc`: `ColorInput`, `DepthInput`, `MotionVectors`, `ReactiveMask`(선택), `OutputColor`, `RenderWidth/Height`, `DisplayWidth/Height`, `JitterOffsetPixels`, `DeltaTimeSeconds`, `ResetHistory`, `Sharpness`
- `IUpscaler`: `GetBackend()`, `Initialize()`, `Dispatch()`, `Reset()`, `Shutdown()`

---

## 3. 단계별 구현 로드맵

### Phase 1: SDK 독립 기반 (`TemporalUpscaling` 코어 + 동적 Jitter + 단위 테스트)
- `TemporalUpscaling.h` (`EUpscalerBackend`, `EUpscalingQuality`, `IUpscaler`, 해상도·Jitter Phase·MipBias 계산, 자동 폴백 정책)
- `TemporalAA.h`에 동적 `phaseCount` 오버로드 추가 (기존 `TemporalJitterPixels(frameIndex)` 하위 호환 유지)
- `TemporalUpscalingCheck` CTest 타깃 작성 및 통과

### Phase 2: 자체 Temporal Super Resolution (TSR) 셰이더 베이스라인 & 에디터 설정 연동
- 기존 TAA 패스를 확장해 `RenderScale < 1.0` 입력을 출력 해상도 히스토리로 업스케일(Catmull-Rom + YCoCg Variance Clipping + CAS 샤프닝)
- `GraphicsSettings` / `SceneViewportPanel`에 업스케일링 품질 프리셋 UI 추가

### Phase 3: AMD FidelityFX FSR 2.x / 3.x (DX12) 선택적 통합
- `BAMENGINE_WITH_FSR` CMake 옵션으로 선택적 연동 (`FSRUpscaler : IUpscaler`)
- Reactive Mask(반투명·VFX·수면) 및 샘플러 Mip LOD Bias 적용

### Phase 4: NVIDIA Streamline DLSS (선택적 플러그인) & Dynamic Resolution
- 선택적 DLL 플러그인으로 DLSS 연동, 미지원 GPU 자동 폴백
- `RHIFrameMetrics::TotalGPUTimeMs` 기반 선택적 Dynamic Resolution Scale

---

## 4. 완료 및 검증 체크리스트

- [x] **Phase 1**: `TemporalUpscaling.h`, `TemporalAA.h` 동적 Jitter 확장, `TemporalUpscalingCheck` CTest 통과 (2026-12-05 사용자 빌드·통과 확인)
- [x] **Phase 2**: 동적 Jitter Phase + `ViewportDeferredPipeline` 내부 해상도 스케일링 + `SceneViewportPanel` 업스케일링 품질 프리셋 UI (`Native`/`Quality`/`Balanced`/`Performance`/`UltraPerformance`) — 2026-12-05 사용자 빌드·테스트·GPU 프레임 시간 단축 및 화면 정상 확인
- [x] **Phase 3 (FidelityFX SDK 2.4.0 DX12 실연동)**: `CMakePresets.json` + `Engine/CMakeLists.txt` 무캐시 자동 탐색 및 DLL 복사, `FSRUpscaler` (`ffx_api` v4.1.2 `ffxCreateContext`/`ffxDispatch`/`ffxDestroyContext`), `RHI::RestoreDescriptorHeaps()` D3D12 힙 복원, `DeferredSceneRenderer`/`ViewportDeferredPipeline`/`SceneViewportPanel` 백엔드 선택 UI — 2026-12-05 사용자 `x64-ninja-debug` 빌드 및 크래시 없는 실환경 동작 확인
- [x] **Phase 4 (부분)**: `DynamicResolutionController` (`TotalGPUTimeMs` EMA + 히스테리시스·쿨다운) 및 `UpscalerFactory::QueryUpscalerSupport()`, 뷰포트 `동적 해상도 (자동)` + 목표 60/90/120 FPS UI — 2026-12-05 사용자 빌드·테스트·실환경 확인 / DLSS 선택적 플러그인 대기

---

## 5. AMD FidelityFX SDK 2.4.0 설치 및 활성화 가이드

`BAMENGINE_WITH_FSR`은 기본 `ON`이며, `ThirdParty/FidelityFX/`에 SDK가 있으면 자동 활성화되고 없으면 `NativeTSR`로 폴백된다.

1. AMD GPUOpen FidelityFX SDK 2.4.0 (MIT 라이선스)을 내려받아 `ThirdParty/FidelityFX/`에 압축 해제한다:
   ```text
   ThirdParty/FidelityFX/FidelityFX-SDK-2.4.0/Kits/FidelityFX/
   ├── api/include/         # ffx_api.h, dx12/ffx_api_dx12.h
   ├── upscalers/include/   # ffx_upscale.h
   └── signedbin/           # amd_fidelityfx_loader_dx12.lib/.dll, amd_fidelityfx_upscaler_dx12.dll
   ```
2. 빌드 시 `amd_fidelityfx_loader_dx12.dll`과 `amd_fidelityfx_upscaler_dx12.dll`이 자동으로 출력 디렉터리에 복사된다:
   ```powershell
   cmake --preset x64-debug -DBAMENGINE_WITH_FSR=ON
   cmake --build out/build/x64-debug --config Debug --target Engine Editor TemporalUpscalingCheck
   ```

---

## 6. FSR 화질 향상 후속 과제 (보류 — 별도 요청 시 착수)

현재 `FSRUpscaler`는 AMD FidelityFX SDK 2.4.0 (`ffx_api`)의 기본 DX12 업스케일링 디스패치까지 동작한다. 아래 5가지는 FSR 화질·고스팅 억제를 상용 수준으로 끌어올리기 위한 후속 항목이며, 별도 요청이 있을 때까지 보류한다.

1. **카메라 실파라미터 전달 (`cameraNear`, `cameraFar`, `cameraFovAngleVertical`)**:
   - 현재 `FSRUpscaler.cpp`의 고정값(`0.1f`, `1000.0f`, `1.0472f`) 대신 활성 `CameraBuffer`의 실제 Near/Far 클립 거리와 수직 FOV(라디안)를 `UpscalerDispatchDesc`로 전달해 깊이 선형화 정확도를 높인다.
2. **모션 벡터 부호·스케일 및 정지 픽셀 규약 검증**:
   - 현재 `TemporalMotion` 텍스처의 `NO_MOTION = 100.0f` 클리어 값과 UV 이동량 방향(`prevUV - currUV`)을 FSR `ffx_upscale` 기대 규약(카메라 이동 포함 전체 픽셀 모션 벡터, `NO_MOTION` 제거)과 1:1 정렬한다.
3. **Reactive Mask (`dispatch.reactive`) 연동**:
   - 반투명·파티클·수면·식생 알파 등 모션 벡터로 표현되지 않는 영역의 반응성 마스크(R8_UNORM)를 생성해 FSR에 전달함으로써 고스팅(잔상)을 억제한다.
4. **샘플러 Mipmap LOD Bias 적용 (`ComputeTemporalMipBias`)**:
   - 저해상도 렌더링 시 텍스처 샘플러에 $\log_2(\text{RenderWidth} / \text{DisplayWidth}) - 1.0$ 음수 Mip Bias를 적용해 텍스처 선명도를 네이티브 수준으로 복원한다.
5. **Pre-Exposure / Auto-Exposure 및 Jitter 부호 확인**:
   - 씬의 실제 Exposure 값(`preExposure`) 연동 및 Halton Jitter X/Y 부호가 FSR 내부 언지터 방향과 정확히 일치하는지 픽셀 단위 검증한다.
