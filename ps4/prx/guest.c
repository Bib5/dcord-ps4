// SPDX-License-Identifier: AGPL-3.0-or-later
#include "guest.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "heap.h"

#ifdef __ORBIS__
#define REAL(f) __real_##f
int REAL(pthread_create)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int REAL(pthread_join)(pthread_t, void **);
int REAL(pthread_detach)(pthread_t);
int REAL(pthread_key_create)(pthread_key_t *, void (*)(void *));
int REAL(pthread_key_delete)(pthread_key_t);
int REAL(socket)(int, int, int);
int REAL(socketpair)(int, int, int, int *);
int REAL(accept)(int, struct sockaddr *, socklen_t *);
int REAL(pipe)(int *);
int REAL(open)(const char *, int, ...);
int REAL(close)(int);
int REAL(poll)(struct pollfd *, nfds_t, int);
int REAL(usleep)(useconds_t);
ssize_t REAL(recv)(int, void *, size_t, int);
int REAL(pthread_cond_wait)(pthread_cond_t *, pthread_mutex_t *);
int REAL(pthread_cond_timedwait)(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
#else // on the Mac nothing is wrapped, except in ps4/tests/leave.c
#define REAL(f) f
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

// ---- threads: all of them can be joined, also those that the code detaches. Only a join says that
// a thread has left our code for good.

typedef struct thread {
    struct thread *next;
    pthread_t id;
    void *(*work)(void *);
    void *arg;
    int joined_there; // the code that started it joins it itself
    _Atomic int over;
    _Atomic int64_t cpu_us, wakes; // up to its last wait
} thread;
static thread *threads;

// Where a thread finds itself; the first one, which is not ours but runs our main, has its place too.
static pthread_key_t self;
static pthread_once_t self_once = PTHREAD_ONCE_INIT;
static thread first;
static int64_t first_from;
static _Atomic int64_t gone_us, gone_wakes; // of those that ended

static int64_t spent_us(void)
{
    struct timespec t = {0, 0};
    return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0 ? (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000 : 0;
}
static void self_make(void) { REAL(pthread_key_create)(&self, NULL); }
// Before each wait: a wait is where a thread's work ends.
static void note(void)
{
    pthread_once(&self_once, self_make);
    thread *t = pthread_getspecific(self);
    if (!t) {
        pthread_setspecific(self, t = &first); // all the others are given theirs in body()
        first_from = spent_us();
    }
    t->cpu_us = spent_us() - (t == &first ? first_from : 0);
    t->wakes++;
}

static void *body(void *p)
{
    thread *t = p;
    pthread_once(&self_once, self_make);
    pthread_setspecific(self, t);
    void *result = t->work(t->arg);
    gone_us += spent_us(), gone_wakes += t->wakes;
    t->cpu_us = t->wakes = 0;
    t->over = 1;
    return result;
}

// Joins those that are over; everything: also those nobody joined. Returns how many still run.
static int sweep(int everything)
{
    for (;;) {
        int running = 0;
        pthread_mutex_lock(&lock);
        thread **at = &threads, *t;
        for (; (t = *at); at = &t->next) {
            running += !t->over;
            if (t->over && (everything || !t->joined_there)) break;
        }
        if (t) *at = t->next;
        pthread_mutex_unlock(&lock);
        if (!t) return running;
        REAL(pthread_join)(t->id, NULL);
        heap_free(t);
    }
}

static thread **find(pthread_t id) // the lock is held
{
    thread **at = &threads;
    while (*at && (*at)->id != id) at = &(*at)->next;
    return at;
}

int __wrap_pthread_create(pthread_t *id, const pthread_attr_t *attr, void *(*work)(void *), void *arg);
int __wrap_pthread_create(pthread_t *id, const pthread_attr_t *attr, void *(*work)(void *), void *arg)
{
    sweep(0); // the stacks of those that ended since
    thread *t = heap_malloc(sizeof *t);
    if (!t) return EAGAIN;
    int how = PTHREAD_CREATE_JOINABLE;
    if (attr) {
        pthread_attr_getdetachstate(attr, &how);
        pthread_attr_setdetachstate((pthread_attr_t *)attr, PTHREAD_CREATE_JOINABLE); // put back below
    }
    t->work = work, t->arg = arg, t->over = 0, t->cpu_us = t->wakes = 0, t->joined_there = how == PTHREAD_CREATE_JOINABLE;
    pthread_mutex_lock(&lock);
    const int rc = REAL(pthread_create)(&t->id, attr, body, t);
    if (rc == 0) {
        *id = t->id;
        t->next = threads, threads = t;
    }
    pthread_mutex_unlock(&lock);
    if (attr) pthread_attr_setdetachstate((pthread_attr_t *)attr, how);
    if (rc != 0) heap_free(t);
    return rc;
}

int __wrap_pthread_detach(pthread_t id);
int __wrap_pthread_detach(pthread_t id)
{
    pthread_mutex_lock(&lock);
    thread *t = *find(id);
    if (t) t->joined_there = 0;
    pthread_mutex_unlock(&lock);
    return t ? 0 : REAL(pthread_detach)(id);
}

int __wrap_pthread_join(pthread_t id, void **result);
int __wrap_pthread_join(pthread_t id, void **result)
{
    pthread_mutex_lock(&lock);
    thread *t = *find(id);
    if (t) t->joined_there = 1; // it stays known until it is really over
    pthread_mutex_unlock(&lock);
    const int rc = REAL(pthread_join)(id, result);
    pthread_mutex_lock(&lock);
    thread **at = find(id);
    if (t && *at == t) *at = t->next;
    else t = NULL;
    pthread_mutex_unlock(&lock);
    heap_free(t);
    return rc;
}

// ---- what they use

int guest_use(int64_t *cpu_us, int64_t *wakes)
{
    note();
    *cpu_us = gone_us + first.cpu_us, *wakes = gone_wakes + first.wakes;
    pthread_mutex_lock(&lock);
    for (const thread *t = threads; t; t = t->next) *cpu_us += t->cpu_us, *wakes += t->wakes;
    pthread_mutex_unlock(&lock);
    return *cpu_us > 0;
}

int __wrap_poll(struct pollfd *fds, nfds_t n, int ms);
int __wrap_poll(struct pollfd *fds, nfds_t n, int ms) { return note(), REAL(poll)(fds, n, ms); }
int __wrap_usleep(useconds_t us);
int __wrap_usleep(useconds_t us) { return note(), REAL(usleep)(us); }
ssize_t __wrap_recv(int fd, void *to, size_t n, int flags);
ssize_t __wrap_recv(int fd, void *to, size_t n, int flags)
{
    if (!(flags & MSG_DONTWAIT)) note();
    return REAL(recv)(fd, to, n, flags);
}
int __wrap_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int __wrap_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { return note(), REAL(pthread_cond_wait)(c, m); }
int __wrap_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until);
int __wrap_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until) { return note(), REAL(pthread_cond_timedwait)(c, m, until); }

