# BamEngine 2계층 온톨로지 및 코드 탐색 가이드

`BamEngine`은 핵심 C++ 코드 1,400+ 파일과 문서 230+ 개 규모이므로, 모든 함수를 단일 JSON 그래프로 묶는 도구 대신 **2계층 구조 + 컴파일러 심볼 인덱스(`clangd`)** 조합으로 탐색 시간과 정확도를 확보한다.

---

## 1. 구성 요소

| 계층 | 위치 | Git 관리 | 역할 |
| --- | --- | --- | --- |
| **1층: 도메인 온톨로지** | [domain_ontology.json](domain_ontology.json) | 포함 | 5개 계층과 25개 도메인 개념의 표준 용어(`aliases`), 진입 파일(`entry_files`), 계약 문서(`docs`), 의존 관계(`relations`), 핵심 제약(`invariants`) 정의 |
| **2층: 코드 구조 인덱스** | [bam_ontology.py](../../Tools/Ontology/bam_ontology.py) → `.bam/ontology.db` | 스크립트 포함 / DB 제외(`.gitignore`) | Python 표준 라이브러리(`sqlite3`, `re`, `json`)만으로 C++/HLSL/Docs의 파일·심볼·리플렉션 태그·`#include`·상속 관계를 로컬 SQLite에 고속 인덱싱 |
| **3층(정밀 보완): `clangd`** | `out/build/x64-ninja-debug/compile_commands.json` | 빌드 산출물(제외) | 매크로·템플릿·오버로드가 얽힌 컴파일러 수준의 정확한 정의/참조/호출 계층 추적 |

---

## 2. 빠른 시작 (CLI 사용법)

외부 Python 패키지 설치 없이 기본 `python`(3.12+)으로 바로 실행한다.

### 2.1 온톨로지 경로 무결성 검증 (읽기 전용)
```powershell
python Tools/Ontology/bam_ontology.py validate
```
- `domain_ontology.json`의 모든 `code_roots`, `entry_files`, `docs`, `relations`가 실제 저장소와 일치하는지 검사한다.
- `Engine/Source/`나 `Editor/Source/`에 새로 추가되었는데 온톨로지에 매핑되지 않은 서브시스템 폴더가 있으면 경고(`WARN`)를 출력한다.

### 2.2 로컬 SQLite 인덱스 빌드 및 자동 증분 갱신
```powershell
# 최초 전체 빌드 (.bam/ontology.db 생성)
python Tools/Ontology/bam_ontology.py build

# 수동 증분 갱신 (필요할 때만)
python Tools/Ontology/bam_ontology.py update

# 인덱스 통계 확인
python Tools/Ontology/bam_ontology.py stats
```
- **자동 증분 갱신(Lazy Auto-Update)**: `query`, `concept`, `deps`, `path`, `stats`를 실행하면 `.bam/ontology.db`가 없을 때 자동으로 `build`하고, 마지막 점검 후 3초가 지났거나 `domain_ontology.json`이 바뀌었으면 변경된 파일만 자동 `update`한 뒤 조회한다.
- **엄격한 읽기 전용 조회**: 디스크를 전혀 쓰지 않고 기존 DB만 조회해야 할 때는 `--no-auto-update` 플래그를 붙인다(예: `python -B Tools/Ontology/bam_ontology.py --no-auto-update query "렌더 패스"`).
- **CMake 빌드 전 동작(Pre-Build)을 쓰지 않는 이유**: 검색 인덱스 갱신을 C++ 빌드 그래프에 결합하면 SQLite 잠금·CI/Emscripten 빌드 간섭과 타이밍 불일치(문서만 수정하거나 빌드 전 탐색할 때 미갱신)가 생기므로, 조회 시 자동 증분 갱신으로 빌드와 분리 유지한다.

### 2.3 개념·문서·심볼 통합 검색 (`query`)
```powershell
# 한글/영문 키워드로 도메인 개념 + 계약 문서 + 진입 파일 + 심볼 한 번에 조회
python Tools/Ontology/bam_ontology.py query "렌더 패스"
python Tools/Ontology/bam_ontology.py query "Scene 직렬화"
python Tools/Ontology/bam_ontology.py query "단축키 ShortcutManager"
python Tools/Ontology/bam_ontology.py query "TransformComponent"

# 계층 또는 개념 범위로 좁히기 / AI·자동화용 JSON 출력
python Tools/Ontology/bam_ontology.py query "ImGui 패널" --layer editor --limit 15
python Tools/Ontology/bam_ontology.py query "ShaderBinding" --json
```

### 2.4 단일 도메인 카드·의존성·경로 추적
```powershell
# 특정 도메인 개념의 진입 파일·문서·규칙·핵심 컴포넌트/시스템/패널 목록 조회
python Tools/Ontology/bam_ontology.py concept render_graph

# 파일 또는 심볼의 정방향/역방향 #include 및 상속 관계 조회
python Tools/Ontology/bam_ontology.py deps Renderer.h
python Tools/Ontology/bam_ontology.py deps TransformComponent --direction in

# 두 도메인 개념(또는 두 파일) 사이의 최단 의존 경로 조회
python Tools/Ontology/bam_ontology.py path editor_imgui_panels rhi_backends
python Tools/Ontology/bam_ontology.py path Scene.h TransformComponent.h
```

---

## 3. 탐색 도구 선택 기준

| 질문 유형 | 권장 도구 |
| --- | --- |
| "이 기능을 수정하려면 어느 모듈·문서·진입 헤더부터 봐야 하는가?" | `bam_ontology.py query` / `concept` |
| "이 헤더를 수정하면 어느 서브시스템들이 영향을 받는가?" | `bam_ontology.py deps <헤더>` |
| "특정 문자열·에러 메시지·로캘 키가 쓰인 정확한 줄 찾기" | `rg -n "<패턴>" <좁혀진 경로>` |
| "템플릿·매크로·오버로드·가상 함수 호출부를 컴파일러 수준으로 추적" | `clangd` (아래 4절) |

