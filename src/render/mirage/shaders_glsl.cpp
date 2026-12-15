// Per-program GLSL replacement (experimental, [MirageShaders] GlslReplace=1): a mod file
// shaders\<File>.<Entry>.glsl replaces one Cg program. The Cg program still exists, so every engine handle, bind and
// parameter keeps working; Melange links its own GL program from the mod stage and the partner stage (the partner's
// Cg entry compiled to GLSL by Cg) and makes it current while the engine has the replaced program bound. Uniforms
// keep the Cg names: the values cgGL flushes to the ARB programs are mirrored and uploaded before each draw.
#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/config.h"
#include "core/events.h"
#include "core/log.h"
#include "core/mem.h"
#include "melange/draw.h"
#include "melange/jlog.h"
#include "melange/render.h"
#include "render/mirage/engine.h"
#include "render/mirage/glsl_inputs_logic.h"
#include "render/mirage/glsl_toggle_logic.h"
#include "render/mirage/hub.h"
#include "render/mirage/modfs.h"
#include "render/mirage/shaders_internal.h"
#include "render/mirage/shadertex_logic.h"
#include "render/mirage/textags.h"
#include "render/mirage/tints.h"
#include "render/mirage/textures.h"

namespace melange::mirage::shaders::glsl {
namespace src = shadersrc;
namespace {
using GLchar = char;
constexpr GLenum kFragmentShader = 0x8B30, kVertexShader = 0x8B31, kCompileStatus = 0x8B81, kLinkStatus = 0x8B82,
                 kInfoLogLength = 0x8B84, kActiveUniforms = 0x8B86, kFloatVec2 = 0x8B50, kFloatVec3 = 0x8B51,
                 kFloatVec4 = 0x8B52, kFloatMat4 = 0x8B5C, kSampler1D = 0x8B5D, kSampler2DRectShadow = 0x8B64,
                 kTexture0 = 0x84C0, kVertexProgramArb = 0x8620, kFragmentProgramArb = 0x8804;
constexpr int kCgGlVertex = 8, kCgGlFragment = 9;

struct Gl {
    GLuint(WINAPI* CreateShader)(GLenum);
    void(WINAPI* ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
    void(WINAPI* CompileShader)(GLuint);
    void(WINAPI* GetShaderiv)(GLuint, GLenum, GLint*);
    void(WINAPI* GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
    void(WINAPI* DeleteShader)(GLuint);
    GLuint(WINAPI* CreateProgram)();
    void(WINAPI* AttachShader)(GLuint, GLuint);
    void(WINAPI* LinkProgram)(GLuint);
    void(WINAPI* GetProgramiv)(GLuint, GLenum, GLint*);
    void(WINAPI* GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
    void(WINAPI* DeleteProgram)(GLuint);
    void(WINAPI* UseProgram)(GLuint);
    void(WINAPI* GetActiveUniform)(GLuint, GLuint, GLsizei, GLsizei*, GLint*, GLenum*, GLchar*);
    GLint(WINAPI* GetUniformLocation)(GLuint, const GLchar*);
    void(WINAPI* Uniform1i)(GLint, GLint);
    void(WINAPI* Uniform1fv)(GLint, GLsizei, const GLfloat*);
    void(WINAPI* Uniform2fv)(GLint, GLsizei, const GLfloat*);
    void(WINAPI* Uniform3fv)(GLint, GLsizei, const GLfloat*);
    void(WINAPI* Uniform4fv)(GLint, GLsizei, const GLfloat*);
    void(WINAPI* UniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*);
    void(WINAPI* ActiveTexture)(GLenum);
    void(WINAPI* BindFramebuffer)(GLenum, GLuint);
    void(WINAPI* GenFramebuffers)(GLsizei, GLuint*);
    void(WINAPI* FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void(WINAPI* BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
    bool tried = false, ok = false;
} g_gl;

GLuint(__cdecl* g_cgGLGetProgramID)(src::CGprogram) = nullptr;
GLenum(__cdecl* g_cgGLGetTextureEnum)(src::CGparameter) = nullptr;
void(__cdecl* g_enableProfile)(int) = nullptr;
void(__cdecl* g_disableProfile)(int) = nullptr;
int(__cdecl* g_latestProfile)(int) = nullptr;

struct File {
    std::wstring path;
    std::string owner, name;
};
std::map<std::string, File> g_files;  // lower(file)|entry
std::vector<logic::Pair> g_disabled;  // administratively disabled (file, entry) pairs, persisted
std::vector<logic::Pair> g_modOff;    // paused by the owning mod's script (presets), not persisted
std::vector<logic::Pair> g_modApplied;
bool g_modDirty = false;
bool g_installed = false;

// shaders.glslprof: CPU time spent mirroring uniforms (Store hooks) and uploading them before draws.
struct Prof {
    bool on = false;
    LARGE_INTEGER start{};
    uint64_t stores = 0, uploads = 0, uploadsChanged = 0, uniformCalls = 0, ticks = 0;
} g_prof;
struct ProfScope {
    LARGE_INTEGER t0{};
    ProfScope() {
        if (g_prof.on) QueryPerformanceCounter(&t0);
    }
    ~ProfScope() {
        if (!g_prof.on || !t0.QuadPart) return;
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        g_prof.ticks += static_cast<uint64_t>(t1.QuadPart - t0.QuadPart);
    }
};
src::CGcontext g_ctx = nullptr;

struct Prog {
    std::string file, entry;
    int stage;
    std::wstring vdir;
    bool replaced;
    bool linkedOk;
};
std::unordered_map<src::CGprogram, Prog> g_progs;

struct Binding {
    GLint loc;
    GLenum type;
    GLint count;
    GLuint arb;
    unsigned index;
    unsigned sent = 0;  // offset of its last-sent registers in Linked::sent
};
// A uniform with no Cg parameter, fed from a params.ini row (or SetParam) of the replaced program.
struct ParamBinding {
    GLint loc;
    GLenum type;
    std::string file, entry, name;
};
// A uniform named after a Cg parameter of programs outside the pair (e.g. the landscape's `globalLightDir`), fed
// from whichever of them the engine updated last.
struct ForeignBinding {
    GLint loc;
    GLenum type;
    GLint count;
    std::vector<std::pair<GLuint, unsigned>> from;  // ARB program, resource index
    uint64_t seen = 0;
    float sent[16];
};
// Samplers with no Cg parameter, fed by the owning mod's wum.shaders.setTexture (units 8..13), and the replaced
// stages they are looked up for (empty for a stage the engine's Cg program supplies).
struct ModSampler {
    std::string name;
    shadertex::Kind kind;
    int unit;
    bool warned = false;
};
struct ModTextures {
    std::vector<ModSampler> samplers;
    std::string owner[2], file[2], entry[2];
    uint64_t frame = ~0ull;  // bound in this frame...
    uint32_t version = ~0u;  // ...from this version of the table; reset when the program activates
};
struct Linked {
    GLuint program = 0;
    bool failed = false;
    std::vector<Binding> bindings;
    std::vector<ParamBinding> params;
    std::vector<ForeignBinding> foreign;
    ModTextures modTex;
    bool sceneDepth = false, sceneColor = false;
    GLint nearFarLoc = -1, viewLoc = -1, projLoc = -1, renderScaleLoc = -1;
    // mg_texTag: the tag of the texture on the unit of the program's texture0 sampler, re-sent only when it changes.
    GLint texTagLoc = -1, texTagCount = 0;
    uint32_t texTagUnit = 0;
    float texTagSent[8] = {};
    // mg_tint: the scenery tint (tints.h) of the detail the vertex program's `model` places the draw at.
    GLint tintLoc = -1;
    int modelIndex = -1;  // the `model` parameter's first register in the vertex program, -1 when it has none
    int viewIndex = -1;   // ...and the `view` parameter's (the engine may send the object's transform in it)
    float tintSent[4] = {-1.f, -1.f, -1.f, -1.f};
    // mg_landTint: the level's landscape tint (tints.h) of the texture on the texture0 unit (by its textags digest).
    GLint landTintLoc = -1;
    float landTintSent[4] = {-1.f, -1.f, -1.f, -1.f};
    uint32_t paramsSeen = ~0u;
    uint32_t seen[2] = {~0u, ~0u};
    GLuint arb[2] = {};
    uint64_t sceneFrame = ~0ull;
    std::vector<float> sent;  // the registers each binding last sent, so unchanged uniforms are skipped
};
std::map<std::pair<src::CGprogram, src::CGprogram>, Linked> g_linked;
src::CGprogram g_cur[2] = {};
bool g_profileOn[2] = {};
GLuint g_used = 0;
Linked* g_active = nullptr;

struct Mirror {
    std::vector<float> v;  // 4 floats per program.local index
    uint32_t version = 0;
    uint64_t stamp = 0;    // g_stamp at the last store
};
std::unordered_map<GLuint, Mirror> g_mirror;
GLuint g_boundArb[2] = {};
uint64_t g_stamp = 0;

// Copies of the bound framebuffer's depth and colour, taken before the first draw in a frame of a replacement
// that declares mg_depth or mg_scene, on texture units the engine leaves alone.
constexpr GLenum kUnitDepth = 14, kUnitColor = 15;
struct SceneCopy {
    GLuint depth = 0, color = 0, fbo = 0;
    GLint w = 0, h = 0;
    GLenum depthFormat = 0;
    uint64_t frame = ~0ull;
    bool depthBroken = false;
    bool multisampled = false;
    float renderScale[2] = {1.f, 1.f};
    float nearFar[2] = {1.f, 1000.f};
    float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, proj[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
} g_copy;

std::string Key(std::string_view file, std::string_view entry) { return src::Lower(file) + "|" + std::string(entry); }

GLuint g_lastProg = 0;
Mirror* g_lastMirror = nullptr;

void SyncContext();

// The engine re-sends most parameters with every draw; only a real change bumps the version that triggers an upload.
void Store(GLuint prog, GLuint index, GLsizei count, const GLfloat* v) {
    ProfScope ps;
    if (g_prof.on) ++g_prof.stores;
    if (!prog || !v || count <= 0 || index + count > 4096) return;
    SyncContext();  // before storing: cgGL flushes a program's values ahead of OnBind, and a later reset would drop them
    Mirror& m = prog == g_lastProg ? *g_lastMirror : g_mirror[prog];
    g_lastProg = prog;
    g_lastMirror = &m;
    bool grown = m.v.size() < (index + count) * 4u;
    if (grown) m.v.resize((index + count) * 4u);
    if (logic::Update(m.v.data() + index * 4, v, count * 4) || grown) ++m.version;
    m.stamp = ++g_stamp;
}

int ArbSlot(GLenum target) { return target == kFragmentProgramArb ? 1 : target == kVertexProgramArb ? 0 : -1; }

using PL4fv = void(WINAPI*)(GLuint, GLenum, GLuint, const GLfloat*);
using PLs4fv = void(WINAPI*)(GLuint, GLenum, GLuint, GLsizei, const GLfloat*);
using PL4f = void(WINAPI*)(GLuint, GLenum, GLuint, GLfloat, GLfloat, GLfloat, GLfloat);
using L4fv = void(WINAPI*)(GLenum, GLuint, const GLfloat*);
using Ls4fv = void(WINAPI*)(GLenum, GLuint, GLsizei, const GLfloat*);
using BindArb = void(WINAPI*)(GLenum, GLuint);
using DrawElements = void(WINAPI*)(GLenum, GLsizei, GLenum, const void*);
using DrawArrays = void(WINAPI*)(GLenum, GLint, GLsizei);
using DrawRange = void(WINAPI*)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void*);
PL4fv n_pl4fv;
PLs4fv n_pls4fv;
PL4f n_pl4f;
L4fv n_l4fv;
Ls4fv n_ls4fv;
BindArb n_bindArb;
DrawElements n_drawElements;
DrawArrays n_drawArrays;
DrawRange n_drawRange;

void Upload();

void WINAPI HkPL4fv(GLuint p, GLenum t, GLuint i, const GLfloat* v) {
    Store(p, i, 1, v);
    n_pl4fv(p, t, i, v);
}
void WINAPI HkPLs4fv(GLuint p, GLenum t, GLuint i, GLsizei n, const GLfloat* v) {
    Store(p, i, n, v);
    n_pls4fv(p, t, i, n, v);
}
void WINAPI HkPL4f(GLuint p, GLenum t, GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    GLfloat v[4] = {x, y, z, w};
    Store(p, i, 1, v);
    n_pl4f(p, t, i, x, y, z, w);
}
void WINAPI HkL4fv(GLenum t, GLuint i, const GLfloat* v) {
    if (int s = ArbSlot(t); s >= 0) Store(g_boundArb[s], i, 1, v);
    n_l4fv(t, i, v);
}
void WINAPI HkLs4fv(GLenum t, GLuint i, GLsizei n, const GLfloat* v) {
    if (int s = ArbSlot(t); s >= 0) Store(g_boundArb[s], i, n, v);
    n_ls4fv(t, i, n, v);
}
void WINAPI HkBindArb(GLenum t, GLuint p) {
    if (int s = ArbSlot(t); s >= 0) g_boundArb[s] = p;
    n_bindArb(t, p);
}
void WINAPI HkDrawElements(GLenum m, GLsizei c, GLenum t, const void* i) {
    if (g_active) Upload();
    n_drawElements(m, c, t, i);
}
void WINAPI HkDrawArrays(GLenum m, GLint f, GLsizei c) {
    if (g_active) Upload();
    n_drawArrays(m, f, c);
}
void WINAPI HkDrawRange(GLenum m, GLuint s, GLuint e, GLsizei c, GLenum t, const void* i) {
    if (g_active) Upload();
    n_drawRange(m, s, e, c, t, i);
}

template <class T>
void Proc(T& fn, const char* name) {
    PROC p = wglGetProcAddress(name);
    auto v = reinterpret_cast<intptr_t>(p);
    fn = (p && v != 1 && v != 2 && v != 3 && v != -1) ? reinterpret_cast<T>(p) : nullptr;
}

bool LoadGl() {
    if (g_gl.tried) return g_gl.ok;
    g_gl.tried = true;
    Proc(g_gl.CreateShader, "glCreateShader");
    Proc(g_gl.ShaderSource, "glShaderSource");
    Proc(g_gl.CompileShader, "glCompileShader");
    Proc(g_gl.GetShaderiv, "glGetShaderiv");
    Proc(g_gl.GetShaderInfoLog, "glGetShaderInfoLog");
    Proc(g_gl.DeleteShader, "glDeleteShader");
    Proc(g_gl.CreateProgram, "glCreateProgram");
    Proc(g_gl.AttachShader, "glAttachShader");
    Proc(g_gl.LinkProgram, "glLinkProgram");
    Proc(g_gl.GetProgramiv, "glGetProgramiv");
    Proc(g_gl.GetProgramInfoLog, "glGetProgramInfoLog");
    Proc(g_gl.DeleteProgram, "glDeleteProgram");
    Proc(g_gl.UseProgram, "glUseProgram");
    Proc(g_gl.GetActiveUniform, "glGetActiveUniform");
    Proc(g_gl.GetUniformLocation, "glGetUniformLocation");
    Proc(g_gl.Uniform1i, "glUniform1i");
    Proc(g_gl.Uniform1fv, "glUniform1fv");
    Proc(g_gl.Uniform2fv, "glUniform2fv");
    Proc(g_gl.Uniform3fv, "glUniform3fv");
    Proc(g_gl.Uniform4fv, "glUniform4fv");
    Proc(g_gl.UniformMatrix4fv, "glUniformMatrix4fv");
    Proc(g_gl.ActiveTexture, "glActiveTexture");
    Proc(g_gl.BindFramebuffer, "glBindFramebuffer");
    Proc(g_gl.GenFramebuffers, "glGenFramebuffers");
    Proc(g_gl.FramebufferTexture2D, "glFramebufferTexture2D");
    Proc(g_gl.BlitFramebuffer, "glBlitFramebuffer");
    g_gl.ok = g_gl.CreateShader && g_gl.ShaderSource && g_gl.CompileShader && g_gl.GetShaderiv && g_gl.GetShaderInfoLog &&
              g_gl.DeleteShader && g_gl.CreateProgram && g_gl.AttachShader && g_gl.LinkProgram && g_gl.GetProgramiv &&
              g_gl.GetProgramInfoLog && g_gl.DeleteProgram && g_gl.UseProgram && g_gl.GetActiveUniform &&
              g_gl.GetUniformLocation && g_gl.Uniform1i && g_gl.Uniform1fv && g_gl.Uniform2fv && g_gl.Uniform3fv &&
              g_gl.Uniform4fv && g_gl.UniformMatrix4fv;
    if (!g_gl.ok) LOG_WARN("[shaders] GLSL entry points missing: GLSL replacements stay inactive");
    return g_gl.ok;
}

void ReportLog(const std::string& file, const std::string& owner, const std::string& log) {
    size_t p = 0;
    while (p < log.size()) {
        size_t q = log.find('\n', p);
        if (q == std::string::npos) q = log.size();
        std::string l = log.substr(p, q - p);
        p = q + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty()) continue;
        int line = 0;
        if (size_t c = l.find("0:"); c != std::string::npos) line = atoi(l.c_str() + c + 2);
        else if (size_t b = l.find("0("); b != std::string::npos) line = atoi(l.c_str() + b + 2);
        ReportIssue({file, line, l, owner, true});
    }
}

GLuint CompileStage(GLenum type, const std::string& text, const std::string& file, const std::string& owner) {
    GLuint s = g_gl.CreateShader(type);
    const GLchar* p = text.c_str();
    g_gl.ShaderSource(s, 1, &p, nullptr);
    g_gl.CompileShader(s);
    GLint ok = 0, len = 0;
    g_gl.GetShaderiv(s, kCompileStatus, &ok);
    if (!ok) {
        g_gl.GetShaderiv(s, kInfoLogLength, &len);
        std::string log(static_cast<size_t>(std::max(len, 1)), '\0');
        g_gl.GetShaderInfoLog(s, len, nullptr, log.data());
        ReportLog(file, owner, log.c_str());
        g_gl.DeleteShader(s);
        return 0;
    }
    return s;
}

// The partner stage as GLSL, compiled by Cg from the same sources the engine uses.
bool Generate(const Prog& p, std::string* text, std::vector<src::CgVar>* vars) {
    const src::Cg& cg = CgApi();
    if (!g_ctx) g_ctx = cg.CreateContext();
    if (!g_ctx) return false;
    const char* prof = p.stage == 0 ? "glslv" : "glslf";
    src::Sources s = MakeSources(p.vdir);
    std::vector<src::Issue> issues;
    src::Loaded main = s.Load(p.file, p.entry, prof, &issues);
    if (!main.found) return false;
    src::Job job;
    job.src = &s;
    job.cg = &cg;
    job.mainName = p.file;
    job.entry = p.entry;
    job.profile = prof;
    cg.Drain();
    src::CGprogram cp = src::Compile(job, g_ctx, main.text, cg.ProfileByName(prof), nullptr);
    if (!cp) {
        const char* l = cg.GetLastListing(g_ctx);
        ReportIssue({p.file, 0, std::string(prof) + " translation failed: " + (l ? l : ""), "", true});
        cg.Drain();
        return false;
    }
    const char* out = cg.GetProgramString(cp, src::kCgCompiledProgram);
    *text = out ? out : "";
    *vars = src::ParseVars(*text);
    cg.DestroyProgram(cp);
    cg.Drain();
    return !text->empty();
}

// ---- Mod textures (wum.shaders.setTexture)
std::vector<shadertex::Binding> g_modTex;
uint32_t g_modTexVersion = 0;
std::unordered_map<unsigned, float> g_texAniso;  // the anisotropy last given to each bound mod texture
GLuint g_neutral[2] = {};                        // 1x1 GL_TEXTURE_2D and GL_TEXTURE_2D_ARRAY
bool g_neutralTried[2] = {};
GLint g_maxUnits = 0;
constexpr GLenum kMaxTextureImageUnits = 0x8872, kTextureMaxLevel = 0x813D, kMaxAnisotropyExt = 0x84FE, kRgba8 = 0x8058,
                 kActiveTexture = 0x84E0;

bool AddModSampler(Linked& l, GLint loc, const std::string& name, GLenum type, const std::string& label) {
    const shadertex::Kind kind = shadertex::SamplerKind(type);
    if (kind == shadertex::Kind::None) {
        LOG_WARN("[shaders] GLSL %s: sampler '%s' is not a sampler2D or sampler2DArray, so no mod texture can feed it; it reads unit 0",
                 label.c_str(), name.c_str());
        return true;
    }
    if (!g_maxUnits) glGetIntegerv(kMaxTextureImageUnits, &g_maxUnits);
    const int unit = shadertex::UnitFor(static_cast<int>(l.modTex.samplers.size()), g_maxUnits);
    if (unit < 0) {
        LOG_WARN("[shaders] GLSL %s: sampler '%s' gets no unit (6 mod samplers at most, units 8..13; this GPU has %d); it reads unit 0",
                 label.c_str(), name.c_str(), g_maxUnits);
        return true;
    }
    g_gl.Uniform1i(loc, unit);
    l.modTex.samplers.push_back({name, kind, unit});
    LOG_INFO("[shaders] GLSL %s: sampler '%s' on unit %d for wum.shaders.setTexture", label.c_str(), name.c_str(), unit);
    return true;
}

// The texture an unset sampler reads; made on the current unit the first time.
GLuint Neutral(shadertex::Kind kind) {
    const int i = kind == shadertex::Kind::Array ? 1 : 0;
    if (g_neutral[i] || g_neutralTried[i]) return g_neutral[i];
    g_neutralTried[i] = true;
    using TexImage3D = void(WINAPI*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    TexImage3D image3d = nullptr;
    if (i) Proc(image3d, "glTexImage3D");
    if (i && !image3d) return 0;
    const GLenum target = shadertex::KindTarget(kind);
    const uint8_t px[4] = {shadertex::kNeutral, shadertex::kNeutral, shadertex::kNeutral, shadertex::kNeutral};
    glGenTextures(1, &g_neutral[i]);
    glBindTexture(target, g_neutral[i]);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(target, kTextureMaxLevel, 0);
    if (i) image3d(target, 0, kRgba8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    else glTexImage2D(target, 0, kRgba8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return g_neutral[i];
}

void BindModTextures(Linked& l) {
    ModTextures& m = l.modTex;
    // Post-FX passes may bind any unit between draws, so the binding is renewed once a frame as well as on activation.
    const uint64_t f = events::FrameCount();
    if (m.frame == f && m.version == g_modTexVersion) return;
    m.frame = f;
    m.version = g_modTexVersion;
    if (!g_gl.ActiveTexture) return;
    GLint prevUnit = static_cast<GLint>(kTexture0);
    glGetIntegerv(kActiveTexture, &prevUnit);
    const float aniso = textures::EffectiveAnisotropy();
    for (ModSampler& s : m.samplers) {
        unsigned tex = 0;
        for (int st = 1; st >= 0 && !tex; --st)
            if (!m.owner[st].empty()) tex = shadertex::Find(g_modTex, m.owner[st], m.file[st], m.entry[st], s.name);
        const GLenum target = shadertex::KindTarget(s.kind);
        draw::TextureInfo info{};
        if (tex && (!draw::GetTextureInfo(tex, &info) || info.target != target)) {
            if (!s.warned)
                LOG_WARN("[shaders] GLSL sampler '%s' is a %s, but texture %u is not (layers= makes an array); it reads the neutral texture",
                         s.name.c_str(), s.kind == shadertex::Kind::Array ? "sampler2DArray" : "sampler2D", tex);
            s.warned = true;
            tex = 0;
        }
        g_gl.ActiveTexture(kTexture0 + static_cast<GLenum>(s.unit));
        if (!tex) {
            glBindTexture(target, Neutral(s.kind));
            continue;
        }
        glBindTexture(target, tex);
        auto it = g_texAniso.try_emplace(tex, 1.f).first;
        if (!info.nearest && it->second != aniso) {
            glTexParameterf(target, kMaxAnisotropyExt, aniso);
            it->second = aniso;
        }
    }
    g_gl.ActiveTexture(static_cast<GLenum>(prevUnit));
}

// The context every GL name held here belongs to.
HGLRC g_glContext = nullptr;

// The engine can replace its GL context while running. The new one hands out the same numbers again, so everything kept
// from the old one is dropped, never deleted: glDeleteProgram or a bind would hit whatever owns the number now.
void SyncContext() {
    const HGLRC ctx = wglGetCurrentContext();
    if (!ctx || ctx == g_glContext) return;
    if (g_glContext) {
        LOG_INFO("[shaders] new GL context: %zu GLSL programs will be relinked", g_linked.size());
        g_linked.clear();
        g_active = nullptr;
        g_used = 0;
        g_cur[0] = g_cur[1] = nullptr;
        g_mirror.clear();
        g_lastProg = 0;
        g_lastMirror = nullptr;
        g_copy = {};
        g_neutral[0] = g_neutral[1] = 0;
        g_neutralTried[0] = g_neutralTried[1] = false;
        g_maxUnits = 0;
        g_texAniso.clear();
        g_modTex.clear();
        ++g_modTexVersion;
        g_gl = {};
    }
    g_glContext = ctx;
}

int SentRegs(const Binding& b) { return b.type == kFloatMat4 ? 4 * std::min(b.count, 16) : std::min(b.count, 64); }

std::string StripIndex(std::string s) {
    if (size_t b = s.find('['); b != std::string::npos) s.resize(b);
    return s;
}

Linked Link(src::CGprogram vp, src::CGprogram fp) {
    Linked l;
    l.failed = true;
    const src::Cg& cg = CgApi();
    src::CGprogram progs[2] = {vp, fp};
    std::string text[2], label[2], owner[2];
    std::vector<src::CgVar> vars[2];
    bool mod[2] = {};
    for (int s = 0; s < 2; ++s) {
        const Prog& p = g_progs[progs[s]];
        label[s] = p.file + ":" + p.entry;
        auto f = g_files.find(Key(p.file, p.entry));
        if (p.replaced && f != g_files.end()) {
            mod[s] = true;
            owner[s] = f->second.owner;
            label[s] = f->second.name;
            if (!src::ReadFile(f->second.path, &text[s])) return l;
        } else if (!Generate(p, &text[s], &vars[s])) {
            return l;
        }
        l.arb[s] = g_cgGLGetProgramID ? g_cgGLGetProgramID(progs[s]) : 0;
    }
    cg.Drain();
    GLuint sh[2] = {CompileStage(kVertexShader, text[0], label[0], owner[0]), CompileStage(kFragmentShader, text[1], label[1], owner[1])};
    if (!sh[0] || !sh[1]) {
        for (GLuint s : sh)
            if (s) g_gl.DeleteShader(s);
        return l;
    }
    GLuint prog = g_gl.CreateProgram();
    g_gl.AttachShader(prog, sh[0]);
    g_gl.AttachShader(prog, sh[1]);
    g_gl.LinkProgram(prog);
    g_gl.DeleteShader(sh[0]);
    g_gl.DeleteShader(sh[1]);
    GLint ok = 0, len = 0;
    g_gl.GetProgramiv(prog, kLinkStatus, &ok);
    if (!ok) {
        g_gl.GetProgramiv(prog, kInfoLogLength, &len);
        std::string log(static_cast<size_t>(std::max(len, 1)), '\0');
        g_gl.GetProgramInfoLog(prog, len, nullptr, log.data());
        ReportLog(mod[0] ? label[0] : label[1], mod[0] ? owner[0] : owner[1], log.c_str());
        g_gl.DeleteProgram(prog);
        return l;
    }
    g_gl.UseProgram(prog);
    int tagUnit = -1, firstUnit = -1;
    GLint n = 0;
    g_gl.GetProgramiv(prog, kActiveUniforms, &n);
    for (GLint i = 0; i < n; ++i) {
        char name[128] = {};
        GLint size = 0;
        GLenum type = 0;
        g_gl.GetActiveUniform(prog, static_cast<GLuint>(i), sizeof(name), nullptr, &size, &type, name);
        std::string glName = StripIndex(name);
        if (glName.rfind("gl_", 0) == 0) continue;
        GLint loc = g_gl.GetUniformLocation(prog, name);
        switch (logic::ClassifySceneInput(glName)) {
        case logic::SceneInput::Depth:
            l.sceneDepth = true;
            g_gl.Uniform1i(loc, kUnitDepth);
            continue;
        case logic::SceneInput::Color:
            l.sceneColor = true;
            g_gl.Uniform1i(loc, kUnitColor);
            continue;
        case logic::SceneInput::NearFar:
            l.nearFarLoc = loc;
            continue;
        case logic::SceneInput::View:
            l.viewLoc = loc;
            continue;
        case logic::SceneInput::Proj:
            l.projLoc = loc;
            continue;
        case logic::SceneInput::RenderScale:
            l.renderScaleLoc = loc;
            continue;
        case logic::SceneInput::TexTag:
            if (type == kFloatVec4) {
                l.texTagLoc = loc;
                l.texTagCount = std::min(size, 2);
            } else {
                LOG_WARN("[shaders] GLSL %s: mg_texTag must be declared vec4 mg_texTag[2]; it stays 0", label[mod[0] ? 0 : 1].c_str());
            }
            continue;
        case logic::SceneInput::Tint:
            if (type == kFloatVec4) {
                l.tintLoc = loc;
                if (!mod[0]) {
                    if (src::CGparameter cp = cg.GetNamedParameter(progs[0], "model"))
                        l.modelIndex = static_cast<int>(cg.GetParameterResourceIndex(cp));
                    if (src::CGparameter cp = cg.GetNamedParameter(progs[0], "view"))
                        l.viewIndex = static_cast<int>(cg.GetParameterResourceIndex(cp));
                }
                cg.Drain();
                const float white[4] = {1.f, 1.f, 1.f, 0.f};
                g_gl.Uniform4fv(loc, 1, white);
                std::copy(white, white + 4, l.tintSent);
            } else {
                LOG_WARN("[shaders] GLSL %s: mg_tint must be declared vec4; it stays 0", label[mod[0] ? 0 : 1].c_str());
            }
            continue;
        case logic::SceneInput::LandTint:
            if (type == kFloatVec4) {
                l.landTintLoc = loc;
                const float white[4] = {1.f, 1.f, 1.f, 0.f};
                g_gl.Uniform4fv(loc, 1, white);
                std::copy(white, white + 4, l.landTintSent);
            } else {
                LOG_WARN("[shaders] GLSL %s: mg_landTint must be declared vec4; it stays 0", label[mod[0] ? 0 : 1].c_str());
            }
            continue;
        default:
            break;
        }
        bool found = false;
        for (int s = 0; s < 2 && !found; ++s) {
            std::string cgName = glName;
            if (!mod[s]) {
                auto v = std::find_if(vars[s].begin(), vars[s].end(), [&](const src::CgVar& x) { return StripIndex(x.resource) == glName; });
                if (v == vars[s].end()) continue;
                cgName = v->name;
            }
            src::CGparameter cp = cg.GetNamedParameter(progs[s], cgName.c_str());
            if (!cp) continue;
            found = true;
            if (shadertex::IsSampler(type)) {
                GLenum unit = g_cgGLGetTextureEnum ? g_cgGLGetTextureEnum(cp) : kTexture0;
                const int u = static_cast<int>(unit >= kTexture0 ? unit - kTexture0 : 0);
                g_gl.Uniform1i(loc, u);
                if (cgName == "texture0") tagUnit = u;
                if (firstUnit < 0) firstUnit = u;
            } else {
                l.bindings.push_back({loc, type, size, l.arb[s], static_cast<unsigned>(cg.GetParameterResourceIndex(cp))});
            }
        }
        // A replacement may also read the partner stage's Cg parameters by their Cg name (e.g. the vertex program's
        // `view`), whatever name Cg gave them in its generated GLSL.
        for (int s = 0; s < 2 && !found; ++s) {
            if (mod[s] || shadertex::IsSampler(type)) continue;
            src::CGparameter cp = cg.GetNamedParameter(progs[s], glName.c_str());
            if (!cp) continue;
            found = true;
            l.bindings.push_back({loc, type, size, l.arb[s], static_cast<unsigned>(cg.GetParameterResourceIndex(cp))});
        }
        cg.Drain();
        for (int s = 0; s < 2 && !found; ++s) {
            const Prog& p = g_progs[progs[s]];
            if (!mod[s] || !HasParam(p.file, p.entry, glName)) continue;
            found = true;
            l.params.push_back({loc, type, p.file, p.entry, glName});
        }
        if (!found && shadertex::IsSampler(type) && (mod[0] || mod[1])) found = AddModSampler(l, loc, glName, type, label[mod[1] ? 1 : 0]);
        if (!found && !shadertex::IsSampler(type) && g_cgGLGetProgramID) {
            ForeignBinding fb{loc, type, size, {}};
            std::fill(std::begin(fb.sent), std::end(fb.sent), std::numeric_limits<float>::quiet_NaN());
            for (const auto& [other, op] : g_progs) {
                if (other == vp || other == fp) continue;
                src::CGparameter cp = cg.GetNamedParameter(other, glName.c_str());
                if (!cp || !cg.IsParameterReferenced(cp)) continue;
                if (GLuint arb = g_cgGLGetProgramID(other)) fb.from.push_back({arb, static_cast<unsigned>(cg.GetParameterResourceIndex(cp))});
            }
            cg.Drain();
            if (!fb.from.empty()) {
                found = true;
                LOG_INFO("[shaders] GLSL %s: uniform '%s' fed from %zu other program(s)", label[mod[0] ? 0 : 1].c_str(), name, fb.from.size());
                l.foreign.push_back(std::move(fb));
            }
        }
        if (!found) LOG_WARN("[shaders] GLSL %s: uniform '%s' has no Cg parameter; it stays 0", label[mod[0] ? 0 : 1].c_str(), name);
    }
    g_gl.UseProgram(g_used);
    // mg_texTag follows the program's texture0 sampler (the model's diffuse texture), else its first Cg sampler.
    l.texTagUnit = static_cast<uint32_t>(tagUnit >= 0 ? tagUnit : firstUnit >= 0 ? firstUnit : 0);
    for (int s = 0; s < 2; ++s)
        if (mod[s]) {
            l.modTex.owner[s] = owner[s];
            l.modTex.file[s] = g_progs[progs[s]].file;
            l.modTex.entry[s] = g_progs[progs[s]].entry;
        }
    size_t sent = 0;
    for (Binding& b : l.bindings) {
        b.sent = static_cast<unsigned>(sent);
        sent += SentRegs(b) * 4u;
    }
    l.sent.assign(sent, std::numeric_limits<float>::quiet_NaN());
    l.program = prog;
    l.failed = false;
    LOG_INFO("[shaders] GLSL program %u linked: %s + %s, %zu mirrored uniforms", prog, label[0].c_str(), label[1].c_str(), l.bindings.size());
    jlog::Rec("shader", jlog::Level::Info, "glsl linked").Str("vertex", label[0]).Str("fragment", label[1]).Uint("uniforms", l.bindings.size());
    return l;
}

void UploadParams(Linked& l) {
    uint32_t v = ParamsVersion();
    if (v == l.paramsSeen) return;
    l.paramsSeen = v;
    for (const ParamBinding& b : l.params) {
        float r[16] = {};
        if (!ParamValue(b.file, b.entry, b.name, r, 16)) continue;
        switch (b.type) {
        case kFloatVec4: g_gl.Uniform4fv(b.loc, 1, r); break;
        case kFloatVec3: g_gl.Uniform3fv(b.loc, 1, r); break;
        case kFloatVec2: g_gl.Uniform2fv(b.loc, 1, r); break;
        case GL_FLOAT: g_gl.Uniform1fv(b.loc, 1, r); break;
        default: break;
        }
    }
}

constexpr GLenum kActiveTextureBinding = 0x84E0, kReadFramebuffer = 0x8CA8, kDrawFramebuffer = 0x8CA9, kSampleBuffers = 0x80A8,
                 kColorAttachment0 = 0x8CE0, kDepthStencilAttachment = 0x821A, kReadFramebufferBinding = 0x8CAA,
                 kDrawFramebufferBinding = 0x8CA6, kDepthComponent24 = 0x81A6, kDepth24Stencil8 = 0x88F0,
                 kDepthStencil = 0x84F9, kUnsignedInt248 = 0x84FA, kTextureCompareMode = 0x884C, kClampToEdge = 0x812F;

GLuint NewTarget(GLenum internal, GLenum format, GLenum type, GLint w, GLint h) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kClampToEdge);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kClampToEdge);
    if (format == kDepthStencil || format == GL_DEPTH_COMPONENT) glTexParameteri(GL_TEXTURE_2D, kTextureCompareMode, GL_NONE);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internal), w, h, 0, format, type, nullptr);
    return t;
}

// The engine's hardware-AA scene is multisampled renderbuffers, which glCopyTexSubImage2D cannot read: resolve it.
void ResolveScene(const GLint* vp, GLint read, GLint draw) {
    if (!g_gl.BlitFramebuffer || !g_gl.GenFramebuffers || !g_gl.FramebufferTexture2D) return;
    if (!g_copy.color) {
        g_gl.ActiveTexture(kTexture0 + kUnitColor);
        g_copy.color = NewTarget(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, vp[2], vp[3]);
    }
    if (!g_copy.depth) {
        g_gl.ActiveTexture(kTexture0 + kUnitDepth);
        g_copy.depth = NewTarget(kDepth24Stencil8, kDepthStencil, kUnsignedInt248, vp[2], vp[3]);
    }
    if (!g_copy.fbo) g_gl.GenFramebuffers(1, &g_copy.fbo);
    g_gl.BindFramebuffer(kDrawFramebuffer, g_copy.fbo);
    g_gl.FramebufferTexture2D(kDrawFramebuffer, kColorAttachment0, GL_TEXTURE_2D, g_copy.color, 0);
    g_gl.FramebufferTexture2D(kDrawFramebuffer, kDepthStencilAttachment, GL_TEXTURE_2D, g_copy.depth, 0);
    g_gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(draw));
    g_gl.BlitFramebuffer(vp[0], vp[1], vp[0] + vp[2], vp[1] + vp[3], 0, 0, vp[2], vp[3],
                         GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    g_gl.BindFramebuffer(kDrawFramebuffer, static_cast<GLuint>(draw));
    g_gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(read));
}

void CopyScene(const Linked& l) {
    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0) return;
    GLint samples = 0;
    glGetIntegerv(kSampleBuffers, &samples);
    if (vp[2] != g_copy.w || vp[3] != g_copy.h || (samples > 0) != g_copy.multisampled) {
        if (g_copy.depth) glDeleteTextures(1, &g_copy.depth);
        if (g_copy.color) glDeleteTextures(1, &g_copy.color);
        g_copy.depth = g_copy.color = 0;
        g_copy.w = vp[2];
        g_copy.h = vp[3];
        g_copy.multisampled = samples > 0;
    }
    GLint read = 0, draw = 0;
    glGetIntegerv(kReadFramebufferBinding, &read);
    glGetIntegerv(kDrawFramebufferBinding, &draw);
    if (g_copy.multisampled) return ResolveScene(vp, read, draw);
    if (read != draw) g_gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(draw));
    if (l.sceneDepth && !g_copy.depthBroken) {
        g_gl.ActiveTexture(kTexture0 + kUnitDepth);
        bool fresh = !g_copy.depth;
        if (fresh) {
            // The engine's depth buffer is D24S8; a plain 24-bit copy is tried first, then the matching format.
            if (!g_copy.depthFormat) g_copy.depthFormat = kDepthComponent24;
            g_copy.depth = g_copy.depthFormat == kDepthComponent24 ? NewTarget(kDepthComponent24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, vp[2], vp[3])
                                                                   : NewTarget(kDepth24Stencil8, kDepthStencil, kUnsignedInt248, vp[2], vp[3]);
            while (glGetError() != GL_NO_ERROR) {}
        } else {
            glBindTexture(GL_TEXTURE_2D, g_copy.depth);
        }
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
        if (fresh && glGetError() != GL_NO_ERROR) {
            glDeleteTextures(1, &g_copy.depth);
            g_copy.depth = 0;
            if (g_copy.depthFormat == kDepthComponent24) {
                g_copy.depthFormat = kDepth24Stencil8;
                g_copy.frame = ~0ull;  // retry on the next draw
            } else {
                g_copy.depthBroken = true;
                LOG_WARN("[shaders] the scene depth cannot be copied; mg_depth stays empty");
            }
        }
    }
    if (l.sceneColor) {
        g_gl.ActiveTexture(kTexture0 + kUnitColor);
        if (!g_copy.color) g_copy.color = NewTarget(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, vp[2], vp[3]);
        else glBindTexture(GL_TEXTURE_2D, g_copy.color);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], vp[2], vp[3]);
    }
    if (read != draw) g_gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(read));
}

