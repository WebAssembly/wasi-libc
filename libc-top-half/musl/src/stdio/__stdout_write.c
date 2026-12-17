#include "stdio_impl.h"
#include <sys/ioctl.h>
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
#else
#include <__function___isatty.h>
#include <errno.h>
#endif

size_t __stdout_write(FILE *f, const unsigned char *buf, size_t len)
{
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
	struct winsize wsz;
#else
	/* __isatty below may set errno even when the write goes on to
	 * succeed; preserve the caller's errno across the probe. */
	int saved_errno = errno;
#endif
	f->write = __stdio_write;
#ifdef __wasilibc_unmodified_upstream // use isatty rather than manual ioctl
	if (!(f->flags & F_SVB) && __syscall(SYS_ioctl, f->fd, TIOCGWINSZ, &wsz))
#else
	if (!(f->flags & F_SVB) && !__isatty(f->fd))
#endif
		f->lbf = -1;
#ifndef __wasilibc_unmodified_upstream
	errno = saved_errno;
#endif
	return __stdio_write(f, buf, len);
}
