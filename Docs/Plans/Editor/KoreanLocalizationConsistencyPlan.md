# BamEngine 한국어 현지화 일관성 개선 계획

작성일: 2026-12-23 · 상태: 용어 검토 및 수정 후보 추출 완료, 원본 변경 전

## 요약

- 원본 CSV 68개 (엔진 1개, 에디터 67개), 데이터 5,944행 (엔진 2,438, 에디터 3,506).
- 동일 영문(대소문자/공백 정규화)에 서로 다른 한국어를 가진 그룹 159개. 동음이의어와 문맥상 정당한 차이 포함.
- [상세 검토 CSV](KoreanLocalizationAudit.csv) 830행. 137행에 수정 제안, 나머지는 문맥 확인. 원본 CSV 및 생성 JSON은 아직 변경하지 않았다.

## 표준 용어 제안

| 영문 | 권장 표기 | 혼용/검토 대상 | 실제 비권장 표기 매칭 건수 |
|---|---|---|---:|
| Editor | 에디터 | 편집기 | 21 |
| Material | 머티리얼 | 매터리얼, 마테리얼, 머테리얼, 재질 | 13 |
| Mesh | 메시 | 메쉬 | 5 |
| Asset | 에셋 | 애셋, 어셋, 자산 | 1 |
| Shader | 셰이더 | 쉐이더, 쉐더, 셰더 | 0 |
| Texture | 텍스처 | 텍스쳐, 텍스춰 | 0 |
| Scene | 씬 | 장면 | 0 |
| Inspector | 인스펙터 | 검사기 | 0 |
| Normal | 법선 | 노멀, 노말 | 5 |
| Vertex | 정점 | 버텍스 | 2 |
| Target | 타깃 | 타겟 | 6 |
| Terrain | 지형 | 터레인 | 1 |
| Grid | 그리드 | 격자 | 7 |
| Keyframe | 키프레임 | 키 프레임 | 1 |
| Post Process | 후처리 | 포스트 프로세스, 포스트프로세스 | 1 |
| Shadow | 그림자 | 섀도우, 쉐도우, 샤도우 | 1 |
| Preview | 미리보기 | 프리뷰 | 21 |
| Fullscreen | 전체 화면 | 전체화면 | 1 |
| Refresh | 새로 고침 | 새로고침 | 5 |
| Metallic | 금속성 | 메탈릭, Metallic | 2 |
| Roughness | 거칠기 | 러프니스, Roughness | 1 |
| Composite VFX | 복합 VFX | 복합 비주얼 이펙트, 합성 비주얼 이펙트 | 2 |
| Collider | 콜라이더 | 충돌체, 충돌기 | 4 |
| Deferred | 디퍼드 | 지연 | 0 |
| Index | 인덱스 | 색인 | 5 |
| Comment | 주석 | 코멘트 | 3 |
| Category | 카테고리 | 분류 | 3 |
| Column | 열 | 컬럼 | 3 |
| Focus | 포커스 | 초점 | 7 |

## 문맥상 예외

- Editor의 제품/패널 명칭은 에디터, Edit 동작은 편집. Material Editor는 머티리얼 에디터. Inspector는 인스펙터.
- UI의 쉽고 짧은 한국어가 우선이지만 엔진 API/컴포넌트 고유 명칭은 보존한다. Terrain과 Landscape를 동일 이름으로 합치지 않는다.
- 렌더 타깃과 일반 대상, 물리/유체 입자와 파티클 효과, 트랜스폼 컴포넌트와 좌표 변환, 라이트와 조명, 오디오 음량과 렌더 볼륨을 구분한다.
- Clear(날씨 맑음 / 삭제 / 연결 해제), Body Type(수체 / 강체), Point(점 / 점광원), Override(보이스 설정 / 재정의)처럼 동일 영문만으로 변경하면 안 되는 사례는 키별 검토한다.
- 텍스트 번호, 경로, 단위(Hz, ms), 포맷 토큰, 줄바꿈, 아이콘, 키, 그룹은 번역할 때 변경하지 않는다.

## 작업 순서

