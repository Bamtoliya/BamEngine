# Shader Resource Binding Layout

- 최종 갱신: 2026-12-26 (수면 품질 6대 기능 통합 반영: `WaterLightingData` 1,184바이트[강 유속장 `RiverFlowDomain`/`RiverFlowTex`, 8×8 스플래시 아틀라스/플로우맵 `SplashAtlasTex`/`SplashFlowMapTex`, 해안선·폭포 수막 `WetnessFilmStrength`], `LightingPassData` 720바이트[`ShoreSdfDomain`/`ShoreSdfTex`/`WetnessFilmStrength`], `AtmosphereParams` 1,232바이트 + `underwaterGodRaysCS` 416바이트 및 `t21, space3`, `WaterWakeParams` 1,072바이트 및 `t20, space3` 강 유속장, `WaterSplashSystem`[`waterSplashSimCS` 1,600B / `waterSplashVS/PS` 96B], Hero Fluid Opt-In[`pbfAnisotropyCS` 32B / `SsfrParams`·`SsfrSplatParams` 240B / `flipApic*CS` 128B / `heroFluidSdf128CS` 1,920B] 반영)
- 관련 문서: [BuiltInResourcesAndShaders.md](../Technical/Render/BuiltInResourcesAndShaders.md) (기본 리소스 및 셰이더 전체 명세서)

This document defines the shared resource-group order for HLSL/D3D12 and
GLSL/Vulkan shaders.

## Terminology

- HLSL `space` corresponds to a Vulkan GLSL descriptor `set`.
- HLSL register numbers correspond to GLSL `binding` numbers.
- Register prefixes identify the resource class: `b` (CBV), `t` (SRV), `u`
  (UAV), and `s` (sampler).

The pair `(register number, space)` must match the pair `(binding, set)` in
the equivalent GLSL shader. For example, HLSL `register(b0, space2)` maps to
GLSL `layout(set = 2, binding = 0)`.

## Space Order (Current DirectX12RHI & HLSL Contract)

| Space / set | Update scope | Root Parameter Index (`DirectX12RHI`) | Current resources |
| --- | --- | --- | --- |
| `0` | Global / Per-frame camera data | `[0]` Root CBV (`b0, space0`) | `b0`: `CommonData` / `CameraBuffer` 1,776바이트 (`GroundWetnessTextureIndex` Bindless 분리, RHI CBV slot `0`) |
| `1` | Material textures, LUTs, and material samplers | `[1]` SRV Table (`t0-t15, space1`)<br>`[2]` Sampler Table (`s0-s7, space1`) | `t0-t15`: Material SRVs (or Cloud `shapeNoiseTex`/`weatherMapTex` in LightingPass)<br>`s0-s7`: Material Samplers (RHI texture slots `0..15`) |
| `2` | Per-object draw constants and instancing buffer | `[3]` Root CBV (`b0, space2`)<br>`[4]` Root SRV (`t0, space2`) | `b0`: `ObjectData` / `SceneUBO` (RHI CBV slot `1`)<br>`t0`: `StructuredBuffer<InstanceData> g_Instances` (`BindInstanceBuffer`) |
| `3` | Pass-specific constants, G-Buffer/Shadow/Light SRVs, Samplers, and Compute UAVs | `[5]` Root CBV (`b0, space3`)<br>`[6]` Root CBV (`b1, space3`)<br>`[7]` SRV Table (`t0-t23, space3`)<br>`[8]` Sampler Table (`s0-s7, space3`)<br>`[9]` Root UAV (`u0, space3`)<br>`[10]` Root UAV (`u1, space3`)<br>`[11]` UAV Table (`u2-u5, space3`) | `b0`: `FogData` / PostProcess params / `CullingConstants` / GeometryPass `MaterialConstants` (RHI CBV slot `2`)<br>`b1`: `LightingPassData` / Shadow / Sky data (RHI CBV slot `3`) ...<br>`u0`/`u1`: Compute 버퍼 UAV (`BindComputeStorageBuffer`)<br>`u2-u5`: Compute `RWTexture2D` (`BindComputeStorageTexture` slot `0..3`, D3D12 전용) |

> **Note on Skinning & Backend Parity (2026-10-30 / 2026-12-18 정정)**:
> - **2026-11-06 정정:** 현재 `skinningVS.hlsl`의 `boneMatrices`는 `t0, space2`를 사용한다. `Renderer.cpp`는 본 행렬을 `BindInstanceBuffer(..., sizeof(mat4))`로 제출하고 D3D12 root parameter `[4]`가 이를 받는다. 같은 슬롯은 정적 인스턴싱의 `InstanceData`에도 사용되므로 드로우의 셰이더와 stride 계약을 맞춘다. 두 데이터의 동시 사용 지원을 의미하지 않는다. 과거 `t0, space0` 미연결 설명을 현재 상태로 적용하지 않는다.
> - **2026-12-18 정정 (`ERHIType::Vulkan` vs `ERHIType::SDLGPU`, DXC SPIR-V 시프트 계약):** 이 문서에서 `ERHIType::Vulkan`은 직접 구현한 `VulkanRHI`(Vulkan 1.3 Dynamic Rendering)를 가리킨다. `ERHIType::SDLGPU`는 별도의 유지보수 전용 백엔드(SDL GPU 경유, 일부 UI 셰이더의 `set=2` 별도 GLSL 규칙 포함)이며 신규 기능 투자를 하지 않는다. `VulkanRHI`용 SPIR-V 컴파일(`ShaderBuild.cmake`, `ShaderCompiler.cpp`)은 동일 `space` 안의 `b`/`t`/`s`/`u` 바인딩 충돌을 제거하기 위해 `-fvk-b-shift 0 all -fvk-t-shift 16 all -fvk-s-shift 48 all -fvk-u-shift 64 all` 규칙을 사용한다(`bN → binding N`, `tN → 16+N`, `sN → 48+N`, `uN → 64+N`). `ShaderReflection`(`ReflectSPIRV`)은 이 오프셋을 제거해 논리 HLSL 레지스터 번호(`t0..t23`, `s0..s7`, `u0..u5`)로 정규화하므로 `MaterialInterface` 및 리플렉션 테스트와 호환된다. Phase 4c~4d 기준으로 `space0` CBV(`b0`), `space1` Material SRV/Sampler(`t0-t15`/`s0-s7`), `space2` Object CBV/Instance SSBO(`b0`/`t0`), `space3` Pass CBV/SRV/Sampler(`b0-b1`/`t0-t23`, Compute에서 `t6`/`t8`/`t9`는 `STORAGE_BUFFER`, RayQuery Compute 파이프라인은 `t13`이 `ACCELERATION_STRUCTURE_KHR`), Compute UAV(`u0-u1` `STORAGE_BUFFER`, `u2-u5` `STORAGE_IMAGE`), 동적 정점 버퍼·UAV/스토리지 배리어·리드백 복사에 더해, 장치 지원 시 `space4`(`t0[]` Bindless `SAMPLED_IMAGE` + `s0` 선형 반복 샘플러)·`space5`(`t0[]` Bindless `STORAGE_BUFFER`) 및 `VK_KHR_acceleration_structure` + `VK_KHR_ray_query`(`RTCS` `-fspv-target-env=vulkan1.3 -T cs_6_5`)가 활성화된다.
> - `SDLGPURHI` currently implements graphics CBV/texture/sampler bindings (`space0`, `space1`, `space2` CBV, `space3` CBV/SRV/Sampler), while `DrawIndexedInstanced`, `BindInstanceBuffer` (`t0, space2`), and Compute UAV/Dispatch (`u0-u1, space3`) are currently D3D12-only.

## UI Image Draw Data

The UI object constant buffer uses RHI slot 1 (`b0, space2` in HLSL and
`set = 1, binding = 1` in the SDL GPU GLSL vertex layout). The 112-byte image
prefix is followed by eight `float4`/`vec4` rows for four ellipse masks. At
offset 240, two 64-byte image mask records bring the total to 368 bytes. Each
record supplies two canvas-to-mask rows, the atlas UV region and its sampling
bounds. An inactive record has a zero UV span.

The built-in pixel shader uses texture slots 0–2 for the image and masks. In
HLSL these are `t0`–`t2, space1` with sampler `s0, space1`. In SDL GPU GLSL
these are combined samplers at `set = 2, bindings 0–2`. Masks use bilinear mip 0
sampling within their atlas bounds. For Tint conversion, the UI fragment
shader uses separate texture bindings 0-2 and a shared sampler at binding 3.
Rebuild both shader stages after changing this interface.

## D3D12 Root Signature Layout (`DirectX12RHI.cpp`)

Each descriptor range and root descriptor must declare the same register space as its shader resources:

```cpp
CD3DX12_DESCRIPTOR_RANGE matSrvRange;
matSrvRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 16, 0, 1);     // t0-t15, space1
CD3DX12_DESCRIPTOR_RANGE matSampRange;
matSampRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 1); // s0-s7, space1

CD3DX12_DESCRIPTOR_RANGE passSrvRange;
passSrvRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 24, 0, 3);    // t0-t23, space3 (MAX_PASS_TEXTURE_SLOTS)
CD3DX12_DESCRIPTOR_RANGE passSampRange;
passSampRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 0, 3);// s0-s7, space3

CD3DX12_DESCRIPTOR_RANGE computeUavRange;
computeUavRange.Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 4, 2, 3);  // u2-u5, space3

CD3DX12_ROOT_PARAMETER rootParams[14];
rootParams[0].InitAsConstantBufferView(0, 0);                    // b0, space0 (Global CBV)
rootParams[1].InitAsDescriptorTable(1, &matSrvRange, D3D12_SHADER_VISIBILITY_ALL);
rootParams[2].InitAsDescriptorTable(1, &matSampRange, D3D12_SHADER_VISIBILITY_ALL);
rootParams[3].InitAsConstantBufferView(0, 2);                    // b0, space2 (Object CBV)
rootParams[4].InitAsShaderResourceView(0, 2, D3D12_SHADER_VISIBILITY_VERTEX); // t0, space2 (Instance SRV)
rootParams[5].InitAsConstantBufferView(0, 3);                    // b0, space3 (Pass CBV #0)
rootParams[6].InitAsConstantBufferView(1, 3);                    // b1, space3 (Pass CBV #1)
rootParams[7].InitAsDescriptorTable(1, &passSrvRange, D3D12_SHADER_VISIBILITY_ALL);
rootParams[8].InitAsDescriptorTable(1, &passSampRange, D3D12_SHADER_VISIBILITY_PIXEL);
rootParams[9].InitAsUnorderedAccessView(0, 3);                   // u0, space3 (Pass UAV #0)
rootParams[10].InitAsUnorderedAccessView(1, 3);                  // u1, space3 (Pass UAV #1)
rootParams[11].InitAsDescriptorTable(1, &computeUavRange, D3D12_SHADER_VISIBILITY_ALL); // u2-u5, space3
// Resource Binding Tier 2 이상에서만 추가한다.
rootParams[12].InitAsDescriptorTable(1, &bindlessTextureRange, D3D12_SHADER_VISIBILITY_ALL); // t0.., space4 (SRV 힙 전체)
rootParams[13].InitAsDescriptorTable(1, &bindlessBufferRange, D3D12_SHADER_VISIBILITY_ALL);  // t0.., space5 (SRV 힙 전체)
// 정적 샘플러 s0, space4 (linear wrap)
```

> **2026-11-22 갱신:** `[4]`는 VERTEX, `[8]`은 PIXEL 가시성이다(이전 문서의 ALL 표기는 코드와 달랐다).
> `[11]`은 Compute Dispatch마다 SRV 테이블 뒤에 4개 UAV 디스크립터로 기록되며, 빈 슬롯은 null UAV다.
> 쓰기 텍스처 바인딩은 다음 `Dispatch` 한 번에만 적용된다. 구성이 바뀌면 `DirectX12RHI::GLOBAL_ROOT_SIGNATURE_LAYOUT_VERSION`을 올려 PSO 디스크 캐시 키를 분리한다.

> **2026-12-06 샘플러 표(G6):** `[2]`·`[8]`은 연속 8칸 표다. 이전에는 `BindTextureSampler`·`BindSampler`가 샘플러 하나의 핸들을 표 시작으로 설정해 `s1` 이상이 힙에서 우연히 뒤에 있는 샘플러를 읽었다. 지금은 슬롯별 설정만 기록하고 `ApplyShaderResources`(`BindSamplerTables`)가 같은 설정 조합의 표를 찾거나 만들어 드로우·Dispatch마다 묶는다(묶는 순서와 무관). 규칙:
> - 재질 텍스처 슬롯 `0~7` → `s0~s7, space1`. 슬롯 `8~15`는 `s0`(슬롯 0의 샘플러)을 함께 쓰며 샘플러를 바꾸지 않는다.
> - 패스 텍스처 슬롯(`16` 이상)과 그래픽스 `BindSampler` → `s0, space3`(마지막으로 묶은 것, 이전과 같은 의미). Compute `BindSampler` → `s0, space1`. Compute Dispatch는 `[2]`만 설정한다(`[8]`은 PIXEL 가시성이고 Compute 셰이더는 `space3` 샘플러를 쓰지 않는다).
> - 셰이더 그래프 `Shader.Sampler` 노드(G6b)는 `MaterialInterface::Bind`가 텍스처 뒤에 `BindMaterialSampler(sampler, 레지스터)`로 `s_n, space1`을 덮는다. 레지스터는 그래프가 쓰지 않는 번호(`graphNodeSamplerN`)다.
> - 묶지 않은 칸은 선형·반복 샘플러. 표는 설정 내용으로 캐시하고 지우지 않는다. 샘플러 힙은 2048칸(D3D12 상한)이며 넘치면 오류 로그 후 드로우가 실패한다.

### 레이트레이싱 그림자 바인딩 (D3D12 전용)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `t13, space3` | `raytracedShadowMaskRTCS` | TLAS (`BindAccelerationStructure`, 다음 `Dispatch` 한 번에만 적용) |
| `u2, space3` | `raytracedShadowMaskRTCS` | RGBA8 가시성. 채널마다 광원 하나 (`BindComputeStorageTexture` slot `0`). 누적하지 않으면 최종 마스크, 누적하면 이번 프레임 추적 결과 |
| `u3, space3` | `raytracedShadowMaskRTCS` | RGBA16F 채널별 반그림자 반지름(m). `WritePenumbra`가 1일 때만 씀 |
| `b1, space3` | `raytracedShadowMaskRTCS` | `RaytracedShadowParams` 48바이트. 채널별 광원 버퍼 인덱스, 프레임 번호 포함 (이후 조명 패스가 같은 슬롯에 `LightingPassData`를 다시 묶음) |
| `u2`·`u3`·`u4, space3` | `raytracedShadowTemporalRTCS` | RGBA16F 누적 가시성, 누적 반그림자 반지름, 표면(카메라 거리, 법선, 누적 횟수) |
| `u2, space3` | `raytracedShadowFilterRTCS` | RGBA8 최종 마스크 |
| `b1, space3` | `raytracedShadowTemporalRTCS`, `raytracedShadowFilterRTCS` | `RaytracedShadowDenoiseParams` 144바이트(`raytracedShadow.hlsli`). 앞 패스의 출력은 번호(`space4`)로 읽음 |
| `t17, space3` | `lightingPS` | G-Buffer `_ShadingData`(`LightingInputs[5]`). 방향광 그림자(`LightingInputs.back()`)는 `t5`에 그대로 둔다 |
| `t14, space3` | `lightingPS` | 그림자 마스크. `LightingPassData.RaytracedShadowLights`의 채널과 광원 인덱스가 같을 때만 사용 |

누적·필터는 크기(`Light.SourceSize`)가 있는 광원이 채널을 받았고 Resource Binding Tier 2 이상일 때만 실행한다.
광원 버퍼 항목의 마지막 4바이트(오프셋 76)는 `SourceSize`이며 `Light.h`·`light.hlsli`·`light.glsl`이 같아야 한다.

