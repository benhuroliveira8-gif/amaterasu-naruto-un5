#include "ps2/pn_tempo.hpp"
#include "pn_quadros.hpp"  // [Projeto N] 120 e 144 fps
#include "pn_smaa.hpp"  // [Projeto N] suavizacao SMAA
#include "../pn_texhash.hpp"  // [Projeto N] texturas HD
#include "pn_texdump.hpp"  // [Projeto N] gravacao de texturas
#include "gpu.hpp"
#include "pn_visual.hpp"  // [Projeto N] efeitos, cores, antes e depois
#include "ps2/disc.hpp"
#include "ps2/pn_clima.hpp"
#include "ps2/pn_modelo.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#include <thread>
#endif

#include <algorithm>
#include <chrono>
#include <array>
#include <bit>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

extern const char kGsShader[];
extern const char kBlitShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace ps2::ipu { bool playing(); }

namespace ps2::gs::gpu {

namespace {

enum Pipeline { kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kRaster, kResolve, kSnapshot, kDecode, kFxDepth, kFxShade, kFxBright, kFxBlur, kFxApply, kAirSun, kAirApply, kAirLeaf, kAirPrint, kAirCopy, kAirFeet, kAirAgain, kWarm, kPipelines };
const char *const kEntryPoints[kPipelines] = {"upload", "copy_read", "copy_write", "load_clut", "display", "raster", "resolve", "snapshot", "decode", "fx_depth", "fx_shade", "fx_bright", "fx_blur", "fx_apply", "air_sun", "air_apply", "air_leaf", "air_print", "air_copy", "air_feet", "air_again", "warm"};

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = 2048;
constexpr std::uint32_t kClutEntries = 512;
constexpr std::uint32_t kPrimWords = 28;
constexpr std::uint32_t kSetupWords = 29;  // [Projeto N] +4: textura HD (deslocamento, tamanho, origem e tamanho da regiao)
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kDecodePrims = 64;

Mode g_mode = Mode::off;
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;

WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
// [Projeto N] desenho por cima da imagem (menu de configuracoes) e escolha do vsync
bool (*g_overlay_wants)() = nullptr;
void (*g_overlay_draw)(WGPUDevice, WGPUQueue, WGPUTextureFormat, WGPURenderPassEncoder, std::uint32_t, std::uint32_t) = nullptr;
bool g_vsync = false;
std::atomic<bool> g_smooth_hold{false};  // menu aberto ou jogo parado: a tela volta a mostrar so as imagens do jogo
std::atomic<int> g_smooth_hz{std::getenv("PN_QUADROS") ? std::atoi(std::getenv("PN_QUADROS")) : 0};  // quadros por segundo na tela; 0 = os do jogo
bool g_has_fifo = true, g_has_fast = false;
WGPUPresentMode g_fast_mode = WGPUPresentMode_Fifo;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
std::uint32_t g_surface_width = 0, g_surface_height = 0;
bool g_surface_hidden = false;
WGPURenderPipeline g_blit = nullptr;
WGPUBindGroup g_blit_group = nullptr;
WGPURenderPipeline g_blit_raw = nullptr;  // [Projeto N] imagem sem escala, entrada do SMAA
WGPUBindGroupLayout g_blit_layout = nullptr;
WGPUTextureView g_blit_smoothed = nullptr;  // imagem do SMAA ligada ao g_blit_group
bool g_smaa_now = false;
std::atomic<bool> g_sharp_shadows{std::getenv("PN_SOMBRA_ANTIGA") == nullptr};
std::atomic<bool> g_aniso{std::getenv("PN_ANISO") != nullptr};               // chao e paredes nitidos de longe
std::atomic<std::uint32_t> g_fx{std::getenv("PN_FX") ? static_cast<std::uint32_t>(std::strtoul(std::getenv("PN_FX"), nullptr, 0)) : 0u};             // efeitos na cena: brilho | sombra nos cantos << 8 | luz de contorno << 16 (0 a 255 cada)
std::mutex g_look_mutex;
Look g_look;
std::atomic<float> g_split{-1.0f};
std::atomic<int> g_before{0};  // 1 = guardar a proxima imagem, 2 = guardada
std::atomic<std::uint32_t> g_before_options{0};
bool g_before_room = false;    // o scratch tem lugar para a imagem de antes
Card g_card;
int g_screen_lines = 1080;
WGPUBuffer g_blit_params = nullptr;
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
bool g_have_previous = false;
std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
// [Projeto N] Tempo da placa por quadro: todos os envios do quadro sao medidos (antes era so o primeiro, e "placa" no log
// dizia 0 ou 1%). O resultado chega dois ou tres quadros depois, sem esperar por ele.
constexpr std::uint32_t kTimedPasses = 96;
struct FrameTimer {
    WGPUQuerySet queries = nullptr;
    WGPUBuffer resolve = nullptr, read = nullptr;
    std::uint32_t used = 0, passes = 0;
    double groups = 0.0;              // grupos mandados, para saber quanto custa cada um
    bool split = false;               // um passe por tipo de tarefa, para saber o que pesa
    std::uint8_t kind[kTimedPasses] = {};
    double load = 0.0;  // trabalho mandado neste quadro
    std::atomic<int> state{0};  // 0 livre, 1 esperando, 2 pronto
} g_timers[4];
int g_timer = -1;  // o deste quadro; -1 = nenhum livre
double g_kind_ms[kPipelines] = {};
std::uint32_t g_kind_frames = 0, g_timed_frames = 0;
double g_gpu_ms_before = 0.0, g_gpu_ms_total = 0.0, g_gpu_ms_last = 0.0;

// [Projeto N] Alivio: quando o quadro que vem nao cabe no tempo da placa, os blocos mais carregados da imagem (fumaca, luzes,
// muita coisa sobreposta) sao desenhados com um ponto para cada 2 x 2. Volta ao normal sozinho.
std::uint64_t g_submits_seen = 0;
struct Relief {
    std::vector<float> drawn;             // trabalho por bloco do quadro que esta sendo montado
    std::vector<std::uint8_t> coarse;     // blocos aliviados neste quadro
    double total = 0.0, spent = 0.0;      // trabalho do quadro inteiro, e o que sobrou depois do alivio
    double rate = 0.0;                    // ms da placa por unidade de trabalho
    double cut = 0.0;                     // parte do trabalho a tirar
    std::uint64_t frames = 0;             // quadros com alivio desde a ultima linha no log
} g_relief;
std::atomic<bool> g_relief_on{true};
constexpr float kCoarseCost = 0.32f;
WGPUDevice g_device = nullptr;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr, g_decoded = nullptr;
// [Projeto N] texturas HD (pacotes do PCSX2) residentes na GPU
struct HdTex {
    std::uint32_t offset = 0, w = 0, h = 0;
    bool requested = false, failed = false;
    bool solid = false;  // opaca em todos os pontos: o que estiver atras dela nao precisa ser pintado
};
WGPUBuffer g_hd = nullptr;
std::unordered_map<std::string, HdTex> g_hd_map;
std::uint64_t g_hd_capacity = 1, g_hd_used = 0, g_hd_most = 1;  // em pontos: reservado, usado e o maximo permitido
std::uint32_t g_hd_cap = 2;
bool g_hd_on = false;
std::uint32_t g_decoded_used = 0;
std::uint32_t g_solids = 0;  // triangulos 3D do quadro: telas de menu e de carregar nao tem
std::uint32_t g_covers = 0;  // desenhos do lote que cobrem o que ha embaixo
// [Projeto N] Por coluna de 64 bytes, a menor parte do GS que nao mistura vizinhos (antes era por pagina de 8 KB): o jogo guarda
// icones e paletas em pedacos de paginas onde
// ja desenhou efeitos, e a pagina inteira ficava valendo como desenhada.
constexpr std::uint32_t kBlocks = kMemorySize / 64;
bool g_rendered[kBlocks] = {};
std::uint8_t g_rendered_page[512] = {};  // quantos blocos de cada pagina
// Os 8 bits de cima de cada palavra (1 = metade de baixo, 2 = metade de cima). Profundidade e cor de 24 bits nao encostam neles, e e la que
// o UN5 guarda fogo, fumaca e areia: valiam como "desenhados" e cada ponto da explosao lia a textura pelo caminho lento
std::uint8_t g_rendered_high[kBlocks] = {};
constexpr std::uint8_t high_bits(std::uint32_t psm) { return psm == 0x1Bu ? 3 : psm == 0x24u ? 1 : psm == 0x2Cu ? 2 : 0; }
void set_rendered(std::uint32_t block, bool on) {
    if (!on) g_rendered_high[block] = 0;
    if (g_rendered[block] == on) return;
    g_rendered[block] = on;
    g_rendered_page[block >> 7] = static_cast<std::uint8_t>(g_rendered_page[block >> 7] + (on ? 1 : -1));
}
// Blocos que o jogo encheu e a placa ainda nao recebeu. A copia certa esta na memoria do GS na CPU; so vai para a placa se algum
// desenho for ler ou gravar ali. Com as texturas ja prontas na placa, quase nenhum precisa ir.
bool g_waiting[kBlocks] = {};
std::uint8_t g_waiting_page[512] = {};
std::uint32_t g_waiting_count = 0;
std::uint64_t g_waiting_version = 1;
bool g_decode = true;
std::uint64_t g_params_size = 0, g_data_size = 0;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};

struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
};

struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;
std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count) {
        if (used + count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 20);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;
std::uint32_t g_clut_slot = 0, g_clut_loads = 0, g_texflushes = 0;

struct Image {
    bool active = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
    bool lazy = false;           // [Projeto N] so na CPU por enquanto
    std::uint64_t lazy_bits = 0;
} g_image;
std::uint32_t g_image_ids = 0;

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

struct Batch {
    std::vector<std::uint32_t> prims;
    std::vector<std::uint32_t> setups;
    std::vector<std::uint32_t> boxes;
    std::uint64_t key = ~0ull;
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
    std::uint32_t texflushes = 0;
    int rx0 = 0, ry0 = 0, rx1 = -2, ry1 = -2;
    Range fb_range, z_range;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u;
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
    bool sun = false;  // clarao e aneis do sol do jogo
} g_setup_cache;
bool g_sun_texture = false;

struct PreOp {
    bool clut = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
    bool whole = false;  // linhas completas
};

bool uploads_overlap(const PreOp &a, const PreOp &b) {
    if (a.image && a.image == b.image) return false;
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
std::vector<Range> g_batch_reads;

int g_tiles_per_row = 128;
std::vector<std::uint32_t> g_tile_count(128 * 128), g_tile_fill(128 * 128);
std::vector<std::uint32_t> g_touched;

WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    case PSMT4: case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

void page_size(std::uint32_t psm, std::uint32_t &pw, std::uint32_t &ph) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: pw = 64; ph = 64; break;
    case PSMT8: pw = 128; ph = 64; break;
    case PSMT4: pw = 128; ph = 128; break;
    default: pw = 64; ph = 32; break;
    }
}

Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(std::min(page(x0, y0), static_cast<std::uint64_t>(bp) * 256), page(x1, y1) + 8192);
    return r;
}

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params_array(const std::uint32_t *values, std::size_t n) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::copy_n(values, std::min(n, record.size()), record.begin());
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}
std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.push_back({p, std::min(groups, 1024u), (groups + 1023) / 1024, param});
}

std::uint32_t g_cache_words = 4u << 20;  // [Projeto N] 16 MB; placa dedicada: 64 MB
std::uint64_t g_cache_frame = 0;         // quadros mostrados
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::uint64_t frame;
};

WGPUBuffer g_cache = nullptr;
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::unordered_map<std::uint64_t, std::uint32_t> g_cache_seen;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = static_cast<std::uint64_t>(n) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
    };
    const std::size_t step = std::max<std::size_t>(8, (n / 64) & ~static_cast<std::size_t>(7));
    std::uint64_t v;
    for (std::size_t i = 0; i + 8 <= n; i += step) {
        std::memcpy(&v, p + i, 8);
        mix(v);
    }
    v = 0;
    std::memcpy(&v, p + n - std::min<std::size_t>(n, 8), std::min<std::size_t>(n, 8));
    mix(v);
    return h;
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto [first, last] = g_cache_index.equal_range(key);
    for (auto it = first; it != last; ++it) {
        CacheEntry &e = *it->second;
        if (e.bytes != n || std::memcmp(g_cache_copy.data() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        e.frame = g_cache_frame;
        offset = e.offset;
        return true;
    }
    return false;
}

// [Projeto N] A fila gira pela memoria. O que esta em uso (ou foi usado nos ultimos quadros) fica onde esta e a escrita pula
// por cima. Antes, quando a memoria dava a volta, cada imagem nova encontrava uma em uso, fechava o trabalho da placa ali mesmo
// e apagava uma imagem que ia fazer falta no quadro seguinte: centenas de envios por quadro, por varios segundos.
bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > g_cache_words / 4) return false;
    const auto forget_front = [] {
        CacheEntry &front = g_cache_ring.front();
        const auto [first, last] = g_cache_index.equal_range(front.key);
        for (auto it = first; it != last; ++it)
            if (it->second == &front) {
                g_cache_index.erase(it);
                break;
            }
        g_cache_ring.pop_front();
    };
    const auto keep_front = [&] {  // continua no lugar; a escrita segue depois dela
        const CacheEntry kept = g_cache_ring.front();
        forget_front();
        g_cache_ring.push_back(kept);
        g_cache_index.emplace(kept.key, &g_cache_ring.back());
        g_cache_head = kept.offset + kept.words;
    };
    for (std::size_t skipped = 0, most = std::min<std::size_t>(g_cache_ring.size(), 64);;) {
        if (g_cache_head + words > g_cache_words) {  // fim da memoria: volta ao comeco
            while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head) {
                const CacheEntry &front = g_cache_ring.front();
                if (front.used != g_serial && front.frame + 8 < g_cache_frame) forget_front();
                else keep_front();
            }
            g_cache_head = 0;
        }
        if (g_cache_ring.empty() || g_cache_ring.front().offset < g_cache_head || g_cache_ring.front().offset >= g_cache_head + words) break;
        const CacheEntry &front = g_cache_ring.front();
        if (front.used != g_serial && front.frame + 8 < g_cache_frame) {
            forget_front();
        } else {
            keep_front();
            if (++skipped >= most) return false;  // quase tudo em uso: esta vai pelo caminho comum
        }
    }
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.data() + offset;
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    wgpuQueueWriteBuffer(g_queue, g_cache, static_cast<std::uint64_t>(offset) * 4, to, static_cast<std::uint64_t>(words) * 4);
    g_cache_ring.push_back({key, offset, words, n, g_serial, g_cache_frame});
    g_cache_index.emplace(key, &g_cache_ring.back());
    g_cache_head += words;
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

struct Span {
    std::int16_t ty, tx0, tx1;
};
std::vector<Span> g_spans;
std::vector<std::uint32_t> g_span_start;

