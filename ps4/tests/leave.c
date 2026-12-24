// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program lives in a system process of the console. Here this test is that process: it
// runs the whole program on one of its threads, asks it to leave in the middle of a call, then takes
// its memory away. It has to go on as if nothing had happened, with no thread, file or port left,
// time after time. Uses the real ports (9041, 9042, 9046).
#include <arpa/inet.h>
#include <assert.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char root[] = "/tmp/leave-test-XXXXXX";
static int bad;
static void check(const char *what, int good)
{
    printf("%s %s\n", good ? "OK  " : "FAIL", what);
    fflush(stdout);
    bad += !good;
}
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6;
}

// ---- the process: its own work, that must not notice anything
static atomic_int working = 1, work_done, work_wrong;
static void *work(void *unused)
{
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return work_wrong++, unused;
    for (unsigned n = 0; working; n++, usleep(1000)) {
        unsigned *mine = malloc(4096), back = 0;
        mine[0] = n;
        if (write(fds[0], mine, sizeof n) != sizeof n || read(fds[1], &back, sizeof back) != sizeof back || back != n) work_wrong++;
        free(mine);
        work_done++;
    }
    close(fds[0]), close(fds[1]);
    return unused;
}
static int threads(void)
{
    struct proc_taskinfo info;
    return proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0, &info, sizeof info) == sizeof info ? info.pti_threadnum : -1;
}
static int files(void)
{
    int n = 0;
    for (int fd = 0; fd < 1024; fd++) n += fcntl(fd, F_GETFD) != -1;
    return n;
}
static double footprint_mb(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &n);
    return (double)info.phys_footprint / (1 << 20);
}

// ---- the app
static int dial(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) return fd;
    close(fd);
    return -1;
}
static char key[65], text[1 << 20];
// The status; `kept`: the connection stays open. The whole answer is in `text`, if it is not kept.
static int ask(const char *what, const char *body, int *kept)
{
    char path[128];
    snprintf(path, sizeof path, "%s/ps4-discord/core.key", root);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    const int whole = fread(key, 1, 64, f) == 64;
    fclose(f);
    const int fd = whole ? dial(9041) : -1;
    if (fd < 0) return 0;
    struct timeval tv = {.tv_sec = 5};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char head[512];
    snprintf(head, sizeof head, "%s HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Discord-Native: 1\r\nX-Core-Key: %s\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s", what, key, strlen(body), body);
    send(fd, head, strlen(head), 0);
    size_t n = 0;
    for (ssize_t k; (k = recv(fd, text + n, sizeof text - 1 - n, 0)) > 0;) {
        n += (size_t)k;
        if (kept) break;
    }
    text[n] = 0;
    int status = 0;
    sscanf(text, "HTTP/%*s %d", &status);
    if (kept) *kept = fd;
    else close(fd);
    return status;
}
static int until(const char *what, const char *wanted)
{
    for (int i = 0; i < 1500; i++, usleep(5000))
        if (ask(what, "", NULL) == 200 && strstr(text, wanted)) return 1;
    return 0;
}

// ---- the program
typedef struct {
    int (*main)(int, char **);
    atomic_int over;
    double over_at;
} program;
static void *loader(void *arg) // GoldHEN's thread: it runs main, then goes its own way
{
    program *p = arg;
    char *argv[] = {(char *)"ingame", root, NULL};
    p->main(2, argv);
    p->over_at = now_ms();
    p->over = 1;
    usleep(300000);
    return NULL; // the destructors of its values run now
}
// All of it except the first page, which macOS itself still reads.
static void take_away(const void *inside)
{
    Dl_info info;
    assert(dladdr(inside, &info));
    const struct mach_header_64 *h = info.dli_fbase;
    const struct load_command *c = (const void *)(h + 1);
    struct { char *at; size_t size; } parts[16];
    int n = 0;
    char *base = NULL;
    for (uint32_t i = 0; i < h->ncmds; i++, c = (const void *)((const char *)c + c->cmdsize)) {
        const struct segment_command_64 *s = (const void *)c;
        if (c->cmd != LC_SEGMENT_64) continue;
        if (strcmp(s->segname, SEG_TEXT) == 0) base = (char *)h - s->vmaddr;
        if (s->vmsize && strcmp(s->segname, SEG_LINKEDIT) != 0) parts[n].at = (char *)s->vmaddr, parts[n++].size = s->vmsize;
    }
    const size_t page = (size_t)getpagesize();
    for (int i = 0; i < n; i++) {
        char *at = base + (size_t)parts[i].at;
        size_t size = (parts[i].size + page - 1) / page * page;
        if (at == (const char *)h) at += page, size -= page;
        assert(munmap(at, size) == 0);
    }
}

