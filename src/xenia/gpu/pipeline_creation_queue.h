/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_GPU_PIPELINE_CREATION_QUEUE_H_
#define XENIA_GPU_PIPELINE_CREATION_QUEUE_H_

#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>
#include <rthreads/rthreads.h>
#include "libretro/core_job_choice.h"
#include "libretro/core_job_pool.h"
#include "libretro/core_completion.h"
#include "libretro/core_pipeline_publication.h"

namespace xe {
namespace gpu {

// C++ object/callback lifetime glue; request storage, worker ownership, parking
// and completion accounting live in the C89 pool.
template <typename TRequest, typename THandle, typename TThreadContext>
class PipelineCreationQueue {
 public:
  using Creator = THandle (*)(void*, const TRequest&, TThreadContext*);
  using Store = void (*)(void*, const TRequest&, THandle);
  using ContextFactory = TThreadContext* (*)(void*);
  // Whether the request is still to be carried out, asked once, just before.
  using Claim = bool (*)(void*, const TRequest&);

  PipelineCreationQueue() { xe_completion_init(&completion_); }
  ~PipelineCreationQueue() {
    ReleasePending();
    FreePools();
  }
  // The owner is borrowed until workers join; no callback owns a capture.
  void Initialize(const char* thread_name, void* opaque, Creator creator,
                  Store store, ContextFactory context_factory,
                  Claim claim = nullptr, size_t drawn_capacity = 4096,
                  size_t warmup_capacity = 16384) {
    // Reinitialization follows Shutdown; release the previous cold owners.
    ReleasePending();
    FreePools();
    xe_completion_cancel(&completion_);
    static_assert(alignof(Request) <= alignof(std::max_align_t));
    static_assert(std::is_nothrow_move_constructible<TRequest>::value);
    static_assert(std::is_nothrow_destructible<TRequest>::value);
    opaque_ = opaque;
    creator_ = creator;
    store_ = store;
    context_factory_ = context_factory;
    claim_ = claim;
    pool_ = pools_[XE_PIPELINE_AWAITED] = xe_job_pool_new(
        64, sizeof(Request), thread_name, &Run<XE_PIPELINE_AWAITED>, &Discard,
        &NewContext, &FreeContext, &Idle, this);
    // Each of these only says that there is one more in drawn_choice_, and the
    // worker that gets it looks there for the one to do next.
    pools_[XE_PIPELINE_DRAWN] =
        xe_job_pool_new(drawn_capacity, 1, thread_name, &RunDrawn,
                        &DiscardDrawn, nullptr, nullptr, nullptr, this);
    drawn_slots_ = static_cast<xe_job_slot*>(
        std::malloc(drawn_capacity * sizeof(xe_job_slot)));
    drawn_requests_ =
        static_cast<Request*>(std::malloc(drawn_capacity * sizeof(Request)));
    if (!drawn_slots_ || !drawn_requests_) throw std::bad_alloc();
    xe_job_choice_init(&drawn_choice_, drawn_slots_, drawn_capacity);
    pools_[XE_PIPELINE_WARMUP] = xe_job_pool_new(
        warmup_capacity, sizeof(Request), thread_name, &Run<XE_PIPELINE_WARMUP>,
        &Discard, nullptr, nullptr, nullptr, this);
    for (xe_job_pool* pool : pools_)
      if (!pool) throw std::bad_alloc();
    xe_job_pool_reserve(pool_);
    xe_job_pool_set_lower(pool_, pools_[XE_PIPELINE_DRAWN]);
    xe_job_pool_set_lower(pools_[XE_PIPELINE_DRAWN],
                          pools_[XE_PIPELINE_WARMUP]);
  }

  // Join creators before the backend destroys entries. Every completed handle
  // already belongs to its entry; only unstarted requests need cancellation.
  void Shutdown() {
    if (!pool_) return;
    SetThreadCount(0);
    xe_completion_cancel(&completion_);
    xe_job_pool_arm_idle(pool_, 0);
    xe_job_pool_clear(pool_);
  }
  bool has_threads() const { return thread_count() != 0; }
  // Without the one that is there only for what a draw waits for.
  size_t thread_count() const {
    const size_t threads = xe_job_pool_threads(pool_);
    return threads ? threads - 1 : 0;
  }
  void SetThreadCount(size_t count) {
    if (!pool_ && !count) return;
    if (!xe_job_pool_set_threads(pool_, count ? count + 1 : 0))
      throw std::bad_alloc();
  }
  // For who of XE_PIPELINE_WARMUP and up: those for a later one go first.
  // False, with the request left as it is, if there is no room. Never waits.
  // Of those for draws the one with the most demand for its cost goes first.
  // The demand is the request's owner's, there until Shutdown, see AddDemand.
  template <typename U>
  bool TryPush(U&& request, int who, retro_atomic_int_t* demand = nullptr,
               int cost = 1) {
    xe_job_pool* const pool = pools_[who];
    if (who == XE_PIPELINE_DRAWN) {
      const size_t room = xe_job_choice_room(&drawn_choice_);
      if (room == drawn_choice_.count || !xe_job_pool_try_begin(pool)) {
        return false;
      }
      new (&drawn_requests_[room]) Request(std::forward<U>(request));
      xe_job_choice_put(&drawn_choice_, room, demand, cost);
      xe_job_pool_commit(pool);
      return true;
    }
    void* slot = xe_job_pool_try_begin(pool);
    if (!slot) return false;
    new (slot) Request(std::forward<U>(request));
    xe_job_pool_commit(pool);
    return true;
  }
  // A draw was left out for want of what the demand is of.
  void AddDemand(retro_atomic_int_t* demand, uint32_t frame) {
    xe_demand_add(demand, frame);
    retro_atomic_store_release_int(&drawn_choice_.frame, int(frame));
  }
  bool IsBusy() { return has_threads() && xe_job_pool_busy(pool_); }
  void Notify() { xe_job_pool_notify(pool_); }
  void AwaitCompletion() {
    if (has_threads()) xe_job_pool_await(pool_);
  }
  void AwaitPending(xe_job_pending pending, const void* state) {
    if (has_threads()) xe_job_pool_await_pending(pool_, pending, state);
  }
  // Sole producer arms after its startup batch. No captured callable crosses
  // threads; only an atomic generation-tagged token is completed by workers.
  uint64_t WatchCompletion() {
    uint64_t ticket=xe_completion_begin(&completion_);
    if (!ArmCompletion(this)) xe_completion_finish(&completion_,ticket);
    return ticket;
  }
  bool CompletionPending(uint64_t ticket) const {
    return xe_completion_pending(&completion_,ticket)!=0;
  }
  void DrainOnCallingThread(TThreadContext* context) {
    while (xe_job_pool_run_next(pool_, context)) {}
  }