void add_spans(const std::uint32_t *rec, std::uint32_t lo, std::uint32_t hi) {
    const int sc = static_cast<int>(g_scale);
    const int tx0 = static_cast<int>(lo & 0xFFFFu) * sc / 16, ty0 = static_cast<int>(lo >> 16) * sc / 16;
    const int tx1 = (static_cast<int>(hi & 0xFFFFu) * sc + sc - 1) / 16, ty1 = (static_cast<int>(hi >> 16) * sc + sc - 1) / 16;
    const auto whole = [&] {
        for (int ty = ty0; ty <= ty1; ++ty) g_spans.push_back({static_cast<std::int16_t>(ty), static_cast<std::int16_t>(tx0), static_cast<std::int16_t>(tx1)});
    };
    if (rec[1] != 0 || tx1 - tx0 < 2) {
        whole();
        return;
    }
    const double x[3] = {u2f(rec[4]), u2f(rec[6]), u2f(rec[8])}, y[3] = {u2f(rec[5]), u2f(rec[7]), u2f(rec[9])};
    const double inv = u2f(rec[10]);
    static const int kEdges[3][2] = {{1, 2}, {2, 0}, {0, 1}};
    double m[3], q[3];
    int kind[3];
    for (int e = 0; e < 3; ++e) {
        const int a = kEdges[e][0], b = kEdges[e][1];
        const double ca = (y[a] - y[b]) * inv, cb = (x[b] - x[a]) * inv, cc = (x[a] * y[b] - x[b] * y[a]) * inv;
        if (!std::isfinite(ca) || !std::isfinite(cb) || !std::isfinite(cc)) {
            whole();
            return;
        }
        kind[e] = ca > 0.0 ? 1 : ca < 0.0 ? -1 : 0;
        m[e] = kind[e] ? -cb / ca : cb;
        q[e] = kind[e] ? -cc / ca : cc;
    }
    const double span = 16.0 / static_cast<double>(sc);
    for (int ty = ty0; ty <= ty1; ++ty) {
        const double y0 = ty * span - 1.0, y1 = (ty + 1) * span + 1.0;
        double left = -1e30, right = 1e30;
        bool empty = false;
        for (int e = 0; e < 3; ++e) {
            const double a0 = m[e] * y0, a1 = m[e] * y1;
            if (kind[e] == 0) empty = empty || std::max(a0, a1) + q[e] < 0.0;
            else if (kind[e] > 0) left = std::max(left, std::min(a0, a1) + q[e]);
            else right = std::min(right, std::max(a0, a1) + q[e]);
        }
        left -= 1.0;
        right += 1.0;
        if (empty || left > right) continue;
        const int rx0 = std::max(tx0, static_cast<int>(std::floor(std::max(left, -1.0) / span)));
        const int rx1 = std::min(tx1, static_cast<int>(std::floor(std::min(right, 4096.0) / span)));
        if (rx0 <= rx1) g_spans.push_back({static_cast<std::int16_t>(ty), static_cast<std::int16_t>(rx0), static_cast<std::int16_t>(rx1)});
    }
}

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if (rec[1] != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[6], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const float du = (uv[3] - uv[0]) / 16.0f, dv = (uv[4] - uv[1]) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) || std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3])) return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(uv[1], uv[4], f[1], f[3], y) != y) return false;
    const int ox = texel(uv[0], uv[3], f[0], f[2], x0) - x0;
    if (texel(uv[0], uv[3], f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    // A 16-bit sprite reading the other half of its word (x ^ 8, a channel shuffle) reads the copy like any other: nothing
    // makes the pixel holding that half read before this one writes, and PCSX2 too reads a draw's texture as it was before it.
    return ox == 0 && (tpsm == fpsm || (wide(fpsm) && wide(tpsm)));
}

bool read_rect(const std::uint32_t *rec, const std::uint32_t *setup, int &u0, int &v0, int &u1, int &v1) {
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    u0 = v0 = 0;
    u1 = tw - 1;
    v1 = th - 1;
    if (rec[1] != 1 || !(setup[0] & 16u)) return false;
    float uv[6];
    std::memcpy(uv, rec + 15, sizeof uv);
    int a0 = static_cast<int>(std::floor(std::min(uv[0], uv[3]) / 16.0f)) - 1, a1 = static_cast<int>(std::ceil(std::max(uv[0], uv[3]) / 16.0f)) + 1;
    int b0 = static_cast<int>(std::floor(std::min(uv[1], uv[4]) / 16.0f)) - 1, b1 = static_cast<int>(std::ceil(std::max(uv[1], uv[4]) / 16.0f)) + 1;
    const auto clamped = [](std::uint32_t mode, int &lo, int &hi, int size) {
        if (lo >= 0 && hi < size) return true;
        if (mode != 1 || lo + 1 < 0 || hi - 1 >= size) return false;
        lo = std::max(lo, 0);
        hi = std::min(hi, size - 1);
        return true;
    };
    if (!clamped((setup[7] >> 24) & 3u, a0, a1, tw) || !clamped((setup[7] >> 26) & 3u, b0, b1, th)) return false;
    u0 = a0;
    v0 = b0;
    u1 = a1;
    v1 = b1;
    return true;
}

Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

void mark_rendered(const Range &r, std::uint32_t psm) {
    const bool whole = (psm & 0xFu) != 1u;
    for (std::uint64_t at = r.lo & ~8191ull; at < r.hi; at += 8192) {
        const std::uint32_t page = static_cast<std::uint32_t>(at >> 13) & 511u;
        if (whole) std::memset(g_rendered_high + page * 128, 3, 128);
        if (g_rendered_page[page] == 128) continue;
        for (std::uint32_t b = 0; b < 128; ++b) set_rendered(page * 128 + b, true);
    }
}

// chama f(bloco, inteiro) para cada bloco do retangulo; inteiro = o retangulo cobre o bloco todo. f devolve false para parar.
template <typename F>
void each_block(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1, F f) {
    int w = 8, h = 2;
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: w = 16; break;
    case PSMT8: w = 16, h = 4; break;
    case PSMT4: w = 32, h = 4; break;
    default: break;
    }
    const bool solid = psm != PSMCT24 && psm != PSMZ24 && psm != PSMT8H && psm != PSMT4HL && psm != PSMT4HH;
    for (int y = y0 & ~(h - 1); y <= y1; y += h)
        for (int x = x0 & ~(w - 1); x <= x1; x += w)
            if (!f(pn_byte_address(psm, bp, bw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) >> 6, solid && x >= x0 && y >= y0 && x + w - 1 <= x1 && y + h - 1 <= y1)) return;
}

bool rendered(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1, bool any = false) {
    const Range r = pages(bp, bw, psm, x0, y0, x1, y1);
    bool near = false;
    for (std::uint64_t at = r.lo & ~8191ull; at < r.hi && !near; at += 8192) near = g_rendered_page[(at >> 13) & 511u] != 0;
    if (!near) return false;
    bool found = false;
    const std::uint8_t high = high_bits(psm);
    each_block(bp, bw, psm, x0, y0, x1, y1, [&](std::uint32_t block, bool) { return !(found = high && !any ? (g_rendered_high[block] & high) != 0 : g_rendered[block]); });
    return found;
}

// [Projeto N] algum desenho do lote le a imagem (ou a profundidade) que o proprio lote esta gravando, sem passar pela copia?
// [Projeto N] textura nos 8 bits de cima (T8H, T4HL, T4HH) e profundidade ou cor de 24 bits dividem a memoria sem se tocar.
// O UN5 guarda a fumaca e a areia assim, dentro da memoria de profundidade
bool apart(std::uint32_t tex_psm, std::uint32_t target_psm) {
    return (tex_psm == PSMT8H || tex_psm == PSMT4HL || tex_psm == PSMT4HH) && (target_psm & 0xFu) == 1u;
}

struct Decode {
    std::uint32_t setup, offset, words;
};
std::vector<Decode> g_decodes;

void plan_decodes(std::uint32_t prims) {
    Batch &b = g_batch;
    g_decodes.clear();
    if (!g_decode || prims <= kDecodePrims) return;
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    static const int kKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
    for (std::uint32_t i = 0; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u)) continue;
        bool shared = false;
        for (const Decode &d : g_decodes) {
            const std::uint32_t *o = b.setups.data() + d.setup * kSetupWords;
            bool same = (o[0] & 32768u) == (w[0] & 32768u);
            for (int k : kKey) same = same && o[k] == w[k];
            if (same) {
                w[24] = d.offset;
                shared = true;
                break;
            }
        }
        if (shared) continue;
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) continue;
        const std::uint32_t words = 1u << (tw + th);
        if (g_decoded_used + words > kDecodedWords) continue;
        if (g_scale > 1 && rendered(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1)) continue;
        if (w[25] != 0xFFFFFFFFu) continue;  // [Projeto N] usa a textura HD
        w[24] = g_decoded_used;
        g_decodes.push_back({i, g_decoded_used, words});
        g_decoded_used += words;
    }
}

std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi, std::uint32_t &stride, std::uint32_t &run) {
    Batch &b = g_batch;
    lo = hi = stride = run = 0;
    if (g_batch_reads.empty()) return 0;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto written = [&](const Range &t) { return t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi)); };
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || written(t);
    if (!any) return 0;
    std::uint32_t pw, ph;
    page_size(b.fpsm, pw, ph);
    const int per_row = static_cast<int>(std::max<std::uint32_t>(1, b.fbw * 64 / pw));
    const int fx0 = std::max(b.minx, 0) / static_cast<int>(pw), fy0 = std::max(b.miny, 0) / static_cast<int>(ph);
    const int fx1 = b.maxx / static_cast<int>(pw), fy1 = b.maxy / static_cast<int>(ph);
    int px0 = 1 << 30, py0 = 1 << 30, px1 = -1, py1 = -1;
    bool rect = fx1 < per_row;
    Range shared;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        if (!(setup[0] & 2u) || setup[25] != 0xFFFFFFFFu || reads_own_word(rec, setup)) continue;
        int u0, v0, u1, v1;
        read_rect(rec, setup, u0, v0, u1, v1);
        const Range t = region(setup[12], setup[13], setup[14], u0, v0, u1, v1);
        if (b.zwrite && t.overlaps(z.lo, z.hi) && !apart(setup[14], b.zpsm)) {
            shared.add(std::max(t.lo, z.lo), std::min(t.hi, z.hi));
            rect = false;
        }
        if (!t.overlaps(fb.lo, fb.hi)) continue;
        shared.add(std::max(t.lo, fb.lo), std::min(t.hi, fb.hi));
        std::uint32_t tpw, tph;
        page_size(setup[14], tpw, tph);
        if (setup[12] != b.fbp || setup[13] != b.fbw || tpw != pw || tph != ph || u1 / static_cast<int>(pw) >= per_row) {
            rect = false;
            continue;
        }
        const int x0 = std::max(u0 / static_cast<int>(pw), fx0), y0 = std::max(v0 / static_cast<int>(ph), fy0);
        const int x1 = std::min(u1 / static_cast<int>(pw), fx1), y1 = std::min(v1 / static_cast<int>(ph), fy1);
        if (x0 > x1 || y0 > y1) continue;
        px0 = std::min(px0, x0);
        py0 = std::min(py0, y0);
        px1 = std::max(px1, x1);
        py1 = std::max(py1, y1);
    }
    if (shared.lo >= shared.hi) return 0;
    if (rect && px1 >= 0) {
        const std::uint64_t base = static_cast<std::uint64_t>(b.fbp) * 256 + (static_cast<std::uint64_t>(px0) + static_cast<std::uint64_t>(py0) * per_row) * 8192;
        if (base + static_cast<std::uint64_t>(py1 - py0 + 1) * per_row * 8192 <= kMemorySize) {
            lo = static_cast<std::uint32_t>(base / 4);
            run = static_cast<std::uint32_t>(px1 - px0 + 1) * 2048u;
            stride = static_cast<std::uint32_t>(per_row) * 2048u;
            const std::uint32_t rows = static_cast<std::uint32_t>(py1 - py0 + 1);
            hi = lo + (rows - 1) * stride + run;
            const std::uint32_t words = rows * run * g_scale * g_scale;
            dispatch_linear(kSnapshot, words, push_params({lo, words, stride, run}));
            return words;
        }
    }
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    stride = run = hi - lo;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    dispatch_linear(kSnapshot, words, push_params({lo, words, stride, run}));
    return words;
}

void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (!g_profile_out) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i) textured += (b.setups[b.prims[i * kPrimWords] * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(), {prims, tiles, entries, snapshot, b.prims[1], first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}

bool reads_itself(std::uint32_t prims) {
    const Batch &b = g_batch;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    if (b.zte && fb.overlaps(z.lo, z.hi)) return true;
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || t.overlaps(fb.lo, fb.hi) || (b.zwrite && t.overlaps(z.lo, z.hi));
    if (!any) return false;
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        if ((setup[0] & 2u) && setup[25] == 0xFFFFFFFFu && !(apart(setup[14], b.zpsm) && (apart(setup[14], b.fpsm) || !region(setup[12], setup[13], setup[14], 0, 0, (1 << (setup[15] & 0xFFu)) - 1, (1 << (setup[15] >> 8)) - 1).overlaps(fb.lo, fb.hi))) && reads_own_word(rec, setup)) return true;
    }
    return false;
}

std::uint64_t g_batch_id = 0;  // muda a cada lote mandado
void flush_batch() {
    Batch &b = g_batch;
    ++g_batch_id;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    g_touched.clear();
    g_spans.clear();
    g_span_start.resize(prims + 1);
    for (std::uint32_t i = 0; i < prims; ++i) {
        g_span_start[i] = static_cast<std::uint32_t>(g_spans.size());
        add_spans(b.prims.data() + i * kPrimWords, b.boxes[i * 2], b.boxes[i * 2 + 1]);
        for (std::size_t k = g_span_start[i]; k < g_spans.size(); ++k) {
            const Span &sp = g_spans[k];
            std::uint32_t t = static_cast<std::uint32_t>(sp.ty * g_tiles_per_row + sp.tx0);
            for (int tx = sp.tx0; tx <= sp.tx1; ++tx, ++t)
                if (!g_tile_count[t]++) g_touched.push_back(t);
        }
    }
    g_span_start[prims] = static_cast<std::uint32_t>(g_spans.size());
    if (g_scale > 1)  // [Projeto N] F_RT: aqui os lotes anteriores ja marcaram o que desenharam
        for (std::size_t at = 0; at + kSetupWords <= b.setups.size(); at += kSetupWords) {
            std::uint32_t *w = b.setups.data() + at;
            if ((w[0] & 2u) && !(w[0] & 65536u) && w[25] == 0xFFFFFFFFu && rendered(w[12], w[13], w[14], 0, 0, (1 << (w[15] & 0xFFu)) - 1, (1 << (w[15] >> 8)) - 1)) w[0] |= 65536u;
        }
    plan_decodes(prims);
    const std::uint32_t prim_offset = arena_append(b.prims.data(), b.prims.size() * 4);
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    if (!g_decodes.empty()) {  // todas as texturas do lote numa tarefa so
        static std::vector<std::uint32_t> list;
        list.clear();
        std::uint32_t words = 0;
        for (const Decode &d : g_decodes) {
            list.insert(list.end(), {setup_offset + d.setup * kSetupWords, d.offset, words});
            words += d.words;
        }
        const std::uint32_t at = arena_append(list.data(), list.size() * 4);
        dispatch_linear(kDecode, words, push_params({at, static_cast<std::uint32_t>(g_decodes.size()), words}));
    }
    std::uint32_t total = 0;
    for (std::uint32_t t : g_touched) total += g_tile_count[t];
    const std::uint32_t tiles = static_cast<std::uint32_t>(g_touched.size());
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    const std::uint32_t list_offset = tile_offset + tiles * 2 + 2;
    const std::uint32_t list_words = (total + 1) / 2;
    // [Projeto N] alivio: so onde ha profundidade (a cena; nunca os textos e as barras) e cor de 32 ou 24 bits
    bool scene = b.zte && g_scale > 1 && b.fpsm <= 1;
    static const bool no_hold = std::getenv("PN_SEM_GUARDA") != nullptr;
    const bool own = no_hold || reads_itself(prims);
    if (scene) {
        scene = false;
        for (std::size_t at = 0; at + kSetupWords <= b.setups.size() && !scene; at += kSetupWords) scene = (b.setups[at] & 512u) && ((b.setups[at + 7] >> 8) & 3u) >= 2;
    }
    const bool relieve = scene && g_relief.cut > 0.0;
    // a cena de agora ja passou do que a placa aguenta (primeiro quadro de uma explosao): alivia o que ainda falta dela
    const bool late = scene && g_relief_on.load(std::memory_order_relaxed) && g_relief.rate * g_relief.total > 25.0;
    double spent = 0.0;
    std::uint32_t *grown = g_arena.grow(tiles * 2 + 2 + list_words);
    if (list_words) grown[tiles * 2 + 2 + list_words - 1] = 0;
    std::uint32_t cursor = 0;
    for (std::uint32_t i = 0; i < tiles; ++i) {
        const std::uint32_t t = g_touched[i];
        const float load = 4.0f + static_cast<float>(g_tile_count[t]);
        const bool coarse = (relieve && g_relief.coarse[t]) || (late && load > 16.0f);
        if (scene) g_relief.drawn[t] += load;
        g_relief.total += load;
        spent += coarse ? load * kCoarseCost : load;
        grown[i * 2] = (t % static_cast<std::uint32_t>(g_tiles_per_row)) | ((t / static_cast<std::uint32_t>(g_tiles_per_row)) << 16) | (coarse ? 0x8000u : 0u);
        grown[i * 2 + 1] = cursor;
        g_tile_fill[t] = cursor;
        cursor += g_tile_count[t];
    }
    grown[tiles * 2] = 0;
    grown[tiles * 2 + 1] = cursor;
    auto *halves = reinterpret_cast<unsigned char *>(grown + tiles * 2 + 2);
    for (std::uint32_t i = 0; i < prims; ++i) {
        const auto index = static_cast<std::uint16_t>(i);
        for (std::uint32_t k = g_span_start[i]; k < g_span_start[i + 1]; ++k) {
            const Span &sp = g_spans[k];
            std::uint32_t t = static_cast<std::uint32_t>(sp.ty * g_tiles_per_row + sp.tx0);
            for (int tx = sp.tx0; tx <= sp.tx1; ++tx, ++t) std::memcpy(halves + 2u * g_tile_fill[t]++, &index, 2);
        }
    }
    for (std::uint32_t t : g_touched) g_tile_count[t] = 0;
    std::uint32_t snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run;
    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run);
    g_relief.spent += spent;
    static const bool no_skip = std::getenv("PN_SEM_PULO") != nullptr;
    const pn_modelo::Look seen = pn_modelo::look();
    const auto fl = [](float v) { return std::bit_cast<std::uint32_t>(v); };
    const std::uint32_t param = push_params({tile_offset, prim_offset, setup_offset, tiles, list_offset, snapshot_lo, snapshot_hi, snapshot_stride, snapshot_run, (own ? 0u : 1u) | (!own && !no_skip && g_covers >= 48u ? 2u : 0u),
                                             fl(seen.sun[0]), fl(seen.sun[1]), fl(seen.sun[2]), fl(seen.up[0]), fl(seen.up[1]), fl(seen.up[2]), fl(seen.wet), fl(seen.cloud), fl(seen.flash), z_max(b.zpsm)});
    g_covers = 0;
    note_raster(prims, tiles, total, snapshot);
    g_commands.push_back({kRaster, std::min(tiles, 1024u), (tiles + 1023) / 1024, param});
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
    if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
    b.prims.clear();
    b.setups.clear();
    b.boxes.clear();
    g_batch_reads.clear();
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

void batch_ranges() {
    Batch &b = g_batch;
    if (b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy) return;
    b.rx0 = b.minx;
    b.ry0 = b.miny;
    b.rx1 = b.maxx;
    b.ry1 = b.maxy;
    b.fb_range = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    b.z_range = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
}

bool batch_conflict(const Range &r, bool clut) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    batch_ranges();
    if (b.fb_range.overlaps(r.lo, r.hi)) return true;
    if (b.zte && b.z_range.overlaps(r.lo, r.hi)) return true;
    if (!clut)
        for (const Range &t : g_batch_reads)
            if (t.overlaps(r.lo, r.hi)) return true;
    return false;
}