// One evening: signed in, in a call, the app connected in every way. Returns the ms until it was gone.
static double evening(const char *library, int number, int as_it_should)
{
    char copy[128], command[512];
    snprintf(copy, sizeof copy, "%s/program-%d.dylib", root, number); // another file: another copy in memory
    snprintf(command, sizeof command, "cp '%s' '%s'", library, copy);
    assert(system(command) == 0);
    void *image = dlopen(copy, RTLD_NOW | RTLD_LOCAL);
    if (!image) printf("%s\n", dlerror());
    assert(image);
    program p = {.main = (int (*)(int, char **))dlsym(image, "leave_main")};
    assert(p.main);
    pthread_t t;
    pthread_create(&t, NULL, loader, &p);
    const int ready = until("GET /api/state", "\"ready\"");
    const int answer = ready ? ask("POST /api/voice/join", "{\"guild\":\"40\",\"channel\":\"42\"}", NULL) : 0;
    const int joined = answer == 202 && until("GET /api/voice", "\"42\"");
    if (!joined) printf("     ready %d, join %d, last answer: %.300s\n", ready, answer, text);
    int open[6], told = -1;
    for (int i = 0; i < 3; i++) open[i] = dial(9041);
    send(open[1], "GET /api/voice HTTP/1.1\r\nX-Core", 31, 0); // in the middle of a question
    ask("GET /api/events?since=0&wait=0", "", NULL);
    const char *next = strstr(text, "\"next\":");
    char poll[256]; // the app's long poll: nothing new for 20 seconds
    snprintf(poll, sizeof poll, "GET /api/events?since=%ld&wait=20 HTTP/1.1\r\nX-Discord-Native: 1\r\nX-Core-Key: %s\r\n\r\n", next ? strtol(next + 7, NULL, 10) : 0, key);
    send(open[2], poll, strlen(poll), 0);
    open[3] = dial(9042), open[4] = dial(9042), open[5] = dial(9046);
    send(open[3], key, 64, 0);
    usleep(300000);
    const int most = threads();
    if (as_it_should) {
        check("an account and a call", ready && joined);
        ask("GET /api/uploads", "", NULL);
        char same[64] = "";
        const char *at = strstr(text, "\"program\":\"");
        if (at) sscanf(at + 11, "%63[^\"]", same);
        check("the same version: it stays", same[0] && ask("POST /api/leave", same, NULL) == 409);
    }
    const double asked = now_ms();
    const int agreed = ask("POST /api/leave", "another version", &told) == 200;
    char c;
    struct timeval tv = {.tv_sec = 30};
    setsockopt(told, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    while (recv(told, &c, 1, 0) > 0) {}
    const double took = now_ms() - asked;
    for (int i = 0; i < 1000 && !p.over; i++) usleep(1000);
    if (as_it_should) check("another version: it says when it is gone, and it is", agreed && p.over);
    take_away((void *)p.main);
    pthread_join(t, NULL);
    close(told);
    for (int i = 0; i < 6; i++) close(open[i]);
    printf("     %d threads at the most; gone in %.0f ms\n", most, took);
    unlink(copy);
    return took;
}
static int port_is_free(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    const int ok = bind(fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(fd, 1) == 0;
    close(fd);
    return ok;
}
// The same with a program that does not keep count of its threads: this process has to die.
static int dies_with(const char *library)
{
    fflush(stdout);
    const pid_t child = fork();
    if (child == 0) {
        alarm(40);
        evening(library, 100, 0);
        usleep(1500000);
        exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS || WTERMSIG(status) == SIGILL);
}

int main(int argc, char **argv)
{
    assert(argc == 3 && mkdtemp(root)); // leave_test <program.dylib> <the same, without guest.c's count>
    char command[128];
    snprintf(command, sizeof command, "mkdir %s/ps4-discord-ui", root);
    assert(system(command) == 0);
    check("this test notices a thread that was left behind", dies_with(argv[2]));

    pthread_t w;
    pthread_create(&w, NULL, work, NULL);
    evening(argv[1], 0, 1); // the first brings the system's own caches and threads
    usleep(300000);
    const int threads_before = threads(), files_before = files();
    const double before = footprint_mb();
    for (int i = 1; i <= 4; i++) {
        if (i == 4) setenv("LEAVE_SLOW", "5000", 1); // a thread that is late: it waits for it
        const double took = evening(argv[1], i, 1);
        if (i == 4) check("it waits for a thread that is late", took > 1500);
        else check("within three seconds", took < 3000);
        usleep(300000);
        printf("     threads %d -> %d, files %d -> %d, memory %+.2f MB\n", threads_before, threads(), files_before, files(), footprint_mb() - before);
        check("no thread and no file stays", threads() <= threads_before && files() == files_before);
        check("its ports are free", port_is_free(9041) && port_is_free(9042) && port_is_free(9046));
    }
    check("its memory went back", footprint_mb() - before < 4);
    const int done = work_done;
    usleep(1000000);
    check("the process goes on", work_done > done + 300 && !work_wrong);
    working = 0;
    pthread_join(w, NULL);
    snprintf(command, sizeof command, "rm -r %s", root);
    system(command);
    printf("%s leave_test\n", bad ? "FAIL" : "OK  ");
    fflush(stdout);
    return bad != 0; // and what is registered for the exit runs
}