bool HasSceneColour() {
    melange::render::SceneTargets t = melange::render::GetSceneTargets();
    if (t.colorTex) return true;
    GLint samples = 0;
    if (t.fbo) glGetIntegerv(kSampleBuffers, &samples);
    return samples > 0;
}

void BindScene(Linked& l) {
    if (!g_gl.ActiveTexture || !g_gl.BindFramebuffer) return;
    // The engine leaves the copy's units alone and uniforms stay with the program, so once per frame is enough.
    uint64_t f = events::FrameCount();
    if (l.sceneFrame == f) return;
    GLint unit = kTexture0;
    glGetIntegerv(kActiveTextureBinding, &unit);
    // Depth-only targets (the shadow pass) are skipped: the copy waits for the first draw into a colour target.
    if (f != g_copy.frame && HasSceneColour()) {
        g_copy.frame = f;
        melange::render::Camera cam;
        if (melange::render::GetCamera(&cam) && cam.valid) {
            g_copy.nearFar[0] = cam.nearZ;
            g_copy.nearFar[1] = cam.farZ;
            std::copy(cam.view, cam.view + 16, g_copy.view);
            std::copy(cam.proj, cam.proj + 16, g_copy.proj);
        }
        int sw = 0, sh = 0, ww = 0, wh = 0;
        melange::render::WindowSize(&ww, &wh);
        if (engine::SceneSize(&sw, &sh) && ww > 0 && wh > 0 && !engine::MsaaOn()) {
            g_copy.renderScale[0] = static_cast<float>(sw) / static_cast<float>(ww);
            g_copy.renderScale[1] = static_cast<float>(sh) / static_cast<float>(wh);
        } else {
            g_copy.renderScale[0] = g_copy.renderScale[1] = 1.f;
        }
        CopyScene(l);
    }
    if (l.sceneDepth) {
        g_gl.ActiveTexture(kTexture0 + kUnitDepth);
        glBindTexture(GL_TEXTURE_2D, g_copy.depth);
    }
    if (l.sceneColor) {
        g_gl.ActiveTexture(kTexture0 + kUnitColor);
        glBindTexture(GL_TEXTURE_2D, g_copy.color);
    }
    g_gl.ActiveTexture(static_cast<GLenum>(unit));
    if (l.nearFarLoc >= 0) g_gl.Uniform2fv(l.nearFarLoc, 1, g_copy.nearFar);
    if (l.viewLoc >= 0) g_gl.UniformMatrix4fv(l.viewLoc, 1, 0, g_copy.view);
    if (l.projLoc >= 0) g_gl.UniformMatrix4fv(l.projLoc, 1, 0, g_copy.proj);
    if (l.renderScaleLoc >= 0) g_gl.Uniform2fv(l.renderScaleLoc, 1, g_copy.renderScale);
    l.sceneFrame = g_copy.frame == f ? f : ~0ull;
}

