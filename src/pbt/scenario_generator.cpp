#include <custom/pbt/scenario_generator.h>
#include <random>
#include <sstream>
#include <iomanip>

namespace custom::pbt {

ScenarioGenerator::ScenarioGenerator(uint32_t seed) 
    : rng_(seed) {
}

Scenario ScenarioGenerator::GenerateScenario() {
    Scenario scenario;
    
    // Генерируем уникальный ID
    std::ostringstream oss;
    oss << "scenario_" << std::setw(8) << std::setfill('0') << std::hex 
        << std::uniform_int_distribution<uint32_t>(0, 0xFFFFFFFF)(rng_);
    scenario.id = oss.str();
    
    // Генерируем описание
    std::ostringstream desc;
    desc << "PBT scenario with " 
         << std::uniform_int_distribution<uint32_t>(minOperations_, maxOperations_)(rng_) 
         << " operations, " 
         << std::uniform_int_distribution<uint32_t>(minThreads_, maxThreads_)(rng_) 
         << " threads";
    scenario.description = desc.str();
    
    // Генерируем конфигурацию
    scenario.config = GenerateRandomConfig();
    
    // Генерируем количество потоков и операций
    scenario.threadCount = std::uniform_int_distribution<uint32_t>(minThreads_, maxThreads_)(rng_);
    scenario.durationMs = std::uniform_int_distribution<uint32_t>(minDurationMs_, maxDurationMs_)(rng_);
    
    // Генерируем операции
    uint32_t opCount = std::uniform_int_distribution<uint32_t>(minOperations_, maxOperations_)(rng_);
    scenario.operations.reserve(opCount);
    
    for (uint32_t i = 0; i < opCount; ++i) {
        uint32_t threadId = std::uniform_int_distribution<uint32_t>(0, scenario.threadCount - 1)(rng_);
        scenario.operations.push_back(GenerateRandomOperation(threadId));
    }
    
    // Случайно определяем, должен ли сценарий вызвать сбой
    std::bernoulli_distribution crashDist(0.05); // 5% сценариев должны вызывать сбой
    scenario.shouldCrash = crashDist(rng_);
    
    return scenario;
}

std::vector<Scenario> ScenarioGenerator::GenerateBatch(size_t count) {
    std::vector<Scenario> batch;
    batch.reserve(count);
    
    for (size_t i = 0; i < count; ++i) {
        batch.push_back(GenerateScenario());
    }
    
    return batch;
}

void ScenarioGenerator::SetParameterRanges(
    uint32_t minThreads, uint32_t maxThreads,
    uint32_t minOperations, uint32_t maxOperations,
    uint32_t minDurationMs, uint32_t maxDurationMs) {
    
    minThreads_ = minThreads;
    maxThreads_ = maxThreads;
    minOperations_ = minOperations;
    maxOperations_ = maxOperations;
    minDurationMs_ = minDurationMs;
    maxDurationMs_ = maxDurationMs;
}

Operation ScenarioGenerator::GenerateRandomOperation(uint32_t threadId) {
    Operation op;
    op.threadId = threadId;
    
    // Распределение типов операций
    std::discrete_distribution<int> typeDist({40, 30, 20, 5, 5});
    // Indices: 0=Acquire, 1=Release, 2=CallMethod, 3=SimulateError, 4=Wait
    
    int typeIdx = typeDist(rng_);
    switch (typeIdx) {
        case 0:
            op.type = OperationType::Acquire;
            op.expectSuccess = true;
            break;
        case 1:
            op.type = OperationType::Release;
            op.expectSuccess = true;
            break;
        case 2:
            op.type = OperationType::CallMethod;
            op.methodName = "TestMethod" + std::to_string(std::uniform_int_distribution<int>(1, 10)(rng_));
            op.expectSuccess = true;
            break;
        case 3:
            op.type = OperationType::SimulateError;
            op.expectSuccess = false;
            break;
        case 4:
            op.type = OperationType::Wait;
            op.expectSuccess = true;
            break;
    }
    
    // Генерируем задержку
    op.delayMs = RandomDelay(100); // до 100 мс задержка перед операцией
    
    return op;
}

PoolConfig ScenarioGenerator::GenerateRandomConfig() {
    PoolConfig config;
    
    // Случайные размеры пула
    config.minSize = std::uniform_int_distribution<uint32_t>(1, 5)(rng_);
    config.maxSize = std::uniform_int_distribution<uint32_t>(config.minSize, 20)(rng_);
    
    // Случайный таймаут
    config.acquireTimeoutMs = std::uniform_int_distribution<uint32_t>(100, 5000)(rng_);
    config.healthCheckIntervalMs = std::uniform_int_distribution<uint32_t>(10000, 60000)(rng_);
    
    // Phase 2 параметры
    std::bernoulli_distribution boolDist(0.3);
    config.enableJita = boolDist(rng_);
    config.maxObjectAgeMs = boolDist(rng_) ? std::uniform_int_distribution<uint32_t>(1000, 60000)(rng_) : 0;
    config.maxCallCount = boolDist(rng_) ? std::uniform_int_distribution<uint32_t>(10, 1000)(rng_) : 0;
    config.orphanTimeoutMs = boolDist(rng_) ? std::uniform_int_distribution<uint32_t>(1000, 10000)(rng_) : 0;
    config.hungCallTimeoutMs = boolDist(rng_) ? std::uniform_int_distribution<uint32_t>(1000, 10000)(rng_) : 0;
    
    // Apartment model
    std::discrete_distribution<int> aptDist({60, 30, 10});
    // Indices: 0=MTA, 1=STA, 2=NA
    int aptIdx = aptDist(rng_);
    switch (aptIdx) {
        case 0:
            config.apartmentModel = ApartmentModel::MTA;
            break;
        case 1:
            config.apartmentModel = ApartmentModel::STA;
            break;
        case 2:
            config.apartmentModel = ApartmentModel::NA;
            break;
    }
    
    return config;
}

uint64_t ScenarioGenerator::RandomDelay(uint64_t maxMs) {
    std::uniform_int_distribution<uint64_t> dist(0, maxMs);
    return dist(rng_);
}

} // namespace custom::pbt
