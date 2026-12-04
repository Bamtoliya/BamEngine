#pragma once

#include "RenderPass.h"
#include "RHITexture.h"

#pragma region Constructor&Destructor
EResult RenderPass::Initialize(void* arg)
{
	if (!arg) return EResult::InvalidArgument;
	CAST_DESC
	m_Desc = *desc;
	return EResult::Success;
}
RenderPass* RenderPass::Create(void* arg)
{
	RenderPass* instance = new RenderPass();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}
#pragma endregion

void RenderPass::SetPassSampledTexture(uint32 slot, RHITexture* texture)
{
	if (!texture)
	{
		m_PassSampledTextures.erase(slot);
		return;
	}
	auto& input = m_PassSampledTextures[slot];
	if (input.get() == texture) return;

	Safe_AddRef(texture);
	input = std::shared_ptr<RHITexture>(texture, [](RHITexture* value) { Safe_Release(value); });
}
