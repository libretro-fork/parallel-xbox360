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
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>
#include <rthreads/rthreads.h>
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
    pools_[XE_PIPELINE_DRAWN] = xe_job_pool_new(
        drawn_capacity, sizeof(Request), thread_name, &Run<XE_PIPELINE_DRAWN>,
        &Discard, nullptr, nullptr, nullptr, this);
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
  template <typename U>
  bool TryPush(U&& request, int who) {
    xe_job_pool* const pool = pools_[who];
    void* slot = xe_job_pool_try_begin(pool);
    if (!slot) return false;
    new (slot) Request(std::forward<U>(request));
    xe_job_pool_commit(pool);
    return true;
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
  }
  template <int who>
  static void Run(void* opaque, void* payload, void* context, uint64_t lease) {
    auto* self = static_cast<PipelineCreationQueue*>(opaque);
    auto* job = static_cast<Request*>(payload);
    const bool claimed =
        !self->claim_ || self->claim_(self->opaque_, job->request);
    // Each entry publishes independently. Store borrows the original request;
    // the slot is released only after store and destruction have both finished.
    // No access to job is allowed after finish makes this slot reusable.
    if (claimed) {
      THandle handle = self->creator_(self->opaque_, job->request,
                                      static_cast<TThreadContext*>(context));
      self->store_(self->opaque_, job->request, handle);
    }
    job->~Request();
    xe_job_pool_finish(self->pools_[who], lease);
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
};

}  // namespace gpu
}  // namespace xe
#endif  // XENIA_GPU_PIPELINE_CREATION_QUEUE_H_
