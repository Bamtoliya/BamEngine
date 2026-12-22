# 화면 공간 서브서피스 산란(SSSS) 계획

## 1. 목적과 범위

`Subsurface` 셰이딩 모델(`SHADING_MODEL_SUBSURFACE`)에 표준 SSSS(Jimenez 외, Separable Subsurface Scattering)를 넣는다.
지금의 모델은 Wrap 확산, 명암 경계 색 보정, 뷰 의존 역광 투과의 근사이며(`lightingPS.hlsl`의 `CalcSubsurfaceLight`)
확산광이 이웃 픽셀로 번지지 않는다. 피부·눈(snow)·왁스 같은 재질의 부드러운 번짐은 확산광만 화면 공간에서 블러해야 나온다.

- 대상: 디퍼드 `DeferredLighting` 결과 중 Subsurface 픽셀의 확산광.
- 범위 밖: 두께 텍스처 기반 투과(그래프 재질의 `subsurfaceColor` 핀으로 우회 가능), 반투명·포워드 재질의 SSS, 레이트레이싱 SSS.
- 평가 씬: [RenderingBaselineScenes.md](../../Testing/RenderingBaselineScenes.md)의 `MA-S1`(Subsurface 구)과 이후 추가할 눈·피부 섹션.

## 2. 방식(표준 SSSS)

1. 조명 패스가 Subsurface 픽셀의 **확산 몫**(직접광 확산·투과 + 환경 확산광)을 `HdrColor`에서 빼고 두 번째 대상 `_SssDiffuse`에 쓴다.
   `HdrColor`에는 정반사·발광만 남는다. 대기 원근과 안개는 아핀 변환이라 확산 몫에도 같은 변환을 적용해 따로 둔다.
2. 가로·세로 두 번의 분리형 블러. 가중치는 깊이 차이로 줄이고 폭은 거리·FOV·`SubsurfaceColor × SubsurfaceStrength`로 정한다.
   RT5 rgb(`SubsurfaceStrength` 반영)가 채널별 번짐 정도를 정한다: 붉은 빛이 더 멀리 번진다.
3. 블러 결과를 `HdrColor`에 더한다. 번짐이 0이면 이전 결과와 같아야 한다.

## 3. 현재 구조에서 확인한 것(2026-12-08, 코드 읽기)

- 조명 결과는 한 장의 `HdrColor`에 직접광·환경광·정반사가 합쳐진다. 확산 분리가 없으면 정반사까지 번진다.
- 조명 파이프라인은 `DeferredSceneRenderer::CreateLightingPipeline`의 하나이며, 두 렌더러 경로가 같은 파이프라인을 쓴다:
  프로필 경로(`DeferredProfilePasses`, 클라이언트와 에디터 프로필)와 예전 경로(`ViewportDeferredPipeline::CreateRenderTargets`).
- 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다(`EnsureTemporalAAPasses` 주석). 조명 패스의 우선순위로 나중에 등록하면
  조명 뒤, 포워드 앞에 들어간다. 디스토션(`EnsureDistortionPasses`)이 이 소유 패스 패턴의 선례다.
- 조명 상수 구조체 `DeferredLightingPassData`에는 여유 바이트가 없어 `CloudShadowPad`(8바이트)를 `UseSubsurfaceScattering` + 패드로 나눠 쓴다(크기 656 유지).

## 4. 단계

| 단계 | 내용 | 상태 |
| --- | --- | --- |
| S1 | 조명 패스 이중 출력: `lightingPS` SV_TARGET1, `_SssDiffuse` 대상, 두 경로의 대상·파이프라인 변경, 확산 분리 상수(기본 꺼짐) | 코드 작성(빌드·실행 미검증) |
| S2 | 블러 패스 두 번(`sssBlurPS.hlsl`)과 합성, 소유 패스 등록·제출, 분리 상수 켜기 | 코드 작성(빌드·실행 미검증) |
| S3 | 매개변수(번짐 폭, 끄기)와 에디터 노출, 기준선 씬 비교 | 코드 작성(빌드·실행 미검증) |
| S4 | 문서·`ImplementationLog.md`·커밋 | 완료(2026-12-08). S1~S3의 빌드·실행 검증은 미실행 |

### S1 검증 기준
- 분리 상수가 0이라 화면은 이전과 같아야 한다(에디터 Scene·Game 뷰, 재질 미리보기, 클라이언트).
- 조명 패스가 두 대상을 써도 D3D12 디버그 레이어 오류가 없어야 한다. 렌더 타깃 목록에 `_SssDiffuse`가 보여야 한다.
- 셰이더 재컴파일 필요: `lightingPS`와 이를 include하는 프로젝트 조명 셰이더.

## 5. 위험과 미확인

