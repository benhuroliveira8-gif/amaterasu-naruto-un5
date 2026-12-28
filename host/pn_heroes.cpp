#include "pn_heroes.hpp"
#include "pn_h3texto.hpp"
#include "pn_dialogo.hpp"
#include "pn_ritmo.hpp"
#include "pn_ui.hpp"

#include "../third_party/imgui/imgui.h"
#include "../third_party/imgui/imgui_internal.h"
#include "../third_party/libretro/libretro.h"

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace pn_heroes {

bool (*english)() = [] { return false; };
float (*volume)() = [] { return 1.0f; };
bool (*menu_open)() = [] { return false; };
int (*speed)() = [] { return 1; };
void (*toast)(const std::string &) = [](const std::string &) {};
void (*close_menu)() = [] {};
SDL_AudioDeviceID (*open_audio)(const SDL_AudioSpec &, SDL_AudioSpec &) = [](const SDL_AudioSpec &want, SDL_AudioSpec &have) { return SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0); };
SDL_Window *(*window)() = []() -> SDL_Window * { return nullptr; };

namespace {

namespace fs = std::filesystem;
const char *T(const char *pt, const char *en) { return english() ? en : pt; }

fs::path u8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string text(const fs::path &p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }

// ---------------- opcoes ----------------
struct Settings {
    std::string iso;
    int scale = 0;          // vezes 480x272; 0 = conforme o monitor
    bool smooth = true;     // filtro anisotropico
    bool portuguese = true; // textos do jogo em portugues
    int textures = 2;       // 0 = originais, 1 = suavizadas (xBRZ), 2 = pacote HD
    std::string pack;       // pasta do pacote HD
} g_set;
bool g_loaded = false;
const char *const kIni = "save/heroes3.ini";

void load_settings() {
    if (g_loaded) return;
    g_loaded = true;
    g_set.portuguese = !english();  // primeira vez: conforme o idioma, como no UN5; depois vale a escolha guardada
    std::ifstream f(kIni);
    for (std::string l; std::getline(f, l);) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        const auto e = l.find('=');
        if (e == std::string::npos) continue;
        const std::string k = l.substr(0, e), v = l.substr(e + 1);
        if (k == "iso") g_set.iso = v;
        if (k == "resolucao") g_set.scale = std::clamp(std::atoi(v.c_str()), 0, 8);
        if (k == "texturas") g_set.textures = std::clamp(std::atoi(v.c_str()), 0, 2);
        if (k == "pacote") g_set.pack = v;
        // "portugues=1" da 1.2.0 era gravado sem o jogador escolher: so o 0 vale como escolha
        if (k == "portugues" && v == "0") g_set.portuguese = false;
        if (k == "textos_ptbr") g_set.portuguese = v == "1";
        if (k == "filtro") g_set.smooth = v == "1";
    }
}
void save_settings() {
    std::error_code ec;
    fs::create_directories("save", ec);
    std::ofstream f(kIni, std::ios::binary);
    f << "iso=" << g_set.iso << "\nresolucao=" << g_set.scale << "\nfiltro=" << (g_set.smooth ? 1 : 0) << "\ntextos_ptbr=" << (g_set.portuguese ? 1 : 0) << "\ntexturas=" << g_set.textures << "\npacote=" << g_set.pack << "\n";
}

// ---------------- biblioteca ----------------
struct Core {
    void *lib = nullptr;
    void (*init)() = nullptr, (*deinit)() = nullptr, (*run)() = nullptr, (*unload_game)() = nullptr;
    void (*set_environment)(retro_environment_t) = nullptr;
    void (*set_video_refresh)(retro_video_refresh_t) = nullptr;
    void (*set_audio_sample)(retro_audio_sample_t) = nullptr;
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t) = nullptr;
    void (*set_input_poll)(retro_input_poll_t) = nullptr;
    void (*set_input_state)(retro_input_state_t) = nullptr;
    bool (*load_game)(const retro_game_info *) = nullptr;
    std::size_t (*serialize_size)() = nullptr;
    bool (*serialize)(void *, std::size_t) = nullptr;
    bool (*unserialize)(const void *, std::size_t) = nullptr;
    // nossas, em third_party/ppsspp/amaterasu.patch
    void (*disc)(void (*)(void *, bool (*)(void *, std::uint64_t, std::uint32_t, void *)), const char *) = nullptr;
    void (*disc_part)(std::uint64_t, const void *, std::size_t) = nullptr;
    void (*textures)(const char *, const char *) = nullptr;
    void (*textures_count)(int *, int *) = nullptr;
    void (*hd)(const char *, const char *, const char *) = nullptr;
    void (*hd_stop)() = nullptr;
    void (*hd_count)(int *, int *) = nullptr;
} g_core;

std::string core_path() {
    if (const char *t = std::getenv("PN_HEROES_LIB")) return t;
#ifdef _WIN32
    char *base = SDL_GetBasePath();  // motor/
    const std::string b = base ? base : "";
    SDL_free(base);
    return b + "heroes3\\ppsspp_libretro.dll";
#else
    return "heroes3/ppsspp_libretro.so";
#endif
}
std::string system_dir() { return text(u8(core_path()).parent_path()); }

template <class F> bool sym(F &f, const char *name) {
    f = reinterpret_cast<F>(SDL_LoadFunction(g_core.lib, name));
    return f != nullptr;
}
bool load_core() {
    if (g_core.lib) return true;
    g_core.lib = SDL_LoadObject(core_path().c_str());
    if (!g_core.lib) { std::fprintf(stderr, "[heroes] %s\n", SDL_GetError()); return false; }
    Core &c = g_core;
    return sym(c.init, "retro_init") && sym(c.deinit, "retro_deinit") && sym(c.run, "retro_run") && sym(c.unload_game, "retro_unload_game") &&
           sym(c.set_environment, "retro_set_environment") && sym(c.set_video_refresh, "retro_set_video_refresh") &&
           sym(c.set_audio_sample, "retro_set_audio_sample") && sym(c.set_audio_sample_batch, "retro_set_audio_sample_batch") &&
           sym(c.set_input_poll, "retro_set_input_poll") && sym(c.set_input_state, "retro_set_input_state") && sym(c.load_game, "retro_load_game") &&
           sym(c.serialize_size, "retro_serialize_size") && sym(c.serialize, "retro_serialize") && sym(c.unserialize, "retro_unserialize") &&
           sym(c.disc, "amaterasu_disc") && sym(c.disc_part, "amaterasu_part") && sym(c.textures, "amaterasu_textures") && sym(c.textures_count, "amaterasu_textures_count") &&
           sym(c.hd, "amaterasu_hd") && sym(c.hd_stop, "amaterasu_hd_stop") && sym(c.hd_count, "amaterasu_hd_count");
}

