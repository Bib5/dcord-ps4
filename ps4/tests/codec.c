// SPDX-License-Identifier: AGPL-3.0-or-later
// The voice codec as the call uses it: how much of the noise it adds can be heard, and that a mono voice decoded
// once is the same as decoded in stereo. Usage: codec_test speech48.pcm talk.ogg
#include "voice_audio.h"

#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What the engine asks of the rest of the program: nothing here.
void log_printf(const char *fmt, ...) { (void)fmt; }
void voice_set_system_mute(int muted) { (void)muted; }
void voice_console_unmuted(int32_t user) { (void)user; }
unsigned voice_call_id(void) { return 0; }
void notify_call_audio(const char *text) { (void)text; }
int overlay_reload(void) { return -1; }
const char *overlay_state(void) { return "off"; }

#define W 2048
static void fft(double *re, double *im)
{
    for (int i = 1, j = 0; i < W; i++) {
        int b = W >> 1;
        for (; j & b; b >>= 1) j ^= b;
        j ^= b;
        if (i < j) {
            const double r = re[i], m = im[i];
            re[i] = re[j], im[i] = im[j], re[j] = r, im[j] = m;
        }
    }
    for (int l = 2; l <= W; l <<= 1)
        for (int i = 0; i < W; i += l)
            for (int k = 0; k < l / 2; k++) {
                const double a = -2 * M_PI * k / l, c = cos(a), s = sin(a);
                double *r = re + i + k, *m = im + i + k;
                const double x = r[l / 2] * c - m[l / 2] * s, y = r[l / 2] * s + m[l / 2] * c;
                r[l / 2] = r[0] - x, m[l / 2] = m[0] - y, r[0] += x, m[0] += y;
            }
}
// The energy in each critical band of the ear, up to 7.5 kHz.
static void bands(const double *x, double e[25])
{
    static double re[W], im[W];
    for (int i = 0; i < W; i++) re[i] = x[i] * (0.5 - 0.5 * cos(2 * M_PI * i / W)), im[i] = 0;
    fft(re, im);
    memset(e, 0, 25 * sizeof *e);
    for (int k = 1; k < W / 2; k++) {
        const double f = k * 48000.0 / W;
        if (f < 7500) e[(int)(13 * atan(0.00076 * f) + 3.5 * atan(pow(f / 7500, 2)))] += re[k] * re[k] + im[k] * im[k];
    }
}
// Against the threshold under which the voice itself hides a noise (it spreads 10 dB a band upwards, 25 downwards):
// how far the noise is under it on average, in dB, and the share of the bands in which it is over it.
static void heard(const int16_t *was, const int16_t *is, long n, double *under, double *over)
{
    long all = 0, loud = 0;
    double sum = 0;
    for (long at = 0; at + W < n; at += W / 2) {
        static double x[W], y[W];
        double ex[25], en[25], energy = 0;
        for (int i = 0; i < W; i++) x[i] = was[at + i], y[i] = is[at + i] - x[i], energy += x[i] * x[i];
        if (energy / W < 200.0 * 200.0) continue; // a pause
        bands(x, ex), bands(y, en);
        for (int b = 1; b < 21; b++) {
            double mask = 0;
            for (int k = 0; k < 21; k++) mask += ex[k] * pow(10, -(b > k ? 1.0 : 2.5) * abs(b - k));
            const double ratio = 10 * log10((en[b] + 1) / (mask * pow(10, -0.55) + 1));
            sum -= ratio, all++, loud += ratio > 0;
        }
    }
    assert(all > 1000);
    *under = sum / (double)all, *over = 100.0 * (double)loud / (double)all;
}

