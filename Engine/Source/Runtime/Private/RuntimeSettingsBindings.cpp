#include "RuntimeSettingsManager.h"
#include "AudioManager.h"
#include "LocalizationManager.h"
#include "RHI.h"
#include "TimeManager.h"

BEGIN(Engine)

void RuntimeSettingsManager::BindRuntime(TimeManager* timeManager, LocalizationManager* localizationManager,
    AudioManager* audioManager, RHI* rhi, RuntimeSettingsHostCallbacks hostCallbacks)
{
    RuntimeSettingsServiceCallbacks serviceCallbacks{};

    if (rhi)
    {
        serviceCallbacks.ApplyVSync = [rhi](bool requested, bool& outActual) -> EResult
        {
            EResult vsyncRes = EResult::Success;
            if (rhi->IsVSyncEnabled() != requested)
                vsyncRes = rhi->SupportsVSync(requested) ? rhi->SetVSync(requested) : EResult::NotImplemented;
            outActual = rhi->IsVSyncEnabled();
            return vsyncRes;
        };
    }

    if (timeManager)
    {
        serviceCallbacks.ApplyTargetFPS = [timeManager](std::int32_t targetFPS)
        {
            timeManager->SetTargetFPS(static_cast<uint32>(targetFPS));
        };
    }

    if (audioManager)
    {
        serviceCallbacks.ApplyAudio = [audioManager](float master, float bgm, float sfx, float ui, float voice)
        {
            audioManager->SetMasterVolume(master);
            audioManager->SetBGMVolume(bgm);
            audioManager->SetSFXVolume(sfx);
            audioManager->SetUIVolume(ui);
            audioManager->SetVoiceVolume(voice);
        };
    }

    if (localizationManager)
    {
        serviceCallbacks.ApplyLanguage = [localizationManager](const std::string& language) -> EResult
        {
            const auto lang = language == "Korean"
                ? ELocalizationLanguage::Korean : ELocalizationLanguage::English;
            return localizationManager->SetCurrentLanguage(lang);
        };
    }

    BindCallbacks(std::move(serviceCallbacks), std::move(hostCallbacks));
}

END