### 지형 ColorBake 바인딩 (D3D12 전용)

`terrainColorBakeCS`는 지형 드로우와 같은 텍스처 슬롯(레이어 알베도 `t8–t15, space1`, 지형 `t0–t11`·`t16–t23, space3`, 샘플러 `s0, space1`)을 읽는다. 이웃 노멀 `t12–t15`는 쓰지 않는다. DX12 `ApplyShaderResources`는 Compute에서 저장 버퍼 slot `0~2`가 묶여 있으면 `t6`·`t8`·`t9, space3`을 조명 버퍼 뷰로 채우므로, 디스패치 전에 세 슬롯을 비운다. 차이는 아래 두 개다.

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `terrainColorBakeCS` | `TerrainObjectData` 416바이트(RHI CBV slot `2`). DX12 Compute가 `b0, space2`(slot `1`)를 묶지 않아 `TERRAIN_OBJECT_REGISTER`로 옮긴다 |
| `u0, space3` | `terrainColorBakeCS` | 정점마다 `uint`(sRGB RGBA8, A = 고체 비율), 높이맵 배치 (`BindComputeStorageBuffer` slot `0`). `TransitionStorageBufferToCopySource` 뒤 `CopyBufferToReadback` |

### 자동 노출 바인딩 (D3D12 전용)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `autoExposureHistogramCS`, `autoExposureAdaptCS` | `AutoExposureParams` 64바이트 (`autoExposure.hlsli`, RHI CBV slot `2`) |
| `t0, space3` | `autoExposureHistogramCS` | 톤매핑 전 HDR 장면 색 (`BindTexture` slot `MAX_MATERIAL_TEXTURE_SLOTS`) |
| `u0, space3` | `autoExposureHistogramCS`, `autoExposureAdaptCS` | 64구간 `uint` 히스토그램 (`BindComputeStorageBuffer` slot `0`). 적응 패스가 읽은 뒤 비움 |
| `u2, space3` | `autoExposureAdaptCS` | 1x1 `R32_FLOAT` 노출(EV). 이전 값을 읽고 새 값을 씀 (`BindComputeStorageTexture` slot `0`) |
| `t0`·`t1, space3` | `autoExposurePS` | 장면 색과 노출 텍스처. 장면 색에 `exp2(EV)`를 곱함 |

`postProcessAtmospherePS`는 `CommonData`(`b0, space0`)와 대기·플레어·캐스케이드·국소 포그·수중·3D 유체 연기 설정(`b0, space3`, 기존 816바이트 보존 + 오프셋 816 `FluidVolumes[4]` + 오프셋 1,216 `UnderwaterFeatureFlags`/`UnderwaterGodRaysIntensity`/`UnderwaterGodRaysMaxRange`/`_UnderwaterPad` = 1,232바이트)을 읽는다. 수중 볼류메트릭 빛줄기가 활성(`UnderwaterImmersion > 0.001` & `r.Underwater.GodRays`)이면 `t21, space3`에 반해상도 시간 누적 `RGBA16F` 텍스처(`underwaterGodRaysCS` 출력)를 묶는다. 바이트 304에 활성 국소 포그 개수, 308에 수중 활성, 320부터 최대 8개 국소 포그가 있다. 수중 볼륨 최소점·침수 비율은 704, 최대점·밀도는 720, 산란색은 736부터다(오프셋 0..815 유지). 오프셋 816에 `FluidVolumeCount`, 832부터 최대 4개의 `FluidVolumeData`(볼륨당 96바이트: `WorldToLocal`, `BoundsHalfExtents+DensityScale`, `FogColor+GridDimension`)를 둔다. 활성 유체 연기 볼륨이 있으면 `t5~t8, space3`에 `Texture3D<float2>` 밀도·온도 텍스처와 `s1, space1` 선형 클램프 샘플러를 묶는다. 5-Pass 유체 연기 Compute 셰이더(`fluidInjectCS`, `fluidAdvectCS`, `fluidDivergenceCS`, `fluidPressureJacobiCS`, `fluidProjectCS`)는 `b0, space3`(`FluidSimParams`, 368바이트, 최대 8개 인터랙터 포함), `t0~t1, space3`(Ping 입력 `Texture3D`), `u2~u3, space3`(Pong 출력 `RWTexture3D`), `s0, space1`(이류용 삼선형 클램프 샘플러)을 사용하며 D3D12 전용이다.

Pre-TAA 3D 입자 액체 패스(`DeferredSceneLiquid.cpp` · `liquidSurfaceCompositePS`, `UnifiedWaterLiquidPipelinePlan` U1-1)는 `TranslucentDepthPass` 뒤, `Distortion`/`TranslucentMotion(ReactiveMask)`/`TAA` 앞에서 `HdrColor`에 합성한다(배경 굴절 입력은 전용 `_LiquidSceneCopy` `PrePassCopy` 타깃을 `t0, space3`에 바인딩해 불투명 `ReactiveMask` 기준 복사본을 보존). `b0, space3`에 512바이트 `LiquidSurfaceParams`(0: `LightDirectionAndIntensity`, 16: `LightColor`[w=반투명 깊이 플래그], 32: `ShadowMatrices[3]`, 224: `ShadowSplitsAndBias`, 240: `ParticleFluidCount`, 244: `SsfrEnabled`, 256: `LiquidVolumes[2]`[볼륨당 96B, `ColorAndAeration.w`=유효 공기 혼입], 448: `SsfrLiquidColor`[w=WaterLighting 활성], 464: `LiquidAbsorption`, 480: `LiquidScatterTintAndRoughness`, 496: `SsfrAppearance`[x=SSFR 유효 공기 혼입])를 전달하고, `b1, space3`에 1,136바이트 `WaterLightingData`·`t11/t14/t16/t19, space3`에 하늘 IBL/SkyView/AerialPerspective LUT/반해상도 DXR 수면 반사·`t1/s0, space1`에 거품 텍스처·`s1, space1`에 선형 클램프 샘플러를 공유한다. 활성 3D SDF 액체 볼륨이 있으면 `t9~t10, space3`에 `Texture3D<float2>`(SDF+Foam)를, 활성 SSFR 볼륨이 있으면 `t12`(스무딩 깊이 `R32F`)·`t13`(원본 두께 `R32U`)·`t15`(원본 거품 `R32U`)·`t17`(2회 Bilateral Smooth된 두께·거품 `R16G16F`)를 묶으며, 빈 픽셀은 `discard`로 `HdrColor` 원본을 유지한다. GPU 입자 유체(PBF+SDF+SSFR) Compute 셰이더(`pbfPredictCS`, `pbfHashClearCS`, `pbfHashBuildCS`, `pbfDensityLambdaCS`, `pbfSolveDeltaPosCS`, `pbfFinalizeVelocityCS`, `pbfSplatSdfCS`, `pbfSsfrClearCS`, `pbfSsfrSplatCS`, `pbfSsfrSmoothCS`)는 `b0, space3`(`PbfSimParams` 1,920B: 최대 8개 인터랙터 + 최대 16개 해석적 장애물 SDF 포함 / `SsfrParams` 224B), `b1, space3`(`SsfrSplatParams` 224B), `t0, space3`(2채널 지형·수면 높이맵 `R32G32F`), `u0, space3`(`RWStructuredBuffer<GpuFluidParticleState>`), `u1, space3`(`RWByteAddressBuffer` 통합 Spatial Hash), `u2~u4, space3`(`RWTexture3D<float2>` SDF 또는 SSFR Depth/Thickness/Foam/SmoothedAttr)을 사용하며 D3D12 전용이다. 착수부 2차 Whitewater(Splash+Mist) 파이프라인은 `pbfWhitewaterSimCS`(`b0, space3` 128B, `u0, space3` `RWStructuredBuffer<GpuWhitewaterParticle>` 48B×4,096, `u1, space3` `gParticles` 접촉 마커 조회)로 시뮬레이션 후 `TransitionStorageBufferToShaderRead`로 전환하고, 같은 Pre-TAA `LiquidSurfacePass` 안에서 `pbfCoreSheetVS/PS`(`SV_VertexID` `3겹×6×16 = 288 quads(1,728 정점)`, `b0, space3` 176B) 및 `pbfWhitewaterVS/PS`(`t0, space2` Root SRV via `BindInstanceBuffer`, `b0, space3` 80B, `b1/t1/t4/t11/t14, space3` + `t1/t2/t3, space1` + `s0/s1, space1` 4×4 Sub-UV 플립북 공유)로 AlphaBlend 합성한다.

카메라가 물 표면 머티리얼(`waterSurfacePS`) 아래면 752에 흡수 rgb·후방 산란 w, 768에 `ScatterTint` rgb·물 표면 광학 플래그 w, 784에 정지 수면 Y·파도 1/0·파도 진폭 합·`customData.w`(음수면 고정 파도 시각), 800에 머티리얼 `CausticStrength`·`RippleStrength`를 쓴다(R4b·R4c). 커스틱 세기가 0보다 크면 물 머티리얼 슬롯 0의 잔물결 기울기 맵을 머티리얼 슬롯 0(`t0, s0, space1`, 선형·반복 샘플러)에 묶어 빛줄기·물속 커스틱이 읽는다. 맵이 없으면 세기를 0으로 보낸다. 이 효과는 꺼져 있어도 제출되어 물속 매질만 그린다(`SubmitsWhenDisabled`). 플래그가 켜진 프레임은 조명 패스가 물 패스에 넘긴 것과 같은 1,136바이트 `WaterLightingData`를 `b1, space3`(`BindConstantBuffer` slot 3)에, 하늘 큐브를 `t11, space3`, SkyView LUT를 `t14, space3`에 묶는다(큐브·LUT는 `HasPrefilteredMap`·`SkyViewSun.w`가 켜졌을 때만 읽는다). 이 셰이더는 `waterSurface.hlsli`를 include하므로 패스 샘플러는 `g_PassSampler`(`s0, space3`, 점·클램프)다. 물 조명 값을 받지 못하면 플래그를 끄고 고정 계수 경로를 쓴다. 볼륨마다 48바이트로 중심·반경, 색·밀도, 가장자리 감쇠 순이다. `t0`부터 `t4, space3`는 HDR 장면 색, G-Buffer 위치, 알베도, 방향광 섀도 아틀라스, 반투명 깊이 순이다. 캐스케이드 거리가 0이면 섀도 샘플을 건너뛰고, `LightColor.w`가 0이면 반투명 깊이를 읽지 않는다.

#### U2-4.3 PBF 고체 접촉 전달

- `b0, space3`의 기존 패딩 184에 ContactCapacity, 1728과 1792에 로컬→월드 행렬과 법선 역전치, 1856에 정렬된 장애물의 EnTT ID 16개(`uint4[4]`)를 둔다. 이전 패딩 0은 접촉 기록을 끈다.
- `u1, space3`의 해시 헤드와 next 뒤 `(65536 + MaxParticles) × 4` 바이트부터 16B 헤더와 2048 × 64B 테이블을 예약한다. 활성 슬롯당 131,088B 추가다. 헤더의 네 uint는 사용 슬롯 수, 누락 건수, 용량, FrameSeed다. HashClear에서 초기화하고 Finalize 후 UAV 배리어를 둔다.
- 슬롯 오프셋 0/4/8/12는 키, 소유자 ID(지형은 0xFFFFFFFF), 건수, 접근 속도 합(Q8)이다. 16/32에는 대표 월드 접점·반경, 법선·건당 공급량(m³·s), 48에는 상대 접선 속도 합(int3, 1/128 m/s 단위), 60에는 입자 질량/256이 있다. 공급량은 접촉 부피의 시간 적분이고 충격량은 접근 법선 운동량의 합이다.
- 같은 스텝의 `GetActiveVolumes()`에서 ContactOffsetBytes가 0이 아닌 경우에만 HashGridBuffer를 쓴다. 헤더 용량 전체의 슬롯을 `pbfContacts.hlsli`의 LoadPbfSurfaceContact로 읽는다. 빈 슬롯과 만료된 뷰를 재사용하지 않는다. CPU 동기 읽기나 신규 바인딩은 없다.

### 레이트레이싱 반사와 번호로 읽는 리소스 (D3D12 전용)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `t0.., space4` | `raytracing.hlsli` | `Texture2D` 배열. 번호는 `RHI::GetBindlessIndex(RHITexture*)` |
| `t0.., space5` | `raytracing.hlsli` | `ByteAddressBuffer` 배열. 정점·인덱스 버퍼와 인스턴스 표. 번호는 `RHI::GetBindlessIndex(RHIBuffer*)` |
| `s0, space4` | `raytracing.hlsli` | 정적 샘플러 |
| `t13, space3` | `raytracedReflectionRTCS` | TLAS. 그림자와 공유하며 광선 마스크로 구분 |
| `u2, space3` | `raytracedReflectionRTCS` | RGBA16F 추적 결과. rgb는 비율을 곱한 밝기, a는 합성 비율 |
| `u3, space3` | `raytracedReflectionRTCS` | R16F 닿은 거리 |
| `u2`·`u3, space3` | `raytracedReflectionTemporalRTCS` | RGBA16F 누적 결과와 표면(카메라 거리, 법선, 누적 횟수) |
| `u2, space3` | `raytracedReflectionFilterRTCS` | RGBA16F 필터 결과. `lightingPS`가 읽음 |
| `b1, space3` | `raytracedReflectionRTCS` | `RaytracedReflectionParams` 144바이트 |
| `b1, space3` | `raytracedReflectionTemporalRTCS`, `raytracedReflectionFilterRTCS` | `ReflectionDenoiseParams` 128바이트(2026-11-24 `MotionTexture` 추가). 앞 패스의 출력은 번호로 읽음 |
| `t0.., space4` (`MotionTexture` 번호) | `raytracedReflectionTemporalRTCS` | 이번 프레임의 `_MotionVectors`(RG16F). TAA가 꺼져 있거나 얻지 못하면 `0xFFFFFFFF`이며 이 경우 카메라 이동만 반영한다. 모션 벡터 패스가 G-Buffer 직후 조명 앞에서 그리므로 같은 프레임의 값이다 |
| `t15, space3` | `lightingPS` | 반사. `LightingPassData.UseRaytracedReflections`가 1일 때만 읽음 |

### 레이트레이싱용 스키닝 (D3D12 전용, 2026-11-23)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b1, space3` | `raytracedSkinningRTCS` | `RaytracedSkinningParams` 48바이트. 원본 위치·재질·스킨 버퍼와 뼈 표의 번호, 정점 수와 간격, 첫 뼈 위치 |
| `t0.., space5` | `raytracedSkinningRTCS` | 원본 정점 버퍼와 뼈 행렬 표(열 우선 `mat4`, 메시당 256개) |
| `u0, space3` | `raytracedSkinningRTCS` | 스키닝한 위치(`RWByteAddressBuffer`, 12바이트 간격). BLAS 입력 (`BindComputeStorageBuffer` slot `0`) |
| `u1, space3` | `raytracedSkinningRTCS` | 스키닝한 `VertexMaterial`(원본 간격). 반사 셰이더가 번호로 읽음 (`BindComputeStorageBuffer` slot `1`) |

출력 버퍼는 `ERHIBufferType::Storage`이며, 쓰기 뒤 `RHI::TransitionStorageBufferToShaderRead`로 읽기 상태로 바꾼 다음 BLAS를 refit한다.

