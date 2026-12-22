# Avatar / Morph Target / Tracking / 2D Deformer

[API 목차](../README.md) · [API 감사](../APIAudit.md)

- 기준일: 2026-12-22 (아바타 심화 1~4단계: VRM SpringBone 자동 연동 · FMOD 실시간 마이크 립싱크 3D+2D 동시 구동 · 아바타/RL `AssetPicker` · 웹캠 MediaPipe 60FPS 병렬 추론 & 1-Euro 필터 & 120Hz 보간 송신 · 2D 클리핑 마스크 & Spout2 DX12 실링크)
- API 안정성: **Experimental**
- 검증:
  - **빌드·실환경 확인 완료**: 1·2단계 Release 빌드/CTest 통과 및 에디터 실 웹캠 MediaPipe VRoid 실시간 구동 확인 완료.
  - **정적 반영 완료 · 실행 확인 대상**: 웹캠 고주사율(60FPS 비동기 캡처·3모델 병렬 추론·1-Euro 필터·120Hz VMC 보간) 및 4단계(`Avatar2DRenderBridge` Sutherland–Hodgman 2D 클리핑 마스크, `Spout2BroadcastOutput` `D3D11On12` 공유 텍스처/IPC 실링크, `Client`·`Editor Game View` Spout2 송출, `Avatar2DRenderBroadcastCheck`·`AvatarTrackingCheck`).

## 1. `AF-23` Morph Target / Blendshape (Pre-Skinning)
- `Engine/Source/Render/Mesh/Public/MorphTarget.h`:
  - `MorphVertexDelta` (`vertexIndex`, `positionDelta`, `normalDelta`, `tangentDelta`, 영변위 제외 희소 저장)
  - `MorphTargetData` (`name`, `deltas`)
  - `EvaluateMorphTargets(...)`: 스키닝 이전 단계에서 가산 블렌드·법선/탄젠트 재정규화·바운드 계산 수행(셰이더 ABI·Root Signature 무변경, DX12/Vulkan/WebGPU/Shadow/Motion/RT BLAS/피킹 자동 호환).
  - `MorphMeshRuntimeState::Resolve`: 공유 원본 `Mesh`를 변조하지 않고 엔티티별 동적 메시를 `UpdateStreamBufferInPlace`로 갱신하며, 가중치 0 복귀 시 4프레임 지연 회수(`retiredMeshes`)로 RenderThread 참조 안전성을 보장.
- `Mesh`: `m_MorphTargets`(`ALLOW_MISSING`, 구버전 `.bammesh` 하위 호환), `HasMorphTargets()`, `GetMorphTargetCount()`, `FindMorphTargetIndex()`.
- `SkinnedMeshRendererComponent`: `morphWeights` + `SetMorphWeight`/`GetMorphWeight`/`ClearMorphWeights` + `morphRuntime`(`MeshRenderSystem`에서 `AnimatorComponent::evaluatedMorphWeights`와 자동 합성).
- `Animation`: `ScalarKeyframe`, `MorphAnimationTrack`(`ALLOW_MISSING`), `AnimationEvaluator::EvaluateMorphWeights`.
- `Tools/Converters/ModelConverter`: `.vrm`/`.glb`/`.gltf`/`.fbx` 직접 임포트 및 Assimp `mAnimMeshes` 희소 델타 추출(Model DDC v7).

## 2. 공통 추적 데이터 & OSC 1.0 / VMC Protocol (UDP)
- `Engine/Source/Avatar/Public/AvatarTrackingTypes.h`:
  - `AvatarTrackingFrame` (`sourceId`, `timestampMicros`, `confidence`, `coordSystem`, `rootPose`, `bonePoses`, `blendshapes`)
  - `AvatarTrackingApplier`: 별칭 매핑(`blendshapeAliases`, `boneAliases`), `mirrorLeftRight` 활성화 시 `Left`↔`Right` 본·표정 이름 스왑 및 X축 미러링, 바인드 월드 회전 공액 보정 및 VRM 1.0(`-Z` 전방) 자동 정합, 역순 timestamp 폐기, 프레임레이트 독립(`dt * 60` 정규화) 및 큰 각변위 반응 가속 스무딩, 타임아웃 끊김 시 중립 복귀.
