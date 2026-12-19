#include "JobSystem.h"
#include "System.h"
#include "SystemScheduler.h"
#include "World.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace Engine;

namespace
{
	void Require(bool condition, const char* message)
	{
		if (!condition)
		{
			std::fprintf(stderr, "[SystemSchedulerCheck] FAILED: %s\n", message);
			std::exit(1);
		}
	}

	struct CompA { int Value = 0; };
	struct CompB { int Value = 0; };
	struct CompC { int Value = 0; };
	struct CompShared { int Value = 0; };
	struct CompMainThread { int Value = 0; };

	class ParallelDisjointSystemA final : public ISystem
	{
	public:
		static ParallelDisjointSystemA* Create() { return new ParallelDisjointSystemA(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompA>().AllowParallel(true);
		}
	};

	class ParallelDisjointSystemB final : public ISystem
	{
	public:
		static ParallelDisjointSystemB* Create() { return new ParallelDisjointSystemB(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompB>().AllowParallel(true);
		}
	};

	class ParallelDisjointSystemC final : public ISystem
	{
	public:
		static ParallelDisjointSystemC* Create() { return new ParallelDisjointSystemC(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompC>().AllowParallel(true);
		}
	};

	class SharedWriterSystem1 final : public ISystem
	{
	public:
		static SharedWriterSystem1* Create() { return new SharedWriterSystem1(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompShared>().AllowParallel(true);
		}
	};

	class SharedWriterSystem2 final : public ISystem
	{
	public:
		static SharedWriterSystem2* Create() { return new SharedWriterSystem2(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompShared>().AllowParallel(true);
		}
	};

	class SharedReaderSystem1 final : public ISystem
	{
	public:
		static SharedReaderSystem1* Create() { return new SharedReaderSystem1(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Read<CompShared>().AllowParallel(true);
		}
	};

	class SharedReaderSystem2 final : public ISystem
	{
	public:
		static SharedReaderSystem2* Create() { return new SharedReaderSystem2(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Read<CompShared>().AllowParallel(true);
		}
	};

	class MainThreadDeclaredSystem final : public ISystem
	{
	public:
		static MainThreadDeclaredSystem* Create() { return new MainThreadDeclaredSystem(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Write<CompMainThread>().AllowParallel(false);
		}
	};

	class OrderMiddleSystem;
	class OrderLastSystem;

	class OrderFirstSystem final : public ISystem
	{
	public:
		static OrderFirstSystem* Create() { return new OrderFirstSystem(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.Before<OrderMiddleSystem>().AllowParallel(true);
		}
	};

	class OrderMiddleSystem final : public ISystem
	{
	public:
		static OrderMiddleSystem* Create() { return new OrderMiddleSystem(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.AllowParallel(true);
		}
	};

	class OrderLastSystem final : public ISystem
	{
	public:
		static OrderLastSystem* Create() { return new OrderLastSystem(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.After<OrderMiddleSystem>().AllowParallel(true);
		}
	};

	class CycleSystemB;

	class CycleSystemA final : public ISystem
	{
	public:
		static CycleSystemA* Create() { return new CycleSystemA(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.After<CycleSystemB>().AllowParallel(true);
		}
	};

