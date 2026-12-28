struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    options: u32,
    look: vec4<f32>,  // [Projeto N] brilho, contraste, saturacao, temperatura
    extra: vec4<f32>,  // nitidez dos videos, divisao do antes e depois (negativo = desligada), inicio da imagem de antes e o que vale nela (bits; os mesmos de options, 256 = cores)
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;
@group(0) @binding(2) var smoothed: texture_2d<f32>;  // [Projeto N] imagem ja suavizada pelo SMAA (options & 4)

var<private> before: bool = false;  // desenhando o lado "antes": a imagem guardada
var<private> opts: u32 = 0u;

// options: 1 = suavizacao rapida, 2 = reducao por area, 4 = usa a imagem do SMAA, 8 = linhas de TV, 16 = TV de tubo

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

fn texel(base: u32, x: i32, y: i32) -> vec4<f32> {
    let cx = u32(clamp(x, 0, i32(blit.width) - 1));
    let cy = u32(clamp(y, 0, i32(blit.height) - 1));
    if (before) { return unpack4x8unorm(pixels[bitcast<u32>(blit.extra.z) + cy * blit.width + cx]); }
    if ((opts & 4u) != 0u) { return textureLoad(smoothed, vec2<u32>(cx, cy), 0); }
    return unpack4x8unorm(pixels[base + cy * blit.width + cx]);
}

// [Projeto N] imagem maior que a janela: media de todos os pontos cobertos por cada ponto da tela.
// O bilinear comum le so 2x2 e pula o resto (em 4x/5x o serrilhado voltava ai).
fn area(base: u32, t: vec2<f32>, ratio: vec2<f32>) -> vec4<f32> {
    let reach = ratio * 0.5 + 0.5;
    let first = vec2<i32>(floor(t - reach));
    let last = vec2<i32>(floor(t + reach));
    var sum = vec4<f32>(0.0);
    var total = 0.0;
    for (var y = first.y; y <= last.y; y++) {
        let wy = clamp(reach.y - abs(f32(y) + 0.5 - t.y), 0.0, 1.0);
        if (wy <= 0.0) { continue; }
        for (var x = first.x; x <= last.x; x++) {
            let w = wy * clamp(reach.x - abs(f32(x) + 0.5 - t.x), 0.0, 1.0);
            if (w <= 0.0) { continue; }
            sum += texel(base, x, y) * w;
            total += w;
        }
    }
    return sum / total;
}

fn sample(base: u32, uv: vec2<f32>) -> vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let ratio = size / vec2<f32>(f32(blit.out_width), f32(blit.out_height));
    if ((opts & 2u) != 0u && max(ratio.x, ratio.y) > 1.0) { return area(base, uv * size, max(ratio, vec2<f32>(1.0))); }
    let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
    let t = uv * size;
    let d = fract(t) - 0.5;
    let region = 0.5 - 0.5 / scale;
    let p = floor(t) + (d - clamp(d, -region, region)) * scale;
    let origin = floor(p);
    let f = p - origin;
    let x = i32(origin.x);
    let y = i32(origin.y);
    let top = mix(texel(base, x, y), texel(base, x + 1, y), f.x);
    let bottom = mix(texel(base, x, y + 1), texel(base, x + 1, y + 1), f.x);
    return mix(top, bottom, f.y);
}

fn scene(uv: vec2<f32>) -> vec3<f32> {
    var c = sample(blit.current, uv).rgb;
    if (blit.blend != 0u && (opts & 4u) == 0u && !before) { c = (c + sample(blit.previous, uv).rgb) * 0.5; }
    return c;
}

fn luma(c: vec3<f32>) -> f32 { return dot(c, vec3<f32>(0.299, 0.587, 0.114)); }

fn edge_aa(uv: vec2<f32>, center: vec3<f32>) -> vec3<f32> {
    // Fast approximate edge AA, evaluated in image space. Flat regions return
    // unchanged, while edge direction controls subpixel reconstruction.
    let texel_step = 1.0 / vec2<f32>(f32(blit.width), f32(blit.height));
    let nw = luma(scene(uv + texel_step * vec2<f32>(-1.0, -1.0)));
    let ne = luma(scene(uv + texel_step * vec2<f32>(1.0, -1.0)));
    let sw = luma(scene(uv + texel_step * vec2<f32>(-1.0, 1.0)));
    let se = luma(scene(uv + texel_step * vec2<f32>(1.0, 1.0)));
    let m = luma(center);
    let low = min(m, min(min(nw, ne), min(sw, se)));
    let high = max(m, max(max(nw, ne), max(sw, se)));
    if (high - low < max(0.0312, high * 0.125)) { return center; }
    var direction = vec2<f32>(-((nw + ne) - (sw + se)), (nw + sw) - (ne + se));
    let reduce = max((nw + ne + sw + se) * 0.03125, 0.0078125);
    direction = clamp(direction / (min(abs(direction.x), abs(direction.y)) + reduce), vec2<f32>(-8.0), vec2<f32>(8.0)) * texel_step;
    let a = 0.5 * (scene(uv - direction / 6.0) + scene(uv + direction / 6.0));
    let b = a * 0.5 + 0.25 * (scene(uv - direction * 0.5) + scene(uv + direction * 0.5));
    let lb = luma(b);
    return select(b, a, lb < low || lb > high);
}

