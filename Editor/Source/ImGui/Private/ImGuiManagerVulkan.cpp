#include "ImGuiManager.h"

#if !defined(__EMSCRIPTEN__)

#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include "VulkanRHI.h"
#include "RHITexture.h"

#include <algorithm>

#pragma region Vulkan Helper
namespace
{
	VkFormat g_ImGuiVkColorFormat = VK_FORMAT_B8G8R8A8_UNORM;

	void CheckImGuiVkResult(VkResult err)
	{
		if (err != VK_SUCCESS)
			fmt::print(stderr, "[ImGui Vulkan] VkResult error: {}\n", static_cast<int>(err));
	}
}

EResult ImGuiManager::InitializeImGuiVulkan()
{
	if (!m_RHI || !m_Window)
		return EResult::Fail;

	auto* vkRHI = static_cast<Engine::VulkanRHI*>(m_RHI);
	if (!vkRHI->GetInstance() || !vkRHI->GetPhysicalDevice() || !vkRHI->GetDevice() || !vkRHI->GetGraphicsQueue())
		return EResult::Fail;

	if (!ImGui_ImplSDL3_InitForVulkan(m_Window))
	{
		fmt::print(stderr, "ImGui_ImplSDL3_InitForVulkan Failed\n");
		return EResult::Fail;
	}
	m_PlatformBackendInitialized = true;

	g_ImGuiVkColorFormat = vkRHI->GetSwapchainFormat();
	const uint32 imageCount = (std::max)(2u, vkRHI->GetSwapchainImageCount());

	ImGui_ImplVulkan_InitInfo initInfo{};
	initInfo.ApiVersion = VK_API_VERSION_1_3;
	initInfo.Instance = vkRHI->GetInstance();
	initInfo.PhysicalDevice = vkRHI->GetPhysicalDevice();
	initInfo.Device = vkRHI->GetDevice();
	initInfo.QueueFamily = vkRHI->GetGraphicsQueueFamilyIndex();
	initInfo.Queue = vkRHI->GetGraphicsQueue();
	initInfo.DescriptorPoolSize = 2048u;
	initInfo.MinImageCount = 2u;
	initInfo.ImageCount = imageCount;
	initInfo.UseDynamicRendering = true;
	initInfo.CheckVkResultFn = CheckImGuiVkResult;

	initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
	initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
	initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1u;
	initInfo.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_ImGuiVkColorFormat;

	initInfo.PipelineInfoForViewports.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
	initInfo.PipelineInfoForViewports.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
	initInfo.PipelineInfoForViewports.PipelineRenderingCreateInfo.colorAttachmentCount = 1u;
	initInfo.PipelineInfoForViewports.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_ImGuiVkColorFormat;

	if (!ImGui_ImplVulkan_Init(&initInfo))
	{
		fmt::print(stderr, "ImGui_ImplVulkan_Init Failed\n");
		return EResult::Fail;
	}

	m_RendererBackendInitialized = true;
	m_VulkanFrameCounter = 0;
	return EResult::Success;
}

void ImGuiManager::VulkanBegin()
{
	++m_VulkanFrameCounter;
	PruneVulkanImGuiTextures();
	ImGui_ImplVulkan_NewFrame();
}

void ImGuiManager::VulkanEnd()
{
	if (!m_RHI)
		return;

	auto* vkRHI = static_cast<Engine::VulkanRHI*>(m_RHI);
	VkCommandBuffer cmd = vkRHI->GetActiveCommandBuffer();
	if (cmd == VK_NULL_HANDLE)
		return;

	// ImGui가 이번 프레임에 표시할 모든 뷰포트/썸네일/에셋 텍스처를 SHADER_READ_ONLY_OPTIMAL로 맞춘다.
	vkRHI->SuspendDynamicRenderingForComputeOrRT();
	for (Engine::RHITexture* tex : m_FrameTextures)
		vkRHI->TransitionTextureForShaderRead(tex);

	if (Engine::IsSuccess(vkRHI->BeginImGuiBackbufferPass(vec4(0.11f, 0.11f, 0.12f, 1.0f))))
	{
		ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
		vkRHI->EndImGuiBackbufferPass();
	}

	ImGuiIO& io = ImGui::GetIO();
	if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
	{
		ImGui::UpdatePlatformWindows();
		ImGui::RenderPlatformWindowsDefault();
	}
}

void ImGuiManager::ShutdownImGuiVulkan()
{
	auto* vkRHI = static_cast<Engine::VulkanRHI*>(m_RHI);
	if (vkRHI)
		(void)vkRHI->WaitForGPU();

	ClearVulkanImGuiTextures();
	ImGui_ImplVulkan_Shutdown();
}

