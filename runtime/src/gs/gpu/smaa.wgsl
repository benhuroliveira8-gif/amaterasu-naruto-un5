// SMAA 1x (Jimenez, Echevarria, Sousa, Gutierrez - http://www.iryoku.com/smaa/), licenca MIT em third_party/smaa.
// Portado de SMAA.hlsl para WGSL pelo Projeto Amaterasu, com os valores do modo ULTRA e bordas por cor.
const THRESHOLD: f32 = 0.05;
const MAX_STEPS: f32 = 32.0;
const MAX_STEPS_DIAG: f32 = 16.0;
const CORNER: f32 = 0.25;
const AREA_PIXEL: vec2<f32> = vec2<f32>(1.0 / 160.0, 1.0 / 560.0);

@group(0) @binding(0) var t0: texture_2d<f32>;
@group(0) @binding(1) var t1: texture_2d<f32>;
@group(0) @binding(2) var t2: texture_2d<f32>;
@group(0) @binding(3) var lin: sampler;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

fn size() -> vec2<f32> { return vec2<f32>(textureDimensions(t0)); }

// ---- 1a passada: bordas ----
fn color_at(p: vec2<i32>) -> vec3<f32> {
    return textureLoad(t0, clamp(p, vec2<i32>(0), vec2<i32>(textureDimensions(t0)) - 1), 0).rgb;
}
fn delta(a: vec3<f32>, b: vec3<f32>) -> f32 {
    let t = abs(a - b);
    return max(max(t.r, t.g), t.b);
}

@fragment
fn fs_edges(in: VertexOut) -> @location(0) vec4<f32> {
    let p = vec2<i32>(in.position.xy);
    let c = color_at(p);
    let d = vec2<f32>(delta(c, color_at(p + vec2<i32>(-1, 0))), delta(c, color_at(p + vec2<i32>(0, -1))));
    var edges = step(vec2<f32>(THRESHOLD), d);
    if (edges.x + edges.y == 0.0) { return vec4<f32>(0.0); }
    let rb = vec2<f32>(delta(c, color_at(p + vec2<i32>(1, 0))), delta(c, color_at(p + vec2<i32>(0, 1))));
    let ll = vec2<f32>(delta(c, color_at(p + vec2<i32>(-2, 0))), delta(c, color_at(p + vec2<i32>(0, -2))));
    let m = max(max(d, rb), ll);
    edges *= step(vec2<f32>(max(m.x, m.y)), 2.0 * d);
    return vec4<f32>(edges, 0.0, 0.0);
}

// ---- 2a passada: pesos (t0 = bordas, t1 = areas, t2 = busca) ----
fn edge(uv: vec2<f32>) -> vec2<f32> { return textureSampleLevel(t0, lin, uv, 0.0).rg; }
fn edge_off(uv: vec2<f32>, o: vec2<f32>) -> vec2<f32> { return textureSampleLevel(t0, lin, uv + o / size(), 0.0).rg; }

fn decode2(e: vec2<f32>) -> vec2<f32> { return round(vec2<f32>(e.x * abs(5.0 * e.x - 3.75), e.y)); }

struct Diag { d: vec2<f32>, e: vec2<f32> }

fn search_diag1(uv: vec2<f32>, dir: vec2<f32>) -> Diag {
    let px = 1.0 / size();
    var at = uv;
    var o = Diag(vec2<f32>(-1.0, 1.0), vec2<f32>(0.0));
    while (o.d.x < MAX_STEPS_DIAG - 1.0 && o.d.y > 0.9) {
        at += px * dir;
        o.d.x += 1.0;
        o.e = edge(at);
        o.d.y = dot(o.e, vec2<f32>(0.5));
    }
    return o;
}
fn search_diag2(uv: vec2<f32>, dir: vec2<f32>) -> Diag {
    let px = 1.0 / size();
    var at = uv + vec2<f32>(0.25 * px.x, 0.0);
    var o = Diag(vec2<f32>(-1.0, 1.0), vec2<f32>(0.0));
    while (o.d.x < MAX_STEPS_DIAG - 1.0 && o.d.y > 0.9) {
        at += px * dir;
        o.d.x += 1.0;
        o.e = decode2(edge(at));
        o.d.y = dot(o.e, vec2<f32>(0.5));
    }
    return o;
}
fn area_diag(dist: vec2<f32>, e: vec2<f32>) -> vec2<f32> {
    var uv = AREA_PIXEL * (20.0 * e + dist) + 0.5 * AREA_PIXEL;
    uv.x += 0.5;
    return textureSampleLevel(t1, lin, uv, 0.0).rg;
}

