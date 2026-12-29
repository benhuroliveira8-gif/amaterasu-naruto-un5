// [Projeto N] Quadros intermediarios: o jogo faz 30 imagens por segundo; aqui o movimento entre duas delas e medido e as
// imagens do meio sao montadas. Movimento em pontos da imagem reduzida, metade para cada lado do instante do meio.
struct Knobs {
    t: f32,        // instante entre a imagem de antes (0) e a de agora (1)
    factor: f32,   // reducao da primeira copia
    first: f32,    // 1 no nivel mais grosso
    pad: f32,
    side_a: f32,   // de onde o movimento e medido: 1 e 1 no instante do meio; 0 e 2 a partir da imagem a; 2 e 0 a partir da b
    side_b: f32,
    extra: vec2<f32>,
}
@group(0) @binding(0) var a: texture_2d<f32>;
@group(0) @binding(1) var b: texture_2d<f32>;
@group(0) @binding(2) var guide: texture_2d<f32>;
@group(0) @binding(3) var judge: texture_2d<f32>;
@group(0) @binding(4) var smp: sampler;
@group(0) @binding(5) var<uniform> knobs: Knobs;
@group(0) @binding(6) var from_a: texture_2d<f32>;
@group(0) @binding(7) var from_b: texture_2d<f32>;

@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}

fn at(t: texture_2d<f32>, p: vec2<i32>) -> vec3<f32> {
    return textureLoad(t, clamp(p, vec2<i32>(0), vec2<i32>(textureDimensions(t)) - 1), 0).rgb;
}

// media de um bloco
@fragment
fn fs_shrink(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let n = i32(knobs.factor);
    let o = vec2<i32>(pos.xy) * n;
    var sum = vec3<f32>(0.0);
    for (var y = 0; y < n; y++) {
        for (var x = 0; x < n; x++) { sum += at(a, o + vec2<i32>(x, y)); }
    }
    return vec4<f32>(sum / f32(n * n), 1.0);
}

fn differ(p: vec2<f32>, v: vec2<f32>, size: vec2<f32>, reach: i32) -> f32 {
    var sum = 0.0;
    var total = 0.0;
    for (var y = -reach; y <= reach; y++) {
        for (var x = -reach; x <= reach; x++) {
            let q = p + vec2<f32>(f32(x), f32(y)) * (3.0 / f32(reach));
            let pa = (q - v * knobs.side_a) / size;
            let pb = (q + v * knobs.side_b) / size;
            let d = abs(textureSampleLevel(a, smp, pa, 0.0).rgb - textureSampleLevel(b, smp, pb, 0.0).rgb);
            let w = 1.0 / (1.0 + 0.35 * f32(x * x + y * y));
            sum += min(d.x + d.y + d.z, 0.9) * w;
            total += w;
        }
    }
    let ea = (p - v * knobs.side_a) / size;
    let eb = (p + v * knobs.side_b) / size;
    let out = max(max(max(-ea.x, ea.x - 1.0), max(-ea.y, ea.y - 1.0)), max(max(-eb.x, eb.x - 1.0), max(-eb.y, eb.y - 1.0)));
    return sum / total + select(0.0, 0.25, out > 0.0);
}

// procura do movimento, do grosso para o fino. xy = movimento, z = diferenca que sobrou
@fragment
fn fs_flow(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let size = vec2<f32>(textureDimensions(a));
    let p = pos.xy;
    var best = vec2<f32>(0.0);
    let reach = i32(knobs.extra.x);  // janela comparada: larga nos niveis grossos, onde ha poucos pontos
    var low = differ(p, best, size, reach) - 0.012;  // parado ganha no empate
    if (knobs.first > 0.5) {
        for (var y = -5; y <= 5; y++) {
            for (var x = -7; x <= 7; x++) {
                let v = vec2<f32>(f32(x), f32(y));
                let c = differ(p, v, size, 2) + 0.0035 * length(v);
                if (c < low) { low = c; best = v; }
            }
        }
    } else {
        let gs = vec2<i32>(textureDimensions(guide));
        let g = vec2<i32>(p * vec2<f32>(gs) / size);
        var spot = array<vec2<i32>, 9>(vec2<i32>(0, 0), vec2<i32>(1, 0), vec2<i32>(-1, 0), vec2<i32>(0, 1), vec2<i32>(0, -1), vec2<i32>(2, 1), vec2<i32>(-2, -1), vec2<i32>(-1, 2), vec2<i32>(1, -2));
        for (var i = 0; i < 9; i++) {
            let v = textureLoad(guide, clamp(g + spot[i], vec2<i32>(0), gs - 1), 0).xy * 2.0;
            let c = differ(p, v, size, reach) + 0.004 * f32(min(i, 1));
            if (c < low) { low = c; best = v; }
        }
    }
    for (var round = 0; round < i32(knobs.pad); round++) {
        let step_size = pow(0.5, f32(round));
        let center = best;
        for (var i = 0; i < 8; i++) {
            let turn = f32(i) * 0.785398;
            let v = center + vec2<f32>(cos(turn), sin(turn)) * step_size;
            let c = differ(p, v, size, reach) + 0.002;
            if (c < low) { low = c; best = v; }
        }
    }
    return vec4<f32>(best, max(low, 0.0), 1.0);
}

