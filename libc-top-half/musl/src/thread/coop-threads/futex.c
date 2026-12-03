#include "common/time.h"
#include "hashmap.h"
#include "pthread_impl.h"
#include <assert.h>
#include <stdatomic.h>
#include <time.h>
#include <wasi/api.h>
#include <wasi/libc.h>
#include "common/clock.h"

#ifndef __wasip3__
#error "Unknown WASI version"
#endif

#define WAITLIST_NODE_TID 0
#define WAITLIST_NODE_FUTURE 1
struct __waitlist_node {
    // One of `WAITLIST_NODE_TID` or `WAITLIST_NODE_FUTURE`.
    uint32_t kind;
    // The thread id if `kind == WAITLIST_NODE_TID`, or a writable future
    // handle if `kind == WAITLIST_NODE_FUTURE`.
    uint32_t tid_or_future;
    // Set to `true` when this node is removed from the linked list by an
    // explicit thread notification.
    bool woken;

    // Linked list pointers for easy insertion/removal on timeout.
    struct __waitlist_node *next;
    struct __waitlist_node *prev;
};

// Manual bindings to a `future` in the component model (no payload) where the
// name mangling is what's recognized by `wit-component` at this time.
__attribute__((import_module("$root"),
               import_name("[future-new-unit]"))) extern uint64_t
future_new_unit(void);
__attribute__((import_module("$root"),
               import_name("[future-drop-readable-unit]"))) extern void
    future_drop_readable_unit(uint32_t);
__attribute__((import_module("$root"),
               import_name("[future-drop-writable-unit]"))) extern void
    future_drop_writable_unit(uint32_t);
__attribute__((import_module("$root"),
               import_name("[future-cancel-read-unit]"))) extern uint32_t
    future_cancel_read_unit(uint32_t);
__attribute__((import_module("$root"),
               import_name("[async-lower][future-write-unit]"))) extern uint32_t
future_write_unit(uint32_t future, const void *ptr);
__attribute__((import_module("$root"),
               import_name("[async-lower][future-read-unit]"))) extern uint32_t
future_read_unit(uint32_t future, void *ptr);

static void list_insert(struct __waitlist_node **list,
                        struct __waitlist_node *node) {
  node->next = *list;
  node->prev = NULL;
  node->woken = false;
  if (*list)
    (*list)->prev = node;
  *list = node;
}

static void list_remove(struct __waitlist_node **list,
                        struct __waitlist_node *node) {
  if (node->prev)
    node->prev->next = node->next;
  else
    *list = node->next;
  if (node->next)
    node->next->prev = node->prev;
}

/// If waiting indefinitely this is relatively easy, call the `thread.suspend`
/// intrinsic and we won't get resumed until we're actually signaleld.
static void wait_indefinitely(struct __waitlist_node **list) {
  struct __waitlist_node node = {
      .kind = WAITLIST_NODE_TID,
      .tid_or_future = wasip3_thread_index(),
  };
  list_insert(list, &node);
  wasip3_thread_suspend();

  // Another thread may have modified *list (and node.next) while we were
  // suspended. Prevent the compiler from caching any memory values across
  // the suspend point. This is a compiler-only fence: no instructions are
  // emitted, so no atomics feature is required.
  __atomic_signal_fence(memory_order_seq_cst);
}

