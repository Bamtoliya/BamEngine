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


## 2026-12-23 11:27 KST - small chest QA and diagnostic observer effect

- User reports intermittent brightness/shadow flicker even in the small chest scene; it disappeared again before inspection. Not a reproduced capture. Scene `BamAssetStudio_ChestGroupedQA`, 24 entities including environment, one directional light (intensity 3, shadow owner index 0), no skylight; Release DX12, GPU-driven active, `r.DX12SerializeFrame=false`.
- Live MCP bridge responded. 40 CPU-side `telemetry.inspect_lighting_buffer` calls over 2.67 s, frame indices 78486..79901, slot 0 sampled 22 times and slot 1 sampled 18 times. Both mapped light-buffer slots had valid header, zero padding, one finite light, stable shadow owner 0 and intensity 3. Does NOT prove the GPU read bound data correctly or that a flicker frame was sampled. No camera/pass/CVar mutation or GPU capture.
- Critical observer effect: `EditorBridgeTelemetry::HandleReadbackRenderTargetAsync` defers RPC steps, but each `SampleTextureRoiStats` in `TextureReadbackPng.cpp` calls `RHI::ReadTexturePixels` for the entire texture (not only the ROI). `DirectX12RHI::ReadTexturePixels` submits a separate direct-queue copy and calls `fence->SetEventOnCompletion(1, nullptr)` before mapping. The null event handle blocks until the fence completes; it serializes prior direct-queue work and can suppress a frame-overlap race just like the existing SerializeFrame test. A clean 16-frame ROI result is therefore not proof of a fix.
- Next diagnostic proposal: nonblocking, fixed-size ROI copies into a preallocated readback ring, recorded at specific producer pass completion; tag by frame ID, frame slot, view, resource/descriptor identity and fence. Poll only completed fences later (no waits, no per-frame resource allocation); drop sample if ring full. Compare same-frame GBuffer depth/diffuse/normal, shadow visibility, and raw LightingColor with frame-slot and descriptor provenance, retain a bounded rolling history of suspect frames. Start with the small chest scene and a fixed camera/normal overlap; compare sampling off/on at matched FPS. Existing synchronous screenshot/readback stays for ordinary screenshots, not timing reproduction. Root flicker cause remains unconfirmed.


## OBS reproduction: 2026-12-23 11:37 KST

Actual visual reproduction captured without engine GPU readback. Scene BamAssetStudio_ChestGroupedQA, Release DX12, fixed camera, OBS window capture (WGC), 1920x1080 at 60 FPS. Source video `I:/영상/2026-12-23 11-37-06.mp4` (~45.4 s; 2724 decoded frames; source contains editor window). `Saved/Captures/Flicker_OBS_1137_Peaks.png` and `Flicker_OBS_1137_Analysis.json` in DemoProject record visual sequences and every decoded frame ROI. OBS returned no additional render-skipped frames. Recording samples presented frames at 60 FPS, not every engine-rendered frame.

- 25 contiguous shadow-loss episodes / 32 decoded frames (1.17%), using shadow ROI luma >150/255. 18 episodes one recorded frame; 7 episodes two recorded frames.
- Example frame 702 (11.700 s): normal; 703 (11.717 s): entire chest shadow disappears, upper metal looks darker and front chest lighting changes; 704 (11.733 s): returns to normal. Similar intervals at 1.550, 7.300, 14.383, 15.700, 26.300 and 35.867 s.
- Shadow ROI median 122.60 normal -> 166.00 bad (same as lit floor). Floor outside shadow 166.07 -> 166.00; chest ROI 83.78 -> 85.89; sky visually stable. Supports a localized direct-light/shadow path issue rather than global exposure or camera motion. Geometry remains visible. No source-pass identification yet: shadow generation, shadow sampling, light/descriptor binding, and frame overlap remain candidates.
- Use this small scene for the next A/B (serialize false/true/false at matched attained FPS), and correlate frame-tagged asynchronous readback of shadow-map or RT visibility, G-buffer and raw lighting. Do not infer root cause from output recording alone. No engine settings or code were changed during recording. OBS temporary capture scene removed and original program scene restored.


## OBS + MCP controlled isolation (2026-12-23 11:40–11:48 KST)

Fixed chest QA camera, OBS window capture 1080p60, actual CVar values checked at each transition and restored. Each segment excludes transitions (0.2 s margin). Loss criterion: same shadow ROI >150/255 (normal median ~122.596, lost ~166.0); lit floor ~166.0 throughout. FPS estimate is engine frame counter delta / monotonic elapsed time, not video FPS. Separate analysis JSON records every sampled frame.

| Setting | Engine FPS estimate | Video frames sampled | Shadow-loss episodes | Lost frames |
|---|---:|---:|---:|---:|
| Baseline A | 518 | 877 | 8 | 9 |
| SerializeFrame true | 301 | 876 | 0 | 0 |
| Baseline B | 517 | 879 | 5 | 7 |
| GPU-driven false | 521 | 876 | 7 | 8 |
| Baseline C | 514 | 878 | 10 | 10 |
| LightingDebug 18 (skip RT shadow) | 520 | 877 | 10 | 10 |
| LightingDebug 21 (hard CSM) | 540 | 878 | 6 | 8 |
| Baseline D | 522 | 876 | 10 | 11 |
| FPS cap 280, serialize false A | 215 | 1177 | 0 | 0 |
| FPS cap 280, serialize true | 223 | 1176 | 0 | 0 |
| FPS cap 280, serialize false B | 214 | 1178 | 0 | 0 |
| Unlimited recovery | 532 | 877 | 16 | 18 |
| FPS cap 400, serialize false | 277 | 938 | 0 | 0 |
| FPS cap 500, serialize false | 336 | 938 | 0 | 0 |
| Unlimited recovery | 532 | 937 | 14 | 16 |

Evidence: OBS videos `I:/영상/2026-12-23 11-40-23.mp4`, `11-43-58.mp4`, `11-46-34.mp4` (same date/directory); DemoProject Saved/Captures `Flicker_AB_1140_Analysis.json`, `Flicker_AB_Matched_1144_Analysis.json`, `Flicker_AB_Sweep_1146_Analysis.json` and associated segment/visual comparisons.

