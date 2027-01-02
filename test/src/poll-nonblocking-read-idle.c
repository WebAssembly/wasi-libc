// Once a nonblocking `read` has found a socket to be empty, `poll` must not
// report the socket as readable until more data arrives, however many messages
// are received.

#include "test.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#define TEST(c)                                                                \
  do {                                                                         \
    errno = 0;                                                                 \
    if (!(c))                                                                  \
      t_error("%s failed (errno = %d)\n", #c, errno);                          \
  } while (0)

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
  TEST(fcntl(server, F_SETFL, O_NONBLOCK) == 0);

  // The host may wrongly report that the socket is readable before this.
  char buf[16];
  struct pollfd pfd = {.fd = server, .events = POLLIN};
  TEST(poll(&pfd, 1, 0) >= 0);
  ssize_t n = read(server, buf, sizeof(buf));
  if (n != -1 || errno != EWOULDBLOCK)
    t_error("read returned %zd (errno = %d)\n", n, errno);

  for (int i = 0; i < 10; i++) {
    TEST(poll(&pfd, 1, 5) == 0);
    TEST(write(client, "x", 1) == 1);
    TEST(poll(&pfd, 1, 5000) == 1);
    TEST(read(server, buf, sizeof(buf)) == 1);
  }

  TEST(close(server) == 0);
  TEST(close(client) == 0);
  return t_status;
}
