#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHIShader.h"
#include "VulkanTypes.h"
#include <array>
#include <string>
#include <vector>

BEGIN(Engine)

enum class EVulkanImageDim : uint8
{
	Unknown = 0,
	Tex2D,
	Tex2DUint,
	Tex2DArray,
	Tex3D,
	TexCube,
};

struct VulkanVertexInputSlot
{
	std::string SemanticName;
	uint32 SemanticIndex = 0;
	uint32 Location = 0;
};

class VulkanShader final : public RHIShader
{
	using DESC = RHIShaderDesc;

public:
	static constexpr uint32 SET1_SRV_SLOTS = 16u;
	static constexpr uint32 SET3_SRV_SLOTS = MAX_PASS_TEXTURE_SLOTS;

private:
	VulkanShader(RHI* rhi) : RHIShader(rhi) {}
	virtual ~VulkanShader() = default;
	EResult Initialize(const DESC& desc);

public:
	static VulkanShader* Create(RHI* rhi, const DESC& desc);
	virtual void Free() override;

public:
	VkShaderModule GetShaderModule() const { return m_ShaderModule; }
	bool UsesAccelerationStructure() const { return m_UsesAccelerationStructure; }
	uint32 GetSet3StorageBufferMask() const { return m_Set3StorageBufferMask; }
	const std::array<EVulkanImageDim, SET1_SRV_SLOTS>& GetSet1ImageDims() const { return m_Set1ImageDims; }
	const std::array<EVulkanImageDim, SET3_SRV_SLOTS>& GetSet3ImageDims() const { return m_Set3ImageDims; }
	const std::array<uint8, SET1_SRV_SLOTS>& GetSet1ArrayCounts() const { return m_Set1ArrayCounts; }
	const std::array<uint8, SET3_SRV_SLOTS>& GetSet3ArrayCounts() const { return m_Set3ArrayCounts; }
	const std::vector<VulkanVertexInputSlot>& GetVertexInputs() const { return m_VertexInputs; }
	virtual void UpdateBytecode(const std::vector<uint8>& bytecode) override;
	virtual void* GetNativeHandle() const override { return ToNativeVkHandle(m_ShaderModule); }
	virtual void SetNativeHandle(void* nativeHandle) override { m_ShaderModule = FromNativeVkHandle<VkShaderModule>(nativeHandle); }

private:
	EResult CreateModuleFromBytecode(const std::vector<uint8>& bytecode);
	void ReflectSpirvMetadata(const std::vector<uint8>& bytecode);
	void DestroyModule();

private:
	VkShaderModule m_ShaderModule = VK_NULL_HANDLE;
	bool m_UsesAccelerationStructure = false;
	uint32 m_Set3StorageBufferMask = 0u;
	std::array<EVulkanImageDim, SET1_SRV_SLOTS> m_Set1ImageDims{};
	std::array<EVulkanImageDim, SET3_SRV_SLOTS> m_Set3ImageDims{};
	std::array<uint8, SET1_SRV_SLOTS> m_Set1ArrayCounts{};
	std::array<uint8, SET3_SRV_SLOTS> m_Set3ArrayCounts{};
	std::vector<VulkanVertexInputSlot> m_VertexInputs;
};

END

#endif
