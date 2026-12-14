# Compile AudioMixer independently without Unity/PCH or FMOD.
# Enforces isolation from World/Render/Resource/Runtime and backend audio SDKs.
set(ENGINE_AUDIO_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/Audio/Private/AudioMixer.cpp"
)

add_library(EngineAudioCore OBJECT ${ENGINE_AUDIO_CORE_SOURCES})
target_include_directories(EngineAudioCore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Reflection/Public"
    "${ENGINE_SOURCE_DIR}/Audio/Public"
)
target_link_libraries(EngineAudioCore PRIVATE
    Reflection::Runtime
    Archive::Json
    glm::glm
)