 private:
  struct Request {
    TRequest request;
    template <typename U>
    explicit Request(U&& input) noexcept
        : request(std::forward<U>(input)) {
      static_assert(std::is_nothrow_constructible<TRequest, U&&>::value);
    }
  };
  void ReleasePending() {
    if (!pool_) return;
    xe_job_pool_set_threads(pool_, 0);
    xe_completion_cancel(&completion_);
    xe_job_pool_arm_idle(pool_, 0);
  }
  void FreePools() {
    for (size_t who = std::size(pools_); who--;) {
      xe_job_pool_free(pools_[who]);
      pools_[who] = nullptr;
    }
    pool_ = nullptr;
    std::free(drawn_slots_);
    std::free(drawn_requests_);
    drawn_slots_ = nullptr;
    drawn_requests_ = nullptr;
  }
  template <int who>
  static void Run(void* opaque, void* payload, void* context, uint64_t lease) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    self->Do(static_cast<Request*>(payload), context);
    xe_job_pool_finish(self->pools_[who], lease);
  }
  static void RunDrawn(void* opaque, void*, void* context, uint64_t lease) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    const size_t taken = xe_job_choice_take(&self->drawn_choice_);
    self->Do(&self->drawn_requests_[taken], context);
    xe_job_choice_give_back(&self->drawn_choice_, taken);
    xe_job_pool_finish(self->pools_[XE_PIPELINE_DRAWN], lease);
  }
  static void DiscardDrawn(void* opaque, void*) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    const size_t taken = xe_job_choice_take(&self->drawn_choice_);
    self->drawn_requests_[taken].~Request();
    xe_job_choice_give_back(&self->drawn_choice_, taken);
  }
  void Do(Request* job, void* context) {
    const bool claimed = !claim_ || claim_(opaque_, job->request);
    // Each entry publishes independently. Store borrows the original request;
    // the slot is released only after store and destruction have both finished.
    // No access to job is allowed after finish makes this slot reusable.
    if (claimed) {
      THandle handle = creator_(opaque_, job->request,
                                static_cast<TThreadContext*>(context));
      store_(opaque_, job->request, handle);
    }
    job->~Request();
  }
  static void Discard(void*, void* payload) {
    static_cast<Request*>(payload)->~Request();
  }
  static void* NewContext(void* opaque) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    return self->context_factory_ ? self->context_factory_(self->opaque_) : nullptr;
  }
  static void FreeContext(void*, void* context) {
    delete static_cast<TThreadContext*>(context);
  }
  static bool ArmCompletion(PipelineCreationQueue* self) {
    xe_job_pool_arm_idle(self->pool_, 1);
    if (xe_job_pool_busy(self->pool_)) return true;
    xe_job_pool_arm_idle(self->pool_, 0);
    return false;
  }
  static void Idle(void* opaque) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    uint64_t ticket=xe_completion_current(&self->completion_);
    if ((ticket&1) && !ArmCompletion(self))
      xe_completion_finish(&self->completion_,ticket);
  }
  void* opaque_ = nullptr;
  Creator creator_ = nullptr;
  Store store_ = nullptr;
  ContextFactory context_factory_ = nullptr;
  Claim claim_ = nullptr;
  xe_completion completion_;
  xe_job_pool* pool_ = nullptr;
  // By who a request is for. The workers are of pool_, the one they go to
  // first.
  xe_job_pool* pools_[XE_PIPELINE_AWAITED + 1] = {};
  // The requests of XE_PIPELINE_DRAWN are not in their pool.
  xe_job_choice drawn_choice_ = {};
  xe_job_slot* drawn_slots_ = nullptr;
  Request* drawn_requests_ = nullptr;
};

}  // namespace gpu
}  // namespace xe
#endif  // XENIA_GPU_PIPELINE_CREATION_QUEUE_H_