// [Projeto N] Envios de imagem e leituras de paleta que nao dependem um do outro vao juntos. Antes o jogo alternava imagem,
// paleta, imagem, paleta... e cada troca era uma tarefa separada, com a placa parando entre elas.
std::vector<std::uint32_t> g_pre_level;
void emit_pre() {
    const std::size_t n = g_pre.size();
    if (!n) return;
    g_pre_level.assign(n, 0);
    std::uint32_t levels = 0, clut_level = 0;
    for (std::size_t j = 0; j < n; ++j) {
        const PreOp &op = g_pre[j];
        std::uint32_t level = op.clut ? clut_level : 0;  // as paletas formam uma corrente: sempre na ordem
        for (std::size_t i = 0; i < j; ++i) {
            const PreOp &before = g_pre[i];
            if (g_pre_level[i] < level) continue;
            const bool clash = op.clut && before.clut ? false : op.clut || before.clut ? op.range.overlaps(before.range.lo, before.range.hi) : uploads_overlap(before, op);
            if (clash) level = g_pre_level[i] + 1;
        }
        g_pre_level[j] = level;
        if (op.clut) clut_level = level;
        levels = std::max(levels, level + 1);
    }
    for (std::uint32_t level = 0; level < levels; ++level)
        for (const bool clut : {false, true}) {
            std::uint32_t count = 0;
            for (std::size_t j = 0; j < n; ++j) count += g_pre_level[j] == level && g_pre[j].clut == clut;
            if (!count) continue;
            std::uint32_t *records = g_arena.grow(count * 12u);
            const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
            std::uint32_t total = 0, k = 0;
            for (std::size_t j = 0; j < n; ++j) {
                const PreOp &op = g_pre[j];
                if (g_pre_level[j] != level || op.clut != clut) continue;
                std::memcpy(records + k * 12, op.rec, sizeof op.rec);
                if (!clut) {
                    records[k * 12 + 11] = total;
                    total += op.rec[7];
                }
                ++k;
            }
            if (clut) g_commands.push_back({kLoadClut, 1, 1, push_params({offset, count})});
            else dispatch_linear(kUpload, total, push_params({offset, count, total}));
        }
    g_pre.clear();
}

void emit_all() {
    emit_pre();
    flush_batch();
}

void queue_pre(const PreOp &op);

void bring(const Range &r) {  // manda para a placa o que falta neste trecho
    if (!g_waiting_count || r.lo >= r.hi) return;
    const std::uint8_t *const memory = pn_memory();
    for (std::uint64_t at = r.lo & ~8191ull, n = 0; at < r.hi && n < 512; at += 8192, ++n) {
        const std::uint32_t page = static_cast<std::uint32_t>(at >> 13) & 511u;
        if (!g_waiting_page[page]) continue;
        const auto send = [&](std::uint32_t x0, std::uint32_t y0, std::uint32_t w, std::uint32_t h) {
            PreOp op;
            std::uint32_t *to = g_arena.grow(w * h + 2);
            to[w * h] = to[w * h + 1] = 0;
            for (std::uint32_t y = 0; y < h; ++y)
                for (std::uint32_t x = 0; x < w; ++x) std::memcpy(to + y * w + x, memory + address32(page * 32, 1, x0 + x, y0 + y), 4);
            const std::uint32_t rec[11] = {page * 32, 1, PSMCT32, x0, y0, w, 0, w * h, static_cast<std::uint32_t>(to - g_arena.data()), 0, 32};
            std::memcpy(op.rec, rec, sizeof rec);
            op.range.add(static_cast<std::uint64_t>(page) * 8192, static_cast<std::uint64_t>(page + 1) * 8192);
            op.x0 = x0, op.y0 = y0, op.x1 = x0 + w - 1, op.y1 = y0 + h - 1;
            op.whole = true;
            queue_pre(op);
        };
        bool mine[128];
        std::uint32_t count = 0;
        for (std::uint32_t b = 0; b < 128; ++b) {
            bool &w = g_waiting[page * 128 + b];
            mine[b] = w;
            count += w;
            w = false;
        }
        g_waiting_page[page] = 0;
        g_waiting_count -= count;
        if (count >= 16 && !g_rendered_page[page]) {
            send(0, 0, 64, 32);
            continue;
        }
        for (std::uint32_t by = 0; by < 16; ++by)
            for (std::uint32_t bx = 0; bx < 8; ++bx)
                if (mine[(address32(page * 32, 1, bx * 8, by * 2) >> 6) & 127u]) send(bx * 8, by * 2, 8, 2);
    }
}
void bring_all() {
    Range all;
    all.add(0, kMemorySize);
    bring(all);
}

// a imagem que esta chegando pode ficar so na CPU? Sim, se cada bloco dela nunca foi desenhado (nem esta para ser) ou vai ser
// coberto por inteiro
bool can_wait(const Image &im, const Range &where) {
    static const bool off = std::getenv("PN_SEM_ESPERA") != nullptr;
    if (off || !pn_hd::mirror() || where.lo >= where.hi || where.hi > kMemorySize) return false;
    Batch &b = g_batch;
    if (!b.prims.empty()) {
        batch_ranges();
        if (b.fb_range.overlaps(where.lo, where.hi) || (b.zte && b.z_range.overlaps(where.lo, where.hi))) return false;
    }
    bool fine = true;
    each_block(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), static_cast<int>(im.dsax + im.rrw) - 1, static_cast<int>(im.dsay + im.total / im.rrw) - 1,
               [&](std::uint32_t block, bool whole) { return fine = whole || !g_rendered[block]; });
    return fine;
}
void keep_waiting(const Image &im) {
    each_block(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), static_cast<int>(im.dsax + im.rrw) - 1, static_cast<int>(im.dsay + im.total / im.rrw) - 1, [](std::uint32_t block, bool) {
        set_rendered(block, false);
        if (!g_waiting[block]) {
            g_waiting[block] = true;
            ++g_waiting_page[block >> 7];
            ++g_waiting_count;
            ++g_waiting_version;
        }
        return true;
    });
}

void queue_pre(const PreOp &op) {
    if (batch_conflict(op.range, op.clut) || g_pre.size() >= 1024) emit_all();
    // a mesma area ja ia receber outra imagem que ninguem leu: a antiga nao precisa ir
    if (!op.clut)
        for (std::size_t i = g_pre.size(); i-- > 0;) {
            PreOp &old = g_pre[i];
            if (old.clut) {
                if (old.range.overlaps(op.range.lo, op.range.hi)) break;
                continue;
            }
            if (old.image == op.image || !old.range.overlaps(op.range.lo, op.range.hi)) continue;
            const bool covered = op.whole && old.rec[0] == op.rec[0] && old.rec[1] == op.rec[1] && old.rec[2] == op.rec[2] && old.x0 >= op.x0 && old.x1 <= op.x1 && old.y0 >= op.y0 && old.y1 <= op.y1;
            if (!covered) break;
            g_pre.erase(g_pre.begin() + static_cast<std::ptrdiff_t>(i));
        }
    g_pre.push_back(op);
}

void submit(WGPUTextureView present_view);

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits) {
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        bool cached = cache_find(key, bytes, n, offset);
        if (!cached && ++g_cache_seen[key] >= 2) {
            cached = cache_insert(key, bytes, n, offset);
        }
        if (cached) source = 0x80000000u;
        if (g_cache_seen.size() > 65536) g_cache_seen.clear();
    }
    if (!source) offset = arena_append(bytes, n);
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    op.range = region(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1),
                      static_cast<int>(im.dsay + last));
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    op.whole = im.done % im.rrw == 0 && pixels % im.rrw == 0;
    queue_pre(op);
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    if (!im.rrw) return;
    const std::uint8_t high = high_bits(im.dpsm);
    each_block(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), static_cast<int>(im.dsax + im.rrw) - 1, static_cast<int>(im.dsay + im.total / im.rrw) - 1, [high](std::uint32_t block, bool whole) {
        if (whole) set_rendered(block, false);
        else if (high) g_rendered_high[block] &= static_cast<std::uint8_t>(~high);
        return true;
    });
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    std::fprintf(stderr, "[gpu] error %d: %.*s\n", static_cast<int>(type), static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length), message.data);
}

void pump() {
#ifdef __EMSCRIPTEN__
    browser_yield();
    wgpuInstanceProcessEvents(g_instance);
#else
    if (g_device) wgpuDevicePoll(g_device, true, nullptr);
    else wgpuInstanceProcessEvents(g_instance);
#endif
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    return wgpuDeviceCreateBuffer(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    WGPUBindGroupEntry e[9] = {};
    WGPUBuffer buffers[9] = {g_vram, g_tables, g_params, g_data, g_clut, g_scratch, g_cache, g_decoded, g_hd};
    for (int i = 0; i < 9; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 9;
    d.entries = e;
    g_group = wgpuDeviceCreateBindGroup(g_device, &d);
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>(g_arena.size() * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) wgpuBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) wgpuBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

void profile_submit() {
    constexpr std::uint32_t kMax = 2048;
    if (!g_profile_queries) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kMax * 2;
        g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_profile_resolve = make_buffer(kMax * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_profile_read = make_buffer(kMax * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    ensure_capacity();
    wgpuQueueWriteBuffer(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    wgpuQueueWriteBuffer(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderSetPipeline(pass, g_pipelines[c.pipeline]);
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (n) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (n) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
        wait_until(done);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i, kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0), g_commands[i].x, g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        wgpuBufferUnmap(g_profile_read);
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

// Browsers copy writes above about 1 MiB through a slower path, so large uploads go in pieces.
// [Projeto N] Quadros intermediarios: a placa atende na ordem, e uma cena inteira de uma vez segura os quadros do meio. Por isso o
// trabalho vai em fatias de uns 2 ms, no maximo duas na fila, e entre elas o quadro que estiver na hora passa na frente.
double g_group_ms = 4e-4, g_groups = 0.0;
std::atomic<int> g_flying{0};
void (*g_between_hook)() = nullptr;
bool slicing() { return g_between_hook && g_smooth_hz.load(std::memory_order_relaxed) > 0 && !g_smooth_hold.load(std::memory_order_relaxed) && quadros::ready(); }
void track_slice() {
    g_flying.fetch_add(1);
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](auto...) { g_flying.fetch_sub(1); };
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
}
void breathe() {
#ifndef __EMSCRIPTEN__
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        wgpuDevicePoll(g_device, false, nullptr);
        g_between_hook();
        if (g_flying.load() < 2) return;
        if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(60)) {  // nunca prende o jogo
            g_flying = 0;
            return;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(150));
    }
#endif
}

void draw_over(WGPUCommandEncoder enc, WGPUTextureView present_view) {  // [Projeto N] menu e avisos por cima da imagem
    if (!g_overlay_wants || !g_overlay_draw || !g_overlay_wants()) return;
    WGPURenderPassColorAttachment over = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    over.view = present_view;
    over.loadOp = WGPULoadOp_Load;
    over.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor od = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    od.colorAttachmentCount = 1;
    od.colorAttachments = &over;
    WGPURenderPassEncoder op = wgpuCommandEncoderBeginRenderPass(enc, &od);
    g_overlay_draw(g_device, g_queue, g_surface_format, op, g_surface_width, g_surface_height);
    wgpuRenderPassEncoderEnd(op);
    wgpuRenderPassEncoderRelease(op);
}
bool g_offscreen = false;  // [Projeto N] a imagem pronta vai para uma textura (quadros intermediarios), sem o menu por cima
void submit(WGPUTextureView present_view = nullptr) {
    if (g_commands.empty() && !present_view) return;
    const pn_tempo::Scope timer(pn_tempo::submit);
    static const bool no_card = std::getenv("PN_SEM_PLACA") != nullptr;  // teste: so o trabalho do processador
    if (no_card) g_commands.clear();
    if (g_profile_out && !present_view && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to) {
        profile_submit();
        return;
    }
    ensure_capacity();
    wgpuQueueWriteBuffer(g_queue, g_data, 0, g_arena.data(), g_arena.size() * 4);
    wgpuQueueWriteBuffer(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    if (g_timestamps && g_timer < 0)
        for (int i = 0; i < 4 && g_timer < 0; ++i)
            if (g_timers[i].state.load() == 0) g_timer = i, g_timers[i].used = g_timers[i].passes = 0, g_timers[i].split = ++g_timed_frames % 31 == 0;
    FrameTimer *const timing = g_timer >= 0 ? &g_timers[g_timer] : nullptr;
    const bool measure = timing && !g_commands.empty() && timing->used < kTimedPasses;
    if (timing && !g_commands.empty()) ++timing->passes;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    const auto time_pass = [&] {
        writes.querySet = timing->queries;
        writes.beginningOfPassWriteIndex = timing->used * 2;
        writes.endOfPassWriteIndex = timing->used * 2 + 1;
        ++timing->used;
    };
    if (measure) time_pass();
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    Pipeline current = kPipelines;
    ++g_submits;
    pn_tempo::g_tasks.fetch_add(static_cast<std::uint32_t>(g_commands.size()), std::memory_order_relaxed);
    const bool slices = slicing();
    double slice = 0.0;
    for (const Command &c : g_commands) {
        const double groups = static_cast<double>(c.x) * c.y;
        if (c.pipeline != kWarm) g_groups += groups;
        if (slices && slice > 0.0 && (slice + groups) * g_group_ms > 2.0) {
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            WGPUCommandBuffer part = wgpuCommandEncoderFinish(enc, nullptr);
            wgpuQueueSubmit(g_queue, 1, &part);
            wgpuCommandBufferRelease(part);
            wgpuCommandEncoderRelease(enc);
            track_slice();
            breathe();
            enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
            const bool timed = measure && timing->used < kTimedPasses;
            if (timing) ++timing->passes;
            if (timed) time_pass();
            cd.timestampWrites = timed ? &writes : nullptr;
            pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
            current = kPipelines;
            slice = 0.0;
        }
        slice += groups;
        ++g_dispatches[c.pipeline];
        if (c.pipeline != current) {
            if (measure && timing->split && current != kPipelines && timing->used < kTimedPasses) {
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                time_pass();
                pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
            }
            if (measure) timing->kind[timing->used - 1] = static_cast<std::uint8_t>(c.pipeline);
            wgpuComputePassEncoderSetPipeline(pass, g_pipelines[c.pipeline]);
            current = c.pipeline;
        }
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    const bool closes = timing && present_view && timing->used;  // fim do quadro
    if (closes) {
        wgpuCommandEncoderResolveQuerySet(enc, timing->queries, 0, timing->used * 2, timing->resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, timing->resolve, 0, timing->read, 0, timing->used * 16);
    }
    if (present_view && g_smaa_now) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = smaa::input();
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        wgpuRenderPassEncoderSetPipeline(rp, g_blit_raw);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
        smaa::encode(enc);
    }
    if (present_view) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = present_view;
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        const float w = static_cast<float>(g_surface_width), h = static_cast<float>(g_surface_height);
        const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
        const float vw = std::min(w, h * aspect), vh = vw / aspect;
        wgpuRenderPassEncoderSetViewport(rp, (w - vw) * 0.5f, (h - vh) * 0.5f, vw, vh, 0.0f, 1.0f);
        wgpuRenderPassEncoderSetPipeline(rp, g_blit);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_blit_group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
        if (!g_offscreen) draw_over(enc, present_view);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (closes) {
        timing->state = 1;
        timing->load = g_relief.spent;
        timing->groups = g_groups;
        g_groups = 0.0;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *t, void *) { static_cast<FrameTimer *>(t)->state = status == WGPUMapAsyncStatus_Success ? 2 : 0; };
        cb.userdata1 = timing;
        wgpuBufferMapAsync(timing->read, WGPUMapMode_Read, 0, timing->used * 16, cb);
        g_timer = -1;
    }
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

void read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    bool done = false;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        if (status != WGPUMapAsyncStatus_Success) std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        *static_cast<bool *>(flag) = true;
    };
    cb.userdata1 = &done;
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    wait_until(done);
    const void *mapped = wgpuBufferGetConstMappedRange(g_readback, 0, bytes);
    if (mapped) std::memcpy(out, mapped, bytes);
    wgpuBufferUnmap(g_readback);
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = (static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu) | (static_cast<std::uint32_t>(st.fogcol >> 56) << 24);
    w[22] = g_clut_slot;
    if ((attr & 0x10u) && g_scale > 1 && rendered(w[12], w[13], w[14], 0, 0, (1 << (w[15] & 0xFFu)) - 1, (1 << (w[15] >> 8)) - 1)) w[0] |= 65536u;  // [Projeto N] F_RT
    if ((attr & 0x10u) && g_scale > 1 && g_sharp_shadows.load(std::memory_order_relaxed) && ((c.tex0 >> 20) & 0x3Fu) == 1u && (c.tex0 & 0x3FFFu) == 0x3800u && (c.frame & 0x1FFu) == 0) w[0] |= 131072u;  // F_SHARP
    const std::uint32_t kind3 = static_cast<std::uint32_t>(st.prim) & 7u;
    if ((attr & 0x110u) == 0x10u && kind3 >= 3 && kind3 <= 5 && (attr & 0x8u) && g_aniso.load(std::memory_order_relaxed) && !(w[0] & 65536u)) w[0] |= 262144u;  // fogo e fumaca (sem Gouraud) ficam sempre de frente: nao precisam  // F_ANISO: triangulos da cena 3D
    if ((attr & 0x110u) == 0x10u && ((st.fogcol >> 24) & 1u) && ((c.tex0 >> 35) & 3u) == 0) w[0] |= 524288u, w[17] |= static_cast<std::uint32_t>(st.fogcol >> 32) << 8;  // F_PERSON
    if ((attr & 0x10u) && pn_tex::enabled()) {  // [Projeto N] desenho com textura: grava a textura (se veio de um envio do EE)
        const std::uint32_t ptw = w[15] & 0xFFu, pth = w[15] >> 8;
        if (!rendered(w[12], w[13], w[14], 0, 0, (1 << ptw) - 1, (1 << pth) - 1)) pn_tex::on_draw(c.tex0);
    }
    bool opaque = !(attr & 0x10u);
    w[25] = 0xFFFFFFFFu;  // [Projeto N] sem textura HD
    w[26] = 0;
    w[27] = 0;
    w[28] = 0;
    if ((attr & 0x10u) && g_hd_on) {  // [Projeto N] textura com versao HD no pacote: usa a da GPU (ou pede para carregar)
        const std::uint32_t ptw = w[15] & 0xFFu, pth = w[15] >> 8;
        // Pagina que tambem recebeu desenho: so vale para texturas com paleta (icones enviados por cima dos efeitos de luz);
        // o nome e o hash dos texels, entao so casa se for mesmo a textura.
        const std::uint32_t kind = w[14];
        const bool indexed = (kind == 0x13u || kind == 0x14u) && ptw <= 9 && pth <= 9;
        if (indexed || !rendered(w[12], w[13], w[14], 0, 0, (1 << ptw) - 1, (1 << pth) - 1, true)) {
            const std::string *name = pn_hd::cached_name(c.tex0, st.texa, c.clamp);
            if (name && c.alpha == 0x48u) g_sun_texture = name->rfind("1cfcf04bccb3a4bf-", 0) == 0 || name->rfind("f2ea5242ec456aa1-", 0) == 0 || name->rfind("39e1a23ad211bdc9-", 0) == 0;
            if (name) {
                const std::string *better = pn_hd::with_buttons(*name, pn_hd::replacement(*name));
                name = better ? better : indexed && !pn_hd::name_is_stale() ? pn_hd::plain_copy(*name) : nullptr;
            }
            if (name) {
                // retangulo que a imagem HD cobre: a regiao do CLAMP (nomes "-r") ou a textura inteira
                const pn_hd::Region reg = pn_hd::region_for(c.tex0, c.clamp);
                const std::uint32_t rx = reg.hx ? reg.x0 : 0u, ry = reg.hy ? reg.y0 : 0u;
                const std::uint32_t rw = reg.hx ? reg.x1 - reg.x0 : (1u << ptw), rh = reg.hy ? reg.y1 - reg.y0 : (1u << pth);
                HdTex &t = g_hd_map[*name];
                if (t.w) {
                    w[25] = t.offset;
                    w[0] &= ~(65536u | 131072u);  // nao e mais uma imagem desenhada pelo jogo
                    w[26] = t.w | (t.h << 16);
                    w[27] = rx | (ry << 16);
                    w[28] = rw | (rh << 16);
                    opaque = t.solid;
                } else if (!t.requested && !t.failed) {
                    t.requested = true;
                    pn_hd::request(*name, rw, rh, pn_hd::is_plain(*name) ? 1u : g_hd_cap, c.tex0, st.texa, rx, ry);
                }
            }
        }
    }
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    // desenho que cobre por inteiro o que estava embaixo (falta conferir a opacidade dos vertices)
    const std::uint32_t atst = w[7] & 7u, ztst = (w[7] >> 8) & 3u;
    if (opaque && (flags & 512u) && !(flags & (32u | 128u | 1024u)) && (ztst == 1u || ztst == 2u) && !w[4] && (!(flags & 8u) || (c.alpha & 0xFFu) == 0x44u) &&
        (!(flags & 64u) || atst == 1u || (atst == 5u && w[8] <= 128u)) && !(st.scanmsk & 3u) && (!(flags & 2u) || ((c.tex0 >> 35) & 3u) == 0))
        w[0] |= 1048576u;  // F_SOLID
    return flags;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb)) return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.boxes.size() / 2;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const std::uint32_t lo = b.boxes[i * 2], hi = b.boxes[i * 2 + 1];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16))) return true;
    }
    return false;
}

