# Compile pure spline math/geometry implementations independently without Unity/PCH.
# Only Core/Public, Spline/Public, and GLM are visible here, enforcing isolation from World/Physics/Render.
set(ENGINE_SPLINE_CORE_SOURCES
    "${ENGINE_SOURCE_DIR}/Spline/Private/SplineCurve.cpp"
    "${ENGINE_SOURCE_DIR}/Spline/Private/SplineDistanceTable.cpp"
)
if(BAMENGINE_WITH_SPLINE_MODULE)
    list(APPEND ENGINE_SPLINE_CORE_SOURCES
        "${ENGINE_SOURCE_DIR}/Spline/Private/SplineFrameTable.cpp"
        "${ENGINE_SOURCE_DIR}/Spline/Private/SplinePlacement.cpp"
    )
endif()

add_library(EngineSplineCore OBJECT ${ENGINE_SPLINE_CORE_SOURCES})
target_include_directories(EngineSplineCore PRIVATE
    "${ENGINE_SOURCE_DIR}/Core/Public"
    "${ENGINE_SOURCE_DIR}/Spline/Public"
)
target_link_libraries(EngineSplineCore PRIVATE glm::glm)