- `Engine/Source/Avatar/Public/OscPacket.h`: 무의존성 OSC 1.0 단일 메시지 및 재귀 `#bundle` 디코더/인코더.
- `Engine/Source/Avatar/Public/VmcTrackingReceiver.h`: 기존 UDP `SocketTransport`를 공유(멀티플레이 세션과 분리)해 `/VMC/Ext/Root/Pos`, `/VMC/Ext/Bone/Pos`, `/VMC/Ext/Blend/Val`, `/VMC/Ext/Blend/Apply`, `/VMC/Ext/OK` 및 다중 분할 번들을 누적 수신.

## 3. 휴머노이드 매핑 · `AF-20` Spring Bone · `AF-59` 실시간 마이크 Lip Sync · MediaPipe 브리지
- `Engine/Source/Avatar/Public/HumanoidBoneMap.h`: VRM 1.0 / Unity Humanoid 표준 23종 역할(`EHumanoidBone`), `AutoMapFromSkeleton`, `BuildTrackingBoneAliases`(VRoid `J_Bip_*`/Mixamo/VRM 1.0 코어 본 + 30개 손가락 본 자동 별칭 매핑).
- `Engine/Source/Avatar/Public/SpringBone.h` & `SpringBoneAutoBuilder.h`:
  - 고정 서브스텝(`1/120s`) Verlet 보조 물리(`restLocalRots` 보존으로 다중 서브스텝 드리프트 방지, 비단위 월드 스케일 지원, `colliderMask` 관절별 충돌 필터링, 런타임 `SetParameterScales`).
  - `SpringBoneAutoBuilder::LoadFromVrmFile`(VRM 1.0 `VRMC_springBone` / VRM 0.x `secondaryAnimation` / 단독 `.bamvrmspring.json`, `Project://` 가상 URI 및 한글 경로 지원), `TryFindCompanionVrmPath`(`<Stem>_Skeleton.bamskel` 옆 동반 `.vrm` 자동 탐색), `BuildFromSkeleton`(`J_Sec_*`/Hair/Skirt/Ribbon 자동 체인 + 신체 비례 구/캡슐 충돌체 + `BustAccessory` 가슴 충돌 마스킹).
- `Engine/Source/Avatar/Public/LipSyncAnalyzer.h` & `MicrophoneAudioCapture.h`:
  - `MicrophoneAudioCapture`: 외부 SDK 추가 없이 FMOD Core Recording API(`getRecordNumDrivers`, `recordStart` 1초 순환 `PCMFLOAT` 링버퍼)로 마이크 오디오를 논블로킹 폴링(분리 감지·1초 재연결·지연 상한 가드).
  - `LipSyncAnalyzer`: 노이즈 게이트·Attack/Release 스무딩 기반 `jawOpen` 및 VRM 5모음(`aa`/`ih`/`ou`/`ee`/`oh`) 추출, `AvatarRuntime::BuildMergedBlendshapes`에서 VRoid `Fcl_MTH_A/I/U/E/O` 5모음 분리 보호 매핑.
- `Tools/Avatar/mediapipe_vmc_bridge.py`:
  - 공식 MediaPipe `.task` 3종(`face_landmarker`, `pose_landmarker_lite`, `hand_landmarker`) 자동 다운로드(`Saved/Models/MediaPipe/`) 및 Windows 한글 경로 안전한 메모리 버퍼 로딩(`model_asset_buffer`).
  - `LatestFrameGrabber`(`CAP_DSHOW`, `MJPG` `640x480@60FPS`, `BUFFERSIZE=1` 비동기 캡처 스레드), `ThreadPoolExecutor` 3스레드 Face/Pose/Hand 병렬 추론(`F` 단축키로 Hand `1/1`↔`1/2` 스트라이드 전환), 각속도·변화율 적응형 1-Euro 필터(`OneEuroQuatFilter`/`OneEuroScalarFilter`), `HighRateVmcSender`(기본 `120Hz` 고주사율 보간 VMC UDP 송신).
  - `NeutralPoseCalibrator` 정면 영점 보정(초기 자동 수집 + 프리뷰 `C` 재보정 / `R` 리셋 / `M` 거울 반전), `Neck(35%)+Head(65%)` 및 `Spine(50%)+Chest(50%)` 자연 분배, 상반신·양팔(몸통 침투 방지 외전 클램핑·손목 가려짐 시 직전 `LowerArm` 회전 유지)·양손(오른손 법칙 손바닥 기저 정합·비반전 프레임 `handedness` 폴백 보정)·30손가락(엄지 `Z` 중심 축 및 엄지 끝–소지 MCP 접근 보조 굽힘) 3D 키네마틱스 + 프레임 이탈 시 휴식 팔 각도(`68°`), `< 3200B` 안전 다중 OSC 번들 분할 송신, `--synthetic` 및 `--self-test` 지원.