Conclusions: GPU-driven, RT shadow sampling, CSM soft filter are not individually necessary for reproduction; this does not exonerate entire shadow pipeline. Serializing suppressed at 301 FPS, but nonserialized capped conditions at 214–336 FPS also suppressed. Thus the original SerializeFrame test does not isolate a fence bug from frame pacing. High actual frame throughput / no throttle is a strong reproduction condition for this scene, not a universal 336 FPS boundary (Nature/Sponza reported at slower speeds). No definitive root cause established. Prioritize low-overhead frame-tagged producer/consumer provenance: CSM atlas write/clear/draw count and cascade matrix/owner validity (`RendererPasses.cpp`, `Renderer.cpp`), binding of atlas t5 and CB b3 (`DeferredSceneLighting.cpp`), RHI descriptor/constant-buffer/texture lifetime and cross-queue ordering. Existing BeginFrame waits the reused swapchain slot's fence before resetting its dynamic arena, so do not simply assume missing BeginFrame wait. Check shared non-slot resources or same-frame invalid producer/consumer data; use nonblocking ROI capture to correlate bad visual frames. Next shader isolation candidates: lighting debug 9 (rebind inputs), 5 (untiled lights), 25 (directional visibility) under high-speed matched conditions. Baseline state restored: SerializeFrame=false, FPS cap=0, GPU-driven=true, LightingDebug=0.


## 2026-12-23 11:51 KST: code-path audit after OBS A/B

- Live `r.RenderThread=false`: dedicated CPU render-thread snapshot pipelining is not required for the currently reproduced bug (read-only current state, not a new toggle test). `Runtime.cpp:437–452` calls BeginFrame -> resource update -> submit -> Render -> EndFrame. `DirectX12RHI.cpp:719–800` waits for the current swapchain slot fence before resetting arenas. `RHI.cpp:116–143,172–221` allocates dynamic CB/instance uploads separately for `m_CurrentBackBufferIndex`; legacy SRV tables likewise occupy per-frame ranges (`DirectX12RHI.cpp:3191–3227`). No direct missing slot wait identified. Check escape paths/shared resources and actual provenance rather than adding a global wait.
- Producer: `Renderer.cpp:170–224` clears produced-shadow records each render and records successful shadow passes. `RendererPasses.cpp:61–82` skips if no light or no required draws; `:119–165` begins/ends the render pass; `:333–396` generates each cascade and publishes owner/matrices. **Concrete observability gap:** `RendererMeshes.cpp:218–237` suppresses a failed pipeline/material bind by clearing the batch and returning Success, while `RenderShadowJob` can mark the cascade owner valid if matrices were built even if casters were skipped. No evidence this happened during the recorded glitches. Count submitted, culled, actually drawn, skipped pipeline/material and clear/load operations per cascade and include pass/view/frame slot lineage. Avoid treating an empty legitimately lit atlas as a failure.
- Consumer: `DeferredSceneLighting.cpp:683–694` binds GBuffer/SRV shadow depth; `:776–790` copies authoritative producer matrices/owner; nested AO/RT/reflection computes run before final Draw `:1120–1127`. Diagnostic mode 9 `:1070–1109` rebinds base textures/light buffers after nested dispatch, mode 5 bypasses tiled list, mode 12 already logs matrix hashes per slot on changes. Target these modes at identical throughput.
- Shader: `lightingPS.hlsl:1280–1315` only computes shadow if ReceiveShadow and CastShadow and owner index (or RT channel) matches; otherwise 1. `:407–431` returns lit outside cascade range and `:278–312` projects into atlas, returns lit if out of bounds, or compares even in hard-CSM diagnostic. A full shadow disappearing is compatible with invalid owner, changed matrices/GBuffer depth, cleared/incorrectly bound atlas or corrupted flags; a static PCF tuning bug alone is less consistent with experiment mode 21. Guard nonfinite/degenerate projection and dimensions as diagnostic (do not silently hide failures), not a claimed fix.
- Next work: asynchronous preallocated ROI ring/compute metrics, same-frame CSM map coverage or draw evidence, producer/consumer resource ID and CBV/SRV descriptor provenance, GBuffer flags/depth, shader diagnostic visibility. Compare correlated bad/good frames at high FPS. The code-path audit found a definite diagnostic gap, not proven culprit; no engine or shader changes made in this audit.


## 2026-12-23 12:32 KST: first nonblocking C++ trace implementation

Implemented `RendererFlickerTrace.cpp` with fixed maximum 20000 rows per capture, per-swapchain-slot preallocated readback buffers, existing BeginFrame fence reuse (no new queue submission/fence wait), 8x8 color ROI copied after Scene View_LightingPass using `DirectX12RHI::CopyDiagnosticColorRoi`. Captures CPU-side intended producer/consumer atlas IDs, CSM owner and matrix/split/bias hash, per-cascade static batch candidate/actual draw instance/skip counts, and completed HDR ROI mean luma/finite pixels. Does not yet read the CSM depth atlas itself or prove the GPU descriptor points at the intended resource. Depth/stencil partial copy intentionally unsupported. Only DX12 synchronous CPU render-thread mode. First use commands via Editor Console or MCP telemetry.exec_console: `r.FlickerTraceStart 10000 0.55 0.77`, `r.FlickerTraceStatus`, then `r.FlickerTraceDump` once active=0 and pending=0. Coordinates are normalized to Lighting render target; choose an ROI inside the stable cast shadow. CSV in project Saved/Captures. Use high FPS and normal overlap; if no luma variation, OBS A/B and ROI placement must verify reproduction before interpreting. Release Editor build and ResourceHandleCheck, ConsoleRegistryCheck, AssetWorkerModelCheck 3/3 passed. Live trace and defect root-cause confirmation pending at time of this entry.


## Startup crash after trace build (2026-12-23 12:33 KST)

Two identical AV dumps at 12:33:32 and 12:33:45, active scene None, startup preload complete. Dump module Editor.exe base 0x7ff6c3650000 and exception RVA +0x11dc6f; exception params read address 0. Disassembly at RVA `11dc69` calls vtable offset 0x350; `11dc6f` dereferences returned RAX (null), followed by a second query of offset +9. This matches `ViewportDeferredPipeline.cpp:201` querying `GetCapabilities().SupportsCompute` (struct offset 0) and `.SupportsStorageTextures` (offset 9), not a running trace. Root cause strongly supported: previously added virtual RHI member shifted vtable indices while Editor objects were stale. `ninja -t deps` showed #deps 0 on Editor and engine objects, because direct-directory build omitted preset's English `VSLANG=1033` and MSVC emitted Korean showIncludes while Ninja expected English `Note: including file:`. The preset already configures this; use `cmake --build --preset x64-ninja-release` or explicitly apply VSLANG=1033 in manual builds. New object dependency count 204 verified with repaired compiler environment. Removed added virtual base member, made ROI copy concrete DX12-only, placed new Renderer state after all existing fields, rejected partial depth copies and guarded startup mid-frame trace. Invalidated only 177 relevant .obj/.pch inside selected build directory (no source or project assets deleted), rebuilding Release. Startup validation pending until rebuild and DemoProject open. No claim about original flicker cause from startup regression.


### 12:45–12:46 KST verification

