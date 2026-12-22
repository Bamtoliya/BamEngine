# ECS UI 편집기 첫 단계

후속 UI 버튼·포인터 상호작용은 [UIInteraction.md](UIInteraction.md)를 따른다.
Z-Index 편집과 그리기·선택 순서는 [UIRenderOrder.md](UIRenderOrder.md)를 따른다.
자동 배치·기본 위젯·마스킹의 구현 순서는 [게임 UI 개발 계획](../../Plans/UI/UIWidgetsAndLayoutPlan.md)을 따른다.

## 프리팹 모드에서 사용

Canvas 또는 RectTransform 루트 프리팹을 프리팹 모드로 열면 UI 뷰에 포커스한다. Canvas 루트는 저장된 캔버스를 사용하고, RectTransform 루트는 편집용 미리보기 캔버스에서 표시한다. 이미지·버튼·텍스트는 프리팹 루트 또는 선택한 자손 아래에 추가한다. 저장은 실제 프리팹 루트의 하위 트리를 대상으로 한다.

프리팹 모드의 새 루트 Canvas 명령은 비활성화한다. 새 UI 프리팹을 만들 때는 씬에서 캔버스를 만들고 프리팹으로 저장한다. 이 경로는 현재 씬을 교체하는 프리팹 모드에 적용된다.

## 새 위젯 만들기

UI 뷰에서 캔버스 또는 부모 UI 요소를 선택하고 **캔버스 → UI 프리셋**을 연다.

1. 가로 행, 세로 컬럼 또는 그리드를 만든 뒤 자식 이미지·버튼·텍스트를 추가한다. 부모의 레이아웃 그룹에서 패딩·간격·정렬을 수정한다. 그리드는 열 수와 셀 크기도 설정한다.
2. 진행률 바나 슬라이더의 범위·값·색을 인스펙터에서 설정한다. 토글의 초기 선택 상태도 인스펙터에서 설정한다. **상호작용**을 켜고 슬라이더를 드래그하거나 토글을 클릭한다.
3. 스크롤 뷰에는 콘텐츠 자식이 한 개 생성된다. 뷰를 선택한 상태에서 새 위젯을 만들면 그 콘텐츠 아래에 추가된다. 콘텐츠의 세로 크기가 뷰보다 크면 오른쪽에 스크롤바가 나타난다. **상호작용**을 켜고 휠, 손잡이 드래그 또는 트랙 클릭으로 이동한다. 스크롤바 표시 여부는 UI 스크롤 컴포넌트에서 편집한다.
4. 사각형으로 자르려면 **클리핑 패널**을, 원형 또는 타원형으로 자르려면 **타원 마스크**를 생성한다. 마스크 아래에 이미지·텍스트·버튼을 두고 마스크 크기와 회전을 조절한다.

### 이미지 마스크 만들기

1. 알파 채널이 있는 PNG를 프로젝트 에셋으로 가져온다. 별 모양이라면 별 바깥의 픽셀을 투명하게 만든다.
2. UI 뷰의 **캔버스 → UI 프리셋 → 이미지 마스크**를 선택한다. 인스펙터의 **마스크 텍스처**에서 PNG를 고른다. 아틀라스 일부를 사용하려면 **마스크 스프라이트**를 지정한다. 둘 다 설정하면 스프라이트를 사용한다.
3. 마스크 아래에 이미지, 텍스트 또는 버튼을 넣고 마스크의 RectTransform을 맞춘다. **상호작용**에서 투명한 영역과 불투명한 영역을 눌러본다.

마스크 소스는 자식의 표시 범위에 사용된다. 반투명한 부분은 자식의 알파에 곱하며 포인터 입력은 결합 알파가 50% 이상일 때만 통과한다. 두 단계의 이미지 마스크를 중첩할 수 있다. 소스가 비어 있거나 해당 형식을 읽을 수 없으면 자식을 가린다. 컴포넌트의 **Enable**을 끄면 해당 마스크를 건너뛴다.

## UI 부모 바꾸기

