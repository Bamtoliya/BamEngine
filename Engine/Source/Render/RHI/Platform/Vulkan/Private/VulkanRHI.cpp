#if !defined(__EMSCRIPTEN__)

#include "VulkanRHI.h"
#include "VulkanAccelerationStructure.h"
#include "VulkanBuffer.h"
#include "VulkanPipeline.h"
#include "VulkanSampler.h"
#include "VulkanShader.h"
#include "VulkanTexture.h"
#include "VulkanExplicitRHI.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "Logger.h"
#include "PlatformPath.h"
#include "Unicode.h"

#if defined(_WIN32)
#include <vulkan/vulkan_win32.h>
#endif

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

BEGIN(Engine)

namespace VulkanDetail
{
	VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(
		VkDebugUtilsMessageSeverityFlagBitsEXT severity,
		VkDebugUtilsMessageTypeFlagsEXT,
		const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
		void*)
	{
		const char* message = (callbackData && callbackData->pMessage) ? callbackData->pMessage : "";
		if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
			ENGINE_LOG_ERROR("[VulkanValidation] {}", message);
		else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
			ENGINE_LOG_WARN("[VulkanValidation] {}", message);
		return VK_FALSE;
	}

	bool HasInstanceLayer(const char* layerName)
	{
		uint32 count = 0;
		if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0)
			return false;
		std::vector<VkLayerProperties> layers(count);
		if (vkEnumerateInstanceLayerProperties(&count, layers.data()) != VK_SUCCESS)
			return false;
		for (const auto& layer : layers)
		{
			if (std::strcmp(layer.layerName, layerName) == 0)
				return true;
		}
		return false;
	}

	bool HasInstanceExtension(const char* extName)
	{
		uint32 count = 0;
		if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS || count == 0)
			return false;
		std::vector<VkExtensionProperties> exts(count);
		if (vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data()) != VK_SUCCESS)
			return false;
		for (const auto& ext : exts)
		{
			if (std::strcmp(ext.extensionName, extName) == 0)
				return true;
		}
		return false;
	}

	bool HasDeviceExtension(VkPhysicalDevice device, const char* extName)
	{
		uint32 count = 0;
		if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS || count == 0)
			return false;
		std::vector<VkExtensionProperties> exts(count);
		if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, exts.data()) != VK_SUCCESS)
			return false;
		for (const auto& ext : exts)
		{
			if (std::strcmp(ext.extensionName, extName) == 0)
				return true;
		}
		return false;
	}

	VkImageLayout ToVkResourceLayout(RHI::ERHIResourceState state)
	{
		return ToVulkanBarrierState(state, ERHIQueueType::Direct).layout;
	}
}

#pragma region Constructor & Destructor
VulkanRHI* VulkanRHI::Create(void* arg)
{
	auto* instance = new VulkanRHI();
	const EResult result = instance->Initialize(arg);
	if (IsFailure(result))
	{
		ENGINE_LOG_ERROR("VulkanRHI creation failed: {}", ResultToString(result));
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult VulkanRHI::Initialize(void* arg)
{
	if (!arg)
		return EResult::InvalidArgument;

	CAST_DESC;
	m_WindowHandle = desc->windowHandle;
	m_SwapChainWidth = (desc->width > 0) ? desc->width : 64u;
	m_SwapChainHeight = (desc->height > 0) ? desc->height : 64u;
	m_VSyncEnabled = desc->isVSync;

	if (IsFailure(CreateInstance())) return EResult::Fail;
	if (IsFailure(CreateSurface())) return EResult::Fail;
	if (IsFailure(PickPhysicalDevice())) return EResult::Fail;
	if (IsFailure(CreateLogicalDevice())) return EResult::Fail;
	InitializePipelineCache();
	if (IsFailure(CreateDescriptorSetLayouts())) return EResult::Fail;
	if (IsFailure(CreateSwapchain(m_SwapChainWidth, m_SwapChainHeight))) return EResult::Fail;
	if (IsFailure(CreateFrameSyncObjects())) return EResult::Fail;
	if (IsFailure(InitializeConstantBuffers())) return EResult::Fail;
	if (IsFailure(InitializeInstanceBuffers())) return EResult::Fail;
	if (IsFailure(CreateFallbackResources())) return EResult::Fail;

	InitializeCapabilities();
	InitializeExplicitRHI();
	return EResult::Success;
}

EResult VulkanRHI::CreateInstance()
{
	VkApplicationInfo appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "BamEngine";
	appInfo.applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
	appInfo.pEngineName = "BamEngine";
	appInfo.engineVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
	appInfo.apiVersion = VK_API_VERSION_1_3;

	std::vector<const char*> extensions;
	extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
	extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif

	std::vector<const char*> layers;
	bool hasDebugUtils = false;
#if defined(_DEBUG)
	bool disableValidation = false;
#if defined(_WIN32)
	char envBuf[16]{};
	const DWORD envLen = GetEnvironmentVariableA("BAM_VK_VALIDATION", envBuf, static_cast<DWORD>(sizeof(envBuf)));
	if (envLen > 0 && (envBuf[0] == '0' || envBuf[0] == 'n' || envBuf[0] == 'N' || envBuf[0] == 'f' || envBuf[0] == 'F'))
		disableValidation = true;
#endif
	if (!disableValidation && VulkanDetail::HasInstanceLayer("VK_LAYER_KHRONOS_validation"))
	{
		layers.push_back("VK_LAYER_KHRONOS_validation");
		m_ValidationEnabled = true;
	}
	if (m_ValidationEnabled && VulkanDetail::HasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
	{
		extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
		hasDebugUtils = true;
	}
#endif

	VkInstanceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	createInfo.pApplicationInfo = &appInfo;
	createInfo.enabledExtensionCount = static_cast<uint32>(extensions.size());
	createInfo.ppEnabledExtensionNames = extensions.data();
	createInfo.enabledLayerCount = static_cast<uint32>(layers.size());
	createInfo.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

	if (vkCreateInstance(&createInfo, nullptr, &m_Instance) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: vkCreateInstance failed.");
		return EResult::Fail;
	}

	if (hasDebugUtils && m_ValidationEnabled)
	{
		auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
			vkGetInstanceProcAddr(m_Instance, "vkCreateDebugUtilsMessengerEXT"));
		if (createMessenger)
		{
			VkDebugUtilsMessengerCreateInfoEXT msgInfo{};
			msgInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
			msgInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
				VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
			msgInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
				VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
				VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
			msgInfo.pfnUserCallback = VulkanDetail::DebugCallback;
			createMessenger(m_Instance, &msgInfo, nullptr, &m_DebugMessenger);
		}
	}

	return EResult::Success;
}

EResult VulkanRHI::CreateSurface()
{
#if defined(_WIN32)
	if (!m_WindowHandle)
	{
		ENGINE_LOG_ERROR("VulkanRHI: Win32 HWND windowHandle is null.");
		return EResult::InvalidArgument;
	}

	VkWin32SurfaceCreateInfoKHR surfaceInfo{};
	surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
	surfaceInfo.hinstance = GetModuleHandleW(nullptr);
	surfaceInfo.hwnd = static_cast<HWND>(m_WindowHandle);

	if (vkCreateWin32SurfaceKHR(m_Instance, &surfaceInfo, nullptr, &m_Surface) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: vkCreateWin32SurfaceKHR failed.");
		return EResult::Fail;
	}
	return EResult::Success;
#else
	ENGINE_LOG_ERROR("VulkanRHI: surface creation is not yet implemented for this platform.");
	return EResult::NotImplemented;
#endif
}

EResult VulkanRHI::PickPhysicalDevice()
{
	uint32 deviceCount = 0;
	if (vkEnumeratePhysicalDevices(m_Instance, &deviceCount, nullptr) != VK_SUCCESS || deviceCount == 0)
	{
		ENGINE_LOG_ERROR("VulkanRHI: no Vulkan-capable physical device found.");
		return EResult::Fail;
	}

	std::vector<VkPhysicalDevice> devices(deviceCount);
	if (vkEnumeratePhysicalDevices(m_Instance, &deviceCount, devices.data()) != VK_SUCCESS)
		return EResult::Fail;

	int bestScore = -1;
	VkPhysicalDevice bestDevice = VK_NULL_HANDLE;
	uint32 bestQueueFamily = UINT32_MAX;

	for (VkPhysicalDevice candidate : devices)
	{
		VkPhysicalDeviceProperties props{};
		vkGetPhysicalDeviceProperties(candidate, &props);
		if (props.apiVersion < VK_API_VERSION_1_3)
			continue;

		if (!VulkanDetail::HasDeviceExtension(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
			continue;

		VkPhysicalDeviceVulkan13Features features13{};
		features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
		VkPhysicalDeviceFeatures2 features2{};
		features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		features2.pNext = &features13;
		vkGetPhysicalDeviceFeatures2(candidate, &features2);
		if (!features13.dynamicRendering || !features13.synchronization2)
			continue;

		uint32 queueCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, nullptr);
		std::vector<VkQueueFamilyProperties> queues(queueCount);
		vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, queues.data());

		uint32 chosenFamily = UINT32_MAX;
		for (uint32 i = 0; i < queueCount; ++i)
		{
			if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
				continue;
			VkBool32 presentSupport = VK_FALSE;
			vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, m_Surface, &presentSupport);
			if (presentSupport == VK_TRUE)
			{
				chosenFamily = i;
				break;
			}
		}
		if (chosenFamily == UINT32_MAX)
			continue;

		uint32 formatCount = 0;
		uint32 presentModeCount = 0;
		vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, m_Surface, &formatCount, nullptr);
		vkGetPhysicalDeviceSurfacePresentModesKHR(candidate, m_Surface, &presentModeCount, nullptr);
		if (formatCount == 0 || presentModeCount == 0)
			continue;

		int score = 10;
		if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			score += 1000;
		else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
			score += 100;

		if (score > bestScore)
		{
			bestScore = score;
			bestDevice = candidate;
			bestQueueFamily = chosenFamily;
		}
	}

	if (bestDevice == VK_NULL_HANDLE)
	{
		ENGINE_LOG_ERROR("VulkanRHI: no physical device satisfies Vulkan 1.3 (dynamicRendering + synchronization2) and swapchain support.");
		return EResult::Fail;
	}

	m_PhysicalDevice = bestDevice;
	m_GraphicsQueueFamilyIndex = bestQueueFamily;

	// 전용 Async Compute / Transfer(Copy) 큐 패밀리 탐색 (미지원 시 Graphics 큐 패밀리 폴백)
	{
		uint32 queueCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueCount, nullptr);
		std::vector<VkQueueFamilyProperties> queues(queueCount);
		vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueCount, queues.data());

		m_ComputeQueueFamilyIndex = m_GraphicsQueueFamilyIndex;
		m_ComputeQueueIndex = 0u;
		m_HasDedicatedComputeQueue = false;
		for (uint32 i = 0; i < queueCount; ++i)
		{
			if ((queues[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0 &&
				(queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
			{
				m_ComputeQueueFamilyIndex = i;
				m_ComputeQueueIndex = 0u;
				m_HasDedicatedComputeQueue = true;
				break;
			}
		}

		m_TransferQueueFamilyIndex = m_GraphicsQueueFamilyIndex;
		m_TransferQueueIndex = 0u;
		m_HasDedicatedTransferQueue = false;
		for (uint32 i = 0; i < queueCount; ++i)
		{
			if ((queues[i].queueFlags & VK_QUEUE_TRANSFER_BIT) != 0 &&
				(queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0 &&
				(queues[i].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0)
			{
				m_TransferQueueFamilyIndex = i;
				m_TransferQueueIndex = 0u;
				m_HasDedicatedTransferQueue = true;
				break;
			}
		}

		VkPhysicalDeviceProperties tsProps{};
		vkGetPhysicalDeviceProperties(m_PhysicalDevice, &tsProps);
		m_TimestampPeriodNs = tsProps.limits.timestampPeriod;
		const bool validTimestampBits = (m_GraphicsQueueFamilyIndex < queueCount) &&
			(queues[m_GraphicsQueueFamilyIndex].timestampValidBits > 0u);
		m_TimestampQueriesSupported = (m_TimestampPeriodNs > 0.0f) && validTimestampBits;
	}

	m_MemoryBudgetSupported = VulkanDetail::HasDeviceExtension(m_PhysicalDevice, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

	VkPhysicalDeviceProperties props{};
	vkGetPhysicalDeviceProperties(m_PhysicalDevice, &props);
	const uint32 minUboAlign = static_cast<uint32>(props.limits.minUniformBufferOffsetAlignment);
	const uint32 minSsboAlign = static_cast<uint32>(props.limits.minStorageBufferOffsetAlignment);
	m_ConstantBufferAlignment = (std::max)(256u, (std::max)(minUboAlign, minSsboAlign));
	m_MaxUniformBufferRange = (props.limits.maxUniformBufferRange > 0) ? props.limits.maxUniformBufferRange : 65536u;
	m_DynamicUboBindRange = (std::min)(65536u, m_MaxUniformBufferRange);

	// 4d: Descriptor Indexing(Bindless) 및 VK_KHR_acceleration_structure / VK_KHR_ray_query 지원 조회
	VkPhysicalDeviceVulkan12Features supported12{};
	supported12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
	VkPhysicalDeviceAccelerationStructureFeaturesKHR supportedAS{};
	supportedAS.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
	VkPhysicalDeviceRayQueryFeaturesKHR supportedRQ{};
	supportedRQ.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;

	const bool hasRtExtensions =
		VulkanDetail::HasDeviceExtension(m_PhysicalDevice, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
		VulkanDetail::HasDeviceExtension(m_PhysicalDevice, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
		VulkanDetail::HasDeviceExtension(m_PhysicalDevice, VK_KHR_RAY_QUERY_EXTENSION_NAME);

	VkPhysicalDeviceFeatures2 features2{};
	features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
	features2.pNext = &supported12;
	if (hasRtExtensions)
	{
		supported12.pNext = &supportedAS;
		supportedAS.pNext = &supportedRQ;
	}
	vkGetPhysicalDeviceFeatures2(m_PhysicalDevice, &features2);

	VkPhysicalDeviceVulkan12Properties props12{};
	props12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
	VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{};
	asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
	VkPhysicalDeviceProperties2 props2{};
	props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
	props2.pNext = &props12;
	if (hasRtExtensions)
		props12.pNext = &asProps;
	vkGetPhysicalDeviceProperties2(m_PhysicalDevice, &props2);

	m_BufferDeviceAddressSupported = (supported12.bufferDeviceAddress == VK_TRUE);
	m_TimelineSemaphoreSupported = (supported12.timelineSemaphore == VK_TRUE);
	m_SamplerAnisotropySupported = (features2.features.samplerAnisotropy == VK_TRUE);
	m_MaxSamplerAnisotropy = (m_SamplerAnisotropySupported && props.limits.maxSamplerAnisotropy >= 1.0f)
		? props.limits.maxSamplerAnisotropy : 1.0f;
	const bool descriptorIndexingReady =
		props.limits.maxBoundDescriptorSets >= BINDLESS_DESCRIPTOR_SET_COUNT &&
		supported12.descriptorIndexing == VK_TRUE &&
		supported12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE &&
		supported12.shaderStorageBufferArrayNonUniformIndexing == VK_TRUE &&
		supported12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
		supported12.descriptorBindingStorageBufferUpdateAfterBind == VK_TRUE &&
		supported12.descriptorBindingPartiallyBound == VK_TRUE &&
		supported12.runtimeDescriptorArray == VK_TRUE &&
		props12.maxDescriptorSetUpdateAfterBindSampledImages >= 1024u &&
		props12.maxDescriptorSetUpdateAfterBindStorageBuffers >= 1024u;

	m_BindlessSupported = descriptorIndexingReady;
	if (m_BindlessSupported)
	{
		m_MaxBindlessTextures = (std::min)(MAX_BINDLESS_CAP, props12.maxDescriptorSetUpdateAfterBindSampledImages);
		m_MaxBindlessBuffers = (std::min)(MAX_BINDLESS_CAP, props12.maxDescriptorSetUpdateAfterBindStorageBuffers);
		m_BindlessStorageImagesSupported =
			supported12.shaderStorageImageArrayNonUniformIndexing == VK_TRUE &&
			supported12.descriptorBindingStorageImageUpdateAfterBind == VK_TRUE &&
			props12.maxDescriptorSetUpdateAfterBindStorageImages >= 256u;
		if (m_BindlessStorageImagesSupported)
			m_MaxBindlessStorageImages = (std::min)(MAX_BINDLESS_CAP, props12.maxDescriptorSetUpdateAfterBindStorageImages);

		m_BindlessSamplersSupported =
			props12.maxDescriptorSetUpdateAfterBindSamplers >= 64u;
		if (m_BindlessSamplersSupported)
			m_MaxBindlessSamplers = (std::min)(MAX_BINDLESS_SAMPLERS_CAP, props12.maxDescriptorSetUpdateAfterBindSamplers - 1u);
	}

	m_RayQuerySupported = hasRtExtensions &&
		m_BufferDeviceAddressSupported &&
		supportedAS.accelerationStructure == VK_TRUE &&
		supportedRQ.rayQuery == VK_TRUE;
	if (m_RayQuerySupported && asProps.minAccelerationStructureScratchOffsetAlignment > 0u)
		m_MinASScratchAlignment = asProps.minAccelerationStructureScratchOffsetAlignment;

	ENGINE_LOG_INFO("Vulkan device selected: {} (API {}.{}.{}, validation={}, bindless={}, rayQuery={})",
		props.deviceName,
		VK_API_VERSION_MAJOR(props.apiVersion),
		VK_API_VERSION_MINOR(props.apiVersion),
		VK_API_VERSION_PATCH(props.apiVersion),
		m_ValidationEnabled ? "on" : "off",
		m_BindlessSupported ? "on" : "off",
		m_RayQuerySupported ? "on" : "off");
	return EResult::Success;
}

EResult VulkanRHI::CreateLogicalDevice()
{
	const float queuePriority = 1.0f;
	std::vector<uint32> uniqueFamilies;
	auto addUniqueFamily = [&uniqueFamilies](uint32 family)
	{
		if (family == UINT32_MAX)
			return;
		if (std::find(uniqueFamilies.begin(), uniqueFamilies.end(), family) == uniqueFamilies.end())
			uniqueFamilies.push_back(family);
	};
	addUniqueFamily(m_GraphicsQueueFamilyIndex);
	addUniqueFamily(m_ComputeQueueFamilyIndex);
	addUniqueFamily(m_TransferQueueFamilyIndex);

	std::vector<VkDeviceQueueCreateInfo> queueInfos;
	queueInfos.reserve(uniqueFamilies.size());
	for (uint32 family : uniqueFamilies)
	{
		VkDeviceQueueCreateInfo qi{};
		qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		qi.queueFamilyIndex = family;
		qi.queueCount = 1u;
		qi.pQueuePriorities = &queuePriority;
		queueInfos.push_back(qi);
	}

	VkPhysicalDeviceVulkan13Features features13{};
	features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
	features13.dynamicRendering = VK_TRUE;
	features13.synchronization2 = VK_TRUE;

	VkPhysicalDeviceVulkan12Features features12{};
	features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
	if (m_TimelineSemaphoreSupported)
		features12.timelineSemaphore = VK_TRUE;
	if (m_BindlessSupported)
	{
		features12.descriptorIndexing = VK_TRUE;
		features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
		features12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
		features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
		features12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
		if (m_BindlessStorageImagesSupported)
		{
			features12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
			features12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
		}
		features12.descriptorBindingPartiallyBound = VK_TRUE;
		features12.runtimeDescriptorArray = VK_TRUE;
	}
	if (m_BufferDeviceAddressSupported && m_RayQuerySupported)
		features12.bufferDeviceAddress = VK_TRUE;

	VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{};
	asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
	asFeatures.accelerationStructure = VK_TRUE;

	VkPhysicalDeviceRayQueryFeaturesKHR rqFeatures{};
	rqFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
	rqFeatures.rayQuery = VK_TRUE;

	features13.pNext = &features12;
	if (m_RayQuerySupported)
	{
		features12.pNext = &asFeatures;
		asFeatures.pNext = &rqFeatures;
	}

	VkPhysicalDeviceFeatures deviceFeatures{};
	if (m_SamplerAnisotropySupported)
		deviceFeatures.samplerAnisotropy = VK_TRUE;
	std::vector<const char*> deviceExtensions = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	if (VulkanDetail::HasDeviceExtension(m_PhysicalDevice, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME))
		deviceExtensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
	if (m_MemoryBudgetSupported)
		deviceExtensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
	if (m_RayQuerySupported)
	{
		deviceExtensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
		deviceExtensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
		deviceExtensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
	}

	VkDeviceCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	createInfo.pNext = &features13;
	createInfo.queueCreateInfoCount = static_cast<uint32>(queueInfos.size());
	createInfo.pQueueCreateInfos = queueInfos.data();
	createInfo.pEnabledFeatures = &deviceFeatures;
	createInfo.enabledExtensionCount = static_cast<uint32>(deviceExtensions.size());
	createInfo.ppEnabledExtensionNames = deviceExtensions.data();

	if (vkCreateDevice(m_PhysicalDevice, &createInfo, nullptr, &m_Device) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: vkCreateDevice failed.");
		return EResult::Fail;
	}

	vkGetDeviceQueue(m_Device, m_GraphicsQueueFamilyIndex, 0, &m_GraphicsQueue);
	vkGetDeviceQueue(m_Device, m_ComputeQueueFamilyIndex, m_ComputeQueueIndex, &m_ComputeQueue);
	vkGetDeviceQueue(m_Device, m_TransferQueueFamilyIndex, m_TransferQueueIndex, &m_TransferQueue);

	if (m_RayQuerySupported)
	{
		m_RaytracingFn.CreateAS = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
			vkGetDeviceProcAddr(m_Device, "vkCreateAccelerationStructureKHR"));
		m_RaytracingFn.DestroyAS = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
			vkGetDeviceProcAddr(m_Device, "vkDestroyAccelerationStructureKHR"));
		m_RaytracingFn.GetBuildSizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
			vkGetDeviceProcAddr(m_Device, "vkGetAccelerationStructureBuildSizesKHR"));
		m_RaytracingFn.CmdBuildAS = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
			vkGetDeviceProcAddr(m_Device, "vkCmdBuildAccelerationStructuresKHR"));
		m_RaytracingFn.GetASDeviceAddress = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
			vkGetDeviceProcAddr(m_Device, "vkGetAccelerationStructureDeviceAddressKHR"));

		if (!m_RaytracingFn.CreateAS || !m_RaytracingFn.DestroyAS || !m_RaytracingFn.GetBuildSizes ||
			!m_RaytracingFn.CmdBuildAS || !m_RaytracingFn.GetASDeviceAddress)
		{
			ENGINE_LOG_WARN("VulkanRHI: acceleration structure function pointers unavailable; disabling RayQuery.");
			m_RayQuerySupported = false;
			m_RaytracingFn = {};
		}
	}

	VkCommandPoolCreateInfo immPoolInfo{};
	immPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	immPoolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	immPoolInfo.queueFamilyIndex = m_GraphicsQueueFamilyIndex;
	if (vkCreateCommandPool(m_Device, &immPoolInfo, nullptr, &m_ImmediateCommandPool) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: immediate command pool creation failed.");
		return EResult::Fail;
	}

	return EResult::Success;
}

EResult VulkanRHI::CreateDescriptorSetLayouts()
{
	const VkShaderStageFlags allStages = VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT;

	// Set 0 (space0): b0 = Global CBV (RHI CBV slot 0)
	{
		VkDescriptorSetLayoutBinding b0{};
		b0.binding = BINDING_SHIFT_CBV + 0u;
		b0.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		b0.descriptorCount = 1;
		b0.stageFlags = allStages;

		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = 1;
		info.pBindings = &b0;
		if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_DescriptorSetLayouts[0]) != VK_SUCCESS)
			return EResult::Fail;
	}

	// Set 1 (space1): t0..t15 = Material SRVs, s0..s7 = Material Samplers
	{
		std::vector<VkDescriptorSetLayoutBinding> bindings;
		bindings.reserve(MATERIAL_SRV_COUNT + MATERIAL_SAMPLER_COUNT);
		for (uint32 i = 0; i < MATERIAL_SRV_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SRV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < MATERIAL_SAMPLER_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SAMPLER + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}

		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = static_cast<uint32>(bindings.size());
		info.pBindings = bindings.data();
		if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_DescriptorSetLayouts[1]) != VK_SUCCESS)
			return EResult::Fail;
	}

	// Set 2 (space2): b0 = Object CBV (slot 1), t0 = Instance / Bone StructuredBuffer SRV
	{
		VkDescriptorSetLayoutBinding bindings[2]{};
		bindings[0].binding = BINDING_SHIFT_CBV + 0u;
		bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		bindings[0].descriptorCount = 1;
		bindings[0].stageFlags = allStages;

		bindings[1].binding = BINDING_SHIFT_SRV + 0u;
		bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		bindings[1].descriptorCount = 1;
		bindings[1].stageFlags = allStages;

		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = 2;
		info.pBindings = bindings;
		if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_DescriptorSetLayouts[2]) != VK_SUCCESS)
			return EResult::Fail;
	}

	// Set 3 (space3): b0..b1 = Pass CBV #0/#1 (slots 2/3), t0..t23 = Pass SRVs, s0..s7 = Pass Samplers
	{
		std::vector<VkDescriptorSetLayoutBinding> bindings;
		bindings.reserve(2u + PASS_SRV_COUNT + PASS_SAMPLER_COUNT);
		for (uint32 i = 0; i < 2u; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_CBV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < PASS_SRV_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SRV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < PASS_SAMPLER_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SAMPLER + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}

		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = static_cast<uint32>(bindings.size());
		info.pBindings = bindings.data();
		if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_DescriptorSetLayouts[3]) != VK_SUCCESS)
			return EResult::Fail;
	}

	// 4d + Q3-B: Unified Bindless Set 4 (space4: Texture2D[] + default Sampler + optional StorageImage[] + Sampler[]) & Set 5 (space5: ByteAddressBuffer[])
	if (m_BindlessSupported)
	{
		{
			std::vector<VkDescriptorSetLayoutBinding> bindings;
			std::vector<VkDescriptorBindingFlags> bindingFlags;

			VkDescriptorSetLayoutBinding texBinding{};
			texBinding.binding = BINDING_SHIFT_SRV + 0u;
			texBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			texBinding.descriptorCount = m_MaxBindlessTextures;
			texBinding.stageFlags = allStages;
			bindings.push_back(texBinding);
			bindingFlags.push_back(VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT);

			VkDescriptorSetLayoutBinding defaultSampBinding{};
			defaultSampBinding.binding = BINDING_SHIFT_SAMPLER + 0u;
			defaultSampBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			defaultSampBinding.descriptorCount = 1u;
			defaultSampBinding.stageFlags = allStages;
			bindings.push_back(defaultSampBinding);
			bindingFlags.push_back(0u);

			if (m_BindlessStorageImagesSupported && m_MaxBindlessStorageImages > 0u)
			{
				VkDescriptorSetLayoutBinding uavBinding{};
				uavBinding.binding = BINDING_SHIFT_UAV + 0u;
				uavBinding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				uavBinding.descriptorCount = m_MaxBindlessStorageImages;
				uavBinding.stageFlags = allStages;
				bindings.push_back(uavBinding);
				bindingFlags.push_back(VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT);
			}

			if (m_BindlessSamplersSupported && m_MaxBindlessSamplers > 0u)
			{
				VkDescriptorSetLayoutBinding sampArrayBinding{};
				sampArrayBinding.binding = BINDING_SHIFT_SAMPLER + 1u;
				sampArrayBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
				sampArrayBinding.descriptorCount = m_MaxBindlessSamplers;
				sampArrayBinding.stageFlags = allStages;
				bindings.push_back(sampArrayBinding);
				bindingFlags.push_back(VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT);
			}

			VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
			flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
			flagsInfo.bindingCount = static_cast<uint32>(bindingFlags.size());
			flagsInfo.pBindingFlags = bindingFlags.data();

			VkDescriptorSetLayoutCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			info.pNext = &flagsInfo;
			info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
			info.bindingCount = static_cast<uint32>(bindings.size());
			info.pBindings = bindings.data();
			if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_BindlessTextureSetLayout) != VK_SUCCESS)
				return EResult::Fail;
		}
		{
			VkDescriptorSetLayoutBinding binding{};
			binding.binding = BINDING_SHIFT_SRV + 0u;
			binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			binding.descriptorCount = m_MaxBindlessBuffers;
			binding.stageFlags = allStages;

			const VkDescriptorBindingFlags bindingFlag =
				VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
			VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
			flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
			flagsInfo.bindingCount = 1u;
			flagsInfo.pBindingFlags = &bindingFlag;

			VkDescriptorSetLayoutCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			info.pNext = &flagsInfo;
			info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
			info.bindingCount = 1u;
			info.pBindings = &binding;
			if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_BindlessBufferSetLayout) != VK_SUCCESS)
				return EResult::Fail;
		}

		std::vector<VkDescriptorPoolSize> bindlessPoolSizes;
		bindlessPoolSizes.push_back({ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, m_MaxBindlessTextures });
		bindlessPoolSizes.push_back({ VK_DESCRIPTOR_TYPE_SAMPLER, 1u + (m_BindlessSamplersSupported ? m_MaxBindlessSamplers : 0u) });
		bindlessPoolSizes.push_back({ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, m_MaxBindlessBuffers });
		if (m_BindlessStorageImagesSupported && m_MaxBindlessStorageImages > 0u)
			bindlessPoolSizes.push_back({ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, m_MaxBindlessStorageImages });

		VkDescriptorPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
		poolInfo.maxSets = 2u;
		poolInfo.poolSizeCount = static_cast<uint32>(bindlessPoolSizes.size());
		poolInfo.pPoolSizes = bindlessPoolSizes.data();
		if (vkCreateDescriptorPool(m_Device, &poolInfo, nullptr, &m_BindlessDescriptorPool) != VK_SUCCESS)
			return EResult::Fail;

		const VkDescriptorSetLayout bindlessLayouts[2] = { m_BindlessTextureSetLayout, m_BindlessBufferSetLayout };
		VkDescriptorSet bindlessSets[2] = {};
		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = m_BindlessDescriptorPool;
		allocInfo.descriptorSetCount = 2u;
		allocInfo.pSetLayouts = bindlessLayouts;
		if (vkAllocateDescriptorSets(m_Device, &allocInfo, bindlessSets) != VK_SUCCESS)
			return EResult::Fail;
		m_BindlessTextureSet = bindlessSets[0];
		m_BindlessBufferSet = bindlessSets[1];
	}

	VkPushConstantRange bindlessPushRange{};
	bindlessPushRange.stageFlags = allStages;
	bindlessPushRange.offset = 0u;
	bindlessPushRange.size = MAX_BINDLESS_ROOT_CONSTANTS * sizeof(uint32);

	const VkDescriptorSetLayout graphicsSetLayouts[BINDLESS_DESCRIPTOR_SET_COUNT] = {
		m_DescriptorSetLayouts[0],
		m_DescriptorSetLayouts[1],
		m_DescriptorSetLayouts[2],
		m_DescriptorSetLayouts[3],
		m_BindlessTextureSetLayout,
		m_BindlessBufferSetLayout
	};
	VkPipelineLayoutCreateInfo layoutInfo{};
	layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	layoutInfo.setLayoutCount = m_BindlessSupported ? BINDLESS_DESCRIPTOR_SET_COUNT : DESCRIPTOR_SET_COUNT;
	layoutInfo.pSetLayouts = graphicsSetLayouts;
	layoutInfo.pushConstantRangeCount = m_BindlessSupported ? 1u : 0u;
	layoutInfo.pPushConstantRanges = m_BindlessSupported ? &bindlessPushRange : nullptr;
	if (vkCreatePipelineLayout(m_Device, &layoutInfo, nullptr, &m_DefaultPipelineLayout) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: vkCreatePipelineLayout failed.");
		return EResult::Fail;
	}

	// Compute용 Set 3 (space3): t6/t8/t9는 Lighting/Compute 스토리지 버퍼(STORAGE_BUFFER),
	// u0..u1은 Compute 버퍼 UAV(STORAGE_BUFFER), u2..u5는 RWTexture UAV(STORAGE_IMAGE)로 구성한다.
	auto createComputeSet3 = [&](bool withRaytracingTlas, VkDescriptorSetLayout& outLayout) -> EResult
	{
		std::vector<VkDescriptorSetLayoutBinding> bindings;
		bindings.reserve(2u + PASS_SRV_COUNT + PASS_SAMPLER_COUNT + COMPUTE_UAV_BUFFER_COUNT + COMPUTE_UAV_TEXTURE_COUNT);
		for (uint32 i = 0; i < 2u; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_CBV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < PASS_SRV_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SRV + i;
			if (withRaytracingTlas && i == 13u)
				b.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			else if (i == 6u || i == 8u || i == 9u)
				b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			else
				b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < PASS_SAMPLER_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SAMPLER + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < COMPUTE_UAV_BUFFER_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_UAV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_UAV + 2u + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			b.descriptorCount = 1;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}

		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = static_cast<uint32>(bindings.size());
		info.pBindings = bindings.data();
		return (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &outLayout) == VK_SUCCESS)
			? EResult::Success : EResult::Fail;
	};

	if (IsFailure(createComputeSet3(false, m_ComputeSet3Layout)))
		return EResult::Fail;

	const VkDescriptorSetLayout computeSetLayouts[BINDLESS_DESCRIPTOR_SET_COUNT] = {
		m_DescriptorSetLayouts[0],
		m_DescriptorSetLayouts[1],
		m_DescriptorSetLayouts[2],
		m_ComputeSet3Layout,
		m_BindlessTextureSetLayout,
		m_BindlessBufferSetLayout
	};
	VkPipelineLayoutCreateInfo computeLayoutInfo{};
	computeLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	computeLayoutInfo.setLayoutCount = m_BindlessSupported ? BINDLESS_DESCRIPTOR_SET_COUNT : DESCRIPTOR_SET_COUNT;
	computeLayoutInfo.pSetLayouts = computeSetLayouts;
	computeLayoutInfo.pushConstantRangeCount = m_BindlessSupported ? 1u : 0u;
	computeLayoutInfo.pPushConstantRanges = m_BindlessSupported ? &bindlessPushRange : nullptr;
	if (vkCreatePipelineLayout(m_Device, &computeLayoutInfo, nullptr, &m_ComputePipelineLayout) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: compute vkCreatePipelineLayout failed.");
		return EResult::Fail;
	}

	if (m_RayQuerySupported)
	{
		if (IsFailure(createComputeSet3(true, m_RaytracingSet3Layout)))
			return EResult::Fail;

		const VkDescriptorSetLayout rtSetLayouts[BINDLESS_DESCRIPTOR_SET_COUNT] = {
			m_DescriptorSetLayouts[0],
			m_DescriptorSetLayouts[1],
			m_DescriptorSetLayouts[2],
			m_RaytracingSet3Layout,
			m_BindlessTextureSetLayout,
			m_BindlessBufferSetLayout
		};
		VkPipelineLayoutCreateInfo rtLayoutInfo{};
		rtLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		rtLayoutInfo.setLayoutCount = m_BindlessSupported ? BINDLESS_DESCRIPTOR_SET_COUNT : DESCRIPTOR_SET_COUNT;
		rtLayoutInfo.pSetLayouts = rtSetLayouts;
		rtLayoutInfo.pushConstantRangeCount = m_BindlessSupported ? 1u : 0u;
		rtLayoutInfo.pPushConstantRanges = m_BindlessSupported ? &bindlessPushRange : nullptr;
		if (vkCreatePipelineLayout(m_Device, &rtLayoutInfo, nullptr, &m_RaytracingPipelineLayout) != VK_SUCCESS)
		{
			ENGINE_LOG_ERROR("VulkanRHI: raytracing vkCreatePipelineLayout failed.");
			return EResult::Fail;
		}
	}

	return EResult::Success;
}