Crash repair: clean compilation of selected Release Engine/Editor objects (192 scheduled steps) succeeded with English compiler includes. Ninja now records real dependencies (Engine unity_16: 139 incl. RHI.h/Renderer.h; Editor unity_21: 13; other headers tracked through PCH). Rebuilt `Editor.exe` PID 70068 opened DemoProject and chest scene, bridge ping on port 4650 succeeded, no new crash dump. Therefore startup regression resolved on tested configuration. New trace executed `r.FlickerTraceStart 6000 0.55 0.77`, completed 6000/6000, pending 0, dumped `DemoProject/Saved/Captures/FlickerTrace_17979975458571717.csv`. Only 444 Scene View Lighting renders occurred (remaining 5556 lacked lighting pass due view scheduling; do not treat them as sampled GPU frames), every sampled 8x8 ROI had 64 finite pixels and identical mean 0.187558656093. All sampled rows had producer/consumer owner 0, matching CPU atlas IDs and matrix hashes, 7 static drawn instances in each cascade, no silent batch skips. Observed engine frame-counter estimate ~194 FPS, not the problematic high-speed reproduction. Trace capability verified; original flicker not seen in this capture. Repeat high-FPS focused Scene View before judging hypothesized cause.

## 2026-12-23 13:02-13:07 KST: Nature scene live reproduction (confirmed)

- User reported visible flicker in 03_NatureAndWater. Stationary camera; OBS window-only capture `I:/영상/2026-12-23 13-03-03.mp4`, 1920x1080 at 60 fps, 2751 decoded frames. Affected region shows abrupt simultaneous cliff/grass shadow changes with water much less affected. 545 bright frames (19.8%), 158 bright/dark transitions. Mean displayed luma for cliff 71.35/93.24, grass 72.20/89.47, water 70.79/73.61, trace location 69.39/95.33. At worst transition ~24.8% of analyzed viewport pixels changed by >15 grayscale levels. A/B pair saved as DemoProject/Saved/Captures/NatureTrace_pair_651.png.
- Nonblocking GPU trace with 12000 requested rows, ROI .55,.77 (pixel 1051,825), saved DemoProject/Saved/Captures/FlickerTrace_17979988171585850.csv. 11822 valid rows (lightingSeen=1/copied=1/64 finite pixels). Two sharply separated states: 3102 dark (0.0224618-0.0238480 HDR linear mean), 8720 bright (0.0790746-0.0795795), 364 transitions. Both frame slots equally affected (dark slot0=1553, slot1=1549; bright slot0=4356, slot1=4364). No mismatch of directional owner=0, intended atlas native handle, or CSM matrix/split/bias hash on all 11822 sampled frames. Static candidate counts 102 per cascade, static batches/instances/skips all zero because this instrumentation does not cover GPU-driven/other submission pathways; not evidence that GPU drew zero casters. CPU metadata only, not proof actual GPU descriptor contents or depth atlas.
- Conclusion: visual bug originates no later than LightingColor output (not simply postprocessing/exposure). Fixed-camera producer/consumer CPU inputs and both swapchain slots show no state correlation. Next isolate directional visibility, CSM bypass, explicit SRV rebind, G-buffer depth; comparison on same camera/ROI. Actual shadow map samples vs reconstructed position and descriptor provenance still need evidence before root-cause fix.

### 13:07-13:09 KST: shader-path isolation (same Scene View ROI)
- Mode 25 (directional visibility): 1000 valid, 991 approx 0.07912-0.0792 and 9 exactly 1.0 at frames 965-973 on both slots. CPU producer and consumer CSM owners/hashes identical throughout. Proves actual directional visibility loss in the shader output.
- Mode 2 (CSM bypass, other paths still active): 1000 valid, 0.0791831-0.0792912, no two-state jump. This is the bright state of normal lighting, not a fix.
- Mode 9 (force base SRV/storage buffer rebind after nested dispatches): 1000 valid, 0.0790848-0.0792772; stable but all bright, so not evidence of correct shadow recovery; temporal sampling must be repeated.
- Mode 16 (G-buffer depth visualization): 1000 valid, all exactly 0.386122409254. No observed depth variation at the tested ROI. The depth diagnostic is encoded luma, not a raw whole-texture proof.
- Restored mode 0. Output is CSM-path dependent; next separate true atlas depth sample vs projection/descriptors.

### Additional 13:09-13:11 KST run
Mode 0 at ROI .27,.77: 1200 valid, 0.04240-0.04604; matrix hash changed midway (645 old/555 new) so not a fixed-camera A/B. Mode 1 sample strip at .27,.77 (raw atlas depth, receiver light-space depth and transmittance encoded into RGB, reduced to luma by trace): 1200 valid, 0.71614-0.73403 under the new camera/hash. Mode 0 at original .55,.77: 1200 valid, 0.01831-0.09957, but matrix fingerprints changed again with camera, therefore not comparable to the original baseline. Restored r.LightingDebug 0. Do not claim raw depth sample stability or descriptor rebind recovery on these unmatched runs. Next diagnostic should capture raw sampled depth/receiver Z/UV/cascade index/visibility (separate RGB/float values) simultaneously at the fixed ROI and capture actual producer depth coverage and final GPU descriptor-table binding; use the same existing async frame-slot readback without CPU waits. Current proved conclusion is CSM contribution loss, not a specific faulty line or synchronization fix.

### 13:11 KST user-confirmed ground truth correction
The user explicitly identified OBS frame 651 (bright) as NORMAL and frame 650 (dark) as ABNORMAL. All earlier terms "bright/dark" remain factual; interpretations as loss of a valid shadow must be reversed for this Nature viewpoint. The abnormal state is excessive/stale/incorrect CSM occlusion (not missing legitimate shadow), with raw HDR luma ~0.0225 versus normal ~0.0795 and directional visibility ~0.079 versus normal 1.0. In the 12k trace, abnormal dark=3102/11822 (~26.2%), normal bright=8720. In the OBS segment, dark=2206/2751 (~80.2%) and bright=545. Mode 2 (no CSM) yields normal brightness but removes legitimate shadow elsewhere and is not a solution. Mode 9 (forced SRV rebind) stayed in the user-confirmed normal state at this ROI for 1000 frames without explicitly disabling CSM; now a promising candidate, but repeat matched A/B/A and check intact valid shadows elsewhere before treating it as repair. Raw atlas coverage/actual bound SRV and receiver position still need verification.

