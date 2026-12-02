#pragma once

#include "Types.h"

struct InstanceData
{
	Engine::mat4 worldMatrix; // 64 bytes
	Engine::vec4 pickingData; // 16 bytes (x: pickingId, y: 데칼 제외, z: 거리 페이드, w: 식생 구분·잔디 뿌리 색)
	Engine::vec4 customData;  // 16 bytes (나무면 xy에 최저 Y·역높이, 그 외에는 머티리얼 데이터)
};
// instanceData.hlsli의 InstanceData와 크기·순서가 같아야 한다.
static_assert(sizeof(InstanceData) == 96, "InstanceData must be 96 bytes");

struct SpriteInstanceData
{
	Engine::mat4 worldMatrix; // 64 bytes
	Engine::vec4 color;       // 16 bytes
	Engine::vec4 uvTransform; // 16 bytes
	Engine::vec4 pickingData; // 16 bytes (x: pickingId)
};
static_assert(sizeof(SpriteInstanceData) == 112, "SpriteInstanceData must be 112 bytes");