#include "ImGuiManager.h"
#include "RHI.h"
#include <d3d12.h>
#include <vector>
#include "imgui_impl_dx12.h"
#include "imgui_impl_sdl3.h"

#pragma region DirectX12 Helper
EResult ImGuiManager::InitializeImGuiDirectX12()
{
	if (!m_RHI) return EResult::Fail;

	Engine::RHIDx12ImGuiInteropInfo dxInfo{};
	if (!m_RHI->GetDX12ImGuiInteropInfo(dxInfo) || !dxInfo.Device || !dxInfo.CommandQueue || !dxInfo.SrvDescriptorHeap)
	{
		fmt::print(stderr, "DX12 ImGui interop info is unavailable.\n");
		return EResult::Fail;
	}

	if (!ImGui_ImplSDL3_InitForD3D(m_Window))
	{
		fmt::print(stderr, "ImGui_ImplSDL3_InitForD3D Failed\n");
		return EResult::Fail;
	}

	m_PlatformBackendInitialized = true;

	ImGui_ImplDX12_InitInfo initInfo = {};
	initInfo.Device = static_cast<ID3D12Device*>(dxInfo.Device);
	initInfo.CommandQueue = static_cast<ID3D12CommandQueue*>(dxInfo.CommandQueue);
	initInfo.NumFramesInFlight = static_cast<int>(dxInfo.FramesInFlight);
	initInfo.SrvDescriptorHeap = static_cast<ID3D12DescriptorHeap*>(dxInfo.SrvDescriptorHeap);
	initInfo.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
	initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
	initInfo.UserData = this;

	initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE* out_gpu)
		{
			ImGuiManager* self = static_cast<ImGuiManager*>(info->UserData);
			IM_ASSERT(self && self->m_RHI);

			uint64 cpuPtr = 0ull;
			uint64 gpuPtr = 0ull;
			if (!self->m_RHI->AllocateImGuiSrvDescriptor(cpuPtr, gpuPtr))
			{
				IM_ASSERT(false && "SRV allocator is out of descriptors.");
				*out_cpu = {};
				*out_gpu = {};
				return;
			}

			out_cpu->ptr = static_cast<SIZE_T>(cpuPtr);
			out_gpu->ptr = static_cast<UINT64>(gpuPtr);
		};

	initInfo.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu_desc, D3D12_GPU_DESCRIPTOR_HANDLE)
		{
			ImGuiManager* self = static_cast<ImGuiManager*>(info->UserData);
			IM_ASSERT(self && self->m_RHI);
			self->m_RHI->FreeImGuiSrvDescriptor(static_cast<uint64>(cpu_desc.ptr));
		};

	if (!ImGui_ImplDX12_Init(&initInfo))
	{
		fmt::print(stderr, "ImGui_ImplDX12_Init Failed\n");
		return EResult::Fail;
	}

	m_RendererBackendInitialized = true;

	return EResult::Success;
}
void ImGuiManager::DirectX12Begin()
{
	ImGui_ImplDX12_NewFrame();
}
void ImGuiManager::DirectX12End()
{
	if (!m_RHI)
		return;
	auto* commandList = static_cast<ID3D12GraphicsCommandList*>(m_RHI->GetNativeCommandList());
	if (!commandList)
		return;

	std::vector<Engine::RHITexture*> sampledTextures(m_FrameTextures.begin(), m_FrameTextures.end());
	if (Engine::IsFailure(m_RHI->BeginImGuiBackbufferPass(sampledTextures)))
		return;

	// ImGui 그리기 명령을 커맨드 리스트에 기록 (다중 뷰포트 OS 창 제출은 메인 커맨드 리스트 실행 뒤 RenderPlatformWindows에서 수행)
	ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), commandList);
	m_RHI->EndImGuiBackbufferPass();
}
void ImGuiManager::ShutdownImGuiDirectX12()
{
	if (!m_RHI || Engine::IsFailure(m_RHI->WaitForGPU()))
	{
		fmt::print(stderr, "GPU synchronization failed before ImGui DX12 shutdown.\n");
		std::terminate();
	}

	ImGui_ImplDX12_Shutdown();
}
#pragma endregion