// ---------------- estado ----------------
enum class St { idle, starting, running, closing, failed };
std::atomic<St> g_state{St::idle};
std::thread g_thread;
SDL_Window *g_win = nullptr;
SDL_GLContext g_gl = nullptr;
SDL_AudioDeviceID g_dev = 0;
std::atomic<bool> g_quit{false}, g_paused{false};
std::atomic<std::uint16_t> g_buttons{0};
std::atomic<std::uint16_t> g_stick{0x8080};
std::atomic<int> g_order{0};      // 1 + vaga = salvar, 101 + vaga = carregar
std::atomic<bool> g_core_dead{false};
std::atomic<unsigned> g_frames{0};
std::map<std::string, std::string> g_options;
retro_hw_render_callback g_hw{};
std::string g_sys, g_save, g_error;

std::atomic<bool> g_seen{false};  // ja apareceu alguma imagem que nao e toda preta
std::atomic<bool> g_new_audio{false};
Uint32 g_began = 0;
std::mutex g_pic;                 // ultima imagem pronta
std::condition_variable g_pic_ready;
std::vector<std::uint8_t> g_img;
int g_img_w = 0, g_img_h = 0;
unsigned g_img_seq = 0;

std::string text_file() { const char *t = std::getenv("PN_HEROES_TEXTO"); return t ? t : "traducao/heroes3-pt-br.txt"; }
std::string slot_file(int slot) { return slot < 0 ? "save/heroes3/continuar.sav" : "save/heroes3/ponto" + std::to_string(slot + 1) + ".sav"; }

// ---------------- OpenGL ----------------
struct Gl {
    PFNGLGENFRAMEBUFFERSPROC gen_fb; PFNGLBINDFRAMEBUFFERPROC bind_fb; PFNGLFRAMEBUFFERTEXTURE2DPROC fb_tex;
    PFNGLGENRENDERBUFFERSPROC gen_rb; PFNGLBINDRENDERBUFFERPROC bind_rb; PFNGLRENDERBUFFERSTORAGEPROC rb_store; PFNGLFRAMEBUFFERRENDERBUFFERPROC fb_rb;
    PFNGLGENBUFFERSPROC gen_buf; PFNGLBINDBUFFERPROC bind_buf; PFNGLBUFFERDATAPROC buf_data; PFNGLMAPBUFFERRANGEPROC map; PFNGLUNMAPBUFFERPROC unmap;
    void (APIENTRY *gen_tex)(GLsizei, GLuint *); void (APIENTRY *bind_tex)(GLenum, GLuint);
    void (APIENTRY *tex_image)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (APIENTRY *tex_param)(GLenum, GLenum, GLint); void (APIENTRY *read)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    void (APIENTRY *pixel_store)(GLenum, GLint); void (APIENTRY *get)(GLenum, GLint *);
} gl{};
GLuint g_fbo = 0, g_tex = 0, g_depth = 0, g_pbo[2] = {0, 0};
int g_fb_w = 0, g_fb_h = 0, g_pbo_n = 0, g_pbo_w[2] = {0, 0}, g_pbo_h[2] = {0, 0};

template <class F> bool glf(F &f, const char *n) { f = reinterpret_cast<F>(SDL_GL_GetProcAddress(n)); return f != nullptr; }