## 2026-12-23 13:27-13:32 KST: repeated rebind A/B/A (not a root-cause fix)
- At one fixed CSM hash 5783146415091604564, normal mode 0 had 457/1500 HDR samples below .02 (min .0142291); mode 9 had 0/1500 below .02 (min .0238459). Camera subsequently changed; compare only within equal matrix hash.
- At new fixed hash 3162542668114770335, mode 0 first 210/860 samples below .045; mode 9 141/1500 below .045; final mode 0 564/1500 below .045. B remained bimodal (.02588-.06084); rebind reduced dark incidence in this sample but did not eliminate it. No causal claim about resource binding or performance from frequency alone; camera movement and inter-segment workload may differ. Diagnostic mode restored 0.
- Evidence files in DemoProject/Saved/Captures: FlickerTrace_17980001279078576.csv, _17980001748924726.csv, _17980002260116132.csv, _17980002750456080.csv, _17980003240777910.csv.
- Added source-only independent rebind modes 27 (CSM t5), 28 (G-buffer), 29 (light/tile storage buffers), 30 (fog CBV), 31 (sampler); mode 9 remains combined. Modes 27/28 set pass sampler too, so mode 31 controls that effect.
- Added modes 32 (raw CSM center depth, receiver depth, directional visibility in RGB), 33 (raw atlas UV and cascade), 34 (legacy pass t5 vs independently bound material-table t6 same expected atlas raw samples and directional visibility, RGB). Mode34 is a diagnostic comparison, not part of normal rendering. Identical raw samples in mode34 on a bad frame point toward atlas content/producer or comparison inputs; different samples with identical expected resource and dimensions point toward descriptor/binding. Center texel may not explain PCF samples across all neighbors; compare raw samples, receiver depth, UV, and hard CSM as appropriate.
- Trace now preserves RGB channel means, logical currently bound actual atlas native ID, CPU pass table descriptor provenance, table index and state after final Draw. Note: CPU provenance is still not direct GPU descriptor inspection. No added fence wait or base RHI virtual. HLSL compiled to temporary CSO with DXC ps_6_0 (91,160 bytes). Full C++/Editor rebuild and actual new diagnostic runs require new executable; no runtime validation of new modes yet. Keep original flicker unresolved, no workaround advertised as permanent resolution.

## 2026-12-23 15:06–15:10 KST: CSM dual SRV and diagnostic execution ambiguity
- User reported real flicker, then stable viewport. Fixed ROI .55,.77; producer and consumer matrix hash 2761174476762563532 throughout.
- Mode 34 (FlickerTrace_17980060568464215.csv): 1500 valid; 1176 R=G approximately .62524–.62528, B .1373–.1405. 324 anomalous frames RGB (.03533–.03850, .02891–.03192, .02323–.02549), evenly split slots 0/1 (162 each); atlas/provenance IDs 2276051783632, owners 0, matrices unchanged. All anomalous frames in first 344 frames. Max absolute mean R-G .00675.
- Mode 32 (_17980060854913218.csv): 1500 stable (R .62524–.62528, G .62508–.62516, B .1373–.1405). Mode 13 (_17980061162009746.csv and _17980061571253916.csv): 1000/1000 each exact .25/.25/.25; repeated 34 (_17980061366763478.csv): 1000 stable matching. Normal mode 0 (_17980061775730518.csv): 1000 RGB distribution closely matches mode34 anomalous frames, **suggesting normal lighting rather than a trustworthy pair of raw depth samples**. Cannot establish an SRV fault from the initial difference. Restored mode 0; user reports stable view.
- Next diagnosis: add GPU-output alpha tag encoding mode and frame-slot to modes 13/32/34; count tagged pixels and unequal R/G pixels before averaging, capture expected CPU mode, CPU mapped CBV word, actual CBV GPU address and pipeline identity after Draw. This separates wrong diagnostic branch/overwritten target from raw atlas mismatch. Unbind independent diagnostic atlas slot after the draw. Source only; no runtime verification until rebuilt. Root cause is still unresolved.

## 2026-12-23 15:13–15:18 KST — Bright/sky-blue flicker, separate from dark shadow case
User reported brighter sky-like flicker at new fixed camera. All traces had producer/consumer matrix hash 11964938285013649064, atlas 2276051783632 CPU provenance and state 128, same owner.
- Baseline mode 0 (_17980064603184138.csv): 47/700 bright RGB approximately .192/.305/.409, ordinary .010/.009/.007. Direct-only 23 (_17980064807819969.csv) 46/700; ambient-only 24 (_17980065011847524.csv) 31/700; directional-visibility 25 (_17980065217414640.csv) 76/700; dual SRV 34 (_17980065422335343.csv) 50/700, all essentially the same sky-blue RGB. Baseline repeat _17980065626803036.csv. GPU frame slots both impacted.
- G-buffer albedo/coverage 14 (_17980065921665305.csv) 62/700, normals 15 (_17980066128203790.csv) 73/700, raw-depth 16 (_17980066332387991.csv) 146/700 with same sky-blue output. Mode 16's anomalous RGB cannot be its expected depth encoding for valid normalized depth (R >= 1-B).
- **Constant-output mode 13**, before every G-buffer read / lighting branch, failed 210/700; normal was exactly .25/.25/.25, anomalous .193/.305/.409. Baseline mode0 repeated _17980066720424645.csv. This rules out lighting math, single CSM, G-buffer interpretation or unlit early-return alone as the cause of the bright case, assuming correct readback pass identity.
- Mode13 fixed-view crossover: normal overlap 119/800 (_17980067079495828.csv); serialized frame 0/800 (_17980067308661596.csv); overlap again 212/800 (_17980067536155436.csv); overlap with GPU-driven disabled 175/800 (_17980067763953738.csv). All same matrix hash. Restored original r.DX12SerializeFrame=false, r.gpudriven=true, r.LightingDebug=0. Timing-sensitive with frame overlap, not GPU-driven-only; root cause is not yet identified.
- Next source diagnostics: write independent GPU signature to existing MRT1 alongside MRT0 branch tag; capture both 8x8 ROIs into separate 2048-byte regions of a single per-frame readback buffer, preserving async fence behavior. Record last CPU OM color-binding native IDs, copy-source IDs, CBV and pipeline provenance. Mode35 outputs the same constant as mode13 with an explicit OM MRT rebind before Draw. Compare 13 vs 35 at the same camera. If MRT1 signature remains correct while MRT0 is blue, investigate color target overwrite/aliasing; if both markers lost, investigate final pipeline/CBV/target state and readback provenance. Source changes require rebuild. These are diagnostic changes, not a claimed fix.