ImTextureID ImGuiManager::GetVulkanImGuiTextureID(Engine::RHITexture* texture)
{
	// ImGui 픽셀 셰이더는 float sampler2D(sTexture)만 지원하므로 2D 비정수 샘플러 텍스처만 등록한다.
	if (!texture || !m_RHI || texture->GetDimension() != Engine::ETextureDimension::Texture2D ||
		!Engine::HasFlag(texture->GetUsage(), Engine::ETextureUsage::Sampler))
		return ImTextureID{};
	const Engine::ETextureFormat fmt = texture->GetFormat();
	if (fmt >= Engine::ETextureFormat::R8_UINT && fmt <= Engine::ETextureFormat::R32G32B32A32_INT)
		return ImTextureID{};

	auto* vkRHI = static_cast<Engine::VulkanRHI*>(m_RHI);
	VkImageView view = vkRHI->GetTextureVkImageView(texture);
	VkSampler sampler = vkRHI->GetDefaultImGuiSampler();
	if (view == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
		return ImTextureID{};

	void* viewHandle = Engine::ToNativeVkHandle(view);
	auto it = m_VulkanTextureCache.find(texture);
	if (it != m_VulkanTextureCache.end())
	{
		if (it->second.ImageViewHandle == viewHandle && it->second.DescriptorSetHandle != nullptr)
		{
			it->second.LastUsedFrame = m_VulkanFrameCounter;
			return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(it->second.DescriptorSetHandle));
		}
		if (it->second.DescriptorSetHandle != nullptr)
		{
			ImGui_ImplVulkan_RemoveTexture(Engine::FromNativeVkHandle<VkDescriptorSet>(it->second.DescriptorSetHandle));
			it->second.DescriptorSetHandle = nullptr;
		}
		VkDescriptorSet newSet = ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (newSet == VK_NULL_HANDLE)
			return ImTextureID{};
		it->second.ImageViewHandle = viewHandle;
		it->second.DescriptorSetHandle = Engine::ToNativeVkHandle(newSet);
		it->second.LastUsedFrame = m_VulkanFrameCounter;
		return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(it->second.DescriptorSetHandle));
	}

	VkDescriptorSet descSet = ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	if (descSet == VK_NULL_HANDLE)
		return ImTextureID{};

	texture->AddRef();
	VulkanImGuiTextureEntry entry{};
	entry.ImageViewHandle = viewHandle;
	entry.DescriptorSetHandle = Engine::ToNativeVkHandle(descSet);
	entry.LastUsedFrame = m_VulkanFrameCounter;
	m_VulkanTextureCache.emplace(texture, entry);
	return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(entry.DescriptorSetHandle));
}

void ImGuiManager::PruneVulkanImGuiTextures()
{
	constexpr uint64 kRetainFrames = 4u;
	for (auto it = m_VulkanTextureCache.begin(); it != m_VulkanTextureCache.end(); )
	{
		if (m_VulkanFrameCounter > it->second.LastUsedFrame + kRetainFrames)
		{
			if (it->second.DescriptorSetHandle != nullptr)
				ImGui_ImplVulkan_RemoveTexture(Engine::FromNativeVkHandle<VkDescriptorSet>(it->second.DescriptorSetHandle));
			if (it->first)
				it->first->Release();
			it = m_VulkanTextureCache.erase(it);
		}
		else
		{
			++it;
		}
	}
}

void ImGuiManager::ClearVulkanImGuiTextures()
{
	for (auto& [texture, entry] : m_VulkanTextureCache)
	{
		if (entry.DescriptorSetHandle != nullptr)
			ImGui_ImplVulkan_RemoveTexture(Engine::FromNativeVkHandle<VkDescriptorSet>(entry.DescriptorSetHandle));
		if (texture)
			texture->Release();
	}
	m_VulkanTextureCache.clear();
}
#pragma endregion

#else

EResult ImGuiManager::InitializeImGuiVulkan() { return EResult::NotImplemented; }
void ImGuiManager::VulkanBegin() {}
void ImGuiManager::VulkanEnd() {}
void ImGuiManager::ShutdownImGuiVulkan() {}
ImTextureID ImGuiManager::GetVulkanImGuiTextureID(Engine::RHITexture*) { return ImTextureID{}; }
void ImGuiManager::PruneVulkanImGuiTextures() {}
void ImGuiManager::ClearVulkanImGuiTextures() {}

#endif
