# Compile Network transport, protocol, session, RPC, and prediction core independently without Unity/PCH.
# Enforces isolation from World/Scene/Render/Gameplay/Runtime and ECS.
set(ENGINE_NETWORK_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/Network/Private/Transport/NetworkAddress.cpp"
    "${ENGINE_SOURCE_DIR}/Network/Private/Transport/SocketTransport.cpp"
)
if(BAMENGINE_WITH_NETWORK_MODULE)
    list(APPEND ENGINE_NETWORK_CORE_SOURCES
        "${ENGINE_SOURCE_DIR}/Network/Private/Protocol/PacketStream.cpp"
        "${ENGINE_SOURCE_DIR}/Network/Private/Protocol/PacketDispatcher.cpp"
        "${ENGINE_SOURCE_DIR}/Network/Private/Session/NetworkConnection.cpp"
        "${ENGINE_SOURCE_DIR}/Network/Private/Session/NetworkDriver.cpp"
        "${ENGINE_SOURCE_DIR}/Network/Private/NetworkRpc.cpp"
        "${ENGINE_SOURCE_DIR}/Network/Private/NetworkPrediction.cpp"
    )
endif()

add_library(EngineNetworkCore OBJECT ${ENGINE_NETWORK_CORE_SOURCES})
target_include_directories(EngineNetworkCore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Network/Public"
    "${ENGINE_SOURCE_DIR}/Network/Public/Transport"
    "${ENGINE_SOURCE_DIR}/Network/Public/Protocol"
    "${ENGINE_SOURCE_DIR}/Network/Public/Session"
)
target_link_libraries(EngineNetworkCore PRIVATE
    glm::glm
)