/// Waiting with a timeout is more complicated than waiting indefinitely. Here
/// a unit future is created along with a waitable set, and the timeout itself
/// comes from `wasi:clocks`. Wait on either the timeout lapsing or the future
/// being notified, returning what happened.
///
/// TODO(wasip3): one optimization that could be applied here is to have a
/// per-thread unit stream and waitable-set which is used to block. That would
/// involve hooking into thread shutdown, however, which is currently left for a
/// future refactoring.
static int wait_timeout(struct __waitlist_node **list, clockid_t clk,
                        const struct timespec *at, unsigned flags) {
  wasip3_event_t event;

  // Create a subtask based on sleeping until `at`. Note that if this subtask
  // immediately returns we don't bother with `list` and just immediately return
  // `ETIMEDOUT`.
  wasip3_subtask_status_t status;
  if (clk->id == CLOCKID_MONOTONIC || !(flags & __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE)) {
    monotonic_clock_mark_t deadline;
    if (!timespec_to_instant_clamp(at, &deadline))
      return EINVAL;
    if (flags & __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE)  {
      status = monotonic_clock_wait_until(deadline);
    } else {
      status = monotonic_clock_wait_for(deadline);
    }
  } else {
    assert(clk->id == CLOCKID_REALTIME);
    // FIXME(WebAssembly/WASI#857): `CLOCK_REALTIME` is not supported by the
    // WASI interfaces. It's the default for `pthread_*` primitives, however, so
    // it kind of needs to be supported. Calculate the diff in seconds between
    // `at` and `now` and then sleep on the monotonic clock for that amount of
    // time. That's not the right clock, but it's the best we can do.
    system_clock_instant_t now, desired;

    if (!timespec_to_timestamp_clamp(at, &desired))
      return EINVAL;
    system_clock_now(&now);

    // Check if the deadline has passed already, otherwise we can't create a
    // deadline to sleep until.
    if (desired.seconds < now.seconds ||
        (desired.seconds == now.seconds &&
         desired.nanoseconds <= now.nanoseconds))
      return ETIMEDOUT;

    // Calculate `amt = desired - now` while attempting to be quite careful
    // about overflow. Love working in C.
    uint64_t delta_sec = (uint64_t)desired.seconds - (uint64_t)now.seconds;
    int64_t delta_nsec = desired.nanoseconds - (int64_t)now.nanoseconds;
    if (delta_nsec < 0) {
      delta_nsec += NSEC_PER_SEC;
      delta_sec -= 1;
    }
    monotonic_clock_duration_t amt;
    if (__builtin_mul_overflow(delta_sec, NSEC_PER_SEC, &amt) ||
        __builtin_add_overflow(amt, (uint64_t)delta_nsec, &amt))
      amt = UINT64_MAX;

    // Perform a relative sleep now that we know how many ns is desired.
    status = monotonic_clock_wait_for(amt);
  }
  if (WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_RETURNED)
    return ETIMEDOUT;
  assert(WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_STARTING ||
         WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_STARTED);
  wasip3_subtask_t subtask = WASIP3_SUBTASK_HANDLE(status);

  // Setup the future/waitable-set state. This'll get cleaned up on function
  // exit. Note that this also enables a pending read on the future at the same
  // time.
  uint64_t reader_and_writer = future_new_unit();
  uint32_t reader = (uint32_t)reader_and_writer;
  uint32_t writer = (uint32_t)(reader_and_writer >> 32);
  wasip3_waitable_status_t rc = future_read_unit(reader, NULL);
  assert(rc == WASIP3_WAITABLE_STATUS_BLOCKED);

  // Insert ourselves into the waitlist provided.
  struct __waitlist_node node = {
      .kind = WAITLIST_NODE_FUTURE,
      .tid_or_future = writer,
  };
  list_insert(list, &node);

  // Actually block. This will wait until either the future is written to or
  // the deadline of the subtask above is reached.
  //
  // See comments above in `wait_indefinitely` for why this fence is needed.
  uint32_t ws = wasip3_waitable_set_new();
  wasip3_waitable_join(reader, ws);
  wasip3_waitable_join(subtask, ws);
  wasip3_waitable_set_wait(ws, &event);
  __atomic_signal_fence(memory_order_seq_cst);

  // Delegate based on what event happened. Note that each arm cancels the event
  // that didn't happen.
  if (event.event == WASIP3_EVENT_SUBTASK) {
    // If a subtask event happened, that means that the deadline was
    // reached. In that situation we're done with the subtask so discard it.
    assert(event.waitable == subtask);
    assert(event.code == WASIP3_SUBTASK_RETURNED);

    // Cancel the future read since we're no longer interested in the result.
    wasip3_waitable_join(reader, 0);
    rc = future_cancel_read_unit(reader);
    if (node.woken)
      assert(WASIP3_WAITABLE_STATE(rc) == WASIP3_WAITABLE_COMPLETED);
    else
      assert(WASIP3_WAITABLE_STATE(rc) == WASIP3_WAITABLE_CANCELLED);
    assert(WASIP3_WAITABLE_COUNT(rc) == 0);
  } else if (event.event == WASIP3_EVENT_FUTURE_READ) {
    // If a future read event happened then that means we were signaled from
    // another thread. Cancel and then drop the subtask for waiting as we no
    // longer need it.
    assert(event.waitable == reader);
    assert(WASIP3_WAITABLE_STATE(event.code) == WASIP3_WAITABLE_COMPLETED);
    assert(WASIP3_WAITABLE_COUNT(event.code) == 0);

    // Cancel the subtask as we're no longer interested in its result.
    wasip3_waitable_join(subtask, 0);
    status = wasip3_subtask_cancel(subtask);
    assert(WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_RETURNED ||
           WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_STARTED_CANCELLED ||
           WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_RETURNED_CANCELLED);
  } else {
    // Nothing else should show up.
    __builtin_trap();
  }

  // Don't need these any more, clean them up.
  wasip3_subtask_drop(subtask);
  future_drop_readable_unit(reader);
  wasip3_waitable_set_drop(ws);

  // If we weren't woken we're still in the waitlist, so remove ourselves.
  //
  // Additionally this means nothing was written to the write end of the
  // future. The write end can't be dropped without writing, so do the write
  // here to receive the signal that the read end is gone (dropped above) which
  // enables dropping the write next.
  if (!node.woken) {
    list_remove(list, &node);
    rc = future_write_unit(writer, NULL);
    assert(WASIP3_WAITABLE_STATE(rc) == WASIP3_WAITABLE_DROPPED);
    assert(WASIP3_WAITABLE_COUNT(rc) == 0);
  }

  future_drop_writable_unit(writer);

  return node.woken ? 0 : ETIMEDOUT;
}

