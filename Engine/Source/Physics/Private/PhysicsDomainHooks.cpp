#include "PhysicsDomainHooks.h"

BEGIN(Engine)

namespace
{
	PhysicsAnimatorHooks g_AnimatorHooks{};
	PhysicsRenderHooks g_RenderHooks{};
	PhysicsTerrainHooks g_TerrainHooks{};
	PhysicsTilemapHooks g_TilemapHooks{};
}

void PhysicsDomainHooks::SetAnimatorHooks(const PhysicsAnimatorHooks& hooks) noexcept
{
	g_AnimatorHooks = hooks;
}

const PhysicsAnimatorHooks& PhysicsDomainHooks::GetAnimatorHooks() noexcept
{
	return g_AnimatorHooks;
}

void PhysicsDomainHooks::SetRenderHooks(const PhysicsRenderHooks& hooks) noexcept
{
	g_RenderHooks = hooks;
}

const PhysicsRenderHooks& PhysicsDomainHooks::GetRenderHooks() noexcept
{
	return g_RenderHooks;
}

void PhysicsDomainHooks::SetTerrainHooks(const PhysicsTerrainHooks& hooks) noexcept
{
	g_TerrainHooks = hooks;
}

const PhysicsTerrainHooks& PhysicsDomainHooks::GetTerrainHooks() noexcept
{
	return g_TerrainHooks;
}

void PhysicsDomainHooks::SetTilemapHooks(const PhysicsTilemapHooks& hooks) noexcept
{
	g_TilemapHooks = hooks;
}

const PhysicsTilemapHooks& PhysicsDomainHooks::GetTilemapHooks() noexcept
{
	return g_TilemapHooks;
}

END