## 2026-12-23 15:33–15:38 KST: Sponza dual-MRT GPU witness
- New Release confirmed mode35. Sponza fixed matrix hash 10035006947383115641. Normal mode0: 68/800 bright in _17980076365305887.csv (normal .407/.101/.032, bright .687/.359/.281); repeat _17980076776351905.csv 126/800 bright.
- Mode13 _17980076447615919.csv and _17980076611981923.csv: all 800/800 each exactly .25/.25/.25 and MRT0+MRT1 tags correct; mode35 _17980076530069591.csv: 1/800 anomalous frame 412, both tags 0/64, RGB .68654/.35942/.28105, MRT0 alpha 1 and MRT1 alpha 0, CPU expected and actual word 291, CBV address 182851072, pipeline 2095526215600, actual CPU-bound and copied target IDs matched neighbors. Explicit MRT rebind not a fix.
- Mode34 _17980076693896999.csv: 97/800 anomalous, both tags 0; other 703/800 tags 64/64 and raw R/G both 1, B 0. On all sampled frames CPU mapped mode matched, MRT bindings matched copied IDs, same camera hash. Therefore prioritize loss of diagnostic execution / both MRT outputs, not direct CSM texel mismatch.
- Mode34 parallel _17980077859778749.csv: 35/1000 dual marker losses; serialized _17980078024129955.csv: 0/1000; parallel again _17980078127232453.csv: 47/1000. Settings restored.
- New targeted diagnostic: independent already-bound CameraBuffer (unused WorldStampPadding) supplies magic and exact lighting debug word including unique per-draw sequence. Pixel shader compares its GPU-read camera and lighting CBV words before any other return; explicit mismatch color encodes observed GPU lighting mode, slot, nonce, and MRT1 counts witness mismatch/missing. Mode36 is the same dual SRV workload as mode34 but binds lighting CBV from the existing separate per-frame instance upload allocator (256-byte aligned, fenced slot lifetime). Mode37 normal lighting uses the separate allocator, no debug shading. Compare 34/36 and 0/37 in a new Release build. No claim of root cause until these results are obtained.


## 2026-12-23 15:50–15:55 KST — Sponza independent CBV allocator and unconditional shader probe
- New fixed camera matrix hash 12648182398746426818. Baseline mode0 _17980086723695189.csv: 17/1000 alternate RGB ~.811/.711/.620 versus typical ~1.089/.684/.321. Repeat mode0 _17980087257283552.csv: 86/1000 alternate.
- Mode34 standard lighting CBV ring _17980086826516148.csv: 13/1000 lost both markers. Mode36 independent instance upload allocator _17980086928919866.csv: 6/1000 lost both markers. Mode34 repeat _17980087031672368.csv: 19/1000 lost both markers. Mode37 normal lighting independent allocator _17980087134305052.csv: 11/1000 alternate RGB. CPU mapped words matched in all diagnostic frames, GPU CBV mismatch and witness-missing markers both zero on bad frames; both diagnostic outputs absent. Separate lighting CBV allocation alone is not a fix. Native CBV addresses confirmed different across old/new allocator; same pipeline and RTV.
- Temporary shader-only hot reload (reversible, original preserved): wrapper calls original lighting function, writes computed color to MRT1 and unconditionally writes fixed HDR (0.25,0.25,0.25,0.5) to MRT0, regardless of debug mode. GPU confirmed 200/200 then 2000/2000 exact constant at same view (_17980088216493090.csv and _17980088418461178.csv). Normal shading retained for second MRT, but its RGB was not sampled by this diagnostic; cannot claim normal underlying shading was stable.
- Original source restored byte-for-byte (SHA256 prefix 05240c41d8c2), hot-reload verified by original RGB and alpha. Restoration: 200/200 and additional 2000/2000 typical RGB (_17980088489270182.csv, _17980089121773876.csv), no alternate mode. CPU PSO native identity changed 1696648645504 -> 1986505273296 (temporary) -> 1986505287984 (restored); RTV and CBV addresses stayed the same. The original bug temporarily disappeared after hot-reload/PSO recreation. This is a correlation, not a confirmed pipeline-cache root cause. Runtime CVar restored to mode0.
- On recurrence, before any shader hot reload, capture original PSO/CBV/targets and compare normal output. If still reproducible, hot-reload an unconditional witness that outputs GPU-observed camera and lighting words in MRT0 with fixed alpha, retaining original calculation in MRT1; compare with matched baseline. Test shader/PSO recreation without changing output and distinguish new PSO vs mere timing effects. Do not treat serialization, hot reload, or isolated allocation as a final fix without repeated matched validation.

## 2026-12-23 15:56 KST: Recurrence and GPU-observed CBV witness
- Fixed Sponza camera matrix hash 11704582819417131853. Baseline mode0 (_17980090084512379.csv) 15/800 bright; mode34 (_17980090166101244.csv) 16/800 dual MRT-marker losses, CPU word intact and no mismatch/missing marker.
- Temporary wrapper retained original lighting calculation in MRT1, unconditionally encoded GPU-observed lighting and camera CBV mode bytes, full-word agreement and camera magic in MRT0. Mode34 (_17980090237002009.csv, _17980090438877410.csv): 200/200 and 2000/2000 exact R=G=.1328125, B=1, A=.75; MRT1 original branch alpha indicated both frame slots. Original shader restored byte-for-byte (SHA256 05240c41d8c20367dc1c2343488941ea9592675a6e928aae28b58ae2e62f883); mode0 (_17980090570328385.csv) 17/800 bright recurrences. Same RTV, native PSO 1986505287984 (original) vs 1986505283088 (wrapper), original PSO reused after restoration.
- A/B/A demonstrates sensitivity to shader/PSO workload; it does not prove a compiler defect, nor exclude GPU synchronization or memory lifetime bugs. Current settings restored to normal lighting, normal frame overlap.
- Next diagnostic: unchanged engine lighting source compiled with DXC ps_6_0, main, _DX12_=1 (93,072-byte DXIL; generated local file Shader/bin/dxil/lightingPS_dxc_diagnostic.cso). Added non-shipping DX12 CVar r.LightingAltDXC (default false); switches only the engine lighting PS, not a project override. Confirm actual active shader from the 'Lighting compiler diagnostic: active=' log, then compare normal/DXC/normal in modes 0 and 34 at fixed camera with serialization false. Source changes not yet rebuilt or run; regenerate local binary if shader source changes. If the alternate path is also unstable, continue investigating command list/state or GPU resource lifetime. Do not infer final resolution from a change in recurrence rate.