bool make_target(int w, int h) {
    if (!(glf(gl.gen_fb, "glGenFramebuffers") && glf(gl.bind_fb, "glBindFramebuffer") && glf(gl.fb_tex, "glFramebufferTexture2D") &&
          glf(gl.gen_rb, "glGenRenderbuffers") && glf(gl.bind_rb, "glBindRenderbuffer") && glf(gl.rb_store, "glRenderbufferStorage") &&
          glf(gl.fb_rb, "glFramebufferRenderbuffer") && glf(gl.gen_buf, "glGenBuffers") && glf(gl.bind_buf, "glBindBuffer") &&
          glf(gl.buf_data, "glBufferData") && glf(gl.map, "glMapBufferRange") && glf(gl.unmap, "glUnmapBuffer") && glf(gl.gen_tex, "glGenTextures") &&
          glf(gl.bind_tex, "glBindTexture") && glf(gl.tex_image, "glTexImage2D") && glf(gl.tex_param, "glTexParameteri") && glf(gl.read, "glReadPixels") &&
          glf(gl.pixel_store, "glPixelStorei") && glf(gl.get, "glGetIntegerv")))
        return false;
    g_fb_w = w; g_fb_h = h;
    gl.gen_tex(1, &g_tex);
    gl.bind_tex(GL_TEXTURE_2D, g_tex);
    gl.tex_image(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl.tex_param(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.tex_param(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.bind_tex(GL_TEXTURE_2D, 0);
    gl.gen_rb(1, &g_depth);
    gl.bind_rb(GL_RENDERBUFFER, g_depth);
    gl.rb_store(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    gl.gen_fb(1, &g_fbo);
    gl.bind_fb(GL_FRAMEBUFFER, g_fbo);
    gl.fb_tex(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_tex, 0);
    gl.fb_rb(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_depth);
    gl.gen_buf(2, g_pbo);
    g_pbo_n = 0;
    g_pbo_w[0] = g_pbo_w[1] = 0;
    return true;
}

void keep_picture(const std::uint8_t *src, int w, int h, int pitch, bool flip, bool bgra) {
    static std::vector<std::uint8_t> next;
    next.resize(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const std::uint8_t *s = src + static_cast<std::size_t>(flip ? h - 1 - y : y) * pitch;
        auto *d = reinterpret_cast<std::uint32_t *>(next.data()) + static_cast<std::size_t>(y) * w;
        const auto *p = reinterpret_cast<const std::uint32_t *>(s);
        if (bgra) for (int x = 0; x < w; ++x) d[x] = 0xFF000000u | (p[x] & 0xFF00u) | ((p[x] & 0xFFu) << 16) | ((p[x] >> 16) & 0xFFu);
        else for (int x = 0; x < w; ++x) d[x] = p[x] | 0xFF000000u;
    }
    if (!g_seen) {
        std::size_t lit = 0, n = 0;
        for (std::size_t i = 0; i + 4 <= next.size(); i += 4 * 997, ++n) lit += next[i] + next[i + 1] + next[i + 2] > 60;
        if (lit * 100 > n) g_seen = true;
    }
    {
        std::lock_guard<std::mutex> lock(g_pic);
        g_img.swap(next);
        g_img_w = w; g_img_h = h;
        ++g_img_seq;
    }
    g_pic_ready.notify_one();
}

void video(const void *data, unsigned w, unsigned h, std::size_t pitch) {
    if (!data || !w || !h) return;
    ++g_frames;
    if (data != RETRO_HW_FRAME_BUFFER_VALID) { keep_picture(static_cast<const std::uint8_t *>(data), static_cast<int>(w), static_cast<int>(h), static_cast<int>(pitch), false, true); return; }
    // Le a imagem com um quadro de atraso (PBO), para nao esperar a placa de video.
    GLint before_fb = 0, before_pack = 0, before_align = 4, before_row = 0;
    gl.get(GL_READ_FRAMEBUFFER_BINDING, &before_fb);
    gl.get(GL_PIXEL_PACK_BUFFER_BINDING, &before_pack);
    gl.get(GL_PACK_ALIGNMENT, &before_align);
    gl.get(GL_PACK_ROW_LENGTH, &before_row);
    gl.bind_fb(GL_READ_FRAMEBUFFER, g_fbo);
    gl.pixel_store(GL_PACK_ALIGNMENT, 4);
    gl.pixel_store(GL_PACK_ROW_LENGTH, 0);
    const int now = g_pbo_n, old = now ^ 1;
    gl.bind_buf(GL_PIXEL_PACK_BUFFER, g_pbo[now]);
    gl.buf_data(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(w) * h * 4, nullptr, GL_STREAM_READ);
    gl.read(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    g_pbo_w[now] = static_cast<int>(w); g_pbo_h[now] = static_cast<int>(h);
    if (g_pbo_w[old]) {
        gl.bind_buf(GL_PIXEL_PACK_BUFFER, g_pbo[old]);
        if (const void *p = gl.map(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(g_pbo_w[old]) * g_pbo_h[old] * 4, GL_MAP_READ_BIT)) {
            keep_picture(static_cast<const std::uint8_t *>(p), g_pbo_w[old], g_pbo_h[old], g_pbo_w[old] * 4, g_hw.bottom_left_origin, false);
            gl.unmap(GL_PIXEL_PACK_BUFFER);
        }
    }
    g_pbo_n = old;
    gl.bind_buf(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(before_pack));
    gl.bind_fb(GL_READ_FRAMEBUFFER, static_cast<GLuint>(before_fb));
    gl.pixel_store(GL_PACK_ALIGNMENT, before_align);
    gl.pixel_store(GL_PACK_ROW_LENGTH, before_row);
}

// ---------------- som e botoes ----------------
constexpr int kRate = 44100;
pn_ritmo::Feed g_feed;
void open_sound() {
    SDL_AudioSpec want{}, have{};
    want.freq = kRate; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
    if (g_dev) SDL_CloseAudioDevice(g_dev);
    g_dev = open_audio(want, have);
    g_feed.reset();
}
std::size_t audio(const std::int16_t *data, std::size_t frames) {
    if (!g_dev || speed() > 1) return frames;
    static std::vector<std::int16_t> scaled;
    scaled.assign(data, data + frames * 2);
    const float v = volume();
    if (v < 0.999f) for (auto &s : scaled) s = static_cast<std::int16_t>(static_cast<float>(s) * v);
    g_feed.push(g_dev, scaled.data(), frames, kRate);
    return frames;
}
void audio_one(std::int16_t, std::int16_t) {}
void input_poll() {}

std::int16_t test_buttons() {  // PN_HEROES_TECLAS="quadro:botao:duracao ...", com o numero do botao do libretro
    static const char *const s = std::getenv("PN_HEROES_TECLAS");
    if (!s) return 0;
    std::int16_t r = 0;
    unsigned f = 0, b = 0, n = 0;
    int used = 0;
    for (const char *p = s; std::sscanf(p, " %u:%u:%u%n", &f, &b, &n, &used) == 3; p += used)
        if (g_frames >= f && g_frames < f + n) r = static_cast<std::int16_t>(r | (1 << b));
    return r;
}
std::int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port != 0) return 0;
    if (device == RETRO_DEVICE_ANALOG) {
        if (index != RETRO_DEVICE_INDEX_ANALOG_LEFT) return 0;
        const std::uint16_t s = g_stick;
        const int v = id == RETRO_DEVICE_ID_ANALOG_X ? s & 0xFF : s >> 8;
        return static_cast<std::int16_t>(std::clamp((v - 128) * 258, -32767, 32767));
    }
    if (device != RETRO_DEVICE_JOYPAD || id != RETRO_DEVICE_ID_JOYPAD_MASK) return 0;
    static constexpr struct { int ps2; unsigned retro; } kMap[] = {
        {0, RETRO_DEVICE_ID_JOYPAD_SELECT}, {3, RETRO_DEVICE_ID_JOYPAD_START}, {4, RETRO_DEVICE_ID_JOYPAD_UP}, {5, RETRO_DEVICE_ID_JOYPAD_RIGHT},
        {6, RETRO_DEVICE_ID_JOYPAD_DOWN}, {7, RETRO_DEVICE_ID_JOYPAD_LEFT}, {8, RETRO_DEVICE_ID_JOYPAD_L}, {9, RETRO_DEVICE_ID_JOYPAD_R},
        {10, RETRO_DEVICE_ID_JOYPAD_L}, {11, RETRO_DEVICE_ID_JOYPAD_R}, {12, RETRO_DEVICE_ID_JOYPAD_X}, {13, RETRO_DEVICE_ID_JOYPAD_A},
        {14, RETRO_DEVICE_ID_JOYPAD_B}, {15, RETRO_DEVICE_ID_JOYPAD_Y}};
    const std::uint16_t b = g_buttons;
    std::int16_t r = test_buttons();
    for (const auto &m : kMap) if (b >> m.ps2 & 1) r = static_cast<std::int16_t>(r | (1 << m.retro));
    return r;
}

// ---------------- conversa com a biblioteca ----------------
void log_line(retro_log_level level, const char *fmt, ...) {
    static const bool all = std::getenv("PN_HEROES_LOG") != nullptr;
    if (level < RETRO_LOG_WARN && !all) return;
    static std::atomic<int> lines{0};
    if (++lines > 2000 && !all) return;  // um jogo em laco nao pode encher o disco
    std::fputs("[ppsspp] ", stderr);
    va_list a;
    va_start(a, fmt);
    std::vfprintf(stderr, fmt, a);
    va_end(a);
}
std::uintptr_t current_fb() { return g_fbo; }
retro_proc_address_t proc_address(const char *name) { return reinterpret_cast<retro_proc_address_t>(SDL_GL_GetProcAddress(name)); }

bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *static_cast<unsigned *>(data) = 2; return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: {
        const auto *o = cmd == RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2 ? static_cast<const retro_core_options_v2 *>(data) : static_cast<const retro_core_options_v2_intl *>(data)->us;
        if (o) for (const auto *d = o->definitions; d && d->key; ++d) if (d->default_value) g_options.emplace(d->key, d->default_value);
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto *v = static_cast<retro_variable *>(data);
        const auto it = v->key ? g_options.find(v->key) : g_options.end();
        v->value = it == g_options.end() ? nullptr : it->second.c_str();
        return v->value != nullptr;
    }
    case RETRO_ENVIRONMENT_SET_VARIABLE: return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *static_cast<bool *>(data) = false; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *static_cast<const retro_pixel_format *>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *static_cast<const char **>(data) = g_sys.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *static_cast<const char **>(data) = g_save.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: static_cast<retro_log_callback *>(data)->log = log_line; return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: return true;
    case RETRO_ENVIRONMENT_GET_FASTFORWARDING: *static_cast<bool *>(data) = speed() > 1; return true;
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER: *static_cast<unsigned *>(data) = RETRO_HW_CONTEXT_OPENGL_CORE; return g_gl != nullptr;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        auto *h = static_cast<retro_hw_render_callback *>(data);
        if (!g_gl || (h->context_type != RETRO_HW_CONTEXT_OPENGL_CORE && h->context_type != RETRO_HW_CONTEXT_OPENGL)) return false;
        h->get_current_framebuffer = current_fb;
        h->get_proc_address = proc_address;
        g_hw = *h;
        return true;
    }
    case RETRO_ENVIRONMENT_SHUTDOWN: g_core_dead = true; return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: std::fprintf(stderr, "[heroes] %s\n", static_cast<const retro_message *>(data)->msg); return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK: return true;
    default: return false;
    }
}

