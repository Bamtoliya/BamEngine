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
#include "GraphSystem.h"

#include "UIRenderSystem.h"
#include "UISettingsMenuSystem.h"
#include "MeshRenderSystem.h"
#include "SpriteRenderSystem.h"
#include "SpriteAnimationSystem.h"
#include "AnimationSystem.h"
#include "ParticleSystem.h"
#include "CompositeVFXSystem.h"
#include "ScreenEffectSystem.h"

#include "KinematicCharacterSystem.h"
#if BAM_WITH_GAMEPLAY_PACK
#include "ThirdPersonControllerSystem.h"
#endif
#include "RagdollSystem.h"
#include "BuoyancySystem.h"
#if BAM_WITH_GAMEPLAY_PACK
#include "GameplayCombatSystem.h"
#endif
