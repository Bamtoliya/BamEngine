# Rendering Flicker Diagnostics — 실시간 Lighting 입력 분리 및 표시 프레임 검증

## 2026-12-23 사용자 재현 관찰 (추가)

- Release의 Nature/Sponza 큰 씬에서 간헐적인 어두운 그림자 잔류와 하늘빛에 가까운 밝은 점멸 두 종류가 계속 나타난다.
- 사용자는 30 FPS 제한에서는 뚜렷한 증상이 줄고 높은 프레임/뷰포트 포커스 시 증가한다고 보고했다. SerializeFrame을 끈 상태에서 약 36 FPS에서도 뚜렷한 점멸이 관찰되었고 다른 FPS에서도 약한 그림자 불일치가 존재한다. 따라서 60 FPS를 절대 재현 임계값으로 놓지 않는다.
- `r.DX12SerializeFrame true`에서 억제되고 false로 변경하면 즉시 재현된 사용자 관찰은 GPU 프레임 겹침 가설을 강화한다. 실제 FPS 매칭 반복시험과 동일 프레임 리소스/바인딩 식별 로그는 추가 검증 대상이다. Dynamic Sky IBL을 끄고도 발생했다는 사용자 관찰이 있다.
- Geometry pass ON/OFF에서 물 색이 기하 색상처럼 변하는 현상, Lighting pass 토글 후 일시 억제 가능성도 기록한다. 이것만으로 G-buffer, CSM UV, descriptor lifetime, fence 중 어느 하나를 확정할 수는 없다.
- 디버그/GPU 검증/캡처 중 재현이 사라지거나 로딩 지연이 발생했다. 정상 Release와 비교해야 하며, 진단이 버그를 가릴 수 있음을 전제로 한다.

