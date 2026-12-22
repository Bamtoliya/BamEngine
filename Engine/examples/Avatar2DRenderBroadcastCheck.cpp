#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "Avatar2DRenderBridge.h"
#include "AvatarSystem.h"
#include "BroadcastOutput.h"
#include "Scene.h"
#include "WorldTransformComponent.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#endif

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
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

#if defined(_WIN32)
	struct SpoutRxTextureInfo
	{
		uint32 shareHandle = 0u;
		uint32 width = 0u;
		uint32 height = 0u;
		uint32 format = 0u;
		uint32 usage = 0u;
		uint8 description[256] = {};
		uint32 partnerId = 0u;
	};
	static_assert(sizeof(SpoutRxTextureInfo) == 280u);

	bool IsSenderListedInSpoutGlobalMap(const std::string& targetName)
	{
		HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "SpoutSenderNames");
		if (!hMap) return false;
		bool found = false;
		if (const char* buf = static_cast<const char*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0)))
		{
			for (uint32 i = 0u; i < 64u; ++i)
			{
				const char* slot = buf + (static_cast<std::size_t>(i) * 256u);
				if (slot[0] == '\0') break;
				if (std::strncmp(slot, targetName.c_str(), 255u) == 0)
				{
					found = true;
					break;
				}
			}
			UnmapViewOfFile(buf);
		}
		CloseHandle(hMap);
		return found;
	}