`space4`(`t0.., space4`, `BINDLESS_TEXTURE_ROOT_INDEX(12)`)는 Compute와 그래픽스 패스 모두에서 묶고(`s0, space4` 정적 샘플러 포함), `space5`(`t0.., space5`, `BINDLESS_BUFFER_ROOT_INDEX(13)`)는 Compute에서만 묶는다. `RaytracingInstanceData`(96바이트, 2026-11-23 법선 맵 번호 추가, 2026-12-06 오프셋 84~95에 분리 Roughness·Metallic·AO 번호 추가)는 `raytracing.hlsli`의 `RaytracedInstance`와,
광선 마스크는 세 셰이더 파일의 상수와 일치해야 한다. 버퍼 번호는 최대 16,384개이며 버퍼가 해제되면 지연 반환한다.
`MaterialFlags` 비트 8은 인스턴스 표에 기록한 `NormalTexture`의 실제 GPU 포맷이 BC5인지 나타낸다. 반사와 프로브 GI의 적중 표면이 이 비트로 Z를 복원한다.

파일명이 `RTCS`로 끝나는 셰이더는 `cs_6_5`로 컴파일하며 DX12용 DXIL(`.cso`)과 Vulkan 1.3용 SPIR-V(`.spv`, `-fspv-target-env=vulkan1.3`)를 생성한다(WGSL 미생성).
`LightingPassData`는 656바이트이며 `DeferredSceneRenderer.cpp`의 `DeferredLightingPassData`와 일치해야 한다(2026-11-23 앰비언트 오클루전 추가로 544 → 560, 프로브 GI 추가로 560 → 624, Aerial Perspective 추가로 624 → 656).

지면 구름 그림자는 `LightingPassData`의 오프셋 464에 `CloudShadowLight`(`uint`, 광원 버퍼 인덱스), 552·556에 강도와 광학 깊이 배율(`float`)을 둔다. 총 크기와 기존 상수 오프셋은 유지한다. 활성화 시 `t0, space1`의 3D Shape, `t1, space1`의 2D Weather, `s0, space1`의 샘플러를 사용한다. 텍스처 두 개가 준비되고 바인딩에 성공했을 때만 태양 인덱스를 전달한다.

### 앰비언트 오클루전 바인딩 (D3D12 전용)

조명 패스 안의 Compute 세 개가 G-Buffer(`t0`·`t1`·`t4`)와 광원 버퍼 바인딩을 그대로 쓴다. 상수는 `ambientOcclusion.hlsli`의 `AmbientOcclusionParams`(176바이트)이며 `DeferredSceneRenderer.cpp`의 같은 이름 구조와 일치해야 한다.

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b1, space3` | 세 Compute | `AmbientOcclusionParams` 176바이트 (이후 조명 패스가 같은 슬롯에 `LightingPassData`를 다시 묶음) |
| `u2, space3` | `screenSpaceAmbientOcclusionCS`, `raytracedAmbientOcclusionRTCS` | R32F 이번 프레임 가시성 |
| `t13, space3` | `raytracedAmbientOcclusionRTCS` | TLAS. 그림자 광선 마스크(`RAYTRACING_MASK_SHADOW`)만 추적 |
| `t14`·`t15`·`t19, space3` | `ambientOcclusionTemporalCS` | 이번 프레임 가시성(`t14`), 이전 누적 결과(`t15`), 선택적 표면 모션 벡터(`t19`, `AmbientOcclusionParams.HasMotionVector`가 1일 때). 디스패치 뒤 비우며 이후 그림자 마스크·반사가 `t14`·`t15`를 다시 묶음 |
| `u2, space3` | `ambientOcclusionTemporalCS` | RGBA16F 누적 결과(가시성, 카메라 거리, 누적 횟수). 두 장을 번갈아 씀 |
| `t13, space3` | `lightingPS` | 누적 결과. `LightingPassData.UseAmbientOcclusion`이 1이고 G-Buffer에 `FLAG_APPLY_SSAO`가 있을 때만 환경광에 곱함 |

`t13`은 그래픽 패스에서는 AO 텍스처, Compute에서는 TLAS가 쓴다. 조명 명령은 AO 디스패치 전에 `t13`~`t15`를 비우고, 그림자·반사 Compute가 끝난 뒤 그리기 직전에 AO를 `t13`에 묶으며, 그린 뒤 다시 비운다.
`screenSpaceAmbientOcclusionCS`와 `ambientOcclusionTemporalCS`는 `cs_6_0`이라 SPIR-V도 생성되지만 실행 경로는 DirectX12뿐이다(쓰기 텍스처 `u2`가 D3D12 전용).

### 동적 하늘 IBL 바인딩 (D3D12 전용)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `skyIblCaptureCS`, `skyIblFilterCS` | 16바이트. 캡처는 큐브 면 번호와 첫 면의 시각(초), 필터는 거칠기(float), 모드(uint, 0 정반사·1 확산광·2 시간 보간), 보간 가중치(float), 밉 번호(uint) (`BindConstantBuffer` slot 2) |
| `b1, space3` | `skyIblCaptureCS` | 화면 하늘과 같은 304바이트 `SkyAtmosphereData` (`BindConstantBuffer` slot 3). `MoonColor`·`MoonIntensity`는 바이트 96·108, `UseTransmittanceLut`·`UseMultipleScatteringLut`는 112·116, 구름 데이터는 128~255, 달 방향·각반경은 256·268, 접선·원반 밝기는 272·284, 위상·후광 반경·밝기는 288·296·300 |
| `t12, space3` | `atmosphereSkyPS`, `skyIblCaptureCS` | DX12의 256×64 RGBA16F 대기 투과율 LUT. 같은 `t12`를 쓰는 조명 BRDF LUT는 캡처 바인딩을 해제한 뒤 설정 |
| `t13, space3` | `atmosphereSkyPS`, `skyIblCaptureCS` | DX12의 32×32 RGBA16F 다중 산란 LUT. 캡처에서 해제한 뒤 같은 슬롯에 AO·TLAS를 설정 |
| `s0, space3` / `s0, space1` | `atmosphereSkyPS` / `skyIblCaptureCS` | 화면은 픽셀 전용 패스 샘플러를 사용하고 Compute 캡처는 구름과 같은 머티리얼 샘플러를 사용 |
| `u2, space3` | 두 Compute 셰이더 | 6슬라이스 RGBA16F 큐브의 한 밉을 `RWTexture2DArray` UAV로 쓰며, `BindComputeStorageTexture` slot 0과 mip 인자를 사용 |
| `t0`·`t1`·`s0, space1` | `skyIblCaptureCS` | 화면 하늘과 같은 3D 구름 노이즈, 2D 웨더 맵, 샘플러. 텍스처가 준비되지 않으면 구름 경로를 비활성화 |
| `t0`·`t1`·`s0, space1` | `skyIblFilterCS` | 필터 모드는 t0의 HDR 캡처를 사용한다. 시간 보간 모드는 t0의 현재 표시 큐브와 t1의 목표 큐브를 같은 밉에서 보간한다. 입력과 출력은 서로 다른 텍스처다. |
| `t10`~`t12, space3` | `lightingPS` 등 기존 IBL 소비자 | 확산광·반사 큐브와 BRDF LUT. 수동 IBL과 같은 슬롯 사용 |

`VolumetricCloudData.DetailErosionStrength`는 128바이트 구름 블록의 오프셋 76에 있다. `SkyAtmosphereData` 전체에서는 오프셋 204다. 화면과 동적 IBL 캡처가 사용하는 침식 배율이며 지면 구름 그림자의 밀도 평가는 기존 디테일 가중치 0을 사용한다.

`VolumetricCloudData.WeatherMapClearThreshold`는 구름 블록의 오프셋 80에 있다. `SkyAtmosphereData` 전체에서는 오프셋 208이다. 버퍼 크기를 유지하며 화면, 동적 IBL 캡처, 지면 구름 그림자가 동일한 날씨맵 마스크를 평가한다.

`VerticalShapeStrength`와 `AmbientOcclusionStrength`는 구름 블록의 오프셋 84·88에 있다. `SkyAtmosphereData` 전체에서는 212·216이다. 상하 굴곡은 공통 밀도에서 평가하며 내부 차광은 화면·동적 IBL의 산란에 적용한다.

`SunTransmittanceMaxSteps`는 구름 블록 오프셋 92의 32비트 정수다. `SkyAtmosphereData` 전체에서는 220이며 화면·동적 IBL의 태양 방향 투과율 계산에 사용한다.


`ViewRaySampleMultiplier`는 구름 블록 오프셋 96의 32비트 정수다. `SkyAtmosphereData` 전체에서는 224이며 화면·동적 IBL의 시선 방향 레이마칭에 사용한다.

`MultipleScatteringSoftness`는 구름 블록 오프셋 100의 `float`다. `SkyAtmosphereData` 전체에서는 228이며 화면·동적 IBL의 태양 다중 산란에 사용한다.

`SunShadowConeAngle`과 `CloudDebugView`는 구름 블록 오프셋 104(`float`)·108(`int`)에 있다. `SkyAtmosphereData` 전체에서는 232·236이다. IBL은 화면 진단 모드를 0으로 정규화한 값을 사용한다.

`DebugViewStepMeters`·`DebugLightStepMeters`는 기존 패딩의 오프셋 112·116(`float`)을 사용한다. 구름 블록은 128바이트 그대로다. 화면 진단 7~10의 시선/광원 고정 간격에 사용하며 IBL에서는 둘 다 기본값 100으로 정규화해 진단 설정 변경이 캡처 갱신을 유발하지 않게 한다.

DX12는 큐브 SRV를 `TextureCube`, 큐브 UAV를 선택한 밉의 `Texture2DArray`로 바인딩한다. 캡처는 구름이 비활성화된 경우에도 `BindSampler`로 Compute 샘플러 테이블을 설정한다. `BindTextureSampler`는 Compute 파이프라인이 활성일 때 Compute 샘플러 테이블에도 값을 설정한다. 기존 2D Compute 텍스처의 기본 mip는 0이다.

### Sky-View LUT 바인딩 (D3D12 전용)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `skyViewLutCS` | 현재 뷰 카메라의 월드 위치와 패딩 16바이트 |
| `b1, space3` | `skyViewLutCS`, `atmosphereSkyPS` | 공용 304바이트 `SkyAtmosphereData`. 화면 플래그 `UseSkyViewLut`는 바이트 120 |
| `t12`·`t13, space3`, `s0, space1` | `skyViewLutCS` | 투과율·다중 산란 LUT 및 Compute 샘플러 |
| `u2, space3` | `skyViewLutCS` | 192×64 RGBA16F 산란 텍스처. 조명 시작 시 생성. `BindComputeStorageTexture` slot 0 |
| `t14, space3`, `s0, space3` | `atmosphereSkyPS` | ForwardOpaque에서 읽는 Sky-View LUT와 픽셀 전용 패스 샘플러 |

Compute는 생성 뒤 입력 SRV와 출력 UAV를 해제한다. 조명 패스에서 `t14`는 AO·반사용이며 Sky-View 결과는 ForwardOpaque에서 바인딩한다.

구름이 활성일 때는 하늘 대기의 `EnableSkyViewLutWithClouds`가 켜지고 해당 프레임의 구름 타깃이 준비된 경우에만 열린 하늘에서 LUT를 사용한다. `UseSkyViewLut`와 `CloudTargetDivisor`는 두 SRV의 준비 상태에 맞춰 같은 화면 상수 버퍼에 기록한다. 바인딩과 버퍼 레이아웃은 동일하다.

### 화면 구름 추적 (D3D12 전용)

| 레지스터 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space0` | `cloudTraceCS` | 월드 광선 복원에 쓰는 `CommonData`. ForwardOpaque와 같은 카메라 행렬을 사용한다. |
| `b0, space3` | `cloudTraceCS` | 176바이트 `CloudTraceParams`. 이전 실제 뷰 투영 행렬(0), 이전 카메라 위치와 유효 플래그(64/76), 바람 이동과 패딩(80/92), 뷰 해상도 역수와 제수 및 이력 기록 플래그(96/104/108), 태양광 캐시 좌표(112). |
| `b1, space3` | `cloudTraceCS`, `atmosphereSkyPS` | 기존 304바이트 `SkyAtmosphereData`. 오프셋 124의 `CloudTargetDivisor`는 화면 합성에만 사용한다. 0은 기존 경로, 1은 원본 크기, 2는 가로·세로 절반 크기다. |
| `t0`, `t1`, `s0, space1` | `cloudTraceCS` | 기존 형상 노이즈와 웨더 맵, 구름 샘플러. |
| `u2, space3` → `t22, space3` | `cloudTraceCS` → `atmosphereSkyPS` | 뷰별 RGBA16F. RGB는 불투명도가 곱해진 HDR 산란광, A는 불투명도다. Compute가 UAV를 해제한 뒤 ForwardOpaque가 SRV로 읽는다. 절반 모드는 `s0, space3`으로 선형 확대한다. |
| `t20`·`t21, space3` | `cloudTraceCS` | 직전 산란광/불투명도(RGBA16F)와 대표 거리(R32F). 유효한 시간 복원 이력이 있는 프레임에만 바인딩한다. |
| `u3, space3` | `cloudTraceCS` | 시간 복원 시 현재 대표 거리를 R32F에 기록한다. 색과 거리 각각 두 타깃을 교대하므로 같은 텍스처를 SRV와 UAV에 동시에 묶지 않는다. |
| `b0, space0`, `b0`·`b1, space3` | `cloudSunCacheCS` | 공용 카메라/시간, `CloudSunCacheData` 64바이트(중심과 활성 여부, 단위 축 3개와 축별 길이), 공용 하늘·구름 설정. |
| `t0`·`t1`·`s0, space1` | `cloudSunCacheCS` | 구름 형상 및 웨더 입력. GPU에 준비된 기존 텍스처를 사용한다. |
| `u2, space3` → `t23, space3` | `cloudSunCacheCS` → `cloudTraceCS` | 태양 방향 누적 광학 깊이. R32F 256×6144에 256×64 슬라이스 96개를 쌓는다. 생성 성공 시에만 조회하고, C++는 추적 후 캐시 SRV를 해제한다. |

Lighting의 Compute 명령이 출력에 성공하면 해당 프레임의 ForwardOpaque에만 바인딩한다. 빌드나 리소스 준비 실패 시 제수 0의 기존 경로를 사용한다. 아틀라스나 IBL 캡처에는 화면 타깃을 묶지 않는다.

### Aerial Perspective 바인딩 (D3D12 전용)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `aerialPerspectiveLutCS` | 카메라 월드 위치와 패딩 16바이트 |
| `b1, space3` | `aerialPerspectiveLutCS` | 304바이트 `SkyAtmosphereData` |
| `t12`·`t13, space3`, `s0, space1` | `aerialPerspectiveLutCS` | 기존 대기 투과율·다중 산란과 Compute 샘플러 |
| `u2, space3` | `aerialPerspectiveLutCS` | 128×1056 RGBA16F 2D 아틀라스. 64×33 방향에 32개 거리 슬라이스를 저장하며 각 슬라이스의 좌우에 각각 산란과 RGB 투과율을 기록 |
| `t16, space3`, `s0, space3` | `lightingPS`, 물·파도·바다 PS | 아틀라스와 패스 샘플러. 지형의 같은 슬롯은 G-Buffer 패스에서 레이어 텍스처로 사용 |
| `b1, space3` | 조명 PS / 수면 PS | `AerialPerspectiveData` 32바이트를 각각 바이트 624 / 144에 배치 (`LightingPassData` 총 720B: 오프셋 656~671 `ReSTIR*`, 672~679 `VSMShadowMaskTex`/`VSMFlagsAndDebug`, 680~687 `VisBufOverlayTex`/`VisBufFlagsAndDebug`, 688~719 `ShoreSdfDomain`/`ShoreSdfTex`/`WetnessFilmStrength`/`WetnessStreakSpeed`/`WetnessPad` `space4` Bindless 수막 연동) |

아틀라스 출력 UAV를 해제한 뒤 조명과 수면에서 SRV로 읽는다. 2D 아틀라스는 현재 DX12 RHI의 Compute UAV가 지원하는 텍스처 형식을 사용한다.

