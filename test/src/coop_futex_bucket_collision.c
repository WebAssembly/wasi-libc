// Waiters on distinct futex addresses that hash to the same internal waitlist
// must only be woken by a wake on their own address. More addresses than there
// are waitlist buckets are waited on at once, so some must collide.
#include "test.h"
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <time.h>
#include <wasi/libc.h>

#define TEST(c)                                                                \
  do {                                                                         \
    if (!(c))                                                                  \
      t_error("%s failed\n", #c);                                              \
  } while (0)

#define NUM_WAITERS 257

static volatile int words[NUM_WAITERS];
static volatile int waiting_count;
static volatile int woken[NUM_WAITERS];

static void *waiter(void *arg) {
  int i = (int)(intptr_t)arg;
  int rc;

  __atomic_fetch_add(&waiting_count, 1, __ATOMIC_SEQ_CST);
  if (i & 1) {
    // Exercise the timed (future-based) waitlist nodes too.
    struct timespec at;
    TEST(clock_gettime(CLOCK_REALTIME, &at) == 0);
    at.tv_sec += 60;
    rc = __wasilibc_futex_wait(&words[i], 0, CLOCK_REALTIME, &at,
                               __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE);
  } else {
    rc = __wasilibc_futex_wait(&words[i], 0, CLOCK_REALTIME, NULL, 0);
  }
  TEST(rc == 0);
  __atomic_store_n(&woken[i], 1, __ATOMIC_SEQ_CST);
  return NULL;
}

int main(void) {
  pthread_t threads[NUM_WAITERS];
  pthread_attr_t attr;

  TEST(pthread_attr_init(&attr) == 0);
  TEST(pthread_attr_setstacksize(&attr, 16384) == 0);
  for (int i = 0; i < NUM_WAITERS; i++)
    TEST(pthread_create(&threads[i], &attr, waiter, (void *)(intptr_t)i) == 0);

  while (__atomic_load_n(&waiting_count, __ATOMIC_SEQ_CST) != NUM_WAITERS)
    TEST(sched_yield() == 0);

  for (int i = 0; i < NUM_WAITERS; i++) {
    TEST(__wasilibc_futex_wake(&words[i], __WASILIBC_FUTEX_WAKE_ALL, 0) == 1);
    TEST(pthread_join(threads[i], NULL) == 0);
    TEST(woken[i] == 1);
    for (int j = i + 1; j < NUM_WAITERS; j++)
      TEST(woken[j] == 0);
    // Nothing is left waiting on this address.
    TEST(__wasilibc_futex_wake(&words[i], __WASILIBC_FUTEX_WAKE_ALL, 0) == 0);
  }

  return t_status;
}
