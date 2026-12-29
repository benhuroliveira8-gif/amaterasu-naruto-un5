#include "pn_quadros.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

extern const char kFramesShader[];

namespace ps2::gs::gpu::quadros {
namespace {
constexpr int kLevels = 4;
struct Image {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
};
struct Knobs {
    float t, factor, first, rounds, side_a, side_b, reach, pad;
};
Image g_full[3], g_small[3][kLevels], g_flow[3][kLevels], g_judge, g_blank, g_body[2], g_clean;  // corpo: movimento em volta, a partir de cada imagem
int g_new = 0;           // qual das tres e a mais nova em uso; a anterior a ela e o outro lado, e a seguinte recebe a proxima
int g_have = 0;          // quantas imagens valem
WGPUBindGroupLayout g_layout = nullptr;
WGPUSampler g_sampler = nullptr;
WGPURenderPipeline g_shrink = nullptr, g_find = nullptr, g_weigh = nullptr, g_mix = nullptr, g_body_pipe = nullptr, g_clean_pipe = nullptr;
WGPUBuffer g_knob_first = nullptr, g_knob_half = nullptr, g_knob_flow[3][kLevels] = {}, g_knob_mix = nullptr;
WGPUBindGroup g_shrink_group[3][kLevels] = {}, g_flow_group[3][3][kLevels] = {}, g_judge_group = nullptr, g_mix_group[3] = {}, g_body_group[2] = {}, g_clean_group = nullptr;
WGPUTextureFormat g_format = WGPUTextureFormat_Undefined;
std::uint32_t g_width = 0, g_height = 0;
bool g_failed = false;

// relogio: a imagem k vale o instante s_k (em segundos de jogo); a tela mostra um pouco atras, entre as duas ultimas
double g_at[2] = {}, g_base = 0.0, g_waiting_at = 0.0, g_vblank = 1.0 / 60.0;
bool g_waiting = false;  // ja ha uma imagem pronta, esperando a hora dela
constexpr double kSlack = 0.005;  // folga: a imagem pode chegar ate 5 ms fora de hora sem o movimento tropecar
bool g_running = false;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
WGPUStringView view(const char *s) { return {s, std::strlen(s)}; }

Image make(WGPUDevice device, std::uint32_t w, std::uint32_t h, WGPUTextureFormat format) {
    WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.size = {std::max(w, 1u), std::max(h, 1u), 1};
    d.format = format;
    d.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
    Image i;
    i.texture = wgpuDeviceCreateTexture(device, &d);
    if (i.texture) i.view = wgpuTextureCreateView(i.texture, nullptr);
    return i;
}
void drop(Image &i) {
    if (i.view) wgpuTextureViewRelease(i.view);
    if (i.texture) wgpuTextureRelease(i.texture);
    i = {};
}
void drop(WGPUBindGroup &g) {
    if (g) wgpuBindGroupRelease(g);
    g = nullptr;
}
WGPUBuffer knob(WGPUDevice device) {
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = sizeof(Knobs);
    d.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    return wgpuDeviceCreateBuffer(device, &d);
}
WGPUBindGroup group(WGPUDevice device, WGPUTextureView a, WGPUTextureView b, WGPUTextureView guide, WGPUTextureView judge, WGPUBuffer knobs, WGPUTextureView from_a = nullptr, WGPUTextureView from_b = nullptr) {
    WGPUBindGroupEntry e[8] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    const WGPUTextureView views[4] = {a, b, guide, judge};
    for (std::uint32_t i = 0; i < 6; ++i) {
        e[i].binding = i;
        if (i < 4) e[i].textureView = views[i];
        else if (i == 4) e[i].sampler = g_sampler;
        else e[i].buffer = knobs, e[i].size = sizeof(Knobs);
    }
    e[6].binding = 6, e[6].textureView = from_a ? from_a : g_blank.view;
    e[7].binding = 7, e[7].textureView = from_b ? from_b : g_blank.view;
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 8;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(device, &d);
}

bool create(WGPUDevice device, WGPUTextureFormat format) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kFramesShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device, &md);
    if (!module) return false;
    WGPUBindGroupLayoutEntry le[8] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (std::uint32_t i = 0; i < 8; ++i) {
        le[i].binding = i;
        le[i].visibility = WGPUShaderStage_Fragment;
        if (i < 4 || i > 5) {
            le[i].texture.sampleType = WGPUTextureSampleType_Float;
            le[i].texture.viewDimension = WGPUTextureViewDimension_2D;
        } else if (i == 4) le[i].sampler.type = WGPUSamplerBindingType_Filtering;
        else le[i].buffer.type = WGPUBufferBindingType_Uniform;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(device, &pld);
    const auto pipe = [&](const char *entry, WGPUTextureFormat f) {
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = f;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module;
        fragment.entryPoint = view(entry);
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        rd.layout = layout;
        rd.vertex.module = module;
        rd.vertex.entryPoint = view("vs");
        rd.fragment = &fragment;
        return wgpuDeviceCreateRenderPipeline(device, &rd);
    };
    g_shrink = pipe("fs_shrink", WGPUTextureFormat_RGBA8Unorm);
    g_find = pipe("fs_flow", WGPUTextureFormat_RGBA16Float);
    g_weigh = pipe("fs_judge", WGPUTextureFormat_RGBA16Float);
    g_mix = pipe("fs_mix", format);
    g_body_pipe = pipe("fs_body", WGPUTextureFormat_RGBA16Float);
    g_clean_pipe = pipe("fs_clean", WGPUTextureFormat_RGBA16Float);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(layout);
    WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sd.magFilter = sd.minFilter = WGPUFilterMode_Linear;
    sd.addressModeU = sd.addressModeV = WGPUAddressMode_ClampToEdge;
    g_sampler = wgpuDeviceCreateSampler(device, &sd);
    g_knob_first = knob(device), g_knob_half = knob(device), g_knob_mix = knob(device);
    for (auto &side : g_knob_flow)
        for (WGPUBuffer &k : side) k = knob(device);
    g_blank = make(device, 1, 1, WGPUTextureFormat_RGBA8Unorm);
    g_judge = make(device, 1, 1, WGPUTextureFormat_RGBA16Float);
    return g_shrink && g_find && g_weigh && g_mix && g_body_pipe && g_clean_pipe && g_sampler && g_blank.view && g_judge.view;
}

void pass(WGPUCommandEncoder enc, WGPURenderPipeline p, WGPUBindGroup g, WGPUTextureView to) {
    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = to;
    color.loadOp = WGPULoadOp_Clear;
    color.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount = 1;
    rd.colorAttachments = &color;
    WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
    wgpuRenderPassEncoderSetPipeline(rp, p);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, g, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(rp);
    wgpuRenderPassEncoderRelease(rp);
}
// a imagem que esperava passa a valer: mede o movimento entre ela e a anterior
void promote(WGPUDevice device) {
    g_waiting = false;
    g_new = (g_new + 1) % 3;
    g_have = std::min(2, g_have + 1);
    g_at[0] = g_at[1];
    g_at[1] = g_waiting_at;
    WGPUQueue queue = wgpuDeviceGetQueue(device);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (int l = 0; l < kLevels; ++l) pass(enc, g_shrink, g_shrink_group[g_new][l], g_small[g_new][l].view);
    if (g_have == 2) {
        for (int side = 0; side < 3; ++side)
            for (int l = kLevels - 1; l >= 0; --l) pass(enc, g_find, g_flow_group[g_new][side][l], g_flow[side][l].view);
        pass(enc, g_weigh, g_judge_group, g_judge.view);
        pass(enc, g_clean_pipe, g_clean_group, g_clean.view);
        for (int i = 0; i < 2; ++i) pass(enc, g_body_pipe, g_body_group[i], g_body[i].view);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    wgpuQueueRelease(queue);
}
}  // namespace

void forget() { g_have = 0, g_running = g_waiting = false; }
bool ready() { return g_have == 2 || (g_waiting && g_have == 1); }

WGPUTextureView next(WGPUDevice device, WGPUTextureFormat format, std::uint32_t width, std::uint32_t height) {
    if (g_failed || !width || !height) return nullptr;
    if (!g_layout) {
        if (!create(device, format)) {
            std::fprintf(stderr, "[quadros] nao foi possivel preparar os quadros intermediarios nesta placa\n");
            g_failed = true;
            return nullptr;
        }
        g_format = format;
    }
    if (width != g_width || height != g_height) {
        forget();
        for (int i = 0; i < 3; ++i) {
            drop(g_full[i]), drop(g_mix_group[i]);
            for (int l = 0; l < kLevels; ++l) drop(g_small[i][l]), drop(g_shrink_group[i][l]), drop(g_flow_group[i][0][l]), drop(g_flow_group[i][1][l]), drop(g_flow_group[i][2][l]);
        }
        for (auto &side : g_flow)
            for (Image &f : side) drop(f);
        drop(g_judge_group), drop(g_clean_group), drop(g_clean);
        for (int i = 0; i < 2; ++i) drop(g_body[i]), drop(g_body_group[i]);
        g_width = width, g_height = height;
        const std::uint32_t factor = std::max(1u, (height + 135u) / 270u);
        WGPUQueue queue = wgpuDeviceGetQueue(device);
        const auto set = [&](WGPUBuffer b, Knobs k) { wgpuQueueWriteBuffer(queue, b, 0, &k, sizeof k); };
        set(g_knob_first, {0, static_cast<float>(factor), 0, 0, 0, 0, 0, 0});
        set(g_knob_half, {0, 2.0f, 0, 0, 0, 0, 0, 0});
        for (int side = 0; side < 3; ++side)
            for (int l = 0; l < kLevels; ++l) set(g_knob_flow[side][l], {0, 0, l == kLevels - 1 ? 1.0f : 0.0f, l == 0 && !side ? 3.0f : 1.0f, side == 0 ? 1.0f : side == 1 ? 0.0f : 2.0f, side == 0 ? 1.0f : side == 1 ? 2.0f : 0.0f, l >= 2 ? 2.0f : 1.0f, 0});
        wgpuQueueRelease(queue);
        for (int i = 0; i < 3; ++i) {
            g_full[i] = make(device, width, height, format);
            std::uint32_t w = width / factor, h = height / factor;
            for (int l = 0; l < kLevels; ++l, w /= 2, h /= 2) g_small[i][l] = make(device, w, h, WGPUTextureFormat_RGBA8Unorm);
        }
        std::uint32_t w = width / factor, h = height / factor;
        for (int l = 0; l < kLevels; ++l, w /= 2, h /= 2)
            for (auto &side : g_flow) side[l] = make(device, w, h, WGPUTextureFormat_RGBA16Float);
        for (int i = 0; i < 3; ++i)
            for (int l = 0; l < kLevels; ++l) {
                g_shrink_group[i][l] = group(device, l ? g_small[i][l - 1].view : g_full[i].view, g_blank.view, g_blank.view, g_blank.view, l ? g_knob_half : g_knob_first);
                // grupo i: a imagem nova e a i
                for (int side = 0; side < 3; ++side)
                    g_flow_group[i][side][l] = group(device, g_small[(i + 2) % 3][l].view, g_small[i][l].view, l + 1 < kLevels ? g_flow[side][l + 1].view : g_blank.view, g_blank.view, g_knob_flow[side][l]);
            }
        g_judge_group = group(device, g_blank.view, g_blank.view, g_flow[0][kLevels - 1].view, g_blank.view, g_knob_half);
        for (int i = 0; i < 2; ++i) {
            g_body[i] = make(device, width / factor, height / factor, WGPUTextureFormat_RGBA16Float);
            g_body_group[i] = group(device, g_blank.view, g_blank.view, g_flow[i + 1][0].view, g_blank.view, g_knob_half);
        }
        g_clean = make(device, width / factor, height / factor, WGPUTextureFormat_RGBA16Float);
        g_clean_group = group(device, g_blank.view, g_blank.view, g_flow[0][0].view, g_blank.view, g_knob_half);
        for (int i = 0; i < 3; ++i) g_mix_group[i] = group(device, g_full[(i + 2) % 3].view, g_full[i].view, g_clean.view, g_judge.view, g_knob_mix, g_body[0].view, g_body[1].view);
    }
    if (g_waiting) promote(device);
    return g_full[(g_new + 1) % 3].view;
}

void dump(WGPUDevice device, WGPUQueue queue);
void arrived(std::uint64_t count, double hz) {
    g_vblank = 1.0 / hz;
    g_waiting = true;
    g_waiting_at = static_cast<double>(count) / hz;
    if (g_waiting_at - g_at[1] > 4.5 * g_vblank || g_waiting_at <= g_at[1]) g_at[1] = g_waiting_at - 2.0 * g_vblank;  // ficou parado e voltou a mexer
    const double base = now() - g_at[1] + kSlack;
    if (!g_running || std::fabs(base - g_base) > 0.030) g_base = base;
    else g_base += (base - g_base) * 0.06;
    g_running = true;
}

float moment(WGPUDevice device, WGPUQueue queue) {
    const double cursor = now() - g_base;
    if (g_waiting && (g_have < 2 || cursor >= g_at[1])) {
        promote(device);
        dump(device, queue);
    }
    return static_cast<float>(std::clamp((cursor - g_at[0]) / std::max(g_at[1] - g_at[0], 1e-6), 0.0, 1.0));
}

// PN_QUADROS_TESTE=pasta: grava a imagem de antes, tres do meio e a de agora
void dump(WGPUDevice device, WGPUQueue queue) {
    static const char *const dir = std::getenv("PN_QUADROS_TESTE");
    static int n = 0;
    if (!dir || g_have != 2 || ++n < 8 || n > 40 || n % 8) return;
    const std::uint32_t row = (g_width * 4 + 255) & ~255u;
    for (int k = 0; k < 5; ++k) {
        Image to = make(device, g_width, g_height, g_format);
        WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.size = static_cast<std::uint64_t>(row) * g_height;
        bd.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
        WGPUBuffer read = wgpuDeviceCreateBuffer(device, &bd);
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(device, nullptr);
        draw(queue, enc, to.view, static_cast<float>(k) * 0.25f);
        WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = to.texture;
        WGPUTexelCopyBufferInfo into = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        into.buffer = read;
        into.layout.bytesPerRow = row;
        into.layout.rowsPerImage = g_height;
        const WGPUExtent3D size = {g_width, g_height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(enc, &from, &into, &size);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        wgpuQueueSubmit(queue, 1, &cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(read, WGPUMapMode_Read, 0, bd.size, cb);
#ifndef __EMSCRIPTEN__
        while (!done) wgpuDevicePoll(device, true, nullptr);
#endif
        const auto *px = static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(read, 0, bd.size));
        const std::string name = std::string(dir) + "/q" + std::to_string(n) + "_" + std::to_string(k) + ".ppm";
        if (std::FILE *f = px ? std::fopen(name.c_str(), "wb") : nullptr) {
            std::fprintf(f, "P6\n%u %u\n255\n", g_width, g_height);
            const bool bgr = g_format == WGPUTextureFormat_BGRA8Unorm;
            for (std::uint32_t y = 0; y < g_height; ++y)
                for (std::uint32_t x = 0; x < g_width; ++x) {
                    const std::uint8_t *p = px + static_cast<std::size_t>(y) * row + x * 4;
                    const std::uint8_t c[3] = {p[bgr ? 2 : 0], p[1], p[bgr ? 0 : 2]};
                    std::fwrite(c, 1, 3, f);
                }
            std::fclose(f);
        }
        wgpuBufferRelease(read);
        drop(to);
    }
}


void draw(WGPUQueue queue, WGPUCommandEncoder encoder, WGPUTextureView target, float t) {
    const Knobs k{g_have == 2 ? t : 1.0f, 0, 0, 0, 0, 0, 0, 0};
    wgpuQueueWriteBuffer(queue, g_knob_mix, 0, &k, sizeof k);
    pass(encoder, g_mix, g_mix_group[g_new], target);
}
}  // namespace ps2::gs::gpu::quadros
