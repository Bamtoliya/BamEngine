#pragma once
#include "Animation.h"
EResult Animation::Initialize(void* arg)
{
	if (IsFailure(Resource::Initialize(arg)))
		return EResult::Fail;
	CAST_DESC
		m_Name = desc->Name;
	m_Tracks = desc->Tracks;
	m_MorphTracks = desc->MorphTracks;
	m_Duration = desc->Duration;
	m_TicksPerSecond = desc->TicksPerSecond;

	return EResult::Success;
}
Animation* Animation::Create(void* arg)
{
	Animation* instance = new Animation();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}
void Animation::Free()
{
	m_Tracks.clear();
	m_MorphTracks.clear();
	m_Duration = 0.0;
	m_TicksPerSecond = 0.0;
}