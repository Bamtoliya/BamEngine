# Reinforcement Learning / Simulation

[API 목차](../README.md) · [API 감사](../APIAudit.md)

- 기준일: 2026-12-21 (Track A: A1~A5 반영)
- API 안정성: **Experimental**
- 검증: Release 빌드 및 `RigParameterOptimizerCheck`, `RLPolicyCheck`, `ArticulatedMotionRLCheck`, `ArticulatedRigCheck`, `RLSimulationCheck`, `RagdollCheck`, `ClientStartupCheck` 전체 통과, Python ES 학습 및 C++ 추론·최적화 CLI 실측 완료 (`-DBAMENGINE_ENABLE_ONNX=ON` 실 ONNX Runtime 링크는 미검증).

## 실행 흐름

### 1. 단일·벡터화 환경 (`IRLEnvironment`, `RLServer`, `Tools/RL/bam_gym_env.py`)
`IRLEnvironment` (`CartPoleEnvironment`, `SceneRLEnvironment`, `ArticulatedMotionRLEnvironment`) → `Initialize()` → `Reset(seed)` → `Step(RLAction)` → `Close()`.
- `RLServer`는 `127.0.0.1` TCP JSON-line 프로토콜로 단일 명령(`get_spaces`/`INFO`/`RESET`/`STEP`/`CLOSE`)과 벡터화 명령(`VEC_INFO`/`VEC_RESET`/`VEC_STEP`/`VEC_CLOSE`)을 처리하며, `Box` 공간의 `low`/`high`(`±inf`는 `null`)를 직렬화한다.
- `Client.exe --rl [--rl-env cartpole|scene_nav|articulated_track|articulated_balance] [--rl-port 9999] [--rl-num-envs N]`으로 헤드리스 RL 서버를 기동한다.
- Python 어댑터 `Tools/RL/bam_gym_env.py`는 Discrete/Box 자동 대응 `BamRLEnv`(구 `BamCartPoleEnv` 별칭 유지)와 `BamVectorRLEnv`를 제공한다.

### 2. Jolt 관절 PD 모터 & `ArticulatedRig`
- `PhysicsSystem`: `CreateConstraint3D`(`Hinge`/`SixDOF`/`SwingTwist`), `ConfigureJointMotor3D`, `SetJointMotorTarget3D`, `GetJointState3D`(각도·각속도·상대 회전·모터 토크 임펄스), `HasEntityContact3D`.
- `ArticulatedRig` (`Engine/Source/Animation/Public/ArticulatedRig.h`): 기존 경량 PBD `RagdollSystem`과 독립된 Jolt 다관절 강체 브리지. `Build`/`Destroy`, `SetJointHingeTarget`/`SetJointOrientationTarget`, `DriveFromLocalPose`(기준 `BoneLocalPose` 구동), `WriteSkinningMatrices`(`Skeleton` 스키닝 행렬 역기록).

### 3. DeepMimic형 모션 추종 및 C++ 정책 추론 (`ArticulatedMotionRLEnvironment`, `RLPolicy`)
- `ArticulatedMotionRLEnvironment`: `ArticulatedRig` + `Skeleton`/`Animation` 기준 클립(`AnimationEvaluator::EvaluateLocalPose`) 샘플링, 21차원 관측(`root(10) + joint×4 + contact(1) + sin/cos phase(2)`), DeepMimic 지수 커널 보상, RSI.
- `Tools/RL/train_articulated_rl.py`: pure-NumPy Antithetic ES 학습 및 `bam_rl_mlp_v1` JSON 정책 저장.
- `IRLPolicy` (`Engine/Source/Simulation/Public/RLPolicy.h`): 무의존성 `MlpRLPolicy`(`.json`) + 선택적 `OnnxRLPolicy`(`.onnx`, CMake `-DBAMENGINE_ENABLE_ONNX=ON`, 기본 `OFF`) + `EvaluateRLPolicy`.
- C++ 단독 재생: `Client.exe --rl --rl-env articulated_track --rl-eval-policy <policy.json> --rl-seed 9000 --rl-steps 120`.

### 4. 비파괴 리깅 PD 파라미터 최적화 & 뷰포트 시각화·ONNX 내보내기 (`RigParameterOptimizer`, `ArticulatedPolicyPlayerComponent`)
- `RigParameterOptimizer::OptimizeAndCompare`: 동일 seed·스텝·모션·정책 조건에서 `Baseline` vs `Optimized` 관절 PD 게인(`frequency`, `damping`, `maxTorque`)의 포즈 오차·토크 비용·보상을 비교하고 제약 범위 내 비파괴 오버라이드 자산(`.bamrigopt.json`, `bam_rig_override_v1`)을 생성한다.
- `RigOptimizationOverride::ApplyTo(descs, &backup)` 및 `Revert(descs, backup)`로 원본 `ArticulatedBoneDesc`를 덮어쓰지 않고 적용·되돌리기를 보장한다.
- CLI 실행: `Client.exe --rl --rl-env articulated_track [--rl-eval-policy <policy.json>] --rl-optimize-rig <out.bamrigopt.json> --rl-opt-iters 24`.
- `ArticulatedPolicyPlayerComponent` + `ArticulatedPolicyRunner`: 씬 엔티티에 학습 정책(`.json`/`.onnx`)과 `.bamrigopt.json` 오버라이드를 부착해 `AvatarSystem::OnLateUpdate`에서 실시간 추론·Jolt 물리 스텝·`AnimatorComponent::finalBoneMatrices` 역기록을 수행한다.
- `Tools/RL/export_policy_onnx.py`: `bam_rl_mlp_v1` JSON 정책을 표준 ONNX opset 13 `.onnx`로 변환하고 `--verify`로 `onnxruntime` 대비 `< 1e-5` 수치 동등성을 검증한다(`articulated_track_policy.onnx` `max_abs_diff=1.49e-08` 통과).

## 관련 소스
- `Engine/Source/Simulation/Public/RLEnvironment.h`
- `Engine/Source/Simulation/Public/SceneRLEnvironment.h`
- `Engine/Source/Simulation/Public/VectorizedRLEnvironment.h`
- `Engine/Source/Simulation/Public/RLServer.h`
- `Engine/Source/Simulation/Public/ArticulatedMotionRLEnvironment.h`
- `Engine/Source/Simulation/Public/RLPolicy.h`
- `Engine/Source/Simulation/Public/RigParameterOptimizer.h`
- `Engine/Source/Simulation/Public/ArticulatedPolicyPlayerComponent.h`
- `Engine/Source/Simulation/Public/ArticulatedPolicyRunner.h`
- `Engine/Source/Animation/Public/ArticulatedRig.h`
- `Tools/RL/bam_gym_env.py`, `Tools/RL/train_articulated_rl.py`, `Tools/RL/export_policy_onnx.py`

## 회귀 테스트
- `Engine/examples/RLSimulationCheck.cpp`
- `Engine/examples/ArticulatedRigCheck.cpp`
- `Engine/examples/ArticulatedMotionRLCheck.cpp`
- `Engine/examples/RLPolicyCheck.cpp`
- `Engine/examples/RigParameterOptimizerCheck.cpp`
- `Engine/examples/ArticulatedPolicyPlayerCheck.cpp`
- `Client/examples/ClientStartupCheck.cpp`
