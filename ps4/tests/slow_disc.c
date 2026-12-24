// SPDX-License-Identifier: AGPL-3.0-or-later
// The console's disc, for the Mac (DYLD_INSERT_LIBRARIES): the files of the package are read as fast as
// the PS4 read them. Measured there on 24 Dec 2026: 4 KB pieces 1.07 ms each, 256 KB pieces 23 MB/s, the
// fonts (1.3 MB) in 49.5 ms. When two read at once the head goes back and forth for every 64 KB block:
// SEEK_US is what gives the package of that day the start it had on the console (2.7 s to the first screen).
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

enum { CALL_US = 1000, NEXT_FILE_US = 2000, SEEK_US = 14000, BLOCK = 65536, BYTES_PER_US = 32 };
static pthread_mutex_t head = PTHREAD_MUTEX_INITIALIZER;
static unsigned char ours[1024];
static int last = -1, last_open, waiting;

static int slow_open(const char *path, int flags, ...)
{
    va_list more;
    va_start(more, flags);
    const int mode = flags & O_CREAT ? va_arg(more, int) : 0, fd = open(path, flags, mode);
    va_end(more);
    if (fd >= 0 && fd < (int)sizeof ours) ours[fd] = strncmp(path, "app/assets/", 11) == 0;
    return fd;
}
static ssize_t slow_read(int fd, void *to, size_t n)
{
    if (fd < 0 || fd >= (int)sizeof ours || !ours[fd]) return read(fd, to, n);
    __atomic_add_fetch(&waiting, 1, __ATOMIC_RELAXED);
    pthread_mutex_lock(&head);
    const ssize_t got = read(fd, to, n);
    const int blocks = got > 0 ? (int)((got + BLOCK - 1) / BLOCK) : 0, shared = __atomic_load_n(&waiting, __ATOMIC_RELAXED) > 1 || (fd != last && last_open);
    usleep((useconds_t)(CALL_US + (got > 0 ? got / BYTES_PER_US : 0) + (shared ? blocks * SEEK_US : fd == last ? 0 : NEXT_FILE_US)));
    __atomic_sub_fetch(&waiting, 1, __ATOMIC_RELAXED);
    last = fd, last_open = 1;
    pthread_mutex_unlock(&head);
    return got;
}
static int slow_close(int fd)
{
    if (fd >= 0 && fd < (int)sizeof ours && ours[fd]) {
        pthread_mutex_lock(&head);
        ours[fd] = 0;
        if (fd == last) last = -1, last_open = 0;
        pthread_mutex_unlock(&head);
    }
    return close(fd);
}
#define INSTEAD(new, old) \
    __attribute__((used, section("__DATA,__interpose"))) static struct { const void *a, *b; } on_##old = {(const void *)new, (const void *)old}
INSTEAD(slow_open, open);
INSTEAD(slow_read, read);
INSTEAD(slow_close, close);