EResult VulkanRHI::GetOrCreatePipelineLayout(
	const std::array<uint8, MATERIAL_SRV_COUNT>& set1ArrayCounts,
	uint32 set3StorageBufferMask,
	const std::array<uint8, PASS_SRV_COUNT>& set3ArrayCounts,
	bool isCompute,
	bool hasTlas,
	VkDescriptorSetLayout& outSet1Layout,
	VkDescriptorSetLayout& outSet3Layout,
	VkPipelineLayout& outPipelineLayout)
{
	outSet1Layout = VK_NULL_HANDLE;
	outSet3Layout = VK_NULL_HANDLE;
	outPipelineLayout = VK_NULL_HANDLE;
	if (!m_Device)
		return EResult::Fail;
	if (hasTlas && !m_RayQuerySupported)
		return EResult::NotImplemented;

	auto isAllScalar = [](const auto& counts) -> bool
	{
		for (uint8 c : counts)
		{
			if (c > 1u)
				return false;
		}
		return true;
	};
	auto hashBytes = [](uint64 h, const void* data, size_t size) -> uint64
	{
		const auto* bytes = static_cast<const uint8*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			h ^= bytes[i];
			h *= 1099511628211ull;
		}
		return h;
	};

	const uint32 maskedBits = set3StorageBufferMask & ((1u << PASS_SRV_COUNT) - 1u);
	const bool set1Scalar = isAllScalar(set1ArrayCounts);
	const bool set3Scalar = isAllScalar(set3ArrayCounts);

	// 기본 레이아웃 빠른 경로
	constexpr uint32 kDefaultComputeSsboMask = (1u << 6) | (1u << 8) | (1u << 9);
	if (set1Scalar && set3Scalar)
	{
		if (!isCompute && !hasTlas && maskedBits == 0u &&
			m_DescriptorSetLayouts[1] != VK_NULL_HANDLE && m_DescriptorSetLayouts[3] != VK_NULL_HANDLE && m_DefaultPipelineLayout != VK_NULL_HANDLE)
		{
			outSet1Layout = m_DescriptorSetLayouts[1];
			outSet3Layout = m_DescriptorSetLayouts[3];
			outPipelineLayout = m_DefaultPipelineLayout;
			return EResult::Success;
		}
		if (isCompute && !hasTlas && maskedBits == kDefaultComputeSsboMask &&
			m_DescriptorSetLayouts[1] != VK_NULL_HANDLE && m_ComputeSet3Layout != VK_NULL_HANDLE && m_ComputePipelineLayout != VK_NULL_HANDLE)
		{
			outSet1Layout = m_DescriptorSetLayouts[1];
			outSet3Layout = m_ComputeSet3Layout;
			outPipelineLayout = m_ComputePipelineLayout;
			return EResult::Success;
		}
		if (isCompute && hasTlas && maskedBits == kDefaultComputeSsboMask &&
			m_DescriptorSetLayouts[1] != VK_NULL_HANDLE && m_RaytracingSet3Layout != VK_NULL_HANDLE && m_RaytracingPipelineLayout != VK_NULL_HANDLE)
		{
			outSet1Layout = m_DescriptorSetLayouts[1];
			outSet3Layout = m_RaytracingSet3Layout;
			outPipelineLayout = m_RaytracingPipelineLayout;
			return EResult::Success;
		}
	}

	const VkShaderStageFlags allStages = VK_SHADER_STAGE_ALL;

	// 1. Set 1 레이아웃 조회/생성
	uint64 set1Key = 0ull;
	VkDescriptorSetLayout set1Layout = m_DescriptorSetLayouts[1];
	if (!set1Scalar)
	{
		set1Key = hashBytes(14695981039346656037ull, set1ArrayCounts.data(), set1ArrayCounts.size());
		if (auto it = m_Set1LayoutCache.find(set1Key); it != m_Set1LayoutCache.end())
		{
			set1Layout = it->second;
		}
		else
		{
			std::vector<VkDescriptorSetLayoutBinding> bindings;
			bindings.reserve(MATERIAL_SRV_COUNT + MATERIAL_SAMPLER_COUNT);
			for (uint32 i = 0; i < MATERIAL_SRV_COUNT; )
			{
				const uint32 count = (std::max)(1u, (std::min)(static_cast<uint32>(set1ArrayCounts[i]), MATERIAL_SRV_COUNT - i));
				VkDescriptorSetLayoutBinding b{};
				b.binding = BINDING_SHIFT_SRV + i;
				b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				b.descriptorCount = count;
				b.stageFlags = allStages;
				bindings.push_back(b);
				i += count;
			}
			for (uint32 i = 0; i < MATERIAL_SAMPLER_COUNT; ++i)
			{
				VkDescriptorSetLayoutBinding b{};
				b.binding = BINDING_SHIFT_SAMPLER + i;
				b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
				b.descriptorCount = 1u;
				b.stageFlags = allStages;
				bindings.push_back(b);
			}
			VkDescriptorSetLayoutCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			info.bindingCount = static_cast<uint32>(bindings.size());
			info.pBindings = bindings.data();
			VkDescriptorSetLayout created = VK_NULL_HANDLE;
			if (vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &created) != VK_SUCCESS)
				return EResult::Fail;
			m_Set1LayoutCache.emplace(set1Key, created);
			set1Layout = created;
		}
	}

	// 2. Set 3 레이아웃 조회/생성
	uint64 set3Key = 14695981039346656037ull;
	const uint32 flagsAndMask = maskedBits | (isCompute ? (1u << 24) : 0u) | (hasTlas ? (1u << 25) : 0u);
	set3Key = hashBytes(set3Key, &flagsAndMask, sizeof(flagsAndMask));
	set3Key = hashBytes(set3Key, set3ArrayCounts.data(), set3ArrayCounts.size());

	VkDescriptorSetLayout set3Layout = VK_NULL_HANDLE;
	if (set3Scalar && !isCompute && !hasTlas && maskedBits == 0u)
	{
		set3Layout = m_DescriptorSetLayouts[3];
	}
	else if (set3Scalar && isCompute && !hasTlas && maskedBits == kDefaultComputeSsboMask)
	{
		set3Layout = m_ComputeSet3Layout;
	}
	else if (set3Scalar && isCompute && hasTlas && maskedBits == kDefaultComputeSsboMask)
	{
		set3Layout = m_RaytracingSet3Layout;
	}
	else if (auto it = m_Set3LayoutCache.find(set3Key); it != m_Set3LayoutCache.end())
	{
		set3Layout = it->second;
	}
	else
	{
		std::vector<VkDescriptorSetLayoutBinding> bindings;
		bindings.reserve(2u + PASS_SRV_COUNT + PASS_SAMPLER_COUNT + (isCompute ? (COMPUTE_UAV_BUFFER_COUNT + COMPUTE_UAV_TEXTURE_COUNT) : 0u));

		for (uint32 i = 0; i < 2u; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_CBV + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			b.descriptorCount = 1u;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		for (uint32 i = 0; i < PASS_SRV_COUNT; )
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SRV + i;
			b.stageFlags = allStages;
			if (hasTlas && i == 13u)
			{
				b.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
				b.descriptorCount = 1u;
				bindings.push_back(b);
				++i;
			}
			else if ((maskedBits & (1u << i)) != 0u)
			{
				b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				b.descriptorCount = 1u;
				bindings.push_back(b);
				++i;
			}
			else
			{
				const uint32 count = (std::max)(1u, (std::min)(static_cast<uint32>(set3ArrayCounts[i]), PASS_SRV_COUNT - i));
				b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				b.descriptorCount = count;
				bindings.push_back(b);
				i += count;
			}
		}
		for (uint32 i = 0; i < PASS_SAMPLER_COUNT; ++i)
		{
			VkDescriptorSetLayoutBinding b{};
			b.binding = BINDING_SHIFT_SAMPLER + i;
			b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			b.descriptorCount = 1u;
			b.stageFlags = allStages;
			bindings.push_back(b);
		}
		if (isCompute)
		{
			for (uint32 i = 0; i < COMPUTE_UAV_BUFFER_COUNT; ++i)
			{
				VkDescriptorSetLayoutBinding b{};
				b.binding = BINDING_SHIFT_UAV + i;
				b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				b.descriptorCount = 1u;
				b.stageFlags = allStages;
				bindings.push_back(b);
			}
			for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
			{
				VkDescriptorSetLayoutBinding b{};
				b.binding = BINDING_SHIFT_UAV + 2u + i;
				b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				b.descriptorCount = 1u;
				b.stageFlags = allStages;
				bindings.push_back(b);
			}
		}

		VkDescriptorSetLayoutCreateInfo setInfo{};
		setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		setInfo.bindingCount = static_cast<uint32>(bindings.size());
		setInfo.pBindings = bindings.data();
		if (vkCreateDescriptorSetLayout(m_Device, &setInfo, nullptr, &set3Layout) != VK_SUCCESS)
			return EResult::Fail;
		m_Set3LayoutCache.emplace(set3Key, set3Layout);
	}

	// 3. PipelineLayout 조회/생성
	uint64 pipeKey = 14695981039346656037ull;
	pipeKey = hashBytes(pipeKey, &set1Key, sizeof(set1Key));
	pipeKey = hashBytes(pipeKey, &set3Key, sizeof(set3Key));

	VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
	if (auto it = m_PipelineLayoutCache.find(pipeKey); it != m_PipelineLayoutCache.end())
	{
		pipeLayout = it->second;
	}
	else
	{
		const VkDescriptorSetLayout setLayouts[BINDLESS_DESCRIPTOR_SET_COUNT] = {
			m_DescriptorSetLayouts[0],
			set1Layout,
			m_DescriptorSetLayouts[2],
			set3Layout,
			m_BindlessTextureSetLayout,
			m_BindlessBufferSetLayout
		};
		VkPushConstantRange bindlessPushRange{};
		bindlessPushRange.stageFlags = VK_SHADER_STAGE_ALL;
		bindlessPushRange.offset = 0u;
		bindlessPushRange.size = MAX_BINDLESS_ROOT_CONSTANTS * sizeof(uint32);

		VkPipelineLayoutCreateInfo pipeInfo{};
		pipeInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		pipeInfo.setLayoutCount = m_BindlessSupported ? BINDLESS_DESCRIPTOR_SET_COUNT : DESCRIPTOR_SET_COUNT;
		pipeInfo.pSetLayouts = setLayouts;
		pipeInfo.pushConstantRangeCount = m_BindlessSupported ? 1u : 0u;
		pipeInfo.pPushConstantRanges = m_BindlessSupported ? &bindlessPushRange : nullptr;
		if (vkCreatePipelineLayout(m_Device, &pipeInfo, nullptr, &pipeLayout) != VK_SUCCESS)
			return EResult::Fail;
		m_PipelineLayoutCache.emplace(pipeKey, pipeLayout);
	}

	outSet1Layout = set1Layout;
	outSet3Layout = set3Layout;
	outPipelineLayout = pipeLayout;
	return EResult::Success;
}

void VulkanRHI::DestroyDescriptorSetLayouts()
{
	if (!m_Device)
		return;
	for (auto& [key, pipeLayout] : m_PipelineLayoutCache)
	{
		if (pipeLayout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, pipeLayout, nullptr);
	}
	m_PipelineLayoutCache.clear();
	for (auto& [key, layout] : m_Set1LayoutCache)
	{
		if (layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, layout, nullptr);
	}
	m_Set1LayoutCache.clear();
	for (auto& [key, layout] : m_Set3LayoutCache)
	{
		if (layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, layout, nullptr);
	}
	m_Set3LayoutCache.clear();
	if (m_RaytracingPipelineLayout != VK_NULL_HANDLE)
	{
		vkDestroyPipelineLayout(m_Device, m_RaytracingPipelineLayout, nullptr);
		m_RaytracingPipelineLayout = VK_NULL_HANDLE;
	}
	if (m_ComputePipelineLayout != VK_NULL_HANDLE)
	{
		vkDestroyPipelineLayout(m_Device, m_ComputePipelineLayout, nullptr);
		m_ComputePipelineLayout = VK_NULL_HANDLE;
	}
	if (m_DefaultPipelineLayout != VK_NULL_HANDLE)
	{
		vkDestroyPipelineLayout(m_Device, m_DefaultPipelineLayout, nullptr);
		m_DefaultPipelineLayout = VK_NULL_HANDLE;
	}
	if (m_BindlessDescriptorPool != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorPool(m_Device, m_BindlessDescriptorPool, nullptr);
		m_BindlessDescriptorPool = VK_NULL_HANDLE;
		m_BindlessTextureSet = VK_NULL_HANDLE;
		m_BindlessBufferSet = VK_NULL_HANDLE;
	}
	if (m_BindlessBufferSetLayout != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorSetLayout(m_Device, m_BindlessBufferSetLayout, nullptr);
		m_BindlessBufferSetLayout = VK_NULL_HANDLE;
	}
	if (m_BindlessTextureSetLayout != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorSetLayout(m_Device, m_BindlessTextureSetLayout, nullptr);
		m_BindlessTextureSetLayout = VK_NULL_HANDLE;
	}
	if (m_RaytracingSet3Layout != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorSetLayout(m_Device, m_RaytracingSet3Layout, nullptr);
		m_RaytracingSet3Layout = VK_NULL_HANDLE;
	}
	if (m_ComputeSet3Layout != VK_NULL_HANDLE)
	{
		vkDestroyDescriptorSetLayout(m_Device, m_ComputeSet3Layout, nullptr);
		m_ComputeSet3Layout = VK_NULL_HANDLE;
	}
	for (VkDescriptorSetLayout& layout : m_DescriptorSetLayouts)
	{
		if (layout != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorSetLayout(m_Device, layout, nullptr);
			layout = VK_NULL_HANDLE;
		}
	}
}

EResult VulkanRHI::CreateFallbackResources()
{
	uint8 whitePixel[4] = { 255u, 255u, 255u, 255u };
	RHITextureDesc texDesc{};
	texDesc.width = 1u;
	texDesc.height = 1u;
	texDesc.mipLevels = 1u;
	texDesc.format = ETextureFormat::R8G8B8A8_UNORM;
	texDesc.dimension = ETextureDimension::Texture2D;
	texDesc.usage = ETextureUsage::Sampler;
	texDesc.data = whitePixel;
	texDesc.dataSize = sizeof(whitePixel);
	m_FallbackWhiteTexture = static_cast<VulkanTexture*>(CreateTexture(texDesc));
	if (!m_FallbackWhiteTexture)
		return EResult::Fail;

	{
		uint32 zeroUintPixel = 0u;
		RHITextureDesc uintDesc{};
		uintDesc.width = 1u;
		uintDesc.height = 1u;
		uintDesc.mipLevels = 1u;
		uintDesc.format = ETextureFormat::R32_UINT;
		uintDesc.dimension = ETextureDimension::Texture2D;
		uintDesc.usage = ETextureUsage::Sampler;
		uintDesc.data = &zeroUintPixel;
		uintDesc.dataSize = sizeof(zeroUintPixel);
		m_FallbackUint2DTexture = static_cast<VulkanTexture*>(CreateTexture(uintDesc));
		if (!m_FallbackUint2DTexture)
			return EResult::Fail;
	}

	{
		RHITextureDesc arrDesc = texDesc;
		arrDesc.dimension = ETextureDimension::Texture2DArray;
		arrDesc.arraySize = 1u;
		m_Fallback2DArrayTexture = static_cast<VulkanTexture*>(CreateTexture(arrDesc));
		if (!m_Fallback2DArrayTexture)
			return EResult::Fail;

		RHITextureDesc volDesc = texDesc;
		volDesc.dimension = ETextureDimension::Texture3D;
		volDesc.depth = 1u;
		volDesc.arraySize = 1u;
		m_Fallback3DTexture = static_cast<VulkanTexture*>(CreateTexture(volDesc));
		if (!m_Fallback3DTexture)
			return EResult::Fail;

		uint8 cubePixels[6 * 4] = {};
		RHITextureDesc cubeDesc = texDesc;
		cubeDesc.dimension = ETextureDimension::TextureCube;
		cubeDesc.arraySize = 6u;
		cubeDesc.data = cubePixels;
		cubeDesc.dataSize = sizeof(cubePixels);
		m_FallbackCubeTexture = static_cast<VulkanTexture*>(CreateTexture(cubeDesc));
		if (!m_FallbackCubeTexture)
			return EResult::Fail;
	}

	RHITextureDesc storageTexDesc{};
	storageTexDesc.width = 1u;
	storageTexDesc.height = 1u;
	storageTexDesc.mipLevels = 1u;
	storageTexDesc.format = ETextureFormat::R8G8B8A8_UNORM;
	storageTexDesc.dimension = ETextureDimension::Texture2D;
	storageTexDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
	m_FallbackStorageTexture = static_cast<VulkanTexture*>(CreateTexture(storageTexDesc));
	if (!m_FallbackStorageTexture)
		return EResult::Fail;

	// 미바인딩 u2..u5 STORAGE_IMAGE 슬롯용 더미 이미지를 GENERAL 레이아웃으로 1회 전환한다.
	{
		VkCommandBuffer cmd = VK_NULL_HANDLE;
		VkCommandBufferAllocateInfo cmdAlloc{};
		cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		cmdAlloc.commandPool = m_ImmediateCommandPool;
		cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cmdAlloc.commandBufferCount = 1;
		if (vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd) != VK_SUCCESS)
			return EResult::Fail;

		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd, &beginInfo);
		m_FallbackStorageTexture->TransitionLayout(cmd, VK_IMAGE_LAYOUT_GENERAL);
		vkEndCommandBuffer(cmd);

		VkSubmitInfo submitInfo{};
		submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submitInfo.commandBufferCount = 1;
		submitInfo.pCommandBuffers = &cmd;
		const bool ok = (vkQueueSubmit(m_GraphicsQueue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS) &&
			(vkQueueWaitIdle(m_GraphicsQueue) == VK_SUCCESS);
		vkFreeCommandBuffers(m_Device, m_ImmediateCommandPool, 1, &cmd);
		if (!ok)
			return EResult::Fail;
	}

	std::array<uint8, 256> zeros{};
	m_FallbackBuffer = static_cast<VulkanBuffer*>(CreateBuffer(zeros.data(), static_cast<uint32>(zeros.size()), 16u, ERHIBufferType::Upload));
	if (!m_FallbackBuffer)
		return EResult::Fail;

	SamplerDesc samplerDesc{};
	m_FallbackSampler = static_cast<VulkanSampler*>(CreateSampler(samplerDesc));
	if (!m_FallbackSampler)
		return EResult::Fail;

	if (m_BindlessSupported && m_BindlessTextureSet != VK_NULL_HANDLE)
	{
		VkDescriptorImageInfo sampInfo{};
		sampInfo.sampler = m_FallbackSampler->GetVkSampler();
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_SAMPLER + 0u;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		write.pImageInfo = &sampInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	}

	if (m_RayQuerySupported)
	{
		m_FallbackTLAS = VulkanAccelerationStructure::CreateEmptyTopLevelImmediate(this);
		if (!m_FallbackTLAS)
		{
			ENGINE_LOG_WARN("VulkanRHI: failed to create fallback empty TLAS; disabling RayQuery.");
			m_RayQuerySupported = false;
		}
	}

	return EResult::Success;
}

void VulkanRHI::DestroyFallbackResources()
{
	Safe_Release(m_FallbackTLAS);
	Safe_Release(m_FallbackStorageTexture);
	Safe_Release(m_FallbackCubeTexture);
	Safe_Release(m_Fallback3DTexture);
	Safe_Release(m_Fallback2DArrayTexture);
	Safe_Release(m_FallbackUint2DTexture);
	Safe_Release(m_FallbackWhiteTexture);
	Safe_Release(m_FallbackBuffer);
	Safe_Release(m_FallbackSampler);
}

VulkanTexture* VulkanRHI::GetFallbackTextureForDim(EVulkanImageDim dim) const
{
	switch (dim)
	{
	case EVulkanImageDim::Tex2DUint:
		return m_FallbackUint2DTexture ? m_FallbackUint2DTexture : m_FallbackWhiteTexture;
	case EVulkanImageDim::Tex2DArray:
		return m_Fallback2DArrayTexture ? m_Fallback2DArrayTexture : m_FallbackWhiteTexture;
	case EVulkanImageDim::Tex3D:
		return m_Fallback3DTexture ? m_Fallback3DTexture : m_FallbackWhiteTexture;
	case EVulkanImageDim::TexCube:
		return m_FallbackCubeTexture ? m_FallbackCubeTexture : m_FallbackWhiteTexture;
	default:
		return m_FallbackWhiteTexture;
	}
}

EResult VulkanRHI::CreateSwapchain(uint32 width, uint32 height)
{
	VkSurfaceCapabilitiesKHR caps{};
	if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_PhysicalDevice, m_Surface, &caps) != VK_SUCCESS)
		return EResult::Fail;

	uint32 formatCount = 0;
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_PhysicalDevice, m_Surface, &formatCount, nullptr);
	std::vector<VkSurfaceFormatKHR> formats(formatCount);
	vkGetPhysicalDeviceSurfaceFormatsKHR(m_PhysicalDevice, m_Surface, &formatCount, formats.data());

	VkSurfaceFormatKHR chosenFormat = formats[0];
	for (const auto& f : formats)
	{
		if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
			f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
		{
			chosenFormat = f;
			break;
		}
	}

	uint32 modeCount = 0;
	vkGetPhysicalDeviceSurfacePresentModesKHR(m_PhysicalDevice, m_Surface, &modeCount, nullptr);
	std::vector<VkPresentModeKHR> modes(modeCount);
	vkGetPhysicalDeviceSurfacePresentModesKHR(m_PhysicalDevice, m_Surface, &modeCount, modes.data());

	VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
	if (!m_VSyncEnabled)
	{
		for (VkPresentModeKHR m : modes)
		{
			if (m == VK_PRESENT_MODE_IMMEDIATE_KHR)
			{
				chosenMode = m;
				break;
			}
			if (m == VK_PRESENT_MODE_MAILBOX_KHR)
				chosenMode = m;
		}
	}

	VkExtent2D extent{};
	if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.height != UINT32_MAX &&
		caps.currentExtent.width > 0 && caps.currentExtent.height > 0)
	{
		extent = caps.currentExtent;
	}
	else
	{
		extent.width = std::clamp(width, (std::max)(1u, caps.minImageExtent.width), (std::max)(1u, caps.maxImageExtent.width));
		extent.height = std::clamp(height, (std::max)(1u, caps.minImageExtent.height), (std::max)(1u, caps.maxImageExtent.height));
	}

	uint32 imageCount = (std::max)(caps.minImageCount, MAX_FRAMES_IN_FLIGHT);
	if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount)
		imageCount = caps.maxImageCount;

	VkSwapchainCreateInfoKHR createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	createInfo.surface = m_Surface;
	createInfo.minImageCount = imageCount;
	createInfo.imageFormat = chosenFormat.format;
	createInfo.imageColorSpace = chosenFormat.colorSpace;
	createInfo.imageExtent = extent;
	createInfo.imageArrayLayers = 1;
	createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	createInfo.preTransform = caps.currentTransform;
	createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	createInfo.presentMode = chosenMode;
	createInfo.clipped = VK_TRUE;
	createInfo.oldSwapchain = VK_NULL_HANDLE;

	if (vkCreateSwapchainKHR(m_Device, &createInfo, nullptr, &m_Swapchain) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: vkCreateSwapchainKHR failed.");
		return EResult::Fail;
	}

	uint32 actualImageCount = 0;
	vkGetSwapchainImagesKHR(m_Device, m_Swapchain, &actualImageCount, nullptr);
	std::vector<VkImage> images(actualImageCount);
	vkGetSwapchainImagesKHR(m_Device, m_Swapchain, &actualImageCount, images.data());

	m_SwapchainFormat = chosenFormat.format;
	m_SwapchainExtent = extent;
	m_SwapChainWidth = extent.width;
	m_SwapChainHeight = extent.height;
	m_SwapChainBufferCount = (std::min)(actualImageCount, static_cast<uint32>(MAX_SWAPCHAIN_BUFFERS));

	m_SwapchainTextures.reserve(actualImageCount);
	m_RenderFinishedSemaphores.resize(actualImageCount, VK_NULL_HANDLE);

	VkSemaphoreCreateInfo semInfo{};
	semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

	for (uint32 i = 0; i < actualImageCount; ++i)
	{
		VkImageViewCreateInfo viewInfo{};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = images[i];
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
		viewInfo.format = m_SwapchainFormat;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = 1;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = 1;

		VkImageView view = VK_NULL_HANDLE;
		if (vkCreateImageView(m_Device, &viewInfo, nullptr, &view) != VK_SUCCESS)
			return EResult::Fail;

		VulkanTextureDesc texDesc{};
		texDesc.width = extent.width;
		texDesc.height = extent.height;
		texDesc.mipLevels = 1;
		texDesc.format = FromVkFormat(m_SwapchainFormat);
		if (texDesc.format == ETextureFormat::UNKNOWN)
			texDesc.format = ETextureFormat::B8G8R8A8_UNORM;
		texDesc.dimension = ETextureDimension::Texture2D;
		texDesc.usage = ETextureUsage::RenderTarget;
		texDesc.nativeImage = images[i];
		texDesc.nativeImageView = view;
		texDesc.nativeFormat = m_SwapchainFormat;
		texDesc.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VulkanTexture* tex = VulkanTexture::Create(this, texDesc, false);
		if (!tex)
		{
			vkDestroyImageView(m_Device, view, nullptr);
			return EResult::Fail;
		}
		m_SwapchainTextures.push_back(tex);
		if (i < MAX_SWAPCHAIN_BUFFERS)
			m_SwapChainBuffers[i] = tex;

		if (vkCreateSemaphore(m_Device, &semInfo, nullptr, &m_RenderFinishedSemaphores[i]) != VK_SUCCESS)
			return EResult::Fail;
	}

	m_BackBuffer = m_SwapchainTextures.empty() ? nullptr : m_SwapchainTextures[0];
	m_SwapchainOutOfDate = false;
	return EResult::Success;
}

