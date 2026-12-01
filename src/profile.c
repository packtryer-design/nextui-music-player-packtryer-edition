#include "profile.h"

#include <stdint.h>

#include "ui_theme.h"

// The frame of the art: a border, and a glow of two bands inside it. Each band
// is FRAME_BAND_PX wide and has a strength out of 255.
#define FRAME_BAND_PX 3
#define FRAME_BANDS 3
static const int frame_band_strength[FRAME_BANDS] = {255, 115, 51};

// The art reaches 80 percent at its strongest, thus the frame takes 1.25 of the
// fade of the art to reach full strength there.
#define FRAME_FADE_GAIN 1.25f

void Profile_frameCoverArt(SDL_Surface* surface, SDL_Rect area) {
    if (!surface || !surface->pixels || surface->format->format != SDL_PIXELFORMAT_ARGB8888) {
        return;
    }
    SDL_Rect bounds = {0, 0, surface->w, surface->h};
    SDL_Rect box;
    if (!SDL_IntersectRect(&area, &bounds, &box)) return;

    // The selected color of the page is COLOR_MAIN, the highlight of the system
    const SDL_Color color = Theme_getColor(THEME_ROLE_PAGE_BACKGROUND, true);
    const int band = FRAME_BAND_PX * FRAME_BANDS;
    const int right = box.x + box.w;
    const int bottom = box.y + box.h;
    for (int y = box.y; y < bottom; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)surface->pixels + y * surface->pitch);
        int dy = y - box.y < bottom - 1 - y ? y - box.y : bottom - 1 - y;
        for (int x = box.x; x < right; x++) {
            int dx = x - box.x < right - 1 - x ? x - box.x : right - 1 - x;
            int d = dx < dy ? dx : dy;
            if (d >= band) {
                // The middle takes no frame: go on at the band of the right edge
                x = right - band - 1;
                continue;
            }

            uint32_t pixel = row[x];
            float art_alpha = ((pixel >> 24) & 0xFF) / 255.0f;
            float fade = art_alpha * FRAME_FADE_GAIN;
            if (fade > 1.0f) fade = 1.0f;
            float frame_alpha = fade * frame_band_strength[d / FRAME_BAND_PX] / 255.0f;
            if (frame_alpha <= 0.0f) continue;

            // The frame over the art
            float under = art_alpha * (1.0f - frame_alpha);
            float alpha = frame_alpha + under;
            uint8_t r = (uint8_t)((color.r * frame_alpha + ((pixel >> 16) & 0xFF) * under) / alpha + 0.5f);
            uint8_t g = (uint8_t)((color.g * frame_alpha + ((pixel >> 8) & 0xFF) * under) / alpha + 0.5f);
            uint8_t b = (uint8_t)((color.b * frame_alpha + (pixel & 0xFF) * under) / alpha + 0.5f);
            uint8_t a = (uint8_t)(alpha * 255.0f + 0.5f);
            row[x] = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
}