static void *file(const char *name, size_t *n)
{
    FILE *f = fopen(name, "rb");
    assert(f);
    fseek(f, 0, SEEK_END), *n = (size_t)ftell(f), rewind(f);
    void *all = malloc(*n);
    assert(fread(all, 1, *n, f) == *n);
    fclose(f);
    return all;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    size_t size;
    const int16_t *speech = file(argv[1], &size);
    const long frames = (long)(size / 2 / VAU_FRAME);
    int16_t *out = calloc((size_t)(frames + 1) * VAU_FRAME, 2), stereo[2 * VAU_FRAME], both[2 * VAU_FRAME];
    uint8_t packet[VAU_MAX_PKT];
    OpusEncoder *e = vau_encoder_new();
    vau_decoder d = {0};
    opus_int32 late;
    assert(e && opus_encoder_ctl(e, OPUS_GET_LOOKAHEAD(&late)) == OPUS_OK);
    size_t bytes = 0;
    for (long i = 0; i < frames; i++) {
        const int n = opus_encode(e, speech + i * VAU_FRAME, VAU_FRAME, packet, sizeof packet);
        assert(n > 0 && (packet[0] >> 3) >= 16); // the MDCT codec
        bytes += (size_t)n;
        assert(vau_decode(&d, packet, (size_t)n, stereo) == VAU_FRAME && d.channels == 1);
        for (int k = 0; k < VAU_FRAME; k++) out[i * VAU_FRAME + k] = stereo[2 * k];
    }
    double under, over;
    heard(speech, out + late, frames * VAU_FRAME - late, &under, &over);
    printf("     our voice: %.1f kbit/s, %.1f ms late; its noise is %.1f dB under what can be heard, over it in %.2f%% of the bands\n",
           (double)bytes * 8 / ((double)frames / 50) / 1000, late / 48.0, under, over);
    assert(under > 15 && over < 0.5);
    // The check can fail: much less room gives noise that is heard.
    opus_encoder_ctl(e, OPUS_SET_BITRATE(16000));
    for (long i = 0; i < frames; i++) {
        const int n = opus_encode(e, speech + i * VAU_FRAME, VAU_FRAME, packet, sizeof packet);
        vau_decode(&d, packet, (size_t)n, stereo);
        for (int k = 0; k < VAU_FRAME; k++) out[i * VAU_FRAME + k] = stereo[2 * k];
    }
    heard(speech, out + late, frames * VAU_FRAME - late, &under, &over);
    printf("     at 16 kbit/s, for comparison: %.1f dB under, over it in %.0f%%\n", under, over);
    assert(over > 10);

    // Packets like those of Discord's clients (ffmpeg's encoder, mono), decoded our way and in stereo.
    const uint8_t *ogg = file(argv[2], &size);
    OpusDecoder *whole = vau_decoder_new();
    int packets = 0, hybrid = 0;
    for (size_t at = 0; at + 27 < size;) {
        const int segments = ogg[at + 26];
        const uint8_t *lace = ogg + at + 27, *start = lace + segments, *end = start;
        for (int i = 0; i < segments; i++) {
            end += lace[i];
            if (lace[i] == 255) continue;
            if (memcmp(start, "Opus", 4) != 0) {
                assert(vau_decode(&d, start, (size_t)(end - start), stereo) == VAU_FRAME && opus_decode(whole, start, (opus_int32)(end - start), both, VAU_FRAME, 0) == VAU_FRAME);
                if (packets++ == 0) // the decoder still had our own voice in it: from here on both start alike
                    vau_decoder_free(&d), opus_decoder_ctl(whole, OPUS_RESET_STATE);
                else
                    assert(memcmp(stereo, both, sizeof both) == 0);
                hybrid += (start[0] >> 3) < 16;
            }
            start = end;
        }
        at = (size_t)(end - ogg);
    }
    printf("     %d packets of a Discord client (%d with both codecs): decoded once, bit for bit as in stereo\n", packets, hybrid);
    assert(packets > 300 && hybrid > 100);
    // Someone who sends stereo is heard in stereo.
    OpusEncoder *music = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, NULL);
    long apart = 0;
    for (int i = 0; i < 50; i++) {
        for (int k = 0; k < VAU_FRAME; k++) both[2 * k] = (int16_t)(8000 * sin((i * VAU_FRAME + k) * 0.05)), both[2 * k + 1] = (int16_t)(8000 * sin((i * VAU_FRAME + k) * 0.09));
        const int n = opus_encode(music, both, VAU_FRAME, packet, sizeof packet);
        assert(vau_decode(&d, packet, (size_t)n, stereo) == VAU_FRAME && d.channels == 2);
        for (int k = 0; k < VAU_FRAME; k++) apart += abs(stereo[2 * k] - stereo[2 * k + 1]);
    }
    assert(apart / (50 * VAU_FRAME) > 2000);
    puts("OK   codec_test");
    return 0;
}
