#include <gtest/gtest.h>
#include <platform/apartment_manager.h>

#include <thread>
#include <atomic>
#include <vector>

using namespace custom;

class ApartmentManagerTest : public ::testing::Test {
protected:
    ApartmentManager manager;
};

// --- Инициализация ---

TEST_F(ApartmentManagerTest, InitializeMTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));
    EXPECT_TRUE(manager.IsRunning());
    EXPECT_EQ(ApartmentModel::MTA, manager.GetModel());
}

TEST_F(ApartmentManagerTest, InitializeSTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::STA));
    EXPECT_TRUE(manager.IsRunning());
    EXPECT_EQ(ApartmentModel::STA, manager.GetModel());
}

TEST_F(ApartmentManagerTest, InitializeNA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::NA));
    EXPECT_TRUE(manager.IsRunning());
    EXPECT_EQ(ApartmentModel::NA, manager.GetModel());
}

TEST_F(ApartmentManagerTest, DoubleInitializeFails) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));
    EXPECT_EQ(E_UNEXPECTED, manager.Initialize(ApartmentModel::MTA));
}

// --- Shutdown ---

TEST_F(ApartmentManagerTest, ShutdownMTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));
    manager.Shutdown();
    EXPECT_FALSE(manager.IsRunning());
}

TEST_F(ApartmentManagerTest, ShutdownSTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::STA));
    manager.Shutdown();
    EXPECT_FALSE(manager.IsRunning());
}

TEST_F(ApartmentManagerTest, DoubleShutdownIsSafe) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));
    manager.Shutdown();
    manager.Shutdown(); // Безопасно
}

// --- ExecuteInApartment (MTA) ---

TEST_F(ApartmentManagerTest, ExecuteMTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));

    bool called = false;
    HRESULT hr = manager.ExecuteInApartment([&]() -> HRESULT {
        called = true;
        return S_OK;
    });

    EXPECT_EQ(S_OK, hr);
    EXPECT_TRUE(called);
}

// --- ExecuteInApartment (STA) ---

TEST_F(ApartmentManagerTest, ExecuteSTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::STA));

    bool called = false;
    DWORD callerThreadId = GetCurrentThreadId();
    DWORD executorThreadId = 0;

    HRESULT hr = manager.ExecuteInApartment([&]() -> HRESULT {
        called = true;
        executorThreadId = GetCurrentThreadId();
        return S_OK;
    });

    EXPECT_EQ(S_OK, hr);
    EXPECT_TRUE(called);
    // STA выполняется в другом потоке
    EXPECT_NE(callerThreadId, executorThreadId);
}

// --- ExecuteInApartment (NA) ---

TEST_F(ApartmentManagerTest, ExecuteNA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::NA));

    bool called = false;
    HRESULT hr = manager.ExecuteInApartment([&]() -> HRESULT {
        called = true;
        return S_OK;
    });

    EXPECT_EQ(S_OK, hr);
    EXPECT_TRUE(called);
}

// --- CreateObjectWithFactory ---

TEST_F(ApartmentManagerTest, CreateWithFactoryMTA) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));

    IUnknown* obj = nullptr;
    HRESULT hr = manager.CreateObjectWithFactory(
        [](IUnknown** ppObj) -> HRESULT {
            // Простой mock
            class Mock : public IUnknown {
            public:
                std::atomic<ULONG> ref{1};
                HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
                    *ppv = this; AddRef(); return S_OK;
                }
                ULONG STDMETHODCALLTYPE AddRef() override { return ++ref; }
                ULONG STDMETHODCALLTYPE Release() override {
                    ULONG c = --ref; if (c == 0) delete this; return c;
                }
            };
            *ppObj = new Mock();
            return S_OK;
        },
        &obj
    );

    EXPECT_EQ(S_OK, hr);
    EXPECT_NE(nullptr, obj);
    if (obj) obj->Release();
}

// --- Null checks ---

TEST_F(ApartmentManagerTest, ExecuteNullFunctionReturnsError) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::MTA));
    EXPECT_EQ(E_INVALIDARG, manager.ExecuteInApartment(nullptr));
}

// --- Многопоточность STA ---

TEST_F(ApartmentManagerTest, ConcurrentSTAExecute) {
    ASSERT_EQ(S_OK, manager.Initialize(ApartmentModel::STA));

    constexpr int kThreads = 5;
    constexpr int kIterations = 20;
    std::atomic<int> totalCalls{0};
    DWORD staThreadId = 0;

    // Определяем thread ID STA-потока
    manager.ExecuteInApartment([&]() -> HRESULT {
        staThreadId = GetCurrentThreadId();
        return S_OK;
    });

    std::vector<std::thread> threads;
    std::atomic<int> errors{0};

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kIterations; ++i) {
                HRESULT hr = manager.ExecuteInApartment([&]() -> HRESULT {
                    // Все вызовы должны выполняться в одном STA-потоке
                    if (GetCurrentThreadId() != staThreadId) {
                        return E_FAIL;
                    }
                    totalCalls.fetch_add(1);
                    return S_OK;
                });
                if (FAILED(hr)) errors.fetch_add(1);
            }
        });
    }

    for (auto& t : threads) t.join();

    EXPECT_EQ(0, errors.load());
    EXPECT_EQ(kThreads * kIterations, totalCalls.load());
}
