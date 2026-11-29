// Modified from libc-test to not use tmpfile or /dev/null

#include "test.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TEST(c, ...) ((c) ? 1 : (t_error(#c " failed: " __VA_ARGS__), 0))

static FILE *make_temp_file() {
  const char *path = "temp_file";
  FILE *f = fopen(path, "w");
  if (f == NULL) {
    printf("Error: fopen(%s) failed: %s\n", path, strerror(errno));
    exit(1);
  }
  return f;
}

int main(void) {
  struct stat st;
  FILE *f;
  time_t t;

  TEST(stat("", &st) == -1 && errno == ENOENT, "errno = %s\n", strerror(errno));
  TEST(lstat("", &st) == -1 && errno == ENOENT, "errno = %s\n",
       strerror(errno));
  TEST(fstatat(AT_FDCWD, "", &st, 0) == -1 && errno == ENOENT, "errno = %s\n",
       strerror(errno));
  if (TEST(fstatat(AT_FDCWD, "", &st, AT_EMPTY_PATH) == 0, "errno = %s\n",
           strerror(errno))) {
    TEST(S_ISDIR(st.st_mode), "\n");
  }
  int dirfd = open(".", O_RDONLY);
  if (TEST(dirfd >= 0, "errno = %s\n", strerror(errno))) {
    TEST(fstatat(dirfd, "", &st, 0) == -1 && errno == ENOENT, "errno = %s\n",
         strerror(errno));
    if (TEST(fstatat(dirfd, "", &st, AT_EMPTY_PATH) == 0, "errno = %s\n",
             strerror(errno))) {
      TEST(S_ISDIR(st.st_mode), "\n");
    }
    close(dirfd);
  }

  if (TEST(stat(".", &st) == 0, "errno = %s\n", strerror(errno))) {
    TEST(S_ISDIR(st.st_mode), "\n");
    TEST(st.st_nlink > 0, "%ju\n", (uintmax_t)st.st_nlink);
    t = time(0);
    TEST(st.st_ctime <= t, "%jd > %jd\n", (intmax_t)st.st_ctime, (intmax_t)t);
    TEST(st.st_mtime <= t, "%jd > %jd\n", (intmax_t)st.st_mtime, (intmax_t)t);
    TEST(st.st_atime <= t, "%jd > %jd\n", (intmax_t)st.st_atime, (intmax_t)t);
  }

  if ((f = make_temp_file())) {
    size_t fputs_result = fputs("hello", f);
    TEST(fputs_result >= 0, "fputs_result=%jd\n", fputs_result);
    int flush_result = fflush(f);
    TEST(flush_result == 0, "%jd vs 0, errno=%d errnp = %s\n", flush_result,
         errno, strerror(errno));
    if (TEST(fstat(fileno(f), &st) == 0, "errnp = %s\n", strerror(errno))) {
      TEST(st.st_size == 5, "%jd vs 5\n", (intmax_t)st.st_size);
    }
    fclose(f);
  }

  const char *link_path = "temp_file_symlink";
  if (TEST(symlink("temp_file", link_path) == 0, "errno = %s\n",
           strerror(errno))) {
    struct stat target_stat, followed_stat, link_stat;
    if (TEST(stat("temp_file", &target_stat) == 0, "errno = %s\n",
             strerror(errno))) {
      if (TEST(stat(link_path, &followed_stat) == 0, "errno = %s\n",
               strerror(errno))) {
        TEST(followed_stat.st_ino == target_stat.st_ino, "%ju != %ju\n",
             (uintmax_t)followed_stat.st_ino, (uintmax_t)target_stat.st_ino);
      }
      if (TEST(lstat(link_path, &link_stat) == 0, "errno = %s\n",
               strerror(errno))) {
        TEST(S_ISLNK(link_stat.st_mode), "mode = %jo\n",
             (uintmax_t)link_stat.st_mode);
      }
    }
    TEST(unlink(link_path) == 0, "errno = %s\n", strerror(errno));
  }

  return t_status;
}