void VulkanRHI::DestroySwapchain()
{
	m_BackBuffer = nullptr;
	for (uint32 i = 0; i < MAX_SWAPCHAIN_BUFFERS; ++i)
		m_SwapChainBuffers[i] = nullptr;

	for (VkSemaphore sem : m_RenderFinishedSemaphores)
	{
		if (sem != VK_NULL_HANDLE && m_Device != VK_NULL_HANDLE)
			vkDestroySemaphore(m_Device, sem, nullptr);
	}
	m_RenderFinishedSemaphores.clear();

	for (VulkanTexture* tex : m_SwapchainTextures)
		Safe_Release(tex);
	m_SwapchainTextures.clear();

	// 스왑체인 이미지 뷰가 지연 해제 큐에 들어갔을 수 있으므로 vkDestroySwapchainKHR 전에 비운다(호출 전 vkDeviceWaitIdle 보장).
	for (auto& frame : m_Frames)
		FlushDeferredReleases(frame);

	if (m_Swapchain != VK_NULL_HANDLE && m_Device != VK_NULL_HANDLE)
	{
		vkDestroySwapchainKHR(m_Device, m_Swapchain, nullptr);
		m_Swapchain = VK_NULL_HANDLE;
	}
	m_SwapChainBufferCount = 0;
}

EResult VulkanRHI::CreateFrameSyncObjects()
{
	VkSemaphoreCreateInfo semInfo{};
	semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

	VkFenceCreateInfo fenceInfo{};
	fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

	std::vector<VkDescriptorPoolSize> poolSizes = {
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 4096u },
		{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4096u },
		{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 32768u },
		{ VK_DESCRIPTOR_TYPE_SAMPLER, 16384u },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2048u }
	};
	if (m_RayQuerySupported)
		poolSizes.push_back({ VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 256u });

	VkDescriptorPoolCreateInfo descPoolInfo{};
	descPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	descPoolInfo.maxSets = 4096u;
	descPoolInfo.poolSizeCount = static_cast<uint32>(poolSizes.size());
	descPoolInfo.pPoolSizes = poolSizes.data();

	for (auto& frame : m_Frames)
	{
		VkCommandPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = m_GraphicsQueueFamilyIndex;
		if (vkCreateCommandPool(m_Device, &poolInfo, nullptr, &frame.CommandPool) != VK_SUCCESS)
			return EResult::Fail;

		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = frame.CommandPool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 1;
		if (vkAllocateCommandBuffers(m_Device, &allocInfo, &frame.CommandBuffer) != VK_SUCCESS)
			return EResult::Fail;

		if (vkCreateDescriptorPool(m_Device, &descPoolInfo, nullptr, &frame.DescriptorPool) != VK_SUCCESS)
			return EResult::Fail;

		if (vkCreateSemaphore(m_Device, &semInfo, nullptr, &frame.ImageAvailable) != VK_SUCCESS ||
			vkCreateFence(m_Device, &fenceInfo, nullptr, &frame.InFlightFence) != VK_SUCCESS)
			return EResult::Fail;

		if (m_TimestampQueriesSupported)
		{
			VkQueryPoolCreateInfo qpInfo{};
			qpInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			qpInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
			qpInfo.queryCount = MAX_TIMESTAMP_QUERIES;
			if (vkCreateQueryPool(m_Device, &qpInfo, nullptr, &frame.TimestampQueryPool) != VK_SUCCESS)
			{
				ENGINE_LOG_WARN("VulkanRHI: failed to create timestamp VkQueryPool; disabling GPU timestamps.");
				frame.TimestampQueryPool = VK_NULL_HANDLE;
				m_TimestampQueriesSupported = false;
			}
		}
	}

	return EResult::Success;
}

void VulkanRHI::DestroyFrameSyncObjects()
{
	if (!m_Device)
		return;

	for (auto& frame : m_Frames)
	{
		if (frame.TimestampQueryPool != VK_NULL_HANDLE)
		{
			vkDestroyQueryPool(m_Device, frame.TimestampQueryPool, nullptr);
			frame.TimestampQueryPool = VK_NULL_HANDLE;
		}
		frame.RecordedQueryCount = 0u;
		frame.CompletedPassQueries.clear();
		if (frame.InFlightFence != VK_NULL_HANDLE)
		{
			vkDestroyFence(m_Device, frame.InFlightFence, nullptr);
			frame.InFlightFence = VK_NULL_HANDLE;
		}
		if (frame.ImageAvailable != VK_NULL_HANDLE)
		{
			vkDestroySemaphore(m_Device, frame.ImageAvailable, nullptr);
			frame.ImageAvailable = VK_NULL_HANDLE;
		}
		if (frame.DescriptorPool != VK_NULL_HANDLE)
		{
			vkDestroyDescriptorPool(m_Device, frame.DescriptorPool, nullptr);
			frame.DescriptorPool = VK_NULL_HANDLE;
		}
		if (frame.CommandPool != VK_NULL_HANDLE)
		{
			vkDestroyCommandPool(m_Device, frame.CommandPool, nullptr);
			frame.CommandPool = VK_NULL_HANDLE;
		}
		frame.CommandBuffer = VK_NULL_HANDLE;
	}
}

void VulkanRHI::InitializeCapabilities()
{
	m_Capabilities = RHICapabilities{};
	VkPhysicalDeviceProperties props{};
	vkGetPhysicalDeviceProperties(m_PhysicalDevice, &props);
	m_Capabilities.AdapterName = Unicode::Utf8ToWide(props.deviceName);
	// 4a~4d 범위: Compute, 인스턴싱, 동적 정점 버퍼, Storage Texture UAV, 리드백, 선택적 Bindless 및 Inline RayQuery 지원.
	m_Capabilities.SupportsCompute = true;
	m_Capabilities.SupportsInstancing = true;
	m_Capabilities.SupportsIndirectDraw = true;
	m_Capabilities.SupportsDynamicVertexBuffers = true;
	m_Capabilities.SupportsStorageTextures = true;
	m_Capabilities.SupportsTextureReadback = true;
	m_Capabilities.SupportsAdvancedDeferredPasses = true;
	m_Capabilities.SupportsDescriptorIndexing = m_BindlessSupported;
	m_Capabilities.SupportsBindlessResources = m_BindlessSupported;
	m_Capabilities.SupportsRaytracing = m_RayQuerySupported;
	m_Capabilities.SupportsInlineRaytracing = m_RayQuerySupported;
	m_Capabilities.SupportsAsyncCompute = m_HasDedicatedComputeQueue;
	m_Capabilities.SupportsCopyQueue = m_HasDedicatedTransferQueue;
	m_Capabilities.SupportsEnhancedBarriers = true; // Vulkan 1.3 Synchronization2 (vkCmdPipelineBarrier2)
	m_Capabilities.SupportsTimestampQueries = m_TimestampQueriesSupported;
	m_Capabilities.SupportsMemoryBudgetQuery = m_MemoryBudgetSupported;
	m_Capabilities.SupportsPipelineCache = (m_PipelineCache != VK_NULL_HANDLE);
	m_Capabilities.SupportsTransientHeapAliasing = (m_Device != VK_NULL_HANDLE);
	m_Capabilities.RaytracingTier = m_RayQuerySupported ? 11u : 0u;
	m_Capabilities.HighestShaderModel = m_RayQuerySupported ? 0x65u : 0x60u;
	m_Capabilities.MaxComputeWorkGroupInvocations = props.limits.maxComputeWorkGroupInvocations;

	ENGINE_LOG_INFO("Vulkan Explicit RHI 2.0: sync2=true, asyncCompute={}, copyQueue={}, timestamps={}, memoryBudget={}, pipelineCache={}",
		m_HasDedicatedComputeQueue, m_HasDedicatedTransferQueue, m_TimestampQueriesSupported,
		m_MemoryBudgetSupported, m_PipelineCache != VK_NULL_HANDLE);
}

void VulkanRHI::FlushDeferredReleases(FrameSync& frame)
{
	if (m_Device != VK_NULL_HANDLE)
	{
		for (VkPipeline pipeline : frame.DeferredPipelines)
		{
			if (pipeline != VK_NULL_HANDLE)
				vkDestroyPipeline(m_Device, pipeline, nullptr);
		}
		for (VkShaderModule module : frame.DeferredShaderModules)
		{
			if (module != VK_NULL_HANDLE)
				vkDestroyShaderModule(m_Device, module, nullptr);
		}
		for (VkSampler sampler : frame.DeferredSamplers)
		{
			if (sampler != VK_NULL_HANDLE)
				vkDestroySampler(m_Device, sampler, nullptr);
		}
		for (const auto& entry : frame.DeferredImages)
		{
			for (VkImageView view : entry.Views)
			{
				if (view != VK_NULL_HANDLE)
					vkDestroyImageView(m_Device, view, nullptr);
			}
			if (entry.Image != VK_NULL_HANDLE)
				vkDestroyImage(m_Device, entry.Image, nullptr);
			if (entry.Memory != VK_NULL_HANDLE)
				vkFreeMemory(m_Device, entry.Memory, nullptr);
		}
		for (const auto& entry : frame.DeferredAS)
		{
			if (entry.Handle != VK_NULL_HANDLE && m_RaytracingFn.DestroyAS)
				m_RaytracingFn.DestroyAS(m_Device, entry.Handle, nullptr);
			if (entry.Buffer != VK_NULL_HANDLE)
				vkDestroyBuffer(m_Device, entry.Buffer, nullptr);
			if (entry.Memory != VK_NULL_HANDLE)
				vkFreeMemory(m_Device, entry.Memory, nullptr);
		}
		for (const auto& entry : frame.DeferredBuffers)
		{
			if (entry.Buffer != VK_NULL_HANDLE)
				vkDestroyBuffer(m_Device, entry.Buffer, nullptr);
			if (entry.Memory != VK_NULL_HANDLE)
				vkFreeMemory(m_Device, entry.Memory, nullptr);
		}
	}
	frame.DeferredPipelines.clear();
	frame.DeferredShaderModules.clear();
	frame.DeferredSamplers.clear();
	frame.DeferredImages.clear();
	frame.DeferredAS.clear();
	frame.DeferredBuffers.clear();

	for (uint32 idx : frame.DeferredFreeBindlessTextures)
		m_FreeBindlessTextureSlots.push_back(idx);
	frame.DeferredFreeBindlessTextures.clear();

	for (uint32 idx : frame.DeferredFreeBindlessBuffers)
		m_FreeBindlessBufferSlots.push_back(idx);
	frame.DeferredFreeBindlessBuffers.clear();

	for (uint32 idx : frame.DeferredFreeBindlessStorageImages)
		m_FreeBindlessStorageImageSlots.push_back(idx);
	frame.DeferredFreeBindlessStorageImages.clear();

	for (uint32 idx : frame.DeferredFreeBindlessSamplers)
		m_FreeBindlessSamplerSlots.push_back(idx);
	frame.DeferredFreeBindlessSamplers.clear();
}

void VulkanRHI::Free()
{
	m_ShuttingDown = true;
	if (m_Device != VK_NULL_HANDLE)
		vkDeviceWaitIdle(m_Device);

	DestroyExplicitRHI();
	SavePipelineCache();
	if (m_PipelineCache != VK_NULL_HANDLE && m_Device != VK_NULL_HANDLE)
	{
		vkDestroyPipelineCache(m_Device, m_PipelineCache, nullptr);
		m_PipelineCache = VK_NULL_HANDLE;
	}

	m_MaterialSamplers.fill(nullptr);
	m_PassSamplers.fill(nullptr);
	m_BoundInstanceBuffer = nullptr;
	m_BoundInstanceOffset = 0;
	m_ComputeStorageBuffers.fill(nullptr);
	m_ComputeStorageTextures.fill(nullptr);
	m_ComputeStorageTextureMips.fill(0u);
	m_ComputeAccelerationStructure = nullptr;
	m_ComputeAccelerationStructureSlot = UINT32_MAX;
	m_LastBoundGraphicsLayout = VK_NULL_HANDLE;
	m_LastBoundComputeLayout = VK_NULL_HANDLE;
	m_LastBoundGraphicsSet1Layout = VK_NULL_HANDLE;
	m_LastBoundComputeSet1Layout = VK_NULL_HANDLE;
	m_LastGraphicsDescriptorPipeline = nullptr;
	m_LastComputeDescriptorPipeline = nullptr;

	DestroyFallbackResources();

	// m_BackBuffer는 m_SwapchainTextures를 가리키는 비소유 포인터이므로 RHI::Free() 전에 비운다.
	m_BackBuffer = nullptr;
	RHI::Free();

	DestroySwapchain();
	for (auto& frame : m_Frames)
		FlushDeferredReleases(frame);
	DestroyFrameSyncObjects();

	if (m_Device != VK_NULL_HANDLE)
	{
		if (m_ImmediateCommandPool != VK_NULL_HANDLE)
		{
			vkDestroyCommandPool(m_Device, m_ImmediateCommandPool, nullptr);
			m_ImmediateCommandPool = VK_NULL_HANDLE;
		}
		DestroyDescriptorSetLayouts();
		vkDestroyDevice(m_Device, nullptr);
		m_Device = VK_NULL_HANDLE;
	}

	if (m_Surface != VK_NULL_HANDLE && m_Instance != VK_NULL_HANDLE)
	{
		vkDestroySurfaceKHR(m_Instance, m_Surface, nullptr);
		m_Surface = VK_NULL_HANDLE;
	}

	if (m_DebugMessenger != VK_NULL_HANDLE && m_Instance != VK_NULL_HANDLE)
	{
		auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
			vkGetInstanceProcAddr(m_Instance, "vkDestroyDebugUtilsMessengerEXT"));
		if (destroyMessenger)
			destroyMessenger(m_Instance, m_DebugMessenger, nullptr);
		m_DebugMessenger = VK_NULL_HANDLE;
	}

	if (m_Instance != VK_NULL_HANDLE)
	{
		vkDestroyInstance(m_Instance, nullptr);
		m_Instance = VK_NULL_HANDLE;
	}
}
#pragma endregion

#pragma region Helpers
bool VulkanRHI::FindMemoryType(uint32 typeFilter, VkMemoryPropertyFlags properties, uint32& outIndex) const
{
	VkPhysicalDeviceMemoryProperties memProps{};
	vkGetPhysicalDeviceMemoryProperties(m_PhysicalDevice, &memProps);
	for (uint32 i = 0; i < memProps.memoryTypeCount; ++i)
	{
		if ((typeFilter & (1u << i)) != 0 &&
			(memProps.memoryTypes[i].propertyFlags & properties) == properties)
		{
			outIndex = i;
			return true;
		}
	}
	return false;
}

EResult VulkanRHI::WaitForGPU()
{
	if (!m_Device)
		return EResult::Fail;
	return (vkDeviceWaitIdle(m_Device) == VK_SUCCESS) ? EResult::Success : EResult::Fail;
}

EResult VulkanRHI::RecreateSwapchain(uint32 width, uint32 height)
{
	if (!m_Device || width == 0 || height == 0)
		return EResult::InvalidArgument;
	vkDeviceWaitIdle(m_Device);
	DestroySwapchain();
	return CreateSwapchain(width, height);
}
#pragma endregion

#pragma region Frame & Presentation
EResult VulkanRHI::Resize(uint32 width, uint32 height)
{
	if (width == 0 || height == 0)
		return EResult::Success;
	if (m_FrameRecording || m_DynamicRenderingActive)
		return EResult::AccessDenied;
	return RecreateSwapchain(width, height);
}

bool VulkanRHI::SupportsVSync(bool) const
{
	return m_Swapchain != VK_NULL_HANDLE;
}

EResult VulkanRHI::SetVSync(bool enabled)
{
	if (m_FrameRecording || m_DynamicRenderingActive)
		return EResult::AccessDenied;
	if (m_VSyncEnabled == enabled)
		return EResult::Success;
	m_VSyncEnabled = enabled;
	return RecreateSwapchain(m_SwapChainWidth, m_SwapChainHeight);
}

EResult VulkanRHI::BeginFrame()
{
	if (!m_Device || !m_Swapchain || m_FrameRecording)
		return EResult::Fail;

	if (m_SwapchainOutOfDate)
	{
		if (IsFailure(RecreateSwapchain(m_SwapChainWidth, m_SwapChainHeight)))
			return EResult::Fail;
	}

	FrameSync& frame = m_Frames[m_CurrentFrameSlot];
	if (vkWaitForFences(m_Device, 1, &frame.InFlightFence, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
		return EResult::Fail;

	FlushDeferredReleases(frame);

	// 완료된 프레임 슬롯의 GPU 타임스탬프 쿼리 결과 회수 (InFlightFence 대기 완료 후 비차단 회수)
	if (m_TimestampQueriesSupported && frame.TimestampQueryPool != VK_NULL_HANDLE && frame.RecordedQueryCount > 0u)
	{
		std::vector<uint64> timestamps(frame.RecordedQueryCount, 0ull);
		const VkResult queryRes = vkGetQueryPoolResults(
			m_Device,
			frame.TimestampQueryPool,
			0u,
			frame.RecordedQueryCount,
			timestamps.size() * sizeof(uint64),
			timestamps.data(),
			sizeof(uint64),
			VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
		if (queryRes == VK_SUCCESS)
		{
			++m_TimestampReadbackIndex;
			for (const auto& passQuery : frame.CompletedPassQueries)
			{
				if (passQuery.startIndex < frame.RecordedQueryCount && passQuery.endIndex < frame.RecordedQueryCount)
				{
					const uint64 start = timestamps[passQuery.startIndex];
					const uint64 end = timestamps[passQuery.endIndex];
					if (end >= start)
					{
						const f32 ms = static_cast<f32>(static_cast<f64>(end - start) * static_cast<f64>(m_TimestampPeriodNs) * 1e-6);
						m_LastGPUTimestampResults[passQuery.passName] = { ms, m_TimestampReadbackIndex };
					}
				}
			}
			std::erase_if(m_LastGPUTimestampResults, [this](const auto& entry)
			{
				return m_TimestampReadbackIndex - entry.second.ReadbackIndex > TIMESTAMP_RESULT_RETENTION;
			});
		}
		frame.RecordedQueryCount = 0u;
		frame.CompletedPassQueries.clear();
	}
	m_TimestampQueryCount = 0u;
	m_ActivePassQueries.clear();
	m_OpenPassQueries.clear();
	m_OpenTimestampCount = 0u;

	VkResult acquireRes = vkAcquireNextImageKHR(
		m_Device, m_Swapchain, UINT64_MAX, frame.ImageAvailable, VK_NULL_HANDLE, &m_AcquiredImageIndex);
	if (acquireRes == VK_ERROR_OUT_OF_DATE_KHR)
	{
		if (IsFailure(RecreateSwapchain(m_SwapChainWidth, m_SwapChainHeight)))
			return EResult::Fail;
		acquireRes = vkAcquireNextImageKHR(
			m_Device, m_Swapchain, UINT64_MAX, frame.ImageAvailable, VK_NULL_HANDLE, &m_AcquiredImageIndex);
	}
	if (acquireRes != VK_SUCCESS && acquireRes != VK_SUBOPTIMAL_KHR)
		return EResult::Fail;

	if (vkResetCommandPool(m_Device, frame.CommandPool, 0) != VK_SUCCESS)
		return EResult::Fail;

	if (vkResetDescriptorPool(m_Device, frame.DescriptorPool, 0) != VK_SUCCESS)
		return EResult::Fail;

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if (vkBeginCommandBuffer(frame.CommandBuffer, &beginInfo) != VK_SUCCESS)
		return EResult::Fail;

	if (m_TimestampQueriesSupported && frame.TimestampQueryPool != VK_NULL_HANDLE)
		vkCmdResetQueryPool(frame.CommandBuffer, frame.TimestampQueryPool, 0u, MAX_TIMESTAMP_QUERIES);

	m_ActiveCommandBuffer = frame.CommandBuffer;
	m_BackBuffer = m_SwapchainTextures[m_AcquiredImageIndex];
	m_CurrentBackBufferIndex = m_CurrentFrameSlot;
	m_CurrentPipeline = nullptr;

	// 프레임별 동적 링 버퍼 커서 및 일시 바인딩 초기화
	m_DynamicBufferCursor = 0;
	m_DynamicInstancePageIndex = 0;
	m_DynamicInstanceBufferCursor = 0;
	ResetDynamicVertexBindings();
	for (uint32 slot = 0; slot < MAX_CONSTANT_BUFFER_SLOTS; ++slot)
	{
		if (m_ConstantBuffers[slot].isDynamic)
		{
			m_ConstantBuffers[slot].buffer = nullptr;
			m_ConstantBuffers[slot].offset = 0;
			m_ConstantBuffers[slot].isDynamic = false;
			m_ConstantBufferSizes[slot] = 0;
		}
	}
	m_BoundInstanceBuffer = nullptr;
	m_BoundInstanceOffset = 0;
	m_ComputeStorageBuffers.fill(nullptr);
	m_ComputeStorageTextures.fill(nullptr);
	m_ComputeStorageTextureMips.fill(0u);
	m_ComputeAccelerationStructure = nullptr;
	m_ComputeAccelerationStructureSlot = UINT32_MAX;
	m_LastBoundGraphicsLayout = VK_NULL_HANDLE;
	m_LastBoundComputeLayout = VK_NULL_HANDLE;
	m_LastBoundGraphicsSet1Layout = VK_NULL_HANDLE;
	m_LastBoundComputeSet1Layout = VK_NULL_HANDLE;
	m_LastGraphicsDescriptorPipeline = nullptr;
	m_LastComputeDescriptorPipeline = nullptr;
	m_BindlessGraphicsBound = false;
	m_BindlessComputeBound = false;
	m_BindlessConstantsDirty = true;
	m_ExplicitBindlessConstants = false;
	for (auto& c : m_BindlessRootConstants) c = INVALID_BINDLESS_INDEX;
	m_DirtySetMask = 0xFu;
	m_DirtyComputeSetMask = 0xFu;
	m_DirtyOffsetMask = 0xFu;
	m_DirtyComputeOffsetMask = 0xFu;
	m_CachedGraphicsSets.fill(VK_NULL_HANDLE);
	m_CachedComputeSets.fill(VK_NULL_HANDLE);
	m_CachedGraphicsCbvBufs.fill(nullptr);
	m_CachedComputeCbvBufs.fill(nullptr);
	m_SampledTexturesDirty = true;
	m_LastBoundIndexBuffer = VK_NULL_HANDLE;
	m_DynamicRenderingSuspended = false;
	m_FrameRecording = true;
	if (m_PrimaryCommandList)
		m_PrimaryCommandList->SyncPrimaryWrapperCommandBuffer(m_ActiveCommandBuffer, true);
	return EResult::Success;
}

EResult VulkanRHI::EndFrame()
{
	if (!m_Device || !m_FrameRecording || !m_ActiveCommandBuffer)
		return EResult::Fail;

	if (m_DynamicRenderingActive || m_DynamicRenderingSuspended)
		EndRenderPass();

	if (m_AcquiredImageIndex < m_SwapchainTextures.size() && m_SwapchainTextures[m_AcquiredImageIndex])
		m_SwapchainTextures[m_AcquiredImageIndex]->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

	if (vkEndCommandBuffer(m_ActiveCommandBuffer) != VK_SUCCESS)
	{
		m_FrameRecording = false;
		m_ActiveCommandBuffer = VK_NULL_HANDLE;
		if (m_PrimaryCommandList)
			m_PrimaryCommandList->SyncPrimaryWrapperCommandBuffer(VK_NULL_HANDLE, false);
		return EResult::Fail;
	}

	FrameSync& frame = m_Frames[m_CurrentFrameSlot];
	if (m_TimestampQueriesSupported && m_TimestampQueryCount > 0u)
	{
		frame.RecordedQueryCount = m_TimestampQueryCount;
		frame.CompletedPassQueries = m_ActivePassQueries;
	}
	else
	{
		frame.RecordedQueryCount = 0u;
		frame.CompletedPassQueries.clear();
	}
	VkSemaphore renderFinished = m_RenderFinishedSemaphores[m_AcquiredImageIndex];
	const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.waitSemaphoreCount = 1;
	submitInfo.pWaitSemaphores = &frame.ImageAvailable;
	submitInfo.pWaitDstStageMask = &waitStage;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &frame.CommandBuffer;
	submitInfo.signalSemaphoreCount = 1;
	submitInfo.pSignalSemaphores = &renderFinished;

	m_FrameRecording = false;
	m_ActiveCommandBuffer = VK_NULL_HANDLE;
	if (m_PrimaryCommandList)
		m_PrimaryCommandList->SyncPrimaryWrapperCommandBuffer(VK_NULL_HANDLE, false);

	// 실제 제출 직전에 펜스를 리셋하여, 앞선 EndCommandBuffer 실패 시 다음 프레임 vkWaitForFences 데드락을 방지한다.
	if (vkResetFences(m_Device, 1, &frame.InFlightFence) != VK_SUCCESS)
		return EResult::Fail;

	const VkResult submitRes = vkQueueSubmit(m_GraphicsQueue, 1, &submitInfo, frame.InFlightFence);
	if (submitRes != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI: EndFrame vkQueueSubmit failed (VkResult={}).", static_cast<int32>(submitRes));
		return EResult::Fail;
	}

	VkPresentInfoKHR presentInfo{};
	presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	presentInfo.waitSemaphoreCount = 1;
	presentInfo.pWaitSemaphores = &renderFinished;
	presentInfo.swapchainCount = 1;
	presentInfo.pSwapchains = &m_Swapchain;
	presentInfo.pImageIndices = &m_AcquiredImageIndex;

	const VkResult presentRes = vkQueuePresentKHR(m_GraphicsQueue, &presentInfo);
	if (presentRes == VK_ERROR_OUT_OF_DATE_KHR || presentRes == VK_SUBOPTIMAL_KHR)
		m_SwapchainOutOfDate = true;
	else if (presentRes != VK_SUCCESS)
		return EResult::Fail;

	m_CurrentFrameSlot = (m_CurrentFrameSlot + 1u) % MAX_FRAMES_IN_FLIGHT;
	return EResult::Success;
}
#pragma endregion

#pragma region Create Resources
RHIBuffer* VulkanRHI::CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type)
{
	RHIBufferDesc desc{};
	desc.bufferType = type;
	// 동적 CBV 링 버퍼는 끝 오프셋에서도 UNIFORM_BUFFER_DYNAMIC 범위(m_DynamicUboBindRange)가
	// 버퍼 크기를 초과하지 않도록(VUID-vkCmdBindDescriptorSets-pDynamicOffsets-01971) 패딩을 확보한다.
	desc.size = (type == ERHIBufferType::Upload && data == nullptr && size == DYNAMIC_CONSTANT_BUFFER_SIZE)
		? (size + m_DynamicUboBindRange) : size;
	desc.stride = stride;
	desc.initialData = data;
	return VulkanBuffer::Create(this, desc);
}

RHIBuffer* VulkanRHI::CreateVertexBuffer(void* data, uint32 size, uint32 stride)
{
	return CreateBuffer(data, size, stride, ERHIBufferType::Vertex);
}

RHIBuffer* VulkanRHI::CreateIndexBuffer(void* data, uint32 size, uint32 stride)
{
	return CreateBuffer(data, size, stride, ERHIBufferType::Index);
}

RHITexture* VulkanRHI::CreateTextureFromFile(const char*)
{
	return nullptr;
}

RHITexture* VulkanRHI::CreateTextureFromFile(const wchar_t*)
{
	return nullptr;
}

RHITexture* VulkanRHI::CreateTexture(const RHITextureDesc& desc)
{
	VulkanTextureDesc vkDesc{};
	static_cast<RHITextureDesc&>(vkDesc) = desc;
	VulkanTexture* tex = VulkanTexture::Create(this, vkDesc, true);
	if (!tex)
		return nullptr;

	if (desc.data != nullptr)
	{
		if (IsFailure(UploadTextureData(tex, desc, 0u, 0u)))
		{
			Safe_Release(tex);
			return nullptr;
		}
	}
	return tex;
}

RHITexture* VulkanRHI::CreateTextureFromNativeHandle(void*)
{
	return nullptr;
}

EResult VulkanRHI::UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX, uint32 dstY)
{
	if (!m_Device || !m_GraphicsQueue || !m_ImmediateCommandPool || !texture || !desc.data)
		return EResult::InvalidArgument;

	auto* vkTex = dynamic_cast<VulkanTexture*>(texture);
	if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	const ETextureFormat fmt = texture->GetFormat();
	const bool isBC =
		fmt == ETextureFormat::BC1_RGBA_UNORM || fmt == ETextureFormat::BC1_RGBA_UNORM_SRGB ||
		fmt == ETextureFormat::BC2_RGBA_UNORM || fmt == ETextureFormat::BC2_RGBA_UNORM_SRGB ||
		fmt == ETextureFormat::BC3_RGBA_UNORM || fmt == ETextureFormat::BC3_RGBA_UNORM_SRGB ||
		fmt == ETextureFormat::BC4_R_UNORM || fmt == ETextureFormat::BC5_RG_UNORM ||
		fmt == ETextureFormat::BC6H_RGB_FLOAT || fmt == ETextureFormat::BC6H_RGB_UFLOAT ||
		fmt == ETextureFormat::BC7_RGBA_UNORM || fmt == ETextureFormat::BC7_RGBA_UNORM_SRGB;

	const uint32 bcBlockBytes =
		(fmt == ETextureFormat::BC1_RGBA_UNORM || fmt == ETextureFormat::BC1_RGBA_UNORM_SRGB || fmt == ETextureFormat::BC4_R_UNORM)
		? 8u : 16u;
	const uint32 bpp = isBC ? 0u : GetTextureFormatBytesPerPixel(fmt);
	if (!isBC && bpp == 0u)
		return EResult::InvalidArgument;

	const uint32 copyW = (desc.width > 0u) ? desc.width : texture->GetWidth();
	const uint32 copyH = (desc.height > 0u) ? desc.height : texture->GetHeight();
	const bool is3D = (texture->GetDimension() == ETextureDimension::Texture3D);
	const uint32 copyD = is3D ? ((desc.depth > 0u) ? desc.depth : (std::max)(1u, texture->GetDepth())) : 1u;
	const uint32 arraySlices = is3D ? 1u : ((desc.arraySize > 0u) ? desc.arraySize : (std::max)(1u, texture->GetArraySize()));
	const uint32 mipLevels = (desc.mipLevels > 0u) ? (std::min)(desc.mipLevels, (std::max)(1u, texture->GetMipLevels())) : 1u;

	if (copyW == 0u || copyH == 0u || copyD == 0u || dstX + copyW > texture->GetWidth() || dstY + copyH > texture->GetHeight())
		return EResult::InvalidArgument;

	struct SubresourceCopyPlan
	{
		uint32 Slice = 0;
		uint32 Mip = 0;
		uint32 W = 1;
		uint32 H = 1;
		uint32 D = 1;
		VkDeviceSize SrcOffset = 0;
		VkDeviceSize DstOffset = 0;
		VkDeviceSize ByteSize = 0;
	};

	std::vector<SubresourceCopyPlan> plans;
	plans.reserve(static_cast<size_t>(arraySlices) * mipLevels);
	VkDeviceSize totalSrcBytes = 0;
	VkDeviceSize totalStagingBytes = 0;

	for (uint32 slice = 0; slice < arraySlices; ++slice)
	{
		for (uint32 mip = 0; mip < mipLevels; ++mip)
		{
			const uint32 curW = (std::max)(1u, copyW >> mip);
			const uint32 curH = (std::max)(1u, copyH >> mip);
			const uint32 curD = is3D ? (std::max)(1u, copyD >> mip) : 1u;
			VkDeviceSize subBytes = 0;
			if (isBC)
			{
				const VkDeviceSize blocksW = (curW + 3u) / 4u;
				const VkDeviceSize blocksH = (curH + 3u) / 4u;
				subBytes = blocksW * blocksH * bcBlockBytes * curD;
			}
			else
			{
				subBytes = static_cast<VkDeviceSize>(curW) * curH * curD * bpp;
			}
			// Vulkan vkCmdCopyBufferToImage는 bufferOffset이 텍셀 블록 크기(최대 16B) 배수여야 한다.
			totalStagingBytes = (totalStagingBytes + 15u) & ~VkDeviceSize(15u);
			plans.push_back({ slice, mip, curW, curH, curD, totalSrcBytes, totalStagingBytes, subBytes });
			totalSrcBytes += subBytes;
			totalStagingBytes += subBytes;
		}
	}

	if (totalStagingBytes == 0u || (desc.dataSize > 0u && desc.dataSize < totalSrcBytes))
	{
		ENGINE_LOG_ERROR("VulkanRHI::UploadTextureData size mismatch: {}x{}x{} mips={} slices={} fmt={} dataSize={} expected={}.",
			copyW, copyH, copyD, mipLevels, arraySlices, static_cast<uint32>(fmt), desc.dataSize, totalSrcBytes);
		return EResult::InvalidArgument;
	}

	VkBuffer stagingBuf = VK_NULL_HANDLE;
	VkDeviceMemory stagingMem = VK_NULL_HANDLE;
	VkBufferCreateInfo bufInfo{};
	bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufInfo.size = totalStagingBytes;
	bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (vkCreateBuffer(m_Device, &bufInfo, nullptr, &stagingBuf) != VK_SUCCESS)
		return EResult::Fail;

	VkMemoryRequirements memReqs{};
	vkGetBufferMemoryRequirements(m_Device, stagingBuf, &memReqs);
	uint32 memType = 0;
	if (!FindMemoryType(memReqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, memType))
	{
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::OutOfMemory;
	}

	VkMemoryAllocateInfo allocInfo{};
	allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocInfo.allocationSize = memReqs.size;
	allocInfo.memoryTypeIndex = memType;
	if (vkAllocateMemory(m_Device, &allocInfo, nullptr, &stagingMem) != VK_SUCCESS ||
		vkBindBufferMemory(m_Device, stagingBuf, stagingMem, 0) != VK_SUCCESS)
	{
		if (stagingMem != VK_NULL_HANDLE) vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	void* mapped = nullptr;
	if (vkMapMemory(m_Device, stagingMem, 0, totalStagingBytes, 0, &mapped) != VK_SUCCESS || !mapped)
	{
		vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}
	const auto* srcBase = static_cast<const uint8*>(desc.data);
	auto* dstBase = static_cast<uint8*>(mapped);
	for (const auto& plan : plans)
		std::memcpy(dstBase + plan.DstOffset, srcBase + plan.SrcOffset, static_cast<size_t>(plan.ByteSize));
	vkUnmapMemory(m_Device, stagingMem);

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cmdAlloc{};
	cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cmdAlloc.commandPool = m_ImmediateCommandPool;
	cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdAlloc.commandBufferCount = 1;
	if (vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd) != VK_SUCCESS)
	{
		vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &beginInfo);

	vkTex->TransitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	std::vector<VkBufferImageCopy> regions;
	regions.reserve(plans.size());
	for (const auto& plan : plans)
	{
		VkBufferImageCopy region{};
		region.bufferOffset = plan.DstOffset;
		region.bufferRowLength = 0u;
		region.bufferImageHeight = 0u;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = plan.Mip;
		region.imageSubresource.baseArrayLayer = plan.Slice;
		region.imageSubresource.layerCount = 1u;
		region.imageOffset = { (plan.Mip == 0u) ? static_cast<int32>(dstX) : 0, (plan.Mip == 0u) ? static_cast<int32>(dstY) : 0, 0 };
		region.imageExtent = { plan.W, plan.H, plan.D };
		regions.push_back(region);
	}
	vkCmdCopyBufferToImage(cmd, stagingBuf, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		static_cast<uint32>(regions.size()), regions.data());

	vkTex->TransitionLayout(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkEndCommandBuffer(cmd);

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &cmd;

	EResult result = EResult::Success;
	const VkResult submitRes = vkQueueSubmit(m_GraphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
	const VkResult waitRes = (submitRes == VK_SUCCESS) ? vkQueueWaitIdle(m_GraphicsQueue) : VK_SUCCESS;
	if (submitRes != VK_SUCCESS || waitRes != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI::UploadTextureData GPU submit/wait failed: submit={} wait={} ({}x{} mips={} fmt={}).",
			static_cast<int32>(submitRes), static_cast<int32>(waitRes), copyW, copyH, mipLevels, static_cast<uint32>(fmt));
		result = EResult::Fail;
	}

	vkFreeCommandBuffers(m_Device, m_ImmediateCommandPool, 1, &cmd);
	vkFreeMemory(m_Device, stagingMem, nullptr);
	vkDestroyBuffer(m_Device, stagingBuf, nullptr);
	return result;
}

RHIPipeline* VulkanRHI::CreatePipeline(const RHIPipelineDesc& desc)
{
	return VulkanPipeline::Create(this, desc);
}

RHISampler* VulkanRHI::CreateSampler(const SamplerDesc& desc)
{
	return VulkanSampler::Create(this, desc);
}

RHIShader* VulkanRHI::CreateShader(const RHIShaderDesc& desc)
{
	return VulkanShader::Create(this, desc);
}
#pragma endregion

#pragma region Bind Resources
EResult VulkanRHI::BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil)
{
	if (!renderTarget)
		return BindRenderTargets(0, nullptr, depthStencil);
	return BindRenderTargets(1, &renderTarget, depthStencil);
}

EResult VulkanRHI::BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil)
{
	if (count > MAX_RENDER_TARGET_COUNT)
		return EResult::InvalidArgument;
	m_CurrentRenderTargetCount = count;
	for (uint32 i = 0; i < count; ++i)
		m_CurrentRenderTargets[i] = renderTargets ? renderTargets[i] : nullptr;
	m_CurrentDepthStencil = depthStencil;
	return EResult::Success;
}

