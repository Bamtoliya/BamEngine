set(ENGINE_RL_BENCHMARK_SOURCES
    "${ENGINE_SOURCE_DIR}/Simulation/Private/CartPoleEnvironment.cpp"
)

if(BAMENGINE_WITH_SIMULATION_MODULE AND NOT BAMENGINE_SHIPPING)
    add_library(EngineRLBenchmarks OBJECT ${ENGINE_RL_BENCHMARK_SOURCES})
    target_include_directories(EngineRLBenchmarks PRIVATE
        "${ENGINE_SOURCE_DIR}/Core/Public"
        "${ENGINE_SOURCE_DIR}/Simulation/Public"
    )
    target_link_libraries(EngineRLBenchmarks PRIVATE glm::glm)
endif()
