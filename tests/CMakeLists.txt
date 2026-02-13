include(FetchContent)

FetchContent_Declare(
 googletest
 GIT_REPOSITORY https://github.com/google/googletest.git
 GIT_TAG v1.14.0
)

# Не устанавливать GTest глобально
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# === Phase 1: Unit-тесты ===
add_executable(pool_tests
 unit/pool_tests.cpp
)
target_link_libraries(pool_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME PoolUnitTests COMMAND pool_tests)

# === Phase 1: Integration-тесты ===
add_executable(pool_integration_tests
 integration/pool_integration_tests.cpp
)
target_link_libraries(pool_integration_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME PoolIntegrationTests COMMAND pool_integration_tests)

# === Phase 1: Бенчмарки ===
add_executable(pool_benchmarks
 benchmarks/pool_benchmarks.cpp
)
target_link_libraries(pool_benchmarks PRIVATE com_runtime)
# Бенчмарки не добавляем в ctest — запускаются вручную

# === Phase 2: Бенчмарки ===
add_executable(pool_benchmarks_phase2
 benchmarks/pool_benchmarks_phase2.cpp
)
target_link_libraries(pool_benchmarks_phase2 PRIVATE com_runtime)
# Бенчмарки не добавляем в ctest — запускаются вручную

# === Phase 2: Event Dispatcher тесты ===
add_executable(event_dispatcher_tests
 unit/event_dispatcher_tests.cpp
)
target_link_libraries(event_dispatcher_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME EventDispatcherTests COMMAND event_dispatcher_tests)

# === Phase 2: Recycling тесты ===
add_executable(recycling_tests
 unit/recycling_tests.cpp
)
target_link_libraries(recycling_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME RecyclingTests COMMAND recycling_tests)

# === Phase 2: Health Monitor тесты ===
add_executable(health_monitor_tests
 unit/health_monitor_tests.cpp
)
target_link_libraries(health_monitor_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME HealthMonitorTests COMMAND health_monitor_tests)

# === Phase 2: JITA тесты ===
add_executable(jita_tests
 unit/jita_tests.cpp
)
target_link_libraries(jita_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME JitaTests COMMAND jita_tests)

# === Phase 2: CRM тесты ===
add_executable(crm_tests
 unit/crm_tests.cpp
)
target_link_libraries(crm_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME CrmTests COMMAND crm_tests)

# === Phase 2: Apartment Manager тесты ===
add_executable(apartment_tests
 unit/apartment_tests.cpp
)
target_link_libraries(apartment_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME ApartmentTests COMMAND apartment_tests)

# === Phase 2: Apartment Integration тесты ===
add_executable(apartment_integration_tests
 integration/apartment_integration_tests.cpp
)
target_link_libraries(apartment_integration_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME ApartmentIntegrationTests COMMAND apartment_integration_tests)


# === Phase 4: Metrics тесты ===
add_executable(metrics_tests
 unit/metrics_tests.cpp
)
target_link_libraries(metrics_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME MetricsTests COMMAND metrics_tests)

# === Phase 4: Trace тесты ===
add_executable(trace_tests
 unit/trace_tests.cpp
)
target_link_libraries(trace_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME TraceTests COMMAND trace_tests)

# === Phase 4: Priority Queue тесты ===
add_executable(priority_queue_tests
 unit/priority_queue_tests.cpp
)
target_link_libraries(priority_queue_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME PriorityQueueTests COMMAND priority_queue_tests)

# === Phase 4: Hot Reload тесты ===
add_executable(hot_reload_tests
 unit/hot_reload_tests.cpp
)
target_link_libraries(hot_reload_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME HotReloadTests COMMAND hot_reload_tests)

# === Phase 4: Circuit Breaker тесты ===
add_executable(circuit_breaker_tests
 unit/circuit_breaker_tests.cpp
)
target_link_libraries(circuit_breaker_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME CircuitBreakerTests COMMAND circuit_breaker_tests)

# === Phase 4: A/B Router тесты ===
add_executable(ab_router_tests
 unit/ab_router_tests.cpp
)
target_link_libraries(ab_router_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME AbRouterTests COMMAND ab_router_tests)

# === Phase 3: Property-Based Testing ===
add_executable(pbt_tests
 pbt/pbt_tests.cpp
)
target_link_libraries(pbt_tests PRIVATE com_runtime GTest::gtest_main)
add_test(NAME PbtTests COMMAND pbt_tests)

# === Phase 5: Real-World COM Automation тесты ===
add_executable(real_world_tests
    real_world/excel_word_test.cpp
    real_world/office_automation.cpp
)
target_link_libraries(real_world_tests PRIVATE com_runtime GTest::gtest_main oleaut32)
# Не в ctest — требует Office
# add_test(NAME RealWorldTests COMMAND real_world_tests)

# === Phase 5: Real-World бенчмарки ===
add_executable(real_world_benchmarks
    real_world/real_world_benchmarks.cpp
    real_world/office_automation.cpp
)
target_link_libraries(real_world_benchmarks PRIVATE com_runtime oleaut32)