void UploadForeign(Linked& l) {
    for (ForeignBinding& b : l.foreign) {
        uint64_t stamps[16] = {};
        const Mirror* ms[16] = {};
        int n = static_cast<int>(std::min<size_t>(b.from.size(), 16));
        for (int i = 0; i < n; ++i) {
            auto it = g_mirror.find(b.from[i].first);
            int regs = b.type == kFloatMat4 ? 4 * b.count : b.count;
            if (it == g_mirror.end() || it->second.v.size() < (b.from[i].second + regs) * 4u) continue;
            ms[i] = &it->second;
            stamps[i] = it->second.stamp;
        }
        int k = logic::Freshest(stamps, n);
        if (k < 0 || stamps[k] == b.seen) continue;
        b.seen = stamps[k];
        const float* r = ms[k]->v.data() + b.from[k].second * 4;
        if (!logic::Update(b.sent, r, b.type == kFloatMat4 ? 16 : 4)) continue;
        switch (b.type) {
        case kFloatMat4: g_gl.UniformMatrix4fv(b.loc, 1, 0, r); break;
        case kFloatVec4: g_gl.Uniform4fv(b.loc, 1, r); break;
        case kFloatVec3: g_gl.Uniform3fv(b.loc, 1, r); break;
        case kFloatVec2: g_gl.Uniform2fv(b.loc, 1, r); break;
        case GL_FLOAT: g_gl.Uniform1fv(b.loc, 1, r); break;
        default: break;
        }
    }
}

