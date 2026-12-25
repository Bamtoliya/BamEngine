#pragma once

#include "DirectX12RHI.h"
#include "RHITexture.h"
#include <wrl/client.h>

struct DirectX12TextureDesc : public RHITextureDesc
{
	DirectX12TextureDesc() : RHITextureDesc() {}
	DirectX12TextureDesc(const RHITextureDesc& desc) : RHITextureDesc(desc) {}
	ID3D12Resource* nativeHandle = nullptr;
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = { 0 };
	D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
	ID3D12Heap* placedHeap = nullptr;
	Engine::uint64 placedHeapOffset = 0ull;
	Engine::RHITransientHeap* placedHeapOwner = nullptr;
};

BEGIN(Engine)
class DirectX12Texture final : public RHITexture
{
#pragma region Constructor&Destructor
private:
	using DESC = DirectX12TextureDesc;
	DirectX12Texture(DirectX12RHI* rhi) : RHITexture{ rhi } {}
	virtual ~DirectX12Texture() = default;
	EResult Initialize(const DESC& desc);
public:
	static DirectX12Texture* Create(DirectX12RHI* rhi, const DESC& desc = {}, bool isOwned = true);
	virtual void Free() override;
#pragma endregion

#pragma region Bind
public:
	EResult Bind(uint32 slot = 0) override;
#pragma endregion

#pragma region Getter
public:
	D3D12_RESOURCE_STATES GetCurrentState() const { return m_CurrentState; }
	void SetCurrentState(D3D12_RESOURCE_STATES state) { m_CurrentState = state; }

	D3D12_CPU_DESCRIPTOR_HANDLE GetRTVHandle() const { return m_RTVHandle; }
	void SetRTVHandle(D3D12_CPU_DESCRIPTOR_HANDLE handle) { m_RTVHandle = handle; }
	D3D12_CPU_DESCRIPTOR_HANDLE GetSRVHandle() const { return m_SRVHandle; }
	uint32 GetSRVDescriptorIndex() const { return m_SRVDescriptorIndex; }
	void SetSRVHandle(D3D12_CPU_DESCRIPTOR_HANDLE handle) { m_SRVHandle = handle; }

	uint32 GetUAVDescriptorIndex(uint32 mip = 0) const
	{
		return (mip < m_UAVDescriptorIndices.size()) ? m_UAVDescriptorIndices[mip] : INVALID_DESCRIPTOR_INDEX;
	}
	void SetUAVDescriptorIndex(uint32 mip, uint32 index)
	{
		if (mip >= m_UAVDescriptorIndices.size())
			m_UAVDescriptorIndices.resize(static_cast<std::size_t>(mip) + 1u, INVALID_DESCRIPTOR_INDEX);
		m_UAVDescriptorIndices[mip] = index;
	}

	D3D12_GPU_DESCRIPTOR_HANDLE GetSRVGPUHandle() const { return m_SRVGPUHandle; }
	void SetSRVGPUHandle(D3D12_GPU_DESCRIPTOR_HANDLE handle) { m_SRVGPUHandle = handle; }
	
	D3D12_CPU_DESCRIPTOR_HANDLE GetDSVHandle(uint32 slice = 0) const
	{
		if (m_Dimension == ETextureDimension::TextureCube && slice < 6)
			return m_CubeDSVHandles[slice];
		return m_DSVHandle;
	}
	void SetDSVHandle(D3D12_CPU_DESCRIPTOR_HANDLE handle) { m_DSVHandle = handle; }
#pragma endregion


public:
	virtual void* GetNativeHandle() const override { return m_Texture.Get(); }
	virtual void SetNativeHandle(void* nativeHandle) override
	{
		m_Texture = static_cast<ID3D12Resource*>(nativeHandle);
	}
	virtual uint64 GetImGuiTextureHandle() const override { return static_cast<uint64>(m_SRVGPUHandle.ptr); }
	virtual uint32 GetNativeResourceState() const override { return static_cast<uint32>(m_CurrentState); }
private:
	Microsoft::WRL::ComPtr<ID3D12Resource> m_Texture = { nullptr };
	RHITransientHeap* m_PlacedHeapOwner = nullptr;
	bool m_IsOwned = { true };

	D3D12_RESOURCE_STATES m_CurrentState = D3D12_RESOURCE_STATE_COMMON;

	static constexpr uint32 INVALID_DESCRIPTOR_INDEX = UINT32_MAX;

	uint32 m_RTVDescriptorIndex = INVALID_DESCRIPTOR_INDEX;
	uint32 m_DSVDescriptorIndex = INVALID_DESCRIPTOR_INDEX;
	uint32 m_SRVDescriptorIndex = INVALID_DESCRIPTOR_INDEX;
	std::vector<uint32> m_UAVDescriptorIndices;

	uint32 m_CubeDSVDescriptorIndices[6] = { INVALID_DESCRIPTOR_INDEX, INVALID_DESCRIPTOR_INDEX, INVALID_DESCRIPTOR_INDEX, INVALID_DESCRIPTOR_INDEX, INVALID_DESCRIPTOR_INDEX, INVALID_DESCRIPTOR_INDEX };
	D3D12_CPU_DESCRIPTOR_HANDLE m_CubeDSVHandles[6] = {};

	D3D12_CPU_DESCRIPTOR_HANDLE m_RTVHandle = { 0 };
	D3D12_CPU_DESCRIPTOR_HANDLE m_SRVHandle = { 0 };
	D3D12_GPU_DESCRIPTOR_HANDLE m_SRVGPUHandle = { 0 };
	D3D12_CPU_DESCRIPTOR_HANDLE m_DSVHandle = { 0 };
};
END