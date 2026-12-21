#pragma once

#include "System.h"

#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif

#include "TransformSystem.h"
#include "CameraSystem.h"
#include "SpringArmSystem.h"
#include "LightSystem.h"
#include "PhysicsSystem.h"

#include "AudioSystem.h"
#include "TerrainSystem.h"
#include "GraphSystem.h"

#include "UIRenderSystem.h"
#include "UISettingsMenuSystem.h"
#include "MeshRenderSystem.h"
#include "SpriteRenderSystem.h"
#include "SpriteAnimationSystem.h"
#include "TilemapRenderSystem.h"
#include "AnimationSystem.h"
#include "AvatarSystem.h"
#include "ParticleSystem.h"
#include "ActionTimelineSystem.h"
#include "CompositeVFXSystem.h"

#if !defined(__EMSCRIPTEN__)
#include "NetworkSystem.h"
#endif
#include "KinematicCharacterSystem.h"
#if BAM_WITH_GAMEPLAY_PACK
#include "ThirdPersonControllerSystem.h"
#endif
#include "RagdollSystem.h"
#include "BuoyancySystem.h"
#include "SplineFollowSystem.h"
#if BAM_WITH_GAMEPLAY_PACK
#include "GameplayCombatSystem.h"
#endif
#include "NavigationSystem.h"
#include "AIDecisionSystem.h"
