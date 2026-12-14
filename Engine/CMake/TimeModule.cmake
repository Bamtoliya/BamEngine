# Compile the Time module independently without Unity/PCH.
# Only Core leaf headers and Time/Public are visible here.
set(ENGINE_TIME_SOURCES
    "${ENGINE_SOURCE_DIR}/Time/Private/TimeManager.cpp"
)

add_library(EngineTime OBJECT ${ENGINE_TIME_SOURCES})
target_include_directories(EngineTime PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Core/Interface/Public"
    "${ENGINE_SOURCE_DIR}/Core/Logging/Public"
    "${ENGINE_SOURCE_DIR}/Time/Public"
)
target_link_libraries(EngineTime PRIVATE
    fmt::fmt
    glm::glm
)