// ---- what the process would call later: the destructors of per-thread values, and what is
// registered for its exit. The latter only clean up our own memory, which goes back anyway.

static pthread_key_t keys[64];
static int key_count;

int __wrap_pthread_key_create(pthread_key_t *key, void (*destroy)(void *));
int __wrap_pthread_key_create(pthread_key_t *key, void (*destroy)(void *))
{
    pthread_mutex_lock(&lock);
    int rc = key_count < (int)(sizeof keys / sizeof *keys) ? REAL(pthread_key_create)(key, destroy) : EAGAIN;
    if (rc == 0) keys[key_count++] = *key;
    pthread_mutex_unlock(&lock);
    return rc;
}
int __wrap_pthread_key_delete(pthread_key_t key);
int __wrap_pthread_key_delete(pthread_key_t key)
{
    pthread_mutex_lock(&lock);
    for (int i = 0; i < key_count; i++)
        if (keys[i] == key) {
            keys[i] = keys[--key_count];
            break;
        }
    const int rc = REAL(pthread_key_delete)(key);
    pthread_mutex_unlock(&lock);
    return rc;
}
int __wrap_atexit(void (*f)(void));
int __wrap_atexit(void (*f)(void)) { return (void)f, 0; }
int __wrap___cxa_atexit(void (*f)(void *), void *arg, void *dso);
int __wrap___cxa_atexit(void (*f)(void *), void *arg, void *dso) { return (void)f, (void)arg, (void)dso, 0; }

