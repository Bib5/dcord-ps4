#include "zstream.h"

#include <stdlib.h>
#include <string.h>

// A busy account's READY inflates to a few MB; past this a broken or hostile peer is talking.
#define ZSTREAM_MAX (128u << 20)

#define ZSTREAM_LARGE (1u << 20)

static int grow(void **buf, size_t *cap, size_t need)
{
    if (need <= *cap)
        return 0;
    if (need > ZSTREAM_MAX)
        return -1;
    size_t c = *cap ? *cap : 65536;
    while (c < need)
        c += c < ZSTREAM_LARGE ? c : c / 4;
    void *p = realloc(*buf, c);
    if (!p)
        return -1;
    *buf = p;
    *cap = c;
    return 0;
}

#ifdef DCORD_PS4
int zstream_trims = 1; // 0 only in ps4/tests/big_account.cpp
#endif

int zstream_init(zstream *s)
{
    memset(s, 0, sizeof *s);
    return inflateInit(&s->z) == Z_OK ? 0 : -1;
}

int zstream_feed(zstream *s, const unsigned char *data, size_t len)
{
    if (grow((void **)&s->in, &s->in_cap, s->in_len + len) != 0)
        return -1;
    memcpy(s->in + s->in_len, data, len);
    s->in_len += len;
    if (s->in_len < 4 || memcmp(s->in + s->in_len - 4, "\x00\x00\xff\xff", 4) != 0)
        return 0;

    s->z.next_in = s->in;
    s->z.avail_in = (uInt)s->in_len;
    s->out_len = 0;
#ifdef DCORD_PS4
    json_trim_start(&s->trim);
    s->trim.whole = !zstream_trims;
    do {
        char part[8192];
        s->z.next_out = (Bytef *)part;
        s->z.avail_out = sizeof part;
        int r = inflate(&s->z, Z_SYNC_FLUSH);
        if (r != Z_OK && r != Z_BUF_ERROR)
            return -1;
        const size_t n = sizeof part - s->z.avail_out;
        if (grow((void **)&s->out, &s->out_cap, s->out_len + JSON_TRIM_ROOM(n) + 1) != 0)
            return -1;
        s->out_len += json_trim_feed(&s->trim, s->out + s->out_len, part, n);
    } while (s->z.avail_in > 0 || s->z.avail_out == 0);
#else
    do {
        if (grow((void **)&s->out, &s->out_cap, s->out_len + 65536) != 0)
            return -1;
        s->z.next_out = (Bytef *)s->out + s->out_len;
        s->z.avail_out = (uInt)(s->out_cap - s->out_len - 1);
        int r = inflate(&s->z, Z_SYNC_FLUSH);
        if (r != Z_OK && r != Z_BUF_ERROR)
            return -1;
        s->out_len = s->out_cap - 1 - s->z.avail_out;
    } while (s->z.avail_in > 0 || s->z.avail_out == 0);
#endif
    s->out[s->out_len] = 0;
    s->in_len = 0;
    if (s->in_cap > ZSTREAM_LARGE / 4) {
        free(s->in);
        s->in = NULL;
        s->in_cap = 0;
    }
    return 1;
}

void zstream_drop(zstream *s)
{
    if (s->out_cap <= ZSTREAM_LARGE)
        return;
    free(s->out);
    s->out = NULL;
    s->out_len = s->out_cap = 0;
}

void zstream_free(zstream *s)
{
    inflateEnd(&s->z);
    free(s->in);
    free(s->out);
    memset(s, 0, sizeof *s);
}
