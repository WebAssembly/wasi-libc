#include "test.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// A successful fopen/fdopen must not leave a spurious errno behind:
// __fdopen probes the descriptor (with __isatty, and with fcntl in
// append mode), and those probes may set errno even on success paths.
// Check that the caller's errno is preserved on success, and that a
// failing open still reports its real errno.

static void test_fopen_errno(const char *path, const char *mode, int preset) {
  FILE *f;
  errno = preset;
  f = fopen(path, mode);
  if (!f) {
    t_error("fopen(%s, \"%s\") failed (errno = %d)\n", path, mode, errno);
    return;
  }
  if (errno != preset)
    t_error("fopen(%s, \"%s\") succeeded but errno is %d, wanted %d\n", path,
            mode, errno, preset);
  fclose(f);
}

int main(void) {
  char tmp[] = "testsuite-fopen-errno";
  const char *modes[] = {"w", "a", "w+", "r+", "a+", "r"};
  unsigned i;
  int fd;
  FILE *f;

  fd = open(tmp, O_RDWR | O_CREAT | O_EXCL, 0600);
  if (fd < 0) {
    t_error("open(%s) failed (errno = %d)\n", tmp, errno);
    return t_status;
  }
  if (write(fd, "hello", 6) != 6)
    t_error("write failed (errno = %d)\n", errno);
  close(fd);

  // Modes which probe the descriptor in __fdopen, plus "r" as a
  // control. errno must come back untouched, both cleared beforehand
  // and carrying a sentinel value.
  for (i = 0; i < sizeof modes / sizeof modes[0]; i++) {
    test_fopen_errno(tmp, modes[i], 0);
    test_fopen_errno(tmp, modes[i], EDOM);
  }

  // fdopen goes through the same probing.
  fd = open(tmp, O_RDWR);
  if (fd < 0) {
    t_error("open(%s) failed (errno = %d)\n", tmp, errno);
    return t_status;
  }
  errno = 0;
  f = fdopen(fd, "r+");
  if (!f)
    t_error("fdopen failed (errno = %d)\n", errno);
  else {
    if (errno != 0)
      t_error("fdopen succeeded but errno is %d, wanted 0\n", errno);
    fclose(f);
  }

  // A failing fopen must still report the real error.
  errno = 0;
  f = fopen("testsuite-no-such-file", "r");
  if (f)
    t_error("fopen of nonexistent file succeeded\n");
  else if (errno != ENOENT)
    t_error("fopen of nonexistent file set errno = %d, wanted %d\n", errno,
            ENOENT);

  if (unlink(tmp) != 0)
    t_error("unlink(%s) failed (errno = %d)\n", tmp, errno);
  return t_status;
}
