// SPDX-License-Identifier: AGPL-3.0-or-later
// Raw RGBA frames into an animated WebP without loss, for ps4/tests/lists.cpp; one frame makes a still one.
// make_webp in.rgba width height frames ms out.webp
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "src/webp/encode.h"
#include "src/webp/mux.h"

int main(int argc, char **argv)
{
    assert(argc == 7);
    const int w = atoi(argv[2]), h = atoi(argv[3]), frames = atoi(argv[4]), ms = atoi(argv[5]);
    const size_t size = (size_t)w * (size_t)h * 4;
    unsigned char *rgba = malloc(size);
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[6], "wb");
    assert(rgba && in && out);
    if (frames == 1) {
        unsigned char *still = NULL;
        assert(fread(rgba, 1, size, in) == size);
        const size_t n = WebPEncodeLosslessRGBA(rgba, w, h, w * 4, &still);
        return !(n > 0 && fwrite(still, 1, n, out) == n && fclose(out) == 0);
    }
    WebPAnimEncoderOptions options;
    WebPConfig config;
    assert(WebPAnimEncoderOptionsInit(&options) && WebPConfigInit(&config));
    config.lossless = 1, config.exact = 1;
    WebPAnimEncoder *enc = WebPAnimEncoderNew(w, h, &options);
    for (int i = 0; i < frames; i++) {
        WebPPicture p;
        assert(WebPPictureInit(&p));
        p.width = w, p.height = h, p.use_argb = 1;
        assert(fread(rgba, 1, size, in) == size && WebPPictureImportRGBA(&p, rgba, w * 4));
        assert(WebPAnimEncoderAdd(enc, &p, i * ms, &config));
        WebPPictureFree(&p);
    }
    WebPData data;
    assert(WebPAnimEncoderAdd(enc, NULL, frames * ms, NULL) && WebPAnimEncoderAssemble(enc, &data));
    return !(fwrite(data.bytes, 1, data.size, out) == data.size && fclose(out) == 0);
}