EResult VulkanRHI::BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex)
{
	if (!m_ActiveCommandBuffer || !depthStencil)
		return EResult::Fail;

	auto* vkDepth = static_cast<VulkanTexture*>(depthStencil);
	if (vkDepth->GetSliceImageView(sliceIndex) == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	m_CurrentRenderTargetCount = 0u;
	m_CurrentDepthStencil = depthStencil;

	const bool targetChanged = (m_ActivePassDepthTarget != vkDepth) ||
		!m_ActivePassColorTargets.empty() ||
		(m_ActivePassDepthSlice != sliceIndex);
	if (targetChanged)
	{
		if (m_DynamicRenderingActive)
			SuspendDynamicRendering();
		m_ActivePassColorTargets.clear();
		m_ActivePassDepthTarget = vkDepth;
		m_ActivePassDepthSlice = sliceIndex;
		if (m_CurrentRenderPass)
			m_DynamicRenderingSuspended = true;
	}
	return EResult::Success;
}

EResult VulkanRHI::BindTexture(RHITexture* texture, uint32 slot)
{
	if (slot < MAX_TEXTURE_SLOTS && m_CurrentTextures[slot] == texture)
		return EResult::Success;
	const EResult res = RHI::BindTexture(texture, slot);
	if (IsSuccess(res))
	{
		const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
		m_DirtySetMask |= bit;
		m_DirtyComputeSetMask |= bit;
		m_SampledTexturesDirty = true;

		if (!m_ExplicitBindlessConstants && slot < MAX_BINDLESS_ROOT_CONSTANTS)
		{
			const uint32 bindlessIdx = m_BoundBindlessTextureIndices[slot];
			if (m_BindlessRootConstants[slot] != bindlessIdx)
			{
				m_BindlessRootConstants[slot] = bindlessIdx;
				m_BindlessConstantsDirty = true;
			}
		}
	}
	return res;
}

EResult VulkanRHI::BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot)
{
	if (IsFailure(BindTexture(texture, slot)))
		return EResult::Fail;

	if (slot < MATERIAL_SAMPLER_COUNT)
	{
		if (m_MaterialSamplers[slot] != sampler)
		{
			m_MaterialSamplers[slot] = sampler;
			m_DirtySetMask |= (1u << 1);
			m_DirtyComputeSetMask |= (1u << 1);
		}
	}
	else if (slot >= MAX_MATERIAL_TEXTURE_SLOTS)
	{
		if (m_PassSamplers[0] != sampler)
		{
			m_PassSamplers[0] = sampler;
			m_DirtySetMask |= (1u << 3);
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
	return EResult::Success;
}

EResult VulkanRHI::BindShader(RHIShader*)
{
	return EResult::Success;
}

EResult VulkanRHI::BindPipeline(RHIPipeline* pipeline)
{
	if (!m_ActiveCommandBuffer || !pipeline)
		return EResult::Fail;
	if (m_CurrentPipeline == pipeline)
		return EResult::Success;

	auto* vkPipe = static_cast<VulkanPipeline*>(pipeline);
	if (vkPipe->GetVkPipeline() == VK_NULL_HANDLE)
		return EResult::Fail;

	const bool isCompute = (pipeline->GetPipelineType() == EPipelineType::Compute);
	const VkPipelineBindPoint bindPoint = isCompute
		? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
	vkCmdBindPipeline(m_ActiveCommandBuffer, bindPoint, vkPipe->GetVkPipeline());
	m_CurrentPipeline = pipeline;

	if (isCompute)
	{
		if (vkPipe->GetSet1Layout() != m_LastBoundComputeSet1Layout)
		{
			m_DirtyComputeSetMask |= (1u << 1) | (1u << 2) | (1u << 3);
			m_BindlessComputeBound = false;
		}
		else if (vkPipe->GetVkPipelineLayout() != m_LastBoundComputeLayout)
		{
			m_DirtyComputeSetMask |= (1u << 3);
			m_BindlessComputeBound = false;
		}
		if (!m_LastComputeDescriptorPipeline ||
			m_LastComputeDescriptorPipeline->GetSet1ImageDims() != vkPipe->GetSet1ImageDims() ||
			m_LastComputeDescriptorPipeline->GetSet1ArrayCounts() != vkPipe->GetSet1ArrayCounts())
		{
			m_DirtyComputeSetMask |= (1u << 1);
		}
		if (!m_LastComputeDescriptorPipeline ||
			m_LastComputeDescriptorPipeline->GetSet3ImageDims() != vkPipe->GetSet3ImageDims() ||
			m_LastComputeDescriptorPipeline->GetSet3ArrayCounts() != vkPipe->GetSet3ArrayCounts() ||
			m_LastComputeDescriptorPipeline->GetSet3StorageBufferMask() != vkPipe->GetSet3StorageBufferMask())
		{
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
	else
	{
		if (vkPipe->GetSet1Layout() != m_LastBoundGraphicsSet1Layout)
		{
			m_DirtySetMask |= (1u << 1) | (1u << 2) | (1u << 3);
			m_BindlessGraphicsBound = false;
		}
		else if (vkPipe->GetVkPipelineLayout() != m_LastBoundGraphicsLayout)
		{
			m_DirtySetMask |= (1u << 3);
			m_BindlessGraphicsBound = false;
		}
		if (!m_LastGraphicsDescriptorPipeline ||
			m_LastGraphicsDescriptorPipeline->GetSet1ImageDims() != vkPipe->GetSet1ImageDims() ||
			m_LastGraphicsDescriptorPipeline->GetSet1ArrayCounts() != vkPipe->GetSet1ArrayCounts())
		{
			m_DirtySetMask |= (1u << 1);
		}
		if (!m_LastGraphicsDescriptorPipeline ||
			m_LastGraphicsDescriptorPipeline->GetSet3ImageDims() != vkPipe->GetSet3ImageDims() ||
			m_LastGraphicsDescriptorPipeline->GetSet3ArrayCounts() != vkPipe->GetSet3ArrayCounts() ||
			m_LastGraphicsDescriptorPipeline->GetSet3StorageBufferMask() != vkPipe->GetSet3StorageBufferMask())
		{
			m_DirtySetMask |= (1u << 3);
		}
	}
	return EResult::Success;
}

void VulkanRHI::InvalidatePipelineBinding(const RHIPipeline* pipeline)
{
	if (m_CurrentPipeline == pipeline)
		m_CurrentPipeline = nullptr;
	if (m_LastGraphicsDescriptorPipeline == pipeline)
		m_LastGraphicsDescriptorPipeline = nullptr;
	if (m_LastComputeDescriptorPipeline == pipeline)
		m_LastComputeDescriptorPipeline = nullptr;
}

EResult VulkanRHI::BindSampler(RHISampler* sampler)
{
	// DirectX12RHI와 동일 계약: Compute 파이프라인은 s0(space1), Graphics 파이프라인은 s0(space3)에 바인딩한다.
	const bool isCompute = m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute;
	if (isCompute)
	{
		if (m_MaterialSamplers[0] == sampler)
			return EResult::Success;
		m_MaterialSamplers[0] = sampler;
		m_DirtySetMask |= (1u << 1);
		m_DirtyComputeSetMask |= (1u << 1);
		return EResult::Success;
	}
	if (m_PassSamplers[0] == sampler)
		return EResult::Success;
	m_PassSamplers[0] = sampler;
	m_DirtySetMask |= (1u << 3);
	m_DirtyComputeSetMask |= (1u << 3);
	return EResult::Success;
}

EResult VulkanRHI::BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister)
{
	if (samplerRegister >= MATERIAL_SAMPLER_COUNT)
		return EResult::InvalidArgument;
	if (m_MaterialSamplers[samplerRegister] == sampler)
		return EResult::Success;
	m_MaterialSamplers[samplerRegister] = sampler;
	m_DirtySetMask |= (1u << 1);
	m_DirtyComputeSetMask |= (1u << 1);
	return EResult::Success;
}

EResult VulkanRHI::BindConstantBuffer(RHIBuffer* buffer, uint32 slot)
{
	const RHIBuffer* prevBuf = (slot < MAX_CONSTANT_BUFFER_SLOTS) ? m_ConstantBuffers[slot].buffer : nullptr;
	const bool prevDyn = (slot < MAX_CONSTANT_BUFFER_SLOTS) ? m_ConstantBuffers[slot].isDynamic : false;
	const EResult res = RHI::BindConstantBuffer(buffer, slot);
	if (IsFailure(res))
		return res;

	m_ConstantBufferSizes[slot] = buffer ? buffer->GetSize() : 0u;
	const uint32 bit = (slot == 0u) ? (1u << 0) : ((slot == 1u) ? (1u << 2) : (1u << 3));
	if (prevBuf != buffer || prevDyn)
	{
		m_DirtySetMask |= bit;
		m_DirtyComputeSetMask |= bit;
	}
	else
	{
		m_DirtyOffsetMask |= bit;
		m_DirtyComputeOffsetMask |= bit;
	}
	return EResult::Success;
}

EResult VulkanRHI::BindConstantBuffer(const void* data, uint32 size, uint32 slot)
{
	const RHIBuffer* prevBuf = (slot < MAX_CONSTANT_BUFFER_SLOTS) ? m_ConstantBuffers[slot].buffer : nullptr;
	const bool prevDyn = (slot < MAX_CONSTANT_BUFFER_SLOTS) ? m_ConstantBuffers[slot].isDynamic : false;
	const EResult res = RHI::BindConstantBuffer(data, size, slot);
	if (IsFailure(res))
		return res;

	const uint32 alignedSize = (size + (m_ConstantBufferAlignment - 1u)) & ~(m_ConstantBufferAlignment - 1u);
	m_ConstantBufferSizes[slot] = alignedSize;
	const uint32 bit = (slot == 0u) ? (1u << 0) : ((slot == 1u) ? (1u << 2) : (1u << 3));
	if (prevBuf != m_ConstantBuffers[slot].buffer || !prevDyn)
	{
		m_DirtySetMask |= bit;
		m_DirtyComputeSetMask |= bit;
	}
	else
	{
		m_DirtyOffsetMask |= bit;
		m_DirtyComputeOffsetMask |= bit;
	}
	return EResult::Success;
}

EResult VulkanRHI::BindStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (slot < MAX_STORAGE_BUFFERS && m_StorageBuffers[slot] == buffer)
		return EResult::Success;
	const EResult res = RHI::BindStorageBuffer(buffer, slot);
	if (IsSuccess(res))
	{
		m_DirtySetMask |= (1u << 3);
		m_DirtyComputeSetMask |= (1u << 3);
		if (buffer && m_BindlessSupported)
			m_BoundBindlessStorageBufferIndices[slot] = static_cast<const VulkanBuffer*>(buffer)->GetBindlessIndex();
	}
	return res;
}

EResult VulkanRHI::BindInstanceBuffer(RHIBuffer* buffer, uint32 offset)
{
	if (!buffer)
		return EResult::InvalidArgument;
	if (m_BoundInstanceBuffer == buffer && m_BoundInstanceOffset == offset)
		return EResult::Success;
	m_BoundInstanceBuffer = buffer;
	m_BoundInstanceOffset = offset;
	m_DirtySetMask |= (1u << 2);
	m_DirtyComputeSetMask |= (1u << 2);
	return EResult::Success;
}

EResult VulkanRHI::BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !buffer || slot >= COMPUTE_UAV_BUFFER_COUNT)
		return EResult::InvalidArgument;
	m_ComputeStorageBuffers[slot] = buffer;
	m_DirtyComputeSetMask |= (1u << 3);
	return EResult::Success;
}

EResult VulkanRHI::BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return EResult::Fail;
	if (slot >= COMPUTE_UAV_TEXTURE_COUNT || (texture && mip >= texture->GetMipLevels()))
		return EResult::InvalidArgument;
	if (texture && !HasFlag(texture->GetUsage(), ETextureUsage::ComputeReadWrite))
	{
		ENGINE_LOG_ERROR("VulkanRHI: compute storage texture requires ETextureUsage::ComputeReadWrite.");
		return EResult::InvalidArgument;
	}
	m_ComputeStorageTextures[slot] = texture;
	m_ComputeStorageTextureMips[slot] = mip;
	if (texture && m_BindlessStorageImagesSupported)
		(void)GetBindlessUAVIndex(texture, mip);
	m_DirtyComputeSetMask |= (1u << 3);
	return EResult::Success;
}

EResult VulkanRHI::BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride)
{
	if (slot >= MAX_BUFFER_SLOTS || !data || vertexCount == 0 || stride == 0 || vertexCount > UINT32_MAX / stride)
		return EResult::InvalidArgument;

	RHIBuffer* ringBuffer = nullptr;
	uint32 offset = 0;
	const uint32 size = vertexCount * stride;
	if (const EResult result = CopyToDynamicRingBuffer(data, size, ringBuffer, offset); IsFailure(result))
		return result;

	Safe_Release(m_VertexBuffers[slot]);
	m_VertexBuffers[slot] = ringBuffer;
	Safe_AddRef(m_VertexBuffers[slot]);
	m_DynamicVertexBindings[slot] = { offset, size, stride, true };
	m_NumVertexBuffersBound = (std::max)(m_NumVertexBuffersBound, slot + 1u);
	return EResult::Success;
}

EResult VulkanRHI::ApplyGraphicsDescriptors()
{
	auto* activePipe = (m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() != EPipelineType::Compute)
		? static_cast<VulkanPipeline*>(m_CurrentPipeline) : nullptr;
	VkPipelineLayout activeLayout = (activePipe && activePipe->GetVkPipelineLayout() != VK_NULL_HANDLE)
		? activePipe->GetVkPipelineLayout() : m_DefaultPipelineLayout;
	VkDescriptorSetLayout set1Layout = (activePipe && activePipe->GetSet1Layout() != VK_NULL_HANDLE)
		? activePipe->GetSet1Layout() : m_DescriptorSetLayouts[1];
	VkDescriptorSetLayout set3Layout = (activePipe && activePipe->GetSet3Layout() != VK_NULL_HANDLE)
		? activePipe->GetSet3Layout() : m_DescriptorSetLayouts[3];
	const uint32 set3SsboMask = activePipe ? activePipe->GetSet3StorageBufferMask() : 0u;

	if (!m_ActiveCommandBuffer || !activeLayout || !set1Layout || !set3Layout || !m_FallbackBuffer || !m_FallbackWhiteTexture || !m_FallbackSampler)
		return EResult::Fail;
	if (set1Layout != m_LastBoundGraphicsSet1Layout)
	{
		m_DirtySetMask |= (1u << 1) | (1u << 2) | (1u << 3);
		m_BindlessGraphicsBound = false;
		m_LastBoundGraphicsSet1Layout = set1Layout;
		m_LastBoundGraphicsLayout = activeLayout;
	}
	else if (activeLayout != m_LastBoundGraphicsLayout)
	{
		m_DirtySetMask |= (1u << 3);
		m_BindlessGraphicsBound = false;
		m_LastBoundGraphicsLayout = activeLayout;
	}
	if (m_DirtySetMask == 0u && m_DirtyOffsetMask == 0u && (!m_BindlessSupported || (m_BindlessGraphicsBound && !m_BindlessConstantsDirty)))
		return EResult::Success;

	FrameSync& frame = m_Frames[m_CurrentFrameSlot];

	auto resolveCbvInfo = [this](uint32 slot, uint32& outDynamicOffset) -> VkDescriptorBufferInfo
	{
		VkDescriptorBufferInfo info{};
		const ConstantBufferBinding& binding = m_ConstantBuffers[slot];
		if (binding.buffer)
		{
			auto* vkBuf = static_cast<VulkanBuffer*>(binding.buffer);
			info.buffer = vkBuf->GetVkBuffer();
			info.offset = 0u;
			if (binding.isDynamic)
			{
				outDynamicOffset = binding.offset;
				const uint32 avail = (vkBuf->GetSize() > binding.offset) ? static_cast<uint32>(vkBuf->GetSize() - binding.offset) : 0u;
				info.range = (std::min)(m_DynamicUboBindRange, avail);
				if (info.range > 0u)
					return info;
			}
			else
			{
				outDynamicOffset = 0u;
				info.range = (std::min)(vkBuf->GetSize(), m_MaxUniformBufferRange);
				if (info.range > 0u)
					return info;
			}
		}
		outDynamicOffset = 0u;
		info.buffer = m_FallbackBuffer->GetVkBuffer();
		info.offset = 0u;
		info.range = m_FallbackBuffer->GetSize();
		return info;
	};

	auto resolveStorageBufInfo = [this](RHIBuffer* buf, uint32 offset) -> VkDescriptorBufferInfo
	{
		VkDescriptorBufferInfo info{};
		if (buf)
		{
			auto* vkBuf = static_cast<VulkanBuffer*>(buf);
			info.buffer = vkBuf->GetVkBuffer();
			info.offset = offset;
			info.range = VK_WHOLE_SIZE;
		}
		else
		{
			info.buffer = m_FallbackBuffer->GetVkBuffer();
			info.offset = 0;
			info.range = m_FallbackBuffer->GetSize();
		}
		return info;
	};

	auto matchesExpectedDim = [](const VulkanTexture* vkTex, EVulkanImageDim expectedDim) -> bool
	{
		switch (expectedDim)
		{
		case EVulkanImageDim::Tex2D: return vkTex->GetDimension() == ETextureDimension::Texture2D && vkTex->GetFormat() != ETextureFormat::R32_UINT;
		case EVulkanImageDim::Tex2DUint: return vkTex->GetDimension() == ETextureDimension::Texture2D && vkTex->GetFormat() == ETextureFormat::R32_UINT;
		case EVulkanImageDim::Tex2DArray: return vkTex->GetDimension() == ETextureDimension::Texture2DArray;
		case EVulkanImageDim::Tex3D: return vkTex->GetDimension() == ETextureDimension::Texture3D;
		case EVulkanImageDim::TexCube: return vkTex->GetDimension() == ETextureDimension::TextureCube;
		default: return true;
		}
	};

	auto resolveImageInfo = [this, &matchesExpectedDim](RHITexture* tex, EVulkanImageDim expectedDim) -> VkDescriptorImageInfo
	{
		VkDescriptorImageInfo info{};
		auto* vkTex = static_cast<VulkanTexture*>(tex);
		const VkImageLayout layout = vkTex ? vkTex->GetCurrentLayout() : VK_IMAGE_LAYOUT_UNDEFINED;
		const bool readableLayout = (layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
			layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
		if (vkTex && vkTex->GetVkImageView() != VK_NULL_HANDLE && readableLayout && matchesExpectedDim(vkTex, expectedDim))
		{
			info.imageView = vkTex->GetVkImageView();
			info.imageLayout = layout;
		}
		else
		{
			VulkanTexture* fallback = GetFallbackTextureForDim(expectedDim);
			info.imageView = fallback->GetVkImageView();
			info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}
		return info;
	};

	auto resolveSamplerInfo = [this](RHISampler* samp) -> VkDescriptorImageInfo
	{
		VkDescriptorImageInfo info{};
		auto* vkSamp = static_cast<VulkanSampler*>(samp);
		info.sampler = (vkSamp && vkSamp->GetVkSampler() != VK_NULL_HANDLE)
			? vkSamp->GetVkSampler() : m_FallbackSampler->GetVkSampler();
		return info;
	};

	// Set 0 (space0): Global CBV b0 (Dynamic UBO)
	{
		const RHIBuffer* curBuf0 = m_ConstantBuffers[0].buffer;
		const bool needUpdate0 = ((m_DirtySetMask & (1u << 0)) != 0u) ||
			m_CachedGraphicsSets[0] == VK_NULL_HANDLE || m_CachedGraphicsCbvBufs[0] != curBuf0;
		if (needUpdate0 || ((m_DirtyOffsetMask & (1u << 0)) != 0u))
		{
			uint32 dynOffset0 = 0u;
			VkDescriptorBufferInfo b0Info = resolveCbvInfo(0u, dynOffset0);
			if (needUpdate0)
			{
				VkDescriptorSet set0 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &m_DescriptorSetLayouts[0];
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set0) != VK_SUCCESS)
					return EResult::OutOfMemory;

				VkWriteDescriptorSet write{};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstSet = set0;
				write.dstBinding = BINDING_SHIFT_CBV + 0u;
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				write.pBufferInfo = &b0Info;
				vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
				m_CachedGraphicsSets[0] = set0;
				m_CachedGraphicsCbvBufs[0] = curBuf0;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout,
				0, 1, &m_CachedGraphicsSets[0], 1, &dynOffset0);
		}
	}

	// Set 1 (space1): Material SRVs t0..t15 (배열 바인딩 포함) + Samplers s0..s7
	if ((m_DirtySetMask & (1u << 1)) != 0u)
	{
		VkDescriptorSet set1 = VK_NULL_HANDLE;
		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = frame.DescriptorPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &set1Layout;
		if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set1) != VK_SUCCESS)
			return EResult::OutOfMemory;

		std::array<VkDescriptorImageInfo, MATERIAL_SRV_COUNT> imgInfos{};
		std::array<VkDescriptorImageInfo, MATERIAL_SAMPLER_COUNT> sampInfos{};
		std::array<VkWriteDescriptorSet, MATERIAL_SRV_COUNT + MATERIAL_SAMPLER_COUNT> writes{};
		uint32 writeCount = 0u;

		for (uint32 i = 0; i < MATERIAL_SRV_COUNT; ++i)
		{
			const EVulkanImageDim expectedDim = activePipe ? activePipe->GetSet1ImageDim(i) : EVulkanImageDim::Unknown;
			imgInfos[i] = resolveImageInfo(m_CurrentTextures[i], expectedDim);
		}
		for (uint32 i = 0; i < MATERIAL_SRV_COUNT; )
		{
			const uint32 arrCount = activePipe
				? (std::max)(1u, (std::min)(static_cast<uint32>(activePipe->GetSet1ArrayCount(i)), MATERIAL_SRV_COUNT - i))
				: 1u;
			auto& w = writes[writeCount++];
			w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			w.dstSet = set1;
			w.dstBinding = BINDING_SHIFT_SRV + i;
			w.descriptorCount = arrCount;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			w.pImageInfo = &imgInfos[i];
			i += arrCount;
		}
		for (uint32 i = 0; i < MATERIAL_SAMPLER_COUNT; ++i)
		{
			sampInfos[i] = resolveSamplerInfo(m_MaterialSamplers[i]);
			auto& w = writes[writeCount++];
			w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			w.dstSet = set1;
			w.dstBinding = BINDING_SHIFT_SAMPLER + i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			w.pImageInfo = &sampInfos[i];
		}

		vkUpdateDescriptorSets(m_Device, writeCount, writes.data(), 0, nullptr);
		vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout, 1, 1, &set1, 0, nullptr);
	}

	// Set 2 (space2): Object CBV b0 (Dynamic UBO) + Instance SSBO t0
	{
		const RHIBuffer* curBuf1 = m_ConstantBuffers[1].buffer;
		const bool needUpdate2 = ((m_DirtySetMask & (1u << 2)) != 0u) ||
			m_CachedGraphicsSets[2] == VK_NULL_HANDLE || m_CachedGraphicsCbvBufs[1] != curBuf1;
		if (needUpdate2 || ((m_DirtyOffsetMask & (1u << 2)) != 0u))
		{
			uint32 dynOffset2 = 0u;
			VkDescriptorBufferInfo b0Info = resolveCbvInfo(1u, dynOffset2);
			if (needUpdate2)
			{
				VkDescriptorSet set2 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &m_DescriptorSetLayouts[2];
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set2) != VK_SUCCESS)
					return EResult::OutOfMemory;

				VkDescriptorBufferInfo instInfo = resolveStorageBufInfo(m_BoundInstanceBuffer, m_BoundInstanceOffset);

				VkWriteDescriptorSet writes[2]{};
				writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[0].dstSet = set2;
				writes[0].dstBinding = BINDING_SHIFT_CBV + 0u;
				writes[0].descriptorCount = 1;
				writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				writes[0].pBufferInfo = &b0Info;

				writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[1].dstSet = set2;
				writes[1].dstBinding = BINDING_SHIFT_SRV + 0u;
				writes[1].descriptorCount = 1;
				writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[1].pBufferInfo = &instInfo;

				vkUpdateDescriptorSets(m_Device, 2, writes, 0, nullptr);
				m_CachedGraphicsSets[2] = set2;
				m_CachedGraphicsCbvBufs[1] = curBuf1;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout,
				2, 1, &m_CachedGraphicsSets[2], 1, &dynOffset2);
		}
	}

	// Set 3 (space3): Pass CBV b0/b1 (Dynamic UBO) + Pass SRVs t0..t23 + Pass Samplers s0..s7
	{
		const RHIBuffer* curBuf2 = m_ConstantBuffers[2].buffer;
		const RHIBuffer* curBuf3 = m_ConstantBuffers[3].buffer;
		const bool needUpdate3 = ((m_DirtySetMask & (1u << 3)) != 0u) ||
			m_CachedGraphicsSets[3] == VK_NULL_HANDLE ||
			m_CachedGraphicsCbvBufs[2] != curBuf2 || m_CachedGraphicsCbvBufs[3] != curBuf3;
		if (needUpdate3 || ((m_DirtyOffsetMask & (1u << 3)) != 0u))
		{
			uint32 dynOffsets3[2] = { 0u, 0u };
			VkDescriptorBufferInfo cbvInfos[2] = { resolveCbvInfo(2u, dynOffsets3[0]), resolveCbvInfo(3u, dynOffsets3[1]) };
			if (needUpdate3)
			{
				VkDescriptorSet set3 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &set3Layout;
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set3) != VK_SUCCESS)
					return EResult::OutOfMemory;

				std::array<VkDescriptorBufferInfo, PASS_SRV_COUNT> ssboInfos{};
				std::array<VkDescriptorImageInfo, PASS_SRV_COUNT> imgInfos{};
				std::array<VkDescriptorImageInfo, PASS_SAMPLER_COUNT> sampInfos{};
				std::array<VkWriteDescriptorSet, 2u + PASS_SRV_COUNT + PASS_SAMPLER_COUNT> writes{};
				uint32 writeCount = 0u;

				for (uint32 i = 0; i < 2u; ++i)
				{
					auto& w = writes[writeCount++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_CBV + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
					w.pBufferInfo = &cbvInfos[i];
				}
				for (uint32 i = 0; i < PASS_SRV_COUNT; ++i)
				{
					if ((set3SsboMask & (1u << i)) == 0u)
					{
						const uint32 texSlot = MAX_MATERIAL_TEXTURE_SLOTS + i;
						RHITexture* tex = (texSlot < MAX_TEXTURE_SLOTS) ? m_CurrentTextures[texSlot] : nullptr;
						const EVulkanImageDim expectedDim = activePipe ? activePipe->GetSet3ImageDim(i) : EVulkanImageDim::Unknown;
						imgInfos[i] = resolveImageInfo(tex, expectedDim);
					}
				}
				for (uint32 i = 0; i < PASS_SRV_COUNT; )
				{
					auto& w = writes[writeCount++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_SRV + i;
					if ((set3SsboMask & (1u << i)) != 0u)
					{
						RHIBuffer* sb = nullptr;
						if (i == 6u) sb = m_StorageBuffers[0];
						else if (i == 8u) sb = m_StorageBuffers[1];
						else if (i == 9u) sb = m_StorageBuffers[2];
						ssboInfos[i] = resolveStorageBufInfo(sb, 0u);
						w.descriptorCount = 1u;
						w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
						w.pBufferInfo = &ssboInfos[i];
						++i;
					}
					else
					{
						const uint32 arrCount = activePipe
							? (std::max)(1u, (std::min)(static_cast<uint32>(activePipe->GetSet3ArrayCount(i)), PASS_SRV_COUNT - i))
							: 1u;
						w.descriptorCount = arrCount;
						w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
						w.pImageInfo = &imgInfos[i];
						i += arrCount;
					}
				}
				for (uint32 i = 0; i < PASS_SAMPLER_COUNT; ++i)
				{
					sampInfos[i] = resolveSamplerInfo(m_PassSamplers[i]);
					auto& w = writes[writeCount++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_SAMPLER + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
					w.pImageInfo = &sampInfos[i];
				}

				vkUpdateDescriptorSets(m_Device, writeCount, writes.data(), 0, nullptr);
				m_CachedGraphicsSets[3] = set3;
				m_CachedGraphicsCbvBufs[2] = curBuf2;
				m_CachedGraphicsCbvBufs[3] = curBuf3;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout,
				3, 1, &m_CachedGraphicsSets[3], 2, dynOffsets3);
		}
	}

	BindUnifiedBindlessSets(VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout, m_BindlessGraphicsBound);

	m_LastGraphicsDescriptorPipeline = activePipe;
	m_DirtySetMask = 0u;
	m_DirtyOffsetMask = 0u;
	return EResult::Success;
}

