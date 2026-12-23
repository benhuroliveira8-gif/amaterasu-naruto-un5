#include "pn_smaa.hpp"

#include <cstdio>
#include <cstring>

#include "AreaTex.h"
#include "SearchTex.h"

extern const char kSmaaShader[];

namespace ps2::gs::gpu::smaa {
namespace {
struct Image {
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
};
Image g_color, g_edges, g_weights, g_out, g_area, g_search, g_dummy;
WGPURenderPipeline g_pipe[3] = {};
WGPUBindGroup g_groups[3] = {};
WGPUBindGroupLayout g_layout = nullptr;
WGPUSampler g_sampler = nullptr;
std::uint32_t g_width = 0, g_height = 0;
bool g_failed = false;

WGPUStringView view(const char *s) { return {s, std::strlen(s)}; }

Image make(WGPUDevice device, std::uint32_t w, std::uint32_t h, WGPUTextureFormat format, bool target) {
    WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.size = {w, h, 1};
    d.format = format;
    d.usage = WGPUTextureUsage_TextureBinding | (target ? WGPUTextureUsage_RenderAttachment : WGPUTextureUsage_CopyDst);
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

void upload(WGPUQueue queue, const Image &i, const unsigned char *data, std::uint32_t w, std::uint32_t h, std::uint32_t bytes) {
    WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    to.texture = i.texture;
    WGPUTexelCopyBufferLayout from = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    from.bytesPerRow = w * bytes;
    from.rowsPerImage = h;
    const WGPUExtent3D size = {w, h, 1};
    wgpuQueueWriteTexture(queue, &to, data, static_cast<std::size_t>(w) * h * bytes, &from, &size);
}

bool create(WGPUDevice device, WGPUQueue queue) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kSmaaShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(device, &md);
    if (!module) return false;
    WGPUBindGroupLayoutEntry le[4] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (std::uint32_t i = 0; i < 4; ++i) {
        le[i].binding = i;
        le[i].visibility = WGPUShaderStage_Fragment;
        if (i < 3) {
            le[i].texture.sampleType = WGPUTextureSampleType_Float;
            le[i].texture.viewDimension = WGPUTextureViewDimension_2D;
        } else {
            le[i].sampler.type = WGPUSamplerBindingType_Filtering;
        }
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 4;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    WGPUPipelineLayout layout = wgpuDeviceCreatePipelineLayout(device, &pld);
    const char *entry[3] = {"fs_edges", "fs_weights", "fs_blend"};
    const WGPUTextureFormat format[3] = {WGPUTextureFormat_RG8Unorm, WGPUTextureFormat_RGBA8Unorm, WGPUTextureFormat_RGBA8Unorm};
    for (int i = 0; i < 3; ++i) {
        WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
        color.format = format[i];
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module;
        fragment.entryPoint = view(entry[i]);
        fragment.targetCount = 1;
        fragment.targets = &color;
        WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        rd.layout = layout;
        rd.vertex.module = module;
        rd.vertex.entryPoint = view("vs");
        rd.fragment = &fragment;
        g_pipe[i] = wgpuDeviceCreateRenderPipeline(device, &rd);
    }
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(layout);
    WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sd.magFilter = sd.minFilter = WGPUFilterMode_Linear;
    sd.addressModeU = sd.addressModeV = WGPUAddressMode_ClampToEdge;
    g_sampler = wgpuDeviceCreateSampler(device, &sd);
    g_area = make(device, AREATEX_WIDTH, AREATEX_HEIGHT, WGPUTextureFormat_RG8Unorm, false);
    g_search = make(device, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, WGPUTextureFormat_R8Unorm, false);
    if (!g_pipe[0] || !g_pipe[1] || !g_pipe[2] || !g_sampler || !g_area.view || !g_search.view) return false;
    upload(queue, g_area, areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, 2);
    upload(queue, g_search, searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1);
    return true;
}
}  // namespace

WGPUTextureView prepare(WGPUDevice device, WGPUQueue queue, std::uint32_t width, std::uint32_t height) {
    if (!width || !height) {
        if (!g_dummy.view) g_dummy = make(device, 1, 1, WGPUTextureFormat_RGBA8Unorm, false);
        return g_dummy.view;
    }
    if (g_failed) return nullptr;
    if (!g_layout && !create(device, queue)) {
        std::fprintf(stderr, "[pn-smaa] nao foi possivel preparar o SMAA nesta placa\n");
        g_failed = true;
        return nullptr;
    }
    if (width == g_width && height == g_height) return g_out.view;
    for (WGPUBindGroup &g : g_groups) {
        if (g) wgpuBindGroupRelease(g);
        g = nullptr;
    }
    drop(g_color), drop(g_edges), drop(g_weights), drop(g_out);
    g_color = make(device, width, height, WGPUTextureFormat_RGBA8Unorm, true);
    g_edges = make(device, width, height, WGPUTextureFormat_RG8Unorm, true);
    g_weights = make(device, width, height, WGPUTextureFormat_RGBA8Unorm, true);
    g_out = make(device, width, height, WGPUTextureFormat_RGBA8Unorm, true);
    if (!g_color.view || !g_edges.view || !g_weights.view || !g_out.view) {
        g_failed = true;
        return nullptr;
    }
    const WGPUTextureView in[3][3] = {{g_color.view, g_area.view, g_search.view}, {g_edges.view, g_area.view, g_search.view}, {g_color.view, g_weights.view, g_search.view}};
    for (int i = 0; i < 3; ++i) {
        WGPUBindGroupEntry be[4] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        for (std::uint32_t k = 0; k < 4; ++k) {
            be[k].binding = k;
            if (k < 3) be[k].textureView = in[i][k];
            else be[k].sampler = g_sampler;
        }
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_layout;
        bd.entryCount = 4;
        bd.entries = be;
        g_groups[i] = wgpuDeviceCreateBindGroup(device, &bd);
    }
    g_width = width;
    g_height = height;
    return g_out.view;
}

WGPUTextureView input() { return g_color.view; }

void encode(WGPUCommandEncoder encoder) {
    const WGPUTextureView target[3] = {g_edges.view, g_weights.view, g_out.view};
    for (int i = 0; i < 3; ++i) {
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = target[i];
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 1;
        rd.colorAttachments = &color;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(encoder, &rd);
        wgpuRenderPassEncoderSetPipeline(rp, g_pipe[i]);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_groups[i], 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
}
}  // namespace ps2::gs::gpu::smaa
