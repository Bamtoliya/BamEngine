#include "RuntimeSettingsManager.h"

#include "Logger.h"
#include "EngineServiceSlot.h"
#include "ReflectionRegistry.h"

BEGIN(Engine)

namespace { EngineServiceSlot<RuntimeSettingsManager> s_RuntimeSettingsManagerSlot; }

RuntimeSettingsManager* RuntimeSettingsManager::CreateInstance(void* arg)
{
    auto* instance = new RuntimeSettingsManager();
    if (IsFailure(instance->Initialize(arg)))
    {
        delete instance;
        return nullptr;
    }
    return instance;
}
void RuntimeSettingsManager::BindActiveInstance(RuntimeSettingsManager* instance) noexcept { s_RuntimeSettingsManagerSlot.Bind(instance); }
void RuntimeSettingsManager::UnbindActiveInstance(RuntimeSettingsManager* instance) noexcept { s_RuntimeSettingsManagerSlot.Unbind(instance); }
RuntimeSettingsManager* RuntimeSettingsManager::Create(void* arg) { return s_RuntimeSettingsManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
RuntimeSettingsManager& RuntimeSettingsManager::Get()
{
    if (!s_RuntimeSettingsManagerSlot.IsBound())
        Create(nullptr);
    return s_RuntimeSettingsManagerSlot.GetRequired();
}
int32_t RuntimeSettingsManager::Destroy() { return s_RuntimeSettingsManagerSlot.DestroyActive(); }
bool RuntimeSettingsManager::IsCreated() noexcept { return s_RuntimeSettingsManagerSlot.IsBound(); }

EResult RuntimeSettingsManager::Initialize(void*)
{
    m_AppliedSettings = {};
    return EResult::Success;
}

void RuntimeSettingsManager::Free()
{
    UnbindRuntime();
    m_OnSettingsChanged.Clear();
}

void RuntimeSettingsManager::BindCallbacks(RuntimeSettingsServiceCallbacks serviceCallbacks,
    RuntimeSettingsHostCallbacks hostCallbacks)
{
    m_ServiceCallbacks = std::move(serviceCallbacks);
    m_HostCallbacks = std::move(hostCallbacks);
}

void RuntimeSettingsManager::UnbindRuntime()
{
    m_ServiceCallbacks = {};
    m_HostCallbacks = {};
}

void RuntimeSettingsManager::SetHostCallbacks(RuntimeSettingsHostCallbacks hostCallbacks)
{
    m_HostCallbacks = std::move(hostCallbacks);
}

RuntimeSettingsCapabilities RuntimeSettingsManager::GetCapabilities() const noexcept
{
    RuntimeSettingsCapabilities caps;
    caps.CanApplyDisplay = static_cast<bool>(m_HostCallbacks.ApplyDisplay);
    caps.CanApplyVSync = static_cast<bool>(m_ServiceCallbacks.ApplyVSync);
    caps.CanApplyTargetFPS = static_cast<bool>(m_ServiceCallbacks.ApplyTargetFPS);
    caps.CanApplyAudio = static_cast<bool>(m_ServiceCallbacks.ApplyAudio);
    caps.CanApplyLanguage = static_cast<bool>(m_ServiceCallbacks.ApplyLanguage);
    caps.CanApplyQuality = static_cast<bool>(m_HostCallbacks.ApplyQuality);
    return caps;
}

RuntimeSettingsApplyResult RuntimeSettingsManager::ApplySettings(const RuntimeSettings& candidate, bool forceApply)
{
    RuntimeSettingsApplyResult result;
    if (!candidate.HasValidValues())
    {
        result.FailedFields = candidate.ValidateFields();
        if (result.FailedFields == ERuntimeSettingField::None)
            result.FailedFields = ERuntimeSettingField::All;
        result.FailureReason = "Invalid runtime settings values or unsupported SchemaVersion";
        BAM_LOG(Warn, "Engine", "Config", "Rejected runtime settings: {}", result.FailureReason);
        return result;
    }

    const ERuntimeSettingField diff = m_AppliedSettings.DiffFields(candidate);
    const ERuntimeSettingField targetFields = forceApply ? ERuntimeSettingField::All : diff;
    if (targetFields == ERuntimeSettingField::None)
    {
        result.Succeeded = true;
        return result;
    }

    RuntimeSettings nextApplied = m_AppliedSettings;
    ERuntimeSettingField actualChanged = ERuntimeSettingField::None;

    // Display (Resolution / Fullscreen)
    const ERuntimeSettingField displayMask = ERuntimeSettingField::Resolution | ERuntimeSettingField::Fullscreen;
    if ((targetFields & displayMask) != ERuntimeSettingField::None)
    {
        const ERuntimeSettingField requestedDisplay = targetFields & displayMask;
        if (m_HostCallbacks.ApplyDisplay)
        {
            const EResult displayRes = m_HostCallbacks.ApplyDisplay(
                candidate.ResolutionWidth, candidate.ResolutionHeight, candidate.Fullscreen);
            if (displayRes == EResult::Success)
            {
                nextApplied.ResolutionWidth = candidate.ResolutionWidth;
                nextApplied.ResolutionHeight = candidate.ResolutionHeight;
                nextApplied.Fullscreen = candidate.Fullscreen;
                result.AppliedFields |= requestedDisplay;
                actualChanged |= (diff & displayMask);
            }
            else if (displayRes == EResult::NotImplemented)
            {
                result.UnsupportedFields |= requestedDisplay;
            }
            else
            {
                result.FailedFields |= requestedDisplay;
            }
        }
        else
        {
            nextApplied.ResolutionWidth = candidate.ResolutionWidth;
            nextApplied.ResolutionHeight = candidate.ResolutionHeight;
            nextApplied.Fullscreen = candidate.Fullscreen;
            result.UnsupportedFields |= requestedDisplay;
            actualChanged |= (diff & displayMask);
        }
    }

    // VSync
    if (HasFlag(targetFields, ERuntimeSettingField::VSync))
    {
        if (m_ServiceCallbacks.ApplyVSync)
        {
            bool actualVSync = candidate.VSync;
            const EResult vsyncRes = m_ServiceCallbacks.ApplyVSync(candidate.VSync, actualVSync);

            if (vsyncRes == EResult::Success && actualVSync == candidate.VSync)
            {
                nextApplied.VSync = actualVSync;
                result.AppliedFields |= ERuntimeSettingField::VSync;
                if (m_AppliedSettings.VSync != nextApplied.VSync)
                    actualChanged |= ERuntimeSettingField::VSync;
            }
            else if (vsyncRes == EResult::NotImplemented)
            {
                result.UnsupportedFields |= ERuntimeSettingField::VSync;
            }
            else
            {
                result.FailedFields |= ERuntimeSettingField::VSync;
            }
        }
        else
        {
            nextApplied.VSync = candidate.VSync;
            result.UnsupportedFields |= ERuntimeSettingField::VSync;
            if (m_AppliedSettings.VSync != nextApplied.VSync)
                actualChanged |= ERuntimeSettingField::VSync;
        }
    }

    // TargetFPS
    if (HasFlag(targetFields, ERuntimeSettingField::TargetFPS))
    {
        if (m_ServiceCallbacks.ApplyTargetFPS)
        {
            m_ServiceCallbacks.ApplyTargetFPS(candidate.TargetFPS);
            nextApplied.TargetFPS = candidate.TargetFPS;
            result.AppliedFields |= ERuntimeSettingField::TargetFPS;
        }
        else
        {
            nextApplied.TargetFPS = candidate.TargetFPS;
            result.UnsupportedFields |= ERuntimeSettingField::TargetFPS;
        }
        if (m_AppliedSettings.TargetFPS != nextApplied.TargetFPS)
            actualChanged |= ERuntimeSettingField::TargetFPS;
    }

    // Quality / RenderScale
    const ERuntimeSettingField qualityMask = ERuntimeSettingField::QualityPreset | ERuntimeSettingField::RenderScale;
    if ((targetFields & qualityMask) != ERuntimeSettingField::None)
    {
        const ERuntimeSettingField requestedQuality = targetFields & qualityMask;
        if (m_HostCallbacks.ApplyQuality)
        {
            const EResult qualityRes = m_HostCallbacks.ApplyQuality(candidate.QualityPreset, candidate.RenderScale);
            if (qualityRes == EResult::Success)
            {
                nextApplied.QualityPreset = candidate.QualityPreset;
                nextApplied.RenderScale = candidate.RenderScale;
                result.AppliedFields |= requestedQuality;
                actualChanged |= (diff & qualityMask);
            }
            else if (qualityRes == EResult::NotImplemented)
            {
                result.UnsupportedFields |= requestedQuality;
            }
            else
            {
                result.FailedFields |= requestedQuality;
            }
        }
        else
        {
            nextApplied.QualityPreset = candidate.QualityPreset;
            nextApplied.RenderScale = candidate.RenderScale;
            result.UnsupportedFields |= requestedQuality;
            actualChanged |= (diff & qualityMask);
        }
    }

    // Audio
    if (HasFlag(targetFields, ERuntimeSettingField::Audio))
    {
        if (m_ServiceCallbacks.ApplyAudio)
        {
            m_ServiceCallbacks.ApplyAudio(
                candidate.MasterVolume, candidate.BGMVolume, candidate.SFXVolume,
                candidate.UIVolume, candidate.VoiceVolume);
            result.AppliedFields |= ERuntimeSettingField::Audio;
        }
        else
        {
            result.UnsupportedFields |= ERuntimeSettingField::Audio;
        }
        nextApplied.MasterVolume = candidate.MasterVolume;
        nextApplied.BGMVolume = candidate.BGMVolume;
        nextApplied.SFXVolume = candidate.SFXVolume;
        nextApplied.UIVolume = candidate.UIVolume;
        nextApplied.VoiceVolume = candidate.VoiceVolume;
        if (HasFlag(diff, ERuntimeSettingField::Audio))
            actualChanged |= ERuntimeSettingField::Audio;
    }

    // Language
    if (HasFlag(targetFields, ERuntimeSettingField::Language))
    {
        if (m_ServiceCallbacks.ApplyLanguage)
        {
            if (m_ServiceCallbacks.ApplyLanguage(candidate.Language) == EResult::Success)
            {
                nextApplied.Language = candidate.Language;
                result.AppliedFields |= ERuntimeSettingField::Language;
                if (m_AppliedSettings.Language != nextApplied.Language)
                    actualChanged |= ERuntimeSettingField::Language;
            }
            else
            {
                result.FailedFields |= ERuntimeSettingField::Language;
            }
        }
        else
        {
            nextApplied.Language = candidate.Language;
            result.UnsupportedFields |= ERuntimeSettingField::Language;
            if (m_AppliedSettings.Language != nextApplied.Language)
                actualChanged |= ERuntimeSettingField::Language;
        }
    }

    m_AppliedSettings = std::move(nextApplied);
    result.ChangedFields = actualChanged;
    result.Succeeded = (result.FailedFields == ERuntimeSettingField::None);
    if (!result.Succeeded)
        result.FailureReason = "One or more runtime settings failed to apply";

    if (actualChanged != ERuntimeSettingField::None)
        m_OnSettingsChanged.Broadcast(m_AppliedSettings, actualChanged);

    return result;
}

RuntimeSettingsApplyResult RuntimeSettingsManager::ResetToDefaults()
{
    return ApplySettings(GetDefaultSettings(), true);
}

ConfigLoadResult RuntimeSettingsManager::LoadFromFile(const std::filesystem::path& path,
    const reflection::Registry* registry)
{
    const reflection::Registry* targetRegistry = registry;
    if (!targetRegistry && ReflectionRegistry::IsCreated())
        targetRegistry = &ReflectionRegistry::Get().GetRegistry();

    if (!targetRegistry)
    {
        return { EConfigLoadStatus::Failed,
            { archive::ArchiveErrorCode::UnsupportedType, "RuntimeSettings" }, {} };
    }

    RuntimeSettings candidate{};
    const ConfigLoadResult loadResult = ConfigManager::Load(candidate, path, *targetRegistry);
    if (loadResult.Status != EConfigLoadStatus::Loaded)
        return loadResult;

    if (!candidate.HasValidValues())
    {
        BAM_LOG(Warn, "Engine", "Config",
            "Rejected RuntimeSettings file '{}' due to invalid value or SchemaVersion ({})",
            path.string(), candidate.SchemaVersion);
        return { EConfigLoadStatus::Failed,
            { archive::ArchiveErrorCode::InvalidValue, "RuntimeSettings" }, {} };
    }

    const ERuntimeSettingField changed = m_AppliedSettings.DiffFields(candidate);
    m_AppliedSettings = std::move(candidate);
    if (changed != ERuntimeSettingField::None)
        m_OnSettingsChanged.Broadcast(m_AppliedSettings, changed);

    return loadResult;
}

ConfigSaveResult RuntimeSettingsManager::SaveToFile(const std::filesystem::path& path,
    const reflection::Registry* registry) const
{
    if (!m_AppliedSettings.HasValidValues())
        return { { archive::ArchiveErrorCode::InvalidValue, "RuntimeSettings" }, {} };

    const reflection::Registry* targetRegistry = registry;
    if (!targetRegistry && ReflectionRegistry::IsCreated())
        targetRegistry = &ReflectionRegistry::Get().GetRegistry();

    if (!targetRegistry)
        return { { archive::ArchiveErrorCode::UnsupportedType, "RuntimeSettings" }, {} };

    return ConfigManager::Save(m_AppliedSettings, path, *targetRegistry);
}

DelegateHandle RuntimeSettingsManager::AddChangeListener(SettingsChangedCallback callback)
{
    return m_OnSettingsChanged.Add(std::move(callback));
}

void RuntimeSettingsManager::RemoveChangeListener(DelegateHandle handle)
{
    m_OnSettingsChanged.Remove(handle);
}

END