void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

}

Mode mode() { return g_mode; }

bool init(Mode m) {
    if (m == Mode::off) return false;
#ifdef __EMSCRIPTEN__
    g_instance = wgpuCreateInstance(nullptr);
#else
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = WGPUInstanceBackend_Primary;
    if (const char *api = std::getenv("AMATERASU_GPU")) {  // [Projeto N] AMATERASU_GPU=vulkan ou dx12, para contornar problemas de driver
        if (!std::strcmp(api, "vulkan")) extras.backends = WGPUInstanceBackend_Vulkan;
        else if (!std::strcmp(api, "dx12")) extras.backends = WGPUInstanceBackend_DX12;
    }
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    g_instance = wgpuCreateInstance(&id);
#endif
    if (!g_instance) return false;
    WGPUAdapter adapter = nullptr;
    bool adapter_done = false;
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = std::getenv("PS2_GPU_LOW_POWER") ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
    options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowSpontaneous;
    acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView, void *out, void *done) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
        *static_cast<bool *>(done) = true;
    };
    acb.userdata1 = &adapter;
    acb.userdata2 = &adapter_done;
    wgpuInstanceRequestAdapter(g_instance, &options, acb);
    while (!adapter_done) pump();
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter\n");
        return false;
    }
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success) {
        g_card.name.assign(info.device.data ? info.device.data : "", info.device.data ? info.device.length : 0);
        g_card.integrated = info.adapterType == WGPUAdapterType_IntegratedGPU;
        g_card.software = info.adapterType == WGPUAdapterType_CPU;
        std::fprintf(stderr, "[gpu] %.*s (%.*s)%s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, g_card.integrated ? " integrada" : g_card.software ? " por software" : "");
        wgpuAdapterInfoFreeMembers(info);
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(adapter, &supported);
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    const WGPUFeatureName timestamp_feature = WGPUFeatureName_TimestampQuery;
    g_timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (g_timestamps) {
        dd.requiredFeatureCount = 1;
        dd.requiredFeatures = &timestamp_feature;
    }
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
        else std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    wgpuAdapterRequestDevice(adapter, &dd, dcb);
    while (!device_done) pump();
    g_adapter = adapter;
    if (!g_device) return false;
    g_queue = wgpuDeviceGetQueue(g_device);

    if (const char *spec = std::getenv("PS2_GPU_PROFILE")) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec, "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = std::fopen(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
    if (const char *scale = std::getenv("PS2_SCALE")) g_scale = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(scale)), 1u, 5u);  // [Projeto N] ate 5x (4K)
    if (std::getenv("PN_AUTO"))  // [Projeto N] primeira vez: conforme a placa e o monitor
        g_scale = g_card.integrated || g_card.software ? 1u : std::clamp<std::uint32_t>(static_cast<std::uint32_t>((g_screen_lines + 447) / 448), 2u, 4u);
    g_card.scale = g_scale;
    g_copy_words = (1u << 20) * g_scale * g_scale;
    g_tiles_per_row = (2048 * static_cast<int>(g_scale) + 15) / 16;
    g_tile_count.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0);
    g_relief.drawn.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0.0f);
    g_relief.coarse.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0);
    g_tile_fill.assign(static_cast<std::size_t>(g_tiles_per_row) * g_tiles_per_row, 0);
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    if (!g_card.integrated) g_cache_words = 16u << 20;
    if (const char *v = std::getenv("PN_GUARDA_MB")) g_cache_words = static_cast<std::uint32_t>(std::max(1, std::atoi(v))) << 18;  // teste
    g_cache = make_buffer(static_cast<std::uint64_t>(g_cache_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    g_decoded = make_buffer(static_cast<std::uint64_t>(kDecodedWords) * 4, WGPUBufferUsage_Storage);
    {  // [Projeto N] texturas HD: comeca pequeno e cresce conforme o uso. Reservar 1 GB de saida pesava em PC com pouca memoria.
        g_hd_on = pn_hd::mirror();
        std::uint64_t bytes = 16, most = 16;
        if (g_hd_on) {
            WGPULimits lim = WGPU_LIMITS_INIT;
            wgpuDeviceGetLimits(g_device, &lim);
            const std::uint64_t wanted = !pn_hd::has_pack() ? 128ull << 20 : g_card.integrated ? 384ull << 20 : 2ull << 30;
            most = std::min<std::uint64_t>({lim.maxStorageBufferBindingSize, lim.maxBufferSize, wanted}) & ~255ull;
            bytes = std::min<std::uint64_t>(most, pn_hd::has_pack() && !g_card.integrated && !g_card.software ? 1ull << 30 : 16ull << 20);  // crescer no meio da luta copia tudo e engasga
            g_hd_cap = g_scale >= 3 ? 4u : g_scale == 2 ? 2u : 1u;
            if (g_scale == 1 && !g_card.integrated) g_hd_cap = 2;
            if (const char *f = std::getenv("PN_TEX_HD_FATOR")) g_hd_cap = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(f)), 1u, 8u);
            std::fprintf(stderr, "[pn-hd] memoria para texturas: %llu MB agora, ate %llu MB, fator maximo %ux\n", static_cast<unsigned long long>(bytes >> 20), static_cast<unsigned long long>(most >> 20), g_hd_cap);
        }
        g_hd_capacity = bytes / 4;
        g_hd_most = most / 4;
        g_hd = make_buffer(bytes, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
        g_card.reserved = bytes;
    }
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    g_cache_copy.assign(g_cache_words, 0);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (g_timestamps) {
        for (FrameTimer &t : g_timers) {
            WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
            qd.type = WGPUQueryType_Timestamp;
            qd.count = kTimedPasses * 2;
            t.queries = wgpuDeviceCreateQuerySet(g_device, &qd);
            t.resolve = make_buffer(kTimedPasses * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
            t.read = make_buffer(kTimedPasses * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
    }

    WGPUBindGroupLayoutEntry le[9] = {};
    const WGPUBufferBindingType types[9] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage};
    for (int i = 0; i < 9; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 9;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kGsShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    for (int i = 0; i < kPipelines; ++i) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = g_pipeline_layout;
        cd.compute.module = module;
        cd.compute.entryPoint = view(kEntryPoints[i]);
        WGPUConstantEntry constant = WGPU_CONSTANT_ENTRY_INIT;
        constant.key = view("SCALE");
        constant.value = static_cast<double>(g_scale);
        cd.compute.constantCount = 1;
        cd.compute.constants = &constant;
        g_pipelines[i] = wgpuDeviceCreateComputePipeline(g_device, &cd);
        if (!g_pipelines[i]) return false;
    }
    wgpuShaderModuleRelease(module);
    ensure_capacity();
    g_mode = m;
    return true;
}

// [Projeto N] Efeitos na cena 3D (gs.wgsl, fx_*). O jogo desenha o cenario e os personagens, junta o proprio brilho (textura
// 0x3800 cobrindo a tela), desenha os golpes e por ultimo a interface (sprites com UV). Telas sem cena 3D nao passam por aqui.
struct SceneFx {
    int stage = 0;  // 0 cenario, 1 brilho do jogo, 2 golpes, 3 interface
    std::uint32_t fbw = 0, zbp = 0, zpsm = 0, width = 0, height = 0;
    bool air = false, done = false;  // ja entraram nesta cena
    std::uint64_t frame = 0;
} g_scene_fx;

// [Projeto N] Clima do modo historia (pn_clima): luz, nevoa e sol (air_apply) e folhas, areia e fios de vento (air_leaf)
struct Mote {
    float cx, cy, ux, uy, vx, vy, w;  // centro e meios-eixos em pontos da imagem interna; distancia
    std::uint32_t color, shape;
};
float hash01(std::uint32_t n) {
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27d4eb2du;
    n ^= n >> 15;
    return static_cast<float>(n & 0xFFFFFFu) / 16777216.0f;
}

// Pegadas: um retangulo de 8 x 8 pontos por pedaco da tela que a sola pode cobrir; o desenho confere o lugar no mundo ponto a ponto
void footprints(const pn_clima::Scene &s, std::array<std::uint32_t, 60> p) {
    static std::array<pn_clima::Print, 160> prints;
    const std::size_t n = pn_clima::prints(prints.data(), prints.size());
    if (!n) return;
    const float scale = static_cast<float>(g_scale), width = 512.0f * scale, height = static_cast<float>(p[4]) * scale;
    const auto along = [&](int axis, const float *v) { return s.view[axis][0] * v[0] + s.view[axis][1] * v[1] + s.view[axis][2] * v[2]; };
    static std::vector<std::uint32_t> items;
    items.clear();
    std::uint32_t *to = g_arena.grow(n * 9);
    const auto first = static_cast<std::uint32_t>(to - g_arena.data());
    for (std::size_t i = 0; i < n; ++i) {
        const pn_clima::Print &m = prints[i];
        const float rel[3] = {m.at[0] - s.eye[0], m.at[1] - s.eye[1], m.at[2] - s.eye[2]}, w = along(2, rel), age = s.time - m.born;
        const float alpha = std::clamp((26.0f - age) / 12.0f, 0.0f, 1.0f) * std::clamp((2600.0f - w) / 900.0f, 0.0f, 1.0f);
        const float record[8] = {m.at[0], m.at[1], m.at[2], m.front[0], m.front[1], alpha, m.side, 0.0f};
        std::memcpy(to + i * 9, record, sizeof record);
        to[i * 9 + 8] = 3;
        if (w < 60.0f || alpha <= 0.0f || age < -1.0f) continue;
        const float x = 256.0f * scale + along(0, rel) * s.scale[0] / w * scale, y = height * 0.5f + along(1, rel) * s.scale[1] / w * scale;
        const float rx = 19.0f * s.scale[0] / w * scale + 1.0f, ry = 19.0f * s.scale[1] / w * scale + 1.0f;
        const float x0 = std::max(0.0f, x - rx), x1 = std::min(width - 1.0f, x + rx), y0 = std::max(0.0f, y - ry), y1 = std::min(height - 1.0f, y + ry);
        if (x0 > x1 || y0 > y1) continue;
        for (int b = static_cast<int>(y0) / 8; b <= static_cast<int>(y1) / 8; ++b)
            for (int a = static_cast<int>(x0) / 8; a <= static_cast<int>(x1) / 8; ++a)
                items.push_back(first + static_cast<std::uint32_t>(i) * 9), items.push_back(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b) << 16);
    }
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(items.size() / 2, 32768 * 4));
    if (!count) return;
    std::uint32_t *list = g_arena.grow(count * 2);
    std::memcpy(list, items.data(), count * 8);
    p[17] = static_cast<std::uint32_t>(list - g_arena.data());  // aqui 17 e 16 sao a lista; o resto e igual ao air_apply
    p[16] = count;
    g_commands.push_back({kAirPrint, std::min(count, 32768u), (count + 32767) / 32768, push_params_array(p.data(), p.size())});
}

struct AirLook {
    std::array<float, 3> dark, bright, mist, top;  // tom dos escuros, tom dos claros, nevoa, alto do ceu
    float contrast, sky;                           // sky: quanto o ceu muda
};
constexpr AirLook kLooks[8] = {
    {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {0.9f, 0.9f, 0.9f}, {0.5f, 0.5f, 0.8f}, 0.0f, 0.0f},
    {{0.94f, 0.94f, 1.01f}, {1.03f, 1.00f, 0.94f}, {0.88f, 0.76f, 0.62f}, {0.50f, 0.58f, 0.80f}, 0.08f, 0.55f},  // vila
    {{0.97f, 0.98f, 1.00f}, {1.03f, 1.00f, 0.93f}, {0.80f, 0.79f, 0.62f}, {0.50f, 0.58f, 0.80f}, 0.06f, 0.55f},  // mata
    {{0.94f, 0.93f, 1.00f}, {1.00f, 0.98f, 0.94f}, {0.86f, 0.71f, 0.53f}, {0.52f, 0.58f, 0.76f}, 0.08f, 0.60f},  // deserto
    {{0.97f, 0.97f, 1.01f}, {1.03f, 1.00f, 0.94f}, {0.86f, 0.78f, 0.64f}, {0.50f, 0.58f, 0.80f}, 0.08f, 0.55f},  // campo
    {{0.98f, 1.02f, 1.12f}, {1.02f, 1.02f, 1.00f}, {0.34f, 0.40f, 0.50f}, {0.20f, 0.24f, 0.34f}, 0.12f, 0.30f},  // gruta
    {{0.92f, 1.00f, 1.20f}, {0.94f, 1.00f, 1.12f}, {0.24f, 0.32f, 0.52f}, {0.12f, 0.16f, 0.34f}, 0.12f, 0.45f},  // noite
    {{0.96f, 0.95f, 0.98f}, {1.03f, 1.00f, 0.94f}, {0.82f, 0.74f, 0.62f}, {0.56f, 0.60f, 0.76f}, 0.10f, 0.45f},  // sala
};

// {quantos, x, y, z, idade...}: os passos dos ultimos 2 segundos, em relacao a camera
std::uint32_t puddle_steps(const pn_clima::Scene &s) {
    static std::array<pn_clima::Print, 160> all;
    const std::size_t n = pn_clima::prints(all.data(), all.size());
    std::array<std::array<float, 4>, 14> near{};
    std::uint32_t count = 0;
    for (std::size_t i = 0; i < n && count < near.size(); ++i) {
        const float age = s.time - all[i].born;
        const float d[3] = {all[i].at[0] - s.eye[0], all[i].at[1] - s.eye[1], all[i].at[2] - s.eye[2]};
        if (age < 0.0f || age > 2.0f || d[0] * d[0] + d[1] * d[1] > 1800.0f * 1800.0f) continue;
        near[count++] = {all[i].at[0], all[i].at[1], all[i].at[2], age};
    }
    if (!count) return 0u;
    std::uint32_t *to = g_arena.grow(1 + count * 4);
    to[0] = count;
    std::memcpy(to + 1, near.data(), count * 16);
    return static_cast<std::uint32_t>(to - g_arena.data());
}
std::array<std::uint32_t, 60> g_air_params{};  // os do clima deste quadro, para a grama na frente dos personagens
bool g_air_grass = false, g_people = false;  // g_people: ja ha personagem desenhado nesta cena
void climate(std::uint32_t fpsm) {
    const pn_clima::Scene &s = pn_clima::scene();
    const SceneFx &f = g_scene_fx;
    if (!s.kind || s.strength <= 0.0f || f.zpsm > 1 + 0x30u || f.width != 512u) return;
    // cena montada em duas partes no mesmo quadro (acontece nas conversas): a nevoa entra uma vez so
    static float last = -1.0f;
    if (s.time == last) return;
    last = s.time;
    using V = std::array<float, 3>;
    const auto dot = [](const V &a, const V &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const V right{s.view[0][0], s.view[0][1], s.view[0][2]}, down{s.view[1][0], s.view[1][1], s.view[1][2]}, front{s.view[2][0], s.view[2][1], s.view[2][2]};
    const float scale = static_cast<float>(g_scale), t = s.time;
    const bool desert = s.kind == pn_clima::desert;
    emit_all();

    const float light = pn_clima::light(), blow = pn_clima::wind();
    std::array<std::uint32_t, 60> p{0u, f.fbw, fpsm, f.width, f.height, f.zbp, f.zpsm, s.kind};
    const auto put = [&](std::size_t i, float v) { p[i] = std::bit_cast<std::uint32_t>(v); };
    {
        const bool open = s.kind <= pn_clima::field;  // ao ar livre e de dia: tem sol
        // na luta a camera olha para +y; no modo historia o sol combina com as sombras do chao
        const float elevation = s.fight ? 0.115f : 0.130f, turn = s.fight ? 1.571f + 0.20f : -1.30f;  // sol baixo, dentro do que a camera do jogo ve, no mesmo lado do mundo em todos os mapas
        const V sun{std::cos(elevation) * std::cos(turn), std::cos(elevation) * std::sin(turn), std::sin(elevation)};
        AirLook look = kLooks[s.kind & 7u];
        V rays{1.0f, 0.86f, 0.56f};
        const float gold = pn_clima::golden() && open && s.fight != 2 ? 1.0f - s.cloud : 0.0f;
        if (gold > 0.0f) {  // fim de tarde, como nos videos: horizonte laranja, alto do ceu azul-violeta, claros quentes
            const AirLook late = desert ? AirLook{{0.98f, 0.90f, 0.96f}, {1.10f, 0.99f, 0.82f}, {0.97f, 0.66f, 0.38f}, {0.42f, 0.44f, 0.66f}, 0.12f, 0.78f}
                                        : AirLook{{0.95f, 0.95f, 1.03f}, {1.08f, 1.01f, 0.90f}, {0.95f, 0.70f, 0.47f}, {0.38f, 0.46f, 0.74f}, 0.17f, 0.74f};
            const auto blend = [&](float a, float b) { return a + (b - a) * gold; };
            for (std::size_t i = 0; i < 3; ++i) look.dark[i] = blend(look.dark[i], late.dark[i]), look.bright[i] = blend(look.bright[i], late.bright[i]), look.mist[i] = blend(look.mist[i], late.mist[i]), look.top[i] = blend(look.top[i], late.top[i]);
            look.contrast = blend(look.contrast, late.contrast), look.sky = blend(look.sky, late.sky);
            rays = {1.0f, 0.78f, 0.42f};
        }
        put(31, gold * (s.fight ? 0.55f : 1.0f));
        if (s.cloud > 0.0f) {  // ceu fechado: luz fria e sem sol
            const AirLook wet = s.kind == pn_clima::night ? AirLook{{0.84f, 0.94f, 1.12f}, {0.84f, 0.92f, 1.06f}, {0.20f, 0.26f, 0.38f}, {0.12f, 0.15f, 0.26f}, 0.10f, 0.35f}
                                                          : AirLook{{0.80f, 0.86f, 0.97f}, {0.80f, 0.84f, 0.90f}, {0.50f, 0.54f, 0.59f}, {0.38f, 0.42f, 0.48f}, 0.10f, 0.30f};
            const auto blend = [&](float a, float b) { return a + (b - a) * s.cloud; };
            for (std::size_t i = 0; i < 3; ++i) look.dark[i] = blend(look.dark[i], wet.dark[i]), look.bright[i] = blend(look.bright[i], wet.bright[i]), look.mist[i] = blend(look.mist[i], wet.mist[i]), look.top[i] = blend(look.top[i], wet.top[i]);
            look.contrast = blend(look.contrast, wet.contrast), look.sky = blend(look.sky, wet.sky);
        }
        const V &mist = look.mist;
        const float ahead = dot(sun, front);
        const float sx = ahead > 0.02f ? 256.0f + s.scale[0] * dot(sun, right) / ahead : -9999.0f, sy = ahead > 0.02f ? 224.0f + s.scale[1] * dot(sun, down) / ahead : -9999.0f;
        // some aos poucos quando sai do quadro
        const float out = std::max({0.0f, -sx, sx - 512.0f}) / 480.0f + std::max({0.0f, -sy, sy - 448.0f}) / 400.0f;
        const float shown = open && s.fight != 2 && ahead > 0.02f ? std::clamp(1.0f - out, 0.0f, 1.0f) * std::max(0.0f, 1.0f - s.cloud * 1.8f) : 0.0f;
        put(23, s.rain), put(35, s.cloud), put(39, s.wet), put(43, s.flash);
        if (s.flash > 0.0f) put(32, std::cos(s.bolt)), put(33, std::sin(s.bolt)), put(34, 0.0f);  // com o ceu fechado nao ha sol: a direcao serve ao raio
        // agua: altura, e a lista dos pes que estao sobre ela
        put(56, s.water);
        put(58, s.bed);
        p[57] = 0u;
        if (s.feet_count) {
            std::uint32_t *to = g_arena.grow(1 + s.feet_count * 4);
            to[0] = s.feet_count;
            std::memcpy(to + 1, s.feet, s.feet_count * 16);
            p[57] = static_cast<std::uint32_t>(to - g_arena.data());
        }
        const bool river = s.water > -1.0e8f;
        if (!desert) p[11] = s.wet > 0.05f || river ? puddle_steps(s) : 0u;  // passos recentes, para a agua se mexer
        put(27, s.kind == pn_clima::village || s.kind == pn_clima::forest || s.kind == pn_clima::field || s.kind == pn_clima::night ? pn_clima::grass() : 0.0f);
        put(12, s.turf); put(13, s.strength * light * (s.fight ? 0.80f : 1.0f)); put(14, sx); put(15, sy); put(16, shown); put(17, t); put(18, s.scale[0]); put(19, s.scale[1]);
        for (std::size_t i = 0; i < 3; ++i) put(20 + i, right[i]), put(24 + i, down[i]), put(28 + i, front[i]), put(32 + i, sun[i]), put(36 + i, mist[i]), put(40 + i, rays[i]), put(44 + i, look.dark[i]), put(48 + i, look.bright[i]), put(52 + i, look.top[i]);
        put(47, look.contrast), put(51, look.sky), put(55, s.fight ? 0.45f : 1.0f);
        put(8, s.eye[0]), put(9, s.eye[1]), put(10, s.eye[2]);
        if (desert) put(11, blow * (s.fight ? 0.50f : 1.0f));  // tempestade de areia
        if (desert) footprints(s, p);
    }
    if (light > 0.0f || s.cloud > 0.0f || s.wet > 0.0f || s.water > -1.0e8f || (desert && blow > 0.0f)) {
        const float shown = std::bit_cast<float>(p[16]);
        const std::uint32_t at = push_params_array(p.data(), p.size());
        if (shown > 0.0f) g_commands.push_back({kAirSun, (f.width / 2 + 7) / 8, (f.height / 2 + 7) / 8, at});
        if (s.cloud > 0.0f || s.wet > 0.0f || s.water > -1.0e8f || std::bit_cast<float>(p[27]) > 0.0f) g_commands.push_back({kAirCopy, (f.width * g_scale + 7) / 8, (f.height * g_scale + 7) / 8, at});
        g_air_params = p;
        g_air_grass = g_scale > 1 && (std::bit_cast<float>(p[27]) > 0.0f || s.rain > 0.0f || s.wet > 0.05f || s.water > -1.0e8f);
        g_commands.push_back({kAirApply, (f.width * g_scale + 7) / 8, (f.height * g_scale + 7) / 8, at});
    }
    if (blow <= 0.0f && s.wet <= 0.25f && s.water < -1.0e8f) return;

    static std::vector<Mote> motes;
    motes.clear();
    const V eye{s.eye[0], s.eye[1], s.eye[2]};
    // caixa em volta do que a camera ve; quem sai de um lado volta pelo outro, sem andar junto com a camera
    const float side = 2600.0f, tall = 900.0f;
    const V middle{eye[0] + front[0] * side * 0.46f, eye[1] + front[1] * side * 0.46f, eye[2] + 120.0f};
    const float wx = 0.86f, wy = 0.51f;  // direcao do vento
    const auto wrap = [](float v, float center, float size) {
        const float r = v - center + size * 0.5f;
        return center + r - std::floor(r / size) * size - size * 0.5f;
    };
    const auto show = [&](const V &at, const V &u, const V &v, std::uint32_t rgb, float alpha, std::uint32_t shape, float reach) {
        const V rel{at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]};
        const float w = dot(rel, front);
        if (w < 90.0f) return;
        const float kx = s.scale[0] / w * scale, ky = s.scale[1] / w * scale;
        Mote m;
        m.cx = 256.0f * scale + dot(rel, right) * kx;
        m.cy = 224.0f * scale + dot(rel, down) * ky;
        m.ux = dot(u, right) * kx, m.uy = dot(u, down) * ky, m.vx = dot(v, right) * kx, m.vy = dot(v, down) * ky;
        m.w = w;
        // perto demais ou longe demais: aparece e some aos poucos
        alpha *= std::clamp((w - 90.0f) / 160.0f, 0.0f, 1.0f) * std::clamp((reach - w) / (reach * 0.25f), 0.0f, 1.0f) * s.strength;
        if (shape == 0) alpha *= std::clamp((w - 330.0f) / 330.0f, 0.0f, 1.0f);  // folha colada na camera fica gigante
        if (shape == 2) alpha *= std::clamp((w - 700.0f) / 600.0f, 0.0f, 1.0f);  // fio de vento colado na camera vira uma faixa
        if (alpha < 0.02f) return;
        m.color = rgb | static_cast<std::uint32_t>(std::min(alpha, 1.0f) * 255.0f) << 24;
        m.shape = shape;
        motes.push_back(m);
    };
    if (s.kind >= pn_clima::cave) {
        // poeira no ar da sala e da gruta, vaga-lumes a noite: tudo devagar, sem vento
        const bool night = s.kind == pn_clima::night;
        const int count = static_cast<int>((night ? 90.0f : 170.0f) * blow);
        const float room = night ? 1900.0f : 1100.0f, high = night ? 420.0f : 520.0f;
        const V center{eye[0] + front[0] * room * 0.5f, eye[1] + front[1] * room * 0.5f, eye[2] - (night ? 60.0f : 0.0f)};
        for (int i = 0; i < count; ++i) {
            const std::uint32_t n = static_cast<std::uint32_t>(i) * 7919u;
            const float a = hash01(n), b = hash01(n + 1), c = hash01(n + 2), d = hash01(n + 3), e = hash01(n + 4);
            const float roam = night ? 70.0f : 26.0f;
            V at;
            at[0] = wrap(a * room + 9.0f * t * (d - 0.3f) + roam * std::sin(t * (0.35f + 0.5f * c) + b * 6.28f), center[0], room);
            at[1] = wrap(b * room + 9.0f * t * (e - 0.4f) + roam * std::cos(t * (0.30f + 0.5f * d) + a * 6.28f), center[1], room);
            at[2] = wrap(c * high - (night ? 0.0f : 5.0f) * t + roam * 0.5f * std::sin(t * (0.4f + 0.4f * e) + d * 6.28f), center[2], high);
            const float size = night ? 5.5f + 3.0f * e : 1.5f + 1.7f * e, pulse = 0.5f + 0.5f * std::sin(t * (night ? 1.5f + 1.6f * d : 0.7f + d) + e * 6.28f);
            const V u{right[0] * size, right[1] * size, right[2] * size}, v{down[0] * size, down[1] * size, down[2] * size};
            show(at, u, v, night ? 0x7CF6D8u : s.kind == pn_clima::cave ? 0xE8DCC8u : 0xB8E6FFu, night ? pulse * pulse : 0.25f + 0.55f * pulse, 1, room * 0.98f);
        }
    } else if (!desert) {
        const int count = static_cast<int>((s.fight ? 42.0f : s.kind == pn_clima::village ? 80.0f : 105.0f) * blow * (1.0f + 0.6f * s.cloud) * (1.0f - 0.80f * s.rain));
        constexpr std::uint32_t kGreen[5] = {0x35C08Cu, 0x3AD2AAu, 0x2FA874u, 0x46D8C4u, 0x3CB0D2u};  // BGR
        for (int i = 0; i < count; ++i) {
            const std::uint32_t n = static_cast<std::uint32_t>(i) * 7919u;
            const float a = hash01(n), b = hash01(n + 1), c = hash01(n + 2), d = hash01(n + 3), e = hash01(n + 4);
            const float speed = 130.0f + 150.0f * d, gust = 60.0f * std::sin(t * 0.5f + a * 6.28f);
            V at;
            at[0] = wrap(a * side + wx * (speed * t + gust) + 38.0f * std::sin(t * (0.9f + c) + b * 6.28f), middle[0], side);
            at[1] = wrap(b * side + wy * (speed * t + gust) + 38.0f * std::cos(t * (0.8f + d) + a * 6.28f), middle[1], side);
            at[2] = wrap(c * tall - (26.0f + 34.0f * e) * t + 30.0f * std::sin(t * (1.1f + e) + d * 6.28f), middle[2], tall);
            // cambalhota: dois giros independentes
            const float g = t * (1.6f + 2.4f * d) + a * 6.28f, h = t * (1.1f + 1.8f * c) + b * 6.28f, size = 7.5f + 5.5f * e;
            const V u{std::cos(g) * std::cos(h) * size, std::sin(g) * std::cos(h) * size, std::sin(h) * size};
            const V v{-std::sin(g) * size * 0.42f, std::cos(g) * size * 0.42f, 0.0f};
            show(at, u, v, kGreen[n % 5u], 1.0f, 0, side * 0.95f);
        }
    } else {
        const int count = static_cast<int>((s.fight ? 700.0f : 1300.0f) * blow);
        for (int i = 0; i < count; ++i) {  // graos finos riscando perto do chao; a poeira em si e desenhada em air_apply
            const std::uint32_t n = static_cast<std::uint32_t>(i) * 7919u;
            const float a = hash01(n), b = hash01(n + 1), c = hash01(n + 2), d = hash01(n + 3), e = hash01(n + 4);
            const float speed = 760.0f + 520.0f * d;
            V at;
            at[0] = wrap(a * side + wx * speed * t, middle[0], side);
            at[1] = wrap(b * side + wy * speed * t, middle[1], side);
            at[2] = eye[2] - 246.0f + 300.0f * c * c * c + 10.0f * std::sin(t * 3.4f + a * 6.28f);
            const float length = 5.0f + 9.0f * e;
            show(at, V{wx * length, wy * length, 1.5f * std::sin(t * 5.0f + b * 6.28f)}, V{0.0f, 0.0f, 0.55f + 0.5f * e}, i % 2 ? 0x9CCDEAu : 0x7FB4D6u, 0.60f, 1, side * 0.8f);
        }
    }
    // agua que o pe levanta: gotas em arco
    if (s.wet > 0.25f || s.water > -1.0e8f) {
        static std::array<pn_clima::Print, 160> steps;
        const std::size_t n = pn_clima::prints(steps.data(), steps.size());
        for (std::size_t i = 0; i < n; ++i) {
            const float age = s.time - steps[i].born;
            if (age < 0.0f || age > 0.55f) continue;
            for (std::uint32_t k = 0; k < 16; ++k) {
                const std::uint32_t m = static_cast<std::uint32_t>(steps[i].born * 977.0f) * 131u + k * 7919u;
                const float turn = hash01(m) * 6.2832f, out = 26.0f + 62.0f * hash01(m + 1), rise = 70.0f + 95.0f * hash01(m + 2), size = 0.8f + 1.3f * hash01(m + 3);
                const float up = rise * age - 260.0f * age * age;
                if (up < 0.0f) continue;
                const V at{steps[i].at[0] + std::cos(turn) * (4.0f + out * age), steps[i].at[1] + std::sin(turn) * (4.0f + out * age), steps[i].at[2] + up};
                const float slope = rise - 520.0f * age, stretch = size * (1.0f + std::fabs(slope) / 130.0f);
                show(at, V{right[0] * size, right[1] * size, right[2] * size}, V{0.0f, 0.0f, stretch}, 0xF6EEE4u, 0.62f * std::max(s.wet, std::fabs(steps[i].at[2] - s.water) < 12.0f ? 0.8f : 0.0f), 1, 1600.0f);
            }
        }
    }
    // pontos de luz flutuando no fim da tarde
    if (s.kind <= pn_clima::field && !desert && pn_clima::golden() && s.cloud < 0.5f) {
        const float room = 1500.0f, high = 420.0f;
        const V center{eye[0] + front[0] * room * 0.45f, eye[1] + front[1] * room * 0.45f, eye[2] - 40.0f};
        const int count = static_cast<int>((s.fight ? 45.0f : 110.0f) * blow);
        for (int i = 0; i < count; ++i) {
            const std::uint32_t n = static_cast<std::uint32_t>(i) * 6151u + 77u;
            const float a = hash01(n), b = hash01(n + 1), c = hash01(n + 2), d = hash01(n + 3), e = hash01(n + 4);
            V at;
            at[0] = wrap(a * room + wx * 34.0f * t + 40.0f * std::sin(t * (0.3f + 0.4f * c) + b * 6.28f), center[0], room);
            at[1] = wrap(b * room + wy * 34.0f * t + 40.0f * std::cos(t * (0.3f + 0.4f * d) + a * 6.28f), center[1], room);
            at[2] = wrap(c * high + 9.0f * t + 22.0f * std::sin(t * (0.5f + 0.4f * e) + d * 6.28f), center[2], high);
            const float size = 1.8f + 4.2f * e * e * e, pulse = 0.55f + 0.45f * std::sin(t * (0.8f + d) + e * 6.28f);
            const V u{right[0] * size, right[1] * size, right[2] * size}, v{down[0] * size, down[1] * size, down[2] * size};
            show(at, u, v, i % 3 ? 0x8CE4FFu : 0xA6FFE6u, 0.30f + 0.60f * pulse, 1, room * 0.98f);
        }
    }
    // fios de vento: cada um e uma fita curva feita de pedacos
    const int threads = s.kind == pn_clima::room || s.kind == pn_clima::cave ? 0 : static_cast<int>((s.fight || s.kind == pn_clima::night ? 2.0f : 4.0f) * blow + 0.5f);
    for (int i = 0; i < threads; ++i) {
        const float period = 6.5f, phase = t / period + static_cast<float>(i) * 0.237f;
        const std::uint32_t n = (static_cast<std::uint32_t>(phase) * 31u + static_cast<std::uint32_t>(i)) * 104729u;
        const float life = phase - std::floor(phase), a = hash01(n), b = hash01(n + 1), c = hash01(n + 2);
        V base{wrap(a * side, middle[0], side), wrap(b * side, middle[1], side), eye[2] - 160.0f + 330.0f * c};
        const auto path = [&](float q) {
            const float along = q * 900.0f, side_step = 46.0f * std::sin(q * 4.0f + b * 6.0f);
            return V{base[0] + wx * along - wy * side_step, base[1] + wy * along + wx * side_step, base[2] + 34.0f * std::sin(q * 5.5f + a * 6.0f)};
        };
        for (int j = 0; j < 40; ++j) {
            const float q0 = life * 1.5f - static_cast<float>(j) * 0.0125f, q1 = q0 + 0.0125f;
            if (q0 < 0.0f || q1 > 1.0f) continue;
            const V p0 = path(q0), p1 = path(q1);
            const V along{(p1[0] - p0[0]) * 0.9f, (p1[1] - p0[1]) * 0.9f, (p1[2] - p0[2]) * 0.9f};
            const V center{(p0[0] + p1[0]) * 0.5f, (p0[1] + p1[1]) * 0.5f, (p0[2] + p1[2]) * 0.5f};
            // largura sempre de frente para a camera
            const float ax = dot(along, right), ay = dot(along, down), len = std::max(std::hypot(ax, ay), 0.001f), wide = 1.7f;
            const V across{(right[0] * -ay + down[0] * ax) / len * wide, (right[1] * -ay + down[1] * ax) / len * wide, (right[2] * -ay + down[2] * ax) / len * wide};
            const float fade = std::sin(3.1416f * (static_cast<float>(j) + 0.5f) / 40.0f);
            show(center, along, across, 0xF0FBFFu, 0.24f * fade, 2, side);
        }
    }
    if (motes.empty()) return;
    const std::uint32_t width = f.width * g_scale, height = f.height * g_scale;
    static std::vector<std::uint32_t> items;
    items.clear();
    std::uint32_t *to = g_arena.grow(motes.size() * 9);
    const auto first = static_cast<std::uint32_t>(to - g_arena.data());
    std::uint32_t k = 0;
    for (const Mote &m : motes) {
        const float ex = std::fabs(m.ux) + std::fabs(m.vx) + 1.0f, ey = std::fabs(m.uy) + std::fabs(m.vy) + 1.0f;
        const float det = m.ux * m.vy - m.uy * m.vx;
        if (std::fabs(det) < 0.05f || ex > 400.0f * scale || ey > 400.0f * scale) continue;
        const int x0 = std::max(0, static_cast<int>(m.cx - ex) / 8), y0 = std::max(0, static_cast<int>(m.cy - ey) / 8);
        const int x1 = std::min(static_cast<int>(width) - 1, static_cast<int>(m.cx + ex)) / 8, y1 = std::min(static_cast<int>(height) - 1, static_cast<int>(m.cy + ey)) / 8;
        if (m.cx + ex < 0.0f || m.cy + ey < 0.0f || x0 > x1 || y0 > y1) continue;
        const std::uint32_t at = first + k * 9;
        const float record[7] = {m.cx, m.cy, m.vy / det, -m.vx / det, -m.uy / det, m.ux / det, m.w};
        std::memcpy(to + k * 9, record, sizeof record);
        to[k * 9 + 7] = m.color;
        to[k * 9 + 8] = m.shape;
        ++k;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) items.push_back(at), items.push_back(static_cast<std::uint32_t>(x) | static_cast<std::uint32_t>(y) << 16);
    }
    const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(items.size() / 2, 32768 * 8));
    if (!count) return;
    std::uint32_t *list = g_arena.grow(count * 2);
    std::memcpy(list, items.data(), count * 8);
    const auto offset = static_cast<std::uint32_t>(list - g_arena.data());
    g_commands.push_back({kAirLeaf, std::min(count, 32768u), (count + 32767) / 32768, push_params({0u, f.fbw, fpsm, f.width, f.height, f.zbp, f.zpsm, s.kind, offset, count})});
}

void scene_effects(int moment, std::uint32_t fpsm) {
    const std::uint32_t fx = g_fx.load(std::memory_order_relaxed), glow = fx & 255u, dark = (fx >> 8) & 255u, rim = (fx >> 16) & 255u;
    const SceneFx &f = g_scene_fx;
    if (fpsm > 1 || !f.fbw || f.width < 256 || f.height < 200 || f.width * f.height > 262144u || (f.width & 1u)) return;
    if (!moment) climate(fpsm);
    if (moment && g_air_grass) {  // uma vez por cena, depois dos personagens
        g_air_grass = false;
        emit_all();
        g_air_params[1] = f.fbw, g_air_params[2] = fpsm, g_air_params[5] = f.zbp, g_air_params[6] = f.zpsm;
        if (std::bit_cast<float>(g_air_params[39]) > 0.05f || std::bit_cast<float>(g_air_params[56]) > -1.0e8f)  // reflexo dos personagens: outra copia, agora com eles
            g_commands.push_back({kAirAgain, (f.width * g_scale + 7) / 8, (f.height * g_scale + 7) / 8, push_params_array(g_air_params.data(), g_air_params.size())});
        g_commands.push_back({kAirFeet, (f.width * g_scale + 7) / 8, (f.height * g_scale + 7) / 8, push_params_array(g_air_params.data(), g_air_params.size())});
    }
    if (moment ? !glow : !fx) return;
    emit_all();
    const std::uint32_t w = f.width, h = f.height;
    const auto run = [&](Pipeline p, std::uint32_t x, std::uint32_t y, std::uint32_t step) {
        g_commands.push_back({p, (x + 7) / 8, (y + 7) / 8, push_params({0u, f.fbw, fpsm, w, h, f.zbp, f.zpsm, step, glow, dark, rim})});
    };
    if (!moment) {
        if (dark | rim) {
            run(kFxDepth, w, h, 0);
            run(kFxShade, w, h, 0);
        }
    } else {
        run(kFxBright, w / 2, h / 2, 0);
        run(kFxBlur, w / 2, h / 2, 0);
        run(kFxBlur, w / 2, h / 2, 1);
    }
    run(kFxApply, w * g_scale, h * g_scale, static_cast<std::uint32_t>(moment));
}

// Os personagens comecam por um pedaco igual ao cenario; quem os denuncia e a passada seguinte, a sombra de desenho (0x37C0).
// Quando ela chega, o pedaco sai do lote, o clima entra, e ele volta por cima
struct Held {
    std::uint32_t tex = 0;
    std::size_t prims = 0;
    std::uint64_t batch = 0;
} g_held;

void before_people(int moment) {
    Batch &b = g_batch;
    const std::size_t from = g_held.prims;
    if (g_held.batch != g_batch_id || from >= b.prims.size()) {
        scene_effects(moment, 0);
        return;
    }
    emit_pre();
    const Batch whole = b;
    const std::vector<Range> reads = g_batch_reads;
    b.prims.resize(from);
    b.boxes.resize(from / kPrimWords * 2);
    flush_batch();
    scene_effects(moment, 0);
    flush_batch();
    b = whole;
    b.prims.assign(whole.prims.begin() + static_cast<std::ptrdiff_t>(from), whole.prims.end());
    b.boxes.assign(whole.boxes.begin() + static_cast<std::ptrdiff_t>(from / kPrimWords * 2), whole.boxes.end());
    g_batch_reads = reads;
}

// Foto do personagem no jutsu: um retangulo da tela que o jogo limpa (profundidade 1), pinta e limpa de novo, invisivel, no fim.
// O clima entra antes dela e o brilho dos golpes a ignora: ela nao faz parte do lugar, e o rosto estourava de luz
enum class Portrait { none, drawing, ended };
Portrait g_portrait = Portrait::none;

bool track_portrait(const std::uint32_t *setup, std::uint32_t flags, std::uint32_t prim, const Vertex *v) {  // verdadeiro: este desenho e da foto
    SceneFx &f = g_scene_fx;
    if (g_portrait == Portrait::none && (!f.stage || f.air || !f.fbw)) return false;
    if (setup[1] != 0 || frame_count() - f.frame > 3) {
        if (g_portrait == Portrait::ended && setup[1] != 0xE00u && f.air && !f.done && (g_fx.load(std::memory_order_relaxed) & 255u)) {
            emit_all();  // a foto passa a ser a imagem "de antes" para o brilho
            g_commands.push_back({kFxApply, (f.width * g_scale + 7) / 8, (f.height * g_scale + 7) / 8, push_params({0u, f.fbw, 0u, f.width, f.height, f.zbp, f.zpsm, 0u, 0u, 0u, 0u})});
        }
        g_portrait = Portrait::none;
        return false;
    }
    const bool box = (setup[10] >> 16) - (setup[10] & 0xFFFFu) + 1u < f.width && (setup[11] >> 16) - (setup[11] & 0xFFFFu) + 1u < f.height;
    const bool wipe = box && prim == 4u && !(flags & (2u | 32u)) && (flags & 512u) && ((setup[7] >> 8) & 3u) == 1u && v[0].z <= 1u;
    if (wipe && g_portrait == Portrait::none) {
        f.air = true;
        scene_effects(0, 0);
        g_portrait = Portrait::drawing;
    } else if (wipe && v[0].a <= 4) g_portrait = Portrait::ended;
    return g_portrait != Portrait::none;
}

void track_scene(const std::uint32_t *setup, std::uint32_t flags, bool person) {
    SceneFx &f = g_scene_fx;
    const bool frame = setup[1] == 0, sprite = (flags & 18u) == 18u;  // textura com UV: brilho do jogo ou interface
    const auto air = [&](bool people) {  // luz, clima e sombra dos cantos: uma vez por cena, com o cenario inteiro pronto
        if (f.air) return;
        f.air = true;
        static const bool log = std::getenv("PN_CLIMA_LOG") != nullptr;
        if (log) std::fprintf(stderr, "[clima] %s\n", people ? "antes dos personagens" : g_people ? "ATRASADO" : "sem personagens");
        if (people) before_people(0);
        else scene_effects(0, 0);
    };
    const auto finish = [&] {  // brilho, grama na frente dos pes e reflexos: uma vez, com os personagens
        if (f.done) return;
        f.done = true;
        scene_effects(1, 0);
    };
    if (setup[1] == 0xE00u || frame_count() - f.frame > 3) {  // o jogo copia a imagem pronta: comeca outra cena
        f.air = f.done = false;
        f.stage = 0;
        g_people = false;
        f.frame = frame_count();
        if (!frame) return;
    }
    if (frame && ((setup[12] == 0x37C0u && (flags & 2u)) || person) && !g_people) {  // sombra de desenho: so personagem usa
        g_people = true;
        if (person && g_held.tex != setup[12]) g_held = {setup[12], g_batch.prims.size(), g_batch_id};  // o personagem comeca neste desenho
        if (f.stage == 1) f.stage = 2;  // o personagem pode vir logo depois do brilho
        if (f.stage == 2) air(true);
    }
    if (frame && (g_held.tex != setup[12] || g_held.batch != g_batch_id)) g_held = {setup[12], g_batch.prims.size(), g_batch_id};
    if (frame && sprite && setup[12] == 0x3800u) {
        if (!f.stage) f.stage = 1;
        return;
    }
    if (frame && !f.stage && (flags & 512u) && !(flags & 32u)) {  // cenario: guarda onde esta a profundidade
        f.fbw = setup[2];
        f.zbp = setup[5];
        f.zpsm = setup[6];
        f.width = (setup[10] >> 16) + 1;
        f.height = (setup[11] >> 16) + 1;
    }
    if (f.stage == 1) f.stage = 2;
    if (f.stage == 2 && frame && sprite) {
        f.stage = 3;
        air(false);
        finish();
    } else if (f.stage == 2 && !frame && g_people) {
        air(false);
        finish();
    }
    if (!frame) f.stage = 0;
}

void draw(const State &st, const Vertex *v, int count) {
    if (g_image.active && !g_image.pending.empty()) flush_image();
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.clut != g_clut_slot) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.clut = g_clut_slot;
        const std::uint32_t *w = cache.setup;
        g_sun_texture = false;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.sun = g_sun_texture;
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1), tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], 0, 0, tex_w - 1, tex_h - 1);
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    // pegada do jogo (bolinha escura chapada, textura de 32 x 32 que so subtrai luz): no deserto entra a nossa no lugar
    if (prim == 4u && setup[1] == 0 && setup[14] == 0x14u && setup[15] == 0x505u && c.alpha == 0x42u && pn_clima::scene().kind == pn_clima::desert) return;
    if (g_fx.load(std::memory_order_relaxed) || pn_clima::scene().kind) if (!track_portrait(setup, flags, prim, v)) track_scene(setup, flags, (setup[0] & 524288u) && v[0].a > 128);  // o tipo vem em setup[0]: "flags" so tem os do GS
    // so com textura (flags & 2): o jogo limpa a profundidade atras da foto do jutsu com um retangulo invisivel sem textura
    // camera no lugar do personagem: o jogo o deixa com 2 de 128 de opacidade, e ficava um vulto no ceu. Nem desenha
    if (setup[1] == 0 && prim == 4u && count == 3 && (flags & 2u) && (setup[12] == 0x3E00u || setup[12] == 0x37C0u) && (flags & 512u) && v[0].a <= 4 && v[1].a <= 4 && v[2].a <= 4 && (c.alpha == 0x44u || c.alpha == 0x42u)) return;
    // com o ceu fechado nao ha sol: o clarao com aneis some, e a sombra dos personagens no chao fica fraca e difusa
    Vertex dim[3];
    if (const float cloud = pn_clima::cloudy(); cloud > 0.0f && count <= 3) {
        const bool shadow = setup[12] == 0x3800u && setup[14] == PSMCT24 && prim == 6u && v[0].r + v[0].g + v[0].b == 0;
        if (cache.sun || shadow) {
            const float keep = cache.sun ? std::max(0.0f, 1.0f - cloud * 1.8f) : 1.0f - 0.62f * cloud;
            if (keep <= 0.01f) return;
            for (int i = 0; i < count; ++i) {
                dim[i] = v[i];
                if (shadow) dim[i].a = static_cast<decltype(dim[i].a)>(static_cast<float>(v[i].a) * keep);
                else dim[i].r = static_cast<decltype(dim[i].r)>(static_cast<float>(v[i].r) * keep), dim[i].g = static_cast<decltype(dim[i].g)>(static_cast<float>(v[i].g) * keep), dim[i].b = static_cast<decltype(dim[i].b)>(static_cast<float>(v[i].b) * keep);
            }
            v = dim;
        }
    }
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);
    const auto first = [&](float lo) { return static_cast<int>(std::floor(std::ceil(lo * samples) / samples)); };

    std::uint32_t rec[kPrimWords] = {};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return;
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]), x2 = sx(v[2]), y2 = sy(v[2]);
        const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (area == 0.0f) return;
        minx = std::max(scax0, first(std::min({x0, x1, x2})));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))) - 1);
        miny = std::max(scay0, first(std::min({y0, y1, y2})));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))) - 1);
        rec[1] = 0;
        const float xy[6] = {x0, y0, x1, y1, x2, y2};
        for (int i = 0; i < 6; ++i) rec[4 + i] = f2u(xy[i]);
        rec[10] = f2u(1.0f / area);
        const float sg = area > 0.0f ? 1.0f : -1.0f;
        const auto inclusive = [&](float ax, float ay, float bx, float by) {
            const float gx = (ay - by) * sg, gy = (bx - ax) * sg;
            return gx > 0.0f || (gx == 0.0f && gy > 0.0f);
        };
        rec[27] = (inclusive(x1, y1, x2, y2) ? 1u : 0u) | (inclusive(x2, y2, x0, y0) ? 2u : 0u) | (inclusive(x0, y0, x1, y1) ? 4u : 0u);
        for (int i = 0; i < 3; ++i) attrs(rec, i, v[i], fst, iip ? nullptr : &v[2]);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        rec[26] = f2u(static_cast<float>(static_cast<std::int64_t>(v[2].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return;
    }
    if ((flags & 512u) && !(flags & 32u)) {  // para a placa pular o que fica escondido (raster, primeira volta)
        const auto full = [&](int i) { const std::uint32_t a = rec[12 + i] >> 24; return a == 128u || (a > 128u && (setup[0] & 524288u)); };
        const bool covers = rec[1] == 0 && (setup[0] & 1048576u) && full(0) && full(1) && full(2);
        rec[27] |= (covers ? 256u : 0u) | 512u | (((setup[7] >> 8) & 3u) == 1u ? 1024u : 0u);
        g_covers += covers;
        if (rec[1] == 0 && ((setup[7] >> 8) & 3u) == 2u) ++g_solids;
    }
    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) return;

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && b.key != key) emit_all();
    const Range &tex = cache.tex;
    // [Projeto N] textura que ja esta pronta na placa (HD ou copia 1x): o lote nao le a memoria do GS, entao o jogo pode mandar
    // outra imagem para o mesmo lugar sem fechar o lote
    if (g_waiting_count) {
        static std::uint32_t seen_generation = ~0u;
        static std::uint64_t seen_version = 0, seen_attr = 0;
        if (seen_generation != g_setup_generation || seen_version != g_waiting_version || seen_attr != attr) {
            seen_generation = g_setup_generation;
            seen_version = g_waiting_version;
            seen_attr = attr;
            if ((flags & 2u) && setup[25] == 0xFFFFFFFFu) bring(cache.tex);
            bring(pages(setup[1], setup[2], setup[3], scax0, scay0, scax1, scay1));
            if (flags & 512u) bring(pages(setup[5], setup[2], setup[6], scax0, scay0, scax1, scay1));
        }
    }
    const bool from_vram = (flags & 2u) && setup[25] == 0xFFFFFFFFu;
    if (from_vram) {
        if (!b.prims.empty()) {
            batch_ranges();
            const bool deep = b.zwrite && !apart(setup[14], b.zpsm);
            const auto written = [&](const Range &t) { return t.overlaps(b.fb_range.lo, b.fb_range.hi) || (deep && t.overlaps(b.z_range.lo, b.z_range.hi)); };
            int rect[4];
            if (written(tex)) {
                if (!texel_rect(setup, v, count, prim, fst, rect)) {
                    emit_all();
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
                    const bool small = rect[2] - rect[0] < 64 && rect[3] - rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool frame = !cached && (shares_frame(setup, b) ? drawn_under(b, rect) : used.overlaps(b.fb_range.lo, b.fb_range.hi));
                    if (frame || (deep && used.overlaps(b.z_range.lo, b.z_range.hi))) emit_all();
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.rx1 = -2;
    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const std::size_t setups = b.setups.size() / kSetupWords;
    std::uint32_t setup_index;
    if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0) {
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        setup_index = static_cast<std::uint32_t>(setups);
        b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
    }
    if (from_vram) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads) known = known || (t.lo <= tex.lo && tex.hi <= t.hi);
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    b.prims.insert(b.prims.end(), rec, rec + kPrimWords);
    b.boxes.push_back(rec[2]);
    b.boxes.push_back(rec[3]);
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) emit_all();
}

void image_begin(const State &s) {
    flush_image();
    ++g_setup_generation;  // [Projeto N] imagem nova no lugar da antiga: o nome da textura mudou, mesmo com o TEX0 igual
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
    im.lazy = im.active && im.rrw && im.dsax + im.rrw <= 2048 && im.dsay + im.total / im.rrw <= 2048;
    if (im.active && im.rrw) pn_tex::upload_begin(im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.total / im.rrw);  // [Projeto N]
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    pn_tex::upload_data(data, bytes);  // [Projeto N]
    if (im.lazy) {
        const Range where = pages(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), static_cast<int>(im.dsax + im.rrw) - 1, static_cast<int>(im.dsay + im.total / im.rrw) - 1);
        if (can_wait(im, where)) {
            keep_waiting(im);
            im.lazy_bits += static_cast<std::uint64_t>(bytes) * 8;
            if (im.lazy_bits >= static_cast<std::uint64_t>(im.total) * im.bpp) im.active = false;
            return;
        }
        im.lazy = false;  // daqui em diante vai direto para a placa
        im.done = static_cast<std::uint32_t>(std::min<std::uint64_t>(im.lazy_bits / im.bpp, im.total));
        if (im.done >= im.total) { im.active = false; return; }
    }
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void local_copy(const State &s) {
    flush_all();
    ++g_setup_generation;
    if (g_waiting_count) {
        const auto touched = [&](int bp, int bw, int psm, int px, int py) {
            const std::uint64_t f = s.bitbltbuf, p = s.trxpos, t = s.trxreg;
            const int x = static_cast<int>(p >> px) & 0x7FF, y = static_cast<int>(p >> py) & 0x7FF, w = static_cast<int>(t & 0xFFFu), h = static_cast<int>((t >> 32) & 0xFFFu);
            bring(pages(static_cast<std::uint32_t>(f >> bp) & 0x3FFFu, static_cast<std::uint32_t>(f >> bw) & 0x3Fu, static_cast<std::uint32_t>(f >> psm) & 0x3Fu, x, y, x + w - 1, y + h - 1));
        };
        touched(0, 16, 24, 0, 16);
        touched(32, 48, 56, 32, 48);
        flush_all();
    }
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    mark_rendered(pages(static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                        static_cast<int>(pos >> 32) & 0x7FF, static_cast<int>(pos >> 48) & 0x7FF, (static_cast<int>(pos >> 32) & 0x7FF) + static_cast<int>(w) - 1,
                        (static_cast<int>(pos >> 48) & 0x7FF) + static_cast<int>(h) - 1), 0u);
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    flush_image();
    if (g_clut_loads + 2 >= kClutSlots) {
        emit_all();
        submit();
    }
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_slot + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    PreOp op;
    op.clut = true;
    const bool eight = psm == PSMT8 || psm == PSMT8H;
    const std::uint32_t rec[10] = {g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, eight ? 1u : 0u, cbw, cou, cov};
    std::memcpy(op.rec, rec, sizeof rec);
    const Range where = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + 255), static_cast<int>(cov))
                            : region(cbp, 1, cpsm, 0, 0, 15, 15);
    // [Projeto N] paleta que veio do jogo (nao foi desenhada): as cores vao direto, sem esperar a imagem dela chegar na memoria do GS.
    // O jogo usa o mesmo lugar para quase todas as paletas, e cada uma esperava a anterior.
    static const bool off = std::getenv("PN_SEM_PALETA") != nullptr;
    const bool drawn = csm ? rendered(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + (eight ? 255 : 15)), static_cast<int>(cov))
                           : rendered(cbp, 1, cpsm, 0, 0, eight ? 15 : 7, eight ? 15 : 1);
    if (!off && pn_hd::mirror() && !drawn) {
        const std::uint32_t entries = eight ? 256u : 16u;
        std::uint32_t *to = g_arena.grow(entries);
        for (std::uint32_t i = 0; i < entries; ++i) {
            const std::uint32_t j = eight ? (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1) : i;
            to[i] = csm ? read_pixel(cpsm, cbp, cbw, cou * 16 + i, cov) : eight ? read_pixel(cpsm, cbp, 1, j & 15u, j >> 4) : read_pixel(cpsm, cbp, 1, i & 7u, i >> 3);
        }
        op.rec[10] = 1;
        op.rec[11] = static_cast<std::uint32_t>(to - g_arena.data());
    } else {
        bring(where);
        op.range = where;
    }
    queue_pre(op);
    g_clut_slot = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

// [Projeto N] buffer das texturas HD maior, com o que ja estava nele
bool grow_hd(std::uint64_t words) {
    if (g_hd_used + words > g_hd_most) return false;
    const pn_tempo::Scope timer(pn_tempo::texture_memory);
    flush_all();
    submit();
    std::uint64_t size = g_hd_capacity;
    while (size < g_hd_used + words) size *= 2;
    size = std::min(size, g_hd_most);
    WGPUBuffer bigger = make_buffer(size * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    if (!bigger) return false;
    if (g_hd_used) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_hd, 0, bigger, 0, g_hd_used * 4);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    wgpuBufferRelease(g_hd);
    g_hd = bigger;
    g_hd_capacity = size;
    rebuild_group();
    std::fprintf(stderr, "[pn-hd] memoria para texturas: %llu MB\n", static_cast<unsigned long long>(size >> 18));
    return true;
}

// [Projeto N] manda para a GPU as texturas HD que terminaram de carregar
void pn_hd_poll() {
    if (!g_hd_on) return;
    static int last_live = 3;
    if (const int now = (pn_hd::live() ? 1 : 0) + (pn_hd::words_live() ? 2 : 0) + static_cast<int>(pn_hd::buttons_version()) * 4; now != last_live) {  // F4 ou menu: refaz os setups ja guardados
        last_live = now;
        ++g_setup_generation;
    }
    static pn_hd::Loaded l;          // a que esta indo
    static std::uint64_t place = 0, gone = 0, sent = 0;
    static bool going = false;
    static std::chrono::steady_clock::time_point since{};
    bool any = false;
    // no maximo 8 MB a cada 10 ms, e textura grande vai em partes: uma cena nova nao segura a imagem enquanto as texturas HD chegam
    constexpr std::uint64_t kMost = 2u << 20;
    if (const auto now = std::chrono::steady_clock::now(); now - since > std::chrono::milliseconds(10)) { since = now; sent = 0; }
    while (sent < kMost && (going || pn_hd::pop_ready(l))) {
        const pn_tempo::Scope timer(pn_tempo::textures);
        const std::uint64_t words = static_cast<std::uint64_t>(l.w) * l.h;
        if (!going) {
            if (!l.w || words > g_hd_most) {
                g_hd_map[l.name].failed = true;
                continue;
            }
            if (g_hd_used + words > g_hd_capacity && !grow_hd(words)) {  // cheio: esvazia tudo; as texturas voltam a ser pedidas quando aparecerem
                flush_all();
                submit();
                for (auto &kv : g_hd_map)
                    if (!kv.second.failed) kv.second = HdTex{};
                g_hd_used = 0;
                ++g_setup_generation;
                std::fprintf(stderr, "[pn-hd] buffer cheio: recomecando\n");
            }
            place = g_hd_used;
            gone = 0;
            g_hd_used += words;
            going = true;
        }
        const std::uint64_t part = std::min(words - gone, kMost - sent);
        wgpuQueueWriteBuffer(g_queue, g_hd, (place + gone) * 4, l.rgba.data() + gone, part * 4);
        gone += part;
        sent += part;
        if (gone < words) break;
        going = false;
        HdTex &t = g_hd_map[l.name];
        t.offset = static_cast<std::uint32_t>(place);
        t.w = l.w;
        t.h = l.h;
        t.solid = std::all_of(l.rgba.begin(), l.rgba.end(), [](std::uint32_t c) { return (c >> 24) == 0x80u; });
        t.requested = true;
        any = true;
    }
    if (any) ++g_setup_generation;
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    g_card.textures = g_hd_used * 4;
    g_card.reserved = g_hd_capacity * 4;
}

void flush() {
    if (g_mode == Mode::off) return;
    pn_hd_poll();
    flush_all();
    submit();
}

