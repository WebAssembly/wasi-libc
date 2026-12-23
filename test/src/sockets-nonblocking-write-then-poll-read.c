// Sends more data than fits in the socket's buffers with nonblocking writes,
// and then only polls for the reply. Everything that `write` reported as
// written must reach the peer without polling for writing again.

#include "test.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define TEST(c)                                                                \
  do {                                                                         \
    errno = 0;                                                                 \
    if (!(c))                                                                  \
      t_error("%s failed (errno = %d)\n", #c, errno);                          \
  } while (0)

#define TOTAL (16 << 20)

static char out[TOTAL];
static char in[1 << 16];

static void tcp_loopback_pair(int *server_conn, int *client) {
  int lfd = socket(AF_INET, SOCK_STREAM, 0);
  TEST(lfd >= 0);

  struct sockaddr_in addr = {.sin_family = AF_INET};
  socklen_t addr_len = sizeof(addr);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  TEST(bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  TEST(getsockname(lfd, (struct sockaddr *)&addr, &addr_len) == 0);
  TEST(listen(lfd, 1) == 0);

  TEST((*client = socket(AF_INET, SOCK_STREAM, 0)) >= 0);
  TEST(connect(*client, (struct sockaddr *)&addr, sizeof(addr)) == 0);
  TEST((*server_conn = accept(lfd, NULL, NULL)) >= 0);
  TEST(close(lfd) == 0);
}

int main(void) {
  int server, client;
  tcp_loopback_pair(&server, &client);
  TEST(fcntl(server, F_SETFL, O_NONBLOCK) == 0);
  TEST(fcntl(client, F_SETFL, O_NONBLOCK) == 0);

  for (size_t i = 0; i < TOTAL; i++)
    out[i] = (char)(i % 251);

  // Fill the socket's buffers before the server reads anything. The second
  // write follows a short write, when the host may wrongly report that the
  // socket is still writable.
  size_t sent = 0, received = 0;
  struct pollfd pfds[2] = {{.fd = client, .events = POLLOUT}, {.fd = server}};
  for (int i = 0; i < 2 && sent < TOTAL; i++) {
    if (poll(pfds, 1, 0) != 1)
      break;
    ssize_t n = write(client, out + sent, TOTAL - sent);
    if (n < 0) {
      if (errno != EWOULDBLOCK)
        t_error("write failed (errno = %d)\n", errno);
      break;
    }
    sent += n;
  }

  bool replied = false;
  while (!replied) {
    pfds[0].events = sent < TOTAL ? POLLOUT : POLLIN;
    pfds[1].events = POLLIN;
    int ready = poll(pfds, 2, 2000);
    if (ready <= 0) {
      t_error("stalled: sent %zu, received %zu\n", sent, received);
      break;
    }

    if (pfds[1].revents & POLLIN) {
      ssize_t n = read(server, in, sizeof(in));
      if (n > 0) {
        if (memcmp(in, out + received, n) != 0)
          t_error("wrong data after %zu bytes\n", received);
        received += n;
        // Reply once everything has arrived.
        if (received == TOTAL)
          TEST(write(server, "x", 1) == 1);
      } else if (n == 0 || errno != EWOULDBLOCK) {
        t_error("read failed (n = %zd, errno = %d)\n", n, errno);
        break;
      }
    }

    if (pfds[0].revents & POLLOUT) {
      ssize_t n = write(client, out + sent, TOTAL - sent);
      if (n > 0) {
        sent += n;
      } else if (n == 0 || errno != EWOULDBLOCK) {
        t_error("write failed (n = %zd, errno = %d)\n", n, errno);
        break;
      }
    } else if (pfds[0].revents & POLLIN) {
      ssize_t n = read(client, in, 1);
      if (n == 1) {
        replied = true;
      } else if (n == 0 || errno != EWOULDBLOCK) {
        t_error("read failed (n = %zd, errno = %d)\n", n, errno);
        break;
      }
    }
  }

  // Closing waits for any write that's still in progress, so close the reading
  // side first in case of a failure.
  TEST(close(server) == 0);
  TEST(close(client) == 0);
  return t_status;
}
