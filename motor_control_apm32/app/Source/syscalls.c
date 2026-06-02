/*
 * Minimal newlib syscall stubs for bare-metal builds. These satisfy the
 * libc references that --specs=nosys.specs otherwise pulls in from
 * libnosys, and silence the linker's "_close / _read / _write / _lseek
 * not implemented" preemptive warnings.
 *
 * We don't expose stdio (no printf to stdout, no file I/O), so every
 * call here returns an error. UART output goes through the explicit
 * DebugUartSend... helpers in main.c, not through libc.
 *
 * Heap (_sbrk) is wired to the linker-script-provided _end / _eheap
 * symbols so any newlib internal allocations succeed inside the
 * reserved heap region.
 */

#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/times.h>
#include <unistd.h>

#undef errno
extern int errno;

/* Symbols provided by the GCC linker script (apm32f103xb_flash.ld). */
extern unsigned char _end;         /* PROVIDE: start of heap */
extern unsigned char _end_stack;   /* top of RAM / bottom of reserved stack */

void *_sbrk(ptrdiff_t incr)
{
    static unsigned char *brk = 0;
    unsigned char *prev;

    if (brk == 0) { brk = &_end; }
    if (brk + incr > &_end_stack)
    {
        errno = ENOMEM;
        return (void *)-1;
    }
    prev = brk;
    brk += incr;
    return prev;
}

int _close(int fd)                { (void)fd; errno = EBADF; return -1; }
int _fstat(int fd, struct stat *st) { (void)fd; if (st) { st->st_mode = S_IFCHR; } return 0; }
int _isatty(int fd)               { (void)fd; return 1; }
off_t _lseek(int fd, off_t off, int w) { (void)fd; (void)off; (void)w; return 0; }
ssize_t _read(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; return 0; }
ssize_t _write(int fd, const void *buf, size_t n) { (void)fd; (void)buf; return (ssize_t)n; }
int _getpid(void)                 { return 1; }
int _kill(int pid, int sig)       { (void)pid; (void)sig; errno = EINVAL; return -1; }
void _exit(int status)            { (void)status; while (1) { } }
