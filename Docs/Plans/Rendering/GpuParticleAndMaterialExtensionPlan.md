# 범용 GPU 파티클 및 머티리얼 확장 계층 개발 계획 (Phase E1 ~ E4)

- 작성일: 2026-12-16
- 상위·연계 문서:
  - [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)
  - [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md)
  - [MaterialShaderGraphIntegrationPlan.md](MaterialShaderGraphIntegrationPlan.md)
  - [MaterialParameterSchemaDesign.md](../../Technical/Render/MaterialParameterSchemaDesign.md)
  - [ParticleAndEffectSystemPlan.md](../VFX/ParticleAndEffectSystemPlan.md)
  - [WeatherAndSurfaceAccumulationPlan.md](../World/WeatherAndSurfaceAccumulationPlan.md)

---

## 1. 목적 및 엔진·클라이언트 경계 원칙

[EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md)의 원칙(*"특정 프로젝트의 모든 기능을 엔진 핵심에 포함하지 않는다"*)에 따라, 눈·화산재·불씨·발자국·특수 표면 퇴적 같은 장르/아트 특화 연출을 엔진 코어(`DeferredSceneRenderer`, 기본 셰이더)에 하드코딩하지 않는다.

대신 **클라이언트(프로젝트/에셋)가 엔진 C++ 수정 없이 `.bameffect`, `.bammat`, `.bamgraph` 조합만으로 다양한 VFX와 표면 효과를 직접 제작할 수 있도록**, 막혀 있는 범용 확장 지점 4곳을 단계적으로 연결한다.

---

## 2. 현재 코드베이스 자산 및 갭(Gap) 분석

| 영역 | 이미 구축된 기반 자산 | 현재 갭(Gap) |
| --- | --- | --- |
| **GPU 파티클** | `ParticleSystem.cpp` + `gpuParticleSpawnCS.hlsl` + `gbufferGpuParticleVS.hlsl` (`CurlNoise`, `Wind`, `FloorPlane`, `SceneDepth` G-Buffer 충돌, `MeshSurface` + 스키닝 샘플링), `.bameffect` 에셋, `ParticleEditorPanel` | 1. `Renderer::RenderGpuParticles`가 `command.material->Bind(0)`을 호출하지 않고 단일 `texture`만 바인딩.<br>2. `ShaderGraphCompiler`에 `Particle` 도메인과 파티클 입력 노드(`ParticleColor`/`Age`/`Random`)가 없음.<br>3. 카메라 주변 Wrap-Around 스폰 및 Top-Down `WeatherOcclusion` 차폐가 없음. |
| **머티리얼 & 셰이더 그래프** | `ShaderGraphCompiler` 5개 도메인(`Surface`/`Terrain`/`Decal`/`PostProcess` + `ForwardTransparent`), `MaterialParameterSchemaDesign` 1·2단계(내장 스키마 + Copy-on-Write) | 4. 런타임/클라이언트가 밀어 넣는 전역 머티리얼 파라미터(MPC) 및 환경 노드(`Weather`, `WeatherOcclusion`, `GlobalParam`)가 없음.<br>5. 수동 작성 HLSL 커스텀 패스 셰이더용 DXC 리플렉션(스키마 3단계)과 범용 월드 스탬프 버퍼(`WorldStampMap`)가 없음. |
| **월드 환경 인프라** | Bindless Graphics SRV(`t0.., space4`), Top-Down `WeatherOcclusion` 512×512 `D32_FLOAT` 패스, `FoliageTrail` 핑퐁 Compute 패턴 | GPU 파티클과 셰이더 그래프에서 직접 샘플링할 수 있는 범용 노드/바인딩 연결 필요. |

---

## 3. 단계별 개발 로드맵 (Phase E1 ~ E4)