## 2026-12-23 16:05-16:09 KST: Nature, alternative DXC compiler and frame serialization
- User rebuilt Release and reported visible recurrence. New CVar verified, fixed scene/view, same shadow matrix hash 11897965861566811650. All 4,800 samples valid, CPU expected/actual CBV words and bound/copied MRT IDs matched, native PSOs 2834401340704 (normal Slang) and 3122493643424 (DXC). Editor log confirmed active=DXC/normal.
- Mode0, frame overlap: Slang 150/800 dark RGB (~.02,.02,.02 versus .04,.04,.03) _17980095563116656.csv; DXC 0/800 _17980095771095406.csv; Slang repeat 112/800 _17980095980740134.csv.
- Mode34, frame overlap: Slang 99/800 lost both MRT markers _17980096197355802.csv; DXC 144/800 lost both _17980096397407921.csv (normal-light RGB .04,.04,.03); Slang repeat 147/800 _17980096576930526.csv. Both frame slots affected. No GPU mismatch or camera-witness-missing markers on anomalous frames. Thus DXC normal mode's stable RGB is not evidence of a fix; both compilers lose markers.
- DXC mode34 serialization true 0/600 dual-marker losses _17980097137377244.csv; false 206/600 _17980097278236358.csv. Matrix hash unchanged. This reproduces the frame-overlap sensitivity even under the alternate compiler.
- Settings restored: r.LightingDebug 0, r.LightingAltDXC false, r.DX12SerializeFrame false. Exact root not proven. Prioritize isolating frame-overlap resource/command lifetime and distinguishing lost shader output during Draw from any subsequent draw/copy. A minimal render-only reproducer should preserve the asynchronous frame slots and separate the graphics draw from upstream/downstream effects; avoid further speculative shader math changes. DXC is not a valid general workaround.

## 2026-12-23 16:12 KST: Paired draw/end-pass capture (implementation, not yet run)
- Added optional fourth argument to r.FlickerTraceStart (pairDraw=0 default). With r.LightingDebug 34 and serialization false, compare end-only (r.FlickerTraceStart 800 0.55 0.77 0), paired (same command ending in 1), then end-only again. Preserve fixed view. Use the same compiler for all three.
- Immediately after Draw(3), TraceLightingDraw retains CPU provenance, verifies both bound MRT IDs and no depth attachment, temporarily unbinds OM and records 8x8 GPU readback copies of both MRTs into two extra aligned ranges of the existing per-frame fenced readback buffer. The DX12 pass is logical (no native BeginRenderPass); restores texture states and MRT bindings without ending/restarting the pass. Existing end-pass copy remains unchanged. Read both sets after the same slot fence; no extra CPU/GPU waits.
- CSV adds lightingDrawCount, drawCopied/drawScatterCopied, finite counts, draw-side tag counts, mean RGBA and exact pixel difference counts comparing draw vs end. Only interpret pairs with one draw, matched native texture IDs/ROI/format, both copies valid and 64 comparable pixels per MRT. If early tags are present and later tags lost, investigate commands between these points; if both copies already missing, investigate input/draw path. Earlier transition/OM changes may perturb timing; if paired mode suppresses the problem while end-only reproduces, treat as a timing clue, not a fix.
- Source-level checks only. Use x64-ninja-release, not Debug, since the latter masks the issue. No normal shader math or frame serialization defaults were changed.

## 2026-12-23 16:20-16:23 KST: Sponza paired capture localizes fault to lighting draw
- User rebuilt Release and reported visible flicker. Fixed view shadow matrix hash 6727929637217409854; normal Slang and serialization false. Mode34 end-only 26/800 dual-marker losses _17980104643236172.csv. Paired mode34 _17980104731262324.csv: 27/800 losses, every loss already present in Draw-immediate sample; all 800 rows had 64 compared pixels and zero different pixels in both MRTs. End-only repeat 50/800 losses _17980104819788005.csv. Paired normal mode0 _17980104908237219.csv: 55/800 gray alternate output (~.584,.581,.584 vs ~.530,.336,.166), also present immediately after Draw, with both MRTs pixel-identical to pass end in all 800 samples. This excludes a later overwrite within that pass for these captured cases; it does not independently verify G-buffer or GPU input bindings.
- Source review identified two non-diagnostic early returns before mode34: Unlit from gNormal.a packed shading model, and ProbeGI.DebugView. This could explain lost mode34 tags without a stale debug-mode CBV. Do not assert wrong branch until measured. Temporary alpha-only markers for Unlit (.125), ProbeGI (.375), normal final (.625), preserving HDR RGB. Hot reload mode34 _17980105392587845.csv (800/800 expected tags); mode0 _17980105481189835.csv (800/800 regular final marker .625, expected RGB). No recurrence while probes active, so neither alternative branch established. Restored original HLSL byte-for-byte SHA256 05240c41d8c20367dc1c2343488941ea9592675a6e928aae28b58ae2e62f883. Post-restore _17980105619858820.csv 800/800 normal RGB, PSO changed. Again hot reload or elapsed timing may transiently suppress symptoms; not a fix.
- Next targeted test for this Sponza gray case: read actual G-buffer normal alpha (packed flags/shading model), albedo, emission at the same ROI before and after the lighting draw without changing shader PSO; compare to gray HDR. Record CPU t0/t1 bindings and table identities if producer correct but consumer shader differs. Distinguish other prior Nature constant-mode failures (which bypass G-buffer) from this branch hypothesis. No root cause declaration.

## 2026-12-23 16:24-16:26 KST: Sponza new view, user-confirmed normal dark appearance
- New fixed view shadow matrix hash 1914384119764854980. User explicitly corrected that the DARK mode0 RGB (~.389,.261,.140) is normal, BRIGHT (~.790,.499,.247) is abnormal. Do not classify by majority or by magnitude alone. Mode0 first _17980106593665482.csv 726/800 bright, repeat _17980106906805873.csv 762/800 bright, later _17980107397567241.csv 996/1000 bright. Paired samples matched at Draw and pass end for all rows.
- Mode14 (albedo, before Unlit and all shadow math) _17980106666938659.csv: 780/800 expected raw diffuse RGB (.386,.378,.373), 20/800 instead the normal dark-lighting RGB (~.389,.261,.140). These are missed diagnostic branches, not 20 visual flicker frames; CPU debug word and native target IDs match. Mode15 normal RGB 800/800 stable _17980106739798209.csv. Mode34 _17980106823255833.csv: 52/800 both diagnostic markers missing, all with normal dark lighting RGB; early and end copies always match. Mode13 constant early return 1000/1000 correct _17980107121561178.csv; mode16 raw depth 1000/1000 correct _17980107253353273.csv. Same PSO and no shader source changes.
- Conclusion: debug branch can fail even before Unlit or shadow calculations (mode14). For this view, distinguish the bright visual failure from diagnostic-mode loss, which yields visually normal dark lighting rather than bright. Stable constant/normal/depth tests do not establish the root; actual GPU debug-state/binding plus raw G-buffer comparisons remain necessary. Runtime mode restored to 0.