// ---------------- pontos salvos ----------------
bool write_state(int slot) {
    const std::size_t n = g_core.serialize_size();
    std::vector<std::uint8_t> b(n);
    if (!n || !g_core.serialize(b.data(), n)) return false;
    std::error_code ec;
    fs::create_directories("save/heroes3", ec);
    while (b.size() > 16 && b.back() == 0) b.pop_back();  // a folga do fim nao precisa ir para o disco
    const std::uint64_t full = n;
    const std::string path = slot_file(slot), tmp = path + ".novo";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write("PNH3", 4);
        f.write(reinterpret_cast<const char *>(&full), 8);
        f.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
        if (!f) return false;
    }
    fs::rename(tmp, path, ec);
    return !ec;
}
bool read_state(int slot) {
    std::ifstream f(slot_file(slot), std::ios::binary);
    char tag[4] = {};
    std::uint64_t full = 0;
    if (!f.read(tag, 4) || std::memcmp(tag, "PNH3", 4) != 0 || !f.read(reinterpret_cast<char *>(&full), 8) || full > (512u << 20)) return false;
    std::vector<std::uint8_t> b(static_cast<std::size_t>(full), 0);
    f.read(reinterpret_cast<char *>(b.data()), static_cast<std::streamsize>(b.size()));
    return g_core.unserialize(b.data(), b.size());
}
std::atomic<int> g_done{0};  // resultado para avisar na tela: 1 salvou, 2 carregou, -1 / -2 falhou

// ---------------- traducao ----------------
void translate(void *disc, bool (*read)(void *, std::uint64_t, std::uint32_t, void *)) {
    std::string report;
    const bool good = pn_h3texto::build([=](std::uint64_t at, std::uint32_t n, void *out) { return read(disc, at, n, out); },
                                        [](std::uint64_t at, const void *data, std::size_t n) { g_core.disc_part(at, data, n); }, report);
    std::fprintf(stderr, "[heroes] traducao %s: %s\n", good ? "ligada" : "falhou", report.c_str());
}

// ---------------- imagem e texturas ----------------
int picture_scale() {
    if (g_set.scale) return g_set.scale;
    static std::atomic<int> best{4};
    SDL_DisplayMode m{};
    const int d = window() ? SDL_GetWindowDisplayIndex(window()) : 0;
    if (SDL_GetDesktopDisplayMode(std::max(0, d), &m) == 0 && m.h > 0) best = std::clamp((m.h + 271) / 272, 2, 8);
    return best;
}
// A pasta escolhida pode ser a do pacote ou a que contem a pasta com o codigo do jogo.
std::string pack_at(const std::string &base) {
    std::error_code ec;
    if (!base.empty())
        for (const char *sub : {"", "ULES01407", "ULUS10518", "TEXTURES/ULES01407", "TEXTURES/ULUS10518"}) {
            const fs::path p = *sub ? u8(base) / sub : u8(base);
            if (fs::exists(p / "textures.ini", ec)) return text(p);
        }
    return {};
}
std::string pack_dir(const std::string &chosen) {
    for (const std::string &base : {chosen, std::string("texturas/heroes3"), std::string("texturas_heroes3")})
        if (const std::string p = pack_at(base); !p.empty()) return p;
    return {};
}