### 수면 환경 조명 바인딩

- 일반 ForwardTransparent와 OIT 누적 패스의 `b1, space3`에 1,184바이트 `WaterLightingData`를 전달한다(752바이트 `FoamHistory`, 아래 거품 지속성 버퍼. 768바이트 `WakeHeight`, 아래 물체 항적 높이장. 784바이트 `PointLightCount`, 800바이트 `PointLightPosRange[8]`, 928바이트 `PointLightColorIntensity[8]`, 최대 8개 수면 동적 포인트 라이트. 1,056바이트 `OceanFftDispTex`/`OceanFftNormJacTex`/`OceanFftPatchSize`/`OceanFftBlend`[U3-1, `space4` Bindless], 1,072바이트 `ShallowWaterDomain`[xy=OriginXZ, zw=ExtentXZ], 1,088바이트 `ShallowWaterSurfaceTex`/`ShallowWaterCellSize`/`ShallowWaterRestY`[U3-3, `space4` Bindless], 1,104바이트 `ShoreSdfDomain`[xy=OriginXZ, z=Span(m), w=WaterY], 1,120바이트 `ShoreSdfTex`/`ShoreSdfCellSize`/`ShoreReflectStrength`[2D 해안선 SDF, `space4` Bindless], 1,136바이트 `RiverFlowDomain`[xy=OriginXZ, z=Span(m), w=MaxSpeed], 1,152바이트 `RiverFlowTex`/`RiverFlowStrength`/`SplashAtlasTex`/`SplashFlowMapTex`[Feature 2·4, `space4` Bindless], 1,168바이트 `WetnessFilmStrength`/`WetnessStreakSpeed`/`WetnessPorosityDarken`/`WetnessPad`[Feature 3]). `FogData`는 0~47, 태양 방향은 48, 큐브 활성 플래그는 108, 씬 조명 활성 플래그는 124, 달 방향은 128, 카메라 침수 비율은 140, 대기 원근감은 144바이트부터다. 재질 `b0, space3`는 굴절·수심에 계속 사용한다. 176바이트에 바다 파도 수, 180바이트에 표현 밖 물결의 평균 제곱 기울기(러프니스로 옮김), 192바이트부터 `OceanWaveShape[16]`(방향 XZ, 파장, 진폭), 448바이트부터 `OceanWaveMotion[16]`(뾰족함, 위상), 704바이트에 잔물결 `OceanRipple`(xy 풍향, z 잔물결 기울기 분산, w 첫 층 타일 크기 m)이다(R2b C안). 720바이트 `SkyViewSun`(LUT를 구운 태양 방향, w = LUT 바인딩 1), 736바이트 `SkyViewRadiance`(LUT에 곱할 태양 복사 rgb, w = 행성 중심~카메라 거리 m)다(R2c). IBL이 없고 하늘 패스가 이번 프레임에 SkyView LUT를 구웠으면 같은 LUT를 `t14, space3`에 묶고, 새 물 경로(`SampleWaterSurfaceSky`)가 반사·산란 하늘로 쓴다. 기존 물 셰이더는 읽지 않는다. `waterSurfacePS`는 머티리얼 슬롯 0(`t0, s0, space1`)에 구운 잔물결 기울기 맵 `Engine://Texture/Water/WaterRippleSlope.png`(선형 RGBA8, 랩·비등방 샘플러)을 쓴다. RG = 기울기/3을 0~1로, B = 평균 제곱 기울기/9, A = 1(밉 생성이 알파 가중이라 상수여야 함). 슬롯이 비면 A = 0이라 잔물결을 건너뛴다. 맵은 `Tools/Scripts/generate_water_ripple_slope.py`로 만든다. 슬롯 1(`t1, s1, space1`)은 거품 맵 `Engine://Texture/Water/WaterFoamCaustics.png`(선형 RGBA8, 랩·비등방)이다. R = 거품 밀도 순위(0~1 균등 분포), G·B = 예약(0), A = 1. 비면 거품을 건너뛴다. 커스틱은 슬롯 0 잔물결 맵을 밉별 한 텍셀 차분해 얻은 곡률로 계산하며(`SampleLevel` 3회 × 2층), 셰이더의 `WATER_RIPPLE_CURVATURE_LOG2` 표가 이 맵에서 잰 값이라 맵을 바꾸면 표도 다시 잰다(계획 3.10절). `Tools/Scripts/generate_water_foam_caustics.py`로 만든다(R5). 머티리얼 상수 100 `FoamStrength`, 104 `ShoreFoamWidth`(m), 108 `CausticStrength`(버퍼 112바이트 유지). 파도 표는 `OceanWavesComponent`로 CPU가 만들며(`WaterSurface::BuildOceanSpectrum`) `oceanVS`·`coastalDioramaOceanVS`·`waterSurfaceVS`의 정점 변위와 물 PS의 픽셀 법선이 이 버퍼를 읽는다(2026-12-15 R2a).
- DX12의 `t11, space3`에는 디퍼드 조명과 같은 정반사 IBL 큐브를 전달한다. 큐브가 없는 경우 플래그를 끄고 하늘색으로 복귀한다. 정렬 반투명에서 씬 컬러를 다시 복사할 때 `RenderPass`의 상수와 큐브를 함께 바인딩한다.
- `oceanVS`는 `InstanceData.CustomData.w`가 유한한 음수이면 절댓값을 고정 파도 시간(초)으로 사용한다. `WaveShading : TEXCOORD8`의 X는 파도 시간, Y는 `CustomData.z`에서 읽은 픽셀 법선 가중치다. `RestXZ : TEXCOORD9`는 변위 전 월드 좌표로 픽셀 법선 재평가에 쓰인다. 기본 Z=0은 정점 법선을 쓰고 기본 W=0은 공통 시간을 쓴다. `coastalDioramaOceanVS`는 공통 시간과 가중치 0을 전달한다.
- `waterSurfaceVS`·`waterSurfaceFlatVS`도 `CustomData.w` 음수를 고정 파도 시간으로 쓴다. `CustomData.z`는 파도 모드다: 0이면 VS 기본값(`waterSurfaceVS` 파도, `waterSurfaceFlatVS` 평면), 1이면 평면, 2면 파도. `TerrainSystem`은 머티리얼에 `Absorption` 매개변수가 있는(새 물 경로) `WaterBodyComponent`에 `BodyType == Ocean && UseOceanWaves`면 2, 아니면 1을 넣는다(R6a). 정점 색 a < 0.5면 rg = 흐름 방향, b = 속도/4이고 `waterSurfacePS`가 잔물결·거품을 두 위상 흐름 맵으로 민다(`CreateRiverSplineMesh`·`ShallowWaterSolver`, 기존 `waterPS`와 같은 약속).
- `CustomData.y`는 닫힌 볼륨 종류다(R6b): 0 열린 수면, 1 옆면 드로우(`TerrainUtility::CreateWaterSkirtMesh`), 2 옆면이 있는 수체의 수면. 1·2는 보이는 면을 카메라 높이 대신 `WaterLightingData::UnderwaterImmersion`(CPU 물속 판정)만으로 정한다. 옆면 정점의 `texCoord.y`는 수면에서 내려온 깊이(윗줄 0)이고, VS는 윗줄만 수면과 같이 파도로 움직이며 메시의 바깥 수평 법선을 그대로 넘긴다. `RestWaterLevel`은 그 정점 위 수면 높이, `WaveShading : TEXCOORD8`은 `float3`로 z가 `CustomData.y` 값이다. `waterSurfacePS`는 z = 1이면 `ShadeWaterSkirt`로 분기한다.
- `CustomData.x`는 수심 감쇠 표시다(R6c-3): 1이면 정점 색 A가 그 정점의 정지 수심(m)이고, 물 VS가 `OceanDepthWaveScale`(쇄파 한계 2 × 진폭 합 ≤ 0.78 × 수심, CPU `WaterSurface::DepthWaveScale`과 같은 식)로 모든 파도 진폭을 줄인다. `TerrainSystem`이 새 물 경로의 파도 바다 수체(격자·옆면)에만 굽고 켠다. 배율은 `WaveScale : TEXCOORD10`(보간)으로 PS에 넘어가 `EvaluateWaterSurface`가 같은 배율로 파도 법선을 다시 평가한다. 물속 대기 패스의 `WaterSurface.y`는 파도 1/0 대신 카메라 지점의 진폭 배율(0이면 파도 없음)이고 z는 배율을 곱한 진폭 합이다.

### 거품 지속성 버퍼 (D3D12 전용, R5c-1)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `waterFoamHistoryCS` | 832바이트: 0 버퍼 최소 정지 XZ(m), 8 이전 원점과의 정수 텍셀 차이, 16 텍셀 크기(m), 20 파도 시각, 24 감쇠 배율, 28 이력 유효, 32 항적 원천 수(최대 16), 36 항적 감쇠 배율, 40 프레임당 선형 감소량, 48부터 원천마다 `float4` 셋(xy 위치 XZ·z 반지름·w 잠긴 비율, xy 수평 속도·z 흘수 m·w 물에 대한 수평 상대 속력 m/s, xy 선체 첫 축 XZ 방향·z 첫 축 반길이·w 직교 축 반길이 m), 816 `ImpactBounds`(GPU PBF 실제 수면 접촉 맵: xy 최소 월드 XZ, z 1/한변길이 m⁻¹, <=0 비활성) |
| `b1, space3` | `waterFoamHistoryCS` | 물 패스와 같은 1,184바이트 `WaterLightingData`(파도 표·포인트 라이트·FFT/SWE/해안선 SDF/강 유속장 `RiverFlowTex` Bindless 인덱스 포함) |
| `t15, space3` | `waterFoamHistoryCS` | 이전 버퍼(RGBA16F). 원점 이동만큼 정수 텍셀을 밀어 `Load`로 읽는다 |
| `t12, space3` | `waterFoamHistoryCS` | GPU PBF 실제 수면 접촉점 밀도장(`Texture2D<uint>`, 128×128 `R32_UINT`, `pbfWaterImpactCS` 출력). 활성 시 거품 누적 + 로컬 밀도 구배 기반 방사형 확산을 생성하고, CPU 단일 타원 폭포 예측은 폴백으로만 동작 |
| `u2, space3` | `waterFoamHistoryCS` | 1024×1024 RGBA16F, 두 장을 번갈아 쓴다. r = max(이번 접힘 1 − J, 이전 × exp(−dt / 3 s)), g = max(이번 항적, 이전 × exp(−dt / 8 s))(R5c-3), ba 예약 (`BindComputeStorageTexture` slot 0) |
| `t15, space3` | `waterSurfacePS` | 이번 프레임 버퍼. `WaterLightingData::FoamHistory`(752바이트: xy 버퍼 최소 정지 XZ, z 한 변 길이 m, 0이면 없음, w 버퍼의 파도 시각)로 정지 XZ를 텍셀로 바꿔 `Load` 4회로 쌍선형 보간한다 |

- 조명 패스 명령이 그래픽스 상태를 묶기 전에 갱신한다. 파도 표(`OceanWaveCount > 0`)나 항적 원천(물에 잠긴 `BuoyancyComponent` + `RigidBodyComponent`, 카메라에서 가까운 16개)이 있고 ForwardTransparent가 켜진 메인 장면에서만 돈다. 버퍼는 카메라 주변 256 m(반경 128 m, 텍셀 0.25 m)이고, 버퍼 좌표는 정지 XZ에서 누적 바람 표류(풍향 0.3 m/s)를 뺀 값이라 원점은 정수 텍셀로만 움직인다.
- 물 PS는 파도 시각이 버퍼 시각과 0.05초 넘게 다르면(`CustomData.w` 고정 시각) 버퍼를 읽지 않고, 가장자리 8 m에서 이력을 0으로 줄인다. 이력은 진폭 배율 1 기준이라 `WaveScale`(R6c-3)을 곱해 마루 덮임 `saturate((max(1 − J, 이력) − 0.2) × 2)`에 쓰고, g(항적)는 파도와 관계없이 덮임에 더한다. DX12가 아니면 버퍼가 없고 순간값만 쓴다.

### 물체 항적 높이장 (D3D12 전용, B1)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `waterWakeCS` | 1,072바이트: 0 버퍼 최소 월드 XZ(m), 8 이전 원점과의 정수 텍셀 차이, 16 텍셀 크기(m), 20·24·28 도약 개구리 계수((2 − αΔt)/(1 + αΔt), 1/(1 + αΔt), gΔt²/(Δx(1 + αΔt))), 32 이력 유효, 36 원천 수(최대 16), 40 흡수 띠 폭(m), 44 `ImpactPulseNow`, 48부터 `float4 Kernel[13]`(√(−∇²) 커널, (\|i\|, \|j\|) → \|i\| × 7 + \|j\|), 256부터 이번 단계 원천 16개, 512부터 다음 단계 원천 16개(xy 위치 XZ, z 쓰지 않음, w 흘수 m), 768부터 선체 타원 16개(xy 첫 축 XZ 방향, z 첫 축 반길이 m, w 직교 축 반길이 m), 1024 `ImpactBounds`(xy 최소 월드 XZ, z 1/한변길이 m⁻¹, w `ImpactPulseNext`), 1040 `ShoreSdfBounds`(xy 최소 월드 XZ, z 1/한변길이 m⁻¹, w 장애물 반사율), 1056 `RiverFlowBounds`(xy 최소 월드 XZ, z 1/한변길이 m⁻¹, w `RiverFlowStrength * dt`) |
| `t12, space3` | `waterWakeCS` | GPU PBF 실제 수면 접촉점 밀도장(`Texture2D<uint>`, 128×128 `R32_UINT`, `pbfWaterImpactCS` 출력). 각 분기 물줄기의 실제 착수점에서 맥동 수두와 기울기를 iWave에 주입 |
| `t17, space3` | `waterWakeCS` | 2D 해안선 SDF(`Texture2D<float4>`, 256×256 `RGBA32F`, `r=signedDist m`, `gb=벽→물 법선 XZ`, `a=수심 m`). `signedDist <= 0`인 지형·수변 바위 셀에서 노이만 반사 경계(`centerVal * reflectivity`)를 적용 |
| `t18, space3` | `waterWakeCS` | 이전 상태(RGBA16F). 원점 이동만큼 정수 텍셀을 밀어 `Load`로 읽는다(13×13 이웃은 그룹 공유 메모리) |
| `t20, space3` | `waterWakeCS` | 베이크된 2D 강 유속장(`Texture2D<float2>`, `R16G16_FLOAT`, `RiverFlowFieldBaker` 출력, world `(vx, vz)` m/s). `RiverFlowBounds.z > 0`일 때 항적 파동을 하류로 세미-라그랑지안 이류 |
| `u2, space3` | `waterWakeCS` | 512×512 RGBA16F, 두 장을 번갈아 쓴다. r = h + D(다음 단계 원천 기준), g = h, ba = h의 XZ 기울기 (`BindComputeStorageTexture` slot 0) |
| `t18, space3` | `waterSurfaceVS`·`waterSurfaceFlatVS`·`waterSurfacePS` | 최신 상태. `WaterLightingData::WakeHeight`(768바이트: xy 버퍼 최소 월드 XZ, z 한 변 길이 m, 0이면 없음)로 월드 XZ를 텍셀로 바꿔 `Load` 4회로 gba를 쌍선형 보간한다. VS는 높이로 정점을 올리고 PS는 기울기를 수면 기울기에 더한다 |
| `t19, space3` | `waterSurfacePS`·`liquidSurfaceCompositePS` | 수면·3D 액체 전용 반해상도 DXR 레이트레이싱 반사(U1-2, `waterRaytracedReflectionRTCS` 출력 `RGBA16F`, rgb=반사 복사량, a=히트 마스크). `WaterLightingData::HasWaterRaytracedReflection`(오프셋 184)이 1일 때 알파 가중 2×2 보간으로 1순위 샘플링하고 미스 픽셀은 SSR → SkyView/IBL로 폴백한다 |

