#pragma once

#include "RenderTarget.h"
#include "Renderer.h"


#pragma region Constructor&Destructor
EResult RenderTarget::Initialize(void* arg) 
{
	if (!arg) return EResult::InvalidArgument;
	CAST_DESC
	m_Name = desc->name;
	m_FixedSize = desc->fixedSize;
	m_SizeScale = desc->sizeScale;
	RHI* rhi = Renderer::Get().GetRHI();
    m_Texture = rhi->CreateTexture(desc->textureDesc);
    return m_Texture ? EResult::Success : EResult::Fail;
}

RenderTarget* RenderTarget::Create(void* arg)
{
	RenderTarget* instance = new RenderTarget();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void RenderTarget::Free()
{
	Safe_Release(m_Texture);
}
#pragma endregion

#pragma region Texture Management
EResult RenderTarget::Resize(uint32 width, uint32 height)
{
    if (!m_Texture || width == 0 || height == 0)
        return EResult::InvalidArgument;

    if (m_Texture->GetWidth() == width && m_Texture->GetHeight() == height)
        return EResult::Success;

    RHI* rhi = Renderer::Get().GetRHI();
    if (!rhi)
        return EResult::Fail;

    RHITextureDesc desc = m_Texture->GetDesc();
    desc.width = width;
    desc.height = height;

    RHITexture* newTexture = rhi->CreateTexture(desc);
    if (!newTexture)
        return EResult::Fail;

    RHITexture* oldTexture = m_Texture;
    m_Texture = newTexture;
    m_PrePassCopyRevision = 0;
    Safe_Release(oldTexture);

    return EResult::Success;
}
#pragma endregion

