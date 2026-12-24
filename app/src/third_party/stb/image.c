// stb_image implementation: JPEG, PNG and GIF from memory only.
// Vendored code, built as published (tools/build.sh adds -w for third_party).
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF // animated stickers (ps5-discord)
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 4096 // pictures come from other users: no 1 GB header claims (ps5-discord)
#include "stb_image.h"

// ---- a GIF one frame at a time (gif_player.h)
#include "gif_player.h"

struct gif_player {
    stbi__context in;
    stbi__gif gif;
    const unsigned char *data;
    int size, frames; // how many since the start
    unsigned char *past[2]; // the canvas one and two frames ago: a frame may ask to go back to it
};

static void gif_player_start(gif_player *p)
{
    STBI_FREE(p->gif.out), STBI_FREE(p->gif.history), STBI_FREE(p->gif.background);
    memset(&p->gif, 0, sizeof p->gif);
    stbi__start_mem(&p->in, p->data, p->size);
    p->frames = 0;
}

gif_player *gif_player_new(const unsigned char *data, int size)
{
    gif_player *p = (gif_player *)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->data = data, p->size = size;
    gif_player_start(p);
    return p;
}

void gif_player_free(gif_player *p)
{
    if (!p) return;
    STBI_FREE(p->gif.out), STBI_FREE(p->gif.history), STBI_FREE(p->gif.background);
    free(p->past[0]), free(p->past[1]);
    free(p);
}

const unsigned char *gif_player_next(gif_player *p, int *ms)
{
    for (int tries = 0; tries < 2; tries++) {
        int comp;
        const stbi_uc *u = stbi__gif_load_next(&p->in, &p->gif, &comp, 4, p->frames >= 2 ? p->past[1] : NULL);
        if (u && u != (const stbi_uc *)&p->in) {
            const size_t bytes = (size_t)p->gif.w * (size_t)p->gif.h * 4;
            unsigned char *oldest = p->past[1];
            if (!oldest && !(oldest = (unsigned char *)malloc(bytes))) return NULL;
            memcpy(oldest, u, bytes);
            p->past[1] = p->past[0], p->past[0] = oldest;
            p->frames++;
            *ms = p->gif.delay;
            return u;
        }
        if (p->frames == 0) return NULL; // not one frame came out of it
        gif_player_start(p); // the end, or it is cut short: again
    }
    return NULL;
}
