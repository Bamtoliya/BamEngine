#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHITexture.h"
#include <unordered_map>
#include <webgpu/webgpu.h>

BEGIN(Engine)

class ENGINE_API WebGPUTexture final : public RHITexture
{
private:
	WebGPUTexture(RHI* rhi) : RHITexture(rhi) {}
	virtual ~WebGPUTexture() = default;
	EResult Initialize(const RHITextureDesc& desc);
	EResult InitializeExternal(uint32 width, uint32 height, ETextureFormat format);

public:
	static WebGPUTexture* Create(RHI* rhi, const RHITextureDesc& desc);
	static WebGPUTexture* CreateExternal(RHI* rhi, uint32 width, uint32 height, ETextureFormat format);
	virtual void Free() override;

public:
	static WGPUTextureFormat ToWGPUFormat(ETextureFormat format);
	static ETextureFormat FromWGPUFormat(WGPUTextureFormat format);
	static bool IsDepthFormat(ETextureFormat format);

	void UpdateExternalTexture(WGPUTexture texture);
	void ResizeExternalMetadata(uint32 width, uint32 height, ETextureFormat format);
	EResult UploadData(const RHITextureDesc& desc, uint32 dstX, uint32 dstY);

	WGPUTexture GetWGPUTexture() const { return m_Texture; }
	WGPUTextureView GetWGPUTextureView() const { return m_TextureView; }
	WGPUTextureView GetDepthOnlyView();
	WGPUTextureView GetSliceView(uint32 slice, uint32 mip = 0);
	WGPUTextureView GetMipStorageView(uint32 mip = 0);
	WGPUTextureFormat GetNativeFormat() const { return m_NativeFormat; }
	bool IsExternal() const { return m_IsExternal; }

	virtual void* GetNativeHandle() const override { return m_Texture; }
	virtual void SetNativeHandle(void* nativeHandle) override { UpdateExternalTexture(static_cast<WGPUTexture>(nativeHandle)); }

private:
	void ReleaseView();

private:
	WGPUTexture m_Texture = nullptr;
	WGPUTextureView m_TextureView = nullptr;
	WGPUTextureView m_DepthOnlyView = nullptr;
	std::unordered_map<uint64, WGPUTextureView> m_SubViews;
	WGPUTextureFormat m_NativeFormat = WGPUTextureFormat_Undefined;
	bool m_IsExternal = false;
};

END

#endif