// ---------------- a thread do Heroes 3 ----------------
void run(std::string iso, bool resume) {
    if (g_gl && SDL_GL_MakeCurrent(g_win, g_gl) != 0) std::fprintf(stderr, "[heroes] %s\n", SDL_GetError());
    const int scale = picture_scale();
    if (g_gl && !make_target(480 * scale, 272 * scale)) { std::fprintf(stderr, "[heroes] OpenGL incompleto\n"); }
    g_core.set_environment(environment);
    g_options["ppsspp_cpu_core"] = "JIT";
    g_options["ppsspp_internal_resolution"] = std::to_string(480 * scale) + "x" + std::to_string(272 * scale);
    g_options["ppsspp_texture_anisotropic_filtering"] = g_set.smooth ? "16x" : "disabled";
    g_options["ppsspp_button_preference"] = "Cross";
    g_options["ppsspp_language"] = std::getenv("PN_HEROES_IDIOMA") ? std::getenv("PN_HEROES_IDIOMA") : g_set.portuguese ? "Portuguese" : "English";
    g_options["ppsspp_backend"] = g_gl ? "opengl" : "none";
    if (!g_gl) g_options["ppsspp_software_rendering"] = "enabled";
    g_core.set_video_refresh(video);
    g_core.set_audio_sample(audio_one);
    g_core.set_audio_sample_batch(audio);
    g_core.set_input_poll(input_poll);
    g_core.set_input_state(input_state);
    // Com a traducao, os dados instalados no cartao (copia do disco em ingles) ficam fora de vista; nada e apagado.
    const bool pt = g_set.portuguese && pn_h3texto::load(text_file()) > 0;
    g_core.disc(pt ? translate : nullptr, pt ? "ULES01407DATA" : nullptr);
    // Texturas: as nossas palavras traduzidas, depois o pacote HD do jogador. O que nao tem par e refeito em 4x aqui mesmo,
    // em segundo plano, e fica guardado em save/heroes3/hd (so o jogo dele, no PC dele).
    const std::string base = g_sys + "/base";  // so o textures.ini, para as chaves das texturas serem sempre as mesmas
    const std::string pack = g_set.textures == 2 ? pack_dir(g_set.pack) : std::string();
    const std::string words = pt && fs::exists("traducao/heroes3/textures.ini") ? "traducao/heroes3" : "";
    g_core.textures(pack.empty() ? base.c_str() : pack.c_str(), words.c_str());
    g_core.hd(g_set.textures ? (g_save + "/hd").c_str() : "", (g_sys + "/hd.modelo").c_str(), words.c_str());
    g_options["ppsspp_texture_replacement"] = "enabled";
    const bool smooth = g_set.textures && pack.empty();  // enquanto a imagem refeita nao fica pronta
    g_options["ppsspp_texture_scaling_type"] = "xbrz";
    g_options["ppsspp_texture_scaling_level"] = std::getenv("PN_HEROES_XBRZ") ? std::getenv("PN_HEROES_XBRZ") : smooth ? "2x" : "disabled";
    g_options["ppsspp_texture_deposterize"] = "disabled";
    std::fprintf(stderr, "[heroes] imagem %dx, texturas %d, pacote '%s'\n", scale, g_set.textures, pack.c_str());
    g_core.init();
    retro_game_info info{};
    info.path = iso.c_str();
    bool ok = g_core.load_game(&info);
    if (ok) {
        if (g_gl && g_hw.context_reset) g_hw.context_reset();
        g_state = St::running;
        SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
        pn_ritmo::Clock clock("Heroes 3");
        bool booted = false;
        while (!g_quit && !g_core_dead) {
            if (g_paused) { if (g_dev) SDL_PauseAudioDevice(g_dev, 1); SDL_Delay(8); clock.reset(); continue; }
            if (g_new_audio.exchange(false)) open_sound();
            if (g_dev) SDL_PauseAudioDevice(g_dev, 0);
            if (g_gl) gl.bind_fb(GL_FRAMEBUFFER, g_fbo);
            g_core.run();
            if (!booted && g_frames > 30) {
                booted = true;
                if (resume && fs::exists(slot_file(-1)) && !read_state(-1)) g_done = -2;
            }
            if (const int o = booted ? g_order.exchange(0) : 0) {
                const bool load = o > 100;
                const bool good = load ? read_state(o - 101) : write_state(o - 1);
                g_done = load ? (good ? 2 : -2) : (good ? 1 : -1);
            }
            const int fast = std::max(1, speed());
            clock.wait(60.0 / 1.001 * fast, fast == 1, [] { return g_quit.load() || g_paused.load(); });
        }
        clock.report();
        int found = 0, missing = 0;
        g_core.textures_count(&found, &missing);
        int made = 0, left = 0;
        g_core.hd_count(&made, &left);
        g_core.hd_stop();
        std::fprintf(stderr, "[heroes] texturas: %d trocadas, %d sem troca; refeitas aqui: %d (faltavam %d)\n", found, missing, made, left);
        if (booted && !g_core_dead) write_state(-1);
        if (g_gl && g_hw.context_destroy) g_hw.context_destroy();
        g_core.unload_game();
    }
    g_core.deinit();
    if (g_gl) SDL_GL_MakeCurrent(g_win, nullptr);
    if (!ok || g_core_dead) g_error = "x";
    g_state = St::closing;
}

// ---------------- abrir e fechar (thread da janela) ----------------
bool heroes_iso(const std::string &path) {
    std::ifstream f(u8(path), std::ios::binary);
    std::vector<char> b(2u << 20);
    f.read(b.data(), static_cast<std::streamsize>(b.size()));
    b.resize(static_cast<std::size_t>(f.gcount()));
    if (b.size() > 4 && (std::memcmp(b.data(), "CISO", 4) == 0 || std::memcmp(b.data(), "MCom", 4) == 0)) return true;  // compactada: a biblioteca confere
    const std::string s(b.begin(), b.end());
    return s.find("ULES-01407") != std::string::npos || s.find("ULUS-10518") != std::string::npos;
}

void start(bool resume) {
    if (g_state != St::idle) return;
    if (!load_core()) { toast(T("Faltam arquivos do Heroes 3 na pasta do jogo.", "Heroes 3 files are missing from the game folder.")); return; }
    std::error_code ec;
    fs::create_directories("save/heroes3", ec);
    g_sys = system_dir();
    g_save = text(fs::absolute("save/heroes3", ec));
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    if (!g_win && !std::getenv("PN_HEROES_SOFT")) g_win = SDL_CreateWindow("Heroes 3", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (g_win) g_gl = SDL_GL_CreateContext(g_win);
    if (g_gl) SDL_GL_MakeCurrent(g_win, nullptr);
    else std::fprintf(stderr, "[heroes] sem OpenGL (%s): desenho pelo processador\n", SDL_GetError());
    open_sound();
    g_new_audio = false;
    g_seen = false;
    g_began = SDL_GetTicks();
    g_quit = false; g_core_dead = false; g_frames = 0; g_order = 0; g_done = 0; g_error.clear(); g_buttons = 0; g_stick = 0x8080; g_paused = false;
    { std::lock_guard<std::mutex> lock(g_pic); g_img_w = g_img_h = 0; }
    g_state = St::starting;
    g_thread = std::thread(run, g_set.iso, resume);
    close_menu();
}
void finish() {
    if (g_thread.joinable()) g_thread.join();
    if (g_gl) { SDL_GL_DeleteContext(g_gl); g_gl = nullptr; }
    if (g_win) { SDL_DestroyWindow(g_win); g_win = nullptr; }
    if (g_dev) { SDL_CloseAudioDevice(g_dev); g_dev = 0; }
    g_hw = {};
    g_state = St::idle;
    if (!g_error.empty()) toast(T("O Heroes 3 não abriu. Confira se a ISO escolhida está completa.", "Heroes 3 did not open. Check that the chosen ISO is complete."));
}

// Procura a ISO nos lugares de sempre (numa thread, uma vez), para o jogador nao precisar apontar.
std::atomic<int> g_search{0};  // 0 = nao procurou, 1 = procurando, 2 = achou, 3 = nao achou
std::string g_found_iso;
void search_iso() {
    if (g_search != 0) return;
    g_search = 1;
    std::vector<fs::path> where = {fs::path("."), fs::path(".."), fs::path("jogo")};
#ifdef _WIN32
    const wchar_t *home = _wgetenv(L"USERPROFILE");
#else
    const char *home = std::getenv("HOME");
#endif
    if (home) for (const char *n : {"Downloads", "Desktop", "Documents", "OneDrive/Desktop", "OneDrive/Documents"}) where.push_back(fs::path(home) / n);
    std::thread([where] {
        std::error_code ec;
        for (const auto &dir : where)
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code e2;
                std::string x = text(it->path().extension());
                for (char &c : x) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (x != ".iso" || !it->is_regular_file(e2) || it->file_size(e2) > (1900ull << 20)) continue;  // UMD: ate 1,8 GB
                if (heroes_iso(text(it->path()))) { g_found_iso = text(fs::absolute(it->path(), e2)); g_search = 2; return; }
            }
        g_search = 3;
    }).detach();
}
void choose_iso(const std::string &p) {
    if (p.empty()) return;
    if (!heroes_iso(p)) { toast(T("Esse arquivo não é o Ultimate Ninja Heroes 3.", "This file is not Ultimate Ninja Heroes 3.")); return; }
    g_set.iso = p;
    save_settings();
    toast(T("ISO do Heroes 3 escolhida", "Heroes 3 ISO selected"));
}