## 4. 3D/2D 통합 ECS 컴포넌트·시스템 · 2D 클리핑 마스크 & Spout2 DX12 방송 출력
- `Engine/Source/Avatar/Public/AvatarControllerComponent.h`: 3D 아바타 ECS 컴포넌트(VMC 수신, 휴머노이드/표정 자동 매핑, 실시간 `UpdateTrackingSettings` 동기화, `enableMicLipSync`/장치/게인/노이즈 게이트/합성 모드, `enableSpringBone`/`.vrm` 리소스 피커 `META("AssetPicker", "Vrm")`/강성·감쇠·중력 배율, 실시간 텔레메트리).
- `Engine/Source/Avatar/Public/Avatar2DComponent.h` & `Avatar2DRenderBridge.h`: 2D 아바타 ECS 컴포넌트(`.bamavatar2d.json`/`.bamavatar2d` 리소스 피커 `META("AssetPicker", "Avatar2D")`, 폴더 상대 파츠 텍스처 자동 해석, VMC 고주사율 프레임 보간 및 공유 마이크 립싱크 `ParamMouthOpenY` 구동), `BuildAvatar2DDrawCommands`의 Sutherland–Hodgman 변형 다각형 2D 클리핑 마스크(`clippingMaskPartId`, 무게중심 UV 보간, 다단계 중첩 마스크 및 숨김 마스크 자동 컬링).
- `Engine/Source/Avatar/Public/AvatarSystem.h`: 동일 VMC 포트(`m_SharedVmcPorts`)와 동일 마이크 장치(`m_SharedMicCaptures`)를 단일 핸들로 폴링해 씬 내 모든 3D·2D 아바타에 동시 분배하고, 비활성화/삭제 시 즉시 회수(`FeedSharedMicrophonePcm`, `FeedAudioPcm` 지원).
- 에디터 통합: `ReflectionPropertyDrawer`의 `META("AssetPicker", "Vrm" | "Avatar2D" | "RLPolicy" | "RigOpt")` 리소스 피커, 콘텐츠 브라우저 전용 배지(`VRM`, `AVATAR 2D`, `RL POLICY`, `ONNX`, `RIG OPT`), `AssetPathRelocation` 이동/이름 변경 자동 갱신, 인스펙터 마이크 장치 콤보 및 실시간 음량(RMS)/개구도/5모음 미터, 에디터 `Game View` 상단 `방송 출력 (Spout2)` 실시간 송출 메뉴.
- `Engine/Source/Avatar/Public/BroadcastOutput.h`: `IBroadcastOutput`, `WindowBroadcastOutput`, Windows 기본 활성화된 `Spout2BroadcastOutput`(표준 Windows `D3D11On12` DX12 리소스 래핑 → `D3D11_RESOURCE_MISC_SHARED` DXGI 공유 핸들 복사 + Spout 2.007 호환 `SpoutSenderNames`/280바이트 `SharedTextureInfo`/접근 뮤텍스/프레임 세마포어 IPC, `Client --broadcast-spout` 및 `Editor Game View` 매 프레임 송출 연결).
- `Engine/Source/Avatar/Public/AvatarPoseSolver.h`: 기존 `SpringBoneCollider`(구/캡슐) 명세를 재사용하는 해석적 2-Bone Arm IK(`SolveArmIK`, 코사인 법칙/도달 거리·팔꿈치·어깨 한계/폴 벡터/손목 월드 회전 보존), FK 침투 회피(`ApplyBodyCollisionAvoidance`), 공용 `ResolvePointOutOfColliders`.

## 회귀 테스트
- `Engine/examples/MorphTargetCheck.cpp`
- `Engine/examples/AvatarTrackingCheck.cpp`
- `Engine/examples/AvatarSystemsCheck.cpp`
- `Engine/examples/AvatarRuntime2DCheck.cpp`
- `Engine/examples/AvatarSystemEcsCheck.cpp`
- `Engine/examples/Avatar2DRenderBroadcastCheck.cpp`
- `Engine/examples/BlendshapePresetCheck.cpp`
- `Engine/examples/SpringBoneAutoCheck.cpp`
- `Engine/examples/AvatarMicLipSyncCheck.cpp`
- `Engine/examples/AvatarPoseSolverCheck.cpp`
- `Engine/examples/IFacialMocapCheck.cpp`
- `Engine/examples/AvatarPresetOverrideCheck.cpp`
