#pragma once

#include "CameraComponent.h"
#include "PixelPerfectCameraComponent.h"
#include "LightComponent.h"
#include "SpriteRendererComponent.h"
#include "StaticMeshRendererComponent.h"
#include "ModelRendererComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "SkyAtmosphereComponent.h"
#include "WindComponent.h"
#include "SurfaceWetnessComponent.h"
#include "SurfaceWetnessReceiverComponent.h"
#include "SceneWeatherComponent.h"
#include "RainVolumeComponent.h"
#include "FogComponent.h"
#include "LocalFogVolumeComponent.h"
#include "FluidSmokeVolumeComponent.h"
#include "ParticleFluidVolumeComponent.h"
#include "UnderwaterVolumeComponent.h"
#include "DecalComponent.h"
#include "VolumetricCloudComponent.h"
#include "ProbeGIVolumeComponent.h"
#include "TerrainComponent.h"
#include "PostProcessComponent.h"
#include "LODGroupComponent.h"
#include "SpriteAnimationComponent.h"
#include "AnimatorComponent.h"
#include "ParticleEmitterComponent.h"
#include "ParticleEffectComponent.h"
#include "CompositeVFXComponent.h"
#include "TrailComponent.h"
#ifndef BAM_WITH_TILEMAP_MODULE
#define BAM_WITH_TILEMAP_MODULE 1
#endif
#if BAM_WITH_TILEMAP_MODULE
#include "TilemapComponent.h"
#endif