---

## 4. `compile_commands.json` 기반 `clangd` 연동 가이드

`bam_ontology.py`는 정규식 기반이므로 빠르고 가볍지만, C++ 전처리기 매크로·템플릿 특수화·함수 오버로드는 해석하지 않는다. 컴파일러 수준의 정밀한 참조·호출 추적은 이미 준비된 `compile_commands.json`과 `clangd`로 보완한다.

### 4.1 현재 저장소에서 확인된 사전 자산
1. **컴파일 데이터베이스**: `CMakePresets.json`의 `windows-ninja-base`에 `CMAKE_EXPORT_COMPILE_COMMANDS: ON`이 활성화되어 있어 Ninja 프리셋 구성 시 아래 파일이 생성된다.
   - `out/build/x64-ninja-debug/compile_commands.json`
   - `out/build/x64-ninja-release/compile_commands.json`
   *(주의: Visual Studio 제너레이터 프리셋 `x64-debug`는 CMake 특성상 `compile_commands.json`을 생성하지 않으므로, 최신 컴파일 DB가 필요하면 `x64-ninja-debug` 프리셋으로 configure를 한 번 실행한다.)*
2. **설치된 `clangd.exe` 경로** (로컬 환경 실측 기준):
   - **권장 — Visual Studio 18 LLVM (`clangd 22.1.3`)**: `C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clangd.exe`
   - 참고 — 저장소 내장 LLVM (`clangd 20.1.8`): `Projects/Reflection/dependencies/llvm-20.1.8/bin/clangd.exe` *(Visual Studio 18의 MSVC 14.52 STL 헤더는 기본적으로 Clang 22 이상을 요구해 `STL1000` 오류가 발생하므로, IDE/LSP 용도로는 VS 18 내장 `clangd 22.1.3` 사용을 권장한다.)*

### 4.2 저장소 루트 `.clangd` 설정 예시
저장소 루트에 `.clangd` 파일을 두고 `compile_commands.json` 위치, C++20 표준, 불필요한 외부 폴더 인덱싱 제외를 지정하면 메모리와 초기 인덱싱 시간을 크게 줄일 수 있다.

```yaml
CompileFlags:
  CompilationDatabase: out/build/x64-ninja-debug
  Add:
    - /std:c++20
  Remove:
    - /Yc*
    - /Yu*
    - /Fp*

Index:
  Background: Build
  StandardLibrary: Yes

---
If:
  PathMatch:
    - ThirdParty/.*
    - vcpkg/.*
    - out/.*
    - Engine/Generated/.*
Index:
  Background: Skip
```

> **참고**:
> - `Add: [/std:c++20]`: `CMakeLists.txt`(`CMAKE_CXX_STANDARD 20`)와 맞추어 헤더 단독 추론 시 `-std=c++14`로 떨어지는 현상을 막는다.
> - `Remove: [/Yc*, /Yu*, /Fp*]`: Ninja/MSVC가 생성한 PCH 바이너리 플래그로 인한 파싱 오류를 완화한다.
> - 부득이하게 `llvm-20.1.8`을 써야 한다면 `Add`에 `-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH`를 추가한다.

### 4.3 IDE(VS Code / Cursor / Antigravity) `clangd` 설정 예시
`.vscode/settings.json` 또는 사용자 설정에 아래 항목을 지정한다. (`ms-vscode.cpptools`의 IntelliSense와 동시 활성화하면 중복 인덱싱이 일어나므로, `clangd`를 쓸 때는 C/C++ 확장의 IntelliSense를 `disabled`로 두는 것을 권장한다.)

```json
{
  "clangd.path": "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clangd.exe",
  "clangd.arguments": [
    "--compile-commands-dir=${workspaceFolder}/out/build/x64-ninja-debug",
    "--background-index",
    "--pch-storage=memory",
    "--header-insertion=never",
    "--clang-tidy=false",
    "-j=6"
  ],
  "C_Cpp.intelliSenseEngine": "disabled"
}
```

### 4.4 `clangd` 동작 확인 명령 (사용자 실행)
설정이 정상적으로 헤더와 매크로를 해석하는지 단일 파일로 빠르게 점검할 수 있다.
```powershell
& "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clangd.exe" `
  --compile-commands-dir=out/build/x64-ninja-debug `
  --check=Engine/Source/World/Transform/Public/TransformComponent.h
```
- `.clangd`에 `/std:c++20`을 적용한 상태에서 `STL1000`·`file not found` 오류가 사라지면 정상 연동된 것이다. (참고: `tweak: SpecialMembers ==> FAIL` 로그는 `REFLECT_BODY()` 매크로에 대한 리팩터링 제안 체크 실패일 뿐, 심볼 정의/참조/호출 계층 인덱싱에는 영향을 주지 않는다.)

---

## 5. 유지보수 규칙

- **새 서브시스템/핵심 개념이 추가될 때**: `Docs/Ontology/domain_ontology.json`에 항목을 추가하거나 기존 개념의 `code_roots`·`entry_files`·`docs`를 갱신한다.
- **파일을 이동·삭제했을 때**: `python Tools/Ontology/bam_ontology.py validate`로 깨진 경로가 없는지 확인하고, `python Tools/Ontology/bam_ontology.py update`로 로컬 DB를 갱신한다.
- **권장 갱신 주기**: 일반 조회 명령이 자동으로 증분 갱신을 수행하므로 수동 실행 부담이 없다. 대량 파일 이동·삭제 직후에만 `validate`로 깨진 경로 여부를 한 번 점검한다.
