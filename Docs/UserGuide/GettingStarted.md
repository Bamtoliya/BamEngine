# 시작하기 (Quickstart)

[사용자 가이드 목차](README.md) · [English](GettingStarted.en.md) · [v0.1.0-alpha 릴리즈 노트](../ReleaseNotes_v0.1_Alpha.md)

> 기준: `2026-12-23` (`v0.1.0-alpha` Developer Preview). Windows x64 DirectX 12 / Vulkan 1.3 개발 환경을 기준으로 작성되었습니다. 현재 Alpha 배포 준비 문서이며 새로운 릴리즈 태그·배포 성공·전 환경 검증을 보증하지 않습니다.

## 1. 엔진 구성과 기본 제작 흐름

| 구성 | 역할 |
| :--- | :--- |
| **Engine** | EnTT ECS, 다중 `World`, `enkiTS` JobSystem, DX12/Vulkan 1.3 RHI, RenderGraph 2.0, Jolt(3D)/Box2D v3(2D) 물리, 오디오, 애니메이션·타임라인 공통 런타임 |
| **Editor** | 씬·프리팹 제작, Inspector, Shader/Animator/AI 그래프, 타임라인·VFX·파티클·아바타 편집기, PIE, `PluginHost`, 실시간 MCP 브리지, 빌드 및 패키징 |
| **Client** | 에디터 의존성 없이 패키징된 게임을 실행하는 독립 호스트 (`Client.exe`) |
| **GameModule / Plugins** | 게임별 C++ 로직 DLL 및 선택형 멀티모듈 플러그인(`Plugins/*/plugin.json`) |
| **Reflection / Archive** | Clang AST 기반 C++ 메타데이터 코드 생성, JSON/BEVE 직렬화, `BinaryDDC` |

일반 제작 흐름 (약 15분 온보딩):

```text
에디터 실행 → Project Hub (샘플 열기 또는 4종 게임 템플릿 생성) → 에셋 임포트(GLB/PNG/VRM)
→ 씬 배치 & 컴포넌트/프리셋 추가 → 그래프·타임라인 또는 C++ 모듈 작성
→ PIE (F5) 즉시 플레이 검증 → 파일 > 빌드 및 패키징… → 외부 폴더 독립 Client 실행
```

## 2. 바이너리 배포본 빠른 시작 (3분 기동)

개발 환경(Visual Studio, vcpkg, LLVM)이 없는 클린 Windows 10/11 PC에서 바이너리 프리뷰 압축본을 실행할 때의 절차입니다.

1. 압축 파일을 임의의 로컬 폴더(한글·공백 포함 경로 지원)에 해제합니다. 루트에 `LICENSE`와 `THIRD_PARTY_NOTICES.txt`가 함께 위치하는지 확인합니다.
2. `Editor.exe`를 실행하면 **Project Hub**가 열립니다. 샘플 프로젝트를 선택하거나 새 프로젝트를 생성합니다.
3. 에디터 상단 `Play (F5)` 버튼으로 PIE를 실행하고, `도움말 > BamEngine 정보...`에서 버전(`v0.1.0-alpha`)과 라이선스 고지를 확인할 수 있습니다.
4. `파일 > 빌드 및 패키징…`에서 시작 씬과 출력 폴더를 지정해 내보내면, 라이선스 동봉 및 디버그 심볼(`.pdb`)·절대 경로 누수 자동 검사를 거친 독립 실행 패키지가 생성됩니다.

## 3. 소스 빌드 의존성 준비

저장소를 클론하여 직접 빌드할 때는 다음 도구가 필요합니다.

- **필수 빌드 도구**: Windows 10/11 x64, Visual Studio 2026 (MSVC x64 및 Windows SDK), CMake 3.24+, Ninja, Git, Python 3.10+
- **패키지 및 SDK**:
  - `vcpkg` manifest 모드 (`vcpkg.json`: EnTT, SDL3, Dear ImGui + FreeType, Jolt Physics, Box2D v3, enkiTS, Glaze, GLM, Assimp, DirectXTex, LZ4 등 자동 설치)
  - **LLVM/Clang 20.1.8** 개발 라이브러리 및 Clang resource 디렉터리 (`ReflectionGenerator` 빌드용)
  - **Vulkan SDK** 및 내장 **Slang** 컴파일러 (`Tools/Slang/bin/slangc.exe`, DXIL/SPIR-V/WGSL 통합 컴파일)
  - **로컬 FMOD SDK** (저장소 미포함 바이너리 — 아래 표에 맞춰 `ThirdParty/FMOD/lib/x64/`에 배치)

| 빌드 구성 | `ThirdParty/FMOD/lib/x64/` 필수 파일 |
| :--- | :--- |
| **Debug** | `fmodL_vc.lib`, `fmodL.dll` |
| **Release / Shipping** | `fmod_vc.lib`, `fmod.dll` |

*(참고: Qt 하이브리드 에디터 실험은 보류되어 기본 `BAM_ENABLE_QT_EDITOR=OFF`이므로 일반 빌드에 Qt6 설치는 필요하지 않습니다.)*

## 4. 로컬 경로 오버라이드 (`CMakeUserPresets.json` 권장)

`CMakePresets.json`의 기본 Windows 프리셋에는 기준 경로(`I:/vcpkg/scripts/buildsystems/vcpkg.cmake` 등)가 적혀 있습니다. **개인 PC 경로를 `CMakePresets.json`에 직접 수정해 커밋하지 말고**, `.gitignore`에 제외되어 있는 `CMakeUserPresets.json`을 저장소 루트에 만들어 오버라이드하세요.

```json
{
  "version": 3,
  "configurePresets": [
    {
      "name": "local-ninja-debug",
      "inherits": "x64-ninja-debug",
      "cacheVariables": {
        "CMAKE_TOOLCHAIN_FILE": "C:/vcpkg/scripts/buildsystems/vcpkg.cmake"
      }
    }
  ]
}
```

## 5. 빌드 및 테스트 명령

MSVC x64 개발자 환경(`Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64`)이 활성화된 PowerShell에서 저장소 루트 기준으로 실행합니다.

```powershell
cmake --preset x64-ninja-debug
cmake --build --preset x64-ninja-debug --target Editor Client
.\out\build\x64-ninja-debug\bin\Editor.exe
```

단위·통합 CTest 및 릴리즈 정적 감사를 실행하려면:

```powershell
cmake --build --preset x64-ninja-debug
ctest --preset x64-ninja-debug --output-on-failure --no-tests=error
python Tools/Audit/LocalizationAuditor/audit_localization.py --root . --strict
python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py
python Tools/Audit/ReleaseAuditor/audit_release_readiness.py --root .
```

## 6. 관련 문서

- [v0.1.0-alpha 릴리즈 노트 및 Known Issues](../ReleaseNotes_v0.1_Alpha.md)
- [에디터 기본 작업 흐름](EditorWorkflow.md)
- [클라이언트 빌드 및 패키징 가이드](BuildAndPackaging.md) · [패키징 상세 계획](../Build/BuildAndPackagingPlan.md)
- [플러그인 및 MCP 확장 개발 가이드](PluginDevelopment.md)
