#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "Avatar2DRenderBridge.h"
#include "AvatarSystem.h"
#include "BroadcastOutput.h"
#include "Scene.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace Engine;
	using namespace Engine::Avatar;

	bool Expect(bool condition, std::string_view description)
	{
		if (!condition)
		{
			std::cerr << "[Avatar2DRenderBroadcastCheck] FAIL: " << description << '\n';
			return false;
		}
		std::cout << "[Avatar2DRenderBroadcastCheck] PASS: " << description << '\n';
		return true;
	}

	Avatar2DModelAsset MakeSample2DAsset()
	{
		Avatar2DModelAsset asset{};
		asset.name = "BroadcastSample2D";
		asset.parameters = { { "ParamMouthOpenY", 0.0f, 1.0f, 0.0f } };

		Avatar2DPartDesc face{};
		face.id = "Face";
		face.texturePath = "Engine://Texture/DefaultWhite.png";
		face.drawOrder = 10;
		face.opacity = 1.0f;
		face.baseVertices = { vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f) };
		face.uvs = { vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(0.0f, 1.0f) };
		face.indices = { 0u, 1u, 2u };

		Avatar2DPartDesc mouth = face;
		mouth.id = "Mouth";
		mouth.drawOrder = 20;
		mouth.opacity = 0.8f;
		mouth.paramKeyforms["ParamMouthOpenY"] = {
			{ 0.0f, { vec2(0.0f), vec2(0.0f), vec2(0.0f) } },
			{ 1.0f, { vec2(0.0f, -0.5f), vec2(0.0f, -0.5f), vec2(0.0f, 0.0f) } }
		};

		Avatar2DPartDesc hidden = face;
		hidden.id = "Hidden";
		hidden.drawOrder = 30;
		hidden.visible = false;

		asset.parts = { mouth, hidden, face };
		return asset;
	}
}

int main()
{
	bool ok = true;

	// 1. BuildAvatar2DDrawCommands: drawOrder Z 오프셋, 스케일/월드 변환, 투명도, TriangleList 정점 변환
	{
		const Avatar2DModelAsset asset = MakeSample2DAsset();
		Avatar2DRuntime rt;
		std::string err;
		ok &= Expect(rt.LoadAsset(asset, err), "Avatar2DRuntime loads sample asset");
		ok &= Expect(rt.SetParameter("ParamMouthOpenY", 1.0f), "SetParameter updates ParamMouthOpenY");

		std::vector<Avatar2DEvaluatedPart> parts;
		rt.Evaluate(parts);
		ok &= Expect(parts.size() == 2u, "Evaluate outputs 2 visible parts (hidden culled)");

		std::vector<DynamicGeometryDrawCommand> cmds;
		const mat4 world = glm::translate(mat4(1.0f), vec3(10.0f, 5.0f, 0.0f));
		BuildAvatar2DDrawCommands(parts, world, 2.0f, vec4(1.0f, 0.9f, 0.8f, 0.5f), nullptr, nullptr, 77u, cmds, 0.002f);

		ok &= Expect(cmds.size() == 2u, "BuildAvatar2DDrawCommands generates 2 draw commands");
		ok &= Expect(cmds[0].topology == ETopology::TriangleList && cmds[0].positions.size() == 3u && cmds[0].pickingId == 77u,
			"Face draw command uses TriangleList with 3 vertices and pickingId");
		// Mouth(index 1): base(0,0) + keyform(0,-0.5) = (0,-0.5), * scale 2 = (0,-1), + world(10,5,0) = (10, 4, -0.002)
		ok &= Expect(glm::length(cmds[1].positions[0].position - vec3(10.0f, 4.0f, -0.002f)) < 1.0e-4f,
			"Mouth vertex reflects keyform + scale + world transform + drawOrder Z offset");
		ok &= Expect(std::abs(cmds[1].color.a - 0.4f) < 1.0e-5f,
			"Draw command alpha multiplies tint alpha by part opacity (0.5 * 0.8 = 0.4)");
	}

	// 2. ECS Avatar2DComponent + AvatarSystem::OnLateUpdate 수명 및 자동 회수 검증
	{
		const std::filesystem::path tmpAsset = std::filesystem::temp_directory_path() / "bamengine_ecs_avatar2d.bamavatar2d.json";
		std::string err;
		ok &= Expect(MakeSample2DAsset().SaveToFile(tmpAsset.string(), err), "Sample .bamavatar2d.json written to temp");

		SceneCreateDesc sDesc{};
		sDesc.name = L"Avatar2DEcsScene";
		Scene* scene = Scene::Create(&sDesc);
		scene->SetActive(true);

		auto& reg = scene->GetRegistry();
		const entt::entity e = scene->CreateEntity().GetEntityHandle();
		reg.emplace<WorldTransformComponent>(e);
		auto& av2d = reg.emplace<Avatar2DComponent>(e);
		av2d.assetPath = tmpAsset.string();
		av2d.parameterOverrides["ParamMouthOpenY"] = 0.5f;

		AvatarSystem* system = AvatarSystem::Create();
		std::vector<Scene*> scenes = { scene };
		system->OnLateUpdate(reg, scenes, 1.0f / 60.0f);

		ok &= Expect(av2d.runtimeLoaded && av2d.runtimeVisibleParts == 2u,
			"AvatarSystem loads .bamavatar2d.json and evaluates 2 visible parts");

		av2d.Enabled = false;
		system->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
		ok &= Expect(!av2d.runtimeLoaded && av2d.runtimeVisibleParts == 0u,
			"Disabling Avatar2DComponent cleans up runtime state cleanly");

		system->Release();
		scene->Release();
		std::error_code rmEc;
		std::filesystem::remove(tmpAsset, rmEc);
	}

	// 3. IBroadcastOutput 경계 (WindowCapture 정상 동작 + Spout2 비활성 진단 메시지)
	{
		std::string err;
		BroadcastOutputDesc winDesc{};
		winDesc.backend = EBroadcastBackend::WindowCapture;
		winDesc.width = 1920u;
		winDesc.height = 1080u;
		winDesc.transparentAlpha = true;
		auto winOut = CreateBroadcastOutput(winDesc, err);
		ok &= Expect(winOut != nullptr && winOut->GetBackendName() == "WindowCapture",
			"WindowBroadcastOutput initializes cleanly");
		ok &= Expect(winOut && winOut->SubmitFrame(nullptr, 1u, 0.016) && winOut->GetStats().framesSubmitted == 1u,
			"WindowBroadcastOutput tracks submitted frame count");
		if (winOut) winOut->Shutdown();
		ok &= Expect(winOut && !winOut->GetStats().active, "WindowBroadcastOutput shuts down cleanly");

		if (!Spout2BroadcastOutput::IsBackendAvailable())
		{
			BroadcastOutputDesc spoutDesc{};
			spoutDesc.backend = EBroadcastBackend::Spout2DX12;
			spoutDesc.senderName = "BamEngineAvatar";
			auto spoutOut = CreateBroadcastOutput(spoutDesc, err);
			ok &= Expect(!spoutOut && err.find("BAMENGINE_ENABLE_SPOUT2") != std::string::npos,
				"Disabled Spout2 backend returns actionable CMake option diagnostic");
		}
	}

	return ok ? 0 : 1;
}
