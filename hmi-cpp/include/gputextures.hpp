// Every SDL texture the HMI keeps goes through these calls: they count textures and bytes (the perf line's
// "textures N, MB M"), catch a texture the GPU could not back and release render targets fully.
//
// Two lessons from the Pi (2026-12-04, SDL 2.32 "opengl" renderer on Mesa v3d):
// - SDL's GL renderers keep one framebuffer object per render-target size and never detach the texture from it.
//   glDeleteTextures detaches only from the bound framebuffer, so a destroyed target texture stays alive (and its
//   GPU buffer allocated) as long as no other target of the same size is drawn into. A target whose size changes
//   with the camera (MAP VIEW's sphere caches) pinned one dead texture per size: 4 GB in 50 minutes, then
//   "Failed to allocate device memory for BO". destroy() detaches a GL target first.
// - When Mesa cannot allocate the buffer, SDL still returns a texture (its GL error checks only run with a debug
//   context): drawing it does nothing and the previous screen stays visible. create()/from_surface() read
//   glGetError and return nullptr instead.
#pragma once

#include <SDL.h>

#include <cstddef>
#include <cstdint>

namespace ksphmi::gpu {

/// Live textures of every renderer (temporary software ones included; they are freed within a frame).
struct Stats {
    int textures = 0;
    size_t bytes = 0;         ///< 4 bytes per pixel, as the GPU stores them
    size_t peak_bytes = 0;    ///< highest `bytes` since start
    int target_sizes = 0;     ///< distinct render-target sizes made (SDL's GL renderers keep one FBO for each)
    long created = 0;
    long failed = 0;          ///< creations refused by SDL or by the GPU (GL error after the upload)
};

/// SDL_CreateTexture, counted; nullptr (with SDL_GetError set) when the GPU could not allocate it.
SDL_Texture* create(SDL_Renderer* renderer, uint32_t format, int access, int w, int h);
/// SDL_CreateTextureFromSurface, counted and checked the same way.
SDL_Texture* from_surface(SDL_Renderer* renderer, SDL_Surface* surface);
/// SDL_DestroyTexture (nullptr is fine). A GL render target is detached from SDL's framebuffer first.
void destroy(SDL_Texture* texture);
/// Forget the textures of a renderer about to be destroyed (SDL frees them with it).
void forget(SDL_Renderer* renderer);
Stats stats();
/// Test hook: the next `count` creations of exactly w x h fail as a GPU allocation failure would.
void fail_next(int w, int h, int count);

}  // namespace ksphmi::gpu
