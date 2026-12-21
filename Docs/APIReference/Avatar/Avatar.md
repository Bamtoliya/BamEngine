# Avatar / Morph Target / Tracking / 2D Deformer

[API 목차](../README.md) · [API 감사](../APIAudit.md)

- 기준일: 2026-12-21 (Track B: B1~B4 반영)
- API 안정성: **Experimental**
- 검증: Release 빌드(`GenerateLocalization`, `Engine`, `Editor`, `ModelConverter`) 및 `AvatarRuntime2DCheck`, `AvatarSystemsCheck`, `AvatarTrackingCheck`, `MorphTargetCheck`, `AnimationRetargetCheck`, `NetworkRpcCheck` 전체 통과. *(실제 웹캠 MediaPipe 촬영, VRM 1.0 실모델 뷰포트 렌더링, 에디터 전용 제작 GUI 패널, Spout2 출력은 후속 실환경 검증 대상)*

## 1. `AF-23` Morph Target / Blendshape (Pre-Skinning)
- `Engine/Source/Render/Mesh/Public/MorphTarget.h`:
  - `MorphVertexDelta` (`vertexIndex`, `positionDelta`, `normalDelta`, `tangentDelta`, 영변위 제외 희소 저장)
  - `MorphTargetData` (`name`, `deltas`)
  - `EvaluateMorphTargets(...)`: 스키닝 이전 단계에서 가산 블렌드·법선/탄젠트 재정규화·바운드 계산 수행(셰이더 ABI·Root Signature 무변경, DX12/Vulkan/WebGPU/Shadow/Motion/RT BLAS/피킹 자동 호환).
  - `MorphMeshRuntimeState::Resolve`: 공유 원본 `Mesh`를 변조하지 않고 엔티티별 동적 메시를 `UpdateStreamBufferInPlace`로 갱신하며, 모든 가중치가 0이면 원본 공유 메시로 복귀.
- `Mesh`: `m_MorphTargets`(`ALLOW_MISSING`, 구버전 `.bammesh` 하위 호환), `HasMorphTargets()`, `GetMorphTargetCount()`, `FindMorphTargetIndex()`.
- `SkinnedMeshRendererComponent`: `morphWeights` + `SetMorphWeight`/`GetMorphWeight`/`ClearMorphWeights` + `morphRuntime`(`MeshRenderSystem`에서 `AnimatorComponent::evaluatedMorphWeights`와 자동 합성).
- `Animation`: `ScalarKeyframe`, `MorphAnimationTrack`(`ALLOW_MISSING`), `AnimationEvaluator::EvaluateMorphWeights`.
- `Tools/Converters/ModelConverter`: Assimp `mAnimMeshes` 희소 델타 및 `mMorphMeshChannels` 추출, Model DDC v7(v3/v5/v6 하위 호환).

## 2. 공통 추적 데이터 & OSC 1.0 / VMC Protocol (UDP)
- `Engine/Source/Avatar/Public/AvatarTrackingTypes.h`:
  - `AvatarTrackingFrame` (`sourceId`, `timestampMicros`, `confidence`, `coordSystem`, `rootPose`, `bonePoses`, `blendshapes`)
  - `AvatarTrackingApplier`: 별칭 매핑(`blendshapeAliases`, `boneAliases`), 역순 timestamp 폐기, 지수 스무딩, 타임아웃 끊김 시 중립(0/Identity) 복귀, `ApplyToSkinnedMesh`, `ApplyToLocalPose`.
- `Engine/Source/Avatar/Public/OscPacket.h`: 무의존성 OSC 1.0 단일 메시지 및 재귀 `#bundle` 디코더/인코더.
- `Engine/Source/Avatar/Public/VmcTrackingReceiver.h`: 기존 UDP `SocketTransport`를 공유(멀티플레이 세션과 완전 분리)해 `/VMC/Ext/Root/Pos`, `/VMC/Ext/Bone/Pos`, `/VMC/Ext/Blend/Val`, `/VMC/Ext/Blend/Apply`, `/VMC/Ext/OK`를 수신.

## 3. 휴머노이드 매핑 · `AF-20` Spring Bone · `AF-59` Lip Sync · MediaPipe 브리지
- `Engine/Source/Avatar/Public/HumanoidBoneMap.h`: VRM 1.0 / Unity Humanoid 표준 23종 역할(`EHumanoidBone`), `AutoMapFromSkeleton`(Mixamo/VRM/UE 명명 정규화), `BuildTrackingBoneAliases`.
- `Engine/Source/Avatar/Public/SpringBone.h`: 고정 서브스텝(`1/120s`) Verlet 보조 물리 + 구/캡슐 충돌체(3회 교대 투영으로 비관통·본 길이 동시 만족) + `Reset()` 순간이동 폭주 방지.
- `Engine/Source/Avatar/Public/LipSyncAnalyzer.h`: float32 PCM에서 노이즈 게이트·Attack/Release 스무딩 기반 `jawOpen` 및 VRM 5모음(`aa`/`ih`/`ou`/`ee`/`oh`) 추출, `Max`/`Override`/`Additive` 표정 합성 규칙.
- `Tools/Avatar/mediapipe_vmc_bridge.py`: 엔진 코어 의존성 0 유지를 위한 외부 Python 워커(MediaPipe Face Landmarker 웹캠 또는 `--synthetic` → VMC UDP 송신).

## 4. 3D 통합 런타임 & 독자 2D 아바타 디포머
- `Engine/Source/Avatar/Public/AvatarRuntime.h`: VMC 수신 + 휴머노이드 매핑 + 추적 스무딩 + 본 포즈 + `SpringBoneSolver` + 립싱크 + `SkinnedMeshRendererComponent` 표정을 표준 평가 순서로 통합(다중 아바타 독립 상태).
- `Engine/Source/Avatar/Public/Avatar2DDeformer.h`: `.bamavatar2d.json`(`bam_avatar2d_v1`) 독자 2D 에셋 + `Avatar2DRuntime`(파라미터 키 형태 보간, 계층형 회전/2×2 워프 디포머, `drawOrder` 정렬, 숨김 파츠 생략, 클리핑 마스크 ID 유지, 순환 계층 검증, 3D와 동일한 공통 `AvatarTrackingFrame` 바인딩).

## 회귀 테스트
- `Engine/examples/MorphTargetCheck.cpp`
- `Engine/examples/AvatarTrackingCheck.cpp`
- `Engine/examples/AvatarSystemsCheck.cpp`
- `Engine/examples/AvatarRuntime2DCheck.cpp`