계층 창에서 UI 엔티티를 같은 Canvas의 다른 UI 행 가운데로 드롭한다. Canvas 행 가운데에 놓거나 우클릭 메뉴에서 **UI 루트로 이동**을 선택하면 그 Canvas 바로 아래로 이동한다. UI 프리팹에서는 이 메뉴가 편집 중인 프리팹 루트를 대상으로 한다.

자유 배치로 옮길 때는 새 부모 기준으로 RectTransform을 다시 계산해 Canvas 기준 위치와 크기를 유지한다. 새 로컬 변환을 회전·스케일로 표현할 수 없는 경우에는 이동을 취소한다. Row·Column·Grid 아래에서는 대상의 배치를 새 그룹이 계산한다. 잘못된 순환, 다른 Canvas, 3D 부모로의 이동은 거부되고 Undo/Redo로 성공한 변경을 복원할 수 있다.

## 사용 흐름

1. 씬을 열거나 만든다.
2. UI View의 `Canvas → New Canvas` 또는 Hierarchy의 `Add UI Canvas`로 Canvas Entity를 만든다.
3. `Canvas → Add Image`로 Image를 추가한다. 선택한 UI 요소가 있으면 그 아래에, 없으면 Canvas 아래에 만든다.
4. Sprite가 없는 Image는 단색 사각형이다. Inspector의 UIImageComponent에서 Sprite·색상·UI용 Material을 지정한다.
5. UI View에서 이미지나 텍스트 상자를 클릭하고 드래그해 이동한다. 네 모서리 핸들로 반대 모서리를 고정한 채 크기를 조절한다.
6. Ctrl + 클릭은 선택 추가·제거, 빈 영역 클릭은 선택 해제다. 이동·크기 조절은 조작 대상 하나에 적용한다.
7. `Snap`에서 Grid 또는 Pixel을 선택한다. Alt를 누르는 동안 스냅을 해제한다.
8. 휠은 마우스 지점을 유지하는 줌, 가운데 버튼은 팬, `Fit` 또는 F는 캔버스 전체 보기다.
9. `Canvas` 메뉴에서 대상과 디자인 해상도를 바꾼다. RT 리사이즈는 다음 Update에서 수행한다.
10. 메뉴 툴바 오른쪽의 `R`·`G`·`B`·`A` 버튼으로 표시할 채널을 각각 켜고 끈다. 선택 상태는 버튼 색상으로 표시한다.
11. `Canvas → Add Text`로 한 줄 텍스트를 만든다. Inspector에서 문구, 선택적 로캘 키, 글꼴 이름, 크기, 색상과 가로·세로 정렬을 설정한다.

메뉴 툴바는 캔버스 → 순서 → 스냅 → 보기 순서다. 다음 줄의 퀵액세스에서 상호작용, 화면에 맞추기(F), 실제 크기(100%) 및 현재 배율을 확인할 수 있다.

인스펙터의 글꼴 목록에서 Windows에 설치된 글꼴을 검색해 선택한다. 선택한 글꼴은 UI 뷰의 캔버스에 바로 표시된다. 시스템 기본값은 맑은 고딕이다.

### 로캘 텍스트 사용

한 언어의 고정 문구는 텍스트에 직접 넣는다. 언어에 맞춰 바꿀 문구는 `Project://Data/Localization`의 프로젝트 카탈로그에 등록한다. 기본 위치는 `Assets/Data/Localization`이다. 프로젝트 설정의 **프로젝트 번역 → 번역 파일 추가**로 CSV 또는 JSON을 가져올 수 있다.

    Group,Key,English,Korean
    Game,Menu.Start,Start game,게임 시작

UI 텍스트의 **번역 사용**을 켜고 로캘 키에 `Game.Menu.Start`를 입력하면 한국어에서는 게임 시작, 영어에서는 Start game을 표시한다. 현재 언어의 번역이 없으면 영어를 조회하고, 키를 찾지 못하면 텍스트 필드의 문구를 사용한다. 번역 사용을 끄면 텍스트를 그대로 표시하고 숨겨진 로캘 키를 보존한다. 새 텍스트는 번역 사용이 꺼진 상태로 시작한다. 이전 씬에서 사용하던 키는 계속 적용된다.

