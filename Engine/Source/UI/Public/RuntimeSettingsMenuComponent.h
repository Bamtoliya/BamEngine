#pragma once

#include "ComponentAnnotations.h"
#include "RuntimeSettings.h"
#include "SceneEntityReference.h"
#include <entt/entt.hpp>
#include <string>
#include <vector>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_UI_SETTINGS_MENU"), CATEGORY("CATEGORY_UI"))
    struct RuntimeSettingsMenuComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_AUTO_SYNC"), CATEGORY("CATEGORY_UI_FILES"))
        bool autoSyncOnEnable = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_SAVE_ON_APPLY"), CATEGORY("CATEGORY_UI_FILES"))
        bool saveOnApply = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_FILE_PATH"), CATEGORY("CATEGORY_UI_FILES"))
        std::string settingsFilePath = "Config/RuntimeSettings.json";

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_BINDINGS_FILE_PATH"),
            CATEGORY("CATEGORY_UI_FILES"))
        std::string bindingsFilePath = "Config/InputBindings.json";

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_RESOLUTION_DROPDOWN"),
            CATEGORY("CATEGORY_UI_DISPLAY_BINDINGS"))
        SceneEntityReference resolutionDropdown;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_QUALITY_DROPDOWN"),
            CATEGORY("CATEGORY_UI_DISPLAY_BINDINGS"))
        SceneEntityReference qualityDropdown;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_FULLSCREEN_TOGGLE"),
            CATEGORY("CATEGORY_UI_DISPLAY_BINDINGS"))
        SceneEntityReference fullscreenToggle;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_VSYNC_TOGGLE"),
            CATEGORY("CATEGORY_UI_DISPLAY_BINDINGS"))
        SceneEntityReference vsyncToggle;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_MASTER_SLIDER"),
            CATEGORY("CATEGORY_UI_AUDIO_BINDINGS"))
        SceneEntityReference masterVolumeSlider;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_BGM_SLIDER"),
            CATEGORY("CATEGORY_UI_AUDIO_BINDINGS"))
        SceneEntityReference bgmVolumeSlider;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_SFX_SLIDER"),
            CATEGORY("CATEGORY_UI_AUDIO_BINDINGS"))
        SceneEntityReference sfxVolumeSlider;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_UI_SLIDER"),
            CATEGORY("CATEGORY_UI_AUDIO_BINDINGS"))
        SceneEntityReference uiVolumeSlider;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_VOICE_SLIDER"),
            CATEGORY("CATEGORY_UI_AUDIO_BINDINGS"))
        SceneEntityReference voiceVolumeSlider;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_APPLY_BUTTON"),
            CATEGORY("CATEGORY_UI_MENU_ACTIONS"))
        SceneEntityReference applyButton;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_RESET_BUTTON"),
            CATEGORY("CATEGORY_UI_MENU_ACTIONS"))
        SceneEntityReference resetButton;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CLOSE_BUTTON"),
            CATEGORY("CATEGORY_UI_MENU_ACTIONS"))
        SceneEntityReference closeButton;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CONTROLS_BUTTON"),
            CATEGORY("CATEGORY_UI_INPUT_BINDINGS"))
        SceneEntityReference controlsButton;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CONTROLS_PANEL"),
            CATEGORY("CATEGORY_UI_INPUT_BINDINGS"))
        SceneEntityReference controlsPanel;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CONTROLS_LIST"),
            CATEGORY("CATEGORY_UI_INPUT_BINDINGS"))
        SceneEntityReference controlsListContainer;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CONTROLS_RESET_BUTTON"),
            CATEGORY("CATEGORY_UI_INPUT_BINDINGS"))
        SceneEntityReference controlsResetButton;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SETTINGS_CONTROLS_BACK_BUTTON"),
            CATEGORY("CATEGORY_UI_INPUT_BINDINGS"))
        SceneEntityReference controlsBackButton;

        struct KeyBindingRowEntry
        {
            std::string mapId;
            std::string actionId;
            entt::entity labelEntity = entt::null;
            entt::entity buttonEntity = entt::null;
        };

        // 런타임 전용 상태 (직렬화 제외)
        RuntimeSettings pendingSettings{};
        std::vector<KeyBindingRowEntry> keyBindingRows;
        bool hasPendingChanges = false;
        bool initialized = false;
        bool wasVisible = false;
        bool controlsVisible = false;
    };
}