// quanto as duas imagens tem a ver uma com a outra (troca de camera: nada)
@fragment
fn fs_judge() -> @location(0) vec4<f32> {
    let n = vec2<i32>(textureDimensions(guide));
    var sum = 0.0;
    for (var y = 0; y < n.y; y++) {
        for (var x = 0; x < n.x; x++) { sum += textureLoad(guide, vec2<i32>(x, y), 0).z; }
    }
    return vec4<f32>(sum / f32(n.x * n.y), 0.0, 0.0, 1.0);
}

// uma vez por imagem nova: o movimento do corpo em volta de cada ponto (so o que casou bem). z = quanto este ponto ficou sem par
@fragment
fn fs_body(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let gs = vec2<i32>(textureDimensions(guide));
    let g = vec2<i32>(pos.xy);
    var sum = vec2<f32>(0.0);
    var total = 0.00001;
    for (var y = -3; y <= 3; y++) {
        for (var x = -3; x <= 3; x++) {
            let f = textureLoad(guide, clamp(g + vec2<i32>(x, y) * 3, vec2<i32>(0), gs - 1), 0);
            let w = exp(-f.z * 30.0) * (0.02 + min(length(f.xy), 6.0));  // o corpo que anda vale mais que o fundo parado
            sum += f.xy * w;
            total += w;
        }
    }
    return vec4<f32>(sum / total, textureLoad(guide, g, 0).z, 1.0);
}
// limpa pontos soltos do movimento do meio: fica o vetor mais parecido com os vizinhos
@fragment
fn fs_clean(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let gs = vec2<i32>(textureDimensions(guide));
    let g = vec2<i32>(pos.xy);
    var all = array<vec4<f32>, 9>();
    for (var i = 0; i < 9; i++) { all[i] = textureLoad(guide, clamp(g + vec2<i32>(i % 3 - 1, i / 3 - 1), vec2<i32>(0), gs - 1), 0); }
    var best = all[4];
    var low = 1.0e9;
    for (var i = 0; i < 9; i++) {
        var d = all[i].z * 6.0;
        for (var k = 0; k < 9; k++) { d += min(length(all[i].xy - all[k].xy), 4.0); }
        if (d < low) { low = d; best = all[i]; }
    }
    return best;
}

struct Pick { color: vec3<f32>, miss: f32 }
fn try_move(uv: vec2<f32>, raw: vec2<f32>, gs: vec2<f32>, t: f32, dot_size: vec2<f32>) -> Pick {
    let v = raw * 2.0 / gs;
    let pa = uv - v * t;
    let pb = uv + v * (1.0 - t);
    let ca = textureSampleLevel(a, smp, pa, 0.0).rgb;
    let cb = textureSampleLevel(b, smp, pb, 0.0).rgb;
    let s = vec2<f32>(2.1, 1.3) * dot_size;
    let d0 = abs(ca - cb);
    let d1 = abs(textureSampleLevel(a, smp, pa + s, 0.0).rgb - textureSampleLevel(b, smp, pb + s, 0.0).rgb);
    let d2 = abs(textureSampleLevel(a, smp, pa - s, 0.0).rgb - textureSampleLevel(b, smp, pb - s, 0.0).rgb);
    // o conteudo achado em cada imagem tem de andar mesmo assim; senao e so fundo parecido dos dois lados do corpo
    let odd = length(textureSampleLevel(from_a, smp, pa, 0.0).xy - raw) + length(textureSampleLevel(from_b, smp, pb, 0.0).xy - raw);
    var o: Pick;
    o.miss = (dot(d0, vec3<f32>(1.0)) + dot(d1, vec3<f32>(1.0)) + dot(d2, vec3<f32>(1.0))) / 3.0 + 0.022 * min(odd, 8.0);
    o.color = mix(ca, cb, t);
    return o;
}