EResult VulkanRHI::ApplyComputeDescriptors()
{
	auto* activePipe = (m_CurrentPipeline && m_CurrentPipeline->GetPipelineType() == EPipelineType::Compute)
		? static_cast<VulkanPipeline*>(m_CurrentPipeline) : nullptr;
	const bool useRaytracingLayout = activePipe && activePipe->UsesRaytracingLayout();
	VkPipelineLayout activeLayout = (activePipe && activePipe->GetVkPipelineLayout() != VK_NULL_HANDLE)
		? activePipe->GetVkPipelineLayout()
		: (useRaytracingLayout ? m_RaytracingPipelineLayout : m_ComputePipelineLayout);
	VkDescriptorSetLayout set1Layout = (activePipe && activePipe->GetSet1Layout() != VK_NULL_HANDLE)
		? activePipe->GetSet1Layout() : m_DescriptorSetLayouts[1];
	VkDescriptorSetLayout set3Layout = (activePipe && activePipe->GetSet3Layout() != VK_NULL_HANDLE)
		? activePipe->GetSet3Layout()
		: (useRaytracingLayout ? m_RaytracingSet3Layout : m_ComputeSet3Layout);
	const uint32 set3SsboMask = activePipe ? activePipe->GetSet3StorageBufferMask() : ((1u << 6) | (1u << 8) | (1u << 9));

	if (!m_ActiveCommandBuffer || !activeLayout || !set1Layout || !set3Layout || !m_FallbackBuffer ||
		!m_FallbackWhiteTexture || !m_FallbackStorageTexture || !m_FallbackSampler)
	{
		return EResult::Fail;
	}
	if (useRaytracingLayout && !m_FallbackTLAS)
		return EResult::Fail;

	if (set1Layout != m_LastBoundComputeSet1Layout)
	{
		m_DirtyComputeSetMask |= (1u << 1) | (1u << 2) | (1u << 3);
		m_BindlessComputeBound = false;
		m_LastBoundComputeSet1Layout = set1Layout;
		m_LastBoundComputeLayout = activeLayout;
	}
	else if (activeLayout != m_LastBoundComputeLayout)
	{
		// Set 0~2는 레이아웃이 동일해 호환되며, Set 3 이후만 재바인딩한다.
		m_DirtyComputeSetMask |= (1u << 3);
		m_BindlessComputeBound = false;
		m_LastBoundComputeLayout = activeLayout;
	}
	if (m_DirtyComputeSetMask == 0u && m_DirtyComputeOffsetMask == 0u && (!m_BindlessSupported || (m_BindlessComputeBound && !m_BindlessConstantsDirty)))
		return EResult::Success;

	FrameSync& frame = m_Frames[m_CurrentFrameSlot];

	auto resolveCbvInfo = [this](uint32 slot, uint32& outDynamicOffset) -> VkDescriptorBufferInfo
	{
		VkDescriptorBufferInfo info{};
		const ConstantBufferBinding& binding = m_ConstantBuffers[slot];
		if (binding.buffer)
		{
			auto* vkBuf = static_cast<VulkanBuffer*>(binding.buffer);
			info.buffer = vkBuf->GetVkBuffer();
			info.offset = 0u;
			if (binding.isDynamic)
			{
				outDynamicOffset = binding.offset;
				const uint32 avail = (vkBuf->GetSize() > binding.offset) ? static_cast<uint32>(vkBuf->GetSize() - binding.offset) : 0u;
				info.range = (std::min)(m_DynamicUboBindRange, avail);
				if (info.range > 0u)
					return info;
			}
			else
			{
				outDynamicOffset = 0u;
				info.range = (std::min)(vkBuf->GetSize(), m_MaxUniformBufferRange);
				if (info.range > 0u)
					return info;
			}
		}
		outDynamicOffset = 0u;
		info.buffer = m_FallbackBuffer->GetVkBuffer();
		info.offset = 0u;
		info.range = m_FallbackBuffer->GetSize();
		return info;
	};

	auto resolveStorageBufInfo = [this](RHIBuffer* buf, uint32 offset) -> VkDescriptorBufferInfo
	{
		VkDescriptorBufferInfo info{};
		if (buf)
		{
			auto* vkBuf = static_cast<VulkanBuffer*>(buf);
			info.buffer = vkBuf->GetVkBuffer();
			info.offset = offset;
			info.range = VK_WHOLE_SIZE;
		}
		else
		{
			info.buffer = m_FallbackBuffer->GetVkBuffer();
			info.offset = 0;
			info.range = m_FallbackBuffer->GetSize();
		}
		return info;
	};

	auto matchesExpectedDim = [](const VulkanTexture* vkTex, EVulkanImageDim expectedDim) -> bool
	{
		switch (expectedDim)
		{
		case EVulkanImageDim::Tex2D: return vkTex->GetDimension() == ETextureDimension::Texture2D && vkTex->GetFormat() != ETextureFormat::R32_UINT;
		case EVulkanImageDim::Tex2DUint: return vkTex->GetDimension() == ETextureDimension::Texture2D && vkTex->GetFormat() == ETextureFormat::R32_UINT;
		case EVulkanImageDim::Tex2DArray: return vkTex->GetDimension() == ETextureDimension::Texture2DArray;
		case EVulkanImageDim::Tex3D: return vkTex->GetDimension() == ETextureDimension::Texture3D;
		case EVulkanImageDim::TexCube: return vkTex->GetDimension() == ETextureDimension::TextureCube;
		default: return true;
		}
	};

	auto resolveImageInfo = [this, &matchesExpectedDim](RHITexture* tex, EVulkanImageDim expectedDim) -> VkDescriptorImageInfo
	{
		VkDescriptorImageInfo info{};
		auto* vkTex = static_cast<VulkanTexture*>(tex);
		const VkImageLayout layout = vkTex ? vkTex->GetCurrentLayout() : VK_IMAGE_LAYOUT_UNDEFINED;
		const bool readableLayout = (layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
			layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
		if (vkTex && vkTex->GetVkImageView() != VK_NULL_HANDLE && readableLayout && matchesExpectedDim(vkTex, expectedDim))
		{
			info.imageView = vkTex->GetVkImageView();
			info.imageLayout = layout;
		}
		else
		{
			VulkanTexture* fallback = GetFallbackTextureForDim(expectedDim);
			info.imageView = fallback->GetVkImageView();
			info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}
		return info;
	};

	auto resolveSamplerInfo = [this](RHISampler* samp) -> VkDescriptorImageInfo
	{
		VkDescriptorImageInfo info{};
		auto* vkSamp = static_cast<VulkanSampler*>(samp);
		info.sampler = (vkSamp && vkSamp->GetVkSampler() != VK_NULL_HANDLE)
			? vkSamp->GetVkSampler() : m_FallbackSampler->GetVkSampler();
		return info;
	};

	// Compute Set 0 (space0): Global CBV b0 (Dynamic UBO)
	{
		const RHIBuffer* curBuf0 = m_ConstantBuffers[0].buffer;
		const bool needUpdate0 = ((m_DirtyComputeSetMask & (1u << 0)) != 0u) ||
			m_CachedComputeSets[0] == VK_NULL_HANDLE || m_CachedComputeCbvBufs[0] != curBuf0;
		if (needUpdate0 || ((m_DirtyComputeOffsetMask & (1u << 0)) != 0u))
		{
			uint32 dynOffset0 = 0u;
			VkDescriptorBufferInfo b0Info = resolveCbvInfo(0u, dynOffset0);
			if (needUpdate0)
			{
				VkDescriptorSet set0 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &m_DescriptorSetLayouts[0];
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set0) != VK_SUCCESS)
					return EResult::OutOfMemory;

				VkWriteDescriptorSet write{};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstSet = set0;
				write.dstBinding = BINDING_SHIFT_CBV + 0u;
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				write.pBufferInfo = &b0Info;
				vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
				m_CachedComputeSets[0] = set0;
				m_CachedComputeCbvBufs[0] = curBuf0;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, activeLayout,
				0, 1, &m_CachedComputeSets[0], 1, &dynOffset0);
		}
	}

	// Compute Set 1 (space1): Material SRVs (배열 바인딩 포함) + Samplers
	if ((m_DirtyComputeSetMask & (1u << 1)) != 0u)
	{
		VkDescriptorSet set1 = VK_NULL_HANDLE;
		VkDescriptorSetAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		allocInfo.descriptorPool = frame.DescriptorPool;
		allocInfo.descriptorSetCount = 1;
		allocInfo.pSetLayouts = &set1Layout;
		if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set1) != VK_SUCCESS)
			return EResult::OutOfMemory;

		std::array<VkDescriptorImageInfo, MATERIAL_SRV_COUNT> imgInfos{};
		std::array<VkDescriptorImageInfo, MATERIAL_SAMPLER_COUNT> sampInfos{};
		std::array<VkWriteDescriptorSet, MATERIAL_SRV_COUNT + MATERIAL_SAMPLER_COUNT> writes{};
		uint32 writeCount = 0u;
		for (uint32 i = 0; i < MATERIAL_SRV_COUNT; ++i)
		{
			const EVulkanImageDim expectedDim = activePipe ? activePipe->GetSet1ImageDim(i) : EVulkanImageDim::Unknown;
			imgInfos[i] = resolveImageInfo(m_CurrentTextures[i], expectedDim);
		}
		for (uint32 i = 0; i < MATERIAL_SRV_COUNT; )
		{
			const uint32 arrCount = activePipe
				? (std::max)(1u, (std::min)(static_cast<uint32>(activePipe->GetSet1ArrayCount(i)), MATERIAL_SRV_COUNT - i))
				: 1u;
			auto& w = writes[writeCount++];
			w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			w.dstSet = set1;
			w.dstBinding = BINDING_SHIFT_SRV + i;
			w.descriptorCount = arrCount;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			w.pImageInfo = &imgInfos[i];
			i += arrCount;
		}
		for (uint32 i = 0; i < MATERIAL_SAMPLER_COUNT; ++i)
		{
			sampInfos[i] = resolveSamplerInfo(m_MaterialSamplers[i]);
			auto& w = writes[writeCount++];
			w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			w.dstSet = set1;
			w.dstBinding = BINDING_SHIFT_SAMPLER + i;
			w.descriptorCount = 1;
			w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			w.pImageInfo = &sampInfos[i];
		}
		vkUpdateDescriptorSets(m_Device, writeCount, writes.data(), 0, nullptr);
		vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, activeLayout, 1, 1, &set1, 0, nullptr);
	}

	// Compute Set 2 (space2): Object CBV (Dynamic UBO) + Instance SSBO
	{
		const RHIBuffer* curBuf1 = m_ConstantBuffers[1].buffer;
		const bool needUpdate2 = ((m_DirtyComputeSetMask & (1u << 2)) != 0u) ||
			m_CachedComputeSets[2] == VK_NULL_HANDLE || m_CachedComputeCbvBufs[1] != curBuf1;
		if (needUpdate2 || ((m_DirtyComputeOffsetMask & (1u << 2)) != 0u))
		{
			uint32 dynOffset2 = 0u;
			VkDescriptorBufferInfo b0Info = resolveCbvInfo(1u, dynOffset2);
			if (needUpdate2)
			{
				VkDescriptorSet set2 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &m_DescriptorSetLayouts[2];
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set2) != VK_SUCCESS)
					return EResult::OutOfMemory;

				VkDescriptorBufferInfo instInfo = resolveStorageBufInfo(m_BoundInstanceBuffer, m_BoundInstanceOffset);
				VkWriteDescriptorSet writes[2]{};
				writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[0].dstSet = set2;
				writes[0].dstBinding = BINDING_SHIFT_CBV + 0u;
				writes[0].descriptorCount = 1;
				writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
				writes[0].pBufferInfo = &b0Info;

				writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[1].dstSet = set2;
				writes[1].dstBinding = BINDING_SHIFT_SRV + 0u;
				writes[1].descriptorCount = 1;
				writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[1].pBufferInfo = &instInfo;
				vkUpdateDescriptorSets(m_Device, 2, writes, 0, nullptr);
				m_CachedComputeSets[2] = set2;
				m_CachedComputeCbvBufs[1] = curBuf1;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, activeLayout,
				2, 1, &m_CachedComputeSets[2], 1, &dynOffset2);
		}
	}

	// Compute Set 3 (space3): b0-b1 (Dynamic UBO), t0-t23, s0-s7, u0-u1 (SSBO), u2-u5 (StorageImage)
	{
		const RHIBuffer* curBuf2 = m_ConstantBuffers[2].buffer;
		const RHIBuffer* curBuf3 = m_ConstantBuffers[3].buffer;
		const bool needUpdate3 = ((m_DirtyComputeSetMask & (1u << 3)) != 0u) ||
			m_CachedComputeSets[3] == VK_NULL_HANDLE ||
			m_CachedComputeCbvBufs[2] != curBuf2 || m_CachedComputeCbvBufs[3] != curBuf3;
		if (needUpdate3 || ((m_DirtyComputeOffsetMask & (1u << 3)) != 0u))
		{
			uint32 dynOffsets3[2] = { 0u, 0u };
			VkDescriptorBufferInfo cbvInfos[2] = { resolveCbvInfo(2u, dynOffsets3[0]), resolveCbvInfo(3u, dynOffsets3[1]) };
			if (needUpdate3)
			{
				VkDescriptorSet set3 = VK_NULL_HANDLE;
				VkDescriptorSetAllocateInfo allocInfo{};
				allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
				allocInfo.descriptorPool = frame.DescriptorPool;
				allocInfo.descriptorSetCount = 1;
				allocInfo.pSetLayouts = &set3Layout;
				if (vkAllocateDescriptorSets(m_Device, &allocInfo, &set3) != VK_SUCCESS)
					return EResult::OutOfMemory;

				std::array<VkDescriptorBufferInfo, PASS_SRV_COUNT> ssboInfos{};
				std::array<VkDescriptorImageInfo, PASS_SRV_COUNT> imgInfos{};
				std::array<VkDescriptorImageInfo, PASS_SAMPLER_COUNT> sampInfos{};
				std::array<VkDescriptorBufferInfo, COMPUTE_UAV_BUFFER_COUNT> uavBufInfos{};
				std::array<VkDescriptorImageInfo, COMPUTE_UAV_TEXTURE_COUNT> uavImgInfos{};

				VkAccelerationStructureKHR tlasHandle = m_FallbackTLAS ? m_FallbackTLAS->GetVkHandle() : VK_NULL_HANDLE;
				if (useRaytracingLayout && m_ComputeAccelerationStructure &&
					m_ComputeAccelerationStructureSlot == MAX_MATERIAL_TEXTURE_SLOTS + 13u)
				{
					auto* vkTlas = static_cast<VulkanAccelerationStructure*>(m_ComputeAccelerationStructure);
					if (vkTlas->GetVkHandle() != VK_NULL_HANDLE)
						tlasHandle = vkTlas->GetVkHandle();
				}
				VkWriteDescriptorSetAccelerationStructureKHR asWriteInfo{};
				asWriteInfo.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
				asWriteInfo.accelerationStructureCount = 1u;
				asWriteInfo.pAccelerationStructures = &tlasHandle;

				constexpr uint32 totalWrites = 2u + PASS_SRV_COUNT + PASS_SAMPLER_COUNT + COMPUTE_UAV_BUFFER_COUNT + COMPUTE_UAV_TEXTURE_COUNT;
				std::array<VkWriteDescriptorSet, totalWrites> writes{};
				uint32 idx = 0;

				for (uint32 i = 0; i < 2u; ++i)
				{
					auto& w = writes[idx++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_CBV + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
					w.pBufferInfo = &cbvInfos[i];
				}
				for (uint32 i = 0; i < PASS_SRV_COUNT; ++i)
				{
					if (!(useRaytracingLayout && i == 13u) && (set3SsboMask & (1u << i)) == 0u)
					{
						const uint32 texSlot = MAX_MATERIAL_TEXTURE_SLOTS + i;
						RHITexture* tex = (texSlot < MAX_TEXTURE_SLOTS) ? m_CurrentTextures[texSlot] : nullptr;
						const EVulkanImageDim expectedDim = activePipe ? activePipe->GetSet3ImageDim(i) : EVulkanImageDim::Unknown;
						imgInfos[i] = resolveImageInfo(tex, expectedDim);
					}
				}
				for (uint32 i = 0; i < PASS_SRV_COUNT; )
				{
					auto& w = writes[idx++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_SRV + i;
					if (useRaytracingLayout && i == 13u)
					{
						w.descriptorCount = 1u;
						w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
						w.pNext = &asWriteInfo;
						++i;
					}
					else if ((set3SsboMask & (1u << i)) != 0u)
					{
						RHIBuffer* sb = nullptr;
						if (i == 6u) sb = m_StorageBuffers[0];
						else if (i == 8u) sb = m_StorageBuffers[1];
						else if (i == 9u) sb = m_StorageBuffers[2];
						ssboInfos[i] = resolveStorageBufInfo(sb, 0u);
						w.descriptorCount = 1u;
						w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
						w.pBufferInfo = &ssboInfos[i];
						++i;
					}
					else
					{
						const uint32 arrCount = activePipe
							? (std::max)(1u, (std::min)(static_cast<uint32>(activePipe->GetSet3ArrayCount(i)), PASS_SRV_COUNT - i))
							: 1u;
						w.descriptorCount = arrCount;
						w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
						w.pImageInfo = &imgInfos[i];
						i += arrCount;
					}
				}
				for (uint32 i = 0; i < PASS_SAMPLER_COUNT; ++i)
				{
					sampInfos[i] = resolveSamplerInfo(m_PassSamplers[i]);
					auto& w = writes[idx++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_SAMPLER + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
					w.pImageInfo = &sampInfos[i];
				}
				for (uint32 i = 0; i < COMPUTE_UAV_BUFFER_COUNT; ++i)
				{
					uavBufInfos[i] = resolveStorageBufInfo(m_ComputeStorageBuffers[i], 0u);
					auto& w = writes[idx++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_UAV + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					w.pBufferInfo = &uavBufInfos[i];
				}
				for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
				{
					auto* vkTex = static_cast<VulkanTexture*>(m_ComputeStorageTextures[i]);
					VkImageView view = VK_NULL_HANDLE;
					if (vkTex && vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_GENERAL)
						view = vkTex->GetMipImageView(m_ComputeStorageTextureMips[i]);
					uavImgInfos[i].imageView = (view != VK_NULL_HANDLE) ? view : m_FallbackStorageTexture->GetVkImageView();
					uavImgInfos[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;

					auto& w = writes[idx++];
					w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					w.dstSet = set3;
					w.dstBinding = BINDING_SHIFT_UAV + 2u + i;
					w.descriptorCount = 1;
					w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
					w.pImageInfo = &uavImgInfos[i];
				}

				vkUpdateDescriptorSets(m_Device, idx, writes.data(), 0, nullptr);
				m_CachedComputeSets[3] = set3;
				m_CachedComputeCbvBufs[2] = curBuf2;
				m_CachedComputeCbvBufs[3] = curBuf3;
			}
			vkCmdBindDescriptorSets(m_ActiveCommandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, activeLayout,
				3, 1, &m_CachedComputeSets[3], 2, dynOffsets3);
		}
	}

	BindUnifiedBindlessSets(VK_PIPELINE_BIND_POINT_COMPUTE, activeLayout, m_BindlessComputeBound);

	m_LastComputeDescriptorPipeline = activePipe;
	m_DirtyComputeSetMask = 0u;
	m_DirtyComputeOffsetMask = 0u;
	return EResult::Success;
}
#pragma endregion

#pragma region RenderPass
void VulkanRHI::SuspendDynamicRendering()
{
	if (!m_ActiveCommandBuffer || !m_DynamicRenderingActive)
		return;
	vkCmdEndRendering(m_ActiveCommandBuffer);
	m_DynamicRenderingActive = false;
	m_DynamicRenderingSuspended = true;
}

void VulkanRHI::EnsureSampledTexturesReady()
{
	if (!m_ActiveCommandBuffer || !m_SampledTexturesDirty)
		return;

	bool needsTransition = false;
	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
	{
		auto* vkTex = static_cast<VulkanTexture*>(m_CurrentTextures[slot]);
		if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
			continue;
		bool isActiveAttachment = (vkTex == m_ActivePassDepthTarget);
		for (VulkanTexture* ct : m_ActivePassColorTargets)
		{
			if (ct == vkTex) isActiveAttachment = true;
		}
		if (isActiveAttachment)
			continue;
		if (vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_GENERAL ||
			vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
			vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
		{
			needsTransition = true;
			break;
		}
	}

	if (!needsTransition)
	{
		m_SampledTexturesDirty = false;
		return;
	}

	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
	{
		auto* vkTex = static_cast<VulkanTexture*>(m_CurrentTextures[slot]);
		if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
			continue;
		bool isActiveAttachment = (vkTex == m_ActivePassDepthTarget);
		for (VulkanTexture* ct : m_ActivePassColorTargets)
		{
			if (ct == vkTex) isActiveAttachment = true;
		}
		if (isActiveAttachment)
			continue;
		if (vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
		{
			vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
			const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
			m_DirtySetMask |= bit;
		}
		else if (vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_GENERAL ||
			vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
			m_DirtySetMask |= bit;
		}
	}
	m_SampledTexturesDirty = false;
}

void VulkanRHI::ResumeDynamicRendering(bool clearDepth, f32 clearDepthValue, uint8 clearStencilValue)
{
	if (!m_ActiveCommandBuffer || !m_DynamicRenderingSuspended || !m_CurrentRenderPass)
		return;
	if (m_ActivePassColorTargets.empty() && !m_ActivePassDepthTarget)
		return;

	EnsureSampledTexturesReady();

	uint32 passWidth = 0u;
	uint32 passHeight = 0u;
	for (VulkanTexture* colorTex : m_ActivePassColorTargets)
	{
		if (colorTex)
		{
			passWidth = colorTex->GetWidth();
			passHeight = colorTex->GetHeight();
			break;
		}
	}
	if ((passWidth == 0u || passHeight == 0u) && m_ActivePassDepthTarget)
	{
		passWidth = m_ActivePassDepthTarget->GetWidth();
		passHeight = m_ActivePassDepthTarget->GetHeight();
	}
	if (passWidth == 0u || passHeight == 0u)
		return;

	std::vector<VkRenderingAttachmentInfo> colorAttachments;
	colorAttachments.reserve(m_ActivePassColorTargets.size());
	for (VulkanTexture* colorTex : m_ActivePassColorTargets)
	{
		if (!colorTex)
			continue;
		colorTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		VkRenderingAttachmentInfo att{};
		att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		att.imageView = colorTex->GetVkImageView();
		att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		colorAttachments.push_back(att);
	}
	if (colorAttachments.empty() && !m_ActivePassDepthTarget)
		return;

	VkRenderingAttachmentInfo depthAttachment{};
	if (m_ActivePassDepthTarget)
	{
		VkImageView depthView = m_ActivePassDepthTarget->GetSliceImageView(m_ActivePassDepthSlice);
		if (depthView == VK_NULL_HANDLE)
			return;
		m_ActivePassDepthTarget->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
		depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		depthAttachment.imageView = depthView;
		depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAttachment.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		if (clearDepth)
		{
			depthAttachment.clearValue.depthStencil.depth = clearDepthValue;
			depthAttachment.clearValue.depthStencil.stencil = clearStencilValue;
		}
	}

	VkRenderingInfo renderingInfo{};
	renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	renderingInfo.renderArea.offset = { 0, 0 };
	renderingInfo.renderArea.extent = { passWidth, passHeight };
	renderingInfo.layerCount = 1;
	renderingInfo.colorAttachmentCount = static_cast<uint32>(colorAttachments.size());
	renderingInfo.pColorAttachments = colorAttachments.empty() ? nullptr : colorAttachments.data();
	renderingInfo.pDepthAttachment = m_ActivePassDepthTarget ? &depthAttachment : nullptr;

	vkCmdBeginRendering(m_ActiveCommandBuffer, &renderingInfo);
	m_DynamicRenderingActive = true;
	m_DynamicRenderingSuspended = false;

	if (m_CurrentViewport.width > 0.0f)
		vkCmdSetViewport(m_ActiveCommandBuffer, 0, 1, &m_CurrentViewport);
	if (m_CurrentScissor.extent.width > 0u && m_CurrentScissor.extent.height > 0u)
		vkCmdSetScissor(m_ActiveCommandBuffer, 0, 1, &m_CurrentScissor);
}
EResult VulkanRHI::BeginRenderPass(RenderPass* renderPass)
{
	if (!m_ActiveCommandBuffer || !renderPass || m_DynamicRenderingActive)
		return EResult::Fail;

	m_ActivePassColorTargets.clear();
	m_ActivePassDepthTarget = nullptr;
	m_ActivePassDepthSlice = 0u;

	const uint32 requestedRtCount = renderPass->GetRenderTargetCount();
	if (requestedRtCount > MAX_RENDER_TARGET_COUNT)
		return EResult::InvalidArgument;

	if (requestedRtCount == 0 && renderPass->GetDepthStencilName().empty())
	{
		if (m_BackBuffer)
			m_ActivePassColorTargets.push_back(static_cast<VulkanTexture*>(m_BackBuffer));
	}
	else if (RenderTargetManager::IsCreated())
	{
		for (uint32 i = 0; i < requestedRtCount; ++i)
		{
			RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(renderPass->GetRenderTargetName(i));
			if (rt && rt->GetTexture())
				m_ActivePassColorTargets.push_back(static_cast<VulkanTexture*>(rt->GetTexture()));
		}
		if (!renderPass->GetDepthStencilName().empty())
		{
			RenderTarget* ds = RenderTargetManager::Get().GetRenderTarget(renderPass->GetDepthStencilName());
			if (ds && ds->GetTexture())
				m_ActivePassDepthTarget = static_cast<VulkanTexture*>(ds->GetTexture());
		}
	}

	if (m_ActivePassColorTargets.empty() && !m_ActivePassDepthTarget)
		return EResult::Fail;

	const uint32 passWidth = !m_ActivePassColorTargets.empty()
		? m_ActivePassColorTargets[0]->GetWidth() : m_ActivePassDepthTarget->GetWidth();
	const uint32 passHeight = !m_ActivePassColorTargets.empty()
		? m_ActivePassColorTargets[0]->GetHeight() : m_ActivePassDepthTarget->GetHeight();

	std::vector<VkRenderingAttachmentInfo> colorAttachments;
	colorAttachments.reserve(m_ActivePassColorTargets.size());
	const bool clearColorOp = (renderPass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear);

	for (VulkanTexture* colorTex : m_ActivePassColorTargets)
	{
		colorTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

		VkRenderingAttachmentInfo att{};
		att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		att.imageView = colorTex->GetVkImageView();
		att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		att.loadOp = clearColorOp ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

		const vec4 cc = renderPass->HasOverrideClearColor() ? renderPass->GetOverrideClearColor() : colorTex->GetClearColor();
		att.clearValue.color.float32[0] = cc.r;
		att.clearValue.color.float32[1] = cc.g;
		att.clearValue.color.float32[2] = cc.b;
		att.clearValue.color.float32[3] = cc.a;
		colorAttachments.push_back(att);
	}

	VkRenderingAttachmentInfo depthAttachment{};
	if (m_ActivePassDepthTarget)
	{
		VkImageView depthView = m_ActivePassDepthTarget->GetSliceImageView(m_ActivePassDepthSlice);
		if (depthView == VK_NULL_HANDLE)
			return EResult::Fail;
		m_ActivePassDepthTarget->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
		depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		depthAttachment.imageView = depthView;
		depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAttachment.loadOp = (renderPass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear)
			? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depthAttachment.clearValue.depthStencil.depth = m_ActivePassDepthTarget->GetClearDepth();
		depthAttachment.clearValue.depthStencil.stencil = m_ActivePassDepthTarget->GetClearStencil();
	}

	VkRenderingInfo renderingInfo{};
	renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	renderingInfo.renderArea.offset = { 0, 0 };
	renderingInfo.renderArea.extent = { passWidth, passHeight };
	renderingInfo.layerCount = 1;
	renderingInfo.colorAttachmentCount = static_cast<uint32>(colorAttachments.size());
	renderingInfo.pColorAttachments = colorAttachments.empty() ? nullptr : colorAttachments.data();
	renderingInfo.pDepthAttachment = m_ActivePassDepthTarget ? &depthAttachment : nullptr;

	vkCmdBeginRendering(m_ActiveCommandBuffer, &renderingInfo);
	m_CurrentRenderPass = renderPass;
	m_DynamicRenderingActive = true;
	m_SampledTexturesDirty = true;

	SetViewport(0, 0, passWidth, passHeight);
	SetScissorRect(0u, 0u, passWidth, passHeight);
	return EResult::Success;
}

EResult VulkanRHI::EndRenderPass()
{
	if (!m_ActiveCommandBuffer)
		return EResult::Fail;
	if (!m_DynamicRenderingActive && !m_DynamicRenderingSuspended)
		return EResult::Success;

	if (m_DynamicRenderingActive)
		vkCmdEndRendering(m_ActiveCommandBuffer);
	m_DynamicRenderingActive = false;
	m_DynamicRenderingSuspended = false;

	for (VulkanTexture* colorTex : m_ActivePassColorTargets)
	{
		if (colorTex && colorTex->IsOwned() && HasFlag(colorTex->GetUsage(), ETextureUsage::Sampler))
			colorTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}
	if (m_ActivePassDepthTarget && m_ActivePassDepthTarget->IsOwned() &&
		HasFlag(m_ActivePassDepthTarget->GetUsage(), ETextureUsage::Sampler))
	{
		m_ActivePassDepthTarget->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
	}

	m_ActivePassColorTargets.clear();
	m_ActivePassDepthTarget = nullptr;
	m_ActivePassDepthSlice = 0u;
	m_CurrentRenderPass = nullptr;
	return EResult::Success;
}

EResult VulkanRHI::ClearRenderPass()
{
	return EndRenderPass();
}
#pragma endregion

#pragma region Clear & Draw
EResult VulkanRHI::ClearRenderTarget(RHITexture* renderTarget, vec4 color)
{
	if (!m_ActiveCommandBuffer || !renderTarget)
		return EResult::Fail;

	auto* vkTex = static_cast<VulkanTexture*>(renderTarget);
	if (m_DynamicRenderingActive)
	{
		VkClearAttachment clearAtt{};
		clearAtt.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		clearAtt.colorAttachment = 0;
		clearAtt.clearValue.color.float32[0] = color.r;
		clearAtt.clearValue.color.float32[1] = color.g;
		clearAtt.clearValue.color.float32[2] = color.b;
		clearAtt.clearValue.color.float32[3] = color.a;

		VkClearRect clearRect{};
		clearRect.rect.offset = { 0, 0 };
		clearRect.rect.extent = { vkTex->GetWidth(), vkTex->GetHeight() };
		clearRect.baseArrayLayer = 0;
		clearRect.layerCount = 1;
		vkCmdClearAttachments(m_ActiveCommandBuffer, 1, &clearAtt, 1, &clearRect);
		return EResult::Success;
	}

	vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkClearColorValue clearVal{};
	clearVal.float32[0] = color.r;
	clearVal.float32[1] = color.g;
	clearVal.float32[2] = color.b;
	clearVal.float32[3] = color.a;
	VkImageSubresourceRange range{};
	range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	range.baseMipLevel = 0;
	range.levelCount = 1;
	range.baseArrayLayer = 0;
	range.layerCount = 1;
	vkCmdClearColorImage(m_ActiveCommandBuffer, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearVal, 1, &range);
	return EResult::Success;
}

EResult VulkanRHI::ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil)
{
	if (!m_ActiveCommandBuffer || !depthStencil)
		return EResult::Fail;

	auto* vkTex = static_cast<VulkanTexture*>(depthStencil);
	if (m_DynamicRenderingActive)
	{
		VkClearAttachment clearAtt{};
		clearAtt.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
		clearAtt.clearValue.depthStencil.depth = depth;
		clearAtt.clearValue.depthStencil.stencil = stencil;

		VkClearRect clearRect{};
		clearRect.rect.offset = { 0, 0 };
		clearRect.rect.extent = { vkTex->GetWidth(), vkTex->GetHeight() };
		clearRect.baseArrayLayer = 0;
		clearRect.layerCount = 1;
		vkCmdClearAttachments(m_ActiveCommandBuffer, 1, &clearAtt, 1, &clearRect);
		return EResult::Success;
	}

	vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkClearDepthStencilValue clearVal{ depth, stencil };
	VkImageSubresourceRange range{};
	range.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
	range.baseMipLevel = 0;
	range.levelCount = 1;
	range.baseArrayLayer = 0;
	range.layerCount = 1;
	vkCmdClearDepthStencilImage(m_ActiveCommandBuffer, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearVal, 1, &range);
	return EResult::Success;
}

EResult VulkanRHI::ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil)
{
	if (IsFailure(BindDepthSlice(depthStencil, sliceIndex)))
		return EResult::Fail;

	if (m_DynamicRenderingSuspended && m_CurrentRenderPass)
	{
		ResumeDynamicRendering(true, depth, stencil);
		return m_DynamicRenderingActive ? EResult::Success : EResult::Fail;
	}

	auto* vkTex = static_cast<VulkanTexture*>(depthStencil);
	if (m_DynamicRenderingActive)
	{
		VkClearAttachment clearAtt{};
		clearAtt.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		clearAtt.clearValue.depthStencil.depth = depth;
		clearAtt.clearValue.depthStencil.stencil = stencil;

		VkClearRect clearRect{};
		clearRect.rect.offset = { 0, 0 };
		clearRect.rect.extent = { vkTex->GetWidth(), vkTex->GetHeight() };
		clearRect.baseArrayLayer = 0u;
		clearRect.layerCount = 1u;
		vkCmdClearAttachments(m_ActiveCommandBuffer, 1u, &clearAtt, 1u, &clearRect);
		return EResult::Success;
	}

	vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkClearDepthStencilValue clearVal{ depth, stencil };
	VkImageSubresourceRange range{};
	range.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
	range.baseMipLevel = 0u;
	range.levelCount = 1u;
	range.baseArrayLayer = sliceIndex;
	range.layerCount = 1u;
	vkCmdClearDepthStencilImage(m_ActiveCommandBuffer, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearVal, 1u, &range);
	return EResult::Success;
}

void VulkanRHI::BindActiveVertexBuffers()
{
	if (!m_ActiveCommandBuffer || m_NumVertexBuffersBound == 0)
		return;

	const uint32 count = (std::min)(m_NumVertexBuffersBound, static_cast<uint32>(MAX_BUFFER_SLOTS));
	for (uint32 slot = 0; slot < count; ++slot)
	{
		if (!m_VertexBuffers[slot])
			continue;
		auto* vkBuf = static_cast<VulkanBuffer*>(m_VertexBuffers[slot]);
		VkBuffer buffer = vkBuf->GetVkBuffer();
		const VkDeviceSize offset = m_DynamicVertexBindings[slot].isActive ? m_DynamicVertexBindings[slot].offset : 0u;
		vkCmdBindVertexBuffers(m_ActiveCommandBuffer, slot, 1, &buffer, &offset);
	}
}

EResult VulkanRHI::Draw(uint32 count)
{
	if (!m_ActiveCommandBuffer || count == 0)
		return EResult::Fail;
	EnsureSampledTexturesReady();
	if (m_DynamicRenderingSuspended)
		ResumeDynamicRendering();
	if (!m_DynamicRenderingActive)
		return EResult::Fail;

	if (IsFailure(ApplyGraphicsDescriptors()))
		return EResult::Fail;
	BindActiveVertexBuffers();
	vkCmdDraw(m_ActiveCommandBuffer, count, 1u, 0u, 0u);
	RecordDraw(count);
	return EResult::Success;
}

EResult VulkanRHI::DrawIndexed(uint32 count)
{
	if (!m_ActiveCommandBuffer || !m_IndexBuffer || count == 0)
		return EResult::Fail;
	EnsureSampledTexturesReady();
	if (m_DynamicRenderingSuspended)
		ResumeDynamicRendering();
	if (!m_DynamicRenderingActive)
		return EResult::Fail;

	if (IsFailure(ApplyGraphicsDescriptors()))
		return EResult::Fail;
	BindActiveVertexBuffers();
	auto* vkIb = static_cast<VulkanBuffer*>(m_IndexBuffer);
	const VkBuffer ibHandle = vkIb->GetVkBuffer();
	const VkIndexType indexType = (vkIb->GetStride() == 2u) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	if (m_LastBoundIndexBuffer != ibHandle || m_LastBoundIndexType != indexType)
	{
		vkCmdBindIndexBuffer(m_ActiveCommandBuffer, ibHandle, 0, indexType);
		m_LastBoundIndexBuffer = ibHandle;
		m_LastBoundIndexType = indexType;
	}
	vkCmdDrawIndexed(m_ActiveCommandBuffer, count, 1u, 0u, 0, 0u);
	RecordIndexedDraw(count);
	return EResult::Success;
}

EResult VulkanRHI::DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation, uint32 startInstanceLocation)
{
	if (!m_ActiveCommandBuffer || vertexCountPerInstance == 0 || instanceCount == 0)
		return EResult::InvalidArgument;
	EnsureSampledTexturesReady();
	if (m_DynamicRenderingSuspended)
		ResumeDynamicRendering();
	if (!m_DynamicRenderingActive)
		return EResult::Fail;

	if (IsFailure(ApplyGraphicsDescriptors()))
		return EResult::Fail;
	BindActiveVertexBuffers();
	vkCmdDraw(m_ActiveCommandBuffer, vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
	RecordDraw(vertexCountPerInstance * instanceCount);
	return EResult::Success;
}

EResult VulkanRHI::DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation, int32 baseVertexLocation, uint32 startInstanceLocation)
{
	if (!m_ActiveCommandBuffer || !m_IndexBuffer || indexCountPerInstance == 0 || instanceCount == 0)
		return EResult::InvalidArgument;
	EnsureSampledTexturesReady();
	if (m_DynamicRenderingSuspended)
		ResumeDynamicRendering();
	if (!m_DynamicRenderingActive)
		return EResult::Fail;

	if (IsFailure(ApplyGraphicsDescriptors()))
		return EResult::Fail;
	BindActiveVertexBuffers();
	auto* vkIb = static_cast<VulkanBuffer*>(m_IndexBuffer);
	const VkBuffer ibHandle = vkIb->GetVkBuffer();
	const VkIndexType indexType = (vkIb->GetStride() == 2u) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	if (m_LastBoundIndexBuffer != ibHandle || m_LastBoundIndexType != indexType)
	{
		vkCmdBindIndexBuffer(m_ActiveCommandBuffer, ibHandle, 0, indexType);
		m_LastBoundIndexBuffer = ibHandle;
		m_LastBoundIndexType = indexType;
	}
	vkCmdDrawIndexed(m_ActiveCommandBuffer, indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
	RecordIndexedDraw(indexCountPerInstance * instanceCount);
	return EResult::Success;
}

EResult VulkanRHI::DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !m_IndexBuffer || drawCount == 0u)
		return EResult::InvalidArgument;
	if (!argumentBuffer || argumentBuffer->GetBufferType() != ERHIBufferType::IndirectArgs)
		return EResult::InvalidArgument;
	const uint64 argumentEnd = static_cast<uint64>(argumentOffset) + static_cast<uint64>(drawCount) * INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE;
	if ((argumentOffset % 4u) != 0u || argumentEnd > argumentBuffer->GetSize())
		return EResult::InvalidArgument;

	auto* vkArgBuf = static_cast<VulkanBuffer*>(argumentBuffer);
	const VkBuffer argHandle = vkArgBuf->GetVkBuffer();
	if (argHandle == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	EnsureSampledTexturesReady();
	if (m_DynamicRenderingSuspended)
		ResumeDynamicRendering();
	if (!m_DynamicRenderingActive)
		return EResult::Fail;

	if (IsFailure(ApplyGraphicsDescriptors()))
		return EResult::Fail;
	BindActiveVertexBuffers();
	auto* vkIb = static_cast<VulkanBuffer*>(m_IndexBuffer);
	const VkBuffer ibHandle = vkIb->GetVkBuffer();
	const VkIndexType indexType = (vkIb->GetStride() == 2u) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
	if (m_LastBoundIndexBuffer != ibHandle || m_LastBoundIndexType != indexType)
	{
		vkCmdBindIndexBuffer(m_ActiveCommandBuffer, ibHandle, 0, indexType);
		m_LastBoundIndexBuffer = ibHandle;
		m_LastBoundIndexType = indexType;
	}

	// multiDrawIndirect 피처 미활성 장치에서도 안전하도록 1건씩 발행한다 (GpuDriven은 보통 drawCount=1).
	for (uint32 i = 0u; i < drawCount; ++i)
	{
		const VkDeviceSize offset = static_cast<VkDeviceSize>(argumentOffset) +
			static_cast<VkDeviceSize>(i) * INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE;
		vkCmdDrawIndexedIndirect(m_ActiveCommandBuffer, argHandle, offset, 1u, INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE);
	}
	RecordIndexedDraw(0u);
	return EResult::Success;
}

EResult VulkanRHI::DrawTexture(RHITexture*)
{
	return EResult::NotImplemented;
}

EResult VulkanRHI::BlitTexture(RHITexture* src, RHITexture* dst)
{
	if (!m_Device || !m_GraphicsQueue || !m_ImmediateCommandPool || !src || !dst)
		return EResult::InvalidArgument;

	auto* vkSrc = dynamic_cast<VulkanTexture*>(src);
	auto* vkDst = dynamic_cast<VulkanTexture*>(dst);
	if (!vkSrc || !vkDst || vkSrc->GetVkImage() == VK_NULL_HANDLE || vkDst->GetVkImage() == VK_NULL_HANDLE)
		return EResult::Fail;

	const VkImageAspectFlags srcAspect = GetVkImageAspectFlags(vkSrc->GetVkFormat());
	const VkImageAspectFlags dstAspect = GetVkImageAspectFlags(vkDst->GetVkFormat());
	if (srcAspect != dstAspect)
		return EResult::InvalidArgument;

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cmdAlloc{};
	cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cmdAlloc.commandPool = m_ImmediateCommandPool;
	cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdAlloc.commandBufferCount = 1;
	if (vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd) != VK_SUCCESS)
		return EResult::Fail;

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &beginInfo);

	const VkImageLayout srcOrigLayout = vkSrc->GetCurrentLayout();
	vkSrc->TransitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	vkDst->TransitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	const uint32 srcW = vkSrc->GetWidth();
	const uint32 srcH = vkSrc->GetHeight();
	const uint32 dstW = vkDst->GetWidth();
	const uint32 dstH = vkDst->GetHeight();
	if (srcW == dstW && srcH == dstH && vkSrc->GetVkFormat() == vkDst->GetVkFormat())
	{
		VkImageCopy region{};
		region.srcSubresource.aspectMask = srcAspect;
		region.srcSubresource.mipLevel = 0u;
		region.srcSubresource.baseArrayLayer = 0u;
		region.srcSubresource.layerCount = 1u;
		region.dstSubresource.aspectMask = dstAspect;
		region.dstSubresource.mipLevel = 0u;
		region.dstSubresource.baseArrayLayer = 0u;
		region.dstSubresource.layerCount = 1u;
		region.extent = { srcW, srcH, 1u };
		vkCmdCopyImage(cmd,
			vkSrc->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			vkDst->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			1u, &region);
	}
	else
	{
		VkImageBlit blit{};
		blit.srcSubresource.aspectMask = srcAspect;
		blit.srcSubresource.mipLevel = 0u;
		blit.srcSubresource.baseArrayLayer = 0u;
		blit.srcSubresource.layerCount = 1u;
		blit.srcOffsets[0] = { 0, 0, 0 };
		blit.srcOffsets[1] = { static_cast<int32>(srcW), static_cast<int32>(srcH), 1 };
		blit.dstSubresource.aspectMask = dstAspect;
		blit.dstSubresource.mipLevel = 0u;
		blit.dstSubresource.baseArrayLayer = 0u;
		blit.dstSubresource.layerCount = 1u;
		blit.dstOffsets[0] = { 0, 0, 0 };
		blit.dstOffsets[1] = { static_cast<int32>(dstW), static_cast<int32>(dstH), 1 };
		vkCmdBlitImage(cmd,
			vkSrc->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			vkDst->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			1u, &blit, VK_FILTER_LINEAR);
	}

	const VkImageLayout srcRestore = (srcOrigLayout != VK_IMAGE_LAYOUT_UNDEFINED && srcOrigLayout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		? srcOrigLayout
		: (IsDepthVkFormat(vkSrc->GetVkFormat()) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	const VkImageLayout dstFinal = IsDepthVkFormat(vkDst->GetVkFormat())
		? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkSrc->TransitionLayout(cmd, srcRestore);
	vkDst->TransitionLayout(cmd, dstFinal);
	vkEndCommandBuffer(cmd);

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1u;
	submitInfo.pCommandBuffers = &cmd;

	const VkResult submitRes = vkQueueSubmit(m_GraphicsQueue, 1u, &submitInfo, VK_NULL_HANDLE);
	const VkResult waitRes = (submitRes == VK_SUCCESS) ? vkQueueWaitIdle(m_GraphicsQueue) : VK_SUCCESS;
	vkFreeCommandBuffers(m_Device, m_ImmediateCommandPool, 1u, &cmd);
	if (submitRes != VK_SUCCESS || waitRes != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI::BlitTexture GPU submit/wait failed: submit={} wait={}.",
			static_cast<int32>(submitRes), static_cast<int32>(waitRes));
		return EResult::Fail;
	}
	return EResult::Success;
}

EResult VulkanRHI::CopyTexture(RHITexture* src, RHITexture* dst)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !src || !dst)
		return EResult::InvalidArgument;

	auto* vkSrc = static_cast<VulkanTexture*>(src);
	auto* vkDst = static_cast<VulkanTexture*>(dst);
	if (vkSrc->GetVkImage() == VK_NULL_HANDLE || vkDst->GetVkImage() == VK_NULL_HANDLE)
		return EResult::Fail;

	const VkImageAspectFlags srcAspect = GetVkImageAspectFlags(vkSrc->GetVkFormat());
	const VkImageAspectFlags dstAspect = GetVkImageAspectFlags(vkDst->GetVkFormat());
	if (srcAspect != dstAspect)
		return EResult::InvalidArgument;

	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	const VkImageLayout srcOrigLayout = vkSrc->GetCurrentLayout();
	vkSrc->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	vkDst->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	const uint32 mipCount = (std::min)((std::max)(vkSrc->GetMipLevels(), 1u), (std::max)(vkDst->GetMipLevels(), 1u));
	const uint32 srcLayers = (vkSrc->GetDimension() == ETextureDimension::Texture3D) ? 1u : (std::max)(vkSrc->GetArraySize(), 1u);
	const uint32 dstLayers = (vkDst->GetDimension() == ETextureDimension::Texture3D) ? 1u : (std::max)(vkDst->GetArraySize(), 1u);
	const uint32 layerCount = (std::min)(srcLayers, dstLayers);
	const uint32 baseW = (std::min)(vkSrc->GetWidth(), vkDst->GetWidth());
	const uint32 baseH = (std::min)(vkSrc->GetHeight(), vkDst->GetHeight());
	const uint32 baseD = (std::min)((std::max)(vkSrc->GetDepth(), 1u), (std::max)(vkDst->GetDepth(), 1u));

	std::vector<VkImageCopy> regions;
	regions.reserve(mipCount);
	for (uint32 mip = 0u; mip < mipCount; ++mip)
	{
		VkImageCopy region{};
		region.srcSubresource.aspectMask = srcAspect;
		region.srcSubresource.mipLevel = mip;
		region.srcSubresource.baseArrayLayer = 0u;
		region.srcSubresource.layerCount = layerCount;
		region.dstSubresource.aspectMask = dstAspect;
		region.dstSubresource.mipLevel = mip;
		region.dstSubresource.baseArrayLayer = 0u;
		region.dstSubresource.layerCount = layerCount;
		region.extent.width = (std::max)(1u, baseW >> mip);
		region.extent.height = (std::max)(1u, baseH >> mip);
		region.extent.depth = (std::max)(1u, baseD >> mip);
		regions.push_back(region);
	}

	vkCmdCopyImage(m_ActiveCommandBuffer,
		vkSrc->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		vkDst->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		static_cast<uint32>(regions.size()), regions.data());

	const VkImageLayout srcRestore = (srcOrigLayout != VK_IMAGE_LAYOUT_UNDEFINED && srcOrigLayout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		? srcOrigLayout
		: (IsDepthVkFormat(vkSrc->GetVkFormat()) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	const VkImageLayout dstFinal = IsDepthVkFormat(vkDst->GetVkFormat())
		? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkSrc->TransitionLayout(m_ActiveCommandBuffer, srcRestore);
	vkDst->TransitionLayout(m_ActiveCommandBuffer, dstFinal);

	for (uint32 slot = 0u; slot < MAX_TEXTURE_SLOTS; ++slot)
	{
		if (m_CurrentTextures[slot] == dst || m_CurrentTextures[slot] == src)
		{
			const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
			m_DirtySetMask |= bit;
			m_DirtyComputeSetMask |= bit;
		}
	}
	m_SampledTexturesDirty = true;
	return EResult::Success;
}

EResult VulkanRHI::ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel)
{
	if (!m_Device || !m_GraphicsQueue || !m_ImmediateCommandPool || m_FrameRecording || !texture)
		return EResult::InvalidArgument;

	auto* vkTex = dynamic_cast<VulkanTexture*>(texture);
	if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	const ETextureFormat format = texture->GetFormat();
	const bool isRgba32f = (format == ETextureFormat::R32G32B32A32_FLOAT);
	const bool isR32f = (format == ETextureFormat::R32_FLOAT);
	if ((!isRgba32f && !isR32f) ||
		texture->GetSampleCount() != ETextureSampleCount::TextureSampleCount1 ||
		x >= texture->GetWidth() || y >= texture->GetHeight())
	{
		return EResult::InvalidArgument;
	}

	const VkDeviceSize pixelBytes = isR32f ? sizeof(f32) : (sizeof(f32) * 4u);

	VkBuffer stagingBuf = VK_NULL_HANDLE;
	VkDeviceMemory stagingMem = VK_NULL_HANDLE;
	VkBufferCreateInfo bufInfo{};
	bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufInfo.size = pixelBytes;
	bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (vkCreateBuffer(m_Device, &bufInfo, nullptr, &stagingBuf) != VK_SUCCESS)
		return EResult::Fail;

	VkMemoryRequirements memReqs{};
	vkGetBufferMemoryRequirements(m_Device, stagingBuf, &memReqs);
	uint32 memType = 0;
	if (!FindMemoryType(memReqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, memType))
	{
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::OutOfMemory;
	}

	VkMemoryAllocateInfo allocInfo{};
	allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocInfo.allocationSize = memReqs.size;
	allocInfo.memoryTypeIndex = memType;
	if (vkAllocateMemory(m_Device, &allocInfo, nullptr, &stagingMem) != VK_SUCCESS ||
		vkBindBufferMemory(m_Device, stagingBuf, stagingMem, 0) != VK_SUCCESS)
	{
		if (stagingMem != VK_NULL_HANDLE) vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cmdAlloc{};
	cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cmdAlloc.commandPool = m_ImmediateCommandPool;
	cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdAlloc.commandBufferCount = 1;
	if (vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd) != VK_SUCCESS)
	{
		vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &beginInfo);

	const VkImageLayout originalLayout = vkTex->GetCurrentLayout();
	vkTex->TransitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkBufferImageCopy region{};
	region.bufferOffset = 0;
	region.bufferRowLength = 0;
	region.bufferImageHeight = 0;
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.mipLevel = 0;
	region.imageSubresource.baseArrayLayer = 0;
	region.imageSubresource.layerCount = 1;
	region.imageOffset = { static_cast<int32>(x), static_cast<int32>(y), 0 };
	region.imageExtent = { 1u, 1u, 1u };
	vkCmdCopyImageToBuffer(cmd, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stagingBuf, 1, &region);

	const VkImageLayout restoreLayout = (originalLayout == VK_IMAGE_LAYOUT_UNDEFINED)
		? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : originalLayout;
	vkTex->TransitionLayout(cmd, restoreLayout);
	vkEndCommandBuffer(cmd);

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &cmd;

	EResult result = EResult::Success;
	const VkResult submitRes = vkQueueSubmit(m_GraphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
	const VkResult waitRes = (submitRes == VK_SUCCESS) ? vkQueueWaitIdle(m_GraphicsQueue) : VK_SUCCESS;
	if (submitRes != VK_SUCCESS || waitRes != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI::ReadTexturePixel GPU submit/wait failed: submit={} wait={} ({}, {}).",
			static_cast<int32>(submitRes), static_cast<int32>(waitRes), x, y);
		result = EResult::Fail;
	}
	else
	{
		void* mapped = nullptr;
		if (vkMapMemory(m_Device, stagingMem, 0, pixelBytes, 0, &mapped) == VK_SUCCESS && mapped)
		{
			if (isR32f)
			{
				f32 v = 0.0f;
				std::memcpy(&v, mapped, sizeof(f32));
				pixel = vec4(v, 0.0f, 0.0f, 0.0f);
			}
			else
			{
				std::memcpy(&pixel, mapped, sizeof(f32) * 4u);
			}
			vkUnmapMemory(m_Device, stagingMem);
		}
		else
		{
			result = EResult::Fail;
		}
	}

	vkFreeCommandBuffers(m_Device, m_ImmediateCommandPool, 1, &cmd);
	vkFreeMemory(m_Device, stagingMem, nullptr);
	vkDestroyBuffer(m_Device, stagingBuf, nullptr);
	return result;
}

EResult VulkanRHI::ReadTexturePixels(RHITexture* texture, void* dstBuffer, uint32 dstBufferSize)
{
	if (!m_Device || !m_GraphicsQueue || !m_ImmediateCommandPool || m_FrameRecording || !texture || !dstBuffer)
		return EResult::InvalidArgument;

	auto* vkTex = dynamic_cast<VulkanTexture*>(texture);
	if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	const uint32 width = texture->GetWidth();
	const uint32 height = texture->GetHeight();
	if (width == 0u || height == 0u || texture->GetSampleCount() != ETextureSampleCount::TextureSampleCount1)
		return EResult::InvalidArgument;

	uint32 bytesPerPixel = 0u;
	switch (texture->GetFormat())
	{
	case ETextureFormat::R8G8B8A8_UNORM:
	case ETextureFormat::R8G8B8A8_UNORM_SRGB:
	case ETextureFormat::B8G8R8A8_UNORM:
	case ETextureFormat::B8G8R8A8_UNORM_SRGB:
		bytesPerPixel = 4u;
		break;
	case ETextureFormat::R16G16B16A16_FLOAT:
		bytesPerPixel = 8u;
		break;
	case ETextureFormat::R32G32B32A32_FLOAT:
		bytesPerPixel = 16u;
		break;
	default:
		return EResult::InvalidArgument;
	}

	const uint64 totalBytes64 = static_cast<uint64>(width) * static_cast<uint64>(height) * static_cast<uint64>(bytesPerPixel);
	if (totalBytes64 == 0u || static_cast<uint64>(dstBufferSize) < totalBytes64)
		return EResult::InvalidArgument;

	const VkDeviceSize totalBytes = static_cast<VkDeviceSize>(totalBytes64);
	VkBuffer stagingBuf = VK_NULL_HANDLE;
	VkDeviceMemory stagingMem = VK_NULL_HANDLE;
	VkBufferCreateInfo bufInfo{};
	bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufInfo.size = totalBytes;
	bufInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (vkCreateBuffer(m_Device, &bufInfo, nullptr, &stagingBuf) != VK_SUCCESS)
		return EResult::Fail;

	VkMemoryRequirements memReqs{};
	vkGetBufferMemoryRequirements(m_Device, stagingBuf, &memReqs);
	uint32 memType = 0u;
	if (!FindMemoryType(memReqs.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, memType))
	{
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::OutOfMemory;
	}

	VkMemoryAllocateInfo allocInfo{};
	allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	allocInfo.allocationSize = memReqs.size;
	allocInfo.memoryTypeIndex = memType;
	if (vkAllocateMemory(m_Device, &allocInfo, nullptr, &stagingMem) != VK_SUCCESS ||
		vkBindBufferMemory(m_Device, stagingBuf, stagingMem, 0) != VK_SUCCESS)
	{
		if (stagingMem != VK_NULL_HANDLE) vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cmdAlloc{};
	cmdAlloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cmdAlloc.commandPool = m_ImmediateCommandPool;
	cmdAlloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdAlloc.commandBufferCount = 1u;
	if (vkAllocateCommandBuffers(m_Device, &cmdAlloc, &cmd) != VK_SUCCESS)
	{
		vkFreeMemory(m_Device, stagingMem, nullptr);
		vkDestroyBuffer(m_Device, stagingBuf, nullptr);
		return EResult::Fail;
	}

	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(cmd, &beginInfo);

	const VkImageLayout originalLayout = vkTex->GetCurrentLayout();
	vkTex->TransitionLayout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkBufferImageCopy region{};
	region.bufferOffset = 0u;
	region.bufferRowLength = 0u;
	region.bufferImageHeight = 0u;
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.mipLevel = 0u;
	region.imageSubresource.baseArrayLayer = 0u;
	region.imageSubresource.layerCount = 1u;
	region.imageOffset = { 0, 0, 0 };
	region.imageExtent = { width, height, 1u };
	vkCmdCopyImageToBuffer(cmd, vkTex->GetVkImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stagingBuf, 1u, &region);

	const VkImageLayout restoreLayout = (originalLayout == VK_IMAGE_LAYOUT_UNDEFINED)
		? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : originalLayout;
	vkTex->TransitionLayout(cmd, restoreLayout);
	vkEndCommandBuffer(cmd);

	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1u;
	submitInfo.pCommandBuffers = &cmd;

	EResult result = EResult::Success;
	const VkResult submitRes = vkQueueSubmit(m_GraphicsQueue, 1u, &submitInfo, VK_NULL_HANDLE);
	const VkResult waitRes = (submitRes == VK_SUCCESS) ? vkQueueWaitIdle(m_GraphicsQueue) : VK_SUCCESS;
	if (submitRes != VK_SUCCESS || waitRes != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanRHI::ReadTexturePixels GPU submit/wait failed: submit={} wait={} ({}x{}).",
			static_cast<int32>(submitRes), static_cast<int32>(waitRes), width, height);
		result = EResult::Fail;
	}
	else
	{
		void* mapped = nullptr;
		if (vkMapMemory(m_Device, stagingMem, 0, totalBytes, 0, &mapped) == VK_SUCCESS && mapped)
		{
			std::memcpy(dstBuffer, mapped, static_cast<size_t>(totalBytes64));
			vkUnmapMemory(m_Device, stagingMem);
		}
		else
		{
			result = EResult::Fail;
		}
	}

	vkFreeCommandBuffers(m_Device, m_ImmediateCommandPool, 1u, &cmd);
	vkFreeMemory(m_Device, stagingMem, nullptr);
	vkDestroyBuffer(m_Device, stagingBuf, nullptr);
	return result;
}

EResult VulkanRHI::ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count)
{
	if (count == 0)
		return EResult::Success;
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !barriers)
		return EResult::Fail;

	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	std::vector<VkImageMemoryBarrier2> imageBarriers;
	std::vector<VkBufferMemoryBarrier2> bufferBarriers;
	std::vector<VkMemoryBarrier2> memoryBarriers;
	imageBarriers.reserve(count);
	bufferBarriers.reserve(count);

	for (uint32 i = 0; i < count; ++i)
	{
		const auto& req = barriers[i];
		if (req.isUAV)
		{
			if (req.texture)
			{
				auto* vkTex = static_cast<VulkanTexture*>(req.texture);
				if (vkTex->GetVkImage() != VK_NULL_HANDLE)
				{
					VkImageMemoryBarrier2 b{};
					b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
					b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
					b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
					b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
					b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
					b.oldLayout = vkTex->GetCurrentLayout();
					b.newLayout = vkTex->GetCurrentLayout();
					b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					b.image = vkTex->GetVkImage();
					b.subresourceRange.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
					b.subresourceRange.baseMipLevel = 0u;
					b.subresourceRange.levelCount = (vkTex->GetMipLevels() > 0u) ? vkTex->GetMipLevels() : 1u;
					b.subresourceRange.baseArrayLayer = 0u;
					b.subresourceRange.layerCount = (vkTex->GetDimension() == ETextureDimension::Texture3D)
						? 1u : ((vkTex->GetArraySize() > 0u) ? vkTex->GetArraySize() : 1u);
					imageBarriers.push_back(b);
				}
			}
			else if (req.buffer)
			{
				auto* vkBuf = static_cast<VulkanBuffer*>(req.buffer);
				if (vkBuf->GetVkBuffer() != VK_NULL_HANDLE)
				{
					VkBufferMemoryBarrier2 b{};
					b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
					b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
					b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
					b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
					b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
					b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					b.buffer = vkBuf->GetVkBuffer();
					b.offset = 0ull;
					b.size = VK_WHOLE_SIZE;
					bufferBarriers.push_back(b);
				}
			}
			else
			{
				VkMemoryBarrier2 b{};
				b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
				b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
				b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
				b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
				b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
				memoryBarriers.push_back(b);
			}
		}
		else if (req.texture)
		{
			auto* vkTex = static_cast<VulkanTexture*>(req.texture);
			const VkImageLayout targetLayout = VulkanDetail::ToVkResourceLayout(req.targetState);
			if (vkTex->GetVkImage() != VK_NULL_HANDLE && vkTex->GetCurrentLayout() != targetLayout)
			{
				const VulkanBarrierState dstState = ToVulkanBarrierState(req.targetState, ERHIQueueType::Direct);
				VkImageMemoryBarrier2 b{};
				b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
				b.srcStageMask = (vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_UNDEFINED)
					? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
				b.srcAccessMask = (vkTex->GetCurrentLayout() == VK_IMAGE_LAYOUT_UNDEFINED)
					? VK_ACCESS_2_NONE : (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
				b.dstStageMask = dstState.stage;
				b.dstAccessMask = dstState.access;
				b.oldLayout = vkTex->GetCurrentLayout();
				b.newLayout = targetLayout;
				b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.image = vkTex->GetVkImage();
				b.subresourceRange.aspectMask = GetVkImageAspectFlags(vkTex->GetVkFormat());
				b.subresourceRange.baseMipLevel = 0u;
				b.subresourceRange.levelCount = (vkTex->GetMipLevels() > 0u) ? vkTex->GetMipLevels() : 1u;
				b.subresourceRange.baseArrayLayer = 0u;
				b.subresourceRange.layerCount = (vkTex->GetDimension() == ETextureDimension::Texture3D)
					? 1u : ((vkTex->GetArraySize() > 0u) ? vkTex->GetArraySize() : 1u);
				imageBarriers.push_back(b);
				vkTex->SetCurrentLayout(targetLayout);
			}
			m_SampledTexturesDirty = true;
			for (uint32 slot = 0u; slot < MAX_TEXTURE_SLOTS; ++slot)
			{
				if (m_CurrentTextures[slot] == req.texture)
				{
					const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
					m_DirtySetMask |= bit;
					m_DirtyComputeSetMask |= bit;
				}
			}
		}
		else if (req.buffer)
		{
			auto* vkBuf = static_cast<VulkanBuffer*>(req.buffer);
			if (vkBuf->GetVkBuffer() != VK_NULL_HANDLE)
			{
				const VulkanBarrierState dstState = ToVulkanBarrierState(req.targetState, ERHIQueueType::Direct);
				VkBufferMemoryBarrier2 b{};
				b.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
				b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
				b.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
				b.dstStageMask = dstState.stage;
				b.dstAccessMask = dstState.access;
				b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				b.buffer = vkBuf->GetVkBuffer();
				b.offset = 0ull;
				b.size = VK_WHOLE_SIZE;
				bufferBarriers.push_back(b);
			}
		}
	}

	if (!imageBarriers.empty() || !bufferBarriers.empty() || !memoryBarriers.empty())
	{
		VkDependencyInfo depInfo{};
		depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depInfo.memoryBarrierCount = static_cast<uint32>(memoryBarriers.size());
		depInfo.pMemoryBarriers = memoryBarriers.empty() ? nullptr : memoryBarriers.data();
		depInfo.bufferMemoryBarrierCount = static_cast<uint32>(bufferBarriers.size());
		depInfo.pBufferMemoryBarriers = bufferBarriers.empty() ? nullptr : bufferBarriers.data();
		depInfo.imageMemoryBarrierCount = static_cast<uint32>(imageBarriers.size());
		depInfo.pImageMemoryBarriers = imageBarriers.empty() ? nullptr : imageBarriers.data();
		vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &depInfo);
	}
	return EResult::Success;
}