- `waterRaytracedReflectionRTCS`(cs_6_5, DXR/Vulkan RayQuery): `b0, space0`(`CommonData`, `EnvironmentPadding.x`=정지 수면 Y, `y>0.001`일 때 활성), `b1, space3`(`RaytracedReflectionParams` 144B), `t4, space3`(불투명 깊이), `t10, space3`(IBL Irradiance), `t13, space3`(TLAS), `t0, space2`(광원 버퍼), `u2, space3`(반해상도 출력 `RGBA16F`, `BindComputeStorageTexture` slot 0). 레이트레이싱 반사가 켜져 있고 활성 수면이 있을 때만 조명 패스 안에서 실행한다.
- **GPU OceanFFT & ShallowWater2D (U3-1 / U3-3, `space4` Bindless)**: `oceanSpectrumCS`(`b0, space3` 32B, `t0`, `u2/u3`) + Stockham Radix-2 `oceanFftCS`(`b0, space3` 32B, `t0/t1`, `u2/u3`)가 `m_DisplacementTex`(`dx, dy, dz, foamMask`)·`m_NormalJacobianTex`(`nx, ny, nz, jacobian`)를 생성하고, 활성 `ShallowWater` 수체가 있을 때 `shallowWater2DCS`(`b0, space3` 320B, `t0/t1`, `u2/u3`)가 `m_SurfaceTex`(`eta, velX, velZ, obstacle`)를 갱신한다. `space3` 슬롯을 추가 소비하지 않고 `rhi->GetBindlessIndex(...)`로 `ALL_SHADER_RESOURCE` 전이 후 `WaterLightingData`(오프셋 1,056~1,103)에 `space4` Bindless 인덱스를 전달하며, `oceanWaves.hlsli`(`EvaluateOcean`, `SampleShallowWater2D`)·`waterSurfaceVertex.hlsli`·`waterSurfacePS.hlsl`이 `g_BindlessTextures2D[]`로 읽는다. CVar: `r.Water.OceanFFT`(기본 `true`), `r.Water.OceanFFTResolution`(기본 `128`), `r.Water.OceanFFTBlend`(기본 `0.65`), `r.Water.ShallowWater2D`(기본 `true`).

- `pbfWaterImpactCS`(Compute, `[numthreads(256, 1, 1)]`): `b0, space3`(`WaterImpactSplatParams` 96B: `ImpactLocalToWorld`, `ImpactOriginAndInvSpan`, `ImpactResolution`, `ImpactMaxParticles`, `ImpactPassMode`), `u0, space3`(`gParticles`), `u2, space3`(`gWaterImpactU32`, 128×128 `R32_UINT`). `PassMode 0`으로 클리어 후 `PassMode 1`으로 수면 접촉(`-999`)·수면 유입(`+500`) 입자를 3×3 가중 스플랫해 직후 프레임의 `waterFoamHistoryCS`·`waterWakeCS`(`t12, space3`)에 공급한다.
- Tessendorf iWave: ∂²h/∂t² + α∂h/∂t = −g√(−∇²)(h + D), Δt = 1/60초 고정(프레임당 최대 4단계), α = 0.2/s, 텍셀 0.25 m, 카메라 주변 128 m, 가장자리 8 m 흡수 띠. D는 원천마다 흘수 × (1 − q)², q = (첫 축 거리/a)² + (직교 축 거리/b)²(선체 상자를 수평면에 눕힌 타원)다. 커널은 CPU가 한 번 만들고 분산 자체 확인에 실패하면 항적 높이장을 끈다.
- 물 패스가 켜진 메인 장면에서 항적 원천이 있거나, 원천이 사라진 뒤 20초 동안 돈다. 원천은 거품 버퍼와 같은 `CollectWaterWakeSources`다. 대기 패스(물속 시점)는 읽지 않는다.

### 통합 GPU 스플래시 & 8×8 옵티컬 플로우 플립북 (U2-1..U2-3, Feature 2)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `waterSplashSimCS` | `WaterSplashSimParams` 1,600바이트 (`WindAndDeltaTime`, `TimeGravityDragReset`, `MaxParticles`, `SpawnStart`, `TotalSpawnCount`, `EmitterCount`, `Emitters[32]` @ 64) |
| `u0, space3` | `waterSplashSimCS` | `RWStructuredBuffer<GpuSplashParticle>` (64바이트 스트라이드, `BindComputeStorageBuffer` slot 0, 디스패치 후 `TransitionStorageBufferToShaderRead`) |
| `b0, space0` / `t0, space2` | `waterSplashVS` | `CommonData` 및 `StructuredBuffer<GpuSplashParticle>` (`BindInstanceBuffer` slot 0, `Draw(MaxParticles * 6)`) |
| `b0, space3` / `b1, space3` | `waterSplashPS` | `WaterSplashRenderParams` 96바이트 및 1,184바이트 `WaterLightingData` |
| `t0`·`t1`·`s0`·`s1, space1` | `waterSplashPS` | 8×8 컬러/알파 플립북 아틀라스(`t0`) 및 8×8 옵티컬 플로우 모션 맵(`t1`, 디스크 에셋 부재 시 512×512 프로시저럴 생성; `space4` Bindless `SplashAtlasTex`/`SplashFlowMapTex`로 `pbfWhitewaterPS`와 공유) |
| `t4`·`t11`·`t14, space3` | `waterSplashPS` | 씬 깊이(소프트 파티클 페이드), 환경광 IBL 큐브, SkyView LUT (`WaterSplashPass`는 `LiquidSurfacePass` 직후·`Distortion`/`TAA` 이전에 DSV 없이 AlphaBlend 합성; 비활성·유휴 시 0 VRAM / 0 디스패치) |

### 수중 볼류메트릭 빛줄기 (Feature 5, UnderwaterImmersion > 0.001 전용)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space0` / `b0, space3` | `underwaterGodRaysCS` | `CommonData` 및 `UnderwaterGodRaysParams` 416바이트 (`PrevViewProjection` @ 0, `ShadowMatrices[3]` @ 64, `ShadowSplitsAndBias` @ 256, `SunDirectionAndIntensity` @ 272, `WaterAbsorptionAndRestY` @ 304, `IntensityAndFlags` @ 368, `FullWidth` @ 384, `HistoryValid` @ 400) |
| `t0, s0, space1` | `underwaterGodRaysCS` | 수면 잔물결 기울기 맵 (`WaterRippleSlope.png`, 커스틱 커튼 변조) |
| `t0`~`t3, space3` | `underwaterGodRaysCS` | `gDepth`(`t0`), `gTranslucentDepth`(`t1`), `gShadow`(`t2`), `gPrevGodRays`(`t3`, 이전 반해상도 핑퐁 결과, `.Load()` 전용) |
| `u2, space3` → `t21, space3` | `underwaterGodRaysCS` → `postProcessAtmospherePS` | 반해상도 `RGBA16F` 시간 누적 빛줄기(`rgb`=산란 복사량, `a`=선형 광선 거리). 수면 위(`UnderwaterImmersion <= 0.001` 또는 `r.Underwater.GodRays=false`)에서는 타깃을 즉시 해제하고 0 디스패치 |

### Opt-In Hero Fluid 확장 (U4-1 / U4-2 / U4-3, Feature 6 — 기본 OFF = 0 VRAM / 0 ms)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` / `b1, space3` | `pbfAnisotropyCS` | `PbfSimParams` 1,920바이트 및 `PbfAnisotropyParams` 32바이트 (`AnisoHashGridBindlessIndex` @ 0, `AnisoSmoothingLambda` @ 4, `AnisoMaxScale` @ 16, `AnisoMinNeighbors` @ 20) |
| `u0`·`u1, space3` / `t0.., space5` | `pbfAnisotropyCS` | `gParticles`(`u0`), `RWStructuredBuffer<GpuParticleAnisotropy>` 64바이트 출력(`u1`), `gHashGrid`(`space5` Bindless) |
| `b1, space3` / `t0.., space5` | `pbfSsfrSplatCS` | `SsfrSplatParams` 240바이트 (`SsfrAnisotropyBufferIndex` @ 224, `0xFFFFFFFFu`이면 기존 구형 스플랫 경로 유지; 활성 시 `space5` Bindless에서 `GpuParticleAnisotropy` 조회) |
| `b0, space3` | `flipApicP2GCS`, `flipApicPressureCS`, `flipApicG2PCS` | `FlipApicParams` 128바이트 (`BoundsHalfExtents` @ 0, `GridDimX` @ 32, `PassMode` @ 64, `CellSize` @ 96, `TerrainFloorPlane` @ 112) |
| `u0`·`u1`·`u2`·`u3, space3` / `t0`~`t2, space3` / `space5` | `flipApic*CS` | `gParticles`(`u0`), `gGridAccum`/`gAffineOut`(`u1`), `RGBA16F`/`RG16F` 3D 속도·압력 볼륨(`u2`·`u3`, 매 `Dispatch` 전 `BindComputeStorageTexture` 재바인딩), 128³ 충돌 SDF·지형 높이(`t0`~`t2`), 직전 프레임 `GpuFlipParticleAffine`(`space5` Bindless) |
| `b0, space3` / `t0, space3` / `u2, space3` | `heroFluidSdf128CS` | `PbfSimParams` 1,920바이트, 지형 높이맵 `R32G32F`(`t0`), 128³ `R16_FLOAT` 로컬 충돌 SDF `RWTexture3D<float>`(`u2`) |

### 프로브 GI 바인딩 (D3D12 전용)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `t13, space3` | `probeGITraceRTCS` | TLAS. 반사와 같은 광선 마스크(`RAYTRACING_MASK_REFLECTION`, 그림자 `RAYTRACING_MASK_REFLECTION_SHADOW`) |
| `t10`·`t11, space3` | `probeGITraceRTCS` | 조명 패스가 묶은 조도·미리 거른 환경 맵. `HasIBLMaps`가 1일 때만 읽음 |
| `t6, space3` | `probeGITraceRTCS` | 광원 버퍼(조명 패스가 묶음) |
| `t0.., space4`·`space5` | `probeGI*RTCS` | 번호로 읽는 텍스처·버퍼(닿은 면 재질, 섞기 패스의 광선 결과) |
| `u2, space3` | `probeGITraceRTCS` | RGBA16F 광선 결과. 열 = 광선, 행 = 이번 프레임 갱신 순서. rgb 밝기, a 거리(뒷면은 음수) |
| `u2, space3` | `probeGIBlendIrradianceRTCS` | RGBA16F 조도 아틀라스. 프로브마다 10×10 칸(8×8 + 테두리) |
| `u2, space3` | `probeGIBlendDistanceRTCS` | RGBA16F 거리 아틀라스. 프로브마다 18×18 칸(16×16 + 테두리), rg = 거리, 거리 제곱 |
| `u2, space3` | `probeGIRelocateRTCS` | RGBA16F 프로브 상태. 텍셀 (x + y × 개수X, z), rgb 이동량(m), a 사용 여부 |
| `b1, space3` | `probeGI*RTCS` | `ProbeGIUpdateParams` 192바이트(`probeGI.hlsli`). 추적은 상태·지난 프레임 아틀라스를 번호로 읽는다(다중 반사) |

아틀라스에서 프로브 (x, y, z)의 칸은 열 `x + y × 개수X`, 행 `z`이며 `ProbeGrid.h`와 `probeGI.hlsli`가 같은 규칙을 쓴다.
`lightingPS`는 조명 패스의 기본 슬롯 `t0~t15, space3`이 모두 쓰이고 `t16`은 Aerial Perspective가 사용하므로(`t6`은 광원 버퍼) 재질 슬롯 `t2`(조도)·`t3`(거리)·`t4`(프로브 상태) `space1`에 묶는다(구름이 `t0`·`t1`을 씀). 아틀라스는 `gBufferSampler`(`s0, space3`, 기본 선형)로 읽는다(작성 당시 재질 샘플러 표 문제 때문이었으며 2026-12-06 G6 이후에도 그대로 둔다). `LightingPassData.ProbeGI`(`ProbeGILightingData`, 64바이트)의 `Enabled`가 1일 때만 읽고, 그리기 뒤 세 슬롯을 비운다.

### ReSTIR DI/GI 바인딩 (D3D12/Vulkan Compute, Q6-C)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space0` | `restirDiTemporalCS`, `restirGiResampleCS` | `CommonData` (`ViewProjection`으로 정적 픽셀 재투영 및 TAA 지터 상쇄) |
| `b0, space3` | 세 ReSTIR Compute | `ReSTIRParams` 256바이트 (`InvViewProj`, `PrevViewProj` 정방향 행렬 포함) |
| `b1, space3` | `restirDiTemporalCS`, `restirGiResampleCS` | `ReSTIRPrevCameraData` 80바이트 (`PrevInvViewProj`, `PrevCameraPosAndPad`) |
| `t0`~`t5, space3` | `restirDiTemporalCS`, `restirGiResampleCS` | 현재 깊이·법선·알베도·모션벡터 및 이전 깊이·법선 (`restirDiSpatialCS`는 `t0`~`t2`) |
| `t6, space3` | `restirDiTemporalCS`, `restirDiSpatialCS` | 광원 버퍼 `gLightBuffer` (`BindStorageBuffer` slot `0`) |
| `t8` / `t9, space3` | DI(`t8`, 32B) / GI(`t9`, 64B) | 이전·임시 리저버 `StructuredBuffer` (`BindStorageBuffer` slot `1`·`2`, 버퍼 stride 동적 반영) |
| `t12`·`t13, space3` | `restirGiResampleCS` | 직전 프레임 장면 색(`t12`)·선택적 단일 옥타헤드럴 프로브 폴백(`t13`). `isLighting` 템플릿의 `TextureCube` 슬롯(`t7`/`t10`/`t11`) 회피 |
| `u0, space3` | 세 ReSTIR Compute | 출력 리저버 `RWStructuredBuffer` (`BindComputeStorageBuffer` slot `0`) |
| `u2, space3` | `restirDiSpatialCS`, `restirGiResampleCS` | 출력 조명 `RWTexture2D<float4>` (`RGBA16F`, 디스패치 후 `ShaderResource` 전이하여 `lightingPS`에서 `space4` Bindless로 샘플링) |

### Virtual Shadow Maps (VSM) 바인딩 (D3D12/Vulkan Compute + Depth Raster, Q6-B)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `SV_VertexID` | `vsmClearPageVS` | 정점 버퍼 없는 3-정점 풀스크린 삼각형(`z = 1.0`). 활성 `128×128` 뷰포트/시저 타일만 `D32_FLOAT` 깊이를 `1.0`으로 초기화(`ShadowDepthPS` 페어링, `DepthCompareOp::Always`) |
| `b0, space3` | `vsmClearRequestsCS`, `vsmMarkPagesCS`, `vsmResolveShadowCS` | `VSMParams` 176바이트 (`InvViewProj`, `CameraPosAndNear`, `ScreenSizeAndInv`, `PhysicalAtlasParams`, `ClipmapBaseAndPcf`, `DirectionalLightDir`, `Counts`, `AtlasGridAndFrame`) |
| `t0`·`t1`·`t2, space3` | `vsmMarkPagesCS`(`t0`), `vsmResolveShadowCS`(`t0`~`t2`) | 씬 깊이 `D32_FLOAT`(`t0`), G-Buffer 법선(`t1`), 영속 물리 페이지 풀 `D32_FLOAT`(`t2`, 기본 1,024페이지 = `4096×4096`) |
| `t6, space3` | `vsmMarkPagesCS`, `vsmResolveShadowCS` | `ByteAddressBuffer gVSMMetadata` 13,184바이트 (`BindStorageBuffer` slot `0`, 오프셋 `0`: `VSMClipmapLevelData[8]`, `896`: `VSMLightData[32]`, `2944`: `VSMVirtualMapData[128]`) |
| `t8, space3` | `vsmResolveShadowCS` | `StructuredBuffer<VSMPageTableEntry> gPageTable` (`BindStorageBuffer` slot `1`, 16바이트 스트라이드, 활성 가상 맵 × 16,384 엔트리) |
| `u0`·`u1, space3` | `vsmClearRequestsCS`, `vsmMarkPagesCS` | `RWStructuredBuffer<uint> gPageRequestFlags` (`u0`, 프레임당 요청 플래그, 0-stall 링 리드백 복사) 및 `gMarkStats` (`u1`, 16바이트 통계 카운터) |
| `u2, space3` | `vsmResolveShadowCS` | 출력 그림자 마스크 `RWTexture2D<float4>` (`RGBA16F`: `r`=방향광, `g`=로컬광, `b`=합성, `a`=정규화 클립맵 레벨. 디스패치 후 `ShaderResource` 전이하여 `lightingPS`가 `space4` Bindless로 샘플링) |

