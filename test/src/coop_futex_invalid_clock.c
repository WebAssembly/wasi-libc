#include "common/clock.h"
#include "test.h"
#include <errno.h>
#include <time.h>
#include <wasi/libc.h>

int main(void) {
  volatile int word = 0;
  const struct __clockid invalid_clock = {-1};
  const struct timespec past = {0, 0};
  for (unsigned flags = 0; flags <= __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE;
       flags += __WASILIBC_FUTEX_TIMESPEC_ABSOLUTE) {
    int rc = __wasilibc_futex_wait(&word, 0, &invalid_clock, &past, flags);
    if (rc != -EINVAL)
      t_error("invalid futex clock with flags %u returned %d instead of %d\n",
              flags, rc, -EINVAL);
  }
  return t_status;
}
