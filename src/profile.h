#ifndef __PROFILE_H__
#define __PROFILE_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <SDL2/SDL.h>

// The look that the colors of the system give the player beyond the theme
// roles. Each color comes from the theme of NextUI, thus a change of the colors
// of the system changes it too.

// Draws a frame in the main color of the theme (color1) on the edge of `area`
// of the art: a border, and a glow of two weaker bands inside it. `surface` is
// ARGB8888 and locked, and its alpha is the fade of the art: the frame takes the
// same fade, thus it shows where the art shows. Allocates nothing.
// Call after Theme_init().
void Profile_frameCoverArt(SDL_Surface* surface, SDL_Rect area);

#ifdef __cplusplus
}
#endif

#endif