### Meshlet + GPU-Driven Culling + Visibility Buffer 바인딩 (D3D12/Vulkan/WebGPU 호환, Q6-A)

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `u1, space3` | `visibilityBufferArgsInitCS` | 64바이트 `RWByteAddressBuffer gIndirectArgs` (`BindComputeStorageBuffer` slot `1`, `ERHIBufferType::IndirectArgs`). `gIndirectArgs[0] = 372u`(메시렛당 최대 인덱스 `124×3`), `InstanceCount` 및 Pass2 카운터를 `0`으로 초기화 |
| `b0, space3` | `meshletCullCS` | `MeshletCullParams` 272바이트 (`ViewProj`, `PrevViewProj`, `FrustumPlanes[6]`, `CameraPosAndBias`, `HiZInfo`, `Control`) |
| `b1, space3` | `meshletCullCS`, `visibilityBufferResolveCS` | `VisSceneBufferLayout` 32바이트 (통합 정적 메시렛 풀 바이트 오프셋 4개 + `GeomBufferBindlessIndex`/`InstancesBufferBindlessIndex` + `DebugViewMode`) |
| `t0, space3` | `meshletCullCS` | 직전 프레임 보수적 Max-Depth Hi-Z (`R32_FLOAT`, Standard-Z `0=Near, 1=Far`) |
| `t6`·`t8`·`t9, space3` | `meshletCullCS` | 통합 정적 메시렛·정점 `ByteAddressBuffer`(`t6`), 프레임 인스턴스(`t8`, 160B), 메시렛 컬링 후보(`t9`, 16B) |
| `u0`·`u1, space3` | `meshletCullCS` | 가시 메시렛 큐 `RWStructuredBuffer<VisibleMeshletCommand>`(`u0`, 16B) 및 간접 드로우 인자(`u1`, `InterlockedAdd`로 `InstanceCount` 증가) |
| `b0, space0` / `b0, space3` | `visibilityBufferVS` | `CommonData`(`b0, space0`) 및 `VisSceneBufferLayout`(`b0, space3`) |
| `t0, space2` / `t0.., space5` | `visibilityBufferVS` | 가시 메시렛 큐 `StructuredBuffer<VisibleMeshletCommand>`(`BindInstanceBuffer` → `t0, space2`) 및 `gBindlessBuffers[]`(`space5`, `geomBuf`/`instBuf` 정점 풀링; WebGPU 폴백은 `t6`/`t8, space3`). `DrawIndexedInstancedIndirect` 1회로 `R32_UINT` Visibility ID 출력 |
| `b0, space3` / `t0`·`t6`·`t8`·`t9, space3` | `visibilityBufferResolveCS` | `VisibilityResolveParams` 160B, `Texture2D<uint> gVisibilityBuffer`(`t0`), 정적 메시렛 풀(`t6`), 인스턴스(`t8`), 머티리얼(`t9`, 48B) |
| `u2`~`u5, space3` | `visibilityBufferResolveCS` | `gOutDiffuse`/`gOutNormal`/`gOutPBR`/`gOutEmission` (`RGBA16F`). 라이브 디버그/리졸브 오버레이(`u2`)를 `ShaderResource`로 전이하여 `lightingPS`가 `space4` Bindless(`VisBufOverlayTex`)로 샘플링 |

### GPU 드리븐 지오메트리 바인딩 (D3D12 전용, 2026-11-29)

Geometry 패스의 정적 메시를 GPU에서 컬링하는 Compute 두 개(`gpuDrivenArgsInitCS`, `gpuDrivenFrustumCullCS`)가 `gpuDriven.hlsli`의 같은 바인딩을 쓴다.
옵션(`Renderer::SetGpuDrivenGeometryEnabled`, 기본 꺼짐)을 켠 경우에만 실행한다. 상수 버퍼는 쓰지 않고 프러스텀과 개수는 후보 버퍼 앞 128바이트에 둔다.

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `t6, space3` | 두 Compute | `ByteAddressBuffer` 후보. 앞 128바이트 = 프러스텀 평면 `float4[6]`(xyz 법선, w 거리) + `uint4`(x 후보 수, y 배치 수, 오프셋 96), 뒤 = 후보 128바이트 배열 (`BindStorageBuffer` slot `0`) |
| `t9, space3` | `gpuDrivenArgsInitCS` | `StructuredBuffer<uint>` 배치별 인덱스 수 (`BindStorageBuffer` slot `2`) |
| `u0, space3` | `gpuDrivenFrustumCullCS` | 보이는 인스턴스. `RWStructuredBuffer`, 96바이트 = `InstanceData`와 같은 바이트. 배치의 `firstCandidate`부터 앞에서 채움 (`BindComputeStorageBuffer` slot `0`, `ERHIBufferType::Storage`) |
| `u1, space3` | 두 Compute | 배치마다 `D3D12_DRAW_INDEXED_ARGUMENTS` 20바이트(`uint` 5개). 초기화 Compute가 인덱스 수만 쓰고 컬링 Compute가 `InstanceCount`를 `InterlockedAdd`로 센다 (`BindComputeStorageBuffer` slot `1`, `ERHIBufferType::IndirectArgs`) |
| `t0, space2` | `gbufferVS` | 컬링 뒤 `u0` 버퍼를 `BindInstanceBuffer(buffer, firstCandidate * 96)`로 묶는다. 셰이더는 CPU 경로와 같고 바뀌지 않는다 |

후보 128바이트(`GpuDrivenCandidate`): `InstanceData` 96바이트, `boundsMin.xyz` + 배치 번호(`uint`), `boundsMax.xyz` + 출력 시작 위치(`uint`, 인스턴스 단위).
`GpuDrivenGeometry.h`의 `GpuDrivenHeader`·`GpuDrivenCandidate`와 `gpuDriven.hlsli`의 `GPU_DRIVEN_*` 상수가 같아야 한다.
`t6`·`t9`는 조명 패스의 광원 버퍼·타일 목록 슬롯(`m_StorageBuffers[0]`·`[2]`)을 같은 Compute 안에서만 빌려 쓰고 끝나면 비우며, 조명 패스가 다시 묶는다.
- **식생 Hi-Z 오클루전 버퍼 (Phase 3-A, 2026-12-16)**: `hizBuildCS`가 조명 패스 직전 `t0, space3`(GBuffer 위치)에서 8×8 Max-Depth(`R32_FLOAT`)를 `u2, space3`로 굽고, 다음 프레임 `foliageCullCS`가 `t0, space3`로 읽어 언덕·지형 뒤 가려진 식생 인스턴스를 컬링한다(그림자 패스 제외, 디스패치 후 `t0, space3` 언바인드).
쓴 뒤 `u0` 버퍼는 `TransitionStorageBufferToShaderRead`, `u1` 버퍼는 `TransitionBufferToIndirectArgument`(간접 인자 + 복사 원본)로 읽기 상태가 된다. 한 프레임에서 컬링을 반복하면 실행마다 다른 버퍼를 쓴다.

### 재질 알파 기준값

재질 상수 `materialFlags`(`b0, space3`)의 상위 8비트는 Masked 재질의 알파 기준값이다(1~255, 0은 Masked 아님).
`PackMaterialAlphaCutoff`(`MaterialInterface.h`)와 `GetAlphaDiscardThreshold`(`shading_flags.hlsli`)가 일치해야 한다.
`shadowDepthMaskedPS`는 `gbufferPS`와 같은 재질 상수, `t0`·`s0, space1`을 읽는다.

### 분리 데이터 맵 (`gbufferPS`)

`gbufferPS`는 `t7`~`t10, space1`에서 분리 Roughness·Metallic·AO·Cavity(R 채널, BC4 선형)를 `s0, space1`로 읽는다. `materialFlags` 비트 4~7(`FLAG_HAS_ROUGHNESS_MAP`~`FLAG_HAS_CAVITY_MAP`)이 켜진 슬롯만 읽으며, 켜져 있으면 `t2` 묶음 값보다 우선한다. C++ `EMaterialFeatureFlags`와의 일치는 `MaterialFeatureFlagsCheck`가 검사한다.

## Change Checklist

When adding or moving a binding:

1. Assign a resource group and register number without overlapping an existing
   binding of the same resource class and space.
2. Update the HLSL `register(..., spaceN)` declaration.
3. Update the matching GLSL `layout(set = N, binding = M)` declaration.
4. Update the D3D12 root-signature descriptor range, including `RegisterSpace`.
5. Update descriptor-set creation/binding code for Vulkan and descriptor-heap
   binding code for D3D12.
6. Rebuild and validate both shader backends.

### 모션 벡터와 TAA 바인딩 (D3D12 전용)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `t0, space2` | `motionVectorVS` | 이번·이전 월드 행렬 쌍(128바이트) |
| `b0, space2` | `motionVectorSkinningVS` | 이번·이전 월드 행렬 |
| `b0, space2` | `motionVectorTerrainVS` | 이번·이전 월드 행렬과 `HeightfieldData`(x 최대 높이, yz 칸 간격) 144바이트 (RHI CBV slot `1`) |
| `t8, space3` | `motionVectorTerrainVS` | 지형 높이맵(`terrainVS`와 같은 슬롯, `BindTexture` slot `TerrainHeightmapSlot` = 24) |
| `t0, space2` | `motionVectorSkinningVS` | 이번 프레임 뼈 256개 뒤에 이전 프레임 256개 |
| `b1, space3` | `motionVector*` | `MotionConstants` 192바이트 |
| `t4, space3` | `motionVectorPS` | G-Buffer 위치 |
| `b1, space3` | `temporalAAPS` | `TemporalAAParams` 240바이트. 현재·이전 VP는 지터 제외, 깊이 복원용 역행렬은 이번 지터 포함 |
| `t0`~`t5`, `s0`, `space3` | `temporalAAPS` | 디퓨즈, 장면 색 복사본, 이전 결과(RGB 압축 색, A 선형 뷰 깊이, 하늘 0), 모션 벡터, 깊이, 반응도 마스크 |
| `b1, space3` | `infiniteGridPS` | `GridDepthParams` 16바이트. 깊이 타깃의 TAA 지터(NDC), 끄면 0 |

### FXAA 바인딩

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `t0, s0, space3` | `postprocess_fxaaPS` | 톤 매핑 후 감마 인코딩된 장면 색과 Linear Clamp 샘플러. 텍셀 크기는 입력 텍스처에서 얻는다. |