static void wake_node(struct __waitlist_node *node, int yield) {
  node->woken = true;
  if (node->kind == WAITLIST_NODE_TID) {
    if (yield) {
      wasip3_thread_yield_then_resume(node->tid_or_future);
    } else {
      wasip3_thread_resume_later(node->tid_or_future);
    }
  } else {
    // Note that `yield` is ignored for future-based (timed) waiters: writing
    // to the future queues an event for the waiter but doesn't transfer
    // control to it. This could be changed if the tid is stored in the node in
    // addition to the future, but for now this is just an optimization anyway
    // so it's just perf not correctness if this is done.
    assert(node->kind == WAITLIST_NODE_FUTURE);
    wasip3_waitable_status_t rc = future_write_unit(node->tid_or_future, NULL);
    assert(WASIP3_WAITABLE_STATE(rc) == WASIP3_WAITABLE_COMPLETED);
    assert(WASIP3_WAITABLE_COUNT(rc) == 0);
  }
}

// We supply a futex-style interface on top of our cooperative threading model to
// maintain compatibility with the existing pthreads ABI. This is supported by a
// hashmap of futex addresses to waitlists of threads that are waiting on those
// futexes.
//
// Note that the waitlist of each entry is separately heap-allocated. This
// ensures that the list itself is stable across hash map reallocations which
// enables `wait_timeout` and `wait_indefinitely` to rely on the list being
// valid before and after the operation.
struct __futex_waitlist {
  struct __waitlist_node *list;
  size_t refcnt;
};

struct __futex_entry {
  volatile int *addr;
  struct __futex_waitlist *waiters;
};

// The futex map should be accessed through `get_futex_map` to ensure it is lazily initialized. It is never freed.
static struct hashmap *futex_map;

// The hash function and comparison functions are supplied to the hashmap to allow it to store `__futex_entry`
// structs keyed by their `addr` field.
static uint64_t futex_entry_hash(const void *item, uint64_t seed0,
                                 uint64_t seed1) {
  const struct __futex_entry *entry = item;
  return __hashmap_xxhash3(&entry->addr, sizeof(entry->addr), seed0, seed1);
}
static int futex_entry_compare(const void *a, const void *b, void *udata) {
  const struct __futex_entry *left = a;
  const struct __futex_entry *right = b;
  (void)udata;
  return left->addr != right->addr;
}

static struct hashmap *get_futex_map(bool create) {
  if (futex_map || !create)
    return futex_map;

  const size_t initial_capacity = 64;
  futex_map = __hashmap_new(sizeof(struct __futex_entry), initial_capacity, 0, 0,
                          futex_entry_hash, futex_entry_compare, NULL, NULL);
  return futex_map;
}