fn diag_weights(uv: vec2<f32>, e: vec2<f32>) -> vec2<f32> {
    let px = 1.0 / size();
    var w = vec2<f32>(0.0);
    var a = vec2<f32>(0.0);  // distancia, fim
    if (e.r > 0.0) {
        let s = search_diag1(uv, vec2<f32>(-1.0, 1.0));
        a = s.d;
        if (s.e.y > 0.9) { a.x += 1.0; }
    }
    var b = search_diag1(uv, vec2<f32>(1.0, -1.0)).d;
    if (a.x + b.x > 2.0) {
        let p = uv + vec2<f32>(-a.x + 0.25, a.x) * px;
        let q = uv + vec2<f32>(b.x, -b.x - 0.25) * px;
        let c0 = decode2(edge_off(p, vec2<f32>(-1.0, 0.0)));
        let c1 = decode2(edge_off(q, vec2<f32>(1.0, 0.0)));
        var cc = vec2<f32>(2.0 * c0.y + c0.x, 2.0 * c1.y + c1.x);
        if (a.y >= 0.9) { cc.x = 0.0; }
        if (b.y >= 0.9) { cc.y = 0.0; }
        w += area_diag(vec2<f32>(a.x, b.x), cc);
    }
    a = search_diag2(uv, vec2<f32>(-1.0, -1.0)).d;
    b = vec2<f32>(0.0);
    if (edge_off(uv, vec2<f32>(1.0, 0.0)).r > 0.0) {
        let s = search_diag2(uv, vec2<f32>(1.0, 1.0));
        b = s.d;
        if (s.e.y > 0.9) { b.x += 1.0; }
    }
    if (a.x + b.x > 2.0) {
        let p = uv - a.x * px;
        let q = uv + b.x * px;
        let c1 = edge_off(q, vec2<f32>(1.0, 0.0));
        var cc = vec2<f32>(2.0 * edge_off(p, vec2<f32>(-1.0, 0.0)).g + edge_off(p, vec2<f32>(0.0, -1.0)).r, 2.0 * c1.g + c1.r);
        if (a.y >= 0.9) { cc.x = 0.0; }
        if (b.y >= 0.9) { cc.y = 0.0; }
        w += area_diag(vec2<f32>(a.x, b.x), cc).yx;
    }
    return w;
}

fn search_length(e: vec2<f32>, offset: f32) -> f32 {
    let scale = vec2<f32>(66.0, 33.0) * vec2<f32>(0.5, -1.0) + vec2<f32>(-1.0, 1.0);
    let bias = vec2<f32>(66.0, 33.0) * vec2<f32>(offset, 1.0) + vec2<f32>(0.5, -0.5);
    let p = vec2<i32>(floor(scale * e + bias));
    return textureLoad(t2, clamp(p, vec2<i32>(0), vec2<i32>(63, 15)), 0).r;
}
fn step_length(e: vec2<f32>, offset: f32) -> f32 { return 3.25 - (255.0 / 127.0) * search_length(e, offset); }

// Anda de 2 em 2 pontos no eixo pedido; sinal -1 = esquerda/cima, +1 = direita/baixo. Devolve a coordenada em pixels.
fn search_x(start: vec2<f32>, sign: f32) -> f32 {
    let px = 1.0 / size();
    var at = start;
    let end = start.x + sign * 2.0 * MAX_STEPS * px.x;
    var e = vec2<f32>(0.0, 1.0);
    while ((end - at.x) * sign > 0.0 && e.g > 0.8281 && e.r == 0.0) {
        e = edge(at);
        at.x += sign * 2.0 * px.x;
    }
    return at.x - sign * px.x * step_length(e, select(0.0, 0.5, sign > 0.0));
}
fn search_y(start: vec2<f32>, sign: f32) -> f32 {
    let px = 1.0 / size();
    var at = start;
    let end = start.y + sign * 2.0 * MAX_STEPS * px.y;
    var e = vec2<f32>(1.0, 0.0);
    while ((end - at.y) * sign > 0.0 && e.r > 0.8281 && e.g == 0.0) {
        e = edge(at);
        at.y += sign * 2.0 * px.y;
    }
    return at.y - sign * px.y * step_length(e.yx, select(0.0, 0.5, sign > 0.0));
}
fn area(dist: vec2<f32>, e1: f32, e2: f32) -> vec2<f32> {
    return textureSampleLevel(t1, lin, AREA_PIXEL * (16.0 * round(4.0 * vec2<f32>(e1, e2)) + dist) + 0.5 * AREA_PIXEL, 0.0).rg;
}

