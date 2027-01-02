/* Object/callback interoperability test for the production C89 worker pool. */
#include "xenia/gpu/pipeline_creation_queue.h"
#include "libretro/core_pipeline_publication.h"
#include "core_pipeline_ready_test.h"
#include <memory>
#include <cstdio>
#include <cstdlib>
static retro_atomic_int_t owned_created, owned_freed;
struct Input {
  size_t id;
  std::unique_ptr<size_t> owned;
  explicit Input(size_t value) : id(value), owned(new size_t(value)) {
    retro_atomic_fetch_add_int(&owned_created, 1);
  }
  ~Input() { if (owned) retro_atomic_fetch_add_int(&owned_freed, 1); }
  Input(Input&&) noexcept = default;
  Input(const Input&) = delete;
};
struct CopyInput {
  size_t id;
  unsigned copies, moves;
  const CopyInput* identity;
  explicit CopyInput(size_t value) : id(value), copies(0), moves(0), identity(this) {}
  CopyInput(const CopyInput& value) noexcept
      : id(value.id), copies(value.copies + 1), moves(value.moves), identity(this) {}
  CopyInput(CopyInput&& value) noexcept
      : id(value.id), copies(value.copies), moves(value.moves + 1), identity(this) {}
};
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL adapter line %u\n", unsigned(__LINE__)); std::abort(); } } while (0)
template <typename Q, typename F> static void shutdown(Q& queue, F&& discard) {
  if constexpr (requires { queue.Shutdown(); }) queue.Shutdown();
  else queue.Shutdown(std::forward<F>(discard));
}
/* Here whoever asks can wait for room. */
template <typename Q, typename T> static void push(Q& queue, T&& request) {
  size_t spins = 0;
  while (!queue.TryPush(std::forward<T>(request), XE_PIPELINE_DRAWN)) {
    CHECK(++spins < 1000000000);
  }
}
/* What can wait longer comes later, and lack of room takes nothing. */
static void test_order() {
  xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> queue;
  struct Order { size_t ids[8]; size_t count; } order = {};
  queue.Initialize("Order", &order,
      [](void*, const Input& input, unsigned*) { return input.id; },
      [](void* opaque, const Input& input, size_t) {
        auto* order = static_cast<Order*>(opaque);
        if (order->count < 8) order->ids[order->count] = input.id;
        ++order->count;
      }, nullptr);
  for (size_t i = 0; i < 2; ++i) CHECK(queue.TryPush(Input(i), XE_PIPELINE_WARMUP));
  for (size_t i = 10; i < 12; ++i) CHECK(queue.TryPush(Input(i), XE_PIPELINE_DRAWN));
  for (size_t i = 20; i < 22; ++i) CHECK(queue.TryPush(Input(i), XE_PIPELINE_AWAITED));
  queue.DrainOnCallingThread(nullptr);
  const size_t expected[] = {20, 21, 10, 11, 0, 1};
  CHECK(order.count == 6);
  for (size_t i = 0; i < 6; ++i) CHECK(order.ids[i] == expected[i]);
  size_t room = 0;
  Input last(5);
  while (queue.TryPush(Input(room), XE_PIPELINE_DRAWN)) ++room;
  CHECK(room == 4096 && !queue.TryPush(std::move(last), XE_PIPELINE_DRAWN));
  CHECK(last.owned && queue.TryPush(std::move(last), XE_PIPELINE_AWAITED) && !last.owned);
  queue.DrainOnCallingThread(nullptr);
  CHECK(order.count == 6 + 4096 + 1 && !queue.IsBusy());
  queue.Shutdown();
}
/* Of what draws are left out for, what is missed the most for its cost is first,
 * what is not missed any more is last, and equals are in the order they came. */