프로젝트 폴더의 카탈로그가 바뀌면 에디터가 다시 읽는다. 설정에서도 직접 다시 읽을 수 있다. 가져온 파일이 잘못되면 이전에 읽은 번역을 유지한다. Windows Client는 내보낸 프로젝트 카탈로그를 시작할 때 읽는다. 대표 챌린지의 재시작 문구는 `Assets/Data/Localization/Game.csv`에 있다.

선택 잠금은 선택 및 드래그 변경을 막는다. Escape는 진행 중인 드래그를 시작 값으로 되돌린다.
View의 안전 영역은 고정 5% 가이드이며 기기별 실제 safe-area 데이터가 아니다.
100%는 ImGui 화면 단위 하나당 캔버스 픽셀 하나다. 고밀도 디스플레이의 물리 픽셀과는 다를 수 있다.

## 데이터와 책임

컴포넌트는 `Engine/Source/UI/Public`에 파일별로 둔다.

- CanvasComponent.h: 디자인 기준 해상도. 첫 단계의 지원 범위는 최상위 ScreenSpace Canvas다.
- RectTransformComponent.h: AnchorMin/Max, AnchoredPosition, SizeDelta, Pivot, Scale과 Rotation.
- UIImageComponent.h: Sprite·Material 참조와 색상. 기본 UIMaterial은 NonPremultiplied 블렌딩을 사용한다.
- UITextComponent.h: 한 줄 문구, 선택적 로캘 키, 글꼴 이름과 크기, 색상과 가로·세로 정렬. 키를 찾지 못하면 문구 값을 사용한다.
- UIRenderOrderComponent.h: Canvas 또는 같은 부모 아래 형제 그룹의 zIndex.

UI 계층은 기존 HierarchyComponent의 부모와 자식 순서를 사용한다.
UI Entity에는 위치 계산을 위해 3D TransformComponent를 추가하지 않는다.
Engine의 UILayout이 실제 사각형과 캔버스 변환을 계산하며, Editor와 UIRenderSystem이 같은 결과를 사용한다.
계산 결과는 임시 UIElementLayout 목록이고 직렬화되는 컴포넌트 저장소에 넣지 않는다.

부모 크기를 P, 앵커를 aMin/aMax, Pivot을 p라고 하면 다음과 같이 계산한다.

```text
size = P * (aMax - aMin) + sizeDelta
anchor = aMin + (aMax - aMin) * p
localPivotPosition = P * (anchor - parentPivot) + anchoredPosition
worldTransform = parentTransform * T(localPivotPosition) * R(rotation) * S(scale)
renderMatrix = worldTransform * S(size) * T(-p)
```

캔버스 원점은 좌상단이고 +Y는 아래다. 정규화된 단위 쿼드를 renderMatrix로 변환한다.
부모의 회전과 비균일/음수 스케일을 반영한다. 영 크기·영 스케일은 그릴 면적이 없고 선택하지 않는다.
해상도는 1~8192의 정수 픽셀이고, 앵커·Pivot·수치와 최종 크기를 검사한다.
Inspector와 드래그 편집은 잘못된 레이아웃을 만들면 기존 값을 유지한다.

## 표시와 렌더링

UIViewportPanel은 카메라 기반 패널 대신 BaseViewportPanel을 사용한다.
표시·입력 변환은 Editor의 CanvasView2D 하나가 담당한다.

```text
screen = viewportOrigin + viewportSize / 2 + (canvasPoint - viewCenter) * zoom
canvasPoint = viewCenter + (screen - viewportOrigin - viewportSize / 2) / zoom
```

Canvas 디자인 해상도와 편집기의 화면 확대율은 독립적이다. 팬·줌으로 씬의 Canvas 설정을 바꾸지 않는다.
그리드는 확대율에 따라 기본 간격의 2배 단위로 표시를 생략하지만 실제 스냅 간격은 유지한다.
이동은 캔버스의 Pivot 좌표에 스냅하고 부모 역변환으로 AnchoredPosition에 반영한다.
크기 조절은 요소 로컬 크기를 스냅한다. 회전·확대한 부모 아래에서는 크기 스냅과 캔버스 격자가 다를 수 있다.
핸들의 표시 크기와 클릭 허용 반경은 확대율과 무관한 화면 단위다.