### 지형 바인딩

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space2` | `terrainVS`, `terrainShadowDepthVS`, `motionVectorTerrainVS` | `ObjectData`: 월드 행렬, `PickingData`, `HeightfieldData`(x 최대 높이, yz 칸 간격, w Geometry 경계 플래그) 96바이트 (RHI CBV slot `1`) |
| `b0, space2` | `terrainPS` | `TerrainObjectData` 416바이트: 위 96바이트 + `LayerTiling[2]`(레이어 0~7 반복 길이 m, `[i/4][i%4]`) + `LayerTint[8]` + `LayerPbrParams[8]`(x 거칠기, y 금속성, z 노멀 유무, w 플래그: bit0=ORMH 유무, bit1=Triplanar, bit2=BC5 노멀, bit3=타일 반복 완화) + `TerrainShadingParams`(x HeightBlendContrast, y MacroTilingScale, z MacroStart, w MacroEnd) + `TerrainShadingExtra`(x MacroBlendStrength, y CliffCosEnd, z CliffCosStart, w CliffLayerIndex: 0~7 또는 -1 비활성). `Renderer.cpp`의 같은 이름 구조와 일치해야 한다. 지형 드로우만 이 길이로 묶고, VS 쪽은 앞 96바이트만 읽는다 |
| `t0`~`t7, space3` | `terrainPS` | 레이어 0~7 접선 공간 노멀(`TerrainLayerAsset::NormalTexture`, `BindTexture` slot `TerrainLayerNormalBaseSlot` = 16~23). 없으면 폴백 텍스처, `LayerPbrParams[i].z`로 무시. 샘플러는 `s0, space1` |
| `t8, space3` | `terrainVS`, `terrainShadowDepthVS`, `motionVectorTerrainVS` | 높이맵 `R32_FLOAT`, `Load`로 읽음 (`BindTexture` slot `TerrainHeightmapSlot` = 24) |
| `t9`, `t10, space3` | `terrainPS` | 스플랫 가중치: 레이어 0~3, 4~7 (`RGBA8`, `BindTexture` slot 25·26). 샘플러는 `s0, space1` |
| `t11, space3` | `terrainPS`, `terrainShadowDepthPS`, `terrainVS`, `terrainShadowDepthVS`, `motionVectorTerrainVS` | 적설 변위는 수역(0.12 초과 0.5 미만)을 감쇠한다. `terrainSnow.hlsli`는 `b0, space0` 날씨와 `space4` 차폐 깊이도 읽는다. DX12 차폐 깊이와 t8·t11은 정점 및 픽셀 읽기를 허용한다. 구멍 마스크 `R8_UNORM`(255=`ETerrainAttribute::Hole`, 0=표면, `BindTexture` slot `TerrainHoleMaskSlot` = 27). `terrainPS`와 `terrainShadowDepthPS` 모두 픽셀 단위 `Sample >= 0.5` 시 `clip(-1)` |
| `t12`~`t15, space3` | `terrainVS`, 지형 웅덩이 픽셀 셰이더 | `-X`, `+X`, `-Z`, `+Z` 호환 이웃 높이맵(`R32_FLOAT`). `HeightfieldData.w`의 비트 0~3이 켜진 방향만 읽는다. 정점 법선은 `Load`, 웅덩이는 지형 샘플러로 `SampleLevel`을 사용한다 (`TerrainNormalNeighborBaseSlot` = 28~31) |
| `t16`~`t23, space3` | `terrainPS` | 레이어 0~7 ORMH 팩 텍스처(`TerrainLayerAsset::ORMHTexture`: R=AO, G=Roughness, B=Metallic, A=Height, `BindTexture` slot `TerrainLayerOrmhBaseSlot` = 32~39). 없으면 폴백 텍스처, `LayerPbrParams[i].w` bit0으로 무시. 샘플러는 `s0, space1` |
| `t8`~`t15, space1` | `terrainPS` | 레이어 0~7 알베도(`TerrainLayerAsset`). 없으면 흰 텍스처와 기본 색 배율 (slot `8`~`15`) |

평면 타일 반복 완화를 켠 레이어는 타일 격자의 인접한 세 점에서 고정된 회전과 오프셋을 구한다. Albedo·Normal·ORMH에 같은 UV와 기울기를 적용하고, 노멀은 지형 접선 공간에 맞춰 회전한다. 원거리 매크로 혼합 구간에서는 세 맵에 같은 매크로 UV를 쓴다. Triplanar와 함께 켜면 각 투영면의 정삼각 격자에서 타일별 회전·오프셋·배율(0.84~1.16)을 결정한다. UV와 기울기, 시차 방향에 같은 변환을 쓰고 노멀은 축별 녹색 채널 방향을 고려해 역회전한다. 별도 텍스처 바인딩은 없다.

지형 POM은 기존 ORMH.A(흰색이 표면)를 사용한다. 타일 크기의 4%를 최대 깊이로 쓰고 16~32m에서 감쇠한다. 평면은 6~16단계, 반복 완화와 Triplanar는 4~6단계로 탐색한다. 반복 완화는 각 타일의 회전에 맞춰 시차 방향을 돌리고, Triplanar 단독은 축별 높이를 가중 합산해 하나의 월드 교차점을 구한다. 근거리 Albedo·Normal·ORMH만 함께 이동한다. 두 옵션을 함께 켜면 투영면별로 각 타일에서 교차점을 찾는다. 원거리 매크로와 ColorBake에는 시차를 적용하지 않는다. 메시 깊이와 그림자 형상은 유지한다.

`TerrainSampleCliffSurface`는 자동 절벽의 Triplanar·반복 완화·ORMH가 모두 활성화된 경우 기존 ORMH.A를 매크로 배율의 0.31배와 0.83배로 읽는다. 월드 좌표에서 두 방향의 균열을 만들고 화면 기울기로 폭을 필터링한다. 큰 암반의 색과 균열은 terrainPS와 terrainColorBakeCS가 공유한다. 노멀·AO·거칠기는 화면 음영에만 쓰며 추가 바인딩은 없다. `saturate(2 * MacroBlendStrength)`가 전체 효과의 강도다.
| `s0, space1` | `terrainPS`, `terrainShadowDepthPS` | 기본 샘플러. 레이어는 분기 안에서 읽으므로 `SampleGrad`(Planar/Triplanar 월드 기울기) |

머티리얼 텍스처 범위 `t0`~`t7, space1`(셰이더 그래프 `TextureSample` 슬롯 0~7)에는 지형 데이터를 두지 않는다(2026-11-24 T3-a). `space3` 샘플러 표는 `s0`~`s7`뿐이라 슬롯 16 이상(`t8`~`t10, space3`)은 `BindTexture`로 텍스처만 묶는다. 지형을 그리는 G-Buffer·그림자·모션 벡터 패스는 `space3`의 `t8`~`t10`을 쓰지 않는다(포워드 패스의 `t10`~`t12` IBL은 불투명 지형과 겹치지 않음). `t0`·`t2`·`t3, space1`은 지형 머티리얼(`TerrainMaterial`) 자리로 `terrainPS`는 읽지 않는다.

셰이더 그래프 슬롯 1~7은 그 슬롯을 읽는 노드가 정한 형식으로 선언한다(2026-12-07 G10): 기본 `Texture2D`, `Shader.TextureSampleCube`는 `TextureCube`, `Shader.TextureSample3D`는 `Texture3D`, `Shader.TextureSampleArray`는 `Texture2DArray`. 한 슬롯에 형식을 섞으면 컴파일 오류다. 빈 슬롯은 형식과 관계없이 2D null SRV가 묶이며 셰이더는 존재 비트로 샘플을 건너뛴다. 그래프 ForwardTransparent PS의 `Shader.SceneDepth`·`Shader.DepthFade`는 패스 텍스처 `t4, space3`(G-Buffer 위치, `forwardParticlePS`·`waterPS`와 같은 자리)를 `g_ScenePosition`으로 읽는다.

정적 메시 드로우(CPU 인스턴스 배치·GPU Driven, 스키닝 제외)는 `b0, space2`(RHI CBV slot `1`)에 176바이트를 묶는다. 앞 32바이트는 메시 로컬 경계(`float3 min`, pad, `float3 max`, pad)이며 뒤 144바이트는 아래 식생 공통 좌표 데이터다. 셰이더 그래프 `Shader.ObjectBounds`는 이 슬롯의 앞 32바이트를 읽고, 기본 정적 메시 VS는 식생 모드에 따라 공통 좌표 데이터를 사용한다. 지형·스키닝·스프라이트·파티클은 같은 슬롯을 자기 상수로 쓴다.

데칼 도메인 그래프 PS(2026-12-07 G11)는 `decalPS`와 같은 자리를 쓴다: `b0, space0` 카메라, `t0`·`t1, space3` G-Buffer 위치·데칼 전 법선 복사본, `b1, space3` `DecalParams`. 추가로 `MaterialInterface::Bind(2)`가 `b0, space3` 재질 상수와 `t0~t10`·샘플러 `space1` 그래프 텍스처를 묶는다. 출력은 RT0~2(쓰기 마스크 RGB)뿐이다.

그래프 반투명 PS의 투과(2026-12-07 G9, `thickness` 연결 시)는 `t0, space3` 장면 색 복사본, `b0, space0`의 `ViewProjection`, 그리고 `t18, space3`(RHI slot 34) 장면 색 밉 피라미드(장면 1/2 크기 RGBA16F, 밉 4단, `s0, space3` 기본 3선형 샘플러)를 쓴다. 프로필 반투명 패스와 OIT 누적 패스가 피라미드를 묶으며 DX12·Compute가 없으면 비어 있다(셰이더는 밉 수로 확인).

`sceneColorMipsCS`(Compute, 패스 밖): `t0, space3` 장면 색 복사본(`BindTexture` slot `MAX_MATERIAL_TEXTURE_SLOTS`), `u2`~`u5, space3` 피라미드 밉 0~3(`BindComputeStorageTexture(pyramid, slot, mip)`, slot = mip). 그룹 8×8, Dispatch = ⌈밉 0 크기 / 16⌉.

후처리 도메인 그래프 PS(2026-12-07 G11b)는 `FullscreenQuadVS`와 쓴다: `b0, space0` 카메라(장면 입력이 있을 때), `t0, space3`(RHI slot 16) 앞 효과의 결과(장면 색, `s0, space3` 클램프), `t1`·`t2, space3` G-Buffer 위치·법선(장면 입력이 없으면 null SRV). `MaterialInterface::Bind(2)`가 `b0, space3` 재질 상수와 `t0~t10`·샘플러 `space1` 그래프 텍스처를 묶는다. 출력은 HDR 타깃(`R16G16B16A16_FLOAT`) 하나다. 손 셰이더 후처리 머티리얼 효과는 이전처럼 `b0, space3`에 MaterialConstants 머리 없는 원시 매개변수 버퍼를 묶는다.

### 디퍼드 데칼 바인딩 (D3D12 전용)

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space0` | `decalVS` | G-Buffer를 그린 카메라(TAA를 켜면 지터 포함) |
| `b1, space3` | `decalVS`, `decalPS` | `DecalParams` 240바이트(`decal.hlsli`). `DeferredSceneSurfaces.cpp`의 `DecalParams`와 일치해야 한다 |
| `t0`, `t1, space3` | `decalPS` | G-Buffer 위치, 데칼 패스 직전에 복사한 G-Buffer 법선(a에 셰이딩 플래그) |
| `t0`~`t2`, `s0, space1` | `decalPS` | 기본 색, 접선 공간 법선, 표면(R 거칠기·G 금속성·B 캐비티) 텍스처. 없으면 흰 텍스처를 묶고 `TextureFlags`로 무시한다. `TextureFlags` 비트 3은 노멀 텍스처의 BC5 여부를 전달한다 |

`decalPS`는 `SV_Target0~2`로 G-Buffer 디퓨즈·법선·PBR에 쓴다. 쓰기 마스크가 RGB라 각 타깃의 a는 바뀌지 않고, 출력 알파는 섞는 비율로만 쓰인다.
`decalVS`는 정점 버퍼 없이 `Draw(36)`로 단위 상자를 만들며 상자 삼각형 순서는 `DecalProjection.h`의 `DecalBoxIndices`와 같다.
G-Buffer 정점 셰이더(`gbufferVS`, `gbufferSkinningVS`, 셰이더 그래프 VS)는 `NoDecals : TEXCOORD6`(인스턴스·오브젝트 `PickingData.y`)를 낸다.
`gbufferPS`와 셰이더 그래프 G-Buffer PS는 이 값이 1이면 `FLAG_RECEIVE_DECALS`를 빼고 기록한다.

### 해안 절개면 POM 샘플

- `coastalDioramaPomPS`의 `t4, s4, space1`은 선형 Height 텍스처와 샘플러다. R=0은 가장 깊은 곳, R=1은 원래 표면이다. 슬롯 4의 텍스처가 바인딩 가능한 경우 `materialFlags` 비트 12가 켜진다.
- `CoastRelief` 재질의 `b0, space3`은 표준 64바이트 뒤 오프셋 64에 `ParallaxDepth(float)`를 둔다. `MaterialBufferLayout.TotalBufferSize`는 80이다(2026-12-07 48→64 이전). POM은 정적 메시의 색상·노멀·PBR 샘플에 같은 보정 UV를 전달한다. G-Buffer의 월드 위치와 그림자 깊이는 메시 표면을 유지한다.
- 엔진 변형 `gbufferParallaxPS`(`Resources/Shader/GBufferParallaxPS`)와 기본 재질 `Engine://Material/ParallaxMaterial.bammat.json`은 같은 `t4, s4, space1`·오프셋 64 `ParallaxDepth`(기본 0.02, 80바이트 버퍼) 규칙을 따른다. 분리 데이터 맵(`t7`~`t10`)도 같은 보정 UV로 읽는다.

### 해안 절개면 모래·암층 블렌딩 샘플

- `coastalDioramaBlendPS`는 `t4/s4`, `t5/s5`, `t6/s6`의 `space1`에서 각각 선형 암층 Height(R), 모래 Albedo(RGB), 접선 공간 모래 Normal을 읽는다. `materialFlags` 비트 12~14는 해당 슬롯의 텍스처 상태, 비트 15는 모래 노멀의 BC5 여부다.
- `CoastSandRock`의 `b0, space3`은 96바이트다. 표준 64바이트 뒤 오프셋 64·68·72·76·80에 `SandBlend`·`SandRoughness`·`RockHeightInfluence`·`MacroVariationStrength`·`DetailNormalStrength`를 float로 둔다. 정점 알파와 암층 Height로 모래 비율을 정한다. 암층의 색과 거칠기에는 월드 좌표 변주를 더하고, 미세 노멀에는 슬롯 6을 더 촘촘한 UV로 다시 샘플링한다. G-Buffer의 월드 위치와 그림자 깊이는 메시 표면을 따른다.
- 로컬 `EnvironmentCoastalBlend` 씬에서 `MacroVariationStrength`를 0과 0.75로 전환하고 `GBuffer_Diffuse` RGB와 `GBuffer_PBR` R로 각각 색과 거칠기를 비교한다. `DetailNormalStrength`는 0과 0.65로 전환해 `GBuffer_Normal`을 비교한다. 씬과 샘플 재질·텍스처는 Git에서 제외되는 프로젝트 `Assets/Samples/EnvironmentLab`에 있다.

### 식생 거리 페이드와 머티리얼 셰이딩 모델

- `MaterialConstants`는 64바이트이고 `b0, space3`에 바인딩한다(2026-12-07 48→64). 오프셋 48은 `shadingParams`(float3, G-Buffer `_ShadingData` rgb), 60은 `specularLevel`(기본 0.5, 비금속 F0 = 0.08 × 값)이다. 그래프·재질 매개변수는 64부터 붙는다. 이전에 저장된 레이아웃(오프셋 48~63의 매개변수)은 `ApplyCustomParametersToBlob`이 새 필드 위에 덮어써 이전 셰이더가 그대로 읽는다(`MATERIAL_CONSTANTS_LEGACY_SIZE`). 손으로 쓴 셰이더 변형에 48부터 매개변수를 둔 재질은 오프셋을 16 올려야 한다.
- G-Buffer는 RT0~5다. RT5 `_ShadingData`(RGBA16F, 2026-12-07 G12 이전 RGBA8_UNORM)의 a는 Specular Level, rgb는 셰이딩 모델별 매개변수다(`DEFAULT_SHADING_DATA` = (0, 0, 0, 0.5)). G-Buffer 패스에 그리는 모든 PS(`gbufferPS`·`gbufferSpritePS`·`gbufferSpriteLitPS`·`terrainPS`·셰이더 그래프 생성기)가 `SV_TARGET5`를 기록한다. 데칼은 RT5에 쓰지 않는다. `materialFlags`의 비트 16~19는 셰이딩 모델(0 DefaultLit, 1 Unlit, 2 Toon, 3 Subsurface, 4 ClearCoat, 5 Cloth, 6 Anisotropic(RT5 r 세기, g 법선 기준 접선 회전각, `anisotropy.hlsli`), 7 엔진 예약, 8~15 프로젝트 모델(G13, `lightingPS`의 `BAM_PROJECT_SHADING_MODELS` 훅, 없으면 DefaultLit))이다. 텍스처 유무는 비트 0~3, Masked 알파 기준값은 비트 24~31이다. 비트 8·9·10·11은 각각 슬롯 1·0·2·3의 실제 GPU 텍스처가 `BC5_RG_UNORM`인 경우를 나타낸다. 비트 20·21·22는 슬롯 4·5·7의 BC5 여부(셰이더 그래프 노멀 디코드용), 비트 15는 슬롯 6이다. 슬롯 → 존재 비트·BC5 비트 표는 C++ `MaterialTextureFlag`·`MaterialTextureBC5Flag`(`MaterialInterface.h`)와 HLSL `IsBC5MaterialTexture`가 같아야 하며 `MaterialFeatureFlagsCheck`가 검사한다. 셰이더 그래프 `TextureSample` 슬롯 0~7은 이 존재 비트로 텍스처 유무를 판정한다(슬롯 4~7은 비트 12·13·14·4). 노멀을 직접 읽는 셰이더는 `normalMapDecode.hlsli`로 XY에서 양의 Z를 복원한다.
- `InstanceData`는 96바이트이고 `t0, space2`에 바인딩한다. `PickingData.z`는 폐기할 픽셀의 비율(0은 전체 표시, 1은 전체 폐기)이다. 일반 정적 및 GPU Driven 제출이 같은 값을 전달한다. 기본 G-Buffer, Surface 그래프 및 기본 Masked 섀도맵 VS/PS는 `DistanceFade : TEXCOORD8`로 연결한다. 기본 스키닝 VS는 0을 전달한다.
- F2 카드의 `PickingData.w`는 선형 RGB8을 숫자형 float로 담은 값에 1을 더한 것이다. 0은 일반 메시다. 기본·그래프 VS의 `GrassRoot : TEXCOORD9`는 xyz에 월드 뿌리 법선, w에 이 값을 전달한다. 그래프 VS는 UV 재매핑 전의 높이를 `CardHeight : TEXCOORD10`에 별도로 전달한다. 스키닝 VS는 같은 시맨틱에 `SceneUBO.HeightfieldData`를 전달한다. 스킨드 젖음에서 x는 흡수 수분, y는 표면수, z는 정점 알파 마스크 활성화, w는 천(-1)·코팅 가죽(-2) 또는 미사용(0)이다. `SceneUBO`의 오프셋과 크기는 같다.
- 카드의 각도 디더링은 `CommonData`(`b0, space0`)에서 카메라를 읽고 G-Buffer 화면 미분으로 실제 삼각형 면을 계산한다. 기존 Masked 섀도맵 VS도 `PickingData.w`를 읽어 카드 정점 알파를 머티리얼 알파에서 분리한다. 인스턴스 스트라이드와 CBV/SRV 슬롯을 유지한다.
- 기본 G-Buffer PS와 Surface 그래프 PS는 `SV_IsFrontFace`로 뒷면 법선을 뒤집고, 그 법선으로 노멀맵용 TBN을 계산한다. 셰이딩 모델은 G-Buffer Normal.a에 기존 플래그와 함께 기록한다.


### 식생 바람과 그림자