static void test_demand() {
  xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> queue;
  struct Order { size_t ids[8]; size_t count; } order = {};
  retro_atomic_int_t demand[6];
  for (auto& d : demand) retro_atomic_int_init(&d, 0);
  queue.Initialize("Demand", &order,
      [](void*, const Input& input, unsigned*) { return input.id; },
      [](void* opaque, const Input& input, size_t) {
        auto* order = static_cast<Order*>(opaque);
        CHECK(order->count < 8);
        order->ids[order->count++] = input.id;
      }, nullptr);
  const int cost[6] = {1000, 1000, 100, 1000, 1000, 1000};
  for (size_t i = 0; i < 6; ++i)
    CHECK(queue.TryPush(Input(i), XE_PIPELINE_DRAWN, &demand[i], cost[i]));
  /* 3 by many draws, but long ago; 1 by more than 2, which is cheaper. */
  for (int i = 0; i < 1000; ++i) queue.AddDemand(&demand[3], 0xfff0);
  for (uint32_t frame = 0x10000; frame < 0x10040; ++frame) {
    for (int i = 0; i < 5; ++i) queue.AddDemand(&demand[1], frame);
    queue.AddDemand(&demand[2], frame);
    queue.AddDemand(&demand[5], frame);
  }
  queue.DrainOnCallingThread(nullptr);
  const size_t expected[] = {2, 1, 5, 0, 3, 4};
  CHECK(order.count == 6);
  for (size_t i = 0; i < 6; ++i) CHECK(order.ids[i] == expected[i]);
  queue.Shutdown();
}
/* Each once, whatever the demand does meanwhile, and none that is discarded. */
static void test_demand_threads() {
  struct State {
    retro_atomic_int_t seen[4096];
    retro_atomic_int_t stored;
  };
  auto state = std::make_unique<State>();
  auto demand = std::make_unique<retro_atomic_int_t[]>(64);
  for (auto& s : state->seen) retro_atomic_int_init(&s, 0);
  for (int i = 0; i < 64; ++i) retro_atomic_int_init(&demand[i], 0);
  retro_atomic_int_init(&state->stored, 0);
  for (int round = 0; round < 20; ++round) {
    xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> queue;
    queue.Initialize("Demand", state.get(),
        [](void*, const Input& input, unsigned*) { return *input.owned; },
        [](void* opaque, const Input&, size_t id) {
          auto* state = static_cast<State*>(opaque);
          CHECK(!retro_atomic_fetch_add_int(&state->seen[id], 1));
          retro_atomic_fetch_add_int(&state->stored, 1);
        }, nullptr, nullptr, 64, 64);
    queue.SetThreadCount(4);
    for (size_t i = 0; i < 4096; ++i) {
      size_t spins = 0;
      Input input(i);
      queue.AddDemand(&demand[(i * 7) & 63], uint32_t(i >> 3));
      while (!queue.TryPush(std::move(input), XE_PIPELINE_DRAWN, &demand[i & 63],
                            int(i % 5) * 100))
        CHECK(++spins < 1000000000);
    }
    if (round & 1) queue.AwaitCompletion();
    queue.Shutdown();
    const int stored = retro_atomic_load_acquire_int(&state->stored);
    CHECK((round & 1) ? stored == 4096 : stored <= 4096 && stored >= 4096 - 64);
    int seen = 0;
    for (auto& s : state->seen) { seen += retro_atomic_load_acquire_int(&s); retro_atomic_store_release_int(&s, 0); }
    CHECK(seen == stored);
    retro_atomic_store_release_int(&state->stored, 0);
  }
}
/* A long job does not hold up one that is waited for, nor does the worker that
 * is there for those leave another undone. */