@fragment
fn fs_weights(in: VertexOut) -> @location(0) vec4<f32> {
    let e0 = textureLoad(t0, vec2<i32>(in.position.xy), 0).rg;
    if (e0.x + e0.y == 0.0) { return vec4<f32>(0.0); }
    var e = e0;
    let px = 1.0 / size();
    let pix = in.position.xy;
    let uv = pix * px;
    var w = vec4<f32>(0.0);
    if (e.g > 0.0) {
        let diag = diag_weights(uv, e);
        if (diag.x + diag.y == 0.0) {
            let l = search_x(uv + vec2<f32>(-0.25, -0.125) * px, -1.0);
            let r = search_x(uv + vec2<f32>(1.25, -0.125) * px, 1.0);
            let y = uv.y - 0.25 * px.y;
            let d = abs(round(vec2<f32>(l, r) * size().x - pix.x));
            let e1 = edge(vec2<f32>(l, y)).r;
            let e2 = edge_off(vec2<f32>(r, y), vec2<f32>(1.0, 0.0)).r;
            let lr = step(d.xy, d.yx);
            let rounding = (1.0 - CORNER) * lr / (lr.x + lr.y);
            let a = vec2<f32>(l, uv.y);
            let b = vec2<f32>(r, uv.y);
            var f = vec2<f32>(1.0);
            f.x -= rounding.x * edge_off(a, vec2<f32>(0.0, 1.0)).r;
            f.x -= rounding.y * edge_off(b, vec2<f32>(1.0, 1.0)).r;
            f.y -= rounding.x * edge_off(a, vec2<f32>(0.0, -2.0)).r;
            f.y -= rounding.y * edge_off(b, vec2<f32>(1.0, -2.0)).r;
            let v = area(sqrt(d), e1, e2) * saturate(f);
            w.r = v.x;
            w.g = v.y;
        } else {
            w.r = diag.x;
            w.g = diag.y;
            e.r = 0.0;
        }
    }
    if (e.r > 0.0) {
        let t = search_y(uv + vec2<f32>(-0.125, -0.25) * px, -1.0);
        let m = search_y(uv + vec2<f32>(-0.125, 1.25) * px, 1.0);
        let x = uv.x - 0.25 * px.x;
        let d = abs(round(vec2<f32>(t, m) * size().y - pix.y));
        let e1 = edge(vec2<f32>(x, t)).g;
        let e2 = edge_off(vec2<f32>(x, m), vec2<f32>(0.0, 1.0)).g;
        let lr = step(d.xy, d.yx);
        let rounding = (1.0 - CORNER) * lr / (lr.x + lr.y);
        let a = vec2<f32>(uv.x, t);
        let b = vec2<f32>(uv.x, m);
        var f = vec2<f32>(1.0);
        f.x -= rounding.x * edge_off(a, vec2<f32>(1.0, 0.0)).g;
        f.x -= rounding.y * edge_off(b, vec2<f32>(1.0, 1.0)).g;
        f.y -= rounding.x * edge_off(a, vec2<f32>(-2.0, 0.0)).g;
        f.y -= rounding.y * edge_off(b, vec2<f32>(-2.0, 1.0)).g;
        let v = area(sqrt(d), e1, e2) * saturate(f);
        w.b = v.x;
        w.a = v.y;
    }
    return w;
}

// ---- 3a passada: mistura (t0 = imagem, t1 = pesos) ----
@fragment
fn fs_blend(in: VertexOut) -> @location(0) vec4<f32> {
    let p = vec2<i32>(in.position.xy);
    let last = vec2<i32>(textureDimensions(t0)) - 1;
    let here = textureLoad(t1, p, 0);
    let a = vec4<f32>(textureLoad(t1, min(p + vec2<i32>(1, 0), last), 0).a, textureLoad(t1, min(p + vec2<i32>(0, 1), last), 0).g, here.z, here.x);
    if (dot(a, vec4<f32>(1.0)) < 1e-5) { return vec4<f32>(textureLoad(t0, p, 0).rgb, 1.0); }
    let h = max(a.x, a.z) > max(a.y, a.w);
    let offset = select(vec4<f32>(0.0, a.y, 0.0, a.w), vec4<f32>(a.x, 0.0, a.z, 0.0), h);
    var weight = select(a.yw, a.xz, h);
    weight /= weight.x + weight.y;
    let px = 1.0 / size();
    let uv = in.position.xy * px;
    let c = weight.x * textureSampleLevel(t0, lin, uv + offset.xy * px, 0.0).rgb + weight.y * textureSampleLevel(t0, lin, uv - offset.zw * px, 0.0).rgb;
    return vec4<f32>(c, 1.0);
}