EResult VulkanRHI::Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return EResult::Fail;
	if (threadGroupCountX == 0 || threadGroupCountY == 0 || threadGroupCountZ == 0)
		return EResult::InvalidArgument;
	if (!m_CurrentPipeline || m_CurrentPipeline->GetPipelineType() != EPipelineType::Compute)
		return EResult::Fail;

	// Vulkan은 동적 렌더링 블록 내부에서 vkCmdDispatch / 레이아웃 배리어를 금지하므로 일시 중단한다.
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	// Compute 쓰기 텍스처(u2..u5)는 GENERAL, 입력 SRV 텍스처는 SHADER_READ_ONLY_OPTIMAL로 전환한다.
	for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
	{
		if (auto* vkTex = static_cast<VulkanTexture*>(m_ComputeStorageTextures[i]))
			vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_GENERAL);
	}
	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
	{
		auto* vkTex = static_cast<VulkanTexture*>(m_CurrentTextures[slot]);
		if (!vkTex || vkTex->GetVkImage() == VK_NULL_HANDLE)
			continue;
		bool isUav = false;
		for (uint32 u = 0; u < COMPUTE_UAV_TEXTURE_COUNT; ++u)
		{
			if (m_ComputeStorageTextures[u] == vkTex) isUav = true;
		}
		if (!isUav && vkTex->GetCurrentLayout() != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
			vkTex->GetCurrentLayout() != VK_IMAGE_LAYOUT_UNDEFINED)
		{
			vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
			m_DirtyComputeSetMask |= bit;
		}
	}

	const EResult applyResult = ApplyComputeDescriptors();
	if (IsSuccess(applyResult))
		vkCmdDispatch(m_ActiveCommandBuffer, threadGroupCountX, threadGroupCountY, threadGroupCountZ);

	// DirectX12RHI와 동일하게 RWTexture 및 TLAS 바인딩은 1회 Dispatch 후 비운다.
	bool cleared = false;
	for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
	{
		if (m_ComputeStorageTextures[i] != nullptr)
		{
			m_ComputeStorageTextures[i] = nullptr;
			m_ComputeStorageTextureMips[i] = 0u;
			cleared = true;
		}
	}
	if (m_ComputeAccelerationStructure != nullptr)
	{
		m_ComputeAccelerationStructure = nullptr;
		m_ComputeAccelerationStructureSlot = UINT32_MAX;
		cleared = true;
	}
	if (cleared)
		m_DirtyComputeSetMask |= (1u << 3);
	m_SampledTexturesDirty = true;

	return applyResult;
}