UIRenderSystem은 같은 Scene의 Canvas를 Z-Index와 ID 순으로 제출한다.
요소는 각 부모의 형제를 Z-Index로 안정 정렬한 깊이 우선 순서로 제출한다.
같은 값일 때는 기존 Hierarchy 자식 순서를 유지하고, 부모와 하위 트리는 한 묶음으로 유지한다.
뒤에 제출된 Image가 앞의 Image 위에 합성된다. 클릭 검사는 같은 목록을 역순으로 탐색한다.
각 UI 패스는 특정 Scene/Canvas로 필터링할 수 있다. 미리보기는 선택한 Canvas만 제출한다.
필터 없는 UI 패스는 활성 씬의 Canvas를 동일한 Engine 코드로 그린다.
첫 단계의 다른 해상도 출력은 기준 해상도를 대상 RT 전체에 매핑한다. CanvasScaler/종횡비 맞춤 정책은 후속 작업이다.

UI 이미지 명령은 Texture와 Material 핸들을 렌더 종료까지 보유한다.
Runtime 종료 시에는 ResourceManager보다 먼저 명령을 정리한다.
UI View의 RT는 불투명한 캔버스 배경을 사용하며 UIMaterial의 알파 합성은 One/InvSrcAlpha로 alpha를 계산한다.
이는 캔버스 RT를 ImGui 이미지로 다시 합성할 때 알파가 중복 적용되는 문제를 피한다.
드래그 편집은 다음 Update에서 적용하므로 새 값으로 렌더 명령을 제출한다.
동시에 Inspector가 값을 변경했으면 이전 드래그 값으로 덮어쓰지 않고 조작을 취소한다.

UI VS는 CPU의 GLM 행렬과 동일하게 행렬×벡터 순서를 사용한다. 상수 데이터는 기존 UIUBO의 112바이트 배치를 유지한다.
HLSL과 GLSL UI 소스에 UV Offset과 같은 행렬 계산을 반영했다. 기존 register/set 배치는 이동하지 않았다.
기존 BINDING_LAYOUT.md의 정책과 현재 RHI 바인딩 배치의 차이는 이번 작업에서 일괄 변경하지 않았다.

## Sprite 2D 기반

월드 Sprite는 영역 픽셀 크기 / Sprite PPU로 크기를 계산하고, Pivot을 반영해 공유 [-1, 1] QuadMesh를 변환한다.
픽셀 크기가 없는 영역은 텍스처 전체를 사용한다. 월드 Sprite의 Pivot은 좌하단 기준이다.
ECS SpriteRenderSystem과 레이 경계 검사는 같은 Sprite::TryGetQuadMatrix 결과를 사용한다.
UI Image는 RectTransform 크기를 사용하므로 Sprite의 PPU가 UI 배치 크기를 바꾸지 않는다.
이번 작업은 Sprite 배칭·반투명 월드 정렬·Sprite 에셋 편집기 전체 구현을 포함하지 않는다.

## 저장과 현재 제한

UI 전용 계층은 3D Transform 없이도 씬에 저장·복원할 수 있도록 계층 검사를 보완했다.
vec2/vec4는 GLM 코덱으로, Sprite 및 MaterialInterface 핸들은 공통 리소스 참조 코덱으로 처리한다.
핸들 코덱은 Null 또는 AssetKey/AssetPath를 저장하고 복원 시 타입을 검사한다. 런타임 핸들 숫자는 저장하지 않는다.
참조가 없으면 보존하고, 참조가 지정되어 있는데 복원하지 못하면 씬 로드가 실패한다.
에디터 시작 시 생성하는 기본 UIMaterial 등은 같은 키로 먼저 로드되어 있어야 한다.
Client의 씬·리소스 로딩과 패스·시스템 등록까지 이 변경만으로 완성된 것은 아니다.

