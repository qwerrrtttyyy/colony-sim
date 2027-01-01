#pragma once
// 仅用于无 SDL2 开发库环境下的 -fsyntax-only 编译校验
#include <cstdint>
#include <cstddef>
typedef uint8_t Uint8; typedef uint32_t Uint32; typedef uint64_t Uint64;
typedef int32_t Sint32;
struct SDL_Color { Uint8 r, g, b, a; };
struct SDL_Rect { int x, y, w, h; };
struct SDL_Surface { void* pixels; int pitch, w, h; };
struct SDL_Window; struct SDL_Renderer; struct SDL_Texture;
typedef enum { SDL_INIT_VIDEO = 0x20, SDL_INIT_EVENTS = 0x4000 } SDL_InitFlags;
enum { SDL_WINDOW_HIDDEN = 8, SDL_WINDOW_RESIZABLE = 32, SDL_WINDOW_ALLOW_HIGHDPI = 512,
       SDL_WINDOWPOS_CENTERED = 0x2FFF0000 };
enum { SDL_RENDERER_ACCELERATED = 2, SDL_RENDERER_PRESENTVSYNC = 4, SDL_RENDERER_SOFTWARE = 1 };
enum { SDL_BLENDMODE_NONE = 0, SDL_BLENDMODE_BLEND = 1, SDL_BLENDMODE_ADD = 2 };
enum { SDL_TEXTUREACCESS_TARGET = 2 };
enum { SDL_PIXELFORMAT_RGBA32 = 1 };
enum { SDL_ScaleModeNearest = 0 };
typedef enum { SDL_FLIP_NONE = 0, SDL_FLIP_HORIZONTAL = 1 } SDL_RendererFlip;
enum { SDL_BUTTON_LEFT = 1, SDL_BUTTON_MIDDLE = 2 };
enum { SDL_QUIT = 0x100, SDL_KEYDOWN = 0x300, SDL_MOUSEWHEEL = 0x403,
       SDL_MOUSEBUTTONDOWN = 0x401, SDL_MOUSEBUTTONUP = 0x402, SDL_MOUSEMOTION = 0x400 };
typedef int SDL_Keycode;
enum { SDLK_SPACE = 32, SDLK_1 = 49, SDLK_2 = 50, SDLK_3 = 51,
       SDLK_PLUS = 43, SDLK_EQUALS = 61, SDLK_MINUS = 45,
       SDLK_F5 = 0x40000000 + 58, SDLK_F9 = 0x40000000 + 62,
       SDLK_n = 110, SDLK_h = 104, SDLK_F1 = 0x40000000 + 54,
       SDLK_F3 = 0x40000000 + 56, SDLK_f = 102, SDLK_F12 = 0x40000000 + 65,
       SDLK_ESCAPE = 27 };
enum { SDL_SCANCODE_W = 26, SDL_SCANCODE_A = 4, SDL_SCANCODE_S = 22, SDL_SCANCODE_D = 7,
       SDL_SCANCODE_UP = 82, SDL_SCANCODE_DOWN = 81, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_RIGHT = 79 };
struct SDL_Keysym { SDL_Keycode sym; };
struct SDL_KeyboardEvent { Uint32 type; SDL_Keysym keysym; };
struct SDL_MouseButtonEvent { Uint32 type; Uint8 button; Sint32 x, y; };
struct SDL_MouseWheelEvent { Uint32 type; Sint32 y; };
struct SDL_MouseMotionEvent { Uint32 type; Sint32 xrel, yrel; };
union SDL_Event {
    Uint32 type; SDL_KeyboardEvent key; SDL_MouseButtonEvent button;
    SDL_MouseWheelEvent wheel; SDL_MouseMotionEvent motion;
    Uint8 padding[64];
};
inline int SDL_Init(Uint32) { return 0; }
inline void SDL_Quit() {}
inline const char* SDL_GetError() { return ""; }
inline SDL_Window* SDL_CreateWindow(const char*, int, int, int, int, Uint32) { return nullptr; }
inline SDL_Renderer* SDL_CreateRenderer(SDL_Window*, int, Uint32) { return nullptr; }
inline void SDL_DestroyRenderer(SDL_Renderer*) {}
inline void SDL_DestroyWindow(SDL_Window*) {}
inline void SDL_DestroyTexture(SDL_Texture*) {}
inline int SDL_SetRenderDrawBlendMode(SDL_Renderer*, int) { return 0; }
inline int SDL_SetRenderDrawColor(SDL_Renderer*, Uint8, Uint8, Uint8, Uint8) { return 0; }
inline int SDL_RenderClear(SDL_Renderer*) { return 0; }
inline int SDL_RenderFillRect(SDL_Renderer*, const SDL_Rect*) { return 0; }
inline int SDL_RenderDrawRect(SDL_Renderer*, const SDL_Rect*) { return 0; }
inline int SDL_RenderDrawPoint(SDL_Renderer*, int, int) { return 0; }
inline int SDL_RenderCopy(SDL_Renderer*, SDL_Texture*, const SDL_Rect*, const SDL_Rect*) { return 0; }
inline int SDL_RenderCopyEx(SDL_Renderer*, SDL_Texture*, const SDL_Rect*, const SDL_Rect*,
                            double, const void*, SDL_RendererFlip) { return 0; }
inline int SDL_SetRenderTarget(SDL_Renderer*, SDL_Texture*) { return 0; }
inline SDL_Texture* SDL_CreateTexture(SDL_Renderer*, Uint32, int, int, int) { return nullptr; }
inline SDL_Texture* SDL_CreateTextureFromSurface(SDL_Renderer*, SDL_Surface*) { return nullptr; }
inline int SDL_SetTextureBlendMode(SDL_Texture*, int) { return 0; }
inline int SDL_SetTextureAlphaMod(SDL_Texture*, Uint8) { return 0; }
inline int SDL_SetTextureColorMod(SDL_Texture*, Uint8, Uint8, Uint8) { return 0; }
inline int SDL_SetTextureScaleMode(SDL_Texture*, int) { return 0; }
inline int SDL_QueryTexture(SDL_Texture*, Uint32*, int*, int*, int*) { return 0; }
inline void SDL_RenderPresent(SDL_Renderer*) {}
inline SDL_Surface* SDL_CreateRGBSurfaceWithFormat(Uint32, int, int, int, Uint32) { return nullptr; }
inline void SDL_FreeSurface(SDL_Surface*) {}
inline int SDL_SaveBMP(SDL_Surface*, const char*) { return 0; }
inline int SDL_RenderReadPixels(SDL_Renderer*, const SDL_Rect*, Uint32, void*, int) { return 0; }
inline int SDL_GetRendererOutputSize(SDL_Renderer*, int*, int*) { return 0; }
inline Uint64 SDL_GetPerformanceCounter() { return 0; }
inline Uint64 SDL_GetPerformanceFrequency() { return 1; }
inline const Uint8* SDL_GetKeyboardState(int*) { return nullptr; }
inline int SDL_PollEvent(SDL_Event*) { return 0; }
inline int SDL_setenv(const char*, const char*, int) { return 0; }
