// A host may buffer output until a flush. Check the request itself, since
// output collected after process exit could hide a missing flush.
#include "test.h"
#include <fcntl.h>
#include <unistd.h>
#include <wasi/wasip2.h>

static int flushes;

bool __real_streams_method_output_stream_flush(streams_borrow_output_stream_t,
                                               streams_stream_error_t *);

bool __wrap_streams_method_output_stream_flush(
    streams_borrow_output_stream_t out, streams_stream_error_t *err) {
  flushes++;
  return __real_streams_method_output_stream_flush(out, err);
}

int main(void) {
  for (int fd = STDOUT_FILENO; fd <= STDERR_FILENO; fd++) {
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
      return 1;
    int before = flushes;
    if (write(fd, "x", 1) != 1 || flushes != before + 1)
      t_error("expected a non-blocking flush on fd %d\n", fd);
  }
  return t_status;
}
