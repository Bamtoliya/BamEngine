#include "RenderDomainHooks.h"

BEGIN(Engine)

namespace
{
	RenderVFXHooks g_VFXHooks{};
	RenderSpriteHooks g_SpriteHooks{};
	RenderSplineHooks g_SplineHooks{};
	RenderTerrainWaterHooks g_TerrainWaterHooks{};
}

void RenderDomainHooks::SetVFXHooks(const RenderVFXHooks& hooks) noexcept
{
	g_VFXHooks = hooks;
}

const RenderVFXHooks& RenderDomainHooks::GetVFXHooks() noexcept
{
	return g_VFXHooks;
}

void RenderDomainHooks::SetSpriteHooks(const RenderSpriteHooks& hooks) noexcept
{
	g_SpriteHooks = hooks;
}

const RenderSpriteHooks& RenderDomainHooks::GetSpriteHooks() noexcept
{
	return g_SpriteHooks;
}

void RenderDomainHooks::SetSplineHooks(const RenderSplineHooks& hooks) noexcept
{
	g_SplineHooks = hooks;
}

const RenderSplineHooks& RenderDomainHooks::GetSplineHooks() noexcept
{
	return g_SplineHooks;
}

void RenderDomainHooks::SetTerrainWaterHooks(const RenderTerrainWaterHooks& hooks) noexcept
{
	g_TerrainWaterHooks = hooks;
}

const RenderTerrainWaterHooks& RenderDomainHooks::GetTerrainWaterHooks() noexcept
{
	return g_TerrainWaterHooks;
}

END
