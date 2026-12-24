// SPDX-License-Identifier: AGPL-3.0-or-later
// ps4/ui/core_link.c with a simulated PayLoader and core: when it sends the program, when it does
// not, and when it starts the app on its own.
#include <pthread.h>
#include <time.h>
#define CORE_PORT_TEST 19141
#define LOADER_PORT_TEST 19190
#include "../ui/core_link.h"
#undef CORE_PORT
#define CORE_PORT CORE_PORT_TEST
#define PAYLOADER_PORT LOADER_PORT_TEST
#include "../ui/core_link.c"
#include <assert.h>
#include <stdlib.h>

int core_key_make(const char *dir, const unsigned char raw[32]);
int core_key_ok(const char *s, size_t n);
void log_printf(const char *f, ...) { (void)f; }
int64_t tls_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static char dir[] = "/tmp/core-link-XXXXXX", key_path[64], elf_path[64];
static _Atomic int own_calls, sends, served;
static _Atomic long received;
static char good_key[65];
static void own_core(void) { own_calls++; }

static _Atomic int leaves, gone; // a program that knows /api/leave; it has left
static int listen_on(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(fd, 8) == 0);
    return fd;
}
// The core: 200 only for its own key, like web.c.
static void *core(void *arg)
{
    int fd = (int)(intptr_t)arg;
    for (int c; (c = accept(fd, NULL, NULL)) >= 0; close(c)) {
        char req[512] = "";
        ssize_t n = recv(c, req, sizeof req - 1, 0);
        assert(n > 0);
        const char *k = strstr(req, "X-Core-Key: ");
        if (strstr(req, "POST /api/leave ") == req) { // the old program: leaves for another version than its own
            assert(k && strncmp(k + 12, good_key, 64) == 0);
            const int stays = !leaves || strcmp(strstr(req, "\r\n\r\n") + 4, "its own version") == 0;
            const char *a = stays ? "HTTP/1.1 409 Conflict\r\n\r\nstaying" : "HTTP/1.1 200 OK\r\n\r\n{\"ok\":true}";
            send(c, a, strlen(a), 0);
            if (stays) continue;
            close(fd); // its port is free, but it is not gone yet
            usleep(700000);
            gone = 1;
            close(c);
            return NULL;
        }
        assert(strstr(req, "GET /api/voice ") == req);
        const char *r = k && strncmp(k + 12, good_key, 64) == 0 ? "HTTP/1.1 200 OK\r\n\r\n" : "HTTP/1.1 403 Forbidden\r\n\r\n";
        served++;
        send(c, r, strlen(r), 0);
    }
    return NULL;
}
static unsigned char expected(long i) { return (unsigned char)(i * i >> 7); }
static int receive(int fd)
{
    int c = accept(fd, NULL, NULL);
    if (c < 0) return -1;
    static unsigned char buf[65536];
    for (ssize_t n; (n = recv(c, buf, sizeof buf, 0)) > 0;)
        for (ssize_t i = 0; i < n; i++) assert(buf[i] == expected(received++)); // as it was before it was compressed
    close(c), close(fd);
    return 0;
}
static void *drain(void *arg) { return receive((int)(intptr_t)arg), NULL; }
static _Atomic int gone_at_send;
static void *loader(void *arg)
{
    if (receive((int)(intptr_t)arg) != 0) return NULL;
    sends++;
    gone_at_send = gone;
    usleep(300000); // the program starts, takes the port, then leaves the key
    pthread_t t;
    int port = listen_on(CORE_PORT_TEST);
    pthread_create(&t, NULL, core, (void *)(intptr_t)port);
    usleep(100000);
    FILE *f = fopen(key_path, "w");
    fputs(good_key, f);
    fclose(f);
    return NULL;
}

int main(void)
{
    assert(mkdtemp(dir));
    snprintf(key_path, sizeof key_path, "%s/core.key", dir);
    snprintf(elf_path, sizeof elf_path, "%s/program.elf", dir);
    memset(good_key, 'a', 64);
    enum { SIZE = 3000000 };
    unsigned char *plain = malloc(SIZE), *packed = malloc(compressBound(SIZE));
    for (int i = 0; i < SIZE; i++) plain[i] = expected(i);
    uLongf n = compressBound(SIZE);
    assert(compress2(packed, &n, plain, SIZE, 9) == Z_OK);
    FILE *f = fopen(elf_path, "w");
    assert(fwrite(packed, 1, n, f) == n);
    fclose(f);

    // The PayLoader is closed: the app does not wait.
    int64_t t = tls_now_ms();
    core_link_start(key_path, elf_path, own_core);
    while (!own_calls) assert(tls_now_ms() - t < 500), usleep(1000);
    assert(!sends);

    // A key from the last start, PayLoader open: sends the program and waits for it.
    f = fopen(key_path, "w");
    for (int i = 0; i < 64; i++) fputc('b', f);
    fclose(f);
    pthread_t l;
    pthread_create(&l, NULL, loader, (void *)(intptr_t)listen_on(LOADER_PORT_TEST));
    t = tls_now_ms();
    core_link_start(key_path, elf_path, own_core);
    assert(tls_now_ms() - t < 100); // the interface goes on
    while (strcmp(core_key_text(), good_key) != 0) assert(tls_now_ms() - t < 3000), usleep(1000);
    pthread_join(l, NULL);
    usleep(100000);
    assert(sends == 1 && received == 3000000 && own_calls == 1);
    assert(served >= 2); // first refused, with the old key

    // The app's second start: the program is already running.
    t = tls_now_ms();
    assert(core_link_ready(key_path) == 1);
    printf("link to the running program: %d ms\n", (int)(tls_now_ms() - t));
    assert(tls_now_ms() - t < 50 && sends == 1 && own_calls == 1);

    // An update. A program from before /api/leave stays, and so does the same version; another one is
    // asked to leave, and the new one is sent only once the old one is gone.
    assert(core_link_replace("another version") == 0);
    leaves = 1;
    assert(core_link_replace("its own version") == 0 && core_link_ready(key_path) == 1);
    t = tls_now_ms();
    assert(core_link_replace("another version") == 1 && tls_now_ms() - t < 50);
    received = 0;
    pthread_create(&l, NULL, loader, (void *)(intptr_t)listen_on(LOADER_PORT_TEST));
    core_link_start(key_path, elf_path, own_core);
    assert(tls_now_ms() - t < 100); // the interface goes on meanwhile
    pthread_join(l, NULL);
    while (core_link_ready(key_path) != 1) assert(tls_now_ms() - t < 3000), usleep(1000);
    assert(sends == 2 && gone_at_send && received == 3000000 && own_calls == 1);
    printf("an old program replaced in %d ms, of which it needs 700\n", (int)(tls_now_ms() - t));

    // A damaged file: half of the program must not run as if it were whole.
    assert(truncate(elf_path, (off_t)(n / 2)) == 0);
    received = 0;
    pthread_create(&l, NULL, drain, (void *)(intptr_t)listen_on(LOADER_PORT_TEST));
    assert(send_program() == -1);
    pthread_join(l, NULL);
    assert(received > 0 && received < SIZE);
    remove(key_path), remove(elf_path), rmdir(dir);
    puts("core_link_test: ok");
    return 0;
}
