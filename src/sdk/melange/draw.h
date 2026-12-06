#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "melange/render.h"
namespace melange::draw {
using Rgba = uint32_t;  // 0xAABBGGRR, as ImGui's IM_COL32
enum Flags : uint32_t {
    kDepthTest = 1,     // world only; default on
    kDepthWrite = 2,
    kAdditive = 4,
    kNoCull = 8,
    kScreenSize = 16,   // text/point size in pixels regardless of distance (world text)
};
constexpr uint32_t kDefaultWorld = kDepthTest;

// Called outside a stage callback, primitives are queued and drawn at that stage in the next main pass, then
// dropped unless `frames` > 1. Called inside a stage callback, they are drawn at that stage right after the
// callback returns. Main thread only.
void Line(const float a[3], const float b[3], Rgba c, float widthPx = 2.f, uint32_t flags = kDefaultWorld, int frames = 1);
void Box(const float mn[3], const float mx[3], Rgba c, float widthPx = 2.f, uint32_t flags = kDefaultWorld, int frames = 1);
void Sphere(const float center[3], float radius, Rgba c, float widthPx = 2.f, uint32_t flags = kDefaultWorld, int frames = 1);
void Axes(const float origin[3], float length, float widthPx = 2.f, uint32_t flags = kDefaultWorld, int frames = 1);
void Quad(const float p[4][3], Rgba c, uint32_t flags = kDefaultWorld, int frames = 1);  // filled
void Text(const float anchor[3], const char* utf8, Rgba c, float sizePx = 16.f,
          uint32_t flags = kDefaultWorld | kScreenSize, int frames = 1);  // screen-aligned, centred above the anchor

struct Vertex { float pos[3]; Rgba color; float uv[2]; };
// model: float[16] glLoadMatrixf layout or nullptr; texture: a GL texture name (0 = untextured).
void Mesh(const Vertex* v, uint32_t nv, const uint16_t* idx, uint32_t ni, const float* model, unsigned texture,
          uint32_t flags = kDefaultWorld, int frames = 1);

// Textured world sprite. With a zero axis it is a round billboard facing the camera (2*halfW square, halfL unused).
// Otherwise it is a view-facing quad 2*halfW wide whose long side follows the screen projection of `axis`, from
// pos - axis*halfL (texture v = 0) to pos + axis*halfL (v = 1); u runs 0..1 across it. A stretched sprite never looks
// shorter than min(halfW, halfL) on screen, so one flying straight at the camera does not collapse to a sliver.
enum class SpriteBlend : uint8_t {
    Alpha,          // straight alpha: SRC_ALPHA, ONE_MINUS_SRC_ALPHA
    Premultiplied,  // ONE, ONE_MINUS_SRC_ALPHA; the tint is premultiplied by its own alpha
    Additive,       // SRC_ALPHA, ONE
};
struct Sprite {
    float pos[3];
    float halfW, halfL;
    float axis[3];     // world space, any length (normalised); zero = billboard
    Rgba color;        // tint, multiplied with the texture
    unsigned texture;  // GL texture name, e.g. from LoadTexture (0 = untextured)
    SpriteBlend blend;
};
constexpr uint32_t kMaxSpritesPerStage = 65536;  // all callers together, per stage and frame
// Only inside a World or WorldLate draw callback: drawn at that stage right after its other primitives, depth-tested
// without depth writes or culling, sorted back to front by view depth (ties keep submission order). False (dropped)
// outside such a callback or past kMaxSpritesPerStage. Non-finite values or halfW <= 0 are skipped and return true.
bool DrawSprite(const Sprite& s);
// The stage whose draw callbacks are running now (World, WorldLate, Hud or Screen), or Stage::Count outside them.
render::Stage CurrentStage();
// Increments once per main pass in which any draw stage ran; a per-frame key for callers' own budgets.
uint64_t FrameSerial();

// HUD: window pixels, origin top-left; drawn at Stage::Hud (above the engine HUD). Called inside a Screen draw callback
// they draw at Stage::Screen instead.
void HudLine(float x0, float y0, float x1, float y1, Rgba c, float widthPx = 1.f, int frames = 1);
void HudRect(float x0, float y0, float x1, float y1, Rgba c, bool filled, float widthPx = 1.f, int frames = 1);
void HudText(float x, float y, const char* utf8, Rgba c, float sizePx = 16.f, int frames = 1);
void HudImage(float x0, float y0, float x1, float y1, unsigned texture, Rgba tint = 0xffffffff, int frames = 1);

// ---- Melange 0.18 batched HUD geometry: a triangle list (3 vertices per triangle, window pixels, per-vertex colour)
// drawn untextured with one glDrawArrays, in call order with the other HUD primitives, at the same stage and inside the
// same clip stack as them. The vertex count is cut down to a multiple of 3. wum.draw.hudPolyline, hudSegments, hudRects
// and hudTris expand their shapes into this.
struct BatchVertex {
    float x, y;
    Rgba c;
};
// The list is shared, not copied: a caller that draws the same geometry every frame keeps it and passes it again.
void HudBatch(std::shared_ptr<const std::vector<BatchVertex>> tris, int frames = 1);

// ---- Melange 0.12 HUD additions (same stages and queueing as the HUD calls above).
// Only the texture rectangle (u0, v0)-(u1, v1) of `texture`.
void HudImageUV(float x0, float y0, float x1, float y1, unsigned texture, float u0, float v0, float u1, float v1,
                Rgba tint = 0xffffffff, int frames = 1);
// Nine-slice: l, t, r, b are insets in texture pixels of the source rectangle `uv`; corners are drawn at scale * inset
// (shrunk evenly when the rectangle is smaller than two corners), edges and centre stretched. Needs a LoadTexture[Ex]
// texture (its size is known); others are dropped.
struct NineOptions {
    float scale = 1.f;
    float uv[4] = {0.f, 0.f, 1.f, 1.f};
    Rgba tint = 0xffffffff;
};
void HudNine(float x0, float y0, float x1, float y1, unsigned texture, float l, float t, float r, float b,
             const NineOptions& o = {}, int frames = 1);

// Text with a mod font (LoadFont) or, with font 0, the bitmap font of HudText. UTF-8; a glyph the font lacks draws as
// '?'; kerning from the font's metrics. (x, y) is the anchor of the first line's top: its left end, centre or right end
// by `align`. maxWidth > 0 cuts each longer line to fit, ending it with an ellipsis when `ellipsis` is set.
enum class Align : uint8_t { Left, Center, Right };
struct TextOptions {
    int font = 0;
    bool shadow = false;
    Rgba shadowColor = 0xff000000;
    float shadowDx = 2.f, shadowDy = 2.f;
    Align align = Align::Left;
    float maxWidth = 0.f;
    bool ellipsis = true;
};
void HudTextEx(float x, float y, const char* utf8, Rgba c, float sizePx, const TextOptions& o, int frames = 1);
struct TextExtent {
    float w, h;
};
// The size HudTextEx draws `utf8` at (no maxWidth): the widest line by lines * line height. Main thread.
TextExtent MeasureText(const char* utf8, float sizePx, int font = 0);

// A mod font: an atlas PNG (at most 2048x2048, loaded without mips) and its holo-font-1 metrics (JSON text). Returns a
// font id > 0, or 0 with a reason in *why. Main thread.
int LoadFont(const wchar_t* atlasPng, const char* metricsJson, size_t metricsLen, std::string* why);
void FreeFont(int font);

// Scissor for the following HUD primitives of the running Hud or Screen draw callback: intersects with the clip
// already open, nests 4 deep. False (nothing clipped) outside such a callback or past depth 4; HudClipEnd still pairs
// with it. Clips left open end when the callback returns.
bool HudClip(float x0, float y0, float x1, float y1);
void HudClipEnd();

// An opaque video frame: the RGB of (u0, v0)-(u1, v1) of `texture` with its alpha ignored, at opacity `alpha`.
void HudVideo(float x0, float y0, float x1, float y1, unsigned texture, float u0, float v0, float u1, float v1,
              float alpha = 1.f, int frames = 1);

// A PNG loaded into a GL texture (RGBA8, trilinear with a full mip chain, clamp). 0 on failure. Mips average in
// premultiplied space, unless every pixel already has r, g, b <= a (a premultiplied PNG), which averages as stored.
unsigned LoadTexture(const wchar_t* pngPath);
// The same from RGBA8 pixels in memory (top row first), w*h*4 bytes (Melange 0.18). 0 on failure.
unsigned CreateTexture(const uint8_t* rgba, int w, int h);
void FreeTexture(unsigned texture);

// A PNG for shaders (shaders::SetOwnTexture): mips average every channel as stored, since alpha is data here.
// layers > 0: the PNG is a vertical strip of that many equal tiles (layer 0 at the top), loaded as a
// GL_TEXTURE_2D_ARRAY; needs GL 3.0 or EXT_texture_array. Linear: trilinear with a full mip chain per layer (the
// anisotropy is set where it is bound). Nearest: GL_NEAREST, base level only, for data textures. 0 on failure, with
// a reason in *why.
struct TextureOptions {
    bool repeat = false;   // GL_REPEAT, else GL_CLAMP_TO_EDGE
    bool nearest = false;
    int layers = 0;        // 0 = an ordinary GL_TEXTURE_2D
    bool mips = true;      // false: base level only, linear (HUD atlases, Melange 0.12)
};
unsigned LoadTextureEx(const wchar_t* pngPath, const TextureOptions& o, const char** why = nullptr);
struct TextureInfo {
    unsigned target;       // GL_TEXTURE_2D or GL_TEXTURE_2D_ARRAY
    int width, height, layers;
    bool nearest;
};
bool GetTextureInfo(unsigned texture, TextureInfo* out);  // false for a name LoadTexture[Ex] did not return

// Per-frame drawing: `fn` runs at `stage` every main pass; draw calls inside it are immediate.
using DrawFn = void (*)(render::Stage stage, void* user);
int AddDrawCallback(render::Stage stage, DrawFn fn, void* user, int order = 0);  // World, WorldLate, Hud, Screen
void RemoveDrawCallback(int handle);

struct Stats { uint32_t primitives, vertices, callbacks; double cpuMs, gpuMs; };
Stats GetStats();
}