static void test_reserved() {
  xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> queue;
  struct Long {
    retro_atomic_int_t begun, release, stored;
  } state;
  retro_atomic_int_init(&state.begun, 0);
  retro_atomic_int_init(&state.release, 0);
  retro_atomic_int_init(&state.stored, 0);
  queue.Initialize("Reserved", &state,
      [](void* opaque, const Input& input, unsigned*) {
        auto* state = static_cast<Long*>(opaque);
        if (input.id == 1000000) {
          retro_atomic_store_release_int(&state->begun, 1);
          while (!retro_atomic_load_acquire_int(&state->release)) {}
        }
        return input.id;
      },
      [](void* opaque, const Input&, size_t) {
        retro_atomic_fetch_add_int(&static_cast<Long*>(opaque)->stored, 1);
      }, nullptr);
  queue.SetThreadCount(1);
  CHECK(queue.thread_count() == 1);
  // As many long ones as there are workers: the second has to stay where it is.
  push(queue, Input(1000000));
  push(queue, Input(1000000));
  while (!retro_atomic_load_acquire_int(&state.begun)) {}
  for (int i = 0; i < 2000; ++i) {
    size_t spins = 0;
    CHECK(queue.TryPush(Input(i), XE_PIPELINE_AWAITED));
    while (retro_atomic_load_acquire_int(&state.stored) != i + 1) CHECK(++spins < 2000000000u);
  }
  retro_atomic_store_release_int(&state.release, 1);
  for (int i = 0; i < 20000; ++i) {
    CHECK(queue.TryPush(Input(i), i % 3));
    queue.AwaitCompletion();
    CHECK(retro_atomic_load_acquire_int(&state.stored) == 2002 + i + 1);
  }
  queue.SetThreadCount(0);
  queue.Shutdown();
}
int main() {
  retro_atomic_int_init(&owned_created, 0);
  retro_atomic_int_init(&owned_freed, 0);
  retro_atomic_int_t expected;
  retro_atomic_int_init(&expected, 0);
  size_t discarded = 0;
  {
    xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> uninitialized;
    shutdown(uninitialized, [&](const Input&, size_t) { ++discarded; });
    CHECK(discarded == 0);
  }
  {
    xe::gpu::PipelineCreationQueue<Input, size_t, unsigned> queue;
    struct Owner { retro_atomic_int_t* expected; unsigned magic; } owner = { &expected, 1234 };
    queue.Initialize("Pipeline test", &owner,
        [](void* opaque, const Input& input, unsigned* context) {
          CHECK(static_cast<Owner*>(opaque)->magic == 1234);
          CHECK(input.owned && *input.owned == input.id);
          CHECK(!context || *context == 1234);
          return input.id == 17 ? size_t(0) : input.id + 1;
        },
        [](void* opaque, const Input& input, size_t handle) {
          auto* owner = static_cast<Owner*>(opaque);
          CHECK(owner->magic == 1234);
          retro_atomic_fetch_add_int(owner->expected, 1);
          CHECK(handle == (input.id == 17 ? size_t(0) : input.id + 1));
          CHECK(input.owned && *input.owned == input.id);
        }, [](void* opaque) {
          CHECK(static_cast<Owner*>(opaque)->magic == 1234);
          return new unsigned(1234);
        });
    CHECK(!queue.has_threads());
    queue.SetThreadCount(2);
    for (size_t i = 0; i < 12000; ++i) {
      push(queue, Input(i));
      if (i == 127) queue.SetThreadCount(6);
    }
    uint64_t completion = queue.WatchCompletion();
    queue.DrainOnCallingThread(nullptr);
    queue.AwaitCompletion();
    queue.SetThreadCount(0);
    CHECK(retro_atomic_load_acquire_int(&expected) == 12000 && !queue.CompletionPending(completion) && !queue.IsBusy());
    shutdown(queue, [&](const Input&, size_t) { ++discarded; });
    CHECK(discarded == 0);
    /* Cancel queued move-only requests and invalidate the token, then reuse. */
    for (size_t i = 0; i < 10; ++i) push(queue, Input(i));
    completion = queue.WatchCompletion();
    CHECK(queue.CompletionPending(completion));
    shutdown(queue, [&](const Input&, size_t) { ++discarded; });
    CHECK(!queue.CompletionPending(completion) && discarded == 0);
    queue.SetThreadCount(3);
    for (size_t i = 12000; i < 12100; ++i) push(queue, Input(i));
    queue.AwaitCompletion();
    shutdown(queue, [&](const Input&, size_t) { ++discarded; });
    CHECK(retro_atomic_load_acquire_int(&expected) == 12100 && discarded == 0);
    for (size_t round = 0; round < 32; ++round) {
      queue.SetThreadCount(3);
      size_t first = 12100 + round * 64;
      for (size_t i = first; i < first + 32; ++i) push(queue, Input(i));
      completion = queue.WatchCompletion();
      for (size_t i = first + 32; i < first + 64; ++i) push(queue, Input(i));
      queue.AwaitCompletion();
      size_t completion_spins=0;
      while(queue.CompletionPending(completion)) CHECK(++completion_spins<100000000);
      shutdown(queue, [&](const Input&, size_t) { ++discarded; });
      CHECK(retro_atomic_load_acquire_int(&expected) == first + 64 && !queue.CompletionPending(completion) && discarded == 0);
    }
    for (size_t round=0;round<20000;++round) {
      queue.SetThreadCount(3);
      push(queue, Input(retro_atomic_load_acquire_int(&expected)));
      uint64_t stale=queue.WatchCompletion();
      completion=queue.WatchCompletion();
      CHECK(!queue.CompletionPending(stale));
      size_t spins=0;
      while(queue.CompletionPending(completion)) CHECK(++spins<100000000);
      queue.AwaitCompletion();
    }
    size_t first = size_t(retro_atomic_load_acquire_int(&expected));
    queue.Initialize("Reinitialized pool", &owner,
        [](void*, const Input& input, unsigned*) { return input.id + 1; },
        [](void* opaque, const Input& input, size_t handle) {
          retro_atomic_fetch_add_int(static_cast<Owner*>(opaque)->expected, 1);
          CHECK(handle == input.id + 1);
        }, {});
    queue.SetThreadCount(2);
    for (size_t i = first; i < first + 100; ++i) push(queue, Input(i));
    queue.AwaitCompletion();
    shutdown(queue, [&](const Input&, size_t) { ++discarded; });
    CHECK(retro_atomic_load_acquire_int(&expected) == first + 100 && discarded == 0);
  }
  {
    size_t unexpected = 0;
    unsigned seen[2000] = {};
    xe::gpu::PipelineCreationQueue<CopyInput, size_t, unsigned> queue;
    struct CopyState { unsigned* seen; } state = { seen };
    queue.Initialize("Copy budget", &state,
        [](void*, const CopyInput& input, unsigned*) {
          CHECK(input.copies == 1 && input.moves == 0 && input.identity == &input);
          return input.id + 1;
        }, [](void* opaque, const CopyInput& input, size_t handle) {
          auto* state = static_cast<CopyState*>(opaque);
          unsigned* seen = state->seen;
          CHECK(handle == input.id + 1 && input.copies == 1 && input.identity == &input);
          CHECK(input.id < 2000 && input.moves == 0);
          CHECK(seen[input.id] == 0);
          seen[input.id] = 1;
        }, {});
    queue.SetThreadCount(4);
    for (size_t i = 0; i < 1000; ++i) {
      CopyInput input(i);
      push(queue, input);
    }
    queue.AwaitCompletion();
    for (size_t i = 1000; i < 2000; ++i) {
      CopyInput input(i);
      push(queue, input);
    }
    queue.AwaitCompletion();
    shutdown(queue, [&](const CopyInput&, size_t) { ++unexpected; });
    CHECK(unexpected == 0);
    for (size_t i = 0; i < 2000; ++i) CHECK(seen[i] == 1);
  }
  test_order();
  test_demand();
  test_demand_threads();
  test_reserved();
  CHECK(retro_atomic_load_acquire_int(&owned_created) ==
        retro_atomic_load_acquire_int(&owned_freed));
  CHECK(xe_ready_test());
  std::puts("PASS: production creation queue borrowed moves, failed creation, caller drain, context ownership, completion tokens, cancellation and reuse");
}
