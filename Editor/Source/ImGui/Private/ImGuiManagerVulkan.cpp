#include "ImGuiManager.h"

#if !defined(__EMSCRIPTEN__)

#include <vulkan/vulkan.h>
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"
#include "RHI.h"
#include "RHITexture.h"

#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <vector>

#pragma region Vulkan Helper
namespace
{
	VkFormat g_ImGuiVkColorFormat = VK_FORMAT_B8G8R8A8_UNORM;

	template<typename T>
	void* ToOpaqueVkHandle(T handle)
	{
		if constexpr (std::is_pointer_v<T>)
			return reinterpret_cast<void*>(handle);
		else
			return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
	}

	template<typename T>
	T FromOpaqueVkHandle(void* handle)
	{
		if constexpr (std::is_pointer_v<T>)
			return reinterpret_cast<T>(handle);
		else
			return static_cast<T>(reinterpret_cast<uintptr_t>(handle));
	}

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

	Engine::RHIVulkanImGuiInteropInfo vkInfo{};
	if (!m_RHI->GetVulkanImGuiInteropInfo(vkInfo) || !vkInfo.Instance || !vkInfo.PhysicalDevice || !vkInfo.Device || !vkInfo.GraphicsQueue)
		return EResult::Fail;

	if (!ImGui_ImplSDL3_InitForVulkan(m_Window))
	{
		fmt::print(stderr, "ImGui_ImplSDL3_InitForVulkan Failed\n");
		return EResult::Fail;
	}
	m_PlatformBackendInitialized = true;

	g_ImGuiVkColorFormat = static_cast<VkFormat>(vkInfo.SwapchainFormat);
	const uint32 imageCount = (std::max)(2u, vkInfo.SwapchainImageCount);

	ImGui_ImplVulkan_InitInfo initInfo{};
	initInfo.ApiVersion = VK_API_VERSION_1_3;
	initInfo.Instance = static_cast<VkInstance>(vkInfo.Instance);
	initInfo.PhysicalDevice = static_cast<VkPhysicalDevice>(vkInfo.PhysicalDevice);
	initInfo.Device = static_cast<VkDevice>(vkInfo.Device);
	initInfo.QueueFamily = vkInfo.GraphicsQueueFamilyIndex;
	initInfo.Queue = static_cast<VkQueue>(vkInfo.GraphicsQueue);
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

	VkCommandBuffer cmd = static_cast<VkCommandBuffer>(m_RHI->GetCurrentCommandBuffer());
	if (cmd == VK_NULL_HANDLE)
		return;

	std::vector<Engine::RHITexture*> sampledTextures(m_FrameTextures.begin(), m_FrameTextures.end());
	if (Engine::IsSuccess(m_RHI->BeginImGuiBackbufferPass(sampledTextures, vec4(0.11f, 0.11f, 0.12f, 1.0f))))
	{
		ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
		m_RHI->EndImGuiBackbufferPass();
	}
}

void ImGuiManager::ShutdownImGuiVulkan()
{
	if (m_RHI)
		(void)m_RHI->WaitForGPU();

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

	void* viewHandle = m_RHI->GetImGuiVulkanTextureView(texture);
	void* samplerHandle = m_RHI->GetImGuiVulkanDefaultSampler();
	VkImageView view = FromOpaqueVkHandle<VkImageView>(viewHandle);
	VkSampler sampler = FromOpaqueVkHandle<VkSampler>(samplerHandle);
	if (view == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
		return ImTextureID{};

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
			ImGui_ImplVulkan_RemoveTexture(FromOpaqueVkHandle<VkDescriptorSet>(it->second.DescriptorSetHandle));
			it->second.DescriptorSetHandle = nullptr;
		}
		VkDescriptorSet newSet = ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		if (newSet == VK_NULL_HANDLE)
			return ImTextureID{};
		it->second.ImageViewHandle = viewHandle;
		it->second.DescriptorSetHandle = ToOpaqueVkHandle(newSet);
		it->second.LastUsedFrame = m_VulkanFrameCounter;
		return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(it->second.DescriptorSetHandle));
	}

	VkDescriptorSet descSet = ImGui_ImplVulkan_AddTexture(sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	if (descSet == VK_NULL_HANDLE)
		return ImTextureID{};

	texture->AddRef();
	VulkanImGuiTextureEntry entry{};
	entry.ImageViewHandle = viewHandle;
	entry.DescriptorSetHandle = ToOpaqueVkHandle(descSet);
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
				ImGui_ImplVulkan_RemoveTexture(FromOpaqueVkHandle<VkDescriptorSet>(it->second.DescriptorSetHandle));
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
			ImGui_ImplVulkan_RemoveTexture(FromOpaqueVkHandle<VkDescriptorSet>(entry.DescriptorSetHandle));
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
