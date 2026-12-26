// SPDX-License-Identifier: AGPL-3.0-or-later
#include "core_link.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <zlib.h>

#include "app_core.h"
#include "log.h"
#include "tls.h"

#ifndef PAYLOADER_PORT
#define PAYLOADER_PORT 9090
#endif
#define PROGRAM_START_MS 10000 // from sending it until it answers; usually under a second
#define PROGRAM_END_MS 25000   // from asking the old one to leave until it is gone; usually about a second

static const char *key_file, *program_file;
static void (*own)(void);
static _Atomic int reading;
int core_link_reading(void) { return reading; }

static int dial(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_len = sizeof a;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) return fd;
    int why = errno;
    close(fd);
    errno = why;
    return -1;
}

// One request to the core, with the key that was loaded: the status, 0 without an answer. `kept`: the
// connection, left open.
static int ask(const char *what, const char *body, int *kept)
{
    int fd = dial(CORE_PORT);
    if (fd < 0) return 0;
    struct timeval tv = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char text[512];
    int n = snprintf(text, sizeof text, "%s HTTP/1.0\r\nHost: 127.0.0.1\r\nX-Discord-Native: 1\r\nX-Core-Key: %s\r\nContent-Length: %zu\r\n\r\n%s",
                     what, core_key_text(), strlen(body), body);
    int status = 0;
    if (send(fd, text, (size_t)n, MSG_NOSIGNAL) == n && (n = (int)recv(fd, text, sizeof text - 1, 0)) > 0) {
        text[n] = 0;
        sscanf(text, "HTTP/%*s %d", &status);
    }
    if (kept && status == 200) *kept = fd;
    else close(fd);
    return status;
}

static void as_we_are(int on) { (void)on; }
void (*core_link_files)(int) = as_we_are;
int core_link_ready(const char *key_path)
{
    core_link_files(1);
    const int key = core_key_load(key_path);
    core_link_files(0);
    return key == 0 && ask("GET /api/voice", "", NULL) == 200; // 403: the key of a core from before the restart
}

static int leaving = -1; // the old program's connection: it closes once nothing is left of it
int core_link_replace(const char *build) { return ask("POST /api/leave", build, &leaving) == 200; }

static void wait_for_the_old_one(void)
{
    const int64_t start = tls_now_ms();
    char rest[256];
    ssize_t n;
    while ((n = recv(leaving, rest, sizeof rest, 0)) != 0 && tls_now_ms() - start < PROGRAM_END_MS)
        if (n < 0) usleep(20000);
    LOG("core link: the old background program %s after %d ms", n == 0 ? "left" : "has not left", (int)(tls_now_ms() - start));
    close(leaving);
    leaving = -1;
}

static int send_all(int fd, const unsigned char *p, size_t n)
{
    while (n > 0) {
        ssize_t sent = send(fd, p, n, MSG_NOSIGNAL);
        if (sent <= 0) return -1;
        p += sent, n -= (size_t)sent;
    }
    return 0;
}

// The file is compressed (zlib): the disc is the slow part of a cold start.
// 0 = sent whole, 1 = the PayLoader is closed, -1 = stopped halfway.
static int send_program(void)
{
    int file = open(program_file, O_RDONLY), rc = -1;
    if (file < 0) {
        LOG("core link: the background program is missing (%d)", errno);
        reading = 0;
        return -1;
    }
    LOG("core link: sending the background program");
    int fd = dial(PAYLOADER_PORT);
    if (fd < 0) {
        LOG("core link: the PayLoader does not answer (%d)", errno);
        rc = 1;
    } else {
        enum { PIECE = 256 * 1024 };
        unsigned char *buf = malloc(2 * PIECE);
        z_stream z = {0};
        int state = buf && inflateInit(&z) == Z_OK ? Z_OK : Z_MEM_ERROR;
        int64_t took = 0;
        size_t sent = 0;
        LOG("core link: the PayLoader listens");
        while (state == Z_OK) {
            const int64_t mark = tls_now_ms();
            const ssize_t n = read(file, buf, PIECE);
            took += tls_now_ms() - mark;
            if (n < PIECE) reading = 0; // the last one
            if (n <= 0) break; // cut short
            z.next_in = buf, z.avail_in = (uInt)n;
            do {
                z.next_out = buf + PIECE, z.avail_out = PIECE;
                state = inflate(&z, Z_NO_FLUSH);
                if (state != Z_OK && state != Z_STREAM_END && state != Z_BUF_ERROR) break;
                if (state == Z_BUF_ERROR) state = Z_OK;
                if (send_all(fd, buf + PIECE, PIECE - z.avail_out) != 0) {
                    LOG("core link: sending stopped (%d)", errno);
                    state = Z_ERRNO;
                }
                // Each megabyte: if the console stops the app here, the log says how far it was.
                if ((sent + PIECE - z.avail_out) >> 20 != sent >> 20) LOG("core link: %zu MB sent", (sent + PIECE - z.avail_out) >> 20);
                sent += PIECE - z.avail_out;
            } while (state == Z_OK && z.avail_out == 0);
        }
        inflateEnd(&z);
        free(buf);
        LOG("core link: program read in %d ms, the rest of the wait is the PayLoader's", (int)took);
        shutdown(fd, SHUT_WR);
        rc = state == Z_STREAM_END ? 0 : -1;
    }
    reading = 0;
    if (fd >= 0) close(fd);
    close(file);
    return rc;
}

static void *link_thread(void *unused)
{
    (void)unused;
    if (leaving >= 0) wait_for_the_old_one();
    const int64_t start = tls_now_ms();
    if (send_program() == 0) {
        LOG("core link: program sent in %d ms", (int)(tls_now_ms() - start));
        // Sent only once: if it is late, it is still the one that comes; two would fight over the ports.
        while (tls_now_ms() - start < PROGRAM_START_MS) {
            if (core_link_ready(key_file)) {
                LOG("core link: the background program answers after %d ms", (int)(tls_now_ms() - start));
                return NULL;
            }
            usleep(20000);
        }
        LOG("core link: the background program does not answer");
    }
    LOG("core link: starting one in the app; calls do not go on in games");
    own();
    return NULL;
}

void core_link_start(const char *key_path, const char *program, void (*own_core)(void))
{
    key_file = key_path;
    program_file = program;
    own = own_core;
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 1024 * 1024); // own_core starts TLS
    reading = 1;
    if (pthread_create(&t, &attr, link_thread, NULL) != 0) reading = 0, own();
    pthread_attr_destroy(&attr);
}
