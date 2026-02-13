cmake_minimum_required(VERSION 3.20)
project(custom_com_runtime LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Windows SDK и COM
if(WIN32)
 add_definitions(-DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX)
endif()

# Библиотека ядра
add_library(com_runtime STATIC
 src/core/object_pool.cpp
 src/core/pool_session.cpp
 src/core/recycling_policy.cpp
 src/core/circuit_breaker.cpp
 src/core/ab_router.cpp
 src/monitoring/event_dispatcher.cpp
 src/monitoring/health_monitor.cpp
 src/monitoring/latency_tracker.cpp
 src/monitoring/metrics_exporter.cpp
 src/monitoring/trace_collector.cpp
 src/proxy/jita_session.cpp
 src/platform/apartment_manager.cpp
 # Phase 3: PBT
 src/pbt/scenario_generator.cpp
 src/pbt/differential_runner.cpp
 src/pbt/scenario_runners.cpp
)

target_include_directories(com_runtime PUBLIC
 ${CMAKE_CURRENT_SOURCE_DIR}/include
 ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(com_runtime PUBLIC ole32 oleaut32)

# Тесты
enable_testing()
add_subdirectory(tests)