void UploadTexTag(Linked& l) {
    const float* t = textags::ForDraw(l.texTagUnit);
    if (!logic::Update(l.texTagSent, t, 8)) return;
    g_gl.Uniform4fv(l.texTagLoc, l.texTagCount, t);
}

void UploadTint(Linked& l, const Mirror* vm) {
    auto regs = [&](int index) -> const float* {
        return index >= 0 && vm && vm->v.size() >= (static_cast<size_t>(index) + 4) * 4u ? vm->v.data() + index * 4 : nullptr;
    };
    const float* t = tints::ForDraw(regs(l.modelIndex), regs(l.viewIndex));
    if (!logic::Update(l.tintSent, t, 4)) return;
    g_gl.Uniform4fv(l.tintLoc, 1, t);
}

// After UploadTexTag when the program also declares mg_texTag (textags::ForDraw has seen the texture0 binding).
void UploadLandTint(Linked& l) {
    if (l.texTagLoc < 0) textags::ForDraw(l.texTagUnit);
    const float* t = tints::ForLandTexture(textags::LastDigest());
    if (!logic::Update(l.landTintSent, t, 4)) return;
    g_gl.Uniform4fv(l.landTintLoc, 1, t);
}

void Upload() {
    ProfScope ps;
    if (g_prof.on) ++g_prof.uploads;
    Linked& l = *g_active;
    if (!l.params.empty()) UploadParams(l);
    if (l.sceneDepth || l.sceneColor || l.nearFarLoc >= 0 || l.viewLoc >= 0 || l.projLoc >= 0 || l.renderScaleLoc >= 0) BindScene(l);
    if (!l.foreign.empty()) UploadForeign(l);
    if (!l.modTex.samplers.empty()) BindModTextures(l);
    if (l.texTagLoc >= 0) UploadTexTag(l);
    if (l.landTintLoc >= 0) UploadLandTint(l);
    const Mirror* m[2] = {};
    for (int s = 0; s < 2; ++s) {
        auto it = g_mirror.find(l.arb[s]);
        if (it != g_mirror.end()) m[s] = &it->second;
    }
    if (l.tintLoc >= 0) UploadTint(l, m[0]);
    uint32_t v0 = m[0] ? m[0]->version : 0, v1 = m[1] ? m[1]->version : 0;
    if (v0 == l.seen[0] && v1 == l.seen[1]) return;
    l.seen[0] = v0;
    l.seen[1] = v1;
    if (g_prof.on) ++g_prof.uploadsChanged;
    for (const Binding& b : l.bindings) {
        const Mirror* mm = b.arb == l.arb[0] ? m[0] : m[1];
        int regs = b.type == kFloatMat4 ? 4 * b.count : b.count;
        if (!mm || mm->v.size() < (b.index + regs) * 4u) continue;
        const float* r = mm->v.data() + b.index * 4;
        if (!logic::Update(l.sent.data() + b.sent, r, SentRegs(b) * 4)) continue;
        if (g_prof.on) ++g_prof.uniformCalls;
        float tmp[4 * 64];
        int n = std::min(b.count, 64);
        switch (b.type) {
        case kFloatMat4:
            // Cg's rows become the GL matrix's columns, so `m * v` in GLSL equals mul(v, m) in Cg.
            g_gl.UniformMatrix4fv(b.loc, std::min(b.count, 16), 0, r);
            break;
        case kFloatVec4:
            g_gl.Uniform4fv(b.loc, n, r);
            break;
        case kFloatVec3:
            for (int i = 0; i < n; ++i) std::copy(r + i * 4, r + i * 4 + 3, tmp + i * 3);
            g_gl.Uniform3fv(b.loc, n, tmp);
            break;
        case kFloatVec2:
            for (int i = 0; i < n; ++i) std::copy(r + i * 4, r + i * 4 + 2, tmp + i * 2);
            g_gl.Uniform2fv(b.loc, n, tmp);
            break;
        case GL_FLOAT:
            for (int i = 0; i < n; ++i) tmp[i] = r[i * 4];
            g_gl.Uniform1fv(b.loc, n, tmp);
            break;
        default:
            break;
        }
    }
}