| 단계 | 목표 | 핵심 변경 범위 | 완료 기준 |
| --- | --- | --- | --- |
| **Phase E1** *(2026-12-17 구현 및 검증 완료)* | **GPU 파티클 머티리얼 연동 & `Particle` 그래프 도메인** | `RendererDraws.cpp` (`RenderGpuParticles` `material->Bind(2)` + `t0` 폴백), `gbufferGpuParticleVS.hlsl` (`TEXCOORD1` `ParticleData`), `MaterialInterface.h` (`EMaterialDomain::Particle`), `ShaderGraphCompiler` (`GenerateParticleMaterialHlsl`, `GenerateParticleMaterialVS`, `Shader.ParticleColor`/`ParticleAge`/`ParticleRandom`), `MaterialEditorShader.cpp`, `ParticleSystem.cpp` (`QuadMesh` 판정 수정) | `E1_ParticleEmber.bammat.json` / `.bamgraph.json` 빌드·컴파일 통과, 기존 `Explosion_Fireball` 등 `.bameffect` 하위 호환 확인 |
| **Phase E2** *(2026-12-17 구현 및 실환경 검증 완료)* | **GPU 파티클 환경 볼륨(Camera-Wrap) & Top-Down Occlusion** *(기존 Weather W4 대체)* | `ParticleEffect.h` (`cameraWrapBox`, `weatherOcclusion`), `Engine.csv`, `RenderCommands.h`, `RendererQueues.cpp`, `ParticleSystem.cpp` (`cameraWrapBox` 거리 컬링 예외), `gpuParticleSpawnCS.hlsl` (`FlagCameraWrap`), `gbufferGpuParticleVS.hlsl` (`FlagWeatherOcclusion`) | `SnowAmbient_GpuTest.bameffect.json`으로 `NatureValley` 실환경에서 카메라 순환 및 지붕 아래 차폐 확인 |
| **Phase E3** *(2026-12-17 구현 및 실환경 검증 완료)* | **머티리얼 전역 파라미터 채널(MPC) & 환경 그래프 노드** | `CameraBuffer.h` (`18,112B`), `common.hlsli`, `Renderer.h/.cpp` (`GlobalMaterialParams[16]`), `DeferredSceneRenderer.cpp`, `GraphRegistry.cpp` (`Shader.Weather`/`WeatherOcclusion`/`GlobalWind`/`GlobalParam`), `ShaderGraphCompiler.cpp`, `BINDING_LAYOUT.md` | `E3_WeatherAndGlobalParam.bammat.json` / `.bamgraph.json` 컴파일 및 `NatureValley` 지붕 경계 실시간 눈/차폐 블렌딩 확인 |
| **Phase E4** *(2026-12-17 구현 및 실환경 검증 완료)* | **범용 월드 스탬프(`WorldStampMap`) 그래프 노드** *(기존 Weather W5 대체, DXC/SPIR-V 리플렉션 3단계는 `8126f67a`에서 선행 완료)* | `bindlessSpace4.hlsli`, `CameraBuffer` (`18,144B`), `Renderer::AddWorldStamp`/`SetWorldStampRefillRate`, `worldStampCS.hlsl` (`512×512 R16G16_FLOAT`), `DeferredSceneRenderer::UpdateWorldStampMap`, `worldStamp.hlsli`, `GraphRegistry.cpp`/`ShaderGraphCompiler.cpp` (`Shader.WorldStamp`), `Engine.csv` | `E4_WorldStampSnow.bammat.json` / `.bamgraph.json` 컴파일(`Shader.WeatherOcclusion` 동시 사용 포함) 및 `NatureValley` MCP 캡처에서 `depth`·`rim`·`normal` 누적 확인 |

---

## 4. 성능 예산 및 하위 호환 계약

- **하위 호환**: 기존 `.bameffect` 및 `forwardParticlePS.hlsl` 경로는 `command.material`에 기본 텍스처 바인딩이 없을 때 `command.texture` 폴백을 유지하여 100% 동일하게 동작한다.
- **오버헤드 0 원칙**: Particle 도메인 `VS_OUTPUT` 확장(`TEXCOORD1`)은 기존 `forwardParticlePS`/`gbufferSpritePS`가 읽지 않으므로 추가 비용이 없고, 환경 스폰/오클루전(E2)과 전역 스탬프(E4)는 활성화된 이미터/패스에서만 실행된다.
- **직렬화**: 모든 신규 컴포넌트/에셋 필드는 `ALLOW_MISSING`을 준수하여 기존 씬(`.bamscene.json`)과 에셋(`.bameffect.json`, `.bammat.json`) 호환성을 유지한다.