void wait_idle() {
    flush_all();
    submit();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

struct PendingDownload {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint8_t *memory = nullptr;
    std::uint32_t offset = 0, bytes = 0, serial = 0;
    bool busy = false, ready = false;
} g_pending;

void collect_download() {
    if (!g_pending.busy || !g_pending.ready) return;
    const void *mapped = wgpuBufferGetConstMappedRange(g_pending.buffer, 0, g_pending.bytes);
    if (mapped) std::memcpy(g_pending.memory + g_pending.offset, mapped, g_pending.bytes);
    wgpuBufferUnmap(g_pending.buffer);
    g_pending.busy = g_pending.ready = false;
}

bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    collect_download();
    if (g_pending.busy) return false;
    if (g_pending.capacity < bytes) {
        if (g_pending.buffer) wgpuBufferRelease(g_pending.buffer);
        g_pending.capacity = bytes;
        g_pending.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    {
        Range part;
        part.add(offset, static_cast<std::uint64_t>(offset) + bytes);
        bring(part);
    }
    flush_all();
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_scale == 1 ? g_vram : g_scratch, offset, g_pending.buffer, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        if (status == WGPUMapAsyncStatus_Success) g_pending.ready = true;
        else g_pending.busy = false;
    };
    wgpuBufferMapAsync(g_pending.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

bool finish_download(std::uint32_t serial) {
    if (!g_pending.busy || g_pending.serial != serial) return false;
    while (g_pending.busy && !g_pending.ready) pump();
    const bool done = g_pending.ready;
    collect_download();
    return done;
}

void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes) {
    {
        Range part;
        part.add(offset, static_cast<std::uint64_t>(offset) + bytes);
        bring(part);
    }
    flush_all();
    if (g_scale == 1) {
        submit();
        read_back(g_vram, bytes, memory + offset, offset);
        return;
    }
    dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    submit();
    read_back(g_scratch, bytes, memory + offset, offset);
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    bring_all();
    flush_all();
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    wait_idle();
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    std::fill(std::begin(g_waiting), std::end(g_waiting), false);
    std::fill(std::begin(g_waiting_page), std::end(g_waiting_page), std::uint8_t{0});
    g_waiting_count = 0;
    if (from == to && vram.size() == words * to) {
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    // pagina igual a copia da CPU em todas as amostras: nao foi desenhada
    const auto *cpu = reinterpret_cast<const std::uint32_t *>(pn_memory());
    for (std::size_t block = 0; block < kBlocks; ++block) {
        bool same = vram.size() == words * from;
        for (std::size_t w = block * 16; same && w < (block + 1) * 16; ++w)
            for (std::size_t k = 0; same && k < from; ++k) same = vram[w * from + k] == cpu[w];
        set_rendered(static_cast<std::uint32_t>(block), !same);
        std::uint32_t apart_bits = vram.size() == words * from ? 0u : ~0u;
        for (std::size_t w = block * 16; !same && w < (block + 1) * 16; ++w)
            for (std::size_t k = 0; k < from && vram.size() == words * from; ++k) apart_bits |= vram[w * from + k] ^ cpu[w];
        g_rendered_high[block] = same ? 0 : static_cast<std::uint8_t>(((apart_bits & 0x0F000000u) ? 1 : 0) | ((apart_bits & 0xF0000000u) ? 2 : 0));
    }
    if (clut.size() >= kClutEntries) wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    wait_idle();
}

void stats() {
    if (g_mode == Mode::off) return;
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
}

void configure_surface() {
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
    wgpuSurfaceConfigure(g_surface, &config);
}

bool bind_smoothed(WGPUTextureView smoothed) {
    if (!smoothed) return false;
    if (smoothed == g_blit_smoothed && g_blit_group) return true;
    if (g_blit_group) wgpuBindGroupRelease(g_blit_group);
    WGPUBindGroupEntry be[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    be[0].binding = 0;
    be[0].buffer = g_scratch;
    be[0].size = WGPU_WHOLE_SIZE;
    be[1].binding = 1;
    be[1].buffer = g_blit_params;
    be[1].size = 64;
    be[2].binding = 2;
    be[2].textureView = smoothed;
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = g_blit_layout;
    bd.entryCount = 3;
    bd.entries = be;
    g_blit_group = wgpuDeviceCreateBindGroup(g_device, &bd);
    g_blit_smoothed = smoothed;
    return g_blit_group != nullptr;
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) return false;
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = view(target.selector ? target.selector : "#canvas");
    sd.nextInChain = &canvas.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
#ifdef _WIN32
    // [Projeto N] janela do Windows (HWND + HINSTANCE vindos do SDL)
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    if (target.kind == SurfaceTarget::Windows) {
        hwnd.hinstance = target.display;
        hwnd.hwnd = reinterpret_cast<void *>(static_cast<std::uintptr_t>(target.window));
        sd.nextInChain = &hwnd.chain;
    } else
#endif
    if (target.kind == SurfaceTarget::Metal) {
        metal.layer = target.surface;
        sd.nextInChain = &metal.chain;
    } else if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
    if (!g_surface) return false;
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(g_surface, g_adapter, &caps) != WGPUStatus_Success || !caps.formatCount) {
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_mode = WGPUPresentMode_Fifo;
    for (const WGPUPresentMode wanted : {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox})
        for (std::size_t i = 0; i < caps.presentModeCount; ++i)
            if (caps.presentModes[i] == wanted) g_present_mode = wanted;
    g_fast_mode = g_present_mode;  // [Projeto N] sem vsync (o ritmo vem do audio)
    g_has_fast = g_fast_mode != WGPUPresentMode_Fifo;
    if (g_vsync) g_present_mode = WGPUPresentMode_Fifo;
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kBlitShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    le[2].binding = 2;
    le[2].visibility = WGPUShaderStage_Fragment;
    le[2].texture.sampleType = WGPUTextureSampleType_Float;
    le[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3;
    ld.entries = le;
    g_blit_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_blit_layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    fragment.entryPoint = view("fs_raw");
    color.format = WGPUTextureFormat_RGBA8Unorm;
    g_blit_raw = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(64, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    return g_blit != nullptr && g_blit_raw != nullptr && bind_smoothed(smaa::prepare(g_device, g_queue, 0, 0));
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    g_surface_hidden = !width || !height;  // [Projeto N] minimizada: tamanho 0 derruba a configuracao da superficie
    if (!g_surface || g_surface_hidden || (width == g_surface_width && height == g_surface_height)) return;
    g_surface_width = width;
    g_surface_height = height;
    configure_surface();
}

bool has_surface() { return g_surface != nullptr; }

void set_look(const Look &look) {
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    g_look = look;
}
void keep_before() { g_before = 1; }
bool before_ready() { return g_before.load() == 2; }
void set_split(float split, std::uint32_t before_options) {
    g_split = split;
    g_before_options = before_options;
    if (split < 0.0f) g_before = 0;
}
Card card() {
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    return g_card;
}
void set_screen_lines(int lines) { g_screen_lines = lines; }
void set_scene_effects(std::uint32_t packed) { g_fx.store(packed); }
void set_aniso(bool on) {  // refaz os setups ja guardados
    if (g_aniso.exchange(on) != on) ++g_setup_generation;
}
void set_sharp_shadows(bool on) { g_sharp_shadows.store(on); }  // [Projeto N] vale na hora: a sombra e refeita a cada quadro

// [Projeto N] menu por cima da imagem e vsync
void set_overlay(bool (*wants)(), void (*draw)(WGPUDevice, WGPUQueue, WGPUTextureFormat, WGPURenderPassEncoder, std::uint32_t, std::uint32_t)) {
    g_overlay_wants = wants;
    g_overlay_draw = draw;
}
void set_vsync(bool on) {
    g_vsync = on;
    const WGPUPresentMode mode = on || !g_has_fast ? WGPUPresentMode_Fifo : g_fast_mode;
    if (g_surface && mode != g_present_mode) {
        g_present_mode = mode;
        configure_surface();
    } else {
        g_present_mode = mode;
    }
}

// [Projeto N] a imagem de antes ocupa mais um campo no scratch, so enquanto a comparacao esta aberta
void before_room(bool on) {
    if (g_before_room == on) return;
    submit();
    wgpuBufferRelease(g_scratch);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + (on ? 3ull : 2ull) * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    g_before_room = on;
    g_have_previous = false;
    rebuild_group();
    if (g_blit_group) wgpuBindGroupRelease(g_blit_group);
    g_blit_group = nullptr;
    WGPUTextureView view_now = g_blit_smoothed;
    bind_smoothed(view_now);
}

// a tela pode ser uma imagem que so esta na CPU (videos)
void bring_screen(const DisplaySource &d) {
    if (g_waiting_count) bring(pages(d.fbp, d.fbw, d.psm, static_cast<int>(d.dbx), static_cast<int>(d.dby), static_cast<int>(d.dbx + d.width) - 1, static_cast<int>(d.dby + d.height * (d.halved ? 2u : 1u)) - 1));
}

void set_relief(bool on) { g_relief_on.store(on); }

int g_warming = 0;  // quadros em que a medida da placa ainda inclui o aquecimento

// A placa baixa a velocidade no menu e na tela de carregar, e leva uns 300 ms para acelerar: as primeiras cenas do mapa saiam em 80 ms
// em vez de 17. Enquanto o jogo carrega (sem cena e lendo o disco), ela recebe um trabalho a toa de 4 a 8 ms por quadro e ja chega acordada
void keep_warm(bool scene) {
    static const bool off = std::getenv("PN_SEM_AQUECER") != nullptr;
    static int quiet = 0, hold = 0;
    static std::uint64_t seen = 0;
    static double window = 0.0, groups = 4096.0, worst = 0.0;
    static int step = 0;
    if (g_warming) --g_warming;
    const std::uint64_t now = disc::taken();
    window = window * 0.94 + static_cast<double>(now - seen);  // uns 16 quadros
    seen = now;
    if (scene) {
        if (quiet > 30 && hold) std::fprintf(stderr, "[aquecer] cena depois de %d quadros sem cena, trabalho %.0f, placa %.1f ms\n", quiet, groups, g_gpu_ms_last);
        quiet = 0;
        groups = 4096.0;  // no proximo carregamento a placa pode estar lenta de novo: comecar leve
        worst = 0.0;
        step = 0;
        return;
    }
    ++quiet;
    if (off || !g_timestamps || g_card.integrated || (g_card.software && !std::getenv("PN_AQUECER")) || quiet < 6) return;
    if (window > 90.0 * 1024.0) hold = 200;  // so com musica sao uns 28 KB; carregando, de 120 a 470
    else if (hold) --hold;
    if (!hold) return;
    static double used = -1.0;
    if (g_gpu_ms_total != used) {  // chegou medida nova
        used = g_gpu_ms_total;
        worst = std::max(worst, g_gpu_ms_last);
        ++step;
    }
    // A medida chega uns 3 quadros depois. Dobrar a cada quadro passava do ponto (ate 116 ms): agora cada degrau espera a medida do anterior
    if (step >= 6 || worst > 11.0) {
        groups = std::clamp(groups * (worst > 11.0 ? 0.5 : worst < 4.0 ? 2.0 : worst < 6.5 ? 1.25 : 1.0), 64.0, 256.0 * 1024.0);
        worst = 0.0;
        step = 0;
    }
    g_warming = 8;
    dispatch_linear(kWarm, static_cast<std::uint32_t>(groups) * 64u, push_params({0u}));
}

// [Projeto N] fim do quadro: quanto a placa levou nos ultimos, e quanto o proximo deve levar
void plan_relief() {
    ++g_cache_frame;
    Relief &r = g_relief;
    for (FrameTimer &t : g_timers) {
        if (t.state.load() != 2) continue;
        if (const auto *at = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(t.read, 0, t.used * 16))) {
            std::uint64_t ns = 0;
            for (std::uint32_t i = 0; i < t.used; ++i)
                if (at[i * 2 + 1] > at[i * 2]) ns += at[i * 2 + 1] - at[i * 2];
            const double ms = static_cast<double>(ns) / 1e6 * static_cast<double>(t.passes) / static_cast<double>(t.used);
            if (ms < 10000.0) {
                if (t.groups > 4000.0 && !g_warming) g_group_ms += (std::clamp(ms / t.groups, 2e-5, 2e-2) - g_group_ms) * 0.15;
                g_gpu_ms_total += ms;
                g_gpu_ms_last = ms;
                pn_tempo::g_card_ms = static_cast<float>(std::max(ms, g_gpu_ms_before));  // a cena sai um quadro sim, um nao
                g_gpu_ms_before = ms;
                if (ms > 16.0) pn_tempo::add(pn_tempo::card, static_cast<std::uint64_t>(ms * 1000.0));
                if (t.split && t.load > 2000.0) {
                    ++g_kind_frames;
                    for (std::uint32_t i = 0; i < t.used; ++i)
                        if (at[i * 2 + 1] > at[i * 2]) g_kind_ms[t.kind[i]] += static_cast<double>(at[i * 2 + 1] - at[i * 2]) / 1e6;
                }
                if (t.load > 2000.0 && !g_warming) r.rate = r.rate > 0.0 ? r.rate + (ms / t.load - r.rate) * 0.2 : ms / t.load;
            }
        }
        wgpuBufferUnmap(t.read);
        t.state = 0;
    }
    static double before = 0.0;
    keep_warm(g_solids > 200u);
    g_solids = 0;
    if (r.total < 2000.0) {  // o jogo monta a cena um quadro sim, um nao: este nao teve cena
        before = 0.0;
        r.drawn.assign(g_tile_count.size(), 0.0f);
        r.total = r.spent = 0.0;
        return;
    }
    // com uma cena a cada dois quadros, a placa tem quase o dobro do tempo para ela
    const double per_frame = std::max((r.total + before) * 0.5, r.total * 0.8);
    before = r.total;
    static const double forced = [] { const char *v = std::getenv("PN_ALIVIO"); return v ? std::atof(v) : -1.0; }();  // teste: parte do trabalho a tirar
    static const double kFull = [] { const char *v = std::getenv("PN_ALIVIO_MS"); return v ? std::atof(v) : 22.0; }(), kGoal = kFull * 0.92;  // ms; o quadro tem 16,7 e a placa ainda desenha o menu e a imagem final
    double wanted = 0.0;
    if (g_scale > 1 && g_relief_on.load(std::memory_order_relaxed)) {
        const double next = r.rate * per_frame;
        if (next > kFull || (r.cut > 0.0 && next > kGoal)) wanted = std::min(0.65, 1.0 - kGoal / next);
        if (forced >= 0.0) wanted = forced;
    }
    r.cut = wanted > r.cut ? wanted : std::max(wanted, r.cut - 0.02);  // sobe na hora, desce aos poucos
    if (r.cut < 0.005) r.cut = 0.0;
    pn_tempo::g_cut = static_cast<float>(r.cut);
    const std::size_t tiles = g_tile_count.size();
    if (r.cut > 0.0) {
        ++r.frames;
        r.coarse.assign(tiles, 0);
        // dos blocos mais pesados para os mais leves, ate tirar o que precisa
        double by[256] = {};
        for (const float l : r.drawn) by[std::min(255, static_cast<int>(l / 2.0f))] += l;
        double left = r.cut * r.total / (1.0 - kCoarseCost);
        int from = 256;
        while (from > 1 && left > 0.0) left -= by[--from];
        for (std::size_t i = 0; i < tiles; ++i) r.coarse[i] = r.drawn[i] > 0.0f && std::min(255, static_cast<int>(r.drawn[i] / 2.0f)) >= from;
    }
    static const bool chatty = std::getenv("PN_ALIVIO_LOG") != nullptr;
    if (chatty) std::fprintf(stderr, "[alivio] placa %.1f ms, trabalho %.0f (feito %.0f), proximo %.1f ms, tirar %.2f, envios %llu\n", g_gpu_ms_last, r.total, r.spent, r.rate * per_frame, r.cut, static_cast<unsigned long long>(g_submits - g_submits_seen));
    g_submits_seen = g_submits;
    r.drawn.assign(tiles, 0.0f);
    r.total = r.spent = 0.0;
    static std::uint64_t at = 0;
    if (++at % 1800 == 0 && g_kind_frames) {
        const auto each = [](std::initializer_list<int> kinds) {
            double sum = 0.0;
            for (const int k : kinds) sum += g_kind_ms[k];
            return sum / g_kind_frames;
        };
        std::fprintf(stderr, "[placa] por cena: desenho %.2f ms, efeitos %.2f, imagens e paletas %.2f, copias %.2f, tela %.2f (%u cenas medidas)\n", each({kRaster}),
                     each({kFxDepth, kFxShade, kFxBright, kFxBlur, kFxApply, kAirSun, kAirApply, kAirLeaf, kAirPrint, kAirCopy, kAirFeet, kAirAgain}), each({kUpload, kLoadClut, kDecode}), each({kSnapshot, kCopyRead, kCopyWrite, kResolve}), each({kDisplay}), g_kind_frames);
        g_kind_frames = 0;
        std::fill(std::begin(g_kind_ms), std::end(g_kind_ms), 0.0);
    }
    if (at % 3600 == 0 && r.frames) {
        std::fprintf(stderr, "[alivio] %llu quadros de 3600 com menos pontos nos blocos pesados\n", static_cast<unsigned long long>(r.frames));
        r.frames = 0;
    }
}

// com quadros intermediarios o relogio e nosso: o VSync seguraria o desenho do jogo a cada quadro mostrado
void fit_mode() {
    const WGPUPresentMode mode = g_has_fast && (!g_vsync || g_smooth_hz.load(std::memory_order_relaxed) > 0) ? g_fast_mode : WGPUPresentMode_Fifo;
    if (mode == g_present_mode) return;
    g_present_mode = mode;
    configure_surface();
}

bool present(const DisplaySource &src) {
    if (!g_surface) return false;
    if (!g_surface_hidden) fit_mode();
    bring_screen(src);
    flush_all();
    // imagem nova? o jogo desenhou ou enviou alguma coisa desde a ultima vez
    static std::uint64_t passes = 0, seen = 0;
    ++passes;
    std::uint64_t work = g_dispatches[kRaster] + g_dispatches[kUpload] + g_dispatches[kCopyWrite];
    for (const Command &c : g_commands) work += c.pipeline == kRaster || c.pipeline == kUpload || c.pipeline == kCopyWrite;
    const bool fresh = work != seen;
    seen = work;
    struct Plan { ~Plan() { plan_relief(); } } plan;
    before_room(g_before.load() != 0);
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const bool blend = src.halved && g_have_previous && g_last_width == src.width && g_last_height == src.height && !weave_off;
    const std::uint32_t param = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, current, src.field});
    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
    const float sw = static_cast<float>(g_surface_width), sh = static_cast<float>(g_surface_height);
    const float aspect = g_options.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    const float vw = std::min(sw, sh * aspect), vh = vw / aspect;
    std::uint32_t options = ps2::video_options();
    if ((options & 4u) && !bind_smoothed(smaa::prepare(g_device, g_queue, src.width * g_scale, src.height * g_scale))) options = (options & ~4u) | 1u;  // sem SMAA: usa a rapida
    g_smaa_now = (options & 4u) != 0;
    if (g_before.load() == 1) {  // [Projeto N] antes e depois: a mesma imagem tambem no fim do scratch
        const std::uint32_t copy = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, field_base(0) + 2 * g_field_words, src.field});
        g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, copy});
        g_before = 2;
    }
    Look look;
    {
        const std::lock_guard<std::mutex> lock(g_look_mutex);
        look = g_look;
    }
    const float split = g_before.load() == 2 ? g_split.load() : -1.0f;
    const std::uint32_t blit[16] = {src.width * g_scale, src.height * g_scale, current, previous, blend ? 1u : 0u, static_cast<std::uint32_t>(vw), static_cast<std::uint32_t>(vh), options,
                                    f2u(look.brightness), f2u(look.contrast), f2u(look.saturation), f2u(look.warmth), f2u(ipu::playing() ? look.video : 0.0f), f2u(split), field_base(0) + 2 * g_field_words, g_before_options.load()};
    wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, blit, sizeof blit);
    ++g_field;
    g_have_previous = true;
    g_last_width = src.width;
    g_last_height = src.height;
    if (g_surface_hidden) {  // [Projeto N] nada para mostrar; so mantem o trabalho da GPU em dia
        submit();
        return true;
    }
    if (g_smooth_hz.load(std::memory_order_relaxed) > 0 && split < 0.0f && !g_smooth_hold.load(std::memory_order_relaxed)) {
        // quadros intermediarios: a imagem nova fica guardada e quem mostra e present_between
        if (fresh)
            if (const WGPUTextureView to = quadros::next(g_device, g_surface_format, g_surface_width, g_surface_height)) {
                g_offscreen = true;
                submit(to);
                g_offscreen = false;
                quadros::arrived(passes, g_options.pal ? 50.0 : 60.0 / 1.001);
            }
        if (quadros::ready()) {
            submit();
            return true;
        }
    } else {
        quadros::forget();
    }
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    {
        const pn_tempo::Scope timer(pn_tempo::screen);  // espera aqui quando a placa ainda esta nos quadros anteriores
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        submit();
        configure_surface();
        return true;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    submit(target);
#ifndef __EMSCRIPTEN__
    {
        const pn_tempo::Scope timer(pn_tempo::screen);
        wgpuSurfacePresent(g_surface);
    }
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

// [Projeto N] mostra um quadro entre as duas ultimas imagens do jogo
bool between_ready() { return g_surface && !g_surface_hidden && g_smooth_hz.load(std::memory_order_relaxed) > 0 && quadros::ready() && !g_smooth_hold.load(std::memory_order_relaxed); }
void hold_smooth(bool on) { g_smooth_hold.store(on); }
void set_between_hook(void (*hook)()) { g_between_hook = hook; }
int smooth_hz() { return g_smooth_hz.load(std::memory_order_relaxed); }
void set_smooth(int hz) { g_smooth_hz.store(hz); }
std::atomic<int> g_shown_flying{0};
bool between_room() {
#ifndef __EMSCRIPTEN__
    if (g_shown_flying.load() > 1) wgpuDevicePoll(g_device, false, nullptr);
#endif
    static int skipped = 0;
    if (g_shown_flying.load() <= 1) return skipped = 0, true;
    if (++skipped > 60) g_shown_flying = 0;  // aviso perdido (janela trocada): recomeca
    return false;
}
void present_between() {
    fit_mode();
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface, &st);
    if (st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (st.texture) wgpuTextureRelease(st.texture);
        configure_surface();
        return;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    const float t = quadros::moment(g_device, g_queue);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    quadros::draw(g_queue, enc, target, t);
    draw_over(enc, target);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_shown_flying.fetch_add(1);
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](auto...) { g_shown_flying.fetch_sub(1); };
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
#ifndef __EMSCRIPTEN__
    wgpuSurfacePresent(g_surface);
#endif
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
}

double busy_ms() { return g_gpu_ms_total; }

struct Copy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0;
    bool busy = false, ready = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
#ifdef __EMSCRIPTEN__
    wgpuInstanceProcessEvents(g_instance);
#else
    wgpuDevicePoll(g_device, false, nullptr);
#endif
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (newest) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * newest->height * 4;
        const void *mapped = wgpuBufferGetConstMappedRange(newest->buffer, 0, bytes);
        if (mapped) {
            rgba.resize(static_cast<std::size_t>(newest->width) * newest->height);
            std::memcpy(rgba.data(), mapped, bytes);
            width = newest->width;
            height = newest->height;
        }
        for (Copy &c : g_copies)
            if (c.ready && c.order <= newest->order) {
                wgpuBufferUnmap(c.buffer);
                c.ready = c.busy = false;
            }
        if (!mapped) newest = nullptr;
    }
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * src.height * g_scale * g_scale * 4;
        if (slot->size < bytes) {
            if (slot->buffer) wgpuBufferRelease(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        bring_screen(src);
        flush_all();
        const std::uint32_t param = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, 0u, src.field});
        g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
        submit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, slot->buffer, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(g_queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        slot->busy = true;
        slot->order = ++g_copy_order;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success) c.ready = true;
            else c.busy = false;
        };
        cb.userdata1 = slot;
        wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return newest != nullptr;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    bring_screen(src);
    flush_all();
    plan_relief();
    const std::uint32_t param = push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, 0u, src.field});
    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    read_back(g_scratch, rgba.size() * 4, rgba.data());
    return true;
}

}
