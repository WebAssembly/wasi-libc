#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

// On single-threaded targets pthread_exit() terminates the only thread, so it
// must exit the process with status 0 after running atexit handlers and
// flushing stdio, like exit(0) does.

static void atexit_handler(void) { fputs("atexit ran\n", stderr); }

static void *worker(void *arg) {
  (void)arg;
  fputs("before pthread_exit\n", stderr);
  pthread_exit(NULL);
  // Unreachable: pthread_exit does not return. If it did, skipping exit()
  // would mean "atexit ran" is never printed and the test fails.
  _Exit(99);
}

int main(void) {
  if (atexit(atexit_handler) != 0)
    return 71;
  // stdout is fully buffered when it is not a tty, so this only appears if
  // exit() flushes it.
  fputs("stdout buffered line\n", stdout);
  worker(NULL);
  return 99;
}