## 2026-12-23 16:29 KST: Corrected spatial classification from direct editor-window capture
- User clarified that the wall behind the transform gizmo is the region that brightens abnormally. Previous 0.55,0.77 ROI sampled the foreground floor, not that wall. Do not classify earlier floor traces based solely on the user-described recess brightness; the regions change in opposite directions. The earlier 726/800, 762/800 and 996/1000 counts denote bright FLOOR frames, not verified abnormal visual frames.
- Direct editor-window capture (Saved/Captures/GizmoRecessCompare_1629.png): 55 samples; normal dark recess screen mean RGB intensity 39.8/255, bright gray recess 87.2/255; simultaneous floor mean 144.8 vs 119.9. Contact sheet shows the whole recess changing gray/bright while foreground floor and shadows get darker. No camera move, same shadow matrix hash. This confirms spatially opposing changes, not global exposure alone; separate native ROI trace is not frame-aligned to desktop screenshots.
- New ROI 0.52,0.43 behind gizmo, same view, normal shader and paired capture _17980109932095277.csv: 926/1200 dark recess (~.028,.021,.017), 274/1200 bright (~.090,.096,.102); early/end matched. Next use this specific ROI plus floor in future simultaneous frame capture, and inspect local/direct/ambient inputs separately. Exact cause remains unresolved.

## 2026-12-23 16:32 KST: Recess-targeted component isolation and next build
- Normal wall RGB ~(.027,.021,.017), visual gray failure ~(.089,.095,.100). Frame overlap mode0 _17980111666688226.csv 23/600 bright, serialized _17980111763224117.csv 0/600 bright, overlap repeat _17980111828488217.csv 12/600. Same shadow matrix hash 1914384119764854980, every paired ROI identical at Draw/end.
- Mode23 direct-only: 584/600 black expected, 16/600 gray recurrence _17980111894592484.csv. Mode24 ambient-only: 580/600 expected ~(.026,.018,.012), 20/600 same gray _17980111959979042.csv. Mode25 directional visibility: 593/600 black, 7/600 same gray _17980112026390146.csv. Mode2 no CSM 16/600 gray _17980112092500118.csv; mode19 no spot shadow 18/600 _17980112157870312.csv; mode20 no point shadow 15/600 _17980112223536419.csv; mode22 all shadow factors off 3/600 _17980112284089520.csv. Mode26 light header 600/600 expected 5 lights _17980112339441641.csv. Counts based on raw ROI, not screen average. This rejects a single shadow factor as sufficient explanation of the gray case; unexpected branch output is independent of which component requested. Settings restored.
- Code added captureLevel=2 in r.FlickerTraceStart: preserves paired output, copies CPU-bound GBuffer t0..t3 (albedo, normal including packed alpha, PBR, emission) in the same frame; records native IDs, exact ROI hashes, means, Unlit counts. GPU command-list copies of 1776-byte Camera CBV, 656-byte Lighting CBV, first 1024 bytes of upload LightList SRV compare CPU-mapped and GPU readback hashes after that slot's fence. Verify copy masks 15 and 7, valid finite pixels, matched PSO/ROI; raw upload copy verifies GPU-visible bytes at copy time, not the actual shader root register or SRV descriptor. If hashes disagree, localize upload lifetime; if GBuffer changes, inspect Geometry and resource bindings; if stable, prioritize draw/root state.
- Added optional r.DX12LightingFullRebind (default false) to force native descriptor heaps, PSO, root signature and fresh material/pass tables immediately before lighting Draw; existing recorded tables not overwritten. A/B/A with normal frame overlap and captureLevel 0 first (to avoid extra capture perturbation), then level 2. If this suppresses recurrence, narrow the affected state class before making a permanent fix. Both code additions source-reviewed only; require new Release build. No changes to shader equations or normal default behavior.

## 2026-12-23 17:47-17:49 KST: investigation paused by user
- New Release confirmed r.DX12LightingFullRebind and capture level 2. Nature scene, moving camera or changing scene; _17980156617008589.csv: 701 valid rows with all four input captures and all three buffer captures, 701/701 CPU/GPU copy hashes equal, 99 rows no valid lighting capture. Within fixed-matrix subsets sampled normal values were stable; no robust bad frame classification and no proof of actual shader reads.
- Rebind OFF _17980157083870701.csv at changing view, ON _17980157270909325.csv also changed view before settling, final OFF _17980157444153219.csv. Not valid fixed-view A/B/A; do not claim rebind fix. User reported recurrence and requested to resume model work. Script stopped, active trace drained, debug mode 0, rebind false, serialization false and alternative compiler false restored. All traces preserved. Resume only on user's priority change, using fixed view and matched FPS.

## 2026-12-25: ReSTIR/DX12 검증, PreDraw·RootSig 1.1/SM6.6/PSO 캐시 배제 및 Vulkan 실험 불가능 판정

- **환경**: `NVIDIA GeForce RTX 4090` / 드라이버 `621.47`, Release DX12 (`x64-ninja-release`), `r.RenderThread=false`, 1920×1080.
- **선행 확정 결함 7건 수정 (ReSTIR DI/GI + DX12, CTest 및 `--dx12-debug` 0경고 통과)**:
  - `DirectX12RHI.cpp`: `t8/t9(space3)` 고정 `8B/4B` 스트라이드 하드코딩을 `buffer->GetStride()` 동적 반영 + `m_PassTableCache` 해시로 수정; `lightingPS` 미바인딩 `t0(space1)`(`Texture3D gCloudBaseShape`)에 `TEXTURE3D` null SRV 기록 + `m_LastMaterialTableWasLighting` 캐시 키 추가.
  - `DirectX12Texture.cpp`: `Free()`의 `RTV`/`DSV`/`CubeDSV` 즉시 해제를 `DeferDescriptorFree(...)` 지연 해제로 전환.
  - `ReSTIRManager.{h,cpp}`, `DeferredSceneLighting.cpp`, `restirDiTemporalCS.hlsl`, `restirGiResampleCS.hlsl`: 리저버·출력 텍스처 UAV/SRV 배리어 및 Bindless `ERHIResourceState::ShaderResource` 전이, `PrevViewProj`/`PrevInvViewProj`(`b1, space3`) 기반 정적 픽셀·이웃 재투영, `PrevSceneColor`/`ProbeIrradiance` `t12/t13` 분리, 파이어플라이 클램프, Submit 단계 `ShutdownGPU()` 이동. `04_SponzaGIAndVSM` ReSTIR ON/OFF 82 FPS (`+1.02 ms` GPU), 0 TDR/Warn/Error, OFF 시 747 MB VRAM 회수 검증.
- **추가 진단 계측 (`RendererFlickerTrace.cpp`, `DirectX12RHI.{h,cpp}`)**:
  - `Renderer::TraceLightingPreDraw()` 신설(`Draw(3)` 직전 `LightingColor` 8×8 ROI 캡처, vtable 무변경, readback `TraceTargetBytes * 12`).
  - Non-Shipping 시작 진단 플래그 `--dx12-no-sm66-heap`, `--dx12-no-pso-cache`, `--dx12-root-sig-1-1`(`DATA_VOLATILE` / `DESCRIPTORS_VOLATILE`, 진단 오버라이드 시 `InitializePipelineLibrary()` 생략) 추가.