EResult VulkanRHI::ResourceBarrierUAV(RHIBuffer* buffer)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return EResult::Fail;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	if (buffer)
	{
		auto* vkBuf = static_cast<VulkanBuffer*>(buffer);
		VkBufferMemoryBarrier2 barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.buffer = vkBuf->GetVkBuffer();
		barrier.offset = 0;
		barrier.size = VK_WHOLE_SIZE;

		VkDependencyInfo dep{};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.bufferMemoryBarrierCount = 1;
		dep.pBufferMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	}
	else
	{
		VkMemoryBarrier2 barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;

		VkDependencyInfo dep{};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	}
	return EResult::Success;
}

EResult VulkanRHI::ResourceBarrierUAV(RHITexture* texture)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !texture)
		return EResult::Fail;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	VkMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}

EResult VulkanRHI::TransitionStorageBufferToShaderRead(RHIBuffer* buffer)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !buffer || buffer->GetBufferType() != ERHIBufferType::Storage)
		return EResult::InvalidArgument;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	auto* vkBuf = static_cast<VulkanBuffer*>(buffer);
	VkBufferMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = vkBuf->GetVkBuffer();
	barrier.offset = 0;
	barrier.size = VK_WHOLE_SIZE;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}

EResult VulkanRHI::TransitionStorageBufferToCopySource(RHIBuffer* buffer)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !buffer || buffer->GetBufferType() != ERHIBufferType::Storage)
		return EResult::InvalidArgument;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	auto* vkBuf = static_cast<VulkanBuffer*>(buffer);
	VkBufferMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = vkBuf->GetVkBuffer();
	barrier.offset = 0;
	barrier.size = VK_WHOLE_SIZE;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}

EResult VulkanRHI::TransitionBufferToIndirectArgument(RHIBuffer* buffer)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !buffer || buffer->GetBufferType() != ERHIBufferType::IndirectArgs)
		return EResult::InvalidArgument;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	auto* vkBuf = static_cast<VulkanBuffer*>(buffer);
	VkBufferMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = vkBuf->GetVkBuffer();
	barrier.offset = 0;
	barrier.size = VK_WHOLE_SIZE;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}

EResult VulkanRHI::CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !source || !readback || size == 0)
		return EResult::InvalidArgument;
	if (readback->GetBufferType() != ERHIBufferType::Readback || size > source->GetSize() || size > readback->GetSize())
		return EResult::InvalidArgument;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	auto* vkSrc = static_cast<VulkanBuffer*>(source);
	auto* vkDst = static_cast<VulkanBuffer*>(readback);

	VkBufferCopy copyRegion{};
	copyRegion.srcOffset = 0;
	copyRegion.dstOffset = 0;
	copyRegion.size = size;
	vkCmdCopyBuffer(m_ActiveCommandBuffer, vkSrc->GetVkBuffer(), vkDst->GetVkBuffer(), 1, &copyRegion);

	VkBufferMemoryBarrier2 hostBarrier{};
	hostBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	hostBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	hostBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	hostBarrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	hostBarrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	hostBarrier.buffer = vkDst->GetVkBuffer();
	hostBarrier.offset = 0;
	hostBarrier.size = size;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &hostBarrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}
#pragma endregion

#pragma region Bindless & Raytracing
void VulkanRHI::SuspendDynamicRenderingForComputeOrRT()
{
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();
}

bool VulkanRHI::GetVulkanImGuiInteropInfo(RHIVulkanImGuiInteropInfo& outInfo) const
{
	outInfo = {};
	if (!m_Instance || !m_PhysicalDevice || !m_Device || !m_GraphicsQueue)
		return false;
	outInfo.Instance = m_Instance;
	outInfo.PhysicalDevice = m_PhysicalDevice;
	outInfo.Device = m_Device;
	outInfo.GraphicsQueue = m_GraphicsQueue;
	outInfo.GraphicsQueueFamilyIndex = m_GraphicsQueueFamilyIndex;
	outInfo.SwapchainFormat = static_cast<uint32>(m_SwapchainFormat);
	outInfo.SwapchainImageCount = GetSwapchainImageCount();
	return true;
}

void* VulkanRHI::GetImGuiVulkanTextureView(RHITexture* texture) const
{
	return ToNativeVkHandle(GetTextureVkImageView(texture));
}

void* VulkanRHI::GetImGuiVulkanDefaultSampler() const
{
	return ToNativeVkHandle(GetDefaultImGuiSampler());
}

VkSampler VulkanRHI::GetDefaultImGuiSampler() const
{
	return m_FallbackSampler ? m_FallbackSampler->GetVkSampler() : VK_NULL_HANDLE;
}

VkImageView VulkanRHI::GetTextureVkImageView(RHITexture* texture) const
{
	if (!texture)
		return VK_NULL_HANDLE;
	auto* vkTex = static_cast<VulkanTexture*>(texture);
	return vkTex->GetVkImageView();
}

void VulkanRHI::TransitionTextureForShaderRead(RHITexture* texture)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !texture)
		return;
	auto* vkTex = static_cast<VulkanTexture*>(texture);
	if (vkTex->GetVkImage() == VK_NULL_HANDLE)
		return;
	const VkImageLayout layout = vkTex->GetCurrentLayout();
	if (layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || layout == VK_IMAGE_LAYOUT_UNDEFINED)
		return;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();
	vkTex->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

EResult VulkanRHI::BeginImGuiBackbufferPass(std::span<RHITexture* const> sampledTextures, const vec4& clearColor)
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording || !m_BackBuffer)
		return EResult::Fail;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	for (RHITexture* tex : sampledTextures)
		TransitionTextureForShaderRead(tex);

	auto* backBuffer = static_cast<VulkanTexture*>(m_BackBuffer);
	if (backBuffer->GetVkImage() == VK_NULL_HANDLE || backBuffer->GetVkImageView() == VK_NULL_HANDLE)
		return EResult::Fail;

	backBuffer->TransitionLayout(m_ActiveCommandBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

	VkRenderingAttachmentInfo colorAtt{};
	colorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	colorAtt.imageView = backBuffer->GetVkImageView();
	colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAtt.clearValue.color.float32[0] = clearColor.r;
	colorAtt.clearValue.color.float32[1] = clearColor.g;
	colorAtt.clearValue.color.float32[2] = clearColor.b;
	colorAtt.clearValue.color.float32[3] = clearColor.a;

	VkRenderingInfo renderingInfo{};
	renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	renderingInfo.renderArea.offset = { 0, 0 };
	renderingInfo.renderArea.extent = m_SwapchainExtent;
	renderingInfo.layerCount = 1u;
	renderingInfo.colorAttachmentCount = 1u;
	renderingInfo.pColorAttachments = &colorAtt;

	vkCmdBeginRendering(m_ActiveCommandBuffer, &renderingInfo);
	return EResult::Success;
}

void VulkanRHI::EndImGuiBackbufferPass()
{
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return;
	vkCmdEndRendering(m_ActiveCommandBuffer);
}

uint32 VulkanRHI::GetDeferredReleaseFrameSlot() const
{
	return m_FrameRecording
		? m_CurrentFrameSlot
		: ((m_CurrentFrameSlot + MAX_FRAMES_IN_FLIGHT - 1u) % MAX_FRAMES_IN_FLIGHT);
}

void VulkanRHI::DeferDestroyBuffer(VkBuffer buffer, VkDeviceMemory memory)
{
	if (buffer == VK_NULL_HANDLE && memory == VK_NULL_HANDLE)
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
		{
			if (buffer != VK_NULL_HANDLE) vkDestroyBuffer(m_Device, buffer, nullptr);
			if (memory != VK_NULL_HANDLE) vkFreeMemory(m_Device, memory, nullptr);
		}
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredBuffers.push_back({ buffer, memory });
}

void VulkanRHI::DeferDestroyImage(VkImage image, VkDeviceMemory memory, std::vector<VkImageView> views)
{
	if (image == VK_NULL_HANDLE && memory == VK_NULL_HANDLE && views.empty())
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
		{
			for (VkImageView view : views)
			{
				if (view != VK_NULL_HANDLE)
					vkDestroyImageView(m_Device, view, nullptr);
			}
			if (image != VK_NULL_HANDLE) vkDestroyImage(m_Device, image, nullptr);
			if (memory != VK_NULL_HANDLE) vkFreeMemory(m_Device, memory, nullptr);
		}
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredImages.push_back({ image, memory, std::move(views) });
}

void VulkanRHI::DeferDestroyPipeline(VkPipeline pipeline)
{
	if (pipeline == VK_NULL_HANDLE)
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
			vkDestroyPipeline(m_Device, pipeline, nullptr);
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredPipelines.push_back(pipeline);
}

void VulkanRHI::DeferDestroySampler(VkSampler sampler)
{
	if (sampler == VK_NULL_HANDLE)
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
			vkDestroySampler(m_Device, sampler, nullptr);
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredSamplers.push_back(sampler);
}

void VulkanRHI::DeferDestroyShaderModule(VkShaderModule shaderModule)
{
	if (shaderModule == VK_NULL_HANDLE)
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
			vkDestroyShaderModule(m_Device, shaderModule, nullptr);
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredShaderModules.push_back(shaderModule);
}

void VulkanRHI::DeferDestroyAccelerationStructure(VkAccelerationStructureKHR handle, VkBuffer buffer, VkDeviceMemory memory)
{
	if (handle == VK_NULL_HANDLE && buffer == VK_NULL_HANDLE && memory == VK_NULL_HANDLE)
		return;
	if (m_ShuttingDown)
	{
		if (m_Device != VK_NULL_HANDLE)
		{
			if (handle != VK_NULL_HANDLE && m_RaytracingFn.DestroyAS)
				m_RaytracingFn.DestroyAS(m_Device, handle, nullptr);
			if (buffer != VK_NULL_HANDLE) vkDestroyBuffer(m_Device, buffer, nullptr);
			if (memory != VK_NULL_HANDLE) vkFreeMemory(m_Device, memory, nullptr);
		}
		return;
	}
	m_Frames[GetDeferredReleaseFrameSlot()].DeferredAS.push_back({ handle, buffer, memory });
}