ImTextureData *g_texture = nullptr;
std::vector<ImTextureData *> g_old;
unsigned g_shown = 0;

}  // namespace

bool available() { static const bool a = fs::exists(u8(core_path())); return a; }
bool active() { return g_state != St::idle; }
void input(std::uint16_t b, std::uint8_t lx, std::uint8_t ly) { g_buttons = b; g_stick = static_cast<std::uint16_t>(lx | ly << 8); }
void state(bool load, int slot) {
    if (g_state != St::running) return;
    if (load && !fs::exists(slot_file(slot))) { toast(T("Nada salvo nessa vaga do Heroes 3", "Nothing saved in this Heroes 3 slot")); return; }
    g_order = (load ? 101 : 1) + slot;
}

bool photo(const std::string &path) {
    std::lock_guard<std::mutex> lock(g_pic);
    if (!g_img_w) return false;
    std::ofstream f(u8(path), std::ios::binary);  // BMP simples
    const std::uint32_t w = static_cast<std::uint32_t>(g_img_w), h = static_cast<std::uint32_t>(g_img_h), row = (w * 3 + 3) & ~3u, size = 54 + row * h;
    std::uint8_t head[54] = {'B', 'M'};
    const std::uint32_t v[] = {size, 0, 54, 40, w, h, 1 | 24u << 16, 0, row * h, 2835, 2835, 0, 0};
    std::memcpy(head + 2, v, sizeof v);
    f.write(reinterpret_cast<const char *>(head), 54);
    std::vector<char> line(row);
    for (std::uint32_t y = h; y-- > 0;) {
        const std::uint8_t *p = g_img.data() + static_cast<std::size_t>(y) * w * 4;
        for (std::uint32_t x = 0; x < w; ++x) for (int c = 0; c < 3; ++c) line[x * 3 + static_cast<std::uint32_t>(c)] = static_cast<char>(p[x * 4 + static_cast<std::uint32_t>(2 - c)]);
        f.write(line.data(), row);
    }
    return static_cast<bool>(f);
}

void tick() {
    if (static bool once = false; !once) {  // teste: abre sozinho
        once = true;
        if (const char *t = std::getenv("PN_HEROES")) { load_settings(); g_set.iso = t; if (const char *s = std::getenv("PN_HEROES_ESCALA")) g_set.scale = std::atoi(s); if (const char *s = std::getenv("PN_HEROES_TEXTURAS")) g_set.textures = std::atoi(s); if (const char *s = std::getenv("PN_HEROES_PACOTE")) g_set.pack = s; start(std::getenv("PN_HEROES_CONTINUA") != nullptr); }
    }
    if (g_state == St::idle) return;
    g_paused = menu_open();
    if (g_state == St::closing) { finish(); return; }
    switch (g_done.exchange(0)) {
    case 1: toast(T("Heroes 3: ponto salvo", "Heroes 3: state saved")); break;
    case 2: toast(T("Heroes 3: ponto carregado", "Heroes 3: state loaded")); break;
    case -1: toast(T("Heroes 3: não consegui salvar (disco cheio?)", "Heroes 3: could not save (disk full?)")); break;
    case -2: toast(T("Heroes 3: não consegui carregar esse ponto", "Heroes 3: could not load this state")); break;
    default: break;
    }
}

void shutdown() {
    if (g_state == St::idle) return;
    g_quit = true;
    finish();
}

bool wait_picture(unsigned ms) {
    static unsigned shown = 0;
    static Uint32 at = 0;
    std::unique_lock<std::mutex> lock(g_pic);
    const bool fresh = g_pic_ready.wait_for(lock, std::chrono::milliseconds(ms), [] { return g_img_seq != shown; });
    shown = g_img_seq;
    const Uint32 now = SDL_GetTicks();
    if (fresh || now - at > 30) { at = now; return true; }  // sem imagem nova: so a tela de espera se mexe
    return false;
}

void sound_changed() { if (active()) g_new_audio = true; }

namespace {
void waiting_screen(ImDrawList *d, float w, float h, float a) {
    using namespace pn_ui;
    const auto c = [a](ImU32 col) { ImVec4 v = ImGui::ColorConvertU32ToFloat4(col); v.w *= a; return ImGui::ColorConvertFloat4ToU32(v); };
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(w, h), c(IM_COL32(15, 17, 24, 255)), c(IM_COL32(15, 17, 24, 255)), c(IM_COL32(58, 28, 10, 255)), c(IM_COL32(22, 18, 22, 255)));
    const auto line = [&](const char *t, float size, float y, ImU32 col, bool strong) {
        ImFont *f = strong && bold ? bold : font;
        const float px = size * scale;
        const ImVec2 s = f->CalcTextSizeA(px, 1e6f, 0.0f, t);
        d->AddText(f, px, ImVec2((w - s.x) * 0.5f, y), c(col), t);
    };
    const float y = h * 0.36f;
    line("NARUTO SHIPPUDEN", 17.0f, y - 30.0f * scale, kDim, false);
    line("Ultimate Ninja Heroes 3", 44.0f, y, kText, true);
    line(T("Expansão do modo história do UN5", "The expansion of UN5's story mode"), 19.0f, y + 58.0f * scale, kAccent, false);
    const float t = static_cast<float>(SDL_GetTicks() % 1100) / 1100.0f * 6.2832f, r = 17.0f * scale;
    const ImVec2 m(w * 0.5f, y + 140.0f * scale);
    d->PathArcTo(m, r, 0.0f, 6.2832f, 40); d->PathStroke(c(kLine), 0, 3.5f * scale);
    d->PathArcTo(m, r, t, t + 1.7f, 20); d->PathStroke(c(kAccent), 0, 3.5f * scale);
    line(g_state == St::starting ? T("Abrindo o jogo...", "Opening the game...") : T("Carregando...", "Loading..."), 16.0f, m.y + 34.0f * scale, kDim, false);
}
}  // namespace