- **레이트레이싱 반사·프로브 GI·AO 합성**은 확산 환경광 쪽에서 `diffuseIBL`을 바꾼다. 분리한 확산 몫은 이 값이 반영된 뒤의 `ambientDiffuse`를 쓰므로 일치해야 하지만 실행으로 확인하지 못했다.
- 모든 픽셀이 `_SssDiffuse`에 0을 쓰는 비용(RGBA16F 한 장). 측정 전이며, 필요하면 Subsurface 재질이 있을 때만 켜는 방식을 검토한다.
- 알베도를 곱한 뒤 번지는 방식(포스트 스캐터 텍스처링)이라 알베도 텍스처의 고주파 디테일도 번진다. 표준은 곱하기 전 조도를 번지게 하는 것이다. 필요하면 후속 개선.
- SDL GPU 경로(SPIR-V)에서 두 번째 출력의 동작은 확인하지 못했다.

## 6. S2 구현 메모

- `sssBlurPS.hlsl`: 11탭 분리형 블러. 가중치는 Jimenez 외의 피부 프로파일(가우시안 5개 합, falloff (1, 0.37, 0.3))을 C++(`BuildSssKernel`)에서 만들어 상수로 넘긴다.
  중심 가중치는 `lerp(1, k0, strength)`, 나머지는 `k_i × strength`이며 `strength`는 G-Buffer RT5 rgb(채널별)다. 합이 1이라 번짐이 0이어도 에너지가 유지된다.
- 폭은 월드 길이(`SssDefaultWidth` = 0.02m)를 거리와 투영 행렬로 UV 길이로 바꾼다. 이웃이 산란 대상이 아니거나 깊이 차가 `2 × 폭`을 넘으면 중심 값으로 대체해 번짐이 면을 넘지 않게 한다.
- 패스: 조명 패스 우선순위에 나중에 등록한 `…_SssBlurPass`(가로, 임시 대상에 쓰기)와 `…_SssCompositePass`(세로, `HdrColor`에 가산).
  조명 패스가 둘째 대상을 가지고 직교 카메라가 아니며 셰이더·대상을 만들 수 있을 때만 켜지고, 켜질 때만 조명 셰이더의 `UseSubsurfaceScattering`이 1이 된다(꺼지면 확산광이 그대로 `HdrColor`에 남는다).
- 알려진 한계: 폭은 전역 상수이고 재질별 조절은 S3. 알베도를 곱한 뒤 번진다(5절).

## 7. S3 구현 메모

- `DeferredSceneRenderer::SetSubsurfaceScattering(enabled, width)`: 기본 켬, 폭 0.02m, 0~0.1m로 제한. 끄거나 폭이 0이면 조명 셰이더가 확산광을 분리하지 않아 이전 결과와 같다. `IsSubsurfaceScatteringActive()`로 실제 사용 여부를 본다.
- 에디터: Scene 뷰의 그래픽스 메뉴 > 서브서피스 산란(켬/끔, 폭 슬라이더, 현재 상태). 확인용이라 저장하지 않는다(`ViewportDeferredPipeline`, OIT와 같은 방식). 로캘 키는 `Editor.GraphicsSettings.csv`.
- Client: `ClientRenderPipeline::SetSubsurfaceScattering(enabled, width)`. 프로젝트 설정 항목은 아직 없다(OIT와 같다).
- 재질별 번짐 폭은 만들지 않았다. RT5에 남는 채널이 없고, 재질별 차이는 `SubsurfaceColor`(채널별 번짐 정도)로 낸다.
- 기준선 씬: `MA-S9`(눈, 생성기 반영, 에디터 씬에는 미반영), 평가 항목 `MA-09`.

## 8. 첫 실행 확인에서 나온 문제와 수정(2026-12-08)

상세 기록은 [ImplementationLog.md](../../History/ImplementationLog.md)의 "SSSS 첫 확인에서 나온 문제의 진단과 수정" 항목에 있다.

- 프로젝트 조명 셰이더가 옛 컴파일 결과를 써서 `_SssDiffuse`가 비어 있었다 → `ShaderCompiler::IsUpToDate`가 `#include`한 `.hlsl`까지 비교하도록 수정.
- Scene 뷰의 설정은 Game 뷰에 전달되지 않는다(뷰마다 별도 파이프라인). 미해결.
- Subsurface의 Wrap·투과에 섀도맵과 접촉 그림자가 그대로 곱해져 명암 경계에 계단 얼룩이 생겼다 → `wrapShadow`로 그림자를 `N·L`에 따라 약화하고 Subsurface에서는 접촉 그림자를 생략.
- 피부가 하얗게 보인 것은 환경광(`IBLIntensity`)이 태양보다 훨씬 강했기 때문이다. 톤매핑·감마·알베도는 정상이었다.
- 다음 작업: 재질별 번짐 폭, Scene/Game 뷰 설정 공유, D1 프리셋 값(태양·`IBLIntensity`) 확정.
