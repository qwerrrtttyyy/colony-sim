#pragma once
#include <SDL.h>
struct TTF_Font;
inline int TTF_Init() { return 0; }
inline void TTF_Quit() {}
inline TTF_Font* TTF_OpenFont(const char*, int) { return nullptr; }
inline void TTF_CloseFont(TTF_Font*) {}
inline SDL_Surface* TTF_RenderUTF8_Blended(TTF_Font*, const char*, SDL_Color) { return nullptr; }
