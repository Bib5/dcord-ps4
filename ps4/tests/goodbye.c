// SPDX-License-Identifier: AGPL-3.0-or-later
// Closing a connection whose other side is gone: its socket never becomes writable again. Each
// goodbye used to wait 15 s, so "Log out" stayed on "Signing out" for half a minute.
#include "../../src/tls.c"
#include "../../src/ws.c"
#include <assert.h>
#include <fcntl.h>

void log_printf(const char *fmt, ...) { (void)fmt; }

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    assert(tls_global_init() == 0);
    int fds[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    static const char full[4096];
    while (write(fds[0], full, sizeof full) > 0) // nobody reads: no room for one more byte
        ;
    ws_conn ws = {0};
    ws.tls.wake_fd = -1;
    mbedtls_net_init(&ws.tls.net);
    ws.tls.net.fd = fds[0];
    mbedtls_ssl_init(&ws.tls.ssl);
    assert(mbedtls_ssl_setup(&ws.tls.ssl, &conf) == 0);
    mbedtls_ssl_set_hostname(&ws.tls.ssl, "example.com");
    mbedtls_ssl_set_bio(&ws.tls.ssl, &ws.tls, tls_bio_send, tls_bio_recv, NULL);
    const int64_t from = tls_now_ms();
    ws_close(&ws, 4000);
    const int took = (int)(tls_now_ms() - from);
    printf("goodbye_test: %s, %d ms\n", took < 1500 ? "ok" : "FAIL", took);
    return took < 1500 ? 0 : 1;
}
