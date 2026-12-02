# GDC·SIGGRAPH 2026 게임 개발 기술 조사

> **문서 버전:** v1.0  
> **정리일:** 2026-12-01  
> **대상:** BamEngine 및 개인 게임 개발 프로젝트  
> **문서 성격:** 기존 컨퍼런스 조사 결과 정리 및 후속 연구 후보 목록

## 1. 조사 목적

GDC 2026, SIGGRAPH 2026 및 게임 개발 관련 기술 컨퍼런스에서 소개된 기술과 개발 사례를 정리한다. 단순히 최신 기술을 수집하는 것을 넘어, 자체 C++ 게임 엔진인 BamEngine의 발전 방향과 기획 중인 게임에 활용할 수 있는 연구 주제를 도출한다.

주요 조사 범위는 다음과 같다.

- NPR 및 스타일라이즈드 렌더링, 3D 기반 픽셀 아트
- 실시간 볼류메트릭 렌더링과 VFX
- 물리 기반 캐릭터 제어와 절차적 애니메이션
- 절차적 콘텐츠 생성(PCG)
- 동적 메시 생성 및 GPU Driven Rendering
- 게임플레이 설계, 조작감, 레벨 디자인 및 소규모 개발팀의 테스트 방법론

### 1.1 검증 범위와 문서 사용법

본 문서는 앞선 대화에서 조사한 발표 목록을 Markdown으로 재정리한 것이다. 이 문서 작성 시 발표 원문, 링크의 접근 가능 여부, 공개 날짜, PDF 및 영상의 존재 여부를 새로 전수 검증하지 않았다. 발표 제목·발표자·연도·링크는 기존 조사에 기반하며, 일부 링크는 개별 발표가 아닌 컨퍼런스 목록 또는 자료 모음 페이지다. 실제 구현을 위한 기술 조사에 착수할 때는 공식 발표 페이지와 원문을 다시 확인해야 한다.

BamEngine 적용 방안은 기술적 제안이며 최신 저장소 코드와 대조한 구현 현황이나 성능 측정 결과가 아니다. 아래 우선순위는 1인 개발의 현실성, 여러 프로젝트에서의 재사용 가능성, 기존 개발 방향과의 관련성을 고려한 잠정 평가다.

---

## 2. 우선 추천 발표

### 2.1 How We Draw a 3D Sprite World: The Stylized Art of Never's End

