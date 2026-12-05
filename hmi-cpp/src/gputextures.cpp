#include "gputextures.hpp"

#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace ksphmi::gpu {
namespace {

#if defined(_WIN32)
#define KSPHMI_GLAPI __stdcall
#else
#define KSPHMI_GLAPI
#endif
using GetErrorFn = unsigned(KSPHMI_GLAPI*)();
using FramebufferTextureFn = void(KSPHMI_GLAPI*)(unsigned, unsigned, unsigned, unsigned, int);
constexpr unsigned GL_FRAMEBUFFER_ = 0x8D40, GL_COLOR_ATTACHMENT0_ = 0x8CE0, GL_TEXTURE_2D_ = 0x0DE1;

struct Gl {
    bool gl = false;
    GetErrorFn get_error = nullptr;
    FramebufferTextureFn attach = nullptr;
};
struct Entry {
    SDL_Renderer* renderer = nullptr;
    size_t bytes = 0;
    bool target = false;
};

std::mutex mutex;  // textures are made on the frame thread; the lock only guards the counters
std::map<SDL_Texture*, Entry> live;
std::map<SDL_Renderer*, Gl> gls;
std::set<std::pair<int, int>> target_sizes;
Stats totals;
int fail_w = 0, fail_h = 0, fail_count = 0;

Gl& gl_of(SDL_Renderer* renderer) {
    auto found = gls.find(renderer);
    if (found != gls.end()) return found->second;
    Gl g;
    SDL_RendererInfo info{};
    if (SDL_GetRendererInfo(renderer, &info) == 0 && info.name && std::strncmp(info.name, "opengl", 6) == 0) {
        g.gl = true;
        g.get_error = reinterpret_cast<GetErrorFn>(SDL_GL_GetProcAddress("glGetError"));
        // SDL's "opengl" renderer attaches with the EXT entry point, "opengles2" with the core one.
        g.attach = reinterpret_cast<FramebufferTextureFn>(SDL_GL_GetProcAddress("glFramebufferTexture2DEXT"));
        if (!g.attach) g.attach = reinterpret_cast<FramebufferTextureFn>(SDL_GL_GetProcAddress("glFramebufferTexture2D"));
    }
    if (!g.gl) {  // software renderers (art, off-screen) come and go: their addresses get reused
        static Gl none;
        none = Gl{};
        return none;
    }
    return gls.emplace(renderer, g).first->second;
}

/// Pending GL errors before a creation belong to earlier draws: drop them (a GL context keeps a few flags).
void clear_errors(const Gl& g) {
    if (!g.get_error) return;
    for (int i = 0; i < 8 && g.get_error() != 0; ++i) {
    }
}

SDL_Texture* finish(SDL_Renderer* renderer, SDL_Texture* texture, int w, int h, bool target, const Gl& g) {
    if (fail_count > 0 && w == fail_w && h == fail_h) {
        --fail_count;
        if (texture) SDL_DestroyTexture(texture);
        texture = nullptr;
        SDL_SetError("injected texture allocation failure");
    }
    if (texture && g.get_error) {
        if (const unsigned error = g.get_error()) {
            clear_errors(g);
            SDL_DestroyTexture(texture);
            texture = nullptr;
            SDL_SetError("GPU could not allocate a %dx%d texture (GL error 0x%04x)", w, h, error);
        }
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (!texture) {
        ++totals.failed;
        return nullptr;
    }
    Entry e{renderer, size_t(w) * size_t(h) * 4, target};
    live[texture] = e;
    ++totals.created;
    ++totals.textures;
    totals.bytes += e.bytes;
    if (totals.bytes > totals.peak_bytes) totals.peak_bytes = totals.bytes;
    if (target) target_sizes.insert({w, h});
    return texture;
}

}  // namespace

SDL_Texture* create(SDL_Renderer* renderer, uint32_t format, int access, int w, int h) {
    if (!renderer) return nullptr;
    const Gl g = gl_of(renderer);
    clear_errors(g);
    SDL_Texture* t = SDL_CreateTexture(renderer, format, access, w, h);
    return finish(renderer, t, w, h, access == SDL_TEXTUREACCESS_TARGET, g);
}

SDL_Texture* from_surface(SDL_Renderer* renderer, SDL_Surface* surface) {
    if (!renderer || !surface) return nullptr;
    const Gl g = gl_of(renderer);
    clear_errors(g);
    SDL_Texture* t = SDL_CreateTextureFromSurface(renderer, surface);
    return finish(renderer, t, surface->w, surface->h, false, g);
}

void destroy(SDL_Texture* texture) {
    if (!texture) return;
    Entry e;
    bool known = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto found = live.find(texture);
        if (found != live.end()) {
            e = found->second, known = true;
            live.erase(found);
            --totals.textures;
            totals.bytes -= e.bytes;
        }
    }
    if (known && e.target) {
        const Gl g = gl_of(e.renderer);
        if (g.gl && g.attach) {
            // Bind the texture's framebuffer (SDL attaches it there), detach it, and go back to the previous target
            // with its clip: without this the framebuffer keeps the deleted texture's storage alive.
            SDL_Renderer* r = e.renderer;
            SDL_Texture* previous = SDL_GetRenderTarget(r);
            if (previous == texture) previous = nullptr;
            SDL_Rect clip{};
            const bool clipped = SDL_RenderIsClipEnabled(r) == SDL_TRUE;
            SDL_RenderGetClipRect(r, &clip);
            SDL_RenderFlush(r);
            if (SDL_SetRenderTarget(r, texture) == 0) g.attach(GL_FRAMEBUFFER_, GL_COLOR_ATTACHMENT0_, GL_TEXTURE_2D_, 0, 0);
            SDL_SetRenderTarget(r, previous);
            SDL_RenderSetClipRect(r, clipped ? &clip : nullptr);
        }
    }
    SDL_DestroyTexture(texture);
}

void forget(SDL_Renderer* renderer) {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto it = live.begin(); it != live.end();) {
        if (it->second.renderer == renderer) {
            --totals.textures;
            totals.bytes -= it->second.bytes;
            it = live.erase(it);
        } else {
            ++it;
        }
    }
    gls.erase(renderer);
}

Stats stats() {
    std::lock_guard<std::mutex> lock(mutex);
    Stats s = totals;
    s.target_sizes = int(target_sizes.size());
    return s;
}

void fail_next(int w, int h, int count) {
    std::lock_guard<std::mutex> lock(mutex);
    fail_w = w, fail_h = h, fail_count = count;
}

}  // namespace ksphmi::gpu
