// 렌더러 없이 게임 프로젝트 모듈과 코스 씬을 올리고, Slime 시연 기록(CSV)을 가상 입력으로 재생한다.
// 강화학습 환경(docs SlimeRLPlan.md 9.3의 3번)이 에디터 PIE와 같은 규칙으로 도는지 확인하는 수동 검사다. CTest에는 넣지 않는다.
//
// 사용: SlimeHeadlessCheck <프로젝트 루트> <모듈 dll> <씬 파일> <시연 csv> [엔진 리소스 폴더]
// 반환 코드(실패한 단계): 2 인자, 3 매니저 생성, 4 모듈 로드, 5 씬 로드, 6 플레이어 없음, 7 시연 파일, 8 재생 중 물리 값이 유한하지 않음
// 0은 재생을 끝까지 마쳤다는 뜻이다. 오차 수치는 합격 여부가 아니라 참고용이다(접촉이 많은 물리는 작은 차이가 커진다).
#include "AsyncResourceLoader.h"
#include "BuiltInPrimitiveMeshes.h"
#include "CameraComponent.h"
#include "CameraSystem.h"
#include "InputManager.h"
#include "ModuleManager.h"
#include "NameComponent.h"
#include "PhysicsSystem.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "RigidBodyComponent.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SpringArmComponent.h"
#include "SpringArmSystem.h"
#include "SystemManager.h"
#include "TransformComponent.h"
#include "TransformSystem.h"

#include <SDL3/SDL.h>
#include <archive/JsonArchive.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Engine;

namespace
{
    // SlimeDemoSystem이 저장하는 키 비트 순서와 같아야 한다.
    constexpr std::array<EKeyCode, 12> kKeys{ EKeyCode::W, EKeyCode::A, EKeyCode::S, EKeyCode::D, EKeyCode::LCtrl, EKeyCode::LShift,
        EKeyCode::V, EKeyCode::Space, EKeyCode::G, EKeyCode::C, EKeyCode::X, EKeyCode::Q };

    struct Step
    {
        uint32 Keys = 0;
        uint32 Mouse = 0;
        bool Gameplay = false;
        bool Capture = false;
        f32 Dx = 0, Dy = 0, Scroll = 0, Yaw = 0, Pitch = 0, ArmLength = 0;
        vec3 Pos{ 0.0f };
    };

    std::vector<std::string> Split(const std::string& line)
    {
        std::vector<std::string> out;
        std::size_t begin = 0;
        while (true)
        {
            const auto comma = line.find(',', begin);
            out.push_back(line.substr(begin, comma == std::string::npos ? std::string::npos : comma - begin));
            if (comma == std::string::npos) break;
            begin = comma + 1;
        }
        return out;
    }

    bool LoadDemo(const std::filesystem::path& path, std::vector<Step>& steps, f32& dt)
    {
        std::ifstream in(path);
        if (!in) return false;
        std::string line;
        while (std::getline(in, line))
        {
            if (line.empty()) continue;
            if (line.rfind("# SlimeDemo v1 dt=", 0) == 0) { dt = std::strtof(line.c_str() + 18, nullptr); continue; }
            if (line[0] == '#' || line.rfind("step,", 0) == 0) continue;
            const auto cols = Split(line);
            if (cols.size() < 17) return false;
            const auto num = [&cols](std::size_t i) { return std::strtof(cols[i].c_str(), nullptr); };
            Step s;
            s.Keys = static_cast<uint32>(std::strtoul(cols[1].c_str(), nullptr, 10));
            s.Mouse = static_cast<uint32>(std::strtoul(cols[2].c_str(), nullptr, 10));
            s.Gameplay = cols[3] == "1";
            s.Capture = cols[4] == "1";
            s.Dx = num(5); s.Dy = num(6); s.Scroll = num(7);
            s.Yaw = num(8); s.Pitch = num(9); s.ArmLength = num(10);
            s.Pos = vec3(num(11), num(12), num(13));
            steps.push_back(s);
        }
        return !steps.empty() && dt > 0.0f;
    }

