// Polls for writing while a peer slowly reads from a full socket. If `poll`
// reports that nothing is ready then it must have waited for the whole timeout,
// even if a pending write made some progress in the meantime.

#include "test.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEST(c)                                                                \
  do {                                                                         \
    errno = 0;                                                                 \
    if (!(c))                                                                  \
      t_error("%s failed (errno = %d)\n", #c, errno);                          \
  } while (0)

#define TIMEOUT_MS 100

static char out[16 << 20];
static char in[1 << 16];

static long long now_ms(void) {
  struct timespec ts;
  TEST(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
  return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

int main(void) {
  int lfd, client, server;
  struct sockaddr_in addr = {.sin_family = AF_INET};
  socklen_t addr_len = sizeof(addr);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  TEST((lfd = socket(AF_INET, SOCK_STREAM, 0)) >= 0);
  TEST(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  TEST(getsockname(lfd, (struct sockaddr *)&addr, &addr_len) == 0);
  TEST(listen(lfd, 1) == 0);
  TEST((client = socket(AF_INET, SOCK_STREAM, 0)) >= 0);
  TEST(connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  TEST((server = accept(lfd, NULL, NULL)) >= 0);
  TEST(close(lfd) == 0);
  TEST(fcntl(client, F_SETFL, O_NONBLOCK) == 0);
  TEST(fcntl(server, F_SETFL, O_NONBLOCK) == 0);

  struct pollfd pfd = {.fd = client, .events = POLLOUT};
  for (int i = 0; i < 10; i++) {
    // Fill the socket's buffers.
    while (poll(&pfd, 1, 0) == 1 && write(client, out, sizeof(out)) > 0) {
    }

    // Make some room, but not enough for everything that was written.
    for (int j = 0; j < 8; j++) {
      if (read(server, in, sizeof(in)) < 0)
        TEST(poll(&(struct pollfd){.fd = server, .events = POLLIN}, 1, 10) >=
             0);
    }

    long long start = now_ms();
    int ready = poll(&pfd, 1, TIMEOUT_MS);
    long long elapsed = now_ms() - start;
    TEST(ready >= 0);
    // Allow for rounding of the times.
    if (ready == 0 && elapsed < TIMEOUT_MS - 1)
      t_error("poll returned 0 after %lld ms\n", elapsed);
  }

  // Close the reading side first as closing `client` waits for pending writes.
  TEST(close(server) == 0);
  TEST(close(client) == 0);
  return t_status;
}
