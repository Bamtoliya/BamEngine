# 엔티티 생성 프리셋 확장 계획

2026-12-23 · 상태: 계획 초안, 구현 전

## 핵심 목표

Hierarchy와 Scene View에서 엔티티를 만들 때 필요한 컴포넌트·리소스·기본값까지 함께 설정해, 생성하자마자 결과물을 확인하거나 수정할 수 있도록 한다. 엔진의 기능 목록을 그대로 메뉴에 옮기는 대신 프로젝트에서 자주 반복하는 작업 순서가 줄어들도록 한다. 기존 에셋/프리팹 배치와 ModelRenderer의 단일 엔티티 구조를 유지한다.

## 현재 확인한 구성

- `Editor/Source/ImGui/HierarchyPanel/Private/HierarchyPanel.cpp::DrawCreationMenu`를 Hierarchy와 Scene View가 공유한다. 현재 메뉴 16개: 빈 엔티티, 3D 기본 도형 6종(Cube/Sphere/Cylinder/Capsule/Plane/Quad), Wave 물 표면, 라이트 4종, 카메라, 스프라이트, UI Canvas, Terrain.
- `EntityFactory`에 UI 위젯 및 레이아웃, PostProcessVolume, Terrain 계층, 모델 배치 등의 별도 생성 함수가 있지만 일부는 위 공용 메뉴에서 발견하기 어렵다.
- UI Viewport에는 기존 이미지·버튼·텍스트·입력·드롭다운 및 Panel/Row/Column/Grid/ProgressBar/Toggle/Slider/ScrollView 등 전용 프리셋이 있다. 기존 UI 프리셋을 복제하기보다 UI 전용 경로와 연결한다.
- `ComponentPresetService`는 단일 컴포넌트의 설정값 프리셋이며, 여러 컴포넌트와 자식 엔티티를 만드는 생성 프리셋과 구분한다.

## P0 — 실제 씬 제작에 자주 필요한 기본 프리셋

| 카테고리 | 프리셋 | 생성할 구성 / 초기 상태 |
|---|---|---|
| Model | Model Renderer | 빈 모델 슬롯의 단일 엔티티. 모델 선택 후 머티리얼·LOD·Animator 연동. 에셋 없는 상태를 표시 |
| Physics 3D | Static Ground | Plane 또는 납작한 Cube + 정적 Collider. 기본 시각/충돌 크기 일치 |
| Physics 3D | Dynamic Box / Sphere / Capsule | MeshRenderer + 모양에 맞는 RigidBody + Collider, 중력·적절한 기본 질량 |
| Physics 3D | Trigger Volume | Trigger Collider, 중력 없는 트리거. 실제 이벤트에 연결하기 전 안내 |
| Physics 2D | Static Platform / Dynamic Box / Trigger 2D | Collider2D + 필요한 RigidBody2D, 2D 시각 표현 |
| World | Lake / Ocean | WaterBodyComponent의 Lake/Ocean 타입과 기본 물 머티리얼, 가시적인 유한 영역 |
| World | River | WaterBody(River) + 편집 가능한 Spline 초기 제어점, 폭·흐름 기본값 |
| World | Global Fog / Local Fog Volume | FogComponent 또는 LocalFogVolumeComponent, 가시적인 제한된 기본 밀도 |
| World | Wind Zone | WindComponent, 적당한 강도/영역. 기존 전역 바람이 있다면 중복 경고 |
| World | Sky Atmosphere | SkyAtmosphereComponent. 기존 태양·하늘 설정을 덮어쓰지 않음 |
| Rendering | Post Process Volume | 기존 CreatePostProcessVolumeEntity 경로 활용, 기본 설정과 범위 명확히 |
| Rendering | Decal | DecalComponent, 사용 가능한 기본 데칼/재질만 연결, 없으면 선택 안내 |
| VFX | Particle Emitter | ParticleEmitterComponent + 엔진 기본 ParticleMaterial, 가시적·낮은 입자 예산 |
| Audio | Spatial Audio Source | AudioSourceComponent, 기본 거리 감쇠; 소리 클립은 선택 전 재생하지 않음 |

## P1 — 여러 컴포넌트를 연결하는 제작 프리셋