void draw(float w, float h) {
    for (auto it = g_old.begin(); it != g_old.end();) {
        if ((*it)->Status == ImTextureStatus_Destroyed) { ImGui::UnregisterUserTexture(*it); (*it)->Pixels = nullptr; IM_DELETE(*it); it = g_old.erase(it); } else ++it;
    }
    auto drop = [] { if (g_texture) { g_texture->UnusedFrames = 10; g_texture->SetStatus(ImTextureStatus_WantDestroy); g_old.push_back(g_texture); g_texture = nullptr; } };
    if (!active()) { drop(); return; }
    ImDrawList *d = ImGui::GetBackgroundDrawList();
    d->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(0, 0, 0, 255));
    static std::vector<std::uint8_t> shown;  // a imagem que a placa de video le; trocada, nao copiada
    static int sw = 0, sh = 0;
    {
        std::lock_guard<std::mutex> lock(g_pic);
        const bool free = !g_texture || g_texture->Status == ImTextureStatus_OK;
        if (g_img_w && g_shown != g_img_seq && free) {
            shown.swap(g_img);
            sw = g_img_w; sh = g_img_h;
            g_shown = g_img_seq;
            if (g_texture && (g_texture->Width != sw || g_texture->Height != sh)) drop();
            if (!g_texture) {
                g_texture = IM_NEW(ImTextureData)();
                g_texture->Format = ImTextureFormat_RGBA32;
                g_texture->Width = sw; g_texture->Height = sh; g_texture->BytesPerPixel = 4;
                g_texture->UseColors = true;
                g_texture->Pixels = shown.data();
                g_texture->SetStatus(ImTextureStatus_WantCreate);
                ImGui::RegisterUserTexture(g_texture);
            } else {
                g_texture->Pixels = shown.data();
                g_texture->UpdateRect = ImTextureRect{0, 0, static_cast<unsigned short>(sw), static_cast<unsigned short>(sh)};
                g_texture->Updates.resize(0);
                g_texture->Updates.push_back(g_texture->UpdateRect);
                g_texture->SetStatus(ImTextureStatus_WantUpdates);
            }
        }
    }
    if (g_texture) {
        const float k = std::min(w / 480.0f, h / 272.0f), iw = 480.0f * k, ih = 272.0f * k, x = (w - iw) * 0.5f, y = (h - ih) * 0.5f;
        d->AddImage(g_texture->GetTexRef(), ImVec2(x, y), ImVec2(x + iw, y + ih));
    }
    // o jogo comeca com a tela preta por alguns segundos: ate a primeira imagem, a tela de espera
    static float veil = 0.0f;
    const bool wait = !g_seen && SDL_GetTicks() - g_began < 40000;
    veil = wait ? 1.0f : std::max(0.0f, veil - ImGui::GetIO().DeltaTime * 3.0f);
    if (veil > 0.0f) waiting_screen(d, w, h, veil);
}

bool ready() { load_settings(); std::error_code ec; return !g_set.iso.empty() && fs::exists(u8(g_set.iso), ec); }
bool has_saved() { std::error_code ec; return fs::exists(slot_file(-1), ec); }
void open(bool resume) { if (ready()) start(resume); }
void leave() { if (g_state == St::running) { g_quit = true; close_menu(); } }
void choose() {
    pn_dialogo::file(window(), english() ? L"Choose your Heroes 3 ISO (PSP)" : L"Escolha a sua ISO do Heroes 3 (PSP)", L"PSP (*.iso, *.cso, *.chd)", L"*.iso;*.cso;*.chd",
                     [](const fs::path &p) { choose_iso(text(p)); });
}