- **실측 트레이스 및 배제 결과**:
  1. **세션 1 (일반 Release DX12, RS 1.0 + SM6.6 + `pipeline_v2.library`)**:
     - `04_SponzaGIAndVSM` Level 2 + `PreDraw` (`FlickerTrace_17981877765942018.csv`, 400f): 400/400 `preDrawMean=(0,0,0)` → `drawMean=(0.033,0.024,0.018)`, 이상 0건.
     - **Run A** (`FlickerTrace_17981880307386862.csv`, `03_NatureAndWater`, Mode 13, Level 0, 300f): **300/300 실패**. `expectedDebugMode == cpuDebugMode` (`0x269D000D..0x27C8010D`, 하위 `0x0D`)인데 GPU는 매 프레임 TAA 지터로 미세 변동하는 Mode 0 PBR 출력(`meanR≈0.0067, meanG≈0.0060, meanB≈0.0048, meanA=1.0, scatterMeanA=0, tagged=0`). 드로우 스킵이나 이전 RT 잔존이 아니라 `lightingPS`가 실행되면서 `DebugModeAndFrameSlot == 0`을 읽은 상태.
     - **Run G** (`FlickerTrace_17981888237173688.csv`, `03_NatureAndWater`, Mode 13, Level 0, 30f): **30/30 `cameraWitnessMissingPixels=64/64` 최초 포착**. 같은 `Draw(3)`에서 `gLightingData`(`b1, space3`, 루트 파라미터 6)는 30/30 최신 Mode 13 + 교대 슬롯 비트(`0.109375 / 0.609375`)를 정상 수신했으나, 4줄 뒤에 같은 링 버퍼(`m_DynamicConstantBuffers[slot]`)에 기록한 `commonData`(`b0, space0`, 루트 파라미터 0)만 30프레임 연속 `0x42414D46` 매직을 놓침.
     - Level 2 + `PreDraw` 반복(`17981881155897779`, `17981882535557821`, `17981885100036090`, `17981890889022163`, `17981915807177382`): 총 110/110 정상(`gpuCameraMagic=0x42414D46`, CPU/GPU 버퍼 해시 100% 일치). `TraceLightingPreDraw`의 `Draw(3)` 직전 `BindRenderTargets(0)` + `RT→COPY_SOURCE→RT` 배리어 + `BindRenderTargets(2)` 개입이 타이밍/상태를 교란했을 가능성을 고려해 수정 근거로 삼지 않음.
  2. **세션 2 (`--dx12-debug` CPU Debug Layer)**:
     - `03_NatureAndWater`, `04_SponzaGIAndVSM`, ReSTIR ON/OFF, Mode 13(`FlickerTrace_17981903752059787.csv`, 60/60 정상) 전 구간 D3D12 경고/오류 **0건** → **D3D12 CPU Debug Layer API 위반 배제**.
  3. **세션 3 (`--dx12-gpu-validation` GBV)**:
     - 콜백 활성·경고/오류/덤프 0건 확인. 다만 `03_NatureAndWater` 첫 프레임 GBV 계측에서 60초 이상 정체되어 대형 씬 타이밍 재현 수단으로는 중단.
  4. **세션 4 (`--dx12-root-sig-1-1 --dx12-no-sm66-heap --dx12-no-pso-cache`)**:
     - **Run J** (`FlickerTrace_17981914809951424.csv`, `03_NatureAndWater`, Mode 13, Level 0, 300f): **Frame 1~6 실패(Mode 0, `meanR≈0.01135, meanG≈0.00920, meanB≈0.00693`) → Frame 7~300 정상 복구(`0.25, tagged=64, scatterTagged=64`)**. Frame 5(`slot 1`, FAIL)와 Frame 7(`slot 1`, PASS)의 CPU 상태(`cbvAddress=0x0AE3E100`, `tableIndex=44744`, `pipelineId=2662908699632`, `boundColor/boundScatter`, 행렬 해시, 배치/인스턴스 수, `lightingDrawCount=1`)가 100% 비트 일치. `Editor.log` 대조 결과 씬 로드(`18:37:07`) 및 마지막 `Raytracing AS`(`18:37:20.164`) 완료 후 38초 뒤 완전 정상상태(`18:37:58~18:38:01`, 로그 0건)에서 발생.
     - → **Root Signature 1.0, SM 6.6 `HEAP_DIRECTLY_INDEXED`, `pipeline_v2.library` PSO 캐시, 씬 전환 직후 BLAS 점진 빌드 과도기 모두 실측으로 배제**.
     - 이어진 추가 A/B 6회(`FlickerTrace_17981914273380693` ChestQA 1500f, `_17981916824434205` Sponza Mode 34 800f, `_17981928807001078` Nature 200f, `_17981929408278263` `r.DX12LightingFullRebind=true` 200f, `_17981930347039242` `r.vsync=false` Nature Mode 13 800f, `_17981932850102341` Nature Mode 34 1000f, `_17981933931259522` ChestQA Mode 34 1500f, `_17981934294498897` Mode 0→13 60f): 총 6,060프레임 0건(간헐 버스트 특성상 억제 증명으로 판정하지 않음).
  5. **Vulkan 백엔드 A/B (`--rhi vulkan --enable-bridge`) — 실험 불가능 판정**:
     - `lightingPS.spv` 최신 동기화 상태에서 사용자가 `--rhi vulkan`을 실행했으나, **프레임 레이트가 한 자릿수(< 10 FPS)까지 저하**되어 고FPS·프레임 중첩 조건이 성립하지 않으므로 **실험 불가능 판정**으로 종료.
- **현시점 결론 및 후속 후보 (상태: 미해결 / Open)**:
  - 2026-12-23과 2026-12-25의 모든 증상(어두운 그림자 잔류, 하늘빛 과노출, Sponza 벽 밝아짐+바닥 어두워짐, Mode 13/14/34/35 마커 소실, Run A/J의 `b1, space3` 0 읽기, Run G의 `b0, space0` 단독 매직 소실)은 **`lightingPS`에 바인딩되는 두 Root CBV(`D3D12_ROOT_PARAMETER_TYPE_CBV`, 루트 파라미터 `0`·`6`)가 2프레임 중첩 DX12 경로에서 간헐적으로 잘못 관측되는 단일 메커니즘**으로 수렴한다.
  - 동일 GPU/드라이버(`RTX 4090` / `621.47`)에서 PIX 2612.15가 `nvwgf2umx.dll+0x7c9a4a` 4회 동일 크래시를 보인 정황과 맞물려, 차기 분기는 (1) DX12에서 Root CBV 대신 **Descriptor Table CBV(또는 `DEFAULT`-힙 스테이징 복사)** A/B 비교, (2) NVIDIA 다른 드라이버 버전 대조, (3) Vulkan 백엔드 성능 개선 후 재검증으로 진행한다.