// ---- files and connections. Under a lock, from the mark to the call: the numbers are the whole
// process's, and one that we just closed may already be somebody else's.

enum { FILES = 4096 };
static unsigned char ours[FILES / 8];
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER;

static int mark(int fd)
{
    if (fd >= 0 && fd < FILES) ours[fd / 8] |= (unsigned char)(1 << fd % 8);
    return fd;
}
static int is_ours(int fd) { return ours[fd / 8] >> fd % 8 & 1; }

#define OPENS(call) \
    { \
        pthread_mutex_lock(&file_lock); \
        const int fd = mark(call), why = errno; \
        pthread_mutex_unlock(&file_lock); \
        errno = why; \
        return fd; \
    }
int __wrap_socket(int domain, int type, int protocol);
int __wrap_socket(int domain, int type, int protocol) OPENS(REAL(socket)(domain, type, protocol))
int __wrap_accept(int fd, struct sockaddr *a, socklen_t *n);
int __wrap_accept(int fd, struct sockaddr *a, socklen_t *n) // waits, so not under the lock
{
    const int got = REAL(accept)(fd, a, n), why = errno;
    pthread_mutex_lock(&file_lock);
    mark(got);
    pthread_mutex_unlock(&file_lock);
    errno = why;
    return got;
}
int __wrap_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    OPENS(REAL(open)(path, flags, mode))
}
static int both(int rc, const int *fds)
{
    if (rc == 0) mark(fds[0]), mark(fds[1]);
    return rc;
}
int __wrap_pipe(int *fds);
int __wrap_pipe(int *fds)
{
    pthread_mutex_lock(&file_lock);
    const int rc = both(REAL(pipe)(fds), fds);
    pthread_mutex_unlock(&file_lock);
    return rc;
}
int __wrap_socketpair(int domain, int type, int protocol, int *fds);
int __wrap_socketpair(int domain, int type, int protocol, int *fds)
{
    pthread_mutex_lock(&file_lock);
    const int rc = both(REAL(socketpair)(domain, type, protocol, fds), fds);
    pthread_mutex_unlock(&file_lock);
    return rc;
}
int __wrap_close(int fd);
int __wrap_close(int fd)
{
    pthread_mutex_lock(&file_lock);
    if (fd >= 0 && fd < FILES) ours[fd / 8] &= (unsigned char)~(1 << fd % 8);
    const int rc = REAL(close)(fd), why = errno;
    pthread_mutex_unlock(&file_lock);
    errno = why;
    return rc;
}
#ifdef __ORBIS__ // the names that the SDK's own library uses
int __wrap__open(const char *path, int flags, ...) __attribute__((alias("__wrap_open")));
int __wrap__close(int fd) __attribute__((alias("__wrap_close")));
#endif

static void hang_up(int keep)
{
    pthread_mutex_lock(&file_lock);
    for (int fd = 0; fd < FILES; fd++)
        if (is_ours(fd) && fd != keep) shutdown(fd, SHUT_RDWR); // a file: ENOTSOCK
    pthread_mutex_unlock(&file_lock);
}

int guest_wait(int ms, int keep)
{
    for (int spent = 0;; spent += 20) {
        if (spent % 200 == 0) hang_up(keep); // again: who was cut may have tried once more
        if (sweep(0) == 0) return sweep(1);
        if (spent >= ms) return sweep(0);
        REAL(usleep)(20000);
    }
}

void guest_forget(int keep)
{
    for (int fd = 0; fd < FILES; fd++)
        if (is_ours(fd) && fd != keep) REAL(close)(fd);
    while (key_count) REAL(pthread_key_delete)(keys[--key_count]);
    pthread_once(&self_once, self_make);
    REAL(pthread_key_delete)(self);
    heap_give_back();
    if (keep >= 0) REAL(close)(keep);
}