void tab(bool launcher) {
    using namespace pn_ui;
    load_settings();
    if (g_search == 0 && !ready()) search_iso();
    if (g_search == 2) { g_search = 3; if (!ready()) { g_set.iso = g_found_iso; save_settings(); toast(T("Achei a sua ISO do Heroes 3", "Found your Heroes 3 ISO")); } }

    begin_card("abrir");
    chip(T("EXPANSÃO DO MODO HISTÓRIA DO UN5", "EXPANSION OF UN5'S STORY MODE"), kAccent);
    pn_ui::text("Naruto Shippuden: Ultimate Ninja Heroes 3", 24.0f, kText, true);
    pn_ui::text(T("A história do UN5 para antes da luta contra Hidan e Kakuzu. O Heroes 3 reconta o começo do Shippuden e segue adiante: os imortais da Akatsuki, a Aldeia da Lua e o caminho do Sasuke até o Itachi. "
           "É o jogo inteiro, com lutadores, golpes, cenas e vozes próprios, aberto aqui dentro, sem outro programa.",
           "UN5's story stops before the fight against Hidan and Kakuzu. Heroes 3 retells the start of Shippuden and goes on: the immortals of the Akatsuki, the Hidden Moon Village and Sasuke's road to Itachi. "
           "It is the whole game, with its own fighters, moves, scenes and voices, running right here."), 16.0f, kText);
    ImGui::Dummy(ImVec2(0, 3.0f * scale));
    const bool can = ready();
    if (launcher) note(T("Comece o jogo e abra a expansão por aqui, com F1.", "Start the game and open the expansion from here, with F1."));
    else if (active()) {
        ImGui::BeginDisabled(g_state != St::running);
        if (button(T("Continuar no Heroes 3", "Continue in Heroes 3"), Kind::primary)) close_menu();
        ImGui::SameLine();
        if (button(T("Guardar e voltar ao UN5", "Save and return to UN5"))) leave();
        ImGui::EndDisabled();
        note(T("Ao voltar, este ponto fica guardado em \"Continuar\".", "When you go back, this point is kept under \"Continue\"."));
    } else {
        const bool saved = has_saved();
        if (can) {
            if (saved) { if (button(T("Continuar", "Continue"), Kind::primary)) start(true); ImGui::SameLine(); }
            if (button(saved ? T("Abrir do início", "Open from the start") : T("Abrir a expansão", "Open the expansion"), saved ? Kind::normal : Kind::primary)) start(false);
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(pn_dialogo::open());
        if (button(can ? T("Trocar a ISO...", "Change the ISO...") : T("Escolher a ISO do PSP...", "Choose the PSP ISO..."), can ? Kind::normal : Kind::primary)) choose();
        ImGui::EndDisabled();
        if (pn_dialogo::open()) note(T("Escolha o arquivo na janela do Windows que abriu.", "Pick the file in the Windows dialog."));
        else if (can) note(g_set.iso.c_str());
        else note(g_search == 1 ? T("Procurando a ISO nas pastas Downloads, Área de Trabalho e Documentos...", "Looking for the ISO in Downloads, Desktop and Documents...")
                                : T("Use a sua cópia do jogo de PSP, versão europeia (ULES-01407). Ela só é lida, nunca alterada.", "Use your own copy of the PSP game, European version (ULES-01407). It is only read, never changed."));
        if (can && saved && g_set.portuguese)
            note(T("Um ponto guardado antes da tradução continua em inglês: para ver em português, abra do início.", "A point saved before the translation stays in English."));
    }
    end_card();

    begin_card("historia", T("O que a expansão conta", "What the expansion tells"));
    const struct { const char *pt, *en, *pt2, *en2; } chapters[] = {
        {"Shippuden da Folha", "Hidden Leaf Shippuden", "Prólogo, o resgate do Kazekage e o reencontro com Sasuke (a parte que o UN5 também conta), e depois a novidade: Hidan e Kakuzu, os imortais da Akatsuki.",
         "Prologue, the Kazekage rescue and the reunion with Sasuke (also told by UN5), then what is new: Hidan and Kakuzu, the immortals of the Akatsuki."},
        {"A Lenda de Naruto Uzumaki", "The Legend of Naruto Uzumaki", "História inédita, feita para este jogo: Tsukino, a Aldeia da Lua e a falsa Anbu da Folha.", "A story made for this game: Tsukino, the Hidden Moon Village and the false Leaf Anbu."},
        {"A Lenda de Sasuke Uchiha", "The Legend of Sasuke Uchiha", "Sasuke forma o grupo Hebi, enfrenta Deidara e chega até Itachi.", "Sasuke forms Hebi, faces Deidara and reaches Itachi."}};
    int n = 0;
    for (const auto &c : chapters) {
        const std::string t = std::to_string(++n) + ".  " + T(c.pt, c.en);
        ImGui::BeginGroup();
        pn_ui::text(t.c_str(), 17.0f, kText, true);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 6.0f * scale);
        note(T(c.pt2, c.en2));
        ImGui::EndGroup();
    }
    note(T("Lutadores que não existem no UN5: Hidan, Kakuzu, Konan, Pain, Jugo, Karin, Suigetsu, Tobi e Obito.", "Fighters that UN5 does not have: Hidan, Kakuzu, Konan, Pain, Jugo, Karin, Suigetsu, Tobi and Obito."));
    end_card();

    begin_card("como", T("Como funciona", "How it works"));
    note(T("-  A história fica em \"Caminho do Mestre\" (Master Road, em inglês), no menu do Heroes 3.\n"
           "-  O UN5 fica parado enquanto a expansão está aberta e volta exatamente de onde estava.\n"
           "-  São dois jogos: o progresso, os lutadores liberados e os saves de um não passam para o outro.\n"
           "-  F1 abre este menu, F5 salva e F8 carrega o ponto da expansão. O salvar do próprio jogo também funciona.",
           "-  The story is under \"Master Road\", the first option in the Heroes 3 menu.\n"
           "-  UN5 stays paused while the expansion is open and resumes exactly where it was.\n"
           "-  They are two games: progress, unlocked fighters and saves are separate.\n"
           "-  F1 opens this menu, F5 saves and F8 loads the expansion's state. The game's own saving works too."));
    end_card();

    begin_card("imagem", T("Imagem e idioma da expansão", "Expansion picture and language"));
    { Row r(T("Textos em português", "Portuguese text"), T("Histórias, menus, golpes e missões", "Story, menus, moves and missions")); if (toggle("pt", &g_set.portuguese)) save_settings(); }
    {
        Row r(T("Resolução", "Resolution"), nullptr, 0.55f);
        static const int k[5] = {0, 2, 4, 6, 8};
        const char *names[5] = {T("Automática", "Automatic"), "540p", "1080p", "1600p", "4K"};
        int i = 0;
        for (int j = 0; j < 5; ++j) if (g_set.scale == k[j]) i = j;
        if (segments("res", &i, names, 5)) { g_set.scale = k[i]; save_settings(); }
    }
    static std::string found;
    static Uint32 looked = 0;
    if (!looked || SDL_GetTicks() - looked > 2000) { looked = SDL_GetTicks() | 1u; found = pack_dir(g_set.pack); }
    {
        Row r(T("Texturas", "Textures"), g_set.textures == 2 && !found.empty() ? T("Pacote HD encontrado; o que ele não tem é refeito aqui", "HD pack found; what it lacks is remade here") : g_set.textures ? T("Refeitas em HD no seu PC, aos poucos, na primeira vez que aparecem", "Remade in HD on your PC, little by little, the first time they appear") : T("Como no PSP", "Same as on PSP"), 0.55f);
        const char *names[3] = {T("Originais", "Original"), T("HD automático", "Automatic HD"), T("Pacote HD", "HD pack")};
        if (segments("tex", &g_set.textures, names, 3)) save_settings();
    }
    if (g_set.textures == 2) {
        Row r(T("Pasta do pacote HD", "HD pack folder"), found.empty() ? T("Pacote de MESKH4H4 (GitHub), já extraído", "MESKH4H4's pack (GitHub), already extracted") : found.c_str(), 0.55f);
        ImGui::BeginDisabled(pn_dialogo::open());
        if (button(T("Escolher pasta...", "Choose folder..."), Kind::normal, ImVec2(-FLT_MIN, 0)))
            pn_dialogo::folder(window(), english() ? L"HD texture pack folder for Heroes 3" : L"Pasta do pacote de texturas HD do Heroes 3", [](const fs::path &p) {
                if (p.empty()) return;
                if (pack_at(text(p)).empty()) { toast(T("Essa pasta não tem o arquivo textures.ini", "That folder has no textures.ini")); return; }
                g_set.pack = text(p); g_set.textures = 2; looked = 0; save_settings();
                toast(T("Pacote HD do Heroes 3 escolhido", "Heroes 3 HD pack selected"));
            });
        ImGui::EndDisabled();
    }
    { Row r(T("Texturas nítidas de longe", "Sharp textures at a distance"), T("Filtro anisotrópico 16x", "16x anisotropic filtering")); if (toggle("af", &g_set.smooth)) save_settings(); }
    if (active()) note(T("As mudanças valem na próxima vez que a expansão abrir.", "Changes apply the next time the expansion opens."));
    end_card();
}

}  // namespace pn_heroes