| 카테고리 | 프리셋 | 생성할 구성 / 검증 조건 |
|---|---|---|
| Gameplay | Third Person Player | CharacterController + ThirdPersonController + SpringArm 및 Camera 자식, 연결 엔티티 참조; 기본 입력/충돌·PIE 확인 |
| Gameplay | Interactable Object | InteractableComponent + 시각 메시 + 필요한 트리거/충돌체. 상호작용 이벤트는 선택 |
| Gameplay | Hitbox/Hurtbox | HitboxComponent + Collider; 소유자/팀/공격 대상 등의 의미 있는 초기값 검증 |
| Camera | Third Person Camera Rig | SpringArm + Camera. 기존 MainCamera로 임의 변경하지 않기 |
| Camera | Orthographic 2D Camera | 직교 투영 기본값, 필요 시 PixelPerfectCamera, 기존 MainCamera 보존 |
| Navigation | NPC Nav Agent / NavMesh Link | NavAgent 또는 NavMeshLink; NavMesh가 필요함을 안내, 자동 베이크/AI 실행 강제하지 않음 |
| World | Daylight Environment | 태양 라이트 + 하늘 + 구름 + 약한 안개. 전역 설정 중복 경고와 명시적 교체 선택 |
| World | Shallow Water / Underwater Volume | WaterBody 타입과 UnderwaterVolume; 부하 제한 및 씬 조건 확인 |
| World | Spline Path / Spline Mesh | 편집 가능한 제어점; 유효한 메시가 없으면 경로만 생성 |
| Rendering | Probe GI Volume | 작은 범위·낮은 프로브 숫자 기본값; GI 미지원 백엔드에서 비활성·설명 |
| VFX | Smoke / Fire / Impact / Trail | 기존 ParticleEmitter/ParticleEffect/FluidSmokeVolume/TrailComponent와 기본 리소스 재사용; 효과가 실제로 보이는지 검증 |
| Audio | Audio Listener Rig | Camera/AudioListener 조합, 기존 활성 리스너 중복 비활성 또는 사용자 선택 |
| UI | HUD Canvas / World-space UI anchor | Canvas 및 크기 설정과 UI 편집기 연결. 월드 앵커는 대상 지정 안내 |
| 2D | Empty Tilemap | TilemapComponent, 셀 크기/레이어 기본값, 팔레트 미지정 안내 |

P2: 사용 빈도가 확인되면 전용 템플릿(체크포인트·NPC 상태 머신·씬 테스트 랩 등)을 제공한다. 특정 게임 룰·입력 맵·애셋이 필요한 프리셋은 지원 기능과 샘플 리소스가 실제로 확보된 뒤 목록에 추가한다. 아직 아무 기능도 구현하지 않은 이름만 있는 프리셋은 추가하지 않는다.

## 구현 방향

1. 기본 메뉴의 구조를 Model / 3D / 2D / Physics / Camera / Lights / Environment / VFX / Audio / Gameplay / Navigation / UI 등 역할별로 정리한다. 자주 쓰는 P0 항목부터, 필요하면 검색을 제공한다.
2. 기존 `DrawCreationMenu`와 `EntityFactory`를 재사용하고 간단한 고정 카탈로그(로컬라이제이션 키, 분류, 생성 함수, 지원 조건)로 중복 메뉴를 줄인다. 모든 프리셋이 실제 고유 생성 함수 또는 검증된 조합을 호출하도록 한다. 당장은 새 프리셋 파일 포맷/관리자 시스템을 만들지 않는다.
3. 에셋 필요 프리셋은 엔진 기본 리소스(예: DefaultMaterial, ParticleMaterial, WaterSurfaceMaterial)를 재사용한다. 프로젝트 특정 외부 리소스·스크립트·입력 맵을 자동 생성하거나 변경하지 않는다.
4. 의존 컴포넌트·필수 리소스를 먼저 확인한다. 생성 실패 시 부분 엔티티를 롤백한다. 부모/자식 조합은 하나의 Undo/Redo 스냅샷, Prefab Mode는 기존 루트 제약을 준수한다.
5. 공용 생성 메뉴이므로 Hierarchy 우클릭/추가 버튼과 Scene View 우클릭에 일관되게 나타나고, Scene View의 월드 클릭 위치 배치를 보존한다. UI 프리셋은 전용 편집기에서 동일한 생성 함수를 재사용한다.
6. 검색/즐겨찾기 또는 사용자 정의 엔티티 조합 저장은 규모가 커지거나 사용 빈도 필요성이 확인된 단계에서 검토한다. 기존 component preset과 prefab 에셋의 책임을 침범하지 않는다.

## 검증 및 완료 기준

- 각 프리셋 생성 직후 계층·컴포넌트·참조·리소스 정상, 화면/PIE에서 기대하는 기능 확인. 가시성이 없는 트리거/볼륨은 디버그 기즈모와 함께 확인.
- Undo/Redo 한 번, 씬 저장/재로딩, 프리팹 모드, 멀티플 프로젝트, Project://·Engine:// URI, 한국어/영어, 좁은 패널 확인.
- 모듈/백엔드 비활성 시 표시 조건 또는 비활성 사유 확인; 기존 기본 메뉴와 단일 ModelRenderer 배치 회귀 검사.
- 프리셋 전체를 생성·저장·재열기 하는 Editor UI/SceneArchive 검사에 생성별 최소 검증을 추가. 실기능 PIE 검증 없이 완료로 표시하지 않는다.

우선순위 제안: P0의 Physics 3D, Model, World, VFX부터 시작하고 이후 플레이어/카메라/NPC 같은 여러 엔티티 참조가 필요한 P1을 붙인다.