아직 지원하지 않는 기능:

- 캔버스 중첩, WorldSpace UI 및 여러 줄 텍스트.
- 한 줄 텍스트 렌더링은 Windows의 시스템 글꼴을 사용한다. 한글 표시는 해당 OS의 글꼴 설치 상태에 따르며, 문구가 사각형보다 크면 비율을 유지해 축소한다.
- 버튼과 포인터 이벤트는 [UIInteraction.md](UIInteraction.md)를 따른다.
- 다중 요소 동시 변형, 회전 핸들과 정렬 가이드.
- Sprite 투명 픽셀을 제외하는 UI 피킹. 현재 선택은 변환된 사각형 기준이다.
- 임의의 Shader/Material 레이아웃. UIImage에는 기존 UIUBO 및 UI VS/PS 출력 규약에 맞는 Material이 필요하다.

## 검증 상태

UI 생성·이동·크기·해상도와 Inspector 속성의 Undo/Redo 연결 및 그 검증은
[EditorUndoRedo.md](../Editor/EditorUndoRedo.md)를 따른다. 아래 내용은 UI 기반 작업 당시의 검증 기록이다.

구현과 호출부를 정적으로 점검했다. 빌드·테스트 실행과 GPU 검증은 수행하지 않았다.
AGENTS.md에 따라 다음 명령은 사용자가 실행한다.

```powershell
cmake --preset x64-debug -DBAMENGINE_BUILD_REFLECTION_CHECK=ON
cmake --build out/build/x64-debug --config Debug
ctest --test-dir out/build/x64-debug -C Debug -R 'UILayoutCheck|CanvasViewCheck|PickingMathCheck|SceneArchiveCheck|HierarchyEditorCheck' --output-on-failure
```

UILayoutCheck: 고정/스트레치 앵커, Pivot, 부모 회전·스케일, 가시성 상속, 특이 변환, 잘못된 입력과 순환,
UI 전용 계층의 JSON 저장·복원과 자식 순서를 확인한다.
CanvasViewCheck: 좌표 왕복, 마우스 중심 줌, 팬과 확대율에 독립적인 스냅을 확인한다.

수동으로 확인할 항목:

1. Canvas와 단색 Image를 생성하고 Inspector의 RectTransform과 색상이 반영되는지 확인한다.
2. Sprite를 지정해 UV 방향·영역을 확인하고, 투명 Image 두 개의 합성 순서를 확인한다.
3. 12.5%, 100%, 800%에서 이동·픽셀/그리드 스냅을 확인한다. 네 모서리 각각을 조절하고 회전·반전된 부모 및 스트레치 앵커에서도 반대 모서리가 고정되는지 확인한다. Escape와 Undo로 시작 값이 복원되어야 한다.
4. 자식 Image를 다른 부모와 Canvas 바로 아래로 옮기고 위치와 Undo/Redo를 확인한다. 배치 그룹 안팎, 다중 선택, 다른 Canvas로의 드롭 및 프리팹 편집에서도 확인한다.
5. 디자인 해상도·패널 크기 변경, Fit·줌·팬, 씬 교체와 Canvas 선택 변경을 확인한다.
6. 씬을 저장하고 다시 열어 UI 계층과 Sprite/Material 참조가 유지되는지 확인한다.
7. 월드 Sprite의 PPU·영역·Pivot에 따른 크기와 SceneView의 GPU ID/레이 경계 선택이 맞는지 확인한다.
8. 기본 DirectX12와 SDL GPU 각각에서 셰이더·합성 결과 및 검증 레이어 오류를 확인한다.
9. Text에서 한글과 영문을 각각 설정하고 좌·중앙·우 및 위·가운데·아래 정렬을 확인한다. 서로 다른 설치 글꼴을 지정하고 텍스트 상자를 클릭해 이동·리사이즈한다. 로캘 키와 대체 문구를 설정해 언어 변경과 씬 저장·재열기 후에도 표시가 맞는지 본다.