void ApplyModToggles();

void Update() {
    SyncContext();
    if (g_modDirty) ApplyModToggles();
    src::CGprogram vp = g_cur[0], fp = g_cur[1];
    auto replaced = [](src::CGprogram p) {
        auto it = g_progs.find(p);
        return it != g_progs.end() && it->second.replaced;
    };
    GLuint want = 0;
    Linked* active = nullptr;
    if (vp && fp && g_profileOn[0] && g_profileOn[1] && (replaced(vp) || replaced(fp)) && LoadGl()) {
        auto key = std::make_pair(vp, fp);
        auto it = g_linked.find(key);
        if (it == g_linked.end()) {
            it = g_linked.emplace(key, Link(vp, fp)).first;
            for (src::CGprogram p : {vp, fp})
                if (replaced(p)) g_progs[p].linkedOk = !it->second.failed;
        }
        if (!it->second.failed) {
            want = it->second.program;
            active = &it->second;
        }
    }
    if (want != g_used && g_gl.UseProgram) {
        g_gl.UseProgram(want);
        g_used = want;
    }
    if (active && active != g_active) {
        active->seen[0] = active->seen[1] = ~0u;
        active->modTex.frame = ~0ull;
    }
    g_active = active;
}

void Forget(src::CGprogram p) {
    for (auto it = g_linked.begin(); it != g_linked.end();) {
        if (it->first.first == p || it->first.second == p) {
            if (&it->second == g_active) g_active = nullptr;
            if (it->second.program && g_gl.DeleteProgram && wglGetCurrentContext()) g_gl.DeleteProgram(it->second.program);
            it = g_linked.erase(it);
        } else {
            ++it;
        }
    }
}