- `b0, space0`의 `CommonData` / `CameraBuffer`는 1,776바이트다(기존 16,384바이트 `GroundWetnessWater[1024]` 배열을 `64×64 R32_FLOAT` Bindless 2D 텍스처 `GroundWetnessTextureIndex`로 분리). 처음 400바이트는 카메라 행렬·위치·시간이고, 오프셋 400부터 208바이트는 `FoliageWindData`(오프셋 160에 지속 자국 맵 범위 `TrailOriginAndInvSpan`, 오프셋 176에 인터랙터별 눌림 강도 `InteractorStrengths[2]` 추가)다. 오프셋 608은 전역 `SurfaceWetness`(`float`), 612는 `RainWetnessCount`(`uint`), 616은 8바이트 패딩이다. 오프셋 624부터 충돌 자국 24개가 있고 자국 하나는 위치·강도의 `float4`와 월드 법선·건조 대기 시간의 `float4`로 32바이트다. 오프셋 1392는 `GroundWetnessCenterAndWidth`, 1408은 `GroundWetnessTextureIndex`(`uint`), 1424 이후는 `WeatherParams`·`WeatherOcclusion`·`GlobalMaterialParams`·`WorldStamp` 순이다. 기본 메시·지형·생성된 G-Buffer 그래프에서 읽는다.
- 평면 바닥 수분 격자는 기존 충돌 자국 뒤 오프셋 1392부터 이어진다. 오프셋 1392의 `GroundWetnessCenterAndWidth`(`float4`)는 월드 중심 xyz와 폭(m, 폭 0은 비활성)이고, 오프셋 1408의 `GroundWetnessTextureIndex`(`uint`, 뒤 12바이트 패딩)는 X 우선 `64×64 R32_FLOAT` Bindless 2D 텍스처(`t0.., space4`, 미사용 `0xFFFFFFFF`) 인덱스다. 셰이더는 바닥 높이 ±4cm의 위쪽 표면에서 보간한다.
- **공간 날씨·눈/재 퇴적 및 탑다운 차폐 상수(Phase W1·W3)**: 오프셋 1,424에 `WeatherParams`(`x`: 누적 퇴적량 `0~1`, `y`: 종류 `0=None, 1=Snow, 2=Ash`, `z`: 강우 세기, `w`: 최소 고도 m), 오프셋 1,440에 `WeatherMapParams`(`xy`: 바람 드리프트 XZ, `z`: `1/Scale`, `w`: 대비 `0~1`), 오프셋 1,456에 `WeatherOcclusionBounds`(`xy`: centerXZ, `z`: topY, `w`: `1/64`, 0이면 비활성)와 오프셋 1,472에 `WeatherOcclusionTextureIndex`(바인드리스 `t0.., space4` SRV 인덱스, 뒤 12바이트 패딩)를 둔다. `DirectX12RHI`는 그래픽스 패스에서도 `BINDLESS_TEXTURE_ROOT_INDEX(12)`를 바인딩한다.
- **전역 머티리얼 파라미터 채널(Phase E3, MPC)**: 오프셋 1,488부터 256바이트(`GlobalMaterialParams[16]`, `float4[16]`)를 둔다. `Renderer::SetGlobalMaterialParam(slot, vec4)`로 런타임 갱신하며, 셰이더 그래프 `Shader.GlobalParam` 노드로 읽는다.
- **범용 월드 스탬프 맵(Phase E4, `WorldStampMap`)**: 오프셋 1,744에 `WorldStampBounds`(`xy`: originXZ, `z`: `1/64`, 0이면 비활성, `w`: `0.125`m 텍셀 크기), 오프셋 1,760에 `WorldStampTextureIndex`(바인드리스 `t0.., space4` SRV 인덱스, 뒤 12바이트 패딩)를 둔다. 512×512 `R16G16_FLOAT` 핑퐁 Compute(`worldStampCS`, `b0/t0/u2, space3`)로 기록하며, `Shader.WorldStamp` 노드(`worldStamp.hlsli`)로 읽는다.
- **식생 지속 자국 맵(Phase 3-B)**: `foliageTrailCS`는 `b0, space3`(192바이트 `FoliageTrailParams`), `t0, space3`(이전 핑퐁 `R16G16B16A16_FLOAT` 256×256: RG 방향, B 강도, A 인터랙터 월드 Y), `u2, space3`(출력 핑퐁, 64m×64m, 0.25m/texel)을 사용한다. `Renderer::RenderFoliageBatches`는 `Geometry` 패스에서 최신 자국 텍스처를 `t23, space3`(`MAX_MATERIAL_TEXTURE_SLOTS + 23`)에 바인딩하고, `foliageWind.hlsli`가 `g_FoliageTrailMap.Load` 2×2 바이리니어 보간과 수직 거리 감쇠(`0.4~1.6m`)로 샘플링한다(샘플러 불필요).
- `InstanceData` 96바이트 계약에서 `PickingData.w`가 0이면 일반 메시, 양수면 F2 카드 색, 음수면 나무 모드다. 나무 모드의 `CustomData` 해석은 아래 모드별 계약을 따른다. Surface 그래프의 `Shader.InstanceCustomData`는 이 내부 값을 0으로 가린다. 일반 메시의 사용자 데이터 및 CPU/GPU Driven 복사는 그대로다.
- 정적 메시의 `b0, space2`는 176바이트다. 앞 32바이트는 기존 메시 로컬 경계이고, 뒤 144바이트는 파트→모델 행렬, 정규화된 역전치 법선 행렬, 모델 전체 경계의 최저 Y·역높이·중심 XZ다. 식생 모드 비트 8은 이 공유 모델 좌표와 `CustomData.xyz`의 배치 월드 원점을 사용한다. CPU 배치는 서로 다른 파트 상수를 합치지 않으며 일반 GPU Driven 경로는 해당 명령을 CPU로 넘긴다. 식생 전용 GPU 경로는 파트별 상수를 바인딩한다.


### 식생 전용 GPU 컬링과 LOD

- `foliageCullCS`의 `b0, space3`는 240바이트 `FoliageCullConstants`다. 프러스텀 평면 6개, 카메라 위치 xyz·빌보드 페이드인 종료 거리 w, 전환 거리 4개, 거리 한도·페이드 시작·타일 피킹 번호·최소 거리, LOD별 모양 float4[3], 모드 float4, 인덱스 수 3개와 LOD 수, 원본 수·초기화 플래그·개별 피킹 시작 번호·개수 순서다. 개별 피킹이 활성화되면 후보의 인스턴스 인덱스를 시작 번호에 더하고 범위 밖이면 타일 번호를 쓴다. CPU 경로도 같은 규칙이다. 최소 거리는 포함 경계이며 0은 제한 없음이다. 페이드인 종료 거리 0은 비활성이며, 활성 설정은 단독 빌보드에만 적용하고 원거리 페이드와 겹치지 않아야 한다. CPU 그림자 선택에도 최소 거리 규칙이 적용되며 별도 그림자 거리 범위를 지정할 수 있다. 일반 Geometry는 이후 같은 슬롯에 MaterialConstants를 바인딩한다.
- `t6, space3`는 레이어·타일 원본 Raw SRV다. 원소는 112바이트로 `InstanceData` 96바이트와 원점 xyz·경계 반경 w의 float4다. `u0/u1, space3`는 기존 96바이트 인스턴스 출력과 20바이트 간접 인자다. 버킷 k의 출력 시작은 `k * 원본 수`이며 카운터 초기화와 컬링 사이에 인자 UAV 장벽을 둔다.
- `PickingData.z`가 양수면 그 값 미만의 노이즈를 버린다. 음수인 다음 LOD는 `1 + fade` 이상의 노이즈를 버린다. `PickingData.w`의 음수 모드는 절댓값 비트 1 = 나무 바람, 2 = 수관 법선, 4 = 빌보드, 8 = 모델 공통 나무 좌표다. 비트 8이 없는 모드 1·2의 `CustomData`는 최저 Y, 역높이, 중심 XZ다. 비트 8이 있으면 `CustomData.xyz`는 파트별로 같은 배치 원점이며 `foliageCullCS`는 후보의 `centerRadius.xyz`에서 복사한다. 모드 4는 최저 Y, 높이, 반폭, 0이다.

`temporalAAPS`는 `SV_Target0`에 HDR 장면 색, `SV_Target1`에 다음 프레임의 이력을 쓴다. G-Buffer의 발광 타깃은 1보다 밝은 값을 담도록 `R11G11B10_UFLOAT`이다(알파 없음).

### GPU 파티클 바인딩 (D3D12 전용, 2026-12-03)

이미터 옵션 `gpuSimulation`을 켠 파티클 이미터는 `Renderer::DispatchGpuParticleUpdates`(레이트레이싱 빌드 뒤, 패스 전)가 `gpuParticleSpawnCS`로 칸을 생성·적분하고, 패스마다 `gbufferGpuParticleVS`로 이미터당 인스턴스 그리기 한 번을 낸다. 칸은 80바이트 `GpuParticleState`(`gpuParticle.hlsli`, `RenderCommands.h`)다.

| Register | 셰이더 | 내용 |
| --- | --- | --- |
| `b0, space3` | `gpuParticleSpawnCS` | 480바이트 `GpuParticleSpawnConstants`(충돌 응답·반발/마찰/최소 튕김/반경, 화면 깊이 카메라 `CollisionViewProj`·`CollisionInvViewProj`·위치·두께 포함) + 뼈 행렬(뼈마다 3×4 행 `float4` 3개, 최대 256개, `float4 Bones[768]`). RHI CBV slot `2` |
| `t6, space3` | `gpuParticleSpawnCS` | 표면 표 `ByteAddressBuffer`: 헤더 16바이트(삼각형 수, 정점 간격 바이트 32/64, 전체 면적, 0) → 정규화 누적 면적 `float` × 삼각형 수 → 삼각형마다 정점 3개(위치·법선·UV, 스킨드면 본 번호 `uint4`·가중치 `float4`). 표가 없는 이미터는 16바이트 빈 버퍼 (`BindStorageBuffer` slot `0`) |
| `t0`, `t1, space1` | `gpuParticleSpawnCS` | 노이즈(R)·알베도 텍스처. Compute에는 샘플러가 없어 `Load`로 최근접 표본(Wrap)을 읽는다. 쓰지 않으면 비운다 (`BindTexture` slot `0`·`1`) |
| `t0`·`t1`·`t4, space3` | `gpuParticleSpawnCS` | 화면 깊이 충돌(`EParticleCollisionMode::SceneDepth`): 같은 장면을 그린 지난 프레임 G-Buffer 디퓨즈(알파로 하늘 판정)·법선·깊이(`D32_FLOAT`). `Renderer::SetParticleCollisionView`로 장면마다 처음 등록한 뷰포트를 쓰고, 없으면 플래그를 꺼 비운다 (`BindTexture` slot `MAX_MATERIAL_TEXTURE_SLOTS + 0·1·4`) |
| `u0, space3` | `gpuParticleSpawnCS` | 칸 버퍼 `RWStructuredBuffer<GpuParticleState>` (`BindComputeStorageBuffer` slot `0`, `ERHIBufferType::Storage`) |
| `t0, space2` | `gbufferGpuParticleVS` | 같은 칸 버퍼를 `BindInstanceBuffer(buffer, 0)`로 읽는다 |
| `b0, space2` | `gbufferGpuParticleVS` | 672바이트 `GpuParticleConstants`: 월드 행렬(월드 시뮬레이션이면 단위), 시계, 크기 배율·색 전환 초·플래그, 시작·끝 크기, 시작·끝 색, 하위 UV·피킹 번호, 수명 곡선 32칸 (RHI CBV slot `1`) |
| `t0, space2` | `gbufferSpriteVS` | 112바이트 `SpriteInstanceData` 배열 (`WorldMatrix`, `Color`, `UVTransform`, `PickingData`: `x` 피킹 번호, `y` 비-sRGB 텍스처 선형 디코딩 플래그, `zw` `flipX`/`flipY` UV 부호) |
| `t0`, `s0, space1` | `gbufferSpritePS`, `gbufferSpriteLitPS`, `forwardSpritePS` | 스프라이트·입자 알베도 텍스처(`gbufferSpriteLitPS`는 `t1, space1`에 탄젠트 노멀맵 선택 바인딩). `gbufferGpuParticleVS`와 `gbufferSpriteVS`는 동일한 정점 출력(`TEXCOORD1 ParticleData`, `TEXCOORD6 SpriteMeta`)을 공유한다 |

- 같은 버퍼를 한 프레임에 여러 단계 적분하면(미리보기 스크럽) 제출 순서대로 실행하고 Dispatch 사이에 `ResourceBarrierUAV`를 둔다. `TransitionStorageBufferToShaderRead`는 버퍼마다 마지막 단계 뒤 한 번만 한다.
- `t6`과 `t0`·`t1, space1`은 다른 패스의 슬롯을 Compute 안에서만 빌려 쓰고 끝나면 비운다. 끝나면 `InvalidatePipelineBinding`으로 다음 그래픽스 드로우가 파이프라인을 다시 묶게 한다.
- 그림자 패스에는 그리지 않는다.

### P5-4 G-Buffer RT4 피킹 분리 및 깊이 기반 월드 위치 복원 (2026-12-18)

- **G-Buffer RT4 (`SV_TARGET4`)**: 기존 `GBuffer_Position`(`R32G32B32A32_FLOAT`, 16 B/px)을 제거하고 에디터 GPU 피킹 ID 전용 `GBuffer_Picking`(`R32_FLOAT`, 4 B/px)으로 교체했다.
- **Pass SRV 슬롯 (`t4, space3` 및 포스트프로세스 `t1, space3`)**: 기존 월드 위치 텍스처 자리에 `GBuffer_Depth`(`D32_FLOAT`, 4 B/px, Standard-Z 0=Near..1=Far)를 바인딩한다. 모든 소비자 셰이더는 `worldPosition.hlsli`(`ReconstructWorldPosition` / `ReconstructViewPosition`) 또는 패스 상수의 `InvProjection` / `InvViewProjection`으로 월드·뷰 좌표를 복원하며, `ndcDepth >= 0.99999f`를 하늘/빈 픽셀로 판정한다.
- **DSV/SRV 동시 바인딩 회피**: `ForwardTransparent`와 `OITAccum`처럼 `GBuffer_Depth`를 DSV로 바인딩하면서 `t4, space3`에서 깊이를 읽는 패스는 `prePassDepthCopySrcRT`/`prePassDepthCopyDstRT`(`SceneDepthCopy`, `D32_FLOAT`)로 패스 시작 전 `CopyResource` 복사본을 생성해 `t4, space3`에 바인딩한다.
- **갱신된 상수 버퍼 크기**: `SssBlurParams` 272B(`InvProjection` 추가), `DepthOfFieldShaderParams` 160B(`InvProjection` 추가), `OutlineShaderParams` 144B(`InvViewProjection` 추가), `GpuParticleSpawnConstants` 480B(`CollisionInvViewProj` 추가).

### 디스토션 V2 바인딩

| 바인딩 | 셰이더 | 내용 |
| --- | --- | --- |
| `t0`, `s0, space1` | `distortionWritePS` | 노멀맵 또는 마스크 텍스처. `R16G16_FLOAT` 오프셋 버퍼에 Additive(`One/One`), 깊이 테스트 `LessOrEqual`, 깊이 쓰기 `Off`로 누적 |
| `b0, space3` | `distortionWritePS` | `MaterialConstants` 첫 필드의 비트 9로 슬롯 0의 BC5 여부를 확인한다. BC5는 RG를 왜곡 방향으로 사용한다 |
| `t0`, `t1`, `s0, space3` | `distortionCompositePS` | `SceneColorCopy`(HDR), `DistortionOffset`(`R16G16_FLOAT`), Clamp 선형 샘플러. `DistortionWritePass` 제출이 1건 이상일 때만 실행 |