	class CycleSystemB final : public ISystem
	{
	public:
		static CycleSystemB* Create() { return new CycleSystemB(); }
		void Free() override {}
		ComponentAccessDesc GetAccessDesc() const override
		{
			return ComponentAccessDesc{}.After<CycleSystemA>().AllowParallel(true);
		}
	};
}

int main()
{
	JobSystem::Get().Initialize(4u, 1u);
	Require(JobSystem::Get().IsInitialized(), "JobSystem must be initialized for SystemSchedulerCheck.");

	const std::thread::id mainThreadId = std::this_thread::get_id();

	// (a) Disjoint parallel systems in the same wave actually execute concurrently on JobSystem worker threads
	{
		ParallelDisjointSystemA sysA;
		ParallelDisjointSystemB sysB;
		ParallelDisjointSystemC sysC;
		std::vector<ISystem*> systems = { &sysA, &sysB, &sysC };

		SystemScheduler scheduler;
		scheduler.Compile(systems);
		Require(!scheduler.HasCycle(), "Disjoint parallel systems must not have a cycle.");
		Require(scheduler.GetWaveCount() == 1, "Disjoint parallel systems should be scheduled into 1 wave.");

		std::atomic<int> inFlight{ 0 };
		std::atomic<int> maxInFlight{ 0 };
		std::atomic<int> executedCount{ 0 };

		scheduler.Execute(systems, [&](ISystem*)
		{
			const int current = inFlight.fetch_add(1, std::memory_order_acq_rel) + 1;
			int observedMax = maxInFlight.load(std::memory_order_relaxed);
			while (current > observedMax && !maxInFlight.compare_exchange_weak(observedMax, current, std::memory_order_acq_rel)) {}

			// Bounded wait so worker threads reliably overlap without risking deadlock.
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
			while (maxInFlight.load(std::memory_order_acquire) < 2 && std::chrono::steady_clock::now() < deadline)
			{
				std::this_thread::yield();
			}

			executedCount.fetch_add(1, std::memory_order_relaxed);
			inFlight.fetch_sub(1, std::memory_order_acq_rel);
		});

		Require(executedCount.load() == 3, "All 3 disjoint parallel systems must execute.");
		Require(maxInFlight.load() >= 2, "Disjoint parallel systems must overlap concurrently (maxInFlight >= 2).");
	}

	// (b) Read-Write and Write-Write conflicting systems never overlap concurrently and preserve order
	{
		SharedWriterSystem1 writer1;
		SharedReaderSystem1 reader1;
		SharedReaderSystem2 reader2;
		SharedWriterSystem2 writer2;
		std::vector<ISystem*> systems = { &writer1, &reader1, &reader2, &writer2 };

		SystemScheduler scheduler;
		scheduler.Compile(systems);
		Require(!scheduler.HasCycle(), "Conflict DAG must be acyclic.");
		// Wave 0: writer1 | Wave 1: reader1, reader2 (concurrent reads) | Wave 2: writer2
		Require(scheduler.GetWaveCount() == 3, "Expected 3 waves: Write -> [Read, Read] -> Write.");

		std::atomic<int> writerActive{ 0 };
		std::atomic<int> readerActive{ 0 };
		std::atomic<bool> sawOverlapViolation{ false };
		std::mutex orderMutex;
		std::vector<std::string> log;

		scheduler.Execute(systems, [&](ISystem* sys)
		{
			if (sys == &writer1 || sys == &writer2)
			{
				if (writerActive.fetch_add(1, std::memory_order_acq_rel) > 0 || readerActive.load(std::memory_order_acquire) > 0)
					sawOverlapViolation.store(true, std::memory_order_relaxed);
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
				{
					std::lock_guard<std::mutex> lock(orderMutex);
					log.emplace_back(sys == &writer1 ? "W1" : "W2");
				}
				writerActive.fetch_sub(1, std::memory_order_acq_rel);
			}
			else
			{
				if (writerActive.load(std::memory_order_acquire) > 0)
					sawOverlapViolation.store(true, std::memory_order_relaxed);
				readerActive.fetch_add(1, std::memory_order_acq_rel);
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
				{
					std::lock_guard<std::mutex> lock(orderMutex);
					log.emplace_back(sys == &reader1 ? "R1" : "R2");
				}
				readerActive.fetch_sub(1, std::memory_order_acq_rel);
			}
		});

		Require(!sawOverlapViolation.load(), "Conflicting writer/reader systems must never overlap.");
		Require(log.size() == 4, "All 4 systems must execute.");
		Require(log.front() == "W1", "First writer must complete before readers.");
		Require(log.back() == "W2", "Second writer must execute after both readers.");
	}

	// (c) MainThreadOnly = true systems always execute on the caller thread ID
	{
		ParallelDisjointSystemA sysA;
		ParallelDisjointSystemB sysB;
		MainThreadDeclaredSystem sysMT;
		std::vector<ISystem*> systems = { &sysA, &sysB, &sysMT };

		SystemScheduler scheduler;
		scheduler.Compile(systems);
		Require(!scheduler.HasCycle(), "MainThread + Parallel systems must be acyclic.");
		Require(scheduler.GetWaveCount() == 1, "Disjoint parallel + MainThread system share Wave 0.");

		std::thread::id mtObservedId{};
		std::atomic<int> totalExecuted{ 0 };

		scheduler.Execute(systems, [&](ISystem* sys)
		{
			if (sys == &sysMT)
				mtObservedId = std::this_thread::get_id();
			totalExecuted.fetch_add(1, std::memory_order_relaxed);
		});

		Require(totalExecuted.load() == 3, "All 3 systems must run.");
		Require(mtObservedId == mainThreadId, "MainThreadOnly system must run on the caller thread.");
	}

	// (d) Explicit After<T>() / Before<T>() ordering is honored (even against registration order)
	{
		OrderLastSystem last;
		OrderMiddleSystem middle;
		OrderFirstSystem first;
		// Intentionally reversed registration order: Last, Middle, First
		std::vector<ISystem*> systems = { &last, &middle, &first };

		SystemScheduler scheduler;
		scheduler.Compile(systems);
		Require(!scheduler.HasCycle(), "Explicit ordering DAG must be acyclic.");
		Require(scheduler.GetWaveCount() == 3, "Explicit chain First -> Middle -> Last must produce 3 waves.");

		std::vector<std::string> order;
		scheduler.Execute(systems, [&](ISystem* sys)
		{
			if (sys == &first) order.emplace_back("First");
			else if (sys == &middle) order.emplace_back("Middle");
			else if (sys == &last) order.emplace_back("Last");
		});

		Require(order.size() == 3 && order[0] == "First" && order[1] == "Middle" && order[2] == "Last",
			"Explicit Before<T>() / After<T>() ordering must run First -> Middle -> Last.");
	}

	// (e) Cyclic dependency is detected (HasCycle() == true) and safely falls back to sequential execution
	{
		CycleSystemA cycleA;
		CycleSystemB cycleB;
		std::vector<ISystem*> systems = { &cycleA, &cycleB };

		SystemScheduler scheduler;
		scheduler.Compile(systems);
		Require(scheduler.HasCycle(), "Cyclic dependency must set HasCycle() == true.");
		Require(!scheduler.GetCycleDiagnostic().empty(), "Cycle diagnostic message must be populated.");

		std::vector<ISystem*> fallbackOrder;
		bool allOnMainThread = true;
		scheduler.Execute(systems, [&](ISystem* sys)
		{
			if (std::this_thread::get_id() != mainThreadId)
				allOnMainThread = false;
			fallbackOrder.push_back(sys);
		});

		Require(allOnMainThread, "Cycle fallback must execute sequentially on caller thread.");
		Require(fallbackOrder.size() == 2 && fallbackOrder[0] == &cycleA && fallbackOrder[1] == &cycleB,
			"Cycle fallback must preserve registration order.");
	}

	// (f) World integration smoke check: World::AddSystem + World::Tick compiles & caches schedule cleanly
	{
		World world(L"SchedulerWorld");
		auto* pA = world.AddSystem<ParallelDisjointSystemA>();
		auto* pB = world.AddSystem<ParallelDisjointSystemB>();
		auto* pMT = world.AddSystem<MainThreadDeclaredSystem>();
		Require(pA && pB && pMT, "World must create test systems.");
		world.InitializeSystems();
		world.Tick(1.0f / 60.0f);
		Require(!world.GetScheduler().IsDirty(), "World scheduler must be compiled after Tick.");
		Require(!world.GetScheduler().HasCycle(), "World scheduler must be acyclic.");
		Require(world.GetScheduler().GetWaveCount() == 1, "World disjoint systems should compile to 1 wave.");
		world.Shutdown();
	}

	JobSystem::Get().Shutdown();
	std::printf("[SystemSchedulerCheck] PASS\n");
	return 0;
}