1. 이 계획의 권장 용어 검토 및 확정. 필요 시 도메인별 예외 지정.
2. CSV의 수정 후보를 경로/키로 적용. 문맥 검토 행은 실제 UI 위치와 기능 확인 후 결정. 원문/키/포맷 문자열은 유지.
3. 기존 로컬라이제이션 생성 도구로 English/Korean JSON 재생성; 원본 CSV–JSON의 동일성, 키 누락, 중복 키, 빈 문자열, 포맷 토큰/개수/순서 확인.
4. 에디터에서 한국어/영어 전환, 대표 패널(인스펙터, 컨텐츠 브라우저, 뷰포트, 머티리얼/모델 에디터, 렌더 설정, 애니메이터, 콘솔) 열어 잘림/오역 점검.
5. 확정 용어집을 문서에 유지하고 신규 문자열 추가 시 후보 혼용 표기를 검사한다. 단, 의미가 다른 표현은 예외로만 관리한다.

## 동일 영문 충돌 그룹 전체

| 영문 | 현재 한국어 표기 | CSV 행 수 |
|---|---|---:|
| absolute position | 위치 독립 / 절대 위치 | 2 |
| accumulation type | 퇴적 종류 / 표면 퇴적 종류 | 3 |
| action | 동작 / 명령 | 2 |
| active | 실행 중 / 활성 / 활성화 | 5 |
| additive | 가산 (Additive) / 가산 합성 | 2 |
| albedo | 알베도 / 알베도 (반사색) | 2 |
| all sources | 모든 발생 주체 / 모든 출처 | 2 |
| aspect ratio | 비율 / 종횡비 | 2 |
| asset id index is not ready | 에셋 ID 색인 준비 안 됨 / 에셋 ID 색인이 준비되지 않았습니다 | 2 |
| attack time | 도달 시간 / 어택 시간 | 2 |
| auto | 스켈레톤 자동 검출 / 자동 / 자동 갱신 | 4 |
| back | 뒤로 / 후면 | 2 |
| bindings | 바인딩 / 바인딩 목록 | 2 |
| body type | 강체 종류 / 수체 유형 | 2 |
| bones | 본 / 본 수 | 2 |
| bool | 불리언 / 불리언 (Bool) | 3 |
| bottom | 아래쪽 / 하단 | 3 |
| browse... | 씬 찾아보기... / 찾아보기... / 폴더 찾아보기... | 5 |
| buoyancy | 부력 / 부력 (상승 가속도) | 3 |
| category | 분류 / 카테고리 | 2 |
| cavity | Cavity / 캐비티 | 2 |
| center | 가운데 / 중심 / 중심점 / 중앙 | 6 |
| clear | 맑음 / 연결 해제 / 지우기 | 5 |
| color | 색 / 색상 | 2 |
| column | 세로 컬럼 / 열 | 3 |
| columns | 열 수 / 컬럼 수 | 2 |
| comment | 주석 / 코멘트 | 2 |
| completed | 끝까지 재생 / 실행 완료 / 완료 | 3 |
| composite vfx | 복합 VFX / 복합 비주얼 이펙트 / 합성 비주얼 이펙트 | 3 |
| constant | 상수 / 상수 인자 | 3 |
| continue | 계속 / 계속 진행 | 2 |
| controller path | 애니메이터 컨트롤러 경로 / 컨트롤러 경로 | 2 |
| create | 만들기 / 생성 | 4 |
| crossfade bgm | BGM 크로스페이드 / 배경 음악 크로스페이드 | 2 |
| cube | 큐브 / 큐브 (Cube) | 3 |
| custom | 사용자 정의 / 사용자 지정 / 사용자 추가 / 직접 입력 / 커스텀 | 7 |
| damage | 피해 / 피해량 | 2 |
| dead | 사망 / 사망 상태 | 2 |
| decay time | 감쇠 시간 / 디케이 시간 | 2 |
| diagnostics | 진단 / 진단 결과 | 2 |
| direction | 방출 방향 / 방향 / 전이 방향 | 4 |
| disabled | 비활성화됨 / 사용 안 함 | 2 |
| discard | 무시하고 새 작업 / 버리기 | 2 |
| distortion | 왜곡 / 왜곡 (Distortion) | 2 |
| dock into material editor | 머티리얼 에디터 안으로 도킹 / 머티리얼 에디터로 도킹 | 2 |
| duration | 재생 시간 / 전이 지속 시간 / 전체 재생 시간 / 지속 시간 / 프레임 지속 시간 | 7 |
| enable | 사용 / 활성화 | 2 |
| enabled | 사용 / 활성화 / 활성화됨 | 5 |
| exit | 나가기 / 벗어남 / 에디터 종료 / 종료 | 4 |
| exposure | 노출 / 노출도 | 2 |
| external plugin folders | 외부 플러그인 폴더 / 외부 플러그인 폴더 등록 | 2 |
| failed | 실패 / 실행 실패 | 3 |
| far plane | 원거리 평면 / 원거리 평면 (Far) | 2 |
| float | 실수 / 실수 (Float) | 4 |
| focus target | 대상 포커스 / 타깃 포커스 | 2 |
| fog height | 안개 기준 높이 / 안개 높이 | 2 |
| frames | 기록 프레임 수 / 프레임 목록 | 2 |
| free | 자유 비율 / 자유(수동) | 2 |
| fullscreen | 전체 화면 / 전체화면 | 3 |
| generated hlsl | HLSL 생성 결과 / 생성된 HLSL | 2 |
| greater (>) | 보다 큼 (>) / 큼 (>) | 2 |
| grid | 격자 / 그리드 | 3 |
| inherited | 원본 상속 / 원본에서 상속 | 2 |
| int | 정수 / 정수 (Int) | 3 |
| interactable | 상호작용 / 상호작용 대상 | 2 |
| is active | 활성 상태 / 활성화 | 2 |
| is grounded | 지면 접촉 여부 / 지면 착지 여부 | 2 |
| left | 왼쪽 / 좌측 / 좌측면 | 4 |
| less (<) | 보다 작음 (<) / 작음 (<) | 2 |
| light | 라이트 / 빛 | 4 |
| light type | 빛 타입 / 조명 타입 | 2 |
| liquid surface | 액체 표면 / 액체 표면 (입자 유체) | 2 |
| logic | 논리 / 로직 | 2 |
| loop | 반복 / 반복 재생 | 5 |
| looping | 반복 / 반복 재생 | 2 |
| material ball | 머티리얼 볼 / 머티리얼 볼 (Material Ball) | 2 |
| material slots | 매터리얼 슬롯 / 머티리얼 슬롯 | 2 |
| max | 최대 / 최댓값 | 4 |
| max distance | 최대 감쇠 거리 / 최대 거리 | 2 |
| maximum | 최대 / 최댓값 | 5 |
| mesh | 메쉬 / 메시 | 2 |
| metallic | Metallic / 금속성 / 메탈릭 | 5 |
| minimum | 최소 / 최솟값 | 5 |
| missing | 경로 없음 / 누락 | 2 |
| near plane | 근거리 평면 / 근거리 평면 (Near) | 2 |
| new scene | 새 씬 / 새 씬 만들기 | 2 |
| normal | 노멀 / 법선 | 5 |
| normal texture | 노멀 텍스처 / 법선 텍스처 | 3 |
| off | 꺼짐 / 끄기 | 3 |
| open base material | 기본 머티리얼 열기 / 원본 머티리얼 열기 | 3 |
| order | 순서 / 표시 순서 | 2 |
| other | 기타 / 상대 엔티티 | 2 |
| override | 음성으로 덮어쓰기 / 재정의 | 2 |
| panel lifecycle probe | 패널 수명 진단 / 패널 수명주기 진단 | 2 |
| particle budget | 입자 예산 / 파티클 예산 | 3 |
| plane | 평면 / 평면 (Plane) | 3 |
| play rate | 재생 배속 / 재생 속도 | 2 |
| point | 점 / 점광원 / 포인트 | 3 |
| post process | 포스트 프로세스 / 후처리 | 2 |
| prefab path | 프리팹 경로 / 프리팹 파일 경로 | 2 |
| press any key... | 키 입력 대기 중... / 키를 누르세요... | 2 |
| preview | 미리보기 / 실행 미리보기 | 5 |
| properties | 속성 / 속성 편집 | 5 |
| quad | 사각형 (Quad) / 평면 (Quad) | 2 |
| radius | 반경 / 반지름 / 조명 반경 | 4 |
| recompile all shaders | 모든 셰이더 다시 컴파일 / 셰이더 전체 재컴파일 | 2 |
| recompile shader | 셰이더 다시 컴파일 / 셰이더 재컴파일 | 2 |
| refresh | 새로 고침 / 새로고침 | 2 |
| reset | 복원 / 초기화 | 9 |
| reset all to default | 기본값으로 전체 초기화 / 모두 기본값으로 복원 | 2 |
| reset to default | 기본값으로 복원 / 기본값으로 재설정 / 기본값으로 초기화 | 3 |
| reset to defaults | 기본값 복원 / 기본값으로 복원 | 3 |
| reset view | 보기 초기화 / 뷰 초기화 / 화면 초기화 | 4 |
| retry compile | 다시 컴파일 / 컴파일 다시 시도 | 2 |
| right | 오른쪽 / 우측 | 2 |
| roughness | Roughness / 거칠기 | 5 |
| run | 달리기 / 실행 | 2 |
| save | 저장 / 저장 데이터 | 6 |
| saved: {} | 저장됨: {} / 저장했습니다: {} | 2 |
| scale | 배율 / 스케일 / 스케일 기즈모 / 입자 크기 / 크기 | 8 |
| sharpness | 샤프닝 / 선명도 | 3 |
| size | 직교 크기 / 크기 | 5 |
| sky | 하늘 / 하늘광 | 2 |
| sky light | Sky Light / 스카이 라이트 | 2 |
| source | 소스 / 출처 | 2 |
| spawn composite vfx | 복합 VFX 생성 / 복합 VFX 스폰 | 2 |
| speed | 배속 / 속도 / 재생 배속 | 3 |
| sphere | 구체 / 구체 (Sphere) / 스피어 | 3 |
| spline | 스플라인 / 스플라인 (Spline) | 4 |
| step | 값 간격 / 프레임 스텝 / 한 단계 | 3 |
| stop | 정지 / 중지 | 7 |
| stop bgm | BGM 정지 / 배경 음악 정지 | 2 |
| stopped | 정지 / 정지됨 / 중지됨 | 6 |
| target entity | 관찰 대상 엔티티 / 타깃 엔티티 | 2 |
| target volume | 목표 볼륨 / 목표 음량 | 2 |
| terrain | 지형 / 터레인 | 4 |
| tilemap | 타일맵 / 타일맵 (Tilemap) | 2 |
| tiling | 반복 / 타일링 | 2 |
| timeline | 타임라인 / 타임라인 (Timeline) | 4 |
| toggle | 전환 / 토글 | 2 |
| toggle grid | 그리드 표시 전환 / 그리드 표시 토글 | 3 |
| top | 상단 / 위쪽 | 4 |
| transform | 변환 / 트랜스폼 | 5 |
| type | 종류 / 타입 | 3 |
| ui | UI / 사용자 인터페이스 | 4 |
| unbound | 전역 적용 / 지정 안 됨 | 2 |
| unlit | 비라이팅 / 조명 없음 | 2 |
| unpack prefab | 프리팹 연결 해제 / 프리팹 연결 해제 (Unpack) | 2 |
| unsaved changes | 미저장 변경 / 미저장 변경 있음 / 저장하지 않은 변경 | 3 |
| unsupported type | 지원되지 않는 타입 / 지원하지 않는 자료형 | 2 |
| use scene wind | 씬 바람 사용 / 씬 바람 연동 | 3 |
| validate | 검사 / 유효성 검사 | 2 |
| vertex shader | 버텍스 셰이더 / 정점 셰이더 | 2 |
| volume | 볼륨 / 음량 | 4 |
| vsync | VSync / 수직 동기화 | 2 |
| weather occlusion | 날씨 차폐 / 날씨 차폐(지붕 아래 숨김) | 2 |
| x | X / x / × | 3 |
| yaw | 요 / 요 각도 | 2 |
| yes | 예 / 있음 | 2 |