static struct __futex_waitlist *find_futex_entry(volatile int *addr,
                                                bool create) {
  struct hashmap *map = get_futex_map(create);

  // Create a temporary key to search for the futex entry in the hashmap;
  // the `waiters` field is not used for comparison, so it can be NULL.
  struct __futex_entry key = {
      .addr = addr,
      .waiters = NULL,
  };

  if (!map)
    return NULL;

  struct __futex_entry *entry = (struct __futex_entry *)__hashmap_get(map, &key);
  if (entry)
    return entry->waiters;
  if (!create)
    return NULL;

  key.waiters = malloc(sizeof(struct __futex_waitlist));
  if (!key.waiters)
    return NULL;
  key.waiters->list = NULL;
  key.waiters->refcnt = 0;

  if (!__hashmap_set(map, &key) && __hashmap_oom(map)) {
    free(key.waiters);
    return NULL;
  }

  return key.waiters;
}

// Drops this waiter's reference to `waiters`, removing the futex's entry from
// the hashmap and deallocating it once nothing is waiting on the address any
// more.
static void release_futex_entry(volatile int *addr,
                                struct __futex_waitlist *waiters) {
  if (--waiters->refcnt > 0)
    return;
  assert(waiters->list == NULL);
  struct __futex_entry key = {
      .addr = addr,
      .waiters = NULL,
  };
  __hashmap_delete(get_futex_map(false), &key);
  free(waiters);
}

int __wasilibc_futex_wait(volatile int *addr, int val, clockid_t clk,
                          const struct timespec *at, unsigned flags)
{
  if ((flags & ~__WASILIBC_FUTEX_TIMESPEC_ABSOLUTE) != 0)
    return -EINVAL;
  if ((((intptr_t)addr) & 3) != 0)
    return -EINVAL;
  if (*addr != val)
    return -EWOULDBLOCK;

  if (at) {
    if (at->tv_nsec >= 1000000000UL)
      return -EINVAL;
    if (at->tv_nsec < 0)
      return -EINVAL;
    if (!(flags & __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE) && at->tv_sec < 0)
      return -EINVAL;
    if (clk->id != CLOCKID_MONOTONIC && clk->id != CLOCKID_REALTIME)
      return -EINVAL;
  }

  if (*addr != val)
    return 0;

  struct __futex_waitlist *waiters = find_futex_entry(addr, true);
  if (!waiters) {
    // Callers such as `__wait` retry while `*addr == val`, and `__timedwait`
    // reports this as a spurious wakeup. Threads here are cooperative, so
    // yield before returning to let the thread that will change `*addr` run.
    wasip3_thread_yield();
    return -ENOMEM;
  }
  waiters->refcnt++;
  struct __waitlist_node **list = &waiters->list;

  int rc = 0;
  if (at) {
    rc = wait_timeout(list, clk, at, flags);
  } else {
    wait_indefinitely(list);
  }
  release_futex_entry(addr, waiters);
  return rc ? -rc : 0;
}

int __wasilibc_futex_wake(volatile int *addr, int count, unsigned flags)
{
  if (flags != 0 && flags != __WASILIBC_FUTEX_YIELD) {
    return -EINVAL;
  }
  int yield = (flags & __WASILIBC_FUTEX_YIELD) != 0;
  volatile int *word = (volatile int *)addr;

  struct __futex_waitlist *waiters = find_futex_entry(word, false);
  if (!waiters)
    return 0;
  struct __waitlist_node **list = &waiters->list;

  count = (count < 0) ? INT_MAX : count;

  // "Atomically" dequeue all waiters first, then wake them all up. That way if
  // a waiter re-enqueues themselves we won't see it.
  struct __waitlist_node *to_wake = NULL;
  while (count > 0 && *list) {
    struct __waitlist_node *node = *list;
    list_remove(list, node);
    list_insert(&to_wake, node);
    count--;
  }

  // Wake all dequeued waiters, and if specified yield to the final one.
  int woken = 0;
  while (to_wake) {
    struct __waitlist_node *node = to_wake;
    list_remove(&to_wake, node);
    wake_node(node, to_wake == NULL && yield);
    woken++;
  }
  return woken;
}