void VulkanRHI::InvalidateTextureBinding(const RHITexture* texture)
{
	if (!texture)
		return;
	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
	{
		if (m_CurrentTextures[slot] == texture)
		{
			m_CurrentTextures[slot] = nullptr;
			const uint32 bit = (slot < MAX_MATERIAL_TEXTURE_SLOTS) ? (1u << 1) : (1u << 3);
			m_DirtySetMask |= bit;
			m_DirtyComputeSetMask |= bit;
			m_SampledTexturesDirty = true;
		}
	}
	for (uint32 slot = 0; slot < COMPUTE_UAV_TEXTURE_COUNT; ++slot)
	{
		if (m_ComputeStorageTextures[slot] == texture)
		{
			m_ComputeStorageTextures[slot] = nullptr;
			m_ComputeStorageTextureMips[slot] = 0u;
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
	for (auto& colorTex : m_ActivePassColorTargets)
	{
		if (colorTex == texture)
			colorTex = nullptr;
	}
	if (m_ActivePassDepthTarget == texture)
	{
		m_ActivePassDepthTarget = nullptr;
		m_ActivePassDepthSlice = 0u;
	}
}

void VulkanRHI::InvalidateBufferBinding(const RHIBuffer* buffer)
{
	if (!buffer)
		return;
	if (m_BoundInstanceBuffer == buffer)
	{
		m_BoundInstanceBuffer = nullptr;
		m_BoundInstanceOffset = 0u;
		m_DirtySetMask |= (1u << 2);
		m_DirtyComputeSetMask |= (1u << 2);
	}
	if (m_LastBoundIndexBuffer != VK_NULL_HANDLE)
	{
		auto* vkBuf = static_cast<const VulkanBuffer*>(buffer);
		if (vkBuf->GetVkBuffer() == m_LastBoundIndexBuffer)
			m_LastBoundIndexBuffer = VK_NULL_HANDLE;
	}
	for (uint32 slot = 0; slot < MAX_CONSTANT_BUFFER_SLOTS; ++slot)
	{
		if (m_CachedGraphicsCbvBufs[slot] == buffer)
			m_CachedGraphicsCbvBufs[slot] = nullptr;
		if (m_CachedComputeCbvBufs[slot] == buffer)
			m_CachedComputeCbvBufs[slot] = nullptr;
		if (m_ConstantBuffers[slot].buffer == buffer)
		{
			m_ConstantBuffers[slot].buffer = nullptr;
			m_ConstantBuffers[slot].offset = 0u;
			m_ConstantBuffers[slot].isDynamic = false;
			m_ConstantBufferSizes[slot] = 0u;
			const uint32 bit = (slot == 0u) ? (1u << 0) : ((slot == 1u) ? (1u << 2) : (1u << 3));
			m_DirtySetMask |= bit;
			m_DirtyComputeSetMask |= bit;
		}
	}
	for (uint32 slot = 0; slot < MAX_STORAGE_BUFFERS; ++slot)
	{
		if (m_StorageBuffers[slot] == buffer)
		{
			m_StorageBuffers[slot] = nullptr;
			m_DirtySetMask |= (1u << 3);
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
	for (uint32 slot = 0; slot < COMPUTE_UAV_BUFFER_COUNT; ++slot)
	{
		if (m_ComputeStorageBuffers[slot] == buffer)
		{
			m_ComputeStorageBuffers[slot] = nullptr;
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
}

void VulkanRHI::InvalidateSamplerBinding(const RHISampler* sampler)
{
	if (!sampler)
		return;
	for (uint32 slot = 0; slot < MATERIAL_SAMPLER_COUNT; ++slot)
	{
		if (m_MaterialSamplers[slot] == sampler)
		{
			m_MaterialSamplers[slot] = nullptr;
			m_DirtySetMask |= (1u << 1);
			m_DirtyComputeSetMask |= (1u << 1);
		}
	}
	for (uint32 slot = 0; slot < PASS_SAMPLER_COUNT; ++slot)
	{
		if (m_PassSamplers[slot] == sampler)
		{
			m_PassSamplers[slot] = nullptr;
			m_DirtySetMask |= (1u << 3);
			m_DirtyComputeSetMask |= (1u << 3);
		}
	}
}

uint32 VulkanRHI::RegisterBindlessTexture(VulkanTexture* texture)
{
	if (!m_BindlessSupported || m_ShuttingDown || !m_Device || m_BindlessTextureSet == VK_NULL_HANDLE || !texture)
		return INVALID_BINDLESS_INDEX;
	if (texture->GetVkImageView() == VK_NULL_HANDLE)
		return INVALID_BINDLESS_INDEX;
	if (texture->GetBindlessIndex() != INVALID_BINDLESS_INDEX)
		return texture->GetBindlessIndex();

	uint32 index = INVALID_BINDLESS_INDEX;
	if (!m_FreeBindlessTextureSlots.empty())
	{
		index = m_FreeBindlessTextureSlots.back();
		m_FreeBindlessTextureSlots.pop_back();
	}
	else if (m_NextBindlessTextureSlot < m_MaxBindlessTextures)
	{
		index = m_NextBindlessTextureSlot++;
	}
	else
	{
		return INVALID_BINDLESS_INDEX;
	}

	VkDescriptorImageInfo imgInfo{};
	imgInfo.imageView = texture->GetVkImageView();
	imgInfo.imageLayout = IsDepthVkFormat(texture->GetVkFormat())
		? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
		: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write{};
	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.dstSet = m_BindlessTextureSet;
	write.dstBinding = BINDING_SHIFT_SRV + 0u;
	write.dstArrayElement = index;
	write.descriptorCount = 1u;
	write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
	write.pImageInfo = &imgInfo;
	vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	return index;
}

void VulkanRHI::ReleaseBindlessTexture(uint32 index)
{
	if (!m_BindlessSupported || m_ShuttingDown || index == INVALID_BINDLESS_INDEX)
		return;
	if (m_Device != VK_NULL_HANDLE && m_BindlessTextureSet != VK_NULL_HANDLE &&
		m_FallbackWhiteTexture && m_FallbackWhiteTexture->GetVkImageView() != VK_NULL_HANDLE)
	{
		VkDescriptorImageInfo imgInfo{};
		imgInfo.imageView = m_FallbackWhiteTexture->GetVkImageView();
		imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_SRV + 0u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		write.pImageInfo = &imgInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	}
	if (m_FrameRecording)
		m_Frames[m_CurrentFrameSlot].DeferredFreeBindlessTextures.push_back(index);
	else
		m_FreeBindlessTextureSlots.push_back(index);
}

void VulkanRHI::ReleaseBindlessBuffer(uint32 index)
{
	if (!m_BindlessSupported || m_ShuttingDown || index == INVALID_BINDLESS_INDEX)
		return;
	if (m_Device != VK_NULL_HANDLE && m_BindlessBufferSet != VK_NULL_HANDLE &&
		m_FallbackBuffer && m_FallbackBuffer->GetVkBuffer() != VK_NULL_HANDLE)
	{
		VkDescriptorBufferInfo bufInfo{};
		bufInfo.buffer = m_FallbackBuffer->GetVkBuffer();
		bufInfo.offset = 0;
		bufInfo.range = m_FallbackBuffer->GetSize();

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessBufferSet;
		write.dstBinding = BINDING_SHIFT_SRV + 0u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		write.pBufferInfo = &bufInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	}
	if (m_FrameRecording)
		m_Frames[m_CurrentFrameSlot].DeferredFreeBindlessBuffers.push_back(index);
	else
		m_FreeBindlessBufferSlots.push_back(index);
}

uint32 VulkanRHI::GetBindlessIndex(RHITexture* texture)
{
	if (!m_BindlessSupported || !m_ActiveCommandBuffer || !m_FrameRecording || !texture || !texture->GetNativeHandle())
		return INVALID_BINDLESS_INDEX;
	if (texture->GetDimension() != ETextureDimension::Texture2D || !HasFlag(texture->GetUsage(), ETextureUsage::Sampler))
		return INVALID_BINDLESS_INDEX;

	auto* vkTex = static_cast<VulkanTexture*>(texture);
	uint32 index = vkTex->GetBindlessIndex();
	if (index == INVALID_BINDLESS_INDEX)
	{
		index = RegisterBindlessTexture(vkTex);
		if (index == INVALID_BINDLESS_INDEX)
			return INVALID_BINDLESS_INDEX;
		vkTex->SetBindlessIndex(index);
	}

	const VkImageLayout targetLayout = IsDepthVkFormat(vkTex->GetVkFormat())
		? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
		: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	if (vkTex->GetCurrentLayout() != targetLayout)
	{
		if (m_DynamicRenderingActive)
			SuspendDynamicRendering();
		vkTex->TransitionLayout(m_ActiveCommandBuffer, targetLayout);
	}
	return index;
}

uint32 VulkanRHI::PeekBindlessIndex(RHITexture* texture) const
{
	if (!m_BindlessSupported || !texture || !texture->GetNativeHandle())
		return INVALID_BINDLESS_INDEX;
	if (texture->GetDimension() != ETextureDimension::Texture2D || !HasFlag(texture->GetUsage(), ETextureUsage::Sampler))
		return INVALID_BINDLESS_INDEX;
	return static_cast<const VulkanTexture*>(texture)->GetBindlessIndex();
}

uint32 VulkanRHI::GetBindlessIndex(RHIBuffer* buffer)
{
	if (!m_BindlessSupported || !m_ActiveCommandBuffer || !m_FrameRecording || !buffer || !buffer->GetNativeHandle())
		return INVALID_BINDLESS_INDEX;
	if (buffer->GetSize() < 4u || buffer->GetBufferType() == ERHIBufferType::Constant || buffer->GetBufferType() == ERHIBufferType::Readback)
		return INVALID_BINDLESS_INDEX;

	auto* vkBuf = static_cast<VulkanBuffer*>(buffer);
	uint32 index = vkBuf->GetBindlessIndex();
	if (index == INVALID_BINDLESS_INDEX)
	{
		if (!m_FreeBindlessBufferSlots.empty())
		{
			index = m_FreeBindlessBufferSlots.back();
			m_FreeBindlessBufferSlots.pop_back();
		}
		else if (m_NextBindlessBufferSlot < m_MaxBindlessBuffers)
		{
			index = m_NextBindlessBufferSlot++;
		}
		else
		{
			return INVALID_BINDLESS_INDEX;
		}

		VkDescriptorBufferInfo bufInfo{};
		bufInfo.buffer = vkBuf->GetVkBuffer();
		bufInfo.offset = 0;
		bufInfo.range = vkBuf->GetSize();

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessBufferSet;
		write.dstBinding = BINDING_SHIFT_SRV + 0u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		write.pBufferInfo = &bufInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
		vkBuf->SetBindlessIndex(index);
	}
	return index;
}

void VulkanRHI::BindUnifiedBindlessSets(VkPipelineBindPoint bindPoint, VkPipelineLayout layout, bool& boundFlag)
{
	if (!m_BindlessSupported || !m_ActiveCommandBuffer || layout == VK_NULL_HANDLE)
		return;
	if (!boundFlag && m_BindlessTextureSet != VK_NULL_HANDLE && m_BindlessBufferSet != VK_NULL_HANDLE)
	{
		const VkDescriptorSet bindlessSets[2] = { m_BindlessTextureSet, m_BindlessBufferSet };
		vkCmdBindDescriptorSets(m_ActiveCommandBuffer, bindPoint,
			layout, 4u, 2u, bindlessSets, 0u, nullptr);
		boundFlag = true;
		m_BindlessConstantsDirty = true;
	}
	if (m_BindlessConstantsDirty)
	{
		vkCmdPushConstants(m_ActiveCommandBuffer, layout, VK_SHADER_STAGE_ALL,
			0u, MAX_BINDLESS_ROOT_CONSTANTS * sizeof(uint32), m_BindlessRootConstants);
		m_BindlessConstantsDirty = false;
	}
}

void VulkanRHI::ReleaseBindlessStorageImage(uint32 index)
{
	if (!m_BindlessStorageImagesSupported || m_ShuttingDown || index == INVALID_BINDLESS_INDEX)
		return;
	if (m_Device != VK_NULL_HANDLE && m_BindlessTextureSet != VK_NULL_HANDLE &&
		m_FallbackStorageTexture && m_FallbackStorageTexture->GetVkImageView() != VK_NULL_HANDLE)
	{
		VkDescriptorImageInfo imgInfo{};
		imgInfo.imageView = m_FallbackStorageTexture->GetVkImageView();
		imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_UAV + 0u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		write.pImageInfo = &imgInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	}
	if (m_FrameRecording)
		m_Frames[m_CurrentFrameSlot].DeferredFreeBindlessStorageImages.push_back(index);
	else
		m_FreeBindlessStorageImageSlots.push_back(index);
}

void VulkanRHI::ReleaseBindlessSampler(uint32 index)
{
	if (!m_BindlessSamplersSupported || m_ShuttingDown || index == INVALID_BINDLESS_INDEX)
		return;
	if (m_Device != VK_NULL_HANDLE && m_BindlessTextureSet != VK_NULL_HANDLE &&
		m_FallbackSampler && m_FallbackSampler->GetVkSampler() != VK_NULL_HANDLE)
	{
		VkDescriptorImageInfo sampInfo{};
		sampInfo.sampler = m_FallbackSampler->GetVkSampler();

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_SAMPLER + 1u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		write.pImageInfo = &sampInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
	}
	if (m_FrameRecording)
		m_Frames[m_CurrentFrameSlot].DeferredFreeBindlessSamplers.push_back(index);
	else
		m_FreeBindlessSamplerSlots.push_back(index);
}

uint32 VulkanRHI::GetBindlessUAVIndex(RHITexture* texture, uint32 mip)
{
	if (!m_BindlessStorageImagesSupported || !m_Device || m_BindlessTextureSet == VK_NULL_HANDLE || !texture)
		return INVALID_BINDLESS_INDEX;
	if (!HasFlag(texture->GetUsage(), ETextureUsage::ComputeReadWrite) || mip >= texture->GetMipLevels())
		return INVALID_BINDLESS_INDEX;

	auto* vkTex = static_cast<VulkanTexture*>(texture);
	uint32 index = vkTex->GetBindlessUAVIndex(mip);
	if (index == INVALID_BINDLESS_INDEX)
	{
		VkImageView view = vkTex->GetMipImageView(mip);
		if (view == VK_NULL_HANDLE)
			return INVALID_BINDLESS_INDEX;

		if (!m_FreeBindlessStorageImageSlots.empty())
		{
			index = m_FreeBindlessStorageImageSlots.back();
			m_FreeBindlessStorageImageSlots.pop_back();
		}
		else if (m_NextBindlessStorageImageSlot < m_MaxBindlessStorageImages)
		{
			index = m_NextBindlessStorageImageSlot++;
		}
		else
		{
			return INVALID_BINDLESS_INDEX;
		}

		VkDescriptorImageInfo imgInfo{};
		imgInfo.imageView = view;
		imgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_UAV + 0u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		write.pImageInfo = &imgInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
		vkTex->SetBindlessUAVIndex(mip, index);
	}
	return index;
}

uint32 VulkanRHI::GetBindlessSamplerIndex(RHISampler* sampler)
{
	if (!m_BindlessSamplersSupported || !m_Device || m_BindlessTextureSet == VK_NULL_HANDLE || !sampler)
		return INVALID_BINDLESS_INDEX;

	auto* vkSamp = static_cast<VulkanSampler*>(sampler);
	if (vkSamp->GetVkSampler() == VK_NULL_HANDLE)
		return INVALID_BINDLESS_INDEX;

	uint32 index = vkSamp->GetBindlessIndex();
	if (index == INVALID_BINDLESS_INDEX)
	{
		if (!m_FreeBindlessSamplerSlots.empty())
		{
			index = m_FreeBindlessSamplerSlots.back();
			m_FreeBindlessSamplerSlots.pop_back();
		}
		else if (m_NextBindlessSamplerSlot < m_MaxBindlessSamplers)
		{
			index = m_NextBindlessSamplerSlot++;
		}
		else
		{
			return INVALID_BINDLESS_INDEX;
		}

		VkDescriptorImageInfo sampInfo{};
		sampInfo.sampler = vkSamp->GetVkSampler();

		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessTextureSet;
		write.dstBinding = BINDING_SHIFT_SAMPLER + 1u;
		write.dstArrayElement = index;
		write.descriptorCount = 1u;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
		write.pImageInfo = &sampInfo;
		vkUpdateDescriptorSets(m_Device, 1u, &write, 0u, nullptr);
		vkSamp->SetBindlessIndex(index);
	}
	return index;
}

EResult VulkanRHI::SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset)
{
	const EResult res = RHI::SetBindlessRootConstants(constants, count, offset);
	if (IsFailure(res))
		return res;
	m_ExplicitBindlessConstants = true;
	m_BindlessConstantsDirty = true;
	return EResult::Success;
}

RHIResourceMemoryRequirements VulkanRHI::GetTextureMemoryRequirements(const RHITextureDesc& desc) const
{
	if (m_Device == VK_NULL_HANDLE || desc.width == 0u || desc.height == 0u || desc.format == ETextureFormat::UNKNOWN)
		return RHI::GetTextureMemoryRequirements(desc);

	const VkFormat vkFormat = ToVkFormat(desc.format);
	if (vkFormat == VK_FORMAT_UNDEFINED)
		return RHI::GetTextureMemoryRequirements(desc);

	const bool isDepth = IsDepthVkFormat(vkFormat);
	VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if (HasFlag(desc.usage, ETextureUsage::Sampler)) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
	if (HasFlag(desc.usage, ETextureUsage::RenderTarget) && !isDepth) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	if (HasFlag(desc.usage, ETextureUsage::DepthStencilTarget) || isDepth) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	if (HasFlag(desc.usage, ETextureUsage::ComputeReadWrite)) usage |= VK_IMAGE_USAGE_STORAGE_BIT;

	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.flags = VK_IMAGE_CREATE_ALIAS_BIT;
	if (desc.dimension == ETextureDimension::TextureCube || desc.dimension == ETextureDimension::TextureCubeArray)
		imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	imageInfo.imageType = ToVkImageType(desc.dimension);
	imageInfo.format = vkFormat;
	imageInfo.extent = { desc.width, desc.height, (desc.dimension == ETextureDimension::Texture3D) ? (std::max)(1u, desc.depth) : 1u };
	imageInfo.mipLevels = (std::max)(1u, desc.mipLevels);
	imageInfo.arrayLayers = (desc.dimension == ETextureDimension::Texture3D) ? 1u : (std::max)(1u, desc.arraySize);
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.usage = usage;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VkImage tempImage = VK_NULL_HANDLE;
	if (vkCreateImage(m_Device, &imageInfo, nullptr, &tempImage) != VK_SUCCESS)
		return RHI::GetTextureMemoryRequirements(desc);

	VkMemoryRequirements memReqs{};
	vkGetImageMemoryRequirements(m_Device, tempImage, &memReqs);
	vkDestroyImage(m_Device, tempImage, nullptr);

	RHIResourceMemoryRequirements out{};
	out.sizeBytes = memReqs.size;
	out.alignment = (memReqs.alignment > 0ull) ? memReqs.alignment : 65536ull;
	out.memoryTypeBits = memReqs.memoryTypeBits;
	return out;
}

RHIResourceMemoryRequirements VulkanRHI::GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const
{
	if (m_Device == VK_NULL_HANDLE || sizeBytes == 0ull)
		return RHI::GetBufferMemoryRequirements(sizeBytes, stride, type);

	VkBufferCreateInfo bufInfo{};
	bufInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufInfo.size = sizeBytes;
	bufInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (type == ERHIBufferType::IndirectArgs)
		bufInfo.usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
	bufInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VkBuffer tempBuffer = VK_NULL_HANDLE;
	if (vkCreateBuffer(m_Device, &bufInfo, nullptr, &tempBuffer) != VK_SUCCESS)
		return RHI::GetBufferMemoryRequirements(sizeBytes, stride, type);

	VkMemoryRequirements memReqs{};
	vkGetBufferMemoryRequirements(m_Device, tempBuffer, &memReqs);
	vkDestroyBuffer(m_Device, tempBuffer, nullptr);

	RHIResourceMemoryRequirements out{};
	out.sizeBytes = memReqs.size;
	out.alignment = (memReqs.alignment > 0ull) ? memReqs.alignment : 65536ull;
	out.memoryTypeBits = memReqs.memoryTypeBits;
	return out;
}

RHITransientHeap* VulkanRHI::AllocateTransientHeap(const RHITransientHeapDesc& desc)
{
	if (m_Device == VK_NULL_HANDLE || desc.sizeBytes == 0ull)
		return nullptr;

	// Query compatible device-local memory type for the requested heap category.
	uint32 typeBits = 0xFFFFFFFFu;
	if (desc.heapType == ERHITransientHeapType::Buffer)
	{
		typeBits = GetBufferMemoryRequirements(65536ull, 4u, ERHIBufferType::Storage).memoryTypeBits;
	}
	else
	{
		RHITextureDesc probe{};
		probe.width = 64u;
		probe.height = 64u;
		probe.format = ETextureFormat::R8G8B8A8_UNORM;
		probe.usage = (desc.heapType == ERHITransientHeapType::NonRTDSTexture)
			? (ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite)
			: (ETextureUsage::Sampler | ETextureUsage::RenderTarget);
		typeBits = GetTextureMemoryRequirements(probe).memoryTypeBits;
	}

	uint32 memoryTypeIndex = 0u;
	if (!FindMemoryType(typeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memoryTypeIndex))
		return nullptr;

	return VulkanTransientHeap::Create(this, m_Device, desc, memoryTypeIndex);
}

RHITexture* VulkanRHI::CreateAliasedTexture(RHITransientHeap* heap, uint64 heapOffset, const RHITextureDesc& desc)
{
	if (m_Device == VK_NULL_HANDLE || !heap)
		return nullptr;
	const VkDeviceMemory memory = FromNativeVkHandle<VkDeviceMemory>(heap->GetNativeHandle());
	if (memory == VK_NULL_HANDLE)
		return nullptr;

	VulkanTextureDesc vkDesc{};
	static_cast<RHITextureDesc&>(vkDesc) = desc;
	vkDesc.aliasedMemory = memory;
	vkDesc.aliasedMemoryOffset = heapOffset;
	vkDesc.aliasedHeapOwner = heap;
	return VulkanTexture::Create(this, vkDesc, true);
}

RHIBuffer* VulkanRHI::CreateAliasedBuffer(RHITransientHeap* heap, uint64 heapOffset, uint32 size, uint32 stride, ERHIBufferType type)
{
	if (m_Device == VK_NULL_HANDLE || !heap || size == 0u)
		return nullptr;
	const VkDeviceMemory memory = FromNativeVkHandle<VkDeviceMemory>(heap->GetNativeHandle());
	if (memory == VK_NULL_HANDLE)
		return nullptr;

	RHIBufferDesc bufDesc{};
	bufDesc.bufferType = type;
	bufDesc.size = size;
	bufDesc.stride = stride;
	return VulkanBuffer::CreateAliased(this, bufDesc, memory, heapOffset, heap);
}

EResult VulkanRHI::ResourceBarrierAliasing(RHIResource* beforeResource, RHIResource* afterResource)
{
	(void)beforeResource;
	(void)afterResource;
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return EResult::Fail;
	if (m_DynamicRenderingActive)
		SuspendDynamicRendering();

	VkMemoryBarrier2 barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;

	VkDependencyInfo dep{};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.memoryBarrierCount = 1u;
	dep.pMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2(m_ActiveCommandBuffer, &dep);
	return EResult::Success;
}

RHIAccelerationStructure* VulkanRHI::CreateBottomLevelAS(const RHIRaytracingGeometryDesc& desc)
{
	return VulkanAccelerationStructure::CreateBottomLevel(this, desc);
}

EResult VulkanRHI::UpdateBottomLevelAS(RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc)
{
	return VulkanAccelerationStructure::UpdateBottomLevel(this, bottomLevel, desc);
}

EResult VulkanRHI::BuildTopLevelAS(RHIAccelerationStructure*& topLevel, const RHIRaytracingInstanceDesc* instances, uint32 instanceCount)
{
	return VulkanAccelerationStructure::BuildTopLevel(this, topLevel, instances, instanceCount);
}

EResult VulkanRHI::BindAccelerationStructure(RHIAccelerationStructure* topLevel, uint32 slot)
{
	if (!m_RayQuerySupported)
		return EResult::NotImplemented;
	if (!m_ActiveCommandBuffer || !m_FrameRecording)
		return EResult::Fail;
	if (slot < MAX_MATERIAL_TEXTURE_SLOTS || slot >= MAX_TEXTURE_SLOTS)
		return EResult::InvalidArgument;
	if (topLevel && (topLevel->GetType() != ERHIAccelerationStructureType::TopLevel || !topLevel->GetNativeHandle()))
		return EResult::InvalidArgument;
	m_ComputeAccelerationStructure = topLevel;
	m_ComputeAccelerationStructureSlot = topLevel ? slot : UINT32_MAX;
	m_DirtyComputeSetMask |= (1u << 3);
	return EResult::Success;
}
#pragma endregion

#pragma region Viewport & Scissor
EResult VulkanRHI::SetClearColor(vec4 color)
{
	m_ClearColor = color;
	return EResult::Success;
}

EResult VulkanRHI::SetViewport(int32 x, int32 y, uint32 width, uint32 height)
{
	if (!m_ActiveCommandBuffer || width == 0 || height == 0)
		return EResult::Fail;

	// Vulkan 1.1+ 음수 viewport height로 D3D12와 동일한 NDC(+Y up) -> 프레임버퍼(+Y down) 매핑을 유지한다.
	m_CurrentViewport.x = static_cast<f32>(x);
	m_CurrentViewport.y = static_cast<f32>(y) + static_cast<f32>(height);
	m_CurrentViewport.width = static_cast<f32>(width);
	m_CurrentViewport.height = -static_cast<f32>(height);
	m_CurrentViewport.minDepth = 0.0f;
	m_CurrentViewport.maxDepth = 1.0f;
	vkCmdSetViewport(m_ActiveCommandBuffer, 0, 1, &m_CurrentViewport);
	return EResult::Success;
}

EResult VulkanRHI::SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom)
{
	if (!m_ActiveCommandBuffer || right < left || bottom < top)
		return EResult::InvalidArgument;

	m_CurrentScissor.offset = { static_cast<int32>(left), static_cast<int32>(top) };
	m_CurrentScissor.extent = { right - left, bottom - top };
	vkCmdSetScissor(m_ActiveCommandBuffer, 0, 1, &m_CurrentScissor);
	return EResult::Success;
}
#pragma endregion

#pragma region Pipeline Cache
void VulkanRHI::InitializePipelineCache()
{
	if (m_Device == VK_NULL_HANDLE)
		return;

	const auto cacheDir = PlatformPath::GetProjectRoot() / ".bam" / "cache" / "shaders";
	const auto cachePath = cacheDir / "vulkan.pipelinecache";

	std::vector<uint8> initialData;
	std::error_code ec;
	if (std::filesystem::exists(cachePath, ec))
	{
		std::ifstream file(cachePath, std::ios::binary | std::ios::ate);
		if (file.is_open())
		{
			const auto fileSize = file.tellg();
			if (fileSize > 0 && fileSize < 128 * 1024 * 1024)
			{
				initialData.resize(static_cast<size_t>(fileSize));
				file.seekg(0, std::ios::beg);
				file.read(reinterpret_cast<char*>(initialData.data()), fileSize);
			}
		}
	}

	VkPipelineCacheCreateInfo cacheInfo{};
	cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
	cacheInfo.initialDataSize = initialData.size();
	cacheInfo.pInitialData = initialData.empty() ? nullptr : initialData.data();

	if (vkCreatePipelineCache(m_Device, &cacheInfo, nullptr, &m_PipelineCache) == VK_SUCCESS)
	{
		if (!initialData.empty())
			ENGINE_LOG_INFO("Loaded Vulkan PipelineCache ({} bytes)", initialData.size());
		return;
	}

	// 드라이버·장치 변경으로 기존 캐시 로드가 실패하면 빈 캐시로 재생성한다.
	cacheInfo.initialDataSize = 0;
	cacheInfo.pInitialData = nullptr;
	if (vkCreatePipelineCache(m_Device, &cacheInfo, nullptr, &m_PipelineCache) != VK_SUCCESS)
	{
		ENGINE_LOG_WARN("VulkanRHI: vkCreatePipelineCache failed; pipeline caching disabled.");
		m_PipelineCache = VK_NULL_HANDLE;
	}
}

void VulkanRHI::SavePipelineCache()
{
	if (m_Device == VK_NULL_HANDLE || m_PipelineCache == VK_NULL_HANDLE || !m_PipelineCacheDirty)
		return;

	size_t dataSize = 0;
	if (vkGetPipelineCacheData(m_Device, m_PipelineCache, &dataSize, nullptr) != VK_SUCCESS || dataSize == 0)
		return;

	std::vector<uint8> cacheData(dataSize);
	if (vkGetPipelineCacheData(m_Device, m_PipelineCache, &dataSize, cacheData.data()) != VK_SUCCESS || dataSize == 0)
		return;
	cacheData.resize(dataSize);

	const auto cacheDir = PlatformPath::GetProjectRoot() / ".bam" / "cache" / "shaders";
	std::error_code ec;
	std::filesystem::create_directories(cacheDir, ec);
	const auto cachePath = cacheDir / "vulkan.pipelinecache";
	const auto tempPath = cacheDir / "vulkan.pipelinecache.tmp";

	std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
	if (!out.is_open())
		return;
	out.write(reinterpret_cast<const char*>(cacheData.data()), static_cast<std::streamsize>(cacheData.size()));
	out.close();

	if (out.good())
	{
		std::filesystem::rename(tempPath, cachePath, ec);
		if (ec)
		{
			std::filesystem::remove(cachePath, ec);
			std::filesystem::rename(tempPath, cachePath, ec);
		}
		m_PipelineCacheDirty = false;
		ENGINE_LOG_INFO("Saved Vulkan PipelineCache ({} bytes)", cacheData.size());
	}
}
#pragma endregion

#pragma region Explicit RHI 2.0
void VulkanRHI::InitializeExplicitRHI()
{
	if (m_Device == VK_NULL_HANDLE || m_GraphicsQueue == VK_NULL_HANDLE)
		return;

	m_DirectQueue = VulkanQueue::Create(m_Device, m_GraphicsQueue, m_GraphicsQueueFamilyIndex, ERHIQueueType::Direct, m_TimestampPeriodNs);
	if (m_HasDedicatedComputeQueue && m_ComputeQueue != VK_NULL_HANDLE)
		m_AsyncComputeQueue = VulkanQueue::Create(m_Device, m_ComputeQueue, m_ComputeQueueFamilyIndex, ERHIQueueType::AsyncCompute, m_TimestampPeriodNs);
	if (m_HasDedicatedTransferQueue && m_TransferQueue != VK_NULL_HANDLE)
		m_CopyQueue = VulkanQueue::Create(m_Device, m_TransferQueue, m_TransferQueueFamilyIndex, ERHIQueueType::Copy, m_TimestampPeriodNs);

	m_PrimaryCommandList = VulkanCommandList::CreatePrimaryWrapper(this, m_ActiveCommandBuffer);
	m_ExplicitDevice = VulkanDevice::Create(this);
}

void VulkanRHI::DestroyExplicitRHI()
{
	Safe_Release(m_ExplicitDevice);
	Safe_Release(m_PrimaryCommandList);
	Safe_Release(m_CopyQueue);
	Safe_Release(m_AsyncComputeQueue);
	Safe_Release(m_DirectQueue);
}

RHIDevice* VulkanRHI::GetRHIDevice() const
{
	return m_ExplicitDevice;
}

RHIQueue* VulkanRHI::GetQueue(ERHIQueueType type) const
{
	switch (type)
	{
	case ERHIQueueType::Direct:
		return m_DirectQueue;
	case ERHIQueueType::AsyncCompute:
		return m_AsyncComputeQueue ? m_AsyncComputeQueue : m_DirectQueue;
	case ERHIQueueType::Copy:
		return m_CopyQueue ? m_CopyQueue : m_DirectQueue;
	default:
		return m_DirectQueue;
	}
}

RHICommandList* VulkanRHI::CreateCommandList(ERHIQueueType type)
{
	if (m_Device == VK_NULL_HANDLE)
		return nullptr;

	ERHIQueueType effectiveType = type;
	uint32 familyIndex = m_GraphicsQueueFamilyIndex;
	if (type == ERHIQueueType::AsyncCompute)
	{
		if (m_HasDedicatedComputeQueue)
			familyIndex = m_ComputeQueueFamilyIndex;
		else
			effectiveType = ERHIQueueType::Direct;
	}
	else if (type == ERHIQueueType::Copy)
	{
		if (m_HasDedicatedTransferQueue)
			familyIndex = m_TransferQueueFamilyIndex;
		else
			effectiveType = ERHIQueueType::Direct;
	}
	return VulkanCommandList::CreateStandalone(this, m_Device, familyIndex, effectiveType);
}

RHIFence* VulkanRHI::CreateFence(uint64 initialValue)
{
	if (m_Device == VK_NULL_HANDLE || !m_TimelineSemaphoreSupported)
		return nullptr;
	return VulkanFence::Create(m_Device, initialValue);
}

RHICommandList* VulkanRHI::GetPrimaryCommandList() const
{
	return m_PrimaryCommandList;
}

EResult VulkanRHI::GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const
{
	outStats = {};
	if (m_PhysicalDevice == VK_NULL_HANDLE)
		return EResult::Fail;

	VkPhysicalDeviceMemoryProperties2 memProps2{};
	memProps2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;

	VkPhysicalDeviceMemoryBudgetPropertiesEXT budgetProps{};
	budgetProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
	if (m_MemoryBudgetSupported)
		memProps2.pNext = &budgetProps;

	vkGetPhysicalDeviceMemoryProperties2(m_PhysicalDevice, &memProps2);

	const auto& memProps = memProps2.memoryProperties;
	for (uint32 i = 0u; i < memProps.memoryHeapCount && i < VK_MAX_MEMORY_HEAPS; ++i)
	{
		const bool isDeviceLocal = (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
		const uint64 budget = m_MemoryBudgetSupported ? static_cast<uint64>(budgetProps.heapBudget[i]) : static_cast<uint64>(memProps.memoryHeaps[i].size);
		const uint64 usage = m_MemoryBudgetSupported ? static_cast<uint64>(budgetProps.heapUsage[i]) : 0ull;
		if (isDeviceLocal)
		{
			outStats.vramBudgetBytes += budget;
			outStats.vramUsageBytes += usage;
		}
		else
		{
			outStats.sharedBudgetBytes += budget;
			outStats.sharedUsageBytes += usage;
		}
	}

	outStats.vramBudgetMB = outStats.vramBudgetBytes / (1024ull * 1024ull);
	outStats.vramUsageMB = outStats.vramUsageBytes / (1024ull * 1024ull);
	outStats.sharedUsageMB = outStats.sharedUsageBytes / (1024ull * 1024ull);
	outStats.budgetQuerySupported = m_MemoryBudgetSupported;

	const uint32 activeBindlessTex = (m_NextBindlessTextureSlot >= m_FreeBindlessTextureSlots.size())
		? (m_NextBindlessTextureSlot - static_cast<uint32>(m_FreeBindlessTextureSlots.size())) : 0u;
	const uint32 activeBindlessBuf = (m_NextBindlessBufferSlot >= m_FreeBindlessBufferSlots.size())
		? (m_NextBindlessBufferSlot - static_cast<uint32>(m_FreeBindlessBufferSlots.size())) : 0u;
	outStats.allocatedDescriptors = activeBindlessTex + activeBindlessBuf;

	return m_MemoryBudgetSupported ? EResult::Success : EResult::NotImplemented;
}
#pragma endregion

#pragma region Frame Metrics
void VulkanRHI::BeginPassMetrics(const std::wstring& passName)
{
	RHI::BeginPassMetrics(passName);

	uint32 openIndex = UINT32_MAX;
	VkQueryPool pool = GetCurrentTimestampQueryPool();
	if (m_TimestampQueriesSupported && m_ActiveCommandBuffer != VK_NULL_HANDLE && m_FrameRecording &&
		pool != VK_NULL_HANDLE && (m_TimestampQueryCount + m_OpenTimestampCount + 2u <= MAX_TIMESTAMP_QUERIES))
	{
		const uint32 startIndex = m_TimestampQueryCount++;
		vkCmdWriteTimestamp2(m_ActiveCommandBuffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, pool, startIndex);

		PassQueryRange range{};
		range.passName = passName;
		range.startIndex = startIndex;
		range.depth = static_cast<uint32>(m_OpenPassQueries.size());
		openIndex = static_cast<uint32>(m_ActivePassQueries.size());
		m_ActivePassQueries.push_back(range);
		++m_OpenTimestampCount;
	}
	m_OpenPassQueries.push_back(openIndex);
}

void VulkanRHI::EndPassMetrics()
{
	if (m_OpenPassQueries.empty())
		return;

	const uint32 openIndex = m_OpenPassQueries.back();
	m_OpenPassQueries.pop_back();
	VkQueryPool pool = GetCurrentTimestampQueryPool();
	if (openIndex != UINT32_MAX && m_ActiveCommandBuffer != VK_NULL_HANDLE && pool != VK_NULL_HANDLE &&
		m_TimestampQueryCount < MAX_TIMESTAMP_QUERIES)
	{
		const uint32 endIndex = m_TimestampQueryCount++;
		vkCmdWriteTimestamp2(m_ActiveCommandBuffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, pool, endIndex);
		m_ActivePassQueries[openIndex].endIndex = endIndex;
		--m_OpenTimestampCount;
	}

	RHI::EndPassMetrics();

	if (!m_CurrentFrameMetrics.PassMetrics.empty())
	{
		auto& metric = m_CurrentFrameMetrics.PassMetrics.back();
		if (auto it = m_LastGPUTimestampResults.find(metric.PassName); it != m_LastGPUTimestampResults.end())
			metric.GPUTimeMs = it->second.TimeMs;
	}
}

void VulkanRHI::EndMetricsFrame(bool renderSucceeded)
{
	RHI::EndMetricsFrame(renderSucceeded);
	f32 totalGpuMs = 0.0f;
	for (const auto& pass : m_CurrentFrameMetrics.PassMetrics)
	{
		if (pass.Depth == 0u)
			totalGpuMs += pass.GPUTimeMs;
	}
	m_CurrentFrameMetrics.TotalGPUTimeMs = totalGpuMs;
	m_LastFrameMetrics = m_CurrentFrameMetrics;
}

RHIMemoryStats VulkanRHI::QueryMemoryStats()
{
	RHIGpuMemoryStats gpuStats{};
	GetGpuMemoryStats(gpuStats);
	return gpuStats.ToLegacyMemoryStats();
}
#pragma endregion

END

#endif