// [Projeto N] Filtro de TV antiga: 240 linhas, como a imagem que uma TV de tubo mostrava.
fn picture(uv: vec2<f32>) -> vec3<f32> {
    let c = scene(uv);
    if ((opts & 1u) != 0u) { return edge_aa(uv, c); }
    return c;
}

fn beam(uv: vec2<f32>, c: vec3<f32>, strength: f32) -> vec3<f32> {
    let line = abs(fract(uv.y * 240.0) - 0.5) * 2.0;  // 0 no meio da linha, 1 entre duas linhas
    // as partes claras "engordam" a linha, como no tubo
    let width = mix(1.0, 0.45, luma(c));
    return c * (1.0 - strength * width * smoothstep(0.15, 1.0, line));
}

fn tube(position: vec2<f32>, uv: vec2<f32>) -> vec3<f32> {
    let p = uv * 2.0 - 1.0;
    let q = p * (1.0 + vec2<f32>(p.y * p.y * 0.028, p.x * p.x * 0.045));
    let at = q * 0.5 + 0.5;
    let edge = (1.0 - smoothstep(vec2<f32>(0.992), vec2<f32>(1.0), abs(q)));
    let px = vec2<f32>(1.0 / 640.0, 1.0 / 480.0);
    var c = picture(at) * 0.6 + (scene(at + vec2<f32>(px.x * 0.7, 0.0)) + scene(at - vec2<f32>(px.x * 0.7, 0.0))) * 0.2;
    // brilho que vaza ao redor das partes claras
    var glow = vec3<f32>(0.0);
    for (var i = 0; i < 8; i++) {
        let a = f32(i) * 0.785398;
        glow += scene(at + vec2<f32>(cos(a), sin(a)) * px * 3.5);
    }
    glow = glow / 8.0;
    c += glow * glow * 0.16;
    c = beam(at, c, 0.55);
    // trios vermelho/verde/azul da tela
    let column = u32(position.x) % 3u;
    let mask = select(select(vec3<f32>(0.86, 0.86, 1.10), vec3<f32>(0.86, 1.10, 0.86), column == 1u), vec3<f32>(1.10, 0.86, 0.86), column == 0u);
    c = c * mask * 1.22;
    let shade = 1.0 - 0.22 * dot(p * p, p * p) * 0.5;
    return c * shade * edge.x * edge.y;
}

// Videos do disco (512x448, aumentados na hora de desenhar): realca as bordas conforme o contraste em volta, sem criar halo
fn sharpen(uv: vec2<f32>, center: vec3<f32>, amount: f32) -> vec3<f32> {
    let step = 1.0 / vec2<f32>(512.0, 448.0);
    let a = scene(uv - vec2<f32>(0.0, step.y));
    let b = scene(uv - vec2<f32>(step.x, 0.0));
    let d = scene(uv + vec2<f32>(step.x, 0.0));
    let e = scene(uv + vec2<f32>(0.0, step.y));
    let low = min(center, min(min(a, b), min(d, e)));
    let high = max(center, max(max(a, b), max(d, e)));
    let room = sqrt(clamp(min(low, 1.0 - high) / max(high, vec3<f32>(0.004)), vec3<f32>(0.0), vec3<f32>(1.0)));
    let w = -room * mix(0.10, 0.20, amount);
    return clamp((center + (a + b + d + e) * w) / (1.0 + 4.0 * w), low - 0.04, high + 0.04);
}

fn grade(c: vec3<f32>) -> vec3<f32> {
    var o = c * vec3<f32>(1.0 + blit.look.w * 0.10, 1.0 + blit.look.w * 0.015, 1.0 - blit.look.w * 0.12);
    o = (o - 0.46) * blit.look.y + 0.46 + blit.look.x;
    let grey = luma(o);
    // o que ja e muito colorido ganha menos (senao o laranja e o verde estouram)
    let vivid = max(o.r, max(o.g, o.b)) - min(o.r, min(o.g, o.b));
    let gain = select(blit.look.z, 1.0 + (blit.look.z - 1.0) * (1.0 - 0.6 * clamp(vivid, 0.0, 1.0)), blit.look.z > 1.0);
    return vec3<f32>(grey) + (o - grey) * gain;
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    var c: vec3<f32>;
    opts = blit.options;
    let split = blit.extra.y;
    if (split >= 0.0) {
        let far = abs(in.uv.x - split) * f32(blit.out_width);
        if (far < 1.5) { return vec4<f32>(1.0, 1.0, 1.0, 1.0); }
        if (in.uv.x < split) {
            before = true;
            opts = bitcast<u32>(blit.extra.w);
        }
    }
    if ((opts & 16u) != 0u) { c = tube(in.position.xy, in.uv); }
    else {
        c = picture(in.uv);
        if (blit.extra.x > 0.0 && !before) { c = sharpen(in.uv, c, blit.extra.x); }
        if ((opts & 8u) != 0u) { c = beam(in.uv, c, 0.38) * 1.10; }
    }
    if (!before || (opts & 256u) != 0u) { c = grade(c); }
    return vec4<f32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
}

// [Projeto N] imagem do jogo sem escala, entrada do SMAA
@fragment
fn fs_raw(in: VertexOut) -> @location(0) vec4<f32> {
    let p = vec2<u32>(in.position.xy);
    let at = p.y * blit.width + p.x;
    var c = unpack4x8unorm(pixels[blit.current + at]);
    if (blit.blend != 0u) { c = (c + unpack4x8unorm(pixels[blit.previous + at])) * 0.5; }
    return vec4<f32>(c.rgb, 1.0);
}