- **컨퍼런스:** GDC 2026
- **개발사:** Hypersect
- **발표자:** Ryan Juckett (기존 조사 기준)
- **자료:** [GDC Vault 발표 페이지](https://gdcvault.com/play/1035701/How-We-Draw-a-3D)
- **분류:** NPR, 3D 스프라이트, 스타일라이즈드 렌더링
- **우선순위:** 매우 높음

3D 공간에서 스프라이트 중심의 독특한 시각적 스타일을 구현하는 렌더링 및 아트 파이프라인 사례다. 기존에 검토했던 3D 모델의 저해상도 스프라이트화, 3D 공간에서 2D처럼 보이는 표현, 픽셀 퍼펙트 카메라와 관련성이 높다.

**BamEngine 활용 후보**

- 내부 렌더링 해상도와 출력 해상도의 분리 및 정수 배율 업스케일링.
- 카메라 및 오브젝트의 픽셀 정렬과 이동 시 떨림 제어.
- 3D 모델·애니메이션의 스프라이트 베이킹과 런타임 렌더링 방식 비교.
- 스프라이트와 3D 지오메트리의 깊이, 조명, 그림자 처리.
- 스타일라이즈드 조명, 팔레트 제한, 아웃라인 적용 검토.

**관련 프로젝트:** 슬라임, 토템, 가면.

**추가 검증:** 발표 원문에서 실제 적용한 기법과 위의 엔진 적용 후보를 구분하고, 카메라 이동·회전 시 시간적 안정성, 투명 오브젝트 정렬, 그림자 품질을 실험한다.

### 2.2 Smolder: Real-Time Volumetric Effect Rendering in Glacier and 007 First Light

- **컨퍼런스:** SIGGRAPH 2026, Advances in Real-Time Rendering
- **개발사:** IO Interactive
- **자료:** [SIGGRAPH 2026 발표 자료 모음](https://www.advances.realtimerendering.com/s2026/)
- **분류:** 볼류메트릭 VFX, 실시간 렌더링
- **우선순위:** 매우 높음

볼류메트릭 효과를 엔진의 조명 및 VFX 시스템과 통합하는 사례로 조사되었다. 기존 Volumetric Fog를 확장하여 연기, 마법, 폭발, 구름 및 국소적인 체적 효과를 공통으로 다룰 수 있는 구조를 연구하는 데 적합하다.

**BamEngine 활용 후보**

- 전역 안개와 국소 볼륨의 통합 및 밀도·산란·흡수·발광 파라미터 관리.
- 3D 텍스처, 절차적 노이즈 및 체적 이펙트의 애니메이션.
- 불투명·반투명·볼류메트릭 렌더링의 합성 순서 설계.
- 조명 및 그림자, 깊이 기반 차폐, 시간적 누적과 노이즈 감소 검토.
- 볼륨별 LOD, 가시성 판정, GPU 시간 및 메모리 예산 관리.

**관련 프로젝트:** 마법 연구, 결계, 가면, 레이싱.

**추가 검증:** 기존 BamEngine의 CS 기반 볼륨 계산 및 PS 레이마칭과 발표 방식의 차이, SDL GPU/DX12 양쪽에서 필요한 기능과 비용을 확인한다.

### 2.3 Learning to Move: Physics-Based Enemy Locomotion in ARC Raiders

- **컨퍼런스:** GDC 2026
- **개발사:** Embark Studios
- **발표일:** 2026-03-11 (기존 조사 기준, 재확인 필요)
- **자료:** [공식 행사 발표 페이지](https://attend.gdcevents.gdconf.com/event/gdc-festival-of-gaming-2026/planning/UGxhbm5pbmdfNDM0MDg0Ng%3D%3D)
- **분류:** 물리 기반 캐릭터, 로코모션, 강화학습
- **우선순위:** 매우 높음

물리 시뮬레이션과 강화학습을 활용한 로봇형 적의 움직임과 환경 적응 사례다. 강화학습을 그대로 구현하기보다는 물리와 애니메이션을 혼합하는 캐릭터 제어 구조, 다양한 신체 형태의 이동 문제를 우선적으로 연구한다.

**BamEngine 활용 후보**

- 물리 기반 캐릭터 컨트롤러와 애니메이션 기반 제어의 혼합.
- 관절 구동, IK, 지형 적응, 접촉 및 균형 제어.
- 피격, 넘어짐, 복구 및 신체 일부의 상태 변화 대응.
- 신체 형태별 제어 전략과 공통 입력·제어 인터페이스.
- 장기적으로 학습 기반 제어 정책의 도입 가능성 검토.

**관련 프로젝트:** 가면, 토템, 슬라임, 레이싱.

**추가 검증:** 물리 시간 스텝과 제어 주기, 관절 구동 안정성, 실시간 추론 비용, 학습 없이 구현 가능한 범위를 구분한다.

---

## 3. BamEngine에 적용할 만한 엔진 기술 발표

| 발표명 | 컨퍼런스 | 주요 조사 내용 | 우선순위 | 자료 |
|---|---|---|---|---|
| Modernizing the Rendering of Minecraft | GDC 2026 | 레거시 렌더러 현대화, 게임 로직과 렌더링 분리 | 매우 높음 | [발표 페이지](https://gdcvault.com/play/1035685/Modernizing-the-Rendering-of-Minecraft) |
| Developing Large Procedural Systems | GDC 2026 | PCG, 생성 데이터 관리, 직렬화 및 최적화 | 매우 높음 | [발표 페이지](https://gdcvault.com/play/1035643/Developing-Large-Procedural-Systems-with) |
| Adaptive Tessellation and Subdivision | SIGGRAPH 2026 | GPU 기반 동적 메시 세분화 | 매우 높음 | [발표 자료 모음](https://www.advances.realtimerendering.com/s2026/) |
| Micropolygon Rendering in Anvil | GDC 2026 | 가상화 지오메트리, GPU Driven Streaming | 높음 | [발표 페이지](https://gdcvault.com/play/1035671/Micropolygon-Rendering-in-Anvil) |
| SLIM: Scaling User-Generated 3D Worlds on Roblox | SIGGRAPH 2026 | 자동 에셋 최적화, 기기별 리소스 구성 | 높음 | [발표 자료 모음](https://www.advances.realtimerendering.com/s2026/) |
| Best Practices for Character Navigation | Havok 2026 | AI, 내비게이션, 애니메이션 및 물리 연계 | 매우 높음 | [Havok 발표 모음](https://www.havok.com/presentations-and-sessions/) |
| Variable Rate Ray Tracing | SIGGRAPH 2026 | 가변 레이 샘플링과 GPU 작업량 제어 | 보통 | [발표 자료 모음](https://www.advances.realtimerendering.com/s2026/) |

### 3.1 Procedural Content Generation Framework

여러 프로젝트에서 재사용할 수 있는 범용 절차적 콘텐츠 생성 시스템을 연구한다.

- 노드 그래프 기반 지형·식생·던전·오브젝트 생성.
- Seed 기반 재현 가능한 생성 및 부분 재생성.
- 생성 결과 캐싱, 직렬화, 에셋 의존성 관리.
- 에디터 미리보기와 런타임 생성의 역할 분리.
- 비동기 생성, 공간 분할, 생성 결과의 스트리밍.

**활용:** 토템의 탐험 지역, 가면의 출정 맵, 레이싱 코스, 슬라임 스테이지 제작 보조 등.

### 3.2 GPU 기반 동적 메시 생성 및 세분화

실행 중에 변형·생성되는 지오메트리를 효율적으로 처리하는 공통 기반을 연구한다.

- SDF 기반 메시 추출(Marching Cubes 등)과 표면 재구성.
- Compute Shader 기반 버텍스·인덱스 버퍼 생성.
- 화면 공간 오차 또는 곡률 기반 세분화와 LOD.
- 동적 노멀 계산, 경계 처리, Indirect Draw 연계.
- 렌더링 메시와 충돌 형상의 갱신 주기 분리.

**활용:** 슬라임의 분열·합체 및 형태 변화, 결계의 변형 및 조립, 3D 마법진, 절차적 지형.

### 3.3 GPU Driven Geometry Pipeline

장기적인 렌더링 아키텍처 개선 항목으로 검토한다.

- GPU Frustum/Occlusion Culling.
- Indirect Rendering 및 GPU 기반 인스턴스 분류.
- Meshlet/Cluster 기반 지오메트리 구성.
- Visibility Buffer 적용 가능성.
- 가상화 지오메트리 및 지오메트리 스트리밍.

처음부터 가상화 지오메트리 전체를 구현하기보다는 GPU Culling과 Indirect Rendering을 검증한 뒤 단계적으로 확장하는 것을 제안한다. DX12와 SDL GPU 백엔드의 기능 차이는 별도로 조사한다.

---

## 4. 게임 기획 및 게임플레이 관련 발표

| 발표명 | 주요 참고 내용 | 관련 프로젝트 | 자료 |
|---|---|---|---|
| Curating the World of Baby Steps | 이동 자체를 콘텐츠로 만드는 월드 및 레벨 디자인 | 슬라임 | [발표 페이지](https://gdcvault.com/play/1035806/Curating-the-World-of-Baby) |
| Pacific Drive Under the Hood | 생존 시스템, 상호작용 중심의 게임 설계 | 토템, 마법 연구 | [GDC 디자인 발표 목록](https://gdcvault.com/free/?categories=Design) |
| Playtesting Process for Ultra Small Teams | 소규모 개발팀의 플레이테스트 | 전체 | [발표 페이지](https://gdcvault.com/play/1035935/Playtesting-Process-for-Ultra-Small) |
| Flavors of Challenge | 난이도와 도전 요소의 분류 | 전체 | [GDC 2026 무료 발표 목록](https://gdcvault.com/free/gdc-26) |
| Lasers, Mimic Masks, and Squid Battles | 상호작용 중심 게임의 기술 및 설계 사례 | 가면, 마법 연구 | [GDC 2026 무료 발표 목록](https://gdcvault.com/free/gdc-26) |
| Battlefield 6: Game Feel Is the Message | 조작감, 애니메이션, 시청각 피드백 | 슬라임, 결계, 레이싱 | [GDC 2026 발표 목록](https://gdcvault.com/browse/gdc-26) |

### 4.1 슬라임 게임에 대한 시사점

슬라임 게임은 기본 물리 기반 이동, 분열과 합체를 구현한 상태이며, 3인칭 고속 물리 액션 플랫폼 데모로 구성할 계획이다. 현재의 기획 방향인 튜토리얼 1개, 개별 테마 5개, 종합 1개의 총 7개 스테이지에 다음과 같은 연구 결과를 연결할 수 있다.

- **Baby Steps:** 이동 기술을 장애물, 지형, 경로 선택으로 자연스럽게 학습하도록 구성한다.
- **Game Feel:** 착지, 충돌, 반발, 분열 및 합체에 애니메이션, 카메라, VFX, 사운드 피드백을 연결한다.
- **Flavors of Challenge:** 속도, 정밀 조작, 물리적 판단, 경로 계획 등 서로 다른 도전을 구분한다.
- **Playtesting:** 완주 여부뿐 아니라 실수의 원인, 조작 의도, 재시도율, 기술 습득 과정을 기록한다.

기술 구현의 양보다 이동 자체의 재미와 조작 반응을 먼저 검증하는 것이 중요하다.

---

## 5. 추가 컨퍼런스 및 연구 자료

| 자료 | 조사 목적 | 링크 |
|---|---|---|
| High-Performance Graphics 2026 | GPU 아키텍처, 고성능 렌더링, 실시간 레이 트레이싱 연구 | [공식 일정](https://highperformancegraphics.org/2026/schedule/) |
| SIGGRAPH 2026 Links – Self Shadow | 렌더링 및 시뮬레이션 강의·연구 자료 탐색 | [자료 모음](https://blog.selfshadow.com/2026/07/26/siggraph-2026-links/) |
| Havok Presentations & Sessions | 물리, 내비게이션, 천 시뮬레이션, 결정론적 시뮬레이션 | [발표 자료](https://www.havok.com/presentations-and-sessions/) |
| GodotCon Boston 2026 | 오픈소스 범용 엔진의 개발 방향과 최적화 사례 | [Godot 행사 안내](https://godotengine.org/article/godotcon-us-2026-update/) |

---

## 6. 기술별 연구 우선순위

5단계 상대 평가이며 구현 난이도나 실제 소요 시간에 대한 정량 측정값은 아니다.

| 기술 | 활용 프로젝트 | 우선순위 |
|---|---|---|
| 3D Pixel Art Rendering | 슬라임, 토템 | 5/5 |
| Physics-Based Character Controller | 슬라임, 가면 | 5/5 |
| Procedural Animation | 가면, 토템, 레이싱 | 5/5 |
| SDF Rendering & Dynamic Mesh | 슬라임, 결계 | 5/5 |
| Procedural Content Generation | 전체 | 5/5 |
| Game Feel & Motion Feedback | 전체 | 5/5 |
| Volumetric VFX Framework | 마법 연구, 결계 | 4/5 |
| Position Based Dynamics / XPBD | 슬라임, 가면 | 4/5 |
| Graph-Based Simulation | 마법 연구, 토템 | 4/5 |
| Destruction & Fracture | 결계, 가면 | 4/5 |
| Deterministic Simulation & Replay | 전체 | 4/5 |
| GPU Driven Rendering | BamEngine 공통 | 4/5 |
| Virtualized Geometry | BamEngine 공통 | 3/5 |
| Neural Physics & Animation | 가면, 레이싱 | 3/5 |
| Real-Time Path Tracing | BamEngine 공통 | 2/5 |

## 7. 프로젝트별 활용 방향

| 프로젝트 | 핵심 기술 연구 | 기획 연구 |
|---|---|---|
| 슬라임 | SDF, 동적 메시, 물리 기반 컨트롤러, 저해상도 렌더링 | 이동 중심 레벨 디자인, 반발·착지 피드백, 7개 스테이지의 기술 학습 흐름 |
| 가면 | 신체별 물리 제어, 절차적 애니메이션, 관절 및 IK, 파괴 | 빙의 및 조립에 따른 조작 차이, 다양한 신체의 활용성 |
| 결계 | 동적 메시, 충돌 형상, 파괴, 탄성, 볼류메트릭 VFX | 생성·변형·발사·이동의 연속적 상호작용 |
| 마법 연구 | 그래프 시뮬레이션, 2D/3D 마법진, 볼류메트릭 VFX | 마법 회로의 조합, 진단, 해석 순서 및 결과 관찰 |
| 토템 | PCG, 절차적 애니메이션, 내비게이션, 그래프 시뮬레이션, 로우폴리/NPR | 군체 제어, 탐험과 귀환, 생산 및 자원 연결 |
| 용·마법공학 레이싱 | 비행 물리, 절차적 애니메이션, PCG, VFX | 고속 이동의 조작감, 장비 및 개체 차이, 코스 구성 |

---

## 8. 후속 연구 및 검증 계획 (제안)

아래 순서는 기존 개발 방향에 맞춘 제안이며 확정된 일정이나 엔진 기능 개발 명세가 아니다.

### 단계 A — 발표 원문 확보 및 현황 대조

- [ ] 발표 제목, 행사 연도, 발표자 및 발표 페이지의 일치 여부 확인.
- [ ] 공개 PDF, 영상, 논문, 코드 및 데모 확보.
- [ ] 각 발표에서 실제 사용한 기술과 별도로 제안한 응용 기술 구분.
- [ ] BamEngine 최신 소스와 개발 계획 문서 확인 후 중복 기능 제외.
- [ ] DX12 및 SDL GPU 기능 지원 범위 확인.

### 단계 B — 단기 프로토타입

- [ ] 3D Pixel Art Rendering: 저해상도 렌더 타깃, 카메라 정렬, 시간적 안정성 검증.
- [ ] Physics-Based Character Controller: 물리 시간 스텝, 지형 접촉, 관절 및 반발 검증.
- [ ] Game Feel: 슬라임의 착지·분열·합체와 연계한 카메라, VFX 및 사운드 실험.
- [ ] SDF/Dynamic Mesh: 분열 및 합체 시 표면 품질과 프레임 비용 검증.

### 단계 C — 범용 시스템 연구

- [ ] PCG Framework: 생성 그래프, Seed, 캐시, 에디터 미리보기.
- [ ] Volumetric VFX: 국소 볼륨과 기존 안개 및 조명 통합.
- [ ] Procedural Animation: IK, 지형 적응, 물리와 애니메이션의 혼합.
- [ ] Graph-Based Simulation: 마법 회로와 토템 생산 시스템에 사용할 실행 모델 검증.

### 단계 D — 장기 아키텍처 연구

- [ ] GPU Driven Rendering: GPU Culling과 Indirect Draw부터 단계적 도입.
- [ ] Virtualized Geometry: 프로파일링으로 필요성을 확인한 후 검토.
- [ ] Neural Physics: 일반 물리 제어로 해결되지 않는 요구가 있을 때 연구.
- [ ] Real-Time Path Tracing: 데모 제작과 직접 관련되지 않는 경우 후순위 유지.

### 8.1 기술 연구 문서에 기록할 공통 항목

각 기술의 상세 조사 문서는 다음 항목을 포함하는 것을 권장한다.

1. 기술의 목적과 해결하려는 문제.
2. 발표·논문 원문 및 참고 구현 링크.
3. 주요 알고리즘과 데이터 흐름.
4. BamEngine 기존 기능과의 중복·의존성.
5. DX12 및 SDL GPU 구현 가능성.
6. 최소 프로토타입, 성능·메모리 측정 기준 및 시각적 품질 기준.
7. 에디터 통합 요구사항 및 게임별 적용 방법.
8. 미해결 문제, 추가 조사 및 구현 우선순위.

---

## 9. 지속적으로 확인할 자료 저장소

- [GDC Vault 2026 무료 발표 자료](https://gdcvault.com/free/gdc-26/)
- [Advances in Real-Time Rendering](https://www.realtimerendering.com/advances/)
- [GDC Session Searcher](https://gdc-search.github.io/)
- [Self Shadow](https://blog.selfshadow.com/)
- [High-Performance Graphics](https://highperformancegraphics.org/)
- [Havok Presentations & Sessions](https://www.havok.com/presentations-and-sessions/)

향후 조사 범위를 2024~2026년의 발표로 확장하여 물리, NPR, 절차적 애니메이션, 게임플레이 시스템, 엔진 아키텍처로 구분해 연구 문서를 축적한다.

## 10. 결론

가장 먼저 검토할 발표는 Never's End의 3D 스프라이트 렌더링, Smolder의 볼류메트릭 VFX, ARC Raiders의 물리 기반 로코모션이다. 슬라임 데모의 완성이라는 단기 목표에는 Baby Steps의 레벨 디자인과 Game Feel 관련 발표도 중요하다.

여러 게임에서 공통으로 활용할 기술은 PCG, 동적 메시, 절차적 애니메이션, 물리 기반 제어 및 그래프 시뮬레이션이다. GPU Driven Rendering과 가상화 지오메트리 등 규모가 큰 시스템은 실제 프로젝트의 병목과 백엔드 제약을 확인한 이후 도입을 검토한다.

본 문서는 연구 후보를 관리하기 위한 출발점이며, 각 발표의 원문 검증과 BamEngine 구현 현황 확인을 거쳐 개별 기술 명세로 발전시킨다.
