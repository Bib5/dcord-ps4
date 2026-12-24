// SPDX-License-Identifier: AGPL-3.0-or-later
// The trusted roots, found by name (tls_roots_for) instead of all read at the start: for every certificate
// the verdict is the one it had, and a stranger is refused. With host names: a live check over the network.
#include "../../src/tls.c"

#include <assert.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <stdio.h>

void log_printf(const char *f, ...) { (void)f; }
static double ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}
static uint32_t verdict(mbedtls_x509_crt *chain, mbedtls_x509_crt *all)
{
    uint32_t flags = 0;
    if (all) mbedtls_x509_crt_verify(chain, all, NULL, NULL, &flags, NULL, NULL);
    else mbedtls_x509_crt_verify_with_ca_cb(chain, tls_roots_for, NULL, &mbedtls_x509_crt_profile_default, NULL, &flags, NULL, NULL);
    return flags;
}

// A certificate that signs itself, under any name.
static int stranger(mbedtls_x509_crt *out, const char *name)
{
    mbedtls_pk_context key;
    mbedtls_x509write_cert w;
    unsigned char der[2048], serial[] = {1};
    mbedtls_pk_init(&key), mbedtls_x509write_crt_init(&w);
    assert(mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0);
    assert(mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), tls_random, NULL) == 0);
    mbedtls_x509write_crt_set_subject_key(&w, &key), mbedtls_x509write_crt_set_issuer_key(&w, &key);
    assert(mbedtls_x509write_crt_set_subject_name(&w, name) == 0 && mbedtls_x509write_crt_set_issuer_name(&w, name) == 0);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    assert(mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof serial) == 0 && mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20450101000000") == 0);
    assert(mbedtls_x509write_crt_set_basic_constraints(&w, 1, -1) == 0);
    const int n = mbedtls_x509write_crt_der(&w, der, sizeof der, tls_random, NULL);
    assert(n > 0);
    mbedtls_x509_crt_init(out);
    const int rc = mbedtls_x509_crt_parse_der(out, der + sizeof der - n, (size_t)n);
    mbedtls_x509write_crt_free(&w), mbedtls_pk_free(&key);
    return rc;
}

int main(int argc, char **argv)
{
    const double t0 = ms();
    assert(tls_global_init() == 0);
    const double t1 = ms();
    if (argc > 1) { // hosts: each must be trusted, those after "!" refused
        int wanted = 0, wrong = 0;
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "!") == 0) {
                wanted = 1;
                continue;
            }
            tls_conn c;
            const double from = ms();
            const int refused = tls_connect(&c, argv[i], "443") != 0;
            printf("%s %-30s %s in %.0f ms\n", refused == wanted ? "OK  " : "FAIL", argv[i], refused ? "refused" : "trusted", ms() - from);
            wrong += refused != wanted;
            if (!refused) tls_close(&c);
        }
        return wrong;
    }
    // As before: all of them in one list.
    mbedtls_x509_crt all;
    mbedtls_x509_crt_init(&all);
    const double t2 = ms();
    for (size_t i = 0; i < roots_count; i++) assert(mbedtls_x509_crt_parse_der(&all, roots[i].der, roots[i].size) == 0);
    const double t3 = ms();
    unsigned trusted = 0;
    for (size_t i = 0; i < roots_count; i++) {
        mbedtls_x509_crt one;
        mbedtls_x509_crt_init(&one);
        assert(mbedtls_x509_crt_parse_der(&one, roots[i].der, roots[i].size) == 0);
        assert(one.subject_raw.len == roots[i].subject_size && memcmp(one.subject_raw.p, roots[i].subject, roots[i].subject_size) == 0);
        const uint32_t before = verdict(&one, &all), now = verdict(&one, NULL);
        assert(before == now);
        trusted += now == 0;
        mbedtls_x509_crt_free(&one);
    }
    assert(trusted > roots_count * 9 / 10);

    mbedtls_x509_crt fake;
    assert(stranger(&fake, "CN=discord.com") == 0);
    assert(verdict(&fake, &all) == MBEDTLS_X509_BADCERT_NOT_TRUSTED && verdict(&fake, NULL) == MBEDTLS_X509_BADCERT_NOT_TRUSTED);
    mbedtls_x509_crt_free(&fake);
    // One that calls itself like a real root: found by that name, then refused, as it is not that root.
    char name[512];
    unsigned named = 0;
    for (mbedtls_x509_crt *r = &all; r; r = r->next) {
        if (mbedtls_x509_dn_gets(name, sizeof name, &r->subject) <= 0 || strchr(name, '\\') || strchr(name, '#')) continue;
        if (stranger(&fake, name) == 0) {
            mbedtls_x509_crt *found = NULL;
            assert(tls_roots_for(NULL, &fake, &found) == 0);
            named += found != NULL;
            if (found) mbedtls_x509_crt_free(found), mbedtls_free(found);
            assert(verdict(&fake, NULL) & MBEDTLS_X509_BADCERT_NOT_TRUSTED);
        }
        mbedtls_x509_crt_free(&fake);
    }
    assert(named > 10);
    mbedtls_x509_crt_free(&all);
    printf("roots_test: ok, %u of %zu trusted, each as before; %u false ones with a real name refused; start %.2f ms, with all of them read %.2f ms\n", trusted, roots_count, named,
           t1 - t0, t1 - t0 + t3 - t2);
    return 0;
}