// from_a e from_b aqui sao os movimentos do corpo (fs_body). Roda ate 240 vezes por segundo: tudo o que da vem pronto
@fragment
fn fs_mix(@builtin(position) pos: vec4<f32>) -> @location(0) vec4<f32> {
    let size = vec2<f32>(textureDimensions(a));
    let here = vec2<i32>(pos.xy);
    let t = knobs.t;
    let ha = at(a, here);
    if (t <= 0.004) { return vec4<f32>(ha, 1.0); }
    let hb = at(b, here);
    if (t >= 0.996) { return vec4<f32>(hb, 1.0); }
    let early = t < 0.5;
    if (textureLoad(judge, vec2<i32>(0), 0).x > 0.30) { return vec4<f32>(select(hb, ha, early), 1.0); }
    let uv = pos.xy / size;
    let dot_size = 1.0 / size;
    let gs = vec2<f32>(textureDimensions(guide));
    // barra de vida, textos e o que nao se mexe
    var still = dot(abs(ha - hb), vec3<f32>(1.0));
    if (still < 0.03) {
        still = max(still, dot(abs(at(a, here + vec2<i32>(2, 1)) - at(b, here + vec2<i32>(2, 1))), vec3<f32>(1.0)));
        still = max(still, dot(abs(at(a, here + vec2<i32>(-2, -1)) - at(b, here + vec2<i32>(-2, -1))), vec3<f32>(1.0)));
        still = max(still, dot(abs(at(a, here + vec2<i32>(-1, 2)) - at(b, here + vec2<i32>(-1, 2))), vec3<f32>(1.0)));
        still = max(still, dot(abs(at(a, here + vec2<i32>(1, -2)) - at(b, here + vec2<i32>(1, -2))), vec3<f32>(1.0)));
        if (still < 0.03) { return vec4<f32>(mix(ha, hb, t), 1.0); }
    }
    let g = uv * gs - 0.5;
    let o = floor(g);
    let f = g - o;
    let top = vec2<i32>(gs) - 1;
    var sum = vec3<f32>(0.0);
    var total = 0.0;
    var low = 9.0;
    for (var i = 0; i < 6; i++) {
        var raw = vec2<f32>(0.0);
        var near = 0.45;
        if (i < 4) {
            let c = vec2<i32>(i & 1, i >> 1u);
            raw = textureLoad(guide, clamp(vec2<i32>(o) + c, vec2<i32>(0), top), 0).xy;
            let k = abs(vec2<f32>(c) - 1.0 + f);
            near = 0.12 + k.x * k.y;
        } else if (i == 4) { raw = textureSampleLevel(from_a, smp, uv, 0.0).xy; }
        else { raw = textureSampleLevel(from_b, smp, uv, 0.0).xy; }
        let one = try_move(uv, raw, gs, t, dot_size);
        let w = near * exp(-one.miss * 26.0) + 1e-7;
        sum += one.color * w;
        total += w;
        low = min(low, one.miss);
    }
    var c = sum / total;
    // o que nao tem par na outra imagem (perna que mudou de pose) nao some: fica o da imagem mais proxima, andando com o corpo
    var spot = uv;
    var alone = 0.0;
    var kept = vec3<f32>(0.0);
    if (early) {
        spot = uv - textureSampleLevel(from_a, smp, uv, 0.0).xy * 2.0 / gs * t;
        spot = uv - textureSampleLevel(from_a, smp, spot, 0.0).xy * 2.0 / gs * t;
        alone = textureSampleLevel(from_a, smp, spot, 0.0).z;
        kept = textureSampleLevel(a, smp, spot, 0.0).rgb;
    } else {
        spot = uv + textureSampleLevel(from_b, smp, uv, 0.0).xy * 2.0 / gs * (1.0 - t);
        spot = uv + textureSampleLevel(from_b, smp, spot, 0.0).xy * 2.0 / gs * (1.0 - t);
        alone = textureSampleLevel(from_b, smp, spot, 0.0).z;
        kept = textureSampleLevel(b, smp, spot, 0.0).rgb;
    }
    let keep = smoothstep(0.10, 0.22, alone);
    c = mix(c, kept, keep);
    low = mix(low, 0.0, keep);
    // nada casou (algo apareceu ou sumiu): melhor a imagem mais proxima do que um fantasma
    c = mix(c, select(hb, ha, early), smoothstep(0.50, 0.95, low));
    return vec4<f32>(c, 1.0);
}