    // 에디터와 같은 규칙으로 플레이어(Slime_Player)와 주 카메라 스프링 암을 찾는다.
    // 엔티티 생성으로 컴포넌트 저장소가 바뀔 수 있어 포인터를 들고 있지 않고 엔티티로 다시 찾는다.
    entt::entity FindPlayer(Scene& scene)
    {
        auto view = scene.GetRegistry().view<NameComponent, TransformComponent, RigidBodyComponent>();
        for (auto entity : view)
            if (view.get<NameComponent>(entity).name == L"Slime_Player") return entity;
        return entt::null;
    }

    entt::entity FindArm(Scene& scene)
    {
        auto view = scene.GetRegistry().view<CameraComponent, SpringArmComponent>();
        for (auto entity : view)
            if (view.get<CameraComponent>(entity).IsMainCamera) return entity;
        return entt::null;
    }
}

int main(int argc, char** argv)
{
    if (argc < 5)
    {
        std::fprintf(stderr, "usage: SlimeHeadlessCheck <project root> <module dll> <scene file> <demo csv> [engine resource dir]\n");
        return 2;
    }
    const std::filesystem::path projectRoot = std::filesystem::absolute(argv[1]);
    const std::filesystem::path moduleDll = std::filesystem::absolute(argv[2]);
    const std::filesystem::path sceneFile = std::filesystem::absolute(argv[3]);
    const std::filesystem::path demoFile = std::filesystem::absolute(argv[4]);

    PlatformPath::SetProjectRoot(projectRoot);
    PlatformPath::SetProjectAssetRoot(projectRoot / "Assets");
    if (argc >= 6) PlatformPath::SetEngineResourceRoot(std::filesystem::absolute(argv[5]));

    // 렌더러, RHI, 창은 만들지 않는다(Runtime::Initialize의 앞 묶음에서 렌더러 의존이 없는 것만).
    if (!SDL_Init(SDL_INIT_EVENTS)) return 3;
    if (!ReflectionRegistry::Create() || !ModuleManager::Create() || !InputManager::Create() || !ResourceManager::Create() ||
        !AsyncResourceLoader::Create() || !SceneManager::Create() || !SystemManager::Create())
    {
        std::fprintf(stderr, "SlimeHeadlessCheck: manager creation failed\n");
        return 3;
    }
    RegisterBuiltInPrimitiveMeshes(ResourceManager::Get());

    // 에디터·클라이언트와 같은 순서(엔진 시스템 먼저, 게임 모듈 시스템은 모듈 로드 시 뒤에 추가된다).
    auto& systems = SystemManager::Get();
    if (!systems.AddSystem<TransformSystem>() || !systems.AddSystem<SpringArmSystem>() || !systems.AddSystem<CameraSystem>() ||
        !systems.AddSystem<PhysicsSystem>())
        return 3;
    systems.InitializeSystems();

    const EResult moduleResult = ModuleManager::Get().LoadModule(L"ProjectSlimeModule", moduleDll);
    if (IsFailure(moduleResult))
    {
        std::fprintf(stderr, "SlimeHeadlessCheck: module load failed (%s)\n", moduleDll.string().c_str());
        return 4;
    }

    archive::JsonArchive ar;
    if (IsFailure(SceneManager::Get().LoadScene(ar, sceneFile.wstring())))
    {
        std::fprintf(stderr, "SlimeHeadlessCheck: scene load failed (%s)\n", sceneFile.string().c_str());
        return 5;
    }
    auto activeScenes = SceneManager::Get().GetActiveScenes();
    Scene* scene = activeScenes.empty() ? nullptr : activeScenes.front();
    const entt::entity player = scene ? FindPlayer(*scene) : entt::null;
    const entt::entity armEntity = scene ? FindArm(*scene) : entt::null;
    if (player == entt::null)
    {
        std::fprintf(stderr, "SlimeHeadlessCheck: no entity named Slime_Player with a rigid body\n");
        return 6;
    }
    std::printf("loaded: scenes=%zu, spring arm=%s\n", activeScenes.size(), armEntity != entt::null ? "yes" : "NO (camera-relative movement will use stale yaw)");

    std::vector<Step> steps;
    f32 dt = 0.0f;
    if (!LoadDemo(demoFile, steps, dt))
    {
        std::fprintf(stderr, "SlimeHeadlessCheck: demo file unreadable or empty (%s)\n", demoFile.string().c_str());
        return 7;
    }

    entt::registry globalRegistry;
    auto& input = InputManager::Get();
    input.SetVirtualInputEnabled(true);

    double sumError = 0.0;
    f32 maxError = 0.0f;
    std::size_t firstBad = static_cast<std::size_t>(-1);
    int result = 0;
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        const Step& s = steps[i];
        const vec3 position = scene->GetRegistry().get<TransformComponent>(player).position;
        const f32 error = glm::length(position - s.Pos);
        if (!std::isfinite(error)) { std::fprintf(stderr, "step %zu: non-finite position\n", i); result = 8; break; }
        maxError = std::max(maxError, error);
        sumError += error;
        if (error >= 0.1f && firstBad == static_cast<std::size_t>(-1)) firstBad = i;
        if (i % 100 == 0) std::printf("step %zu error %.6f m\n", i, error);

        input.SetVirtualGameplayInput(s.Gameplay);
        for (std::size_t k = 0; k < kKeys.size(); ++k) input.SetVirtualKey(kKeys[k], (s.Keys & (1u << k)) != 0);
        input.SetVirtualMouseButton(EMouseButton::Left, (s.Mouse & 1u) != 0);
        input.SetRelativeMouseCapture(EMouseCaptureContext::Gameplay, s.Capture);
        input.AddVirtualMouseDelta(vec2(s.Dx, s.Dy));
        input.AddVirtualMouseScroll(vec2(0.0f, s.Scroll));
        input.Update(dt);
        if (auto* arm = armEntity != entt::null ? scene->GetRegistry().try_get<SpringArmComponent>(armEntity) : nullptr) { arm->Yaw = s.Yaw; arm->Pitch = s.Pitch; arm->TargetArmLength = s.ArmLength; }

        // PIE의 한 프레임과 같은 순서: 프레임 갱신(LateUpdate에서 카메라 변환 계산) 뒤 고정 갱신.
        // shortcut: Update(변형·눈·그림자 같은 시각 갱신)는 호출하지 않는다. 물리와 무관하다고 보고 렌더러 의존 위험을 피한다.
        for (auto* active : activeScenes) if (active) active->UpdateHierarchyFlags();
        systems.LateUpdate(globalRegistry, activeScenes, dt);
        systems.FixedUpdate(globalRegistry, activeScenes, dt);
        if (!activeScenes.empty() && activeScenes.front() != scene)
        {
            std::fprintf(stderr, "step %zu: the active scene changed (scene transition); stopping\n", i);
            break;
        }
    }

    input.SetVirtualGameplayInput(false);
    input.SetVirtualInputEnabled(false);
    std::printf("replay done: %zu steps, max error %.6f m, mean %.6f m, first step >= 0.1 m: %s%zu\n", steps.size(), maxError,
        steps.empty() ? 0.0 : sumError / static_cast<double>(steps.size()), firstBad == static_cast<std::size_t>(-1) ? "none " : "",
        firstBad == static_cast<std::size_t>(-1) ? std::size_t{ 0 } : firstBad);
    const vec3 finalPosition = scene->GetRegistry().get<TransformComponent>(player).position;
    std::printf("final position %.4f %.4f %.4f (recorded last %.4f %.4f %.4f)\n", finalPosition.x, finalPosition.y, finalPosition.z,
        steps.back().Pos.x, steps.back().Pos.y, steps.back().Pos.z);

    ModuleManager::Destroy();
    SystemManager::Destroy();
    SceneManager::Destroy();
    AsyncResourceLoader::Destroy();
    ResourceManager::Destroy();
    InputManager::Destroy();
    ReflectionRegistry::Destroy();
    SDL_Quit();
    return result;
}