void Refresh(const std::string& file, const std::string& entry) {
    std::vector<src::CGprogram> affected;
    for (auto& [p, prog] : g_progs)
        if (src::IEquals(prog.file, file) && prog.entry == entry) {
            prog.replaced = Has(prog.file, prog.entry);
            prog.linkedOk = false;
            affected.push_back(p);
        }
    for (src::CGprogram p : affected) Forget(p);
}

// Script toggles take effect from the render path, where the GL context is current.
void ApplyModToggles() {
    g_modDirty = false;
    std::vector<logic::Pair> changed;
    for (const logic::Pair& p : g_modOff)
        if (!logic::Contains(g_modApplied, p.first, p.second)) changed.push_back(p);
    for (const logic::Pair& p : g_modApplied)
        if (!logic::Contains(g_modOff, p.first, p.second)) changed.push_back(p);
    g_modApplied = g_modOff;
    for (const logic::Pair& p : changed) Refresh(p.first, p.second);
}

void ScanFiles() {
    g_files.clear();
    modfs::Root roots[128];
    int n = modfs::Roots(roots, 128);
    for (int i = 0; i < n; ++i) {
        std::wstring dir = std::wstring(roots[i].dir) + L"\\shaders";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.glsl").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            std::string name = src::Narrow(fd.cFileName), stem = name.substr(0, name.size() - 5);
            size_t dot = stem.rfind('.');
            if (dot == std::string::npos || dot == 0) continue;
            std::string file = stem.substr(0, dot), entry = stem.substr(dot + 1);
            if (file.find('.') == std::string::npos) file += ".cg";
            g_files[Key(file, entry)] = {dir + L"\\" + fd.cFileName, roots[i].id, name};
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

void __cdecl HkEnableProfile(int profile) {
    g_enableProfile(profile);
    if (profile == engine::CgProfile(0)) g_profileOn[0] = true;
    if (profile == engine::CgProfile(1)) g_profileOn[1] = true;
    Update();
}

void __cdecl HkDisableProfile(int profile) {
    g_disableProfile(profile);
    if (profile == engine::CgProfile(0)) g_profileOn[0] = false;
    if (profile == engine::CgProfile(1)) g_profileOn[1] = false;
    Update();
}

int __cdecl HkLatestProfile(int cls) {
    const src::Cg& cg = CgApi();
    if (cls == kCgGlVertex) return cg.ProfileByName("glslv");
    if (cls == kCgGlFragment) return cg.ProfileByName("glslf");
    return g_latestProfile(cls);
}

template <class T>
bool Chain(const char* name, T hook, T* next) {
    return hub::Interpose(name, reinterpret_cast<void*>(hook), reinterpret_cast<void**>(next));
}
}  // namespace

bool Configure(bool enabled, bool profileExperiment) {
    if (profileExperiment) {
        if (mem::HookIAT("cgGL.dll", "cgGLGetLatestProfile", reinterpret_cast<void*>(&HkLatestProfile), reinterpret_cast<void**>(&g_latestProfile)))
            LOG_WARN("[shaders] GlslProfile=1: every Cg program compiles to GLSL (diagnostic only)");
    }
    if (!enabled) return false;
    ScanFiles();
    if (g_files.empty()) return false;
    config::EnsureKey("MirageShaders", "GlslDisabled", "");
    g_disabled = logic::Decode(config::GetString("MirageShaders", "GlslDisabled", ""));
    HMODULE cggl = GetModuleHandleW(L"cgGL.dll");
    g_cgGLGetProgramID = reinterpret_cast<decltype(g_cgGLGetProgramID)>(GetProcAddress(cggl, "cgGLGetProgramID"));
    g_cgGLGetTextureEnum = reinterpret_cast<decltype(g_cgGLGetTextureEnum)>(GetProcAddress(cggl, "cgGLGetTextureEnum"));
    if (!g_cgGLGetProgramID || !hub::Require("MirageShaders")) {
        LOG_WARN("[shaders] GLSL replacements found but the GL hub is unavailable; they stay inactive");
        return false;
    }
    bool ok = Chain("glNamedProgramLocalParameter4fvEXT", &HkPL4fv, &n_pl4fv) &&
              Chain("glNamedProgramLocalParameters4fvEXT", &HkPLs4fv, &n_pls4fv) &&
              Chain("glNamedProgramLocalParameter4fEXT", &HkPL4f, &n_pl4f) &&
              Chain("glProgramLocalParameter4fvARB", &HkL4fv, &n_l4fv) &&
              Chain("glProgramLocalParameters4fvEXT", &HkLs4fv, &n_ls4fv) && Chain("glBindProgramARB", &HkBindArb, &n_bindArb) &&
              Chain("glDrawElements", &HkDrawElements, &n_drawElements) && Chain("glDrawArrays", &HkDrawArrays, &n_drawArrays) &&
              Chain("glDrawRangeElements", &HkDrawRange, &n_drawRange);
    ok = ok && mem::HookIAT("cgGL.dll", "cgGLEnableProfile", reinterpret_cast<void*>(&HkEnableProfile), reinterpret_cast<void**>(&g_enableProfile));
    ok = ok && mem::HookIAT("cgGL.dll", "cgGLDisableProfile", reinterpret_cast<void*>(&HkDisableProfile), reinterpret_cast<void**>(&g_disableProfile));
    if (!ok) {
        LOG_WARN("[shaders] GLSL replacement hooks incomplete; replacements stay inactive");
        return false;
    }
    g_installed = true;
    for (const auto& [key, f] : g_files) LOG_INFO("[shaders] GLSL replacement %s from %s (experimental)", f.name.c_str(), f.owner.c_str());
    return true;
}

bool Installed() { return g_installed; }

bool HasFile(const std::string& file, const std::string& entry) { return g_installed && g_files.count(Key(file, entry)) != 0; }

bool Has(const std::string& file, const std::string& entry) {
    return HasFile(file, entry) && !logic::Contains(g_disabled, file, entry) && !logic::Contains(g_modOff, file, entry);
}

bool SetModEnabled(const std::string& owner, const std::string& file, const std::string& entry, bool on) {
    if (!HasFile(file, entry) || Owner(file, entry) != owner) return false;
    if (logic::Contains(g_modOff, file, entry) == !on) return true;
    g_modOff = logic::SetEnabled(g_modOff, file, entry, on);
    g_modDirty = true;
    LOG_INFO("[shaders] GLSL replacement %s:%s %s by %s", file.c_str(), entry.c_str(), on ? "resumed" : "paused", owner.c_str());
    return true;
}

void Profile(bool on) {
    if (on) {
        g_prof = {};
        g_prof.on = true;
        QueryPerformanceCounter(&g_prof.start);
        return;
    }
    if (!g_prof.on) return;
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    double sec = static_cast<double>(now.QuadPart - g_prof.start.QuadPart) / static_cast<double>(f.QuadPart);
    double ms = static_cast<double>(g_prof.ticks) * 1000.0 / static_cast<double>(f.QuadPart);
    LOG_INFO("[shaders] glslprof over %.2f s: stores=%llu uploads=%llu changed=%llu uniformCalls=%llu cpu=%.3f ms (%.4f ms/s)", sec,
             static_cast<unsigned long long>(g_prof.stores), static_cast<unsigned long long>(g_prof.uploads),
             static_cast<unsigned long long>(g_prof.uploadsChanged), static_cast<unsigned long long>(g_prof.uniformCalls), ms,
             sec > 0 ? ms / sec : 0.0);
    g_prof.on = false;
}

bool IsEnabled(const std::string& file, const std::string& entry) { return !logic::Contains(g_disabled, file, entry); }

bool SetEnabled(const std::string& file, const std::string& entry, bool on) {
    if (!HasFile(file, entry)) return false;
    g_disabled = logic::SetEnabled(g_disabled, file, entry, on);
    config::SetString("MirageShaders", "GlslDisabled", logic::Encode(g_disabled).c_str());
    Refresh(file, entry);
    Update();
    LOG_INFO("[shaders] GLSL replacement %s:%s %s", file.c_str(), entry.c_str(), on ? "enabled" : "disabled");
    return true;
}

void OnCreate(src::CGprogram p, const std::string& file, const std::string& entry, int stage, const std::wstring& vdir) {
    if (!g_installed) return;
    SyncContext();
    Forget(p);
    g_progs[p] = {file, entry, stage, vdir, Has(file, entry), false};
}

void OnBind(src::CGprogram p) {
    SyncContext();  // before g_cur is set, which a reset in Update() would clear again
    auto it = g_progs.find(p);
    if (it == g_progs.end()) return;
    g_cur[it->second.stage] = p;
    Update();
}

void OnFileChanged(const std::wstring& path) {
    if (!g_installed) {
        LOG_INFO("[shaders] %s: GLSL replacements added after start need a restart", src::Narrow(path).c_str());
        return;
    }
    ScanFiles();
    std::vector<src::CGprogram> all;
    for (auto& [p, prog] : g_progs) {
        prog.replaced = Has(prog.file, prog.entry);
        prog.linkedOk = false;
        all.push_back(p);
    }
    for (src::CGprogram p : all) Forget(p);
    Update();
    LOG_INFO("[shaders] GLSL replacements rescanned: %zu files", g_files.size());
}

bool Active(const std::string& file, const std::string& entry) {
    for (const auto& [p, prog] : g_progs)
        if (prog.replaced && prog.linkedOk && src::IEquals(prog.file, file) && prog.entry == entry) return true;
    return false;
}

std::string Owner(const std::string& file, const std::string& entry) {
    auto f = g_files.find(Key(file, entry));
    return f != g_files.end() ? f->second.owner : std::string();
}

uint32_t ActiveCount() {
    uint32_t n = 0;
    for (const auto& [p, prog] : g_progs)
        if (prog.replaced && prog.linkedOk) ++n;
    return n;
}

melange::shaders::TextureResult SetModTexture(const std::string& owner, const std::string& file, const std::string& entryGlob,
                                              const std::string& sampler, unsigned tex) {
    using R = melange::shaders::TextureResult;
    if (!shadertex::ValidSamplerName(sampler)) return R::BadName;
    if (!g_installed) return R::Inactive;
    bool owns = false;
    for (const auto& [key, f] : g_files) {
        const size_t bar = key.find('|');
        if (f.owner == owner && bar != std::string::npos && src::IEquals(key.substr(0, bar), file) && src::Glob(entryGlob, key.substr(bar + 1)))
            owns = true;
    }
    if (!owns) return R::NotOwner;
    SyncContext();  // a texture made in a new context must not be dropped by a reset that comes after it
    if (shadertex::Set(g_modTex, {owner, file, entryGlob, sampler, tex})) {
        ++g_modTexVersion;
        LOG_INFO("[shaders] GLSL %s:%s sampler '%s' %s by %s", file.c_str(), entryGlob.c_str(), sampler.c_str(),
                 tex ? ("= texture " + std::to_string(tex)).c_str() : "unset", owner.c_str());
    }
    return R::Ok;
}

void ForgetModTexture(unsigned tex) {
    g_texAniso.erase(tex);
    if (shadertex::Forget(g_modTex, tex)) ++g_modTexVersion;
}
}  // namespace melange::mirage::shaders::glsl