#endif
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
		ok &= Expect(glm::length(cmds[1].positions[0].position - vec3(10.0f, 4.0f, -0.002f)) < 1.0e-4f,
			"Mouth vertex reflects keyform + scale + world transform + drawOrder Z offset");
		ok &= Expect(std::abs(cmds[1].color.a - 0.4f) < 1.0e-5f,
			"Draw command alpha multiplies tint alpha by part opacity (0.5 * 0.8 = 0.4)");
	}

	// 2. ECS Avatar2DComponent + .bamavatar2d 단일 확장자 + 폴더 기준 상대 파츠 텍스처 경로 자동 해석 검증
	{
		const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "bamengine_avatar2d_bundle_check";
		std::error_code fsEc;
		std::filesystem::create_directories(tmpDir, fsEc);
		const std::filesystem::path dummyFaceTex = tmpDir / "face.png";
		{
			std::ofstream texOut(dummyFaceTex, std::ios::binary);
			texOut << "PNG";
		}

		Avatar2DModelAsset sample = MakeSample2DAsset();
		sample.parts[0].texturePath = "face.png";
		const std::filesystem::path tmpAsset = tmpDir / "SampleBundle.bamavatar2d";
		std::string err;
		ok &= Expect(sample.SaveToFile(tmpAsset.string(), err), "Sample .bamavatar2d single-extension asset written to temp");

		Avatar2DModelAsset reloaded{};
		ok &= Expect(reloaded.LoadFromFile(tmpAsset.string(), err) && !reloaded.parts.empty() && reloaded.parts[0].texturePath != "face.png",
			"Avatar2DModelAsset loads .bamavatar2d and resolves folder-relative part texture path");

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
			"AvatarSystem loads .bamavatar2d and evaluates 2 visible parts");

		av2d.Enabled = false;
		system->OnLateUpdate(reg, scenes, 1.0f / 60.0f);
		ok &= Expect(!av2d.runtimeLoaded && av2d.runtimeVisibleParts == 0u,
			"Disabling Avatar2DComponent cleans up runtime state cleanly");

		system->Release();
		scene->Release();
		std::filesystem::remove_all(tmpDir, fsEc);
	}

	// 3. 2D 아바타 클리핑 마스크(clippingMaskPartId): 부분 절단 + UV 무게중심 보간 + 중첩 마스크 체인 + 숨김 마스크 컬링 검증
	{
		auto makeQuadPart = [](const std::string& id, const std::string& maskId, int32 order, vec2 minP, vec2 maxP)
		{
			Avatar2DEvaluatedPart p{};
			p.id = id;
			p.texturePath = "tex.png";
			p.clippingMaskPartId = maskId;
			p.drawOrder = order;
			p.opacity = 1.0f;
			p.deformedVertices = { vec2(minP.x, minP.y), vec2(maxP.x, minP.y), vec2(maxP.x, maxP.y), vec2(minP.x, maxP.y) };
			p.uvs = { vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), vec2(1.0f, 1.0f), vec2(0.0f, 1.0f) };
			p.indices = { 0u, 1u, 2u, 0u, 2u, 3u };
			return p;
		};

		// Face: [0, 1] x [0, 1], EyeWhite(Face에 클리핑): [0.5, 1.5] x [0, 1] => 교집합 [0.5, 1.0] x [0, 1]
		// Iris(EyeWhite에 중첩 클리핑): [0.25, 1.25] x [0, 1] => 중첩 교집합 [0.5, 1.0] x [0, 1] (UV x는 0.25..0.75로 보간)
		// Outside(Face에 클리핑): [2.0, 3.0] x [0, 1] => 완전 컬링(드로우 커맨드 생략)
		// OrphanHiddenMask(존재하지 않거나 숨겨진 HiddenMask 참조): 완전 컬링
		const std::vector<Avatar2DEvaluatedPart> parts = {
			makeQuadPart("Face", "", 10, vec2(0.0f, 0.0f), vec2(1.0f, 1.0f)),
			makeQuadPart("EyeWhite", "Face", 20, vec2(0.5f, 0.0f), vec2(1.5f, 1.0f)),
			makeQuadPart("Iris", "EyeWhite", 30, vec2(0.25f, 0.0f), vec2(1.25f, 1.0f)),
			makeQuadPart("Outside", "Face", 40, vec2(2.0f, 0.0f), vec2(3.0f, 1.0f)),
			makeQuadPart("OrphanChild", "HiddenMask", 50, vec2(0.1f, 0.1f), vec2(0.9f, 0.9f))
		};

		std::vector<DynamicGeometryDrawCommand> clippedCmds;
		BuildAvatar2DDrawCommands(parts, mat4(1.0f), 1.0f, vec4(1.0f), nullptr, nullptr, 1u, clippedCmds, 0.001f);

		ok &= Expect(clippedCmds.size() == 3u,
			"2D clipping mask keeps Face/EyeWhite/Iris and culls completely outside & hidden-mask parts");

		if (clippedCmds.size() == 3u)
		{
			const auto& irisCmd = clippedCmds[2];
			f32 minX = 100.0f, maxX = -100.0f, minU = 100.0f, maxU = -100.0f;
			for (std::size_t vi = 0u; vi < irisCmd.positions.size(); ++vi)
			{
				minX = std::min(minX, irisCmd.positions[vi].position.x);
				maxX = std::max(maxX, irisCmd.positions[vi].position.x);
				minU = std::min(minU, irisCmd.attributes[vi].texCoord.x);
				maxU = std::max(maxU, irisCmd.attributes[vi].texCoord.x);
			}
			ok &= Expect(std::abs(minX - 0.5f) < 1.0e-4f && std::abs(maxX - 1.0f) < 1.0e-4f,
				"Chained 2D clipping mask (Iris -> EyeWhite -> Face) clips vertices tightly to [0.5, 1.0]");
			ok &= Expect(std::abs(minU - 0.25f) < 1.0e-4f && std::abs(maxU - 0.75f) < 1.0e-4f,
				"Clipped 2D vertices preserve exact interpolated UV range [0.25, 0.75]");
		}
	}

	// 4. IBroadcastOutput 경계 (WindowCapture + Spout2 DX12 실링크 GPU 공유 핸들 & 공유 메모리 왕복 픽셀 검증)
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
#if defined(_WIN32)
		else
		{
			using Microsoft::WRL::ComPtr;
			ComPtr<IDXGIFactory4> factory;
			ComPtr<IDXGIAdapter1> chosenAdapter;
			ComPtr<ID3D12Device> dev12;

			if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
			{
				for (UINT idx = 0u; ; ++idx)
				{
					ComPtr<IDXGIAdapter1> cand;
					if (factory->EnumAdapters1(idx, &cand) == DXGI_ERROR_NOT_FOUND)
						break;
					DXGI_ADAPTER_DESC1 ad{};
					cand->GetDesc1(&ad);
					if ((ad.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
						continue;
					if (SUCCEEDED(D3D12CreateDevice(cand.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev12))))
					{
						chosenAdapter = cand;
						break;
					}
				}
				if (!dev12)
				{
					ComPtr<IDXGIAdapter> warp;
					if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) &&
						SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev12))))
					{
						warp.As(&chosenAdapter);
					}
				}
			}

			ok &= Expect(dev12 != nullptr && chosenAdapter != nullptr, "DX12 adapter & device created for Spout2 GPU interop check");
			if (dev12 && chosenAdapter)
			{
				D3D12_COMMAND_QUEUE_DESC qDesc{};
				qDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
				ComPtr<ID3D12CommandQueue> queue12;
				ComPtr<ID3D12CommandAllocator> alloc12;
				ComPtr<ID3D12GraphicsCommandList> cmd12;
				ComPtr<ID3D12Fence> fence12;

				ok &= Expect(SUCCEEDED(dev12->CreateCommandQueue(&qDesc, IID_PPV_ARGS(&queue12))) &&
					SUCCEEDED(dev12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc12))) &&
					SUCCEEDED(dev12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc12.Get(), nullptr, IID_PPV_ARGS(&cmd12))) &&
					SUCCEEDED(dev12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence12))),
					"DX12 command queue & list ready");

				constexpr uint32 kW = 64u;
				constexpr uint32 kH = 64u;
				constexpr uint32 kRowPitch = 256u; // D3D12_TEXTURE_DATA_PITCH_ALIGNMENT (64 * 4 = 256)
				std::vector<uint8> uploadBytes(kRowPitch * kH, 0u);
				// (0,0) = 완전 투명 배경 (0, 0, 0, 0), (16, 16) = 아바타 테스트 픽셀 RGBA (64, 192, 255, 220)
				const std::size_t pxOff = 16u * kRowPitch + 16u * 4u;
				uploadBytes[pxOff + 0u] = 64u;
				uploadBytes[pxOff + 1u] = 192u;
				uploadBytes[pxOff + 2u] = 255u;
				uploadBytes[pxOff + 3u] = 220u;

				D3D12_HEAP_PROPERTIES defaultHeap{};
				defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
				D3D12_RESOURCE_DESC texDesc12{};
				texDesc12.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
				texDesc12.Width = kW;
				texDesc12.Height = kH;
				texDesc12.DepthOrArraySize = 1;
				texDesc12.MipLevels = 1;
				texDesc12.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				texDesc12.SampleDesc.Count = 1;

				ComPtr<ID3D12Resource> srcTex12;
				ok &= Expect(SUCCEEDED(dev12->CreateCommittedResource(
					&defaultHeap, D3D12_HEAP_FLAG_NONE, &texDesc12,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&srcTex12))),
					"DX12 source RGBA8 render texture created");

				D3D12_HEAP_PROPERTIES uploadHeap{};
				uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
				D3D12_RESOURCE_DESC bufDesc12{};
				bufDesc12.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				bufDesc12.Width = uploadBytes.size();
				bufDesc12.Height = 1;
				bufDesc12.DepthOrArraySize = 1;
				bufDesc12.MipLevels = 1;
				bufDesc12.SampleDesc.Count = 1;
				bufDesc12.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

				ComPtr<ID3D12Resource> uploadBuf12;
				ok &= Expect(SUCCEEDED(dev12->CreateCommittedResource(
					&uploadHeap, D3D12_HEAP_FLAG_NONE, &bufDesc12,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&uploadBuf12))),
					"DX12 upload buffer created");

				void* mappedUpload = nullptr;
				if (SUCCEEDED(uploadBuf12->Map(0, nullptr, &mappedUpload)) && mappedUpload)
				{
					std::memcpy(mappedUpload, uploadBytes.data(), uploadBytes.size());
					uploadBuf12->Unmap(0, nullptr);
				}

				D3D12_TEXTURE_COPY_LOCATION dstLoc{};
				dstLoc.pResource = srcTex12.Get();
				dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
				dstLoc.SubresourceIndex = 0;

				D3D12_TEXTURE_COPY_LOCATION srcLoc{};
				srcLoc.pResource = uploadBuf12.Get();
				srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
				srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				srcLoc.PlacedFootprint.Footprint.Width = kW;
				srcLoc.PlacedFootprint.Footprint.Height = kH;
				srcLoc.PlacedFootprint.Footprint.Depth = 1;
				srcLoc.PlacedFootprint.Footprint.RowPitch = kRowPitch;

				cmd12->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

				D3D12_RESOURCE_BARRIER toSrv{};
				toSrv.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				toSrv.Transition.pResource = srcTex12.Get();
				toSrv.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
				toSrv.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
				toSrv.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
				cmd12->ResourceBarrier(1, &toSrv);
				cmd12->Close();

				ID3D12CommandList* lists[] = { cmd12.Get() };
				queue12->ExecuteCommandLists(1, lists);
				queue12->Signal(fence12.Get(), 1u);
				if (fence12->GetCompletedValue() < 1u)
				{
					HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
					fence12->SetEventOnCompletion(1u, ev);
					WaitForSingleObject(ev, 5000);
					CloseHandle(ev);
				}

				const std::string senderName = "BamEngineSpoutCheck_" + std::to_string(GetCurrentProcessId());
				BroadcastOutputDesc spoutDesc{};
				spoutDesc.backend = EBroadcastBackend::Spout2DX12;
				spoutDesc.senderName = senderName;
				spoutDesc.width = kW;
				spoutDesc.height = kH;
				spoutDesc.transparentAlpha = true;
				spoutDesc.nativeD3D12Device = dev12.Get();
				spoutDesc.nativeD3D12CommandQueue = queue12.Get();

				Spout2BroadcastOutput spoutSender;
				ok &= Expect(spoutSender.Initialize(spoutDesc, err), "Spout2BroadcastOutput initializes D3D11On12 & Spout2 IPC");
				ok &= Expect(spoutSender.SubmitNativeD3D12Resource(
					srcTex12.Get(), static_cast<uint32>(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE), 1u, 0.016),
					"Spout2BroadcastOutput submits DX12 texture into shared DX11 texture");

				// GPU 큐에 제출된 D3D11On12 CopyResource 완료 대기
				queue12->Signal(fence12.Get(), 2u);
				if (fence12->GetCompletedValue() < 2u)
				{
					HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
					fence12->SetEventOnCompletion(2u, ev);
					WaitForSingleObject(ev, 5000);
					CloseHandle(ev);
				}

				ok &= Expect(IsSenderListedInSpoutGlobalMap(senderName),
					"Sender name registered in global 'SpoutSenderNames' shared memory");

				SpoutRxTextureInfo rxInfo{};
				HANDLE hSenderMap = OpenFileMappingA(FILE_MAP_READ, FALSE, senderName.c_str());
				if (hSenderMap)
				{
					if (const void* view = MapViewOfFile(hSenderMap, FILE_MAP_READ, 0, 0, sizeof(SpoutRxTextureInfo)))
					{
						std::memcpy(&rxInfo, view, sizeof(SpoutRxTextureInfo));
						UnmapViewOfFile(view);
					}
					CloseHandle(hSenderMap);
				}
				ok &= Expect(rxInfo.shareHandle != 0u && rxInfo.width == kW && rxInfo.height == kH &&
					rxInfo.format == static_cast<uint32>(DXGI_FORMAT_R8G8B8A8_UNORM),
					"280-byte Spout2 SharedTextureInfo reports valid DXGI shareHandle, 64x64 size, and RGBA8 format");

				// 독립 OBS 스타일 DX11 수신기 디바이스로 공유 핸들 오픈 후 실제 픽셀/투명 알파 검증
				ComPtr<ID3D11Device> rxDev11;
				ComPtr<ID3D11DeviceContext> rxCtx11;
				D3D_FEATURE_LEVEL rxFl = D3D_FEATURE_LEVEL_11_0;
				const HRESULT hrRx = D3D11CreateDevice(
					chosenAdapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0u,
					nullptr, 0u, D3D11_SDK_VERSION, &rxDev11, &rxFl, &rxCtx11);
				ok &= Expect(SUCCEEDED(hrRx) && rxDev11 != nullptr, "Independent DX11 receiver device created on adapter");

				if (rxDev11 && rxCtx11 && rxInfo.shareHandle != 0u)
				{
					const HANDLE sharedHandle = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(rxInfo.shareHandle));
					ComPtr<ID3D11Texture2D> rxSharedTex;
					ok &= Expect(SUCCEEDED(rxDev11->OpenSharedResource(sharedHandle, IID_PPV_ARGS(&rxSharedTex))) && rxSharedTex != nullptr,
						"Independent DX11 receiver opens Spout2 shared texture handle");

					if (rxSharedTex)
					{
						D3D11_TEXTURE2D_DESC stgDesc{};
						rxSharedTex->GetDesc(&stgDesc);
						stgDesc.Usage = D3D11_USAGE_STAGING;
						stgDesc.BindFlags = 0u;
						stgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
						stgDesc.MiscFlags = 0u;

						ComPtr<ID3D11Texture2D> staging11;
						if (SUCCEEDED(rxDev11->CreateTexture2D(&stgDesc, nullptr, &staging11)) && staging11)
						{
							rxCtx11->CopyResource(staging11.Get(), rxSharedTex.Get());
							D3D11_MAPPED_SUBRESOURCE mapped{};
							if (SUCCEEDED(rxCtx11->Map(staging11.Get(), 0u, D3D11_MAP_READ, 0u, &mapped)))
							{
								const auto* row0 = static_cast<const uint8*>(mapped.pData);
								const auto* row16 = static_cast<const uint8*>(mapped.pData) + 16u * mapped.RowPitch;
								const bool bgTransparent = (row0[0] == 0u && row0[1] == 0u && row0[2] == 0u && row0[3] == 0u);
								const bool avatarMatch = (row16[16u * 4u + 0u] == 64u && row16[16u * 4u + 1u] == 192u &&
									row16[16u * 4u + 2u] == 255u && row16[16u * 4u + 3u] == 220u);
								rxCtx11->Unmap(staging11.Get(), 0u);

								ok &= Expect(bgTransparent && avatarMatch,
									"Spout2 DX12 -> D3D11On12 -> Independent DX11 Receiver preserves exact RGBA texels & transparent alpha");
							}
						}
					}
				}

				spoutSender.Shutdown();
				ok &= Expect(!spoutSender.GetStats().active && !IsSenderListedInSpoutGlobalMap(senderName),
					"Spout2BroadcastOutput::Shutdown unregisters sender from 'SpoutSenderNames' cleanly");
			}
		}
#endif
	}

	return ok ? 0 : 1;
}