- 대상: BamEngine 03_NatureAndWater / Sponza 등의 간헐적인 그림자 잔류 또는 청색 과노출(RF-01A/B).
- 상태: 원인 조사 중. 다음 도구는 해결책이 아니라 재현 순간의 진단 체계다.
- 참고: [Rendering Roadmap](https://app.notion.com/p/43190b2f7c8f81a7957ec7e396b1a32d), [개발기 03](https://app.notion.com/p/43e90b2f7c8f81148318ec69f4a4dd83).

## 1. 런타임 Lighting 진단

에디터 개발자 콘솔에서 r.LightingDebug N을 사용한다. CVar는 비영속, 개발 모드 전용이며 기본값 0(기존 렌더링)이다. 값 변경에는 shader hot-reload, PSO 교체, Shadow/Lighting pass 비활성/재활성화 또는 temporal history 초기화가 필요하지 않다. 진단 모드는 opaque Deferred Lighting 최종 소비 단계만 변경하므로 Forward/Water 등 다른 패스에 직접 적용되는 플래그는 유지한다.

| N | 동작 | 관찰 목적 |
|---|---|---|
| 0 | 정상 원본 | 재현 기준 및 복원 |
| 1 | 8개 진단 스트라이프, 프레임 슬롯 표식 | 동일 프레임에서 조명 단계 비교 |
| 2 | Directional CSM owner 무효화 | 생성된 CSM 소비 경로 분리 |
| 3 | Translucent shadow 샘플링 OFF | 투과율 아틀라스 영향 |
| 4 | Cloud shadow OFF | 구름 그림자 계산 영향 |
| 5 | Tiled light list 사용 OFF | 전체 광원 직접 순회와 비교 |
| 6 | Aerial Perspective OFF | opaque 거리 대기 합성 영향 |
| 7 | Raytraced/SSR reflection 결과 소비 OFF | 반사 합성 영향 |
| 8 | CSM/Spot/Point/RT shadow owner 무효 | 광원 그림자 계수 영향(구름 그림자는 별도) |
| 9 | GBuffer, ShadowDepth, Light/Tile buffers 및 Fog CBV 강제 재바인딩 | 중첩 compute 이후 기본 입력 바인딩 상태 검사 |
| 10 | 거리 Fog OFF | 거리 안개 영향 |
| 11 | IBL map 사용 OFF | 환경 반사·조명 처리 영향 |
| 12 | 깊이 증폭·world position·CPU/GPU 행렬 지문 | 카메라/CSM 상수와 GBuffer Depth 복원 경계 분리 |

모드 1에서 120픽셀 폭 띠가 반복된다. 좌→우:

1. 정상 합성 색.
2. RGB = 직접 그림자 계수, 구름 그림자 계수, 방향광 포함 여부.
3. RGB = CSM 광원 소유 일치, RT shadow 채널 일치, 투과 그림자 사용 플래그.
4. RGB = CSM atlas UV.xy, receiver depth.
5. RGB = 비바이어스 샘플 위치의 opaque depth, receiver depth, translucent transmittance. 실제 PCSS 필터 내부 bias/tap 전체를 읽는 것은 아니며 기준 샘플이다.
6. 직접광, 7. 간접광, 8. 거리 투과율.
- 얇은 시안/마젠타 가로 표식은 RHI frame-resource 슬롯의 홀짝이다. GPU 전체 프레임 번호는 아니다.
- 출력은 후처리/톤매핑을 거친 시각 진단이므로 원시 float GPU readback과 구분한다. 물·투명체가 띠를 가릴 수 있다.

### 모드 12 — 행렬 지문과 깊이 복원

띠 순서: 정상 색 / 깊이 증폭(R=128×(1-depth), G=frac(depth×4096), B=depth) / world position 색 인코딩 / GPU inverse view-projection 지문 / view matrix 지문 / CSM 0·1·2 지문. 동일 카메라·동일 픽셀에서 GPU 지문이 달라지는지 프레임 슬롯 표식과 함께 확인한다.

CPU 로그의 LightingInputFingerprint 행에는 View, Slot, InvVP, ViewMatrix, CSM0/1/2, Owner가 기록된다. 같은 뷰와 슬롯에서 CPU 값이 바뀔 때만 출력한다. 행렬 지문은 성분 순서와 무관하게 혼합한 32bit 값으로 충돌 가능성이 있으며 전체 행렬 원시값과 동등한 증거는 아니다. GPU 표시에는 낮은 24bit가 인코딩되고 후처리/색 변환이 적용될 수 있다. 정확한 숫자 대응보다 같은 슬롯/카메라에서의 안정성 확인을 우선한다.

- CPU 행렬 변동: CSM/Camera 생산 데이터 추적.
- CPU 안정적, GPU 행렬 지문 변동: 상수 버퍼/바인딩/프레임 수명 추적.
- 행렬 지문 안정적, 깊이 증폭 또는 world position 변동: GBuffer Depth, SRV, 위치 복원 경로 추적.
- 모든 진단 데이터 안정적인데 최종 화면 변화: 후처리·투명 합성 및 목표 타깃 확인.

### 권장 절차

1. 카메라 고정, r.LightingDebug 0, 발생 중인 증상과 설정 기록.
2. 문제 유형에 따라 1 (시각화), 2/3/4/5/9 (어두운 그림자), 6/7/10/11/9 (푸른 과노출)를 하나씩 비교.
3. 매번 0 복원 후 동일 조건에서 재발 여부 확인. 가능하면 0→N→0→N을 두 차례 관측.
4. 단순 pass OFF/ON, shader hot reload 이후 정상인 구간 또는 단순 VRAM 잔량만으로 해결로 판정하지 않는다.

## 2. 자동 이상 프레임 보존 도구

Tools/Scripts/capture_render_flicker.py (Windows + Python Pillow). OBS window capture가 이전 정지 프레임을 읽을 가능성이 있어, 실제 표시되는 지정 Editor 클라이언트 영역만 샘플링한다. 자동 포착은 **모니터 표시 프레임 샘플링**이며 비동기 GPU 원시 readback이 아니다.

~~~powershell
# 프로젝트 MCP bridge 활성화 상태에서 PID/클라이언트 경계 확인
python Tools/Scripts/capture_render_flicker.py --project I:\BamtoliyaGithub\BamEngineProjects\DemoProject --list-window

# bridge가 꺼졌다면 Get-Process Editor 로 확인한 PID를 --pid로 지정
# region은 Editor client 원점 기준 물리 픽셀 L T R B. 아래는 4K 화면 이전 레이아웃 예시,
# 현재 뷰포트 범위에 맞춰 수정 필요.
python Tools/Scripts/capture_render_flicker.py --project I:\BamtoliyaGithub\BamEngineProjects\DemoProject --region 608 164 3168 1604 --duration 60 --threshold 0.01 --label lighting_0
python Tools/Scripts/capture_render_flicker.py --self-test
~~~

저장 위치: 프로젝트 .bam/FlickerCaptures/<UTC timestamp>/. capture.json, samples.csv(샘플 시각·평균 밝기·MAD·이벤트 여부), summary.json, 이벤트 직전/직후 PNG, peak_before/after.png. 에디터 이동·최소화·가림이 감지되면 중단한다. 실제 샘플 수/시간과 중복 샘플 수를 별도로 적는다. 카메라 움직임이나 UI 변경은 거짓 이벤트가 될 수 있으므로 고정 카메라와 viewport-only ROI를 유지한다.

## 3. 완료 게이트

- 수정 LightingPS 및 커스텀 셰이더 예제 DXIL/SPIR-V 컴파일, C++ 변경 객체 컴파일.
- 전체 엔진 재빌드 후 콘솔 CVar 0~12 변경, 기본 화면 0 복귀/비영속 확인, Nature와 Sponza 재현.
- 측정 툴은 합성 동일·전체·절반 프레임 테스트 통과 및 실제 Editor 창 일치/가림 차단 검증.
- 다음 단계(필요할 때): GPU pass별 HDR/Shadow/GBuffer readback을 프레임 펜스와 연결해 실제 원시 float/자원 식별 로그를 같은 프레임에 보존. 진단이 결과를 변화시키지 않는지 별도 검증.


## DX12 Validation (2026-12-23)

PIX 2612.15 crashed four times with identical NVIDIA driver access violation (0xc0000005, read at 0x28, nvwgf2umx.dll+0x7c9a4a), including a new Sponza session with no TLAS/BLAS creation logged. This does not prove a common cause with the flicker. Use direct D3D12 validation without PIX to classify API misuse first.

1. Rebuild x64-ninja-release. Start Editor from its output directory (not via PIX).
2. First launch `Editor.exe --rhi dx12 --enable-bridge --dx12-debug`. CPU-side Debug Layer is enabled before device creation. `Editor.log` should contain `DX12 validation callback active (self-check).` and the requested mode `debug`.
3. Inspect `[Engine][DX12Validation]` warning/error messages: D3D12 ID, severity, category, full description. Save the stable baseline and any messages at the flicker timestamp.
4. If needed, restart with `Editor.exe --rhi dx12 --enable-bridge --dx12-gpu-validation` (enables Debug Layer plus GPU-Based Validation). This is slower and may change reproduction timing; compare separately. `gpu` is the requested mode, and the callback self-check must be visible again.
5. Launch without these flags to restore normal Release behavior. Shipping ignores the flags. Default Debug retains existing break-on-error behavior; explicit validation logs messages without enabling break-on-error. Unsupported layers/registration fail explicitly, not silently. If debug layer is missing, install the Windows Graphics Tools optional feature.

Expected runtime verification: (A) normal Release has no validation self-check; (B) debug mode has callback self-check; (C) GPU mode has callback self-check; (D) test Nature/Sponza without PIX, record any error IDs, then close normally. No intentionally invalid GPU commands are issued by the self-check. A clean validation run does not establish absence of a temporal race or renderer logic bug.

Implementation: `Engine/Source/Render/RHI/Platform/DirectX12/Private/DirectX12RHI.cpp` / `DirectX12RHI.h`. References: https://devblogs.microsoft.com/directx/d3d12-debug-layer-message-callback/ and https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-d3d12-debug-layer-gpu-based-validation.


## Frame overlap isolation (2026-12-23)

User observed flicker at 60 FPS and above, but not at 30 FPS in regular Release. Console log shows 07:06:55 cap 30, 07:07:19 cap 60, 07:07:30 cap 30, 07:07:56 cap 120. Reproduction observation is user-reported; actual FPS and repeated controlled trial are pending.

- `r.DX12SerializeFrame false` (default): normal two-buffer frame overlap.
- `r.DX12SerializeFrame true`: DX12 EndFrame waits on the same fence it just signalled after ExecuteCommandLists and Present, before returning. No extra signal, no GPU validation, non-shipping only, non-archived. Does not serialize an unrelated queue or prove correctness.
- Rebuild Release and restart without PIX/validation. Use the same scene, camera, VSync and render-thread configuration. At the reproducible 60/120 FPS cap, test false -> true -> false for equal durations. Record attained FPS and visual symptoms; if serialization drastically reduces actual FPS, compare regular mode with the same lower FPS cap. Suppression at matched actual FPS strengthens the GPU overlap hypothesis; persistence means investigate same-frame input, other queues/CPU, or time-dependent shader logic. This mode is a diagnostic, not a final fix.


## Lighting shader stage isolation (2026-12-23)

`r.LightingDebug` modes 13–26 are additional shader-side tests. Only the final lighting draw changes; producers stay enabled. Compare 0 -> test -> 0 on raw **Scene View_LightingColor** with fixed camera/focus and DX12SerializeFrame false. Record actual FPS; early return modes can reduce shader load and mask timing hazards. Normal mode 0 unchanged. Existing modes 1–12 preserved and CB layout unchanged.

| Mode | Isolation |
|---|---|
| 13 | Constant gray, no G-buffer read/coverage discard/lighting. |
| 14 | Raw diffuse RGB, coverage alpha < 0.01 marked magenta; no discard. |
| 15 | Raw encoded normal RGB. |
| 16 | Raw scene depth, encoded in three channels. |
| 17 | Skip contact shadow only. |
| 18 | Skip raytraced shadow mask/channel only. |
| 19 | Skip spot shadow evaluation only. |
| 20 | Skip point cube shadow evaluation only. |
| 21 | CSM single texel depth comparison, same projection/bias/cascade blending, bypass Gather/PCF/PCSS/transmittance. |
| 22 | Disable receiveShadow, including clouds, foliage back-shadow and raster/RT/contact. |
| 23 | Direct lighting + separated direct diffuse only, before distance effects. |
| 24 | Ambient contribution only, before distance effects. |
| 25 | Directional visibility including cloud (grayscale). |
| 26 | Light count/owner range: red = invalid relative to byte buffer capacity or owner index; otherwise count tint. Does not validate actual light content. |

For full screen input views use raw LightingColor, not post-processed output. A uniform mode 13 still alternating in the raw target points to the output path, draw coverage or binding/lifetime rather than light math. Mode 14 magenta flicker on normally opaque pixels points to G-buffer coverage/input; stable 14–16 plus unstable 25 or changed symptom 17–22 focuses shadow branches or their data. If 22 still flickers, check 23 versus 24 and existing 5/6/7/9/10/11/12. Stable diagnostic output is not proof when the heavy path stops reproducing.
