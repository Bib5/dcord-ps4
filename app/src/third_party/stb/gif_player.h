// A GIF one frame at a time, on stb_image's decoder (stbi_load_gif_from_memory keeps every frame).
// Not part of stb; same licence as stb_image.h.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct gif_player gif_player;
gif_player *gif_player_new(const unsigned char *data, int size); // the data has to stay
const unsigned char *gif_player_next(gif_player *p, int *ms);    // RGBA; the first again after the last; NULL when broken
void gif_player_free(gif_player *p);
#ifdef __cplusplus
}
#endif
