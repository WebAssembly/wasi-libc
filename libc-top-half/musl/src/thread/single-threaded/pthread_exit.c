#include "pthread_impl.h"
#include <stdlib.h>

_Noreturn void pthread_exit(void *result)
{
	/*
		If we are the only thread, when we exit the whole process exits.
		POSIX requires the process to exit with status 0 after running its
		atexit handlers; exit() does that and flushes stdio, which a bare
		_Exit() would not.
	*/
	(void)result;
	exit(0);
}
