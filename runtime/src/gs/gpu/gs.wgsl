struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> data: array<u32>;
@group(0) @binding(4) var<storage, read_write> clut: array<u32>;
@group(0) @binding(5) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(6) var<storage, read> cache: array<u32>;
@group(0) @binding(7) var<storage, read_write> decoded: array<u32>;
// [Projeto N] texturas HD (pacotes do PCSX2): cores 0xAABBGGRR, alfa na escala do PS2
@group(0) @binding(8) var<storage, read> hdtex: array<u32>;

override SCALE: u32 = 1u;

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;
const PSMCT16: u32 = 0x02u;
const PSMCT16S: u32 = 0x0Au;
const PSMT8: u32 = 0x13u;
const PSMT4: u32 = 0x14u;
const PSMT8H: u32 = 0x1Bu;
const PSMT4HL: u32 = 0x24u;
const PSMT4HH: u32 = 0x2Cu;
const PSMZ32: u32 = 0x30u;
const PSMZ24: u32 = 0x31u;
const PSMZ16: u32 = 0x32u;
const PSMZ16S: u32 = 0x3Au;

const T_OFF32: u32 = 0u;
const T_OFFZ32: u32 = 2048u;
const T_OFF16: u32 = 4096u;
const T_OFF16S: u32 = 8192u;
const T_OFFZ16: u32 = 12288u;
const T_OFFZ16S: u32 = 16384u;
const T_OFF8: u32 = 20480u;
const T_OFF4: u32 = 28672u;

const CLUT_ENTRIES: u32 = 512u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

fn page_addr(bp: u32, bw: u32, x: u32, y: u32, pw: u32, ph: u32) -> u32 {
    let per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

fn fmt_of(psm: u32, bp: u32, bw: u32) -> Fmt {
    var pws = 6u;
    var phs = 5u;
    var table = T_OFF32;
    var amask = 0u;
    var nbit = 0u;
    var fixed = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            table = T_OFFZ32;
        }
        case 0x31u {
            table = T_OFFZ32;
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            phs = 6u;
            table = T_OFF16;
            amask = 2u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            phs = 6u;
            table = T_OFF16S;
            amask = 2u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            phs = 6u;
            table = T_OFFZ16;
            amask = 2u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            phs = 6u;
            table = T_OFFZ16S;
            amask = 2u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            pws = 7u;
            phs = 6u;
            table = T_OFF8;
            amask = 3u;
            mask = 0xFFu;
        }
        case 0x14u {
            pws = 7u;
            phs = 7u;
            table = T_OFF4;
            amask = 3u;
            nbit = 1u;
            mask = 0xFu;
        }
        case 0x1Bu {
            fixed = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            fixed = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            fixed = 28u;
            mask = 0xFu;
        }
        default {
        }
    }
    return Fmt(bp * 256u, max(1u, (bw * 64u) >> pws), table, pws | (phs << 4u) | (amask << 8u) | (nbit << 10u) | (fixed << 11u), mask);
}

fn addr(f: Fmt, x: u32, y: u32) -> Loc {
    let pws = f.bits & 15u;
    let phs = (f.bits >> 4u) & 15u;
    let amask = (f.bits >> 8u) & 3u;
    let nbit = (f.bits >> 10u) & 1u;
    let n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    let a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

fn load_at(l: Loc, k: u32) -> u32 {
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32) -> u32 {
    let l = locate(psm, bp, bw, x, y);
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> u32 {
    return read_sample(psm, bp, bw, x, y, 0u);
}

fn store(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    atomicAnd(&vram[w], ~(l.mask << l.shift));
    atomicOr(&vram[w], (value & l.mask) << l.shift);
}

fn write_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32, value: u32) {
    store(locate(psm, bp, bw, x, y), k, value);
}

fn write_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32, value: u32) {
    let l = locate(psm, bp, bw, x, y);
    for (var k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
    }
}

fn bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

fn cache_bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}


@compute @workgroup_size(64)
fn upload(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    let records = prm(0u);
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {
        let mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    let r = records + lo * 12u;
    let k = i - data[r + 11u];
    let rrw = data[r + 5u];
    let p = data[r + 6u] + k;
    let x = (data[r + 3u] + p % rrw) & 0x7FFu;
    let y = (data[r + 4u] + p / rrw) & 0x7FFu;
    let bpp = data[r + 10u] & 0xFFu;
    var v = 0u;
    if ((data[r + 10u] & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    write_pixel(data[r + 2u], data[r], data[r + 1u], x, y, v);
}

@compute @workgroup_size(64)
fn copy_read(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    let pixel = i / n;
    let x = (prm(3u) + pixel % w) & 0x7FFu;
    let y = (prm(4u) + pixel / w) & 0x7FFu;
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, i % n);
}

@compute @workgroup_size(64)
fn copy_write(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    let w = prm(5u);
    let h = prm(6u);
    let n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    let dir = prm(7u);
    let k = i % n;
    let x = (i / n) % w;
    let y = (i / n) / w;
    var sx = x;
    var sy = y;
    if ((dir & 1u) != 0u) {
        sx = w - 1u - x;
    }
    if ((dir & 2u) != 0u) {
        sy = h - 1u - y;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[(sy * w + sx) * n + k]);
}

@compute @workgroup_size(256)
fn load_clut(@builtin(local_invocation_index) k: u32) {
    let count = prm(1u);
    for (var n = 0u; n < count; n = n + 1u) {
        let r = prm(0u) + n * 12u;
        let src = data[r] * CLUT_ENTRIES;
        let dst = data[r + 1u] * CLUT_ENTRIES;
        clut[dst + k] = clut[src + k];
        clut[dst + k + 256u] = clut[src + k + 256u];
        storageBarrier();
        let cbp = data[r + 2u];
        let cpsm = data[r + 3u];
        let csm = data[r + 4u];
        let csa = data[r + 5u];
        let eight = data[r + 6u] != 0u;
        var entries = 16u;
        if (eight) {
            entries = 256u;
        }
        if (k < entries && data[r + 10u] != 0u) {  // [Projeto N] cores ja lidas na CPU
            let ready = data[data[r + 11u] + k];
            if (csm != 0u) {
                clut[dst + ((csa * 16u + k) & 511u)] = ready;
            } else if (eight) {
                clut[dst + k] = ready;
            } else {
                clut[dst + (((csa & 15u) * 16u + k) & 255u)] = ready;
            }
        } else if (k < entries) {
            if (csm != 0u) {
                clut[dst + ((csa * 16u + k) & 511u)] = read_pixel(cpsm, cbp, data[r + 7u], data[r + 8u] * 16u + k, data[r + 9u]);
            } else {
                var x = k & 7u;
                var y = k >> 3u;
                var slot = ((csa & 15u) * 16u + k) & 255u;
                if (eight) {
                    let j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
                    x = j & 15u;
                    y = j >> 4u;
                    slot = k;
                }
                clut[dst + slot] = read_pixel(cpsm, cbp, 1u, x, y);
            }
        }
        storageBarrier();
    }
}

@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    if (gid.x >= w || gid.y >= h) {
        return;
    }
    let psm = prm(2u);
    var sy = gid.y;
    if (prm(7u) != 0u) {
        sy = gid.y / 2u;
    }
    // [Projeto N] jogo desenhando so um campo (SCANMSK): mostra so as linhas recem-desenhadas, cada uma duplicada
    // (as outras guardam um quadro antigo que a TV entrelacada nunca mostraria)
    var row = prm(4u) + sy / SCALE;
    if (prm(9u) != 0u && prm(7u) == 0u) {
        let parity = select(0u, 1u, prm(9u) == 1u);
        if ((row & 1u) != parity) {
            row = row ^ 1u;
        }
    }
    var c = read_sample(psm, prm(0u), prm(1u), prm(3u) + gid.x / SCALE, row, (sy % SCALE) * SCALE + gid.x % SCALE);
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    scratch[prm(8u) + gid.y * w + gid.x] = c | 0xFF000000u;
}

struct Setup {
    flags: u32,
    fbp: u32,
    fbw: u32,
    fpsm: u32,
    fbmsk: u32,
    zbp: u32,
    zpsm: u32,
    modes: u32,
    aref: u32,
    fix: u32,
    scax0: i32,
    scax1: i32,
    scay0: i32,
    scay1: i32,
    tbp: u32,
    tbw: u32,
    tpsm: u32,
    tw: u32,
    th: u32,
    cpsm: u32,
    csa: u32,
    tint: u32,  // personagem com material: o tom que o mapa da a ele
    minu: u32,
    maxu: u32,
    minv: u32,
    maxv: u32,
    ta0: u32,
    ta1: u32,
    fogcol: u32,
    clut: u32,
    zmax: u32,
    dec: u32,
    hd: u32,
    hdsize: u32,
    hdorg: u32,
    hdreg: u32,
    tf: Fmt,
    ff: Fmt,
    zf: Fmt,
}

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_ABE: u32 = 8u;
const F_FST: u32 = 16u;
const F_ZMSK: u32 = 32u;
const F_ATE: u32 = 64u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_ZTE: u32 = 512u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;
var<private> resampled: bool = false;  // copia com escala perto de 1 (448 linhas para 512): le cada amostra no lugar certo
var<private> stretched: bool = false;  // textura que nao cai 1:1 na tela
const F_SHARP: u32 = 131072u;  // [Projeto N] sombra dos personagens (256x256 ampliada para a tela): usa todas as amostras
const F_ANISO: u32 = 262144u;  // [Projeto N] varias leituras ao longo da direcao em que a textura fica mais "esticada" (chao visto de longe)
const F_RT: u32 = 65536u;  // [Projeto N] textura desenhada pelo proprio jogo, com SCALE x SCALE amostras diferentes por texel

fn load_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = data[at];
    s.fbp = data[at + 1u];
    s.fbw = data[at + 2u];
    s.fpsm = data[at + 3u];
    s.fbmsk = data[at + 4u];
    s.zbp = data[at + 5u];
    s.zpsm = data[at + 6u];
    s.modes = data[at + 7u];
    s.aref = data[at + 8u];
    s.fix = data[at + 9u];
    s.scax0 = i32(data[at + 10u] & 0xFFFFu);
    s.scax1 = i32(data[at + 10u] >> 16u);
    s.scay0 = i32(data[at + 11u] & 0xFFFFu);
    s.scay1 = i32(data[at + 11u] >> 16u);
    s.tbp = data[at + 12u];
    s.tbw = data[at + 13u];
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.th = data[at + 15u] >> 8u;
    s.cpsm = data[at + 16u];
    s.csa = data[at + 17u] & 0x1Fu;
    s.tint = data[at + 17u] >> 8u;
    s.minu = data[at + 18u] & 0xFFFFu;
    s.maxu = data[at + 18u] >> 16u;
    s.minv = data[at + 19u] & 0xFFFFu;
    s.maxv = data[at + 19u] >> 16u;
    s.ta0 = data[at + 20u] & 0xFFu;
    s.ta1 = (data[at + 20u] >> 8u) & 0xFFu;
    s.fogcol = data[at + 21u];
    s.clut = data[at + 22u];
    s.zmax = data[at + 23u];
    s.dec = data[at + 24u];
    s.hd = data[at + 25u];
    s.hdsize = data[at + 26u];
    s.hdorg = data[at + 27u];
    s.hdreg = data[at + 28u];
    s.tf = fmt_of(s.tpsm, s.tbp, s.tbw);
    s.ff = fmt_of(s.fpsm, s.fbp, s.fbw);
    s.zf = fmt_of(s.zpsm, s.zbp, s.fbw);
    return s;
}

fn has(s: Setup, f: u32) -> bool {
    return (s.flags & f) != 0u;
}

fn mode(s: Setup, shift: u32, bits: u32) -> u32 {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
}

fn expand16(c: u32, s: Setup) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = s.ta0;
    if ((c & 0x8000u) != 0u) {
        a = s.ta1;
    } else if (has(s, F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn texel_x(s: Setup, xi: i32) -> u32 {
    return u32(wrap_coord(xi, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu));
}

fn texel_y(s: Setup, yi: i32) -> u32 {
    return u32(wrap_coord(yi, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv));
}

var<private> snapshot_lo: u32 = 0u;
var<private> snapshot_hi: u32 = 0u;
var<private> snapshot_stride: u32 = 1u;
var<private> snapshot_run: u32 = 1u;

fn load_texel(l: Loc, k: u32) -> u32 {
    if (l.word >= snapshot_lo && l.word < snapshot_hi && (l.word - snapshot_lo) % snapshot_stride < snapshot_run) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

fn fetch(s: Setup, xi: i32, yi: i32, k: u32) -> u32 {
    let x = texel_x(s, xi);
    let y = texel_y(s, yi);
    if (s.dec != 0xFFFFFFFFu) {
        return decoded[s.dec + (y << s.tw) + x];
    }
    return convert(s, load_texel(addr(s.tf, x, y), k));
}

fn convert(s: Setup, raw: u32) -> u32 {
    switch s.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = s.ta0;
            if (has(s, F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, s);
        }
        case 0x13u, 0x1Bu {
            let e = clut[s.clut * CLUT_ENTRIES + (raw & 255u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[s.clut * CLUT_ENTRIES + (((s.csa & 15u) * 16u + (raw & 15u)) & 511u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        default {
            return raw;
        }
    }
}

// [Projeto N] divisao inteira arredondando para baixo (funciona com negativos)
fn fdiv(a: i32, b: i32) -> i32 {
    var q = a / b;
    if ((a % b) != 0 && ((a < 0) != (b < 0))) {
        q = q - 1;
    }
    return q;
}

// [Projeto N] le um texel da textura HD; hx/hy em texels HD. O modo de borda (repeat/clamp/region)
// e aplicado no espaco da textura original e depois volta para o texel HD correspondente.
fn hd_fetch(s: Setup, hx: i32, hy: i32, kx: i32, ky: i32) -> u32 {
    let ox = fdiv(hx, kx);
    let oy = fdiv(hy, ky);
    // imagem HD cobre o retangulo [hdorg, hdorg + hdreg) da textura original (regiao do CLAMP ou a textura toda)
    let rx = min(u32(max(i32(texel_x(s, ox)) - i32(s.hdorg & 0xFFFFu), 0)), max(s.hdreg & 0xFFFFu, 1u) - 1u);
    let ry = min(u32(max(i32(texel_y(s, oy)) - i32(s.hdorg >> 16u), 0)), max(s.hdreg >> 16u, 1u) - 1u);
    let x = rx * u32(kx) + u32(hx - ox * kx);
    let y = ry * u32(ky) + u32(hy - oy * ky);
    let w = s.hdsize & 0xFFFFu;
    return hdtex[s.hd + y * w + x];
}

fn sample_hd(s: Setup, uin: f32, vin: f32) -> u32 {
    let kx = max(i32((s.hdsize & 0xFFFFu) / max(s.hdreg & 0xFFFFu, 1u)), 1);
    let ky = max(i32((s.hdsize >> 16u) / max(s.hdreg >> 16u, 1u)), 1);
    if (!has(s, F_BILINEAR)) {
        return hd_fetch(s, i32(floor(uin * f32(kx))), i32(floor(vin * f32(ky))), kx, ky);
    }
    let u = uin * f32(kx) - 0.5;
    let v = vin * f32(ky) - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    return blend4(hd_fetch(s, x0, y0, kx, ky), hd_fetch(s, x0 + 1, y0, kx, ky), hd_fetch(s, x0, y0 + 1, kx, ky), hd_fetch(s, x0 + 1, y0 + 1, kx, ky), u - f32(x0), v - f32(y0));
}

// [Projeto N] amostra (hx, hy) de uma textura desenhada pelo jogo, contada em amostras e nao em texels
fn fetch_rt(s: Setup, hx: i32, hy: i32) -> u32 {
    let n = i32(SCALE);
    let x = fdiv(hx, n);
    let y = fdiv(hy, n);
    return fetch(s, x, y, u32(hy - y * n) * SCALE + u32(hx - x * n));
}

fn sample(s: Setup, uin: f32, vin: f32, k: u32) -> u32 {
    if (resampled) {
        let n = f32(SCALE);
        if (!has(s, F_BILINEAR)) {
            return fetch_rt(s, i32(floor(uin * n + 0.02)), i32(floor(vin * n + 0.02)));
        }
        let u = (uin - 0.5) * n;
        let v = (vin - 0.5) * n;
        let x0 = i32(floor(u));
        let y0 = i32(floor(v));
        return blend4(fetch_rt(s, x0, y0), fetch_rt(s, x0 + 1, y0), fetch_rt(s, x0, y0 + 1), fetch_rt(s, x0 + 1, y0 + 1), u - f32(x0), v - f32(y0));
    }
    if (s.hd != 0xFFFFFFFFu) {
        return sample_hd(s, uin, vin);
    }
    if (!has(s, F_BILINEAR)) {
        return fetch(s, i32(floor(uin)), i32(floor(vin)), k);
    }
    let u = uin - 0.5;
    let v = vin - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    return blend4(fetch(s, x0, y0, k), fetch(s, x0 + 1, y0, k), fetch(s, x0, y0 + 1, k), fetch(s, x0 + 1, y0 + 1, k), u - f32(x0), v - f32(y0));
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    var out = 0u;
    for (var ch = 0u; ch < 32u; ch = ch + 8u) {
        let a = f32((c00 >> ch) & 0xFFu);
        let b = f32((c10 >> ch) & 0xFFu);
        let c = f32((c01 >> ch) & 0xFFu);
        let d = f32((c11 >> ch) & 0xFFu);
        let top = a + (b - a) * fx;
        let bottom = c + (d - c) * fx;
        out = out | (u32(clamp(top + (bottom - top) * fy + 0.5, 0.0, 255.0)) << ch);
    }
    return out;
}

// [Projeto N] Num lote todos os desenhos usam a mesma imagem e a mesma profundidade: o ponto fica guardado aqui enquanto os
// desenhos passam por cima dele e so vai para a memoria no fim. Antes cada desenho lia e gravava a memoria da placa.
// hold = false quando algum desenho le a propria imagem que esta sendo desenhada.
var<private> hold: bool = false;
var<private> fb_have: bool = false;
var<private> fb_dirty: bool = false;
var<private> fb_now: u32 = 0u;
var<private> fb_first: u32 = 0u;
var<private> fb_loc: Loc;
var<private> zb_have: bool = false;
var<private> zb_dirty: bool = false;
var<private> zb_now: u32 = 0u;
var<private> zb_loc: Loc;
// Quadro pesado: nos blocos mais carregados um ponto vale por 2 x 2. "through" e quanto da imagem de antes ainda aparece em
// cada canal, para cada um dos quatro continuar com o seu proprio fundo por baixo da fumaca e das luzes.
var<private> coarse: bool = false;
var<private> through: vec4<f32> = vec4<f32>(1.0);

fn fb_load(l: Loc, k: u32) -> u32 {
    if (!hold) {
        return load_at(l, k);
    }
    if (!fb_have) {
        fb_have = true;
        fb_loc = l;
        fb_now = load_at(l, k);
        fb_first = fb_now;
    }
    return fb_now;
}

fn fb_store(l: Loc, k: u32, value: u32) {
    if (!hold) {
        store(l, k, value);
        return;
    }
    if (!fb_have) {
        if (coarse) {
            fb_first = load_at(l, k);
        }
        fb_have = true;
        fb_loc = l;
    }
    fb_now = value & l.mask;
    fb_dirty = true;
}

fn put_back(l: Loc, k: u32, value: u32) {
    if (l.mask == 0x00FFFFFFu) {  // 24 bits: a palavra e so deste ponto
        let w = l.word * SCALE * SCALE + k;
        atomicStore(&vram[w], (atomicLoad(&vram[w]) & 0xFF000000u) | (value & 0x00FFFFFFu));
        return;
    }
    store(l, k, value);
}

fn channels(c: u32) -> vec4<f32> {
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

fn read_frame(s: Setup, l: Loc, k: u32) -> u32 {
    let raw = fb_load(l, k);
    switch s.fpsm {
        case 0x01u {
            return raw | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            var a = 0u;
            if ((raw & 0x8000u) != 0u) {
                a = 0x80000000u;
            }
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | a;
        }
        default {
            return raw;
        }
    }
}

fn pack16(v: u32) -> u32 {
    var a = 0u;
    if ((v & 0x80000000u) != 0u) {
        a = 0x8000u;
    }
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | a;
}

fn write_frame(s: Setup, l: Loc, k: u32, c: u32, mask: u32) {
    switch s.fpsm {
        case 0x02u, 0x0Au {
            let old = fb_load(l, k);
            var m16 = pack16(mask);
            if ((mask & 0x80000000u) != 0u) {
                m16 = m16 | 0x8000u;
            }
            fb_store(l, k, (pack16(c) & ~m16) | (old & m16));
        }
        case 0x01u {
            if (hold) {
                var v = c;
                if ((mask & 0x00FFFFFFu) != 0u) {
                    v = (c & ~mask) | (fb_load(l, k) & mask);
                }
                fb_store(l, k, v);
                return;
            }
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let old = load_at(l32, k);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        }
        default {
            var v = c;
            if (mask != 0u) {
                let old = fb_load(l, k);
                v = (c & ~mask) | (old & mask);
            }
            fb_store(l, k, v);
        }
    }
}

struct Attr {
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    s: f32,
    t: f32,
    q: f32,
    f: f32,
    z: u32,
}

var<private> aniso_du: vec3<f32>;  // variacao de s, t, q na tela, por amostra, em x
var<private> aniso_dv: vec3<f32>;  // e em y
var<private> aniso_on: bool = false;

// Media de ate 8 leituras no eixo maior da area da textura que esta amostra cobre
fn sample_aniso(s: Setup, u: f32, v: f32, k: u32, st: vec2<f32>, q: f32) -> u32 {
    let size = vec2<f32>(f32(1u << s.tw), f32(1u << s.th));
    var dense = vec2<f32>(1.0);
    if (s.hd != 0xFFFFFFFFu) {
        dense = max(vec2<f32>(f32(s.hdsize & 0xFFFFu) / f32(max(s.hdreg & 0xFFFFu, 1u)), f32(s.hdsize >> 16u) / f32(max(s.hdreg >> 16u, 1u))), vec2<f32>(1.0));
    }
    let dx = (aniso_du.xy - st * aniso_du.z) / q * size;
    let dy = (aniso_dv.xy - st * aniso_dv.z) / q * size;
    let lx = length(dx * dense);
    let ly = length(dy * dense);
    var major = dx;
    if (ly > lx) {
        major = dy;
    }
    let taps = clamp(i32(ceil(max(lx, ly) - 0.25)), 1, 8);
    if (taps <= 1) {
        return sample(s, u, v, k);
    }
    var sum = vec4<f32>(0.0);
    for (var i = 0; i < taps; i = i + 1) {
        let at = (f32(i) + 0.5) / f32(taps) - 0.5;
        let c = sample(s, u + major.x * at, v + major.y * at, k);
        sum = sum + vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
    }
    let o = vec4<u32>(sum / f32(taps) + 0.5);
    return o.x | (o.y << 8u) | (o.z << 16u) | (o.w << 24u);
}

// ---------------------------------------------------------------------------------------------------------------
// [Projeto Amaterasu] Material dos personagens, ponto por ponto. Quem prepara os dados e o pn_modelo.cpp:
//   r, g = normal vista da camera (direita, baixo) | b = luz do sol | a = 128 + parte + 8 x dobra | f = lugar na peca
// prm: 10 a 12 sol, 13 a 15 para cima, 16 molhado, 17 nuvem, 18 clarao (tudo visto da camera; z aponta para o olho)
const F_PERSON: u32 = 524288u;
var<private> person_du: vec4<f32>;  // variacao de s, t, q e f na tela, por amostra
var<private> person_dv: vec4<f32>;

fn person_hash(p: vec2<f32>) -> f32 {
    var q = fract(p.xyx * vec3<f32>(0.1031, 0.1030, 0.0973));
    q = q + dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
fn person_line(x: f32) -> f32 {  // sorteio liso em uma direcao, -1 a 1
    let i = floor(x);
    let f = x - i;
    return mix(person_hash(vec2<f32>(i, 3.0)), person_hash(vec2<f32>(i + 1.0, 3.0)), f * f * (3.0 - 2.0 * f)) * 2.0 - 1.0;
}
fn person_noise(p: vec2<f32>) -> vec3<f32> {  // valor de -1 a 1 e a inclinacao dele
    let i = floor(p);
    let f = p - i;
    let u = f * f * (3.0 - 2.0 * f);
    let du = 6.0 * f * (1.0 - f);
    let a = person_hash(i);
    let b = person_hash(i + vec2<f32>(1.0, 0.0));
    let c = person_hash(i + vec2<f32>(0.0, 1.0));
    let d = person_hash(i + vec2<f32>(1.0, 1.0));
    let k = a - b - c + d;
    return vec3<f32>(a + (b - a) * u.x + (c - a) * u.y + k * u.x * u.y, du * (vec2<f32>(b - a, c - a) + k * u.yx)) * 2.0 - vec3<f32>(1.0, 0.0, 0.0);
}
fn person_sky(r: vec3<f32>, up: vec3<f32>, cloud: f32) -> vec3<f32> {  // o que o metal reflete: ceu, horizonte e chao
    let h = dot(r, up);
    let sky = mix(mix(vec3<f32>(1.05, 1.02, 0.96), vec3<f32>(0.42, 0.60, 0.92), smoothstep(0.02, 0.75, h)), vec3<f32>(0.62, 0.66, 0.72), cloud);
    return mix(vec3<f32>(0.50, 0.46, 0.41), sky, smoothstep(-0.30, 0.12, h));
}

fn person(t: vec3<f32>, at: Attr, s: Setup) -> vec3<f32> {
    let info = u32(at.a) - 128u;
    let part = info & 7u;
    let bend = f32(info >> 3u) / 15.0;
    let sun = normalize(vec3<f32>(bitcast<f32>(prm(10u)), bitcast<f32>(prm(11u)), bitcast<f32>(prm(12u))) + vec3<f32>(0.0, 0.0, 0.0001));
    let up = vec3<f32>(bitcast<f32>(prm(13u)), bitcast<f32>(prm(14u)), bitcast<f32>(prm(15u)));
    let wet = bitcast<f32>(prm(16u));
    let cloud = bitcast<f32>(prm(17u));
    let flash = bitcast<f32>(prm(18u));
    // textura: lugar em texels e quanto um ponto da tela cobre
    let size = vec2<f32>(f32(1u << s.tw), f32(1u << s.th));
    let uv = vec2<f32>(at.s, at.t) / at.q;
    let tx = uv * size;
    let dx = (person_du.xy - uv * person_du.z) / at.q * size;
    let dy = (person_dv.xy - uv * person_dv.z) / at.q * size;
    let fw = max(max(length(dx), length(dy)), 1e-5);
    // que material e este, pela cor e pela parte do corpo
    let mx = max(t.x, max(t.y, t.z));
    let mn = min(t.x, min(t.y, t.z));
    let sat = (mx - mn) / max(mx, 0.02);
    let skin = smoothstep(0.38, 0.55, t.x) * smoothstep(0.01, 0.045, t.x - t.y) * smoothstep(-0.01, 0.03, t.y - t.z) * (1.0 - smoothstep(0.52, 0.62, sat)) * smoothstep(0.06, 0.12, sat);
    let gray = (1.0 - smoothstep(0.09, 0.15, sat)) * smoothstep(0.22, 0.34, mx) * (1.0 - smoothstep(0.86, 0.93, mx));
    var metal = 0.0;
    var hair = 0.0;
    var leather = 0.0;
    if (part == 4u) {
        // a placa tem um cinza so dela (0,72 a 0,78): cabelo branco e mais claro, grisalho e mais escuro
        metal = gray * smoothstep(0.69, 0.73, mx) * (1.0 - smoothstep(0.775, 0.790, mx));
        hair = (1.0 - metal) * (1.0 - skin) * smoothstep(0.36, 0.52, mx);
    }
    if (part == 2u) { hair = 1.0 - skin; }
    if (part == 6u) { leather = 1.0 - skin; }
    if (part == 1u && bend > 0.9) { leather = gray * (1.0 - smoothstep(0.80, 0.92, mx)); }
    let cloth = (1.0 - skin) * (1.0 - metal) * (1.0 - hair) * (1.0 - leather) * select(1.0, 0.0, part == 3u);
    var n = vec3<f32>(at.r, at.g, 0.0) / 127.5 - vec3<f32>(1.0, 1.0, 0.0);
    n.z = sqrt(max(1.0 - dot(n.xy, n.xy), 0.0));
    var c = t;
    var tilt = vec2<f32>(0.0);  // relevo: quanto a normal vira, na tela
    var shine = vec3<f32>(0.0);
    if (cloth > 0.01) {
        // ondas largas do pano, em toda a peca
        let wave = person_noise(tx / 13.0) + person_noise(tx / 6.0 + 17.0) * vec3<f32>(0.5, 0.8, 0.8);
        tilt = tilt + vec2<f32>(dot(wave.yz, dx), dot(wave.yz, dy)) / fw * 0.20 * cloth;
        c = c * (1.0 + wave.x * 0.030 * cloth);
        if (part == 7u) {  // cotovelo e joelho: o pano embola quando dobra
            let along = (at.f - 128.0) / 4.0;
            let slope = vec2<f32>(person_du.w, person_dv.w);
            let dir = slope / max(length(slope), 1e-6);
            let warp = along + wave.x * 2.2;
            let near = exp(-along * along / 90.0);
            let amp = (0.05 + 0.55 * bend) * near * cloth;
            let phase = warp * 1.25;
            tilt = tilt + dir * (cos(phase) + 0.5 * cos(phase * 2.3 + 1.0)) * amp;
            c = c * (1.0 - amp * 0.30 * smoothstep(0.1, 1.0, -sin(phase)));
        }
        // trama: fio por cima, fio por baixo; some quando o ponto da tela fica maior que o fio
        let w = tx * 2.6;
        let seen = 1.0 - smoothstep(0.16, 0.48, fw * 2.6);
        if (seen > 0.0) {
            let cell = floor(w);
            let f = fract(w) - 0.5;
            let over = (i32(cell.x) + i32(cell.y)) & 1;
            let a = select(f, f.yx, over == 1);
            let thread = (1.0 - 4.0 * a.x * a.x) * (0.72 + 0.28 * (1.0 - 4.0 * a.y * a.y));
            c = c * (1.0 + (thread - 0.55) * 0.17 * seen * cloth) * (1.0 + (person_hash(cell) - 0.5) * 0.05 * seen);
        }
    }
    if (leather > 0.01) {
        let grain = person_noise(tx * 1.7) + person_noise(tx * 3.9) * 0.6;
        let seen = 1.0 - smoothstep(0.15, 0.45, fw * 1.7);
        tilt = tilt + vec2<f32>(dot(grain.yz, dx), dot(grain.yz, dy)) / fw * 0.16 * seen * leather;
        c = c * (1.0 + grain.x * 0.05 * seen * leather);
    }
    n = normalize(vec3<f32>(n.xy - tilt, max(n.z, 0.02)));
    let key = normalize(sun * 0.72 + vec3<f32>(0.0, 0.0, 0.42) + up * 0.22);
    let ndl = at.b / 127.5 - 1.0 - dot(tilt, key.xy);
    let ndv = n.z;
    let height = 0.5 + 0.5 * dot(n, up);
    let dry = 1.0 - cloud;
    let half_way = normalize(sun + vec3<f32>(0.0, 0.0, 1.0));
    let ndh = max(dot(n, half_way), 0.0);
    // sombra: na pele a passagem e larga e avermelhada, como a luz que entra e sai dela
    let lit = mix(smoothstep(-0.20, 0.52, ndl), smoothstep(-0.42, 0.66, ndl), skin);
    let turn = lit * (1.0 - lit) * 4.0;
    var light = mix(mix(vec3<f32>(0.70, 0.64, 0.68), vec3<f32>(0.80, 0.64, 0.60), skin), vec3<f32>(1.00, 0.98, 0.95), lit);
    light = light + mix(vec3<f32>(0.030, 0.004, -0.006), vec3<f32>(0.085, 0.004, -0.020), skin) * turn * (0.4 + 0.6 * dry);
    light = light * (0.93 + 0.07 * height + 0.05 * max(ndl, 0.0));
    if (hair > 0.01) {
        // fios: seguem do alto da cabeca para as pontas; perto aparecem os finos, de longe so as mechas
        let spread = max(length(vec2<f32>(person_du.w, person_dv.w)), 1e-5);
        let fine = 1.0 - smoothstep(0.25, 0.60, spread * 0.42);
        let locks = person_line(at.f * 0.055) * 0.6 + person_line(at.f * 0.15 + 40.0) * 0.4 * (1.0 - smoothstep(0.3, 0.7, spread * 0.15));
        let strand = person_line(at.f * 0.42 + 90.0) * fine;
        c = c * (1.0 - 0.22 * smoothstep(0.55, 0.82, mn) * hair);  // cabelo branco: sobra lugar para o brilho
        c = c * (1.0 + (locks * 0.070 + strand * 0.085) * hair);
        // brilho em faixa, que corre pelo cabelo quando a luz ou a cabeca se mexem
        let flow = vec2<f32>(-person_dv.w, person_du.w) / spread;
        let along = normalize(vec3<f32>(flow, -dot(flow, n.xy) / max(n.z, 0.2)));
        let a = dot(normalize(along + n * (locks * 0.10 + strand * 0.10 - 0.06)), half_way);
        let b = dot(normalize(along + n * (locks * 0.16 + strand * 0.14 + 0.16)), half_way);
        let ra = pow(max(1.0 - a * a, 0.0), 45.0);
        let rb = pow(max(1.0 - b * b, 0.0), 12.0);
        let glow = (ra * 0.26 + rb * 0.10) * (0.25 + 0.75 * lit) * (0.55 + 0.45 * dry) * (1.0 + strand * 0.6) * (1.0 - 0.55 * mn);
        shine = shine + mix(c, vec3<f32>(1.0, 0.98, 0.94), 0.45) * glow * hair;
    }
    if (skin > 0.01) {  // pele: um brilho largo e fraco
        shine = shine + vec3<f32>(1.0, 0.94, 0.88) * (pow(ndh, 14.0) * 0.055 + pow(ndh, 60.0) * 0.03) * lit * skin * (0.5 + 0.5 * dry);
    }
    if (part == 3u) {  // olho: molhado
        let eye = 1.0 - skin;
        let glint = pow(ndh, 90.0) * 0.30 + pow(max(dot(n, normalize(vec3<f32>(0.25, 0.0, 1.0) + up * 0.55)), 0.0), 120.0) * 0.35;
        shine = shine + vec3<f32>(0.95, 0.98, 1.0) * glint * eye;
        c = mix(c, clamp(vec3<f32>(dot(c, vec3<f32>(0.3, 0.6, 0.1))) + (c - dot(c, vec3<f32>(0.3, 0.6, 0.1))) * 1.18, vec3<f32>(0.0), vec3<f32>(1.0)), eye);
    }
    if (leather > 0.01) {
        shine = shine + vec3<f32>(1.0, 0.97, 0.92) * (pow(ndh, 26.0) * 0.20 + pow(ndh, 6.0) * 0.05) * (0.3 + 0.7 * lit) * leather;
    }
    if (metal > 0.01) {
        let brush = person_line(tx.y * 5.0) * (1.0 - smoothstep(0.1, 0.35, fw * 5.0));
        let m = normalize(n + up * (brush * 0.05 + clamp((at.f - 128.0) / 5.0 - 9.0, -7.0, 7.0) * 0.055));  // a placa e um pouco curva
        let r = vec3<f32>(m.xy * 2.0 * m.z, 2.0 * m.z * m.z - 1.0);
        let mirror = person_sky(r, up, cloud) * (0.75 + 0.25 * lit);
        c = mix(c, c * (0.18 + 1.02 * mirror), metal);
        light = mix(light, vec3<f32>(0.92) + 0.08 * light, metal);
        shine = shine + vec3<f32>(1.0, 0.98, 0.93) * (pow(ndh, 70.0) * 0.75 + pow(ndh, 12.0) * 0.10) * metal * (0.35 + 0.65 * dry) * (1.0 + brush * 0.4);
    }
    light = light * vec3<f32>(1.0 - 0.10 * cloud, 1.0 - 0.07 * cloud, 1.0 - 0.02 * cloud) * vec3<f32>(1.0 - 0.20 * wet, 1.0 - 0.18 * wet, 1.0 - 0.14 * wet);
    let edge = 1.0 - ndv;
    let rim = edge * edge * edge;
    light = light + vec3<f32>(0.50, 0.50, 0.52) * (rim * (0.13 + 0.30 * height * lit + 0.22 * wet));
    light = light + vec3<f32>(0.40, 0.45, 0.56) * (flash * height);
    if (wet > 0.02) {
        light = light + vec3<f32>(0.95, 0.98, 1.0) * (wet * 0.38 * pow(ndh, 32.0));
        shine = shine + vec3<f32>(0.80, 0.90, 1.0) * wet * (pow(ndh, 60.0) * 0.18 + rim * 0.05);
    }
    let tint = vec3<f32>(f32(s.tint & 0xFFu), f32((s.tint >> 8u) & 0xFFu), f32(s.tint >> 16u)) / 128.0;
    return (c * light + shine) * tint;
}

fn plot(s: Setup, x: i32, y: i32, k: u32, at: Attr) {
    if (x < s.scax0 || x > s.scax1 || y < s.scay0 || y > s.scay1) {
        return;
    }
    let scanmsk = mode(s, 28u, 2u);
    if (scanmsk == 2u && (y & 1) == 0) {
        return;
    }
    if (scanmsk == 3u && (y & 1) != 0) {
        return;
    }
    let ux = u32(x);
    let uy = u32(y);
    let z = min(at.z, s.zmax);
    let fl = addr(s.ff, ux, uy);
    var zl = Loc(0u, 0u, 0u);

    var dst = 0u;
    var have_dst = false;
    if (has(s, F_DATE)) {
        dst = read_frame(s, fl, k);
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != has(s, F_DATM)) {
            return;
        }
    }

    let zte = has(s, F_ZTE);
    if (zte) {
        let ztst = mode(s, 8u, 2u);
        if (ztst == 0u) {
            return;
        }
        zl = addr(s.zf, ux, uy);
        if (ztst != 1u) {
            var old = zb_now;
            if (!hold) {
                old = load_at(zl, k) & s.zmax;
            } else if (!zb_have) {
                old = load_at(zl, k) & s.zmax;
                zb_have = true;
                zb_now = old;
                zb_loc = zl;
            }
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                return;
            }
        }
    }

    var r = i32(at.r);
    var g = i32(at.g);
    var b = i32(at.b);
    var a = i32(at.a);
    let rich = has(s, F_PERSON) && a > 128;
    if (rich) {
        a = 128;
    }
    if (has(s, F_TME)) {
        var u: f32;
        var v: f32;
        if (has(s, F_FST)) {
            u = at.s / 16.0;
            v = at.t / 16.0;
        } else {
            var q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            u = at.s / q * f32(1u << s.tw);
            v = at.t / q * f32(1u << s.th);
        }
        // [Projeto N] textura desenhada pelo jogo e ampliada ou girada (sombras dos personagens): a amostra k segue a
        // posicao na tela, nao na textura, e virava uma grade de pontos. A amostra 0 e a imagem de 1x.
        var tk = k;
        if (stretched) {
            tk = 0u;
        }
        var t = 0u;
        if (aniso_on) {
            t = sample_aniso(s, u, v, tk, vec2<f32>(at.s, at.t) / at.q, at.q);
        } else {
            t = sample(s, u, v, tk);
        }
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = has(s, F_TCC);
        switch mode(s, 20u, 2u) {
            case 0u {
                if (rich) {
                    let o = person(vec3<f32>(f32(tr), f32(tg), f32(tb)) / 255.0, at, s) * 255.0 + 0.5;
                    r = clamp255(i32(o.x));
                    g = clamp255(i32(o.y));
                    b = clamp255(i32(o.z));
                } else {
                    r = clamp255((tr * r) >> 7u);
                    g = clamp255((tg * g) >> 7u);
                    b = clamp255((tb * b) >> 7u);
                }
                if (tcc) {
                    a = clamp255((ta * a) >> 7u);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            }
            default {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    if (has(s, F_FGE)) {
        var f = i32(at.f);
        if (rich) {
            f = i32(s.fogcol >> 24u);
        }
        let fr = i32(s.fogcol & 0xFFu);
        let fg = i32((s.fogcol >> 8u) & 0xFFu);
        let fb = i32((s.fogcol >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
    }

    var write_fb = true;
    var write_z = !has(s, F_ZMSK);
    var write_alpha = true;
    if (has(s, F_ATE)) {
        let av = u32(a);
        var ok = false;
        switch mode(s, 0u, 3u) {
            case 0u {
                ok = false;
            }
            case 1u {
                ok = true;
            }
            case 2u {
                ok = av < s.aref;
            }
            case 3u {
                ok = av <= s.aref;
            }
            case 4u {
                ok = av == s.aref;
            }
            case 5u {
                ok = av >= s.aref;
            }
            case 6u {
                ok = av > s.aref;
            }
            default {
                ok = av != s.aref;
            }
        }
        if (!ok) {
            switch mode(s, 4u, 2u) {
                case 0u {
                    return;
                }
                case 1u {
                    write_z = false;
                }
                case 2u {
                    write_fb = false;
                }
                default {
                    write_z = false;
                    write_alpha = false;
                }
            }
        }
    }

    if (write_fb) {
        let colclamp = has(s, F_COLCLAMP);
        var keeps = 0.0;  // quanto do fundo continua aparecendo
        if (has(s, F_ABE) && (!has(s, F_PABE) || (a & 0x80) != 0)) {
            if (!have_dst) {
                dst = read_frame(s, fl, k);
            }
            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));
            let cs = vec3<i32>(r, g, b);
            let ad = i32(dst >> 24u);
            let ba = mode(s, 12u, 2u);
            let bb = mode(s, 14u, 2u);
            let bc = mode(s, 16u, 2u);
            let bd = mode(s, 18u, 2u);
            var cc = i32(s.fix);
            if (bc == 0u) {
                cc = a;
            } else if (bc == 1u) {
                cc = ad;
            }
            var av = vec3<i32>(0);
            var bv = vec3<i32>(0);
            var dv = vec3<i32>(0);
            if (ba == 0u) {
                av = cs;
            } else if (ba == 1u) {
                av = cd;
            }
            if (bb == 0u) {
                bv = cs;
            } else if (bb == 1u) {
                bv = cd;
            }
            if (bd == 0u) {
                dv = cs;
            } else if (bd == 1u) {
                dv = cd;
            }
            keeps = (select(0.0, 1.0, ba == 1u) - select(0.0, 1.0, bb == 1u)) * f32(cc) / 128.0 + select(0.0, 1.0, bd == 1u);
            var o = (((av - bv) * cc) >> vec3<u32>(7u)) + dv;
            if (colclamp) {
                o = clamp(o, vec3<i32>(0), vec3<i32>(255));
            } else {
                o = o & vec3<i32>(0xFF);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
        }
        var out_a = u32(a & 0xFF);
        if (rich && out_a == 128u) {
            out_a = 129u;  // marca de personagem, para o brilho dos golpes nao fazer a roupa dele brilhar; golpe por cima apaga a marca
        }
        if (has(s, F_FBA)) {
            out_a = out_a | 0x80u;
        }
        var mask = s.fbmsk;
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        if (coarse) {
            let kept = vec4<bool>((mask & 0xFFu) == 0xFFu, (mask & 0xFF00u) == 0xFF00u, (mask & 0xFF0000u) == 0xFF0000u, (mask & 0xFF000000u) == 0xFF000000u);
            through = through * select(vec4<f32>(vec3<f32>(clamp(keeps, 0.0, 2.0)), 0.0), vec4<f32>(1.0), kept);
        }
        write_frame(s, fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask);
    }
    if (write_z && zte) {
        if (hold) {
            zb_have = true;
            zb_dirty = true;
            zb_now = z;
            zb_loc = zl;
        } else {
            store(zl, k, z);
        }
    }
}

const PRIM_WORDS: u32 = 28u;
const SETUP_WORDS: u32 = 29u;

fn fat(i: u32) -> f32 {
    return bitcast<f32>(data[i]);
}

fn vertex_attr(p: u32, n: u32) -> vec4<f32> {
    let c = data[p + 12u + n];
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

fn vertex_tex(p: u32, n: u32) -> vec4<f32> {
    return vec4<f32>(fat(p + 15u + n * 3u), fat(p + 16u + n * 3u), fat(p + 17u + n * 3u), f32((data[p + 11u] >> (n * 8u)) & 0xFFu));
}

fn z_at(p: u32, d: f32) -> u32 {
    let z0 = data[p + 24u];
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

fn edge_in(w: f32, inclusive: u32) -> bool {
    return w > 0.0 || (w == 0.0 && inclusive != 0u);
}

// [Projeto N] posicao do vertice n na textura, em texels
fn vertex_uv(p: u32, n: u32, s: Setup) -> vec2<f32> {
    let t = vertex_tex(p, n);
    if (has(s, F_FST)) {
        return t.xy / 16.0;
    }
    var q = t.z;
    if (q == 0.0) {
        q = 1.0;
    }
    return vec2<f32>(t.x / q * f32(1u << s.tw), t.y / q * f32(1u << s.th));
}

// quase 1:1: cada aresta anda na textura o mesmo que na tela, com folga para telas distorcidas de leve
fn follows(duv: vec2<f32>, dxy: vec2<f32>) -> bool {
    let e = abs(duv - dxy);
    let room = max(abs(dxy.x), abs(dxy.y)) * 0.25 + 1.0;
    return e.x <= room && e.y <= room;
}

fn outside(p: u32, px: f32, py: f32) -> bool {
    let x0 = fat(p + 4u) - px;
    let y0 = fat(p + 5u) - py;
    let x1 = fat(p + 6u) - px;
    let y1 = fat(p + 7u) - py;
    let x2 = fat(p + 8u) - px;
    let y2 = fat(p + 9u) - py;
    let inv = fat(p + 10u);
    return (x1 * y2 - x2 * y1) * inv < 0.0 || (x2 * y0 - x0 * y2) * inv < 0.0 || (x0 * y1 - x1 * y0) * inv < 0.0;
}

fn shade_at(p: u32, s: Setup, x: i32, y: i32, k: u32, px: f32, py: f32) {
    let kind = data[p + 1u];
    var at: Attr;
    stretched = false;
    resampled = false;
    aniso_on = false;
    switch kind {
        case 0u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let x2 = fat(p + 8u);
            let y2 = fat(p + 9u);
            let inv = fat(p + 10u);
            let w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) * inv;
            let w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) * inv;
            let c2 = ((x0 - px) * (y1 - py) - (x1 - px) * (y0 - py)) * inv;
            let inclusive = data[p + 27u];
            if (!edge_in(w0, inclusive & 1u) || !edge_in(w1, inclusive & 2u) || !edge_in(c2, inclusive & 4u)) {
                return;
            }
            let w2 = 1.0 - w0 - w1;
            if (SCALE > 1u && has(s, F_RT)) {
                let t0 = vertex_uv(p, 0u, s);
                stretched = !(follows(vertex_uv(p, 1u, s) - t0, vec2<f32>(x1 - x0, y1 - y0)) && follows(vertex_uv(p, 2u, s) - t0, vec2<f32>(x2 - x0, y2 - y0)));
            }
            // [Projeto N] por diferencas: com os tres vertices iguais da o valor exato. A soma dos pesos arredondava 1 para
            // 0,9999 e o corte para inteiro virava 0 (falhas no volume de sombra, que conta de 1 em 1).
            let c0 = vertex_attr(p, 0u);
            let c = c0 + (vertex_attr(p, 1u) - c0) * w1 + (vertex_attr(p, 2u) - c0) * w2;
            let t = vertex_tex(p, 0u) * w0 + vertex_tex(p, 1u) * w1 + vertex_tex(p, 2u) * w2;
            if (has(s, F_PERSON)) {
                let e1 = (vertex_tex(p, 1u) - vertex_tex(p, 0u)) * inv / f32(SCALE);
                let e2 = (vertex_tex(p, 2u) - vertex_tex(p, 0u)) * inv / f32(SCALE);
                person_du = e1 * (y2 - y0) + e2 * (y0 - y1);
                person_dv = e1 * (x0 - x2) + e2 * (x1 - x0);
            }
            if (has(s, F_ANISO) && !stretched && t.z != 0.0) {
                let e1 = (vertex_tex(p, 1u) - vertex_tex(p, 0u)).xyz * inv / f32(SCALE);
                let e2 = (vertex_tex(p, 2u) - vertex_tex(p, 0u)).xyz * inv / f32(SCALE);
                aniso_du = e1 * (y2 - y0) + e2 * (y0 - y1);
                aniso_dv = e1 * (x0 - x2) + e2 * (x1 - x0);
                aniso_on = true;
            }
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, z_at(p, fat(p + 25u) * w1 + fat(p + 26u) * w2));
        }
        case 1u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let dx = fat(p + 6u);
            let dy = fat(p + 7u);
            let a = vertex_tex(p, 0u);
            let b = vertex_tex(p, 1u);
            var du = b.x - a.x;
            var dv = b.y - a.y;
            if (has(s, F_FST)) {
                du = du / 16.0;
                dv = dv / 16.0;
            } else {
                var q = b.z;
                if (q == 0.0) {
                    q = 1.0;
                }
                du = du / q * f32(1u << s.tw);
                dv = dv / q * f32(1u << s.th);
            }
            stretched = SCALE > 1u && has(s, F_RT) && (abs(du) < abs(dx) * 0.75 || abs(dv) < abs(dy) * 0.75);
            var ux = px;
            var uy = py;
            let direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
            let point = has(s, F_TME) && (!has(s, F_BILINEAR) || direct);
            resampled = SCALE > 1u && has(s, F_RT) && !stretched && (abs(du) < abs(dx) * 0.999 || abs(dv) < abs(dy) * 0.999);
            if (stretched && has(s, F_SHARP)) {
                stretched = false;
                resampled = true;
            }
            if (point && !resampled && abs(du) >= abs(dx) * 0.999) {
                ux = f32(x);
            }
            if (point && !resampled && abs(dv) >= abs(dy) * 0.999) {
                uy = f32(y);
            }
            let cx = f32(x);
            let cy = f32(y);
            if (SCALE > 1u && (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy))) {
                return;
            }
            var tx = 0.0;
            var ty = 0.0;
            if (dx != 0.0) {
                tx = (ux - x0) / dx;
            }
            if (dy != 0.0) {
                ty = (uy - y0) / dy;
            }
            let c = vertex_attr(p, 1u);
            at = Attr(c.x, c.y, c.z, c.w, a.x + (b.x - a.x) * tx, a.y + (b.y - a.y) * ty, b.z, b.w, data[p + 24u]);
        }
        case 2u {
            let x0 = fat(p + 4u);
            let y0 = fat(p + 5u);
            let x1 = fat(p + 6u);
            let y1 = fat(p + 7u);
            let steps = i32(data[p + 8u]);
            let count = max(steps, 1);
            var guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = i32(round((px - x0) / (x1 - x0) * f32(steps)));
                }
            } else {
                guess = i32(round((py - y0) / (y1 - y0) * f32(steps)));
            }
            var hit = -1;
            for (var k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                var t = 0.0;
                if (steps != 0) {
                    t = f32(k) / f32(steps);
                }
                if (i32(round(x0 + (x1 - x0) * t)) == x && i32(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            var t = 0.0;
            if (steps != 0) {
                t = f32(hit) / f32(steps);
            }
            let c = vertex_attr(p, 0u) * (1.0 - t) + vertex_attr(p, 1u) * t;
            let tex = vertex_tex(p, 0u) * (1.0 - t) + vertex_tex(p, 1u) * t;
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, z_at(p, fat(p + 25u) * t));
        }
        default {
            if (x != i32(data[p + 4u]) || y != i32(data[p + 5u])) {
                return;
            }
            let c = vertex_attr(p, 0u);
            let t = vertex_tex(p, 0u);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, data[p + 24u]);
        }
    }
    plot(s, x, y, k, at);
}

@compute @workgroup_size(64)
fn decode(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(2u)) {
        return;
    }
    let list = prm(0u);
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {  // de qual textura e este ponto
        let mid = (lo + hi) / 2u;
        if (data[list + mid * 3u + 2u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    let r = list + lo * 3u;
    let k = i - data[r + 2u];
    let s = load_setup(data[r]);
    decoded[data[r + 1u] + k] = convert(s, load_at(addr(s.tf, k & ((1u << s.tw) - 1u), k >> s.tw), 0u));
}

@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = gid.x + gid.y * 64u * 1024u;
    if (i >= prm(1u)) {
        return;
    }
    let run = prm(3u) * SCALE * SCALE;
    let at = (i / run) * prm(2u) * SCALE * SCALE + i % run;
    scratch[at] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + at]);
}

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>) {
    let i = prm(0u) + gid.x + gid.y * 64u * 1024u;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
}

@compute @workgroup_size(16, 16)
fn raster(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let index = wid.x + wid.y * 1024u;
    if (index >= prm(3u)) {
        return;
    }
    let tile = prm(0u) + index * 2u;
    let origin = data[tile];
    let options = prm(9u);
    hold = (options & 1u) != 0u;
    coarse = (origin & 0x8000u) != 0u;
    fb_have = false;
    fb_dirty = false;
    zb_have = false;
    zb_dirty = false;
    through = vec4<f32>(1.0);
    var at = lid.xy;
    if (coarse) {  // 64 pontos em vez de 256, juntos no comeco do grupo: a placa trabalha em blocos seguidos
        let i = lid.y * 16u + lid.x;
        if (i >= 64u) {
            return;
        }
        at = vec2<u32>((i & 7u) * 2u, (i >> 3u) * 2u);
    }
    let sx = (origin & 0x7FFFu) * 16u + at.x;
    let sy = (origin >> 16u) * 16u + at.y;
    let x = i32(sx / SCALE);
    let y = i32(sy / SCALE);
    let k = (sy % SCALE) * SCALE + sx % SCALE;
    let px = f32(x) + f32(sx % SCALE) / f32(SCALE);
    let py = f32(y) + f32(sy % SCALE) / f32(SCALE);
    let first = data[tile + 1u];
    let count = data[tile + 3u] - first;
    let lists = prm(4u);
    let prims = prm(1u);
    let setups = prm(2u);
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    snapshot_stride = max(prm(7u), 1u);
    snapshot_run = prm(8u);
    var last_setup = 0xFFFFFFFFu;
    var s: Setup;
    var start = 0u;
    if ((options & 2u) != 0u && count > 3u) {  // o ultimo desenho opaco que vence a profundidade: nada antes dele aparece
        var top = 0u;
        var sure = false;
        var best = 0u;
        var best_z = 0u;
        for (var i = 0u; i < count; i = i + 1u) {
            let h = first + i;
            let p = prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS;
            let lo = data[p + 2u];
            let hi = data[p + 3u];
            if (x < i32(lo & 0xFFFFu) || y < i32(lo >> 16u) || x > i32(hi & 0xFFFFu) || y > i32(hi >> 16u)) {
                continue;
            }
            let marks = data[p + 27u];
            if ((marks & 512u) == 0u) {
                continue;
            }
            var z = data[p + 24u];
            if (data[p + 1u] == 0u) {
                let x0 = fat(p + 4u);
                let y0 = fat(p + 5u);
                let x1 = fat(p + 6u);
                let y1 = fat(p + 7u);
                let x2 = fat(p + 8u);
                let y2 = fat(p + 9u);
                let inv = fat(p + 10u);
                let w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) * inv;
                let w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) * inv;
                let c2 = ((x0 - px) * (y1 - py) - (x1 - px) * (y0 - py)) * inv;
                if (!edge_in(w0, marks & 1u) || !edge_in(w1, marks & 2u) || !edge_in(c2, marks & 4u)) {
                    continue;
                }
                z = z_at(p, fat(p + 25u) * w1 + fat(p + 26u) * (1.0 - w0 - w1));
            }
            z = min(z, prm(19u));
            if ((marks & 256u) != 0u) {
                let always = (marks & 1024u) != 0u;
                if (always || z >= top) {
                    best = i;
                    best_z = z;
                    top = z;
                    sure = sure || always;
                }
            } else {
                top = max(top, z);
            }
        }
        if (best > 0u) {
            let h = first + best;
            last_setup = data[prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS];
            s = load_setup(setups + last_setup * SETUP_WORDS);
            if (sure || best_z >= (load_at(addr(s.zf, u32(x), u32(y)), k) & s.zmax)) {
                start = best;
            }
        }
    }
    for (var i = start; i < count; i = i + 1u) {
        let h = first + i;
        let p = prims + ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS;
        let lo = data[p + 2u];
        let hi = data[p + 3u];
        if (x < i32(lo & 0xFFFFu) || y < i32(lo >> 16u) || x > i32(hi & 0xFFFFu) || y > i32(hi >> 16u)) {
            continue;
        }
        if (data[p + 1u] == 0u && outside(p, px, py)) {  // a maioria dos triangulos do bloco nao passa por este ponto
            continue;
        }
        let si = data[p];
        if (si != last_setup) {
            s = load_setup(setups + si * SETUP_WORDS);
            last_setup = si;
        }
        shade_at(p, s, x, y, k, px, py);
    }
    if (fb_dirty) {
        put_back(fb_loc, k, fb_now);
    }
    if (zb_dirty) {
        put_back(zb_loc, k, zb_now);
    }
    if (!coarse) {
        return;
    }
    let solid = all(through == vec4<f32>(0.0));
    for (var i = 1u; i < 4u; i = i + 1u) {
        let ox = sx + (i & 1u);
        let oy = sy + (i >> 1u);
        let ok = (oy % SCALE) * SCALE + ox % SCALE;
        if (fb_dirty) {
            let l = addr(s.ff, ox / SCALE, oy / SCALE);
            var v = fb_now;
            if (!solid) {
                let c = vec4<u32>(clamp(channels(fb_now) + through * (channels(load_at(l, ok)) - channels(fb_first)) + 0.5, vec4<f32>(0.0), vec4<f32>(255.0)));
                v = c.x | (c.y << 8u) | (c.z << 16u) | (c.w << 24u);
            }
            put_back(l, ok, v);
        }
        if (zb_dirty) {
            put_back(addr(s.zf, ox / SCALE, oy / SCALE), ok, zb_now);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// [Projeto N] Efeitos na cena 3D, sem mexer na interface (barras de vida, textos). Dois momentos:
//   1. cenario e personagens prontos: sombra nos cantos e luz de contorno, pela profundidade; guarda a cor da cena
//   2. golpes desenhados (faiscas, chakra, fogo), antes da interface: brilha o que apareceu desde o momento 1
// Trabalham em 512x448 dentro do scratch, com A = largura x altura:
//   0 profundidade | A sombra e luz | 2A brilho (meia resolucao, 2 palavras) | 2A + A/2 brilho borrado | fim - A cor da cena
// prm: 0 fbp, 1 fbw, 2 fpsm, 3 largura, 4 altura, 5 zbp, 6 zpsm, 7 passo, 8 brilho, 9 sombra, 10 luz (0 a 255)
// A profundidade do PS2 e proporcional a 1/distancia: um plano no jogo e um plano na tela.

fn fx_area() -> u32 { return prm(3u) * prm(4u); }
fn fx_scene() -> u32 { return 1048576u * SCALE * SCALE - fx_area(); }
fn fx_z(x: i32, y: i32) -> f32 {
    let w = i32(prm(3u));
    return bitcast<f32>(scratch[u32(clamp(y, 0, i32(prm(4u)) - 1) * w + clamp(x, 0, w - 1))]);
}
fn fx_color(x: u32, y: u32, k: u32) -> vec3<f32> {
    let c = read_sample(prm(2u), prm(0u), prm(1u), x, y, k);
    return vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu)) / 255.0;
}
fn fx_pack(c: vec3<f32>) -> u32 {
    let v = vec3<u32>(clamp(c, vec3<f32>(0.0), vec3<f32>(1.0)) * 255.0 + 0.5);
    return v.x | (v.y << 8u) | (v.z << 16u);
}

@compute @workgroup_size(8, 8)
fn fx_depth(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) || gid.y >= prm(4u)) {
        return;
    }
    scratch[gid.y * prm(3u) + gid.x] = bitcast<u32>(f32(read_sample(prm(6u), prm(5u), prm(1u), gid.x, gid.y, 0u)));
}

@compute @workgroup_size(8, 8)
fn fx_shade(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) || gid.y >= prm(4u)) {
        return;
    }
    let x = i32(gid.x);
    let y = i32(gid.y);
    let z = fx_z(x, y);
    var dark = 0.0;
    if (z > 3000.0 && prm(9u) != 0u) {  // o ceu fica de fora
        let near = clamp(z / 200000.0, 0.0, 1.0);
        let reach = clamp(near * 26.0, 5.0, 16.0);
        // 16 giros, um para cada ponto de um bloco de 4x4: a media de fx_apply junta os 16 e nao sobra desenho
        let turn = f32((gid.x & 3u) * 4u + (((gid.y & 3u) * 5u + (gid.x & 3u) * 2u) & 3u)) / 16.0;
        for (var i = 0; i < 8; i = i + 1) {
            let r = max((f32(i) + 0.4 + turn * 0.6) / 8.0 * reach, 1.5);
            let a = f32(i) * 1.178097 + turn * 3.141593;
            let o = vec2<i32>(round(vec2<f32>(cos(a), sin(a)) * r));
            let across = length(vec2<f32>(o));
            // desnivel dos dois lados, em pontos da tela. Numa superficie reta os dois se anulam; so canto de verdade soma
            let one = (fx_z(x + o.x, y + o.y) - z) / z * 600.0 / across;
            let two = (fx_z(x - o.x, y - o.y) - z) / z * 600.0 / across;
            let fold = one + two;
            // algo solto bem na frente (poste, lanterna, personagem) nao encosta na parede: sem sombra
            let touch = 1.0 - smoothstep(1.2, 2.8, max(abs(one), abs(two)));
            dark = dark + smoothstep(0.55, 2.1, fold) * touch * (1.0 - 0.5 * r / reach);
        }
        // quem esta perto e personagem: o desenho ja tem a propria sombra
        dark = clamp(dark / 8.0 * 1.8 - 0.06, 0.0, 0.8) * smoothstep(16000.0, 48000.0, z) * (1.0 - smoothstep(55000.0, 100000.0, z));
    }
    scratch[fx_area() + gid.y * prm(3u) + gid.x] = bitcast<u32>(dark);
}

// luz que vem do alto, a esquerda: acende a beirada de quem tem algo distante atras. Na resolucao cheia, para a borda sair lisa
fn fx_rim(gid: vec2<u32>, z: f32) -> f32 {
    if (z < 40000.0) { return 0.0; }
    let wide = clamp(z / 200000.0 * 3.2, 0.9, 2.6) * f32(SCALE);
    var rim = 0.0;
    for (var i = 1; i <= 6; i = i + 1) {
        let o = vec2<i32>(round(vec2<f32>(-0.62, -0.78) * wide * f32(i) / 6.0));
        let q = vec2<u32>(clamp(vec2<i32>(gid) + o, vec2<i32>(0), vec2<i32>(i32(prm(3u) * SCALE) - 1, i32(prm(4u) * SCALE) - 1)));
        let behind = f32(read_sample(prm(6u), prm(5u), prm(1u), q.x / SCALE, q.y / SCALE, (q.y % SCALE) * SCALE + q.x % SCALE));
        rim = rim + smoothstep(0.15, 0.40, (z - behind) / z) / 6.0;
    }
    return rim * smoothstep(40000.0, 110000.0, z);
}

fn fx_read2(base: u32, x: i32, y: i32) -> vec3<f32> {
    let w = i32(prm(3u) / 2u);
    let at = base + u32(clamp(y, 0, i32(prm(4u) / 2u) - 1) * w + clamp(x, 0, w - 1)) * 2u;
    return vec3<f32>(unpack2x16float(scratch[at]), unpack2x16float(scratch[at + 1u]).x);
}
fn fx_write2(base: u32, x: u32, y: u32, c: vec3<f32>) {
    let at = base + (y * (prm(3u) / 2u) + x) * 2u;
    scratch[at] = pack2x16float(c.xy);
    scratch[at + 1u] = pack2x16float(vec2<f32>(c.z, 0.0));
}

@compute @workgroup_size(8, 8)
fn fx_bright(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) / 2u || gid.y >= prm(4u) / 2u) {
        return;
    }
    var sum = vec3<f32>(0.0);
    for (var i = 0u; i < 4u; i = i + 1u) {
        let x = gid.x * 2u + (i & 1u);
        let y = gid.y * 2u + (i >> 1u);
        let now = fx_color(x, y, 0u);
        let old = unpack4x8unorm(scratch[fx_scene() + y * prm(3u) + x]).xyz;
        if (read_sample(prm(2u), prm(0u), prm(1u), x, y, 0u) >> 24u == 129u) {  // personagem, sem golpe na frente
            continue;
        }
        let more = max(now - old, vec3<f32>(0.0));  // luz que os golpes somaram
        let top = max(now.x, max(now.y, now.z));
        let low = min(now.x, min(now.y, now.z));
        let vivid = (top - low) / max(top, 0.01);
        // fumaca branca quase nao brilha; chakra, fogo e raio sim
        sum = sum + now * smoothstep(0.10, 0.45, max(more.x, max(more.y, more.z))) * smoothstep(0.45, 0.95, top) * mix(0.22, 1.0, smoothstep(0.08, 0.45, vivid));
    }
    fx_write2(fx_area() * 2u, gid.x, gid.y, sum / 4.0);
}

@compute @workgroup_size(8, 8)
fn fx_blur(@builtin(global_invocation_id) gid: vec3<u32>) {
    if (gid.x >= prm(3u) / 2u || gid.y >= prm(4u) / 2u) {
        return;
    }
    var source = fx_area() * 2u;
    var target_base = fx_area() * 2u + fx_area() / 2u;
    var dir = vec2<i32>(1, 0);
    if (prm(7u) == 1u) {
        let t = source;
        source = target_base;
        target_base = t;
        dir = vec2<i32>(0, 1);
    }
    var sum = vec3<f32>(0.0);
    var total = 0.0;
    for (var i = -15; i <= 15; i = i + 1) {
        let d = f32(i * i);
        let weight = exp(-d / 18.0) + 0.35 * exp(-d / 110.0);  // nucleo forte e um halo largo
        sum = sum + fx_read2(source, i32(gid.x) + dir.x * i, i32(gid.y) + dir.y * i) * weight;
        total = total + weight;
    }
    fx_write2(target_base, gid.x, gid.y, sum / total);
}

@compute @workgroup_size(8, 8)
fn fx_apply(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(3u);
    if (gid.x >= w * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = gid.x / SCALE;
    let y = gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let l = locate(prm(2u), prm(0u), prm(1u), x, y);
    let raw = load_at(l, k);
    var c = vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0;
    if (prm(7u) == 0u) {  // momento 1
        if ((prm(9u) | prm(10u)) != 0u) {
            let z = f32(read_sample(prm(6u), prm(5u), prm(1u), x, y, k));
            if (prm(9u) != 0u) {
                // media exata de um bloco de 4x4, deslizando sem degraus entre os pontos da resolucao original
                let at = (vec2<f32>(gid.xy) + 0.5) / f32(SCALE) - 1.0;
                let o = floor(at);
                let f = at - o;
                var shade = 0.0;
                var total = 0.0001;
                for (var j = -1; j <= 3; j = j + 1) {
                    for (var i = -1; i <= 3; i = i + 1) {
                        let q = vec2<i32>(clamp(i32(o.x) + i, 0, i32(w) - 1), clamp(i32(o.y) + j, 0, i32(prm(4u)) - 1));
                        var weight = 1.0 - smoothstep(0.02, 0.06, abs(fx_z(q.x, q.y) - z) / max(z, 1.0));  // sem passar para outra superficie
                        if (i == -1) { weight = weight * (1.0 - f.x); }
                        if (i == 3) { weight = weight * f.x; }
                        if (j == -1) { weight = weight * (1.0 - f.y); }
                        if (j == 3) { weight = weight * f.y; }
                        shade = shade + bitcast<f32>(scratch[fx_area() + u32(q.y) * w + u32(q.x)]) * weight;
                        total = total + weight;
                    }
                }
                c = c * (1.0 - shade / total * f32(prm(9u)) / 255.0);
            }
            if (prm(10u) != 0u) {
                let light = vec3<f32>(1.0, 0.93, 0.80) * (0.10 + 0.55 * c) * fx_rim(gid.xy, z) * f32(prm(10u)) / 255.0;
                c = 1.0 - (1.0 - c) * (1.0 - light);  // nunca estoura
            }
            store(l, k, fx_pack(c) | (raw & 0xFF000000u));
        }
        if (k == 0u) {
            scratch[fx_scene() + y * w + x] = fx_pack(c);
        }
        return;
    }
    let at = (vec2<f32>(gid.xy) + 0.5) / f32(SCALE * 2u) - 0.5;  // momento 2: soma o brilho, com bilinear
    let o = floor(at);
    let f = at - o;
    let b = fx_area() * 2u;
    let glow = mix(mix(fx_read2(b, i32(o.x), i32(o.y)), fx_read2(b, i32(o.x) + 1, i32(o.y)), f.x),
                   mix(fx_read2(b, i32(o.x), i32(o.y) + 1), fx_read2(b, i32(o.x) + 1, i32(o.y) + 1), f.x), f.y) * f32(prm(8u)) / 255.0 * 1.6;
    c = 1.0 - (1.0 - c) * (1.0 - clamp(glow, vec3<f32>(0.0), vec3<f32>(1.0)));  // "screen": nunca estoura
    store(l, k, fx_pack(c) | (raw & 0xFF000000u));
}

// ---------------------------------------------------------------------------------------------------------------
// [Projeto N] Clima do modo historia, antes da interface: nevoa e luz de fim de tarde, sol com raios (air_sun, air_apply) e o
// que o vento leva (air_leaf). prm: 0 a 6 como em fx_*, 7 tipo (1 vila, 2 mata, 3 deserto, 4 campo), 8 lista, 9 itens
//   12 forca, 13 luz, 14 e 15 sol na tela, 16 sol na frente (0 a 1), 17 tempo, 18 e 19 escala da projecao
//   20 a 22 direita, 24 a 26 baixo, 28 a 30 frente, 32 a 34 direcao do sol, 36 a 38 cor da nevoa, 40 a 42 cor do sol
fn pf(i: u32) -> f32 { return bitcast<f32>(prm(i)); }
fn pv(i: u32) -> vec3<f32> { return vec3<f32>(pf(i), pf(i + 1u), pf(i + 2u)); }
// No scratch: 3 areas para os fx_* | copia da cena | copia da distancia | raios do sol. Em 1x nao cabe: so a cena e os raios
fn air_scene() -> u32 { return select(0u, fx_area() * 3u, SCALE > 1u); }
fn air_deep() -> u32 { return fx_area() * (3u + SCALE * SCALE); }
fn air_twice() -> u32 { return fx_area() * (3u + 2u * SCALE * SCALE) + fx_area() / 4u; }  // a cena com os personagens
fn air_rays() -> u32 { return select(fx_area(), fx_area() * (3u + 2u * SCALE * SCALE), SCALE > 1u); }
fn air_far(z: f32) -> f32 { return 134219200.0 / (z + 8.0); }  // distancia, em unidades do jogo
fn air_sky(z: f32) -> f32 { return smoothstep(AIR_SKY, AIR_SKY * 1.3, air_far(z)); }
const AIR_SKY: f32 = 110000.0;

// ruido suave de 0 a 1
fn air_hash(p: vec3<f32>) -> f32 {
    var q = fract(p * vec3<f32>(0.1031, 0.1030, 0.0973));
    q = q + dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
fn air_noise2(p: vec2<f32>) -> f32 {
    let i = floor(p);
    let f = p - i;
    let u = f * f * (3.0 - 2.0 * f);
    return mix(mix(air_hash(vec3<f32>(i, 7.0)), air_hash(vec3<f32>(i + vec2<f32>(1.0, 0.0), 7.0)), u.x),
               mix(air_hash(vec3<f32>(i + vec2<f32>(0.0, 1.0), 7.0)), air_hash(vec3<f32>(i + vec2<f32>(1.0, 1.0), 7.0)), u.x), u.y);
}
fn air_noise3(p: vec3<f32>) -> f32 {
    let i = floor(p);
    let f = p - i;
    let u = f * f * (3.0 - 2.0 * f);
    let a = mix(mix(air_hash(i), air_hash(i + vec3<f32>(1.0, 0.0, 0.0)), u.x), mix(air_hash(i + vec3<f32>(0.0, 1.0, 0.0)), air_hash(i + vec3<f32>(1.0, 1.0, 0.0)), u.x), u.y);
    let b = mix(mix(air_hash(i + vec3<f32>(0.0, 0.0, 1.0)), air_hash(i + vec3<f32>(1.0, 0.0, 1.0)), u.x), mix(air_hash(i + vec3<f32>(0.0, 1.0, 1.0)), air_hash(i + vec3<f32>(1.0, 1.0, 1.0)), u.x), u.y);
    return mix(a, b, u.z);
}
const AIR_WIND: vec2<f32> = vec2<f32>(0.86, 0.51);
fn air_eye() -> vec3<f32> { return vec3<f32>(pf(8u), pf(9u), pf(10u)); }
// direcao do ponto da tela, com 1 de profundidade
fn air_way(gid: vec2<u32>) -> vec3<f32> {
    let p = (vec2<f32>(gid) + 0.5) / f32(SCALE);
    return pv(28u) + pv(20u) * ((p.x - 256.0) / pf(18u)) + pv(24u) * ((p.y - 224.0) / pf(19u));
}
fn air_place(gid: vec2<u32>) -> vec3<f32> {
    let z = f32(read_sample(prm(6u), prm(5u), prm(1u), gid.x / SCALE, gid.y / SCALE, (gid.y % SCALE) * SCALE + gid.x % SCALE));
    return air_eye() + air_way(gid) * air_far(z);
}
// quanto a superficie deste ponto olha para cima
fn air_flat(gid: vec2<u32>, here: vec3<f32>) -> f32 {
    let right = select(gid.x + SCALE, gid.x - SCALE, gid.x + SCALE >= prm(3u) * SCALE);
    let below = select(gid.y + SCALE, gid.y - SCALE, gid.y + SCALE >= prm(4u) * SCALE);
    let n = cross(air_place(vec2<u32>(right, gid.y)) - here, air_place(vec2<u32>(gid.x, below)) - here);
    return abs(n.z) / max(length(n), 0.0001);
}
// areia: ondas que o vento faz, grao e manchas claras e escuras
fn air_sand(p: vec2<f32>, far: f32) -> f32 {
    let bend = air_noise2(p / 62.0);
    let calm = smoothstep(0.25, 0.70, air_noise2(p / 210.0 + 9.0));
    let phase = dot(p, AIR_WIND) / 14.0 * 6.2832 + bend * 7.5 + air_noise2(p / 23.0) * 2.2;
    let wave = cos(phase) + 0.35 * cos(phase * 2.0 + 0.6);
    let near = 1.0 - smoothstep(420.0, 1700.0, far);
    let close = 1.0 - smoothstep(230.0, 900.0, far);
    let grain = air_noise2(p * 0.95) * 0.6 + air_hash(vec3<f32>(floor(p * 1.7), 3.0)) * 0.4;
    return 1.0 + near * calm * 0.075 * wave + close * 0.15 * (grain - 0.5) + 0.10 * (air_noise2(p / 130.0 + 40.0) - 0.5);
}

// altura da pegada: sola de sandalia afundada, com a borda de areia empurrada em volta. q: ao longo (ponta = 1) e de lado
fn air_sole(q: vec2<f32>) -> f32 {
    let wide = 0.80 + 0.24 * smoothstep(-0.35, 0.45, q.x) - 0.20 * exp(-pow((q.x + 0.18) / 0.22, 2.0));
    let r = pow(q.x * q.x, 1.5) + pow(q.y / wide, 2.0);
    return -smoothstep(1.12, 0.70, r) * (0.78 + 0.22 * smoothstep(0.02, 0.10, abs(q.x + 0.22))) + 0.42 * exp(-pow((r - 1.45) / 0.34, 2.0));
}

@compute @workgroup_size(8, 8)
fn air_print(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let item = wid.y * 32768u + wid.x;
    if (item >= prm(16u)) {
        return;
    }
    let part = data[prm(17u) + item * 2u];
    let corner = data[prm(17u) + item * 2u + 1u];
    let gid = vec2<u32>((corner & 0xFFFFu) * 8u + lid.x, (corner >> 16u) * 8u + lid.y);
    if (gid.x >= prm(3u) * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let here = air_place(gid);
    let d = here - vec3<f32>(fat(part), fat(part + 1u), fat(part + 2u));
    if (abs(d.z) > 11.0 || air_flat(gid, here) < 0.6) {
        return;
    }
    let front = vec2<f32>(fat(part + 3u), fat(part + 4u));
    let side = vec2<f32>(-front.y, front.x);
    let q = vec2<f32>(dot(d.xy, front) / 14.0, dot(d.xy, side) / 6.0);
    if (abs(q.x) > 1.5 || abs(q.y) > 1.7) {
        return;
    }
    let sun = normalize(vec2<f32>(pf(32u), pf(33u)));
    let toward = vec2<f32>(dot(sun, front) / 14.0, dot(sun, side) / 6.0) * 1.3;
    let height = air_sole(q);
    let slope = air_sole(q + toward) - air_sole(q - toward);  // sobe para o lado do sol: esta parede fica na sombra
    let x = gid.x / SCALE;
    let y = gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let l = locate(prm(2u), prm(0u), prm(1u), x, y);
    let raw = load_at(l, k);
    let c = vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0;
    if (c.x < c.z + 0.05) {  // so areia
        return;
    }
    let shade = clamp(1.0 + 0.26 * min(height, 0.0) - 0.42 * slope, 0.40, 1.25);
    store(l, k, fx_pack(mix(c, c * mix(vec3<f32>(shade), vec3<f32>(shade, pow(shade, 1.08), pow(shade, 1.22)), 0.8), fat(part + 5u))) | (raw & 0xFF000000u));
}

// Chuva (prm 23 = forca, 0 a 1). A cena e copiada antes (air_copy) para o chao molhado poder refletir sem ler o que ja mudou.
fn rain_color(x: i32, y: i32) -> vec3<f32> {
    let w = i32(prm(3u) * SCALE);
    let c = scratch[air_scene() + u32(clamp(y, 0, i32(prm(4u) * SCALE) - 1) * w + clamp(x, 0, w - 1))];
    return vec3<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu)) / 255.0;
}
@compute @workgroup_size(8, 8)
fn air_copy(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(3u) * SCALE;
    if (gid.x >= w || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let l = locate(prm(2u), prm(0u), prm(1u), gid.x / SCALE, gid.y / SCALE);
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    scratch[air_scene() + gid.y * w + gid.x] = load_at(l, k);
    if (SCALE > 1u) {
        scratch[air_deep() + gid.y * w + gid.x] = bitcast<u32>(air_far(f32(read_sample(prm(6u), prm(5u), prm(1u), gid.x / SCALE, gid.y / SCALE, k))));
    }
}
@compute @workgroup_size(8, 8)
fn air_again(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(3u) * SCALE;
    if (gid.x >= w || gid.y >= prm(4u) * SCALE) {
        return;
    }
    scratch[air_twice() + gid.y * w + gid.x] = load_at(locate(prm(2u), prm(0u), prm(1u), gid.x / SCALE, gid.y / SCALE), (gid.y % SCALE) * SCALE + gid.x % SCALE);
}
// um personagem no caminho do raio espelhado? So conta o que mudou desde a copia do cenario
fn feet_seen(at: vec3<f32>, thick: f32, floor_z: f32) -> vec4<f32> {  // x,y = ponto na tela; z = 1 se ha personagem ali; w = 0 fora da tela
    let size = vec2<f32>(f32(prm(3u)), f32(prm(4u)));
    let rel = at - air_eye();
    let depth = dot(rel, pv(28u));
    if (depth < 40.0) { return vec4<f32>(0.0); }
    let p = vec2<f32>(256.0 + dot(rel, pv(20u)) * pf(18u) / depth, 224.0 + dot(rel, pv(24u)) * pf(19u) / depth);
    if (p.x < 1.0 || p.y < 1.0 || p.x >= size.x - 1.0 || p.y >= size.y - 1.0) { return vec4<f32>(0.0); }
    let id = vec2<u32>(p * f32(SCALE));
    let there = air_far(f32(read_sample(prm(6u), prm(5u), prm(1u), id.x / SCALE, id.y / SCALE, (id.y % SCALE) * SCALE + id.x % SCALE)));
    let hit = there < bitcast<f32>(scratch[air_deep() + id.y * prm(3u) * SCALE + id.x]) - 1.5 && there < depth && there > depth - thick && air_eye().z + air_way(id).z * there > floor_z;
    return vec4<f32>(p, f32(hit), 1.0);
}
fn feet_mirror(here: vec3<f32>, way: vec3<f32>, up: vec3<f32>) -> vec4<f32> {
    let dir = reflect(normalize(way), up);
    let size = vec2<f32>(f32(prm(3u)), f32(prm(4u)));
    var step = max(dot(here - air_eye(), pv(28u)) * 0.011, 2.5);
    var gone = step;
    for (var i = 0; i < 20; i = i + 1) {
        let at = here + dir * gone;
        if (at.z - here.z > 260.0) { break; }
        let seen = feet_seen(at, 46.0 + step, here.z + 3.0);
        if (seen.w == 0.0) { break; }
        if (seen.z > 0.0) {  // acertou: acha o ponto certo entre este passo e o anterior
            var low = gone - step;
            var high = gone;
            var p = seen.xy;
            for (var j = 0; j < 5; j = j + 1) {
                let half = (low + high) * 0.5;
                let near = feet_seen(here + dir * half, 46.0 + step, here.z + 3.0);
                if (near.z > 0.0) { high = half; p = near.xy; } else { low = half; }
            }
            let id = vec2<u32>(p * f32(SCALE));
            let c = scratch[air_twice() + id.y * prm(3u) * SCALE + id.x];
            return vec4<f32>(f32(c & 0xFFu) / 255.0, f32((c >> 8u) & 0xFFu) / 255.0, f32((c >> 16u) & 0xFFu) / 255.0, clamp(min(min(p.x, size.x - p.x) / 30.0, p.y / 30.0), 0.0, 1.0));
        }
        step = step * 1.10;
        gone = gone + step;
    }
    return vec4<f32>(0.0);
}
// o jogo desenha os personagens depois do cenario: a grama que fica na frente deles entra aqui, por cima dos pes
@compute @workgroup_size(8, 8)
fn air_feet(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(3u) * SCALE;
    if (gid.x >= w || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = gid.x / SCALE;
    let y = gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    var far = air_far(f32(read_sample(prm(6u), prm(5u), prm(1u), x, y, k)));
    let before = bitcast<f32>(scratch[air_deep() + gid.y * w + gid.x]);
    let l = locate(prm(2u), prm(0u), prm(1u), x, y);
    let ray = air_way(gid.xy);
    let film = far <= before - 1.5 && pf(56u) > -1.0e8 && ray.z < -0.004 && air_eye().z + ray.z * far - pf(56u) < 3.0;  // agua ou fundo que o jogo desenha depois, por cima
    if (film && air_eye().z + ray.z * far - pf(56u) > -3.0) { far = far + 8.0 / max(-ray.z, 0.02); }
    if (film || far > before - 1.5) {  // cenario: falta so o reflexo de quem esta em cima da agua ou do chao molhado
        let way = ray;
        var here = air_eye() + way * far;
        var up = vec3<f32>(0.0, 0.0, 1.0);
        var shine = 0.0;
        let surface = water_far(way, far);
        if (surface > 0.0) {
            here = air_eye() + way * surface;
            up = water_up(here, surface).xyz;
            shine = water_shine(way, up) * 0.9 + 0.08;
            far = surface;
        } else if (pf(39u) > 0.05 && far < 2600.0) {
            let level = smoothstep(0.80, 0.95, air_flat(gid.xy, here)) * smoothstep(-14.0, -34.0, here.z - air_eye().z);
            if (level > 0.0) {
                let hollow = air_noise2(here.xy / 190.0 + 3.0) * 0.62 + air_noise2(here.xy / 71.0) * 0.28 + air_noise2(here.xy / 19.0) * 0.10;
                let pool = smoothstep(0.66 - 0.16 * pf(39u), 0.76 - 0.16 * pf(39u), hollow);
                let rings = rain_rings(here.xy, pf(17u), far) * pf(23u) + rain_steps(here) * (0.35 + 0.65 * pool);
                up = normalize(vec3<f32>(rings.xy * (0.10 + 0.16 * pool), 1.0));
                shine = mix(0.10, 0.46, pool) * level * pf(39u) * (1.0 - is_green(rain_color(i32(gid.x), i32(gid.y))) * step(0.01, pf(27u)));  // na grama nao ha espelho
            }
        }
        if (shine < 0.02 || far > 2800.0) {
            return;
        }
        let who = feet_mirror(here, way, up);
        if (who.w <= 0.0) {
            return;
        }
        let was = load_at(l, k);
        let old = vec3<f32>(f32(was & 0xFFu), f32((was >> 8u) & 0xFFu), f32((was >> 16u) & 0xFFu)) / 255.0;
        store(l, k, fx_pack(mix(old, who.xyz * 0.92, shine * who.w)) | (was & 0xFF000000u));
        return;
    }
    let raw = load_at(l, k);
    let c = vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0;
    after = true;
    let rain = pf(23u);
    var blade: Blade;
    blade.hit = false;
    if (pf(27u) > 0.0 && far < 3200.0) {
        blade = air_grass(gid.xy, far, c);
    }
    if (!blade.hit) {  // os pingos tambem passam na frente dos personagens
        if (rain > 0.0) {
            store(l, k, fx_pack(rain_drops(c, gid.xy, far, rain)) | (raw & 0xFF000000u));
        }
        return;
    }
    let grey = dot(blade.color, vec3<f32>(0.30, 0.55, 0.15));
    let lit = mix(blade.color, blade.color * mix(pv(44u), pv(48u), smoothstep(0.10, 0.58, grey)), pf(13u));
    store(l, k, fx_pack(lit * mix(1.0, 0.78, pf(39u))) | (raw & 0xFF000000u));
}
// aneis dos pingos na agua: xy = inclinacao da superficie, z = respingo claro no centro
fn rain_rings(p: vec2<f32>, t: f32, far: f32) -> vec3<f32> {
    var sum = vec3<f32>(0.0);
    let fade = 1.0 - smoothstep(500.0, 1900.0, far);
    if (fade <= 0.0) {
        return sum;
    }
    for (var layer = 0; layer < 2; layer = layer + 1) {
        let size = 24.0 + 13.0 * f32(layer);
        let q = p / size + f32(layer) * 7.7;
        let cell = floor(q);
        for (var j = 0; j < 2; j = j + 1) {
            for (var i = 0; i < 2; i = i + 1) {
                let c = cell + vec2<f32>(f32(i), f32(j)) - select(vec2<f32>(0.0), vec2<f32>(1.0), fract(q) < vec2<f32>(0.5));
                let beat = t * (1.15 + 0.7 * air_hash(vec3<f32>(c, 1.0))) + air_hash(vec3<f32>(c, 2.0));
                let turn = floor(beat);
                let life = fract(beat);
                let center = c + 0.5 + 0.55 * (vec2<f32>(air_hash(vec3<f32>(c, turn + 3.0)), air_hash(vec3<f32>(c, turn + 4.0))) - 0.5);
                let d = q - center;
                let r = length(d);
                let front = life * 0.75;
                let wave = sin((r - front) * 30.0) * exp(-pow((r - front) * 9.0, 2.0)) * (1.0 - life) * (1.0 - life);
                sum = sum + vec3<f32>(d / max(r, 0.02) * wave, exp(-r * r * 260.0) * smoothstep(0.16, 0.02, life) + 0.5 * exp(-pow((r - 0.10 - life) * 34.0, 2.0)) * smoothstep(0.14, 0.0, life));
            }
        }
    }
    return sum * fade;
}
// reflexo: anda pelo raio espelhado ate passar para tras de alguma coisa. w = quanto achou
fn rain_mirror(here: vec3<f32>, way: vec3<f32>, up: vec3<f32>) -> vec4<f32> {
    let dir = normalize(reflect(normalize(way), up));
    let size = vec2<f32>(f32(prm(3u)), f32(prm(4u)));
    var step = max(dot(here - air_eye(), pv(28u)) * 0.030, 5.0);
    var at = here + dir * step * 0.6 + up * 1.5;
    var last = vec2<f32>(-1.0);
    for (var i = 0; i < 22; i = i + 1) {
        let rel = at - air_eye();
        let depth = dot(rel, pv(28u));
        if (depth < 40.0) {
            break;
        }
        let p = vec2<f32>(256.0 + dot(rel, pv(20u)) * pf(18u) / depth, 224.0 + dot(rel, pv(24u)) * pf(19u) / depth);
        if (p.x < 1.0 || p.y < 1.0 || p.x >= size.x - 1.0 || p.y >= size.y - 1.0) {
            break;
        }
        last = p;
        let there = air_far(f32(read_sample(prm(6u), prm(5u), prm(1u), u32(p.x), u32(p.y), 0u)));
        if (there < depth - 1.0 && there > depth - step * 2.6 - 30.0) {
            let edge = min(min(p.x, size.x - p.x) / 60.0, p.y / 50.0);
            return vec4<f32>(rain_color(i32(p.x * f32(SCALE)), i32(p.y * f32(SCALE))), clamp(edge, 0.0, 1.0));
        }
        step = step * 1.27;
        at = at + dir * step;
    }
    if (last.x < 0.0) {
        return vec4<f32>(0.0);
    }
    let edge = min(min(last.x, size.x - last.x) / 60.0, 1.0);
    let z = f32(read_sample(prm(6u), prm(5u), prm(1u), u32(last.x), u32(last.y), 0u));
    return vec4<f32>(rain_color(i32(last.x * f32(SCALE)), i32(last.y * f32(SCALE))), clamp(edge, 0.0, 1.0) * (1.0 - air_sky(z)) * 0.8);  // ceu: vale o das nuvens
}
// ---- agua de rio e lago (prm 56 = altura; 57 = pes sobre ela). Agua e onde o cenario fica abaixo dessa altura
fn water_far(way: vec3<f32>, far: f32) -> f32 {
    if (pf(56u) < -1.0e8 || way.z > -0.004) { return 0.0; }
    let w = (pf(56u) - air_eye().z) / way.z;
    return select(0.0, w, w > 20.0 && w < 40000.0 && far > w * 1.002 + 1.5);
}
fn water_up(at: vec3<f32>, w: f32) -> vec4<f32> {  // inclinacao da superficie; w = espuma e respingo
    let t = pf(17u);
    let calm = 1.0 / (1.0 + w / 900.0);
    let p1 = at.xy / 85.0 - AIR_WIND * t * 0.22;
    let p2 = vec2<f32>(at.x * 0.8 + at.y * 0.6, at.y * 0.8 - at.x * 0.6) / 31.0 + AIR_WIND * t * 0.31;
    let p3 = at.xy / 9.0 - AIR_WIND.yx * t * 0.8;
    let e = 0.12;
    let g1 = vec2<f32>(air_noise2(p1 + vec2<f32>(e, 0.0)) - air_noise2(p1 - vec2<f32>(e, 0.0)), air_noise2(p1 + vec2<f32>(0.0, e)) - air_noise2(p1 - vec2<f32>(0.0, e)));
    let g2 = vec2<f32>(air_noise2(p2 + vec2<f32>(e, 0.0)) - air_noise2(p2 - vec2<f32>(e, 0.0)), air_noise2(p2 + vec2<f32>(0.0, e)) - air_noise2(p2 - vec2<f32>(0.0, e)));
    let g3 = vec2<f32>(air_noise2(p3 + vec2<f32>(e, 0.0)) - air_noise2(p3 - vec2<f32>(e, 0.0)), air_noise2(p3 + vec2<f32>(0.0, e)) - air_noise2(p3 - vec2<f32>(0.0, e)));
    var slope = (g1 * 0.085 + g2 * 0.075 + g3 * 0.045 * calm) * (0.55 + 0.45 * calm);
    let steps = rain_steps(at);
    let drops = rain_rings(at.xy, t, w) * pf(23u);
    slope = slope + steps.xy * 0.22 + drops.xy * 0.14;
    return vec4<f32>(normalize(vec3<f32>(slope, 1.0)), steps.z * 0.8 + drops.z * 0.6);
}
// chakra: o brilho azul em volta do pe que toca a agua, com um anel que abre e fecha
fn water_chakra(at: vec3<f32>) -> vec3<f32> {
    let list = prm(57u);
    if (list == 0u) { return vec3<f32>(0.0); }
    var sum = vec3<f32>(0.0);
    let t = pf(17u);
    for (var i = 0u; i < min(data[list], 6u); i = i + 1u) {
        let f = list + 1u + i * 4u;
        let d = at.xy - vec2<f32>(fat(f), fat(f + 1u));
        let near = smoothstep(34.0, 9.0, fat(f + 3u));
        let r = length(d);
        if (r > 110.0 || near <= 0.0) { continue; }
        let a = atan2(d.y, d.x);
        let lick = 1.0 + 0.16 * sin(a * 5.0 + t * 6.0) + 0.10 * sin(a * 9.0 - t * 8.5);  // bordas vivas, como fogo baixo
        let halo = exp(-r / (24.0 * lick)) * 0.62 + exp(-pow(r / (13.0 * lick), 2.0)) * 0.75;
        let ring = exp(-pow((r - (15.0 + 5.0 * sin(t * 4.0))) / 1.9, 2.0)) * 0.55;
        sum = sum + (vec3<f32>(0.20, 0.42, 1.0) * halo + vec3<f32>(0.75, 0.90, 1.0) * ring) * near;
    }
    return sum;
}
fn water_shine(way: vec3<f32>, up: vec3<f32>) -> f32 {
    let facing = clamp(dot(normalize(way), -up), 0.0, 1.0);
    return clamp(0.16 + 0.84 * pow(1.0 - facing, 2.6), 0.0, 0.94);
}
fn water_face(c: vec3<f32>, gid: vec2<u32>, w: f32, far: f32) -> vec3<f32> {
    let way = air_way(gid);
    let here = air_eye() + way * w;
    let up = water_up(here, w);
    let day = mix(1.0, 0.45, pf(35u) * 0.6);
    // o que se ve atraves dela, tremendo com as ondas e sumindo no fundo
    let shift = up.xy * 260.0 * f32(SCALE) / (1.0 + w / 420.0);
    let below = rain_color(i32(f32(gid.x) + shift.x), i32(f32(gid.y) + shift.y));
    let depth = clamp((far - w) * abs(way.z) / 260.0, 0.0, 1.0);
    var body = mix(below, below * vec3<f32>(0.50, 0.74, 0.72), depth * 0.75);
    let seen = rain_mirror(here, way, up.xyz);
    let dir = reflect(normalize(way), up.xyz);
    let high = pow(clamp(abs(dir.z) * 1.8, 0.0, 1.0), 0.6);
    var sky = mix(pv(36u) * 1.02, pv(52u), high);
    sky = mix(sky, rain_sky(vec3<f32>(dir.xy, abs(dir.z)), pf(17u)), pf(35u));
    if (prm(7u) == 6u) { sky = sky * 0.75 + vec3<f32>(0.02, 0.05, 0.07); }  // noite
    sky = mix(sky, below, 0.35);  // o jogo ja pinta um pouco do ceu na agua: aproveita a cor do lugar
    let mirror = mix(sky, seen.xyz, seen.w) + vec3<f32>(0.42, 0.48, 0.60) * pf(43u);
    var o = mix(body, mirror, water_shine(way, up.xyz));
    // caminho de luz do sol na agua
    let sun = pv(32u);
    let glint = pow(max(dot(dir, normalize(vec3<f32>(sun.xy, max(sun.z, 0.10)))), 0.0), 220.0) * (1.0 - pf(35u)) * f32(prm(7u) <= 4u);
    o = o + pv(40u) * glint * 0.9 * day;
    // beira: um fio de espuma onde a agua encosta na terra
    let shore = 1.0 - smoothstep(2.0, 11.0, (far - w) * abs(way.z));
    let foam = shore * smoothstep(0.42, 0.72, air_noise2(here.xy / 11.0 + AIR_WIND * pf(17u) * 0.6)) * 0.45;
    o = mix(o, vec3<f32>(0.86, 0.92, 0.94) * day, clamp(foam + up.w * 0.55, 0.0, 0.85));
    return clamp(o + water_chakra(here), vec3<f32>(0.0), vec3<f32>(1.0));
}
// nuvens fechadas, andando com o vento
fn rain_sky(ray: vec3<f32>, t: f32) -> vec3<f32> {
    let p = ray.xy / max(ray.z + 0.16, 0.06) * 1.3 + AIR_WIND * t * 0.016;
    let n = air_noise2(p) * 0.52 + air_noise2(p * 2.1 + 7.0) * 0.28 + air_noise2(p * 4.6 + 3.0) * 0.20;
    return mix(vec3<f32>(0.27, 0.30, 0.35), vec3<f32>(0.55, 0.59, 0.64), smoothstep(0.28, 0.72, n)) * mix(1.12, 0.86, clamp(ray.z * 1.6, 0.0, 1.0));
}
// chao e paredes molhados, antes da nevoa
// ondas que os passos fazem na agua: xy = inclinacao, z = espuma
fn rain_steps(at: vec3<f32>) -> vec3<f32> {
    var sum = vec3<f32>(0.0);
    let list = prm(11u);
    if (list == 0u || prm(7u) == 3u) {
        return sum;
    }
    let count = min(data[list], 14u);
    for (var i = 0u; i < count; i = i + 1u) {
        let s = list + 1u + i * 4u;
        let d = at.xy - vec2<f32>(fat(s), fat(s + 1u));
        let age = fat(s + 3u);
        let r = length(d);
        if (r > 130.0 || abs(at.z - fat(s + 2u)) > 26.0) {
            continue;
        }
        let front = 7.0 + 62.0 * age;
        let live = exp(-age * 1.9) * smoothstep(0.0, 0.05, age);
        let ring = exp(-pow((r - front) / (5.0 + 8.0 * age), 2.0));
        let wave = sin((r - front) * 0.62) * ring;
        sum = sum + vec3<f32>(d / max(r, 1.0) * wave * live * 1.9, ring * live * live * 0.55 + exp(-r * r / 90.0) * exp(-age * 9.0) * 0.8);
    }
    return sum;
}
fn rain_wet(c: vec3<f32>, gid: vec2<u32>, far: f32, amount: f32) -> vec3<f32> {
    let way = air_way(gid);
    let here = air_eye() + way * far;
    let flat_up = air_flat(gid, here);
    var o = mix(vec3<f32>(dot(c, vec3<f32>(0.30, 0.55, 0.15))), c, 1.10);
    let level = smoothstep(0.80, 0.95, flat_up) * smoothstep(-14.0, -34.0, here.z - air_eye().z) * (1.0 - smoothstep(4200.0, 9000.0, far));
    o = o * mix(1.0, mix(0.86, 0.62, level), amount);
    if (level <= 0.0) {
        return clamp(o, vec3<f32>(0.0), vec3<f32>(1.0));
    }
    let t = pf(17u);
    let hollow = air_noise2(here.xy / 190.0 + 3.0) * 0.62 + air_noise2(here.xy / 71.0) * 0.28 + air_noise2(here.xy / 19.0) * 0.10;
    let pool = smoothstep(0.66 - 0.16 * amount, 0.76 - 0.16 * amount, hollow) * level;  // as pocas crescem com a chuva e encolhem ao secar
    let rings = rain_rings(here.xy, t, far) * pf(23u) + rain_steps(here) * (0.35 + 0.65 * pool);
    let rough = (vec2<f32>(air_noise2(here.xy / 5.0), air_noise2(here.xy / 5.0 + 31.0)) - 0.5) * 0.16 * (1.0 - pool);
    let up = normalize(vec3<f32>(rings.xy * (0.10 + 0.16 * pool) + rough, 1.0));
    let facing = clamp(dot(normalize(way), -up), 0.0, 1.0);
    let fresnel = 0.05 + 0.95 * pow(1.0 - facing, 4.0);
    let seen = rain_mirror(here, way, up);
    let dir = reflect(normalize(way), up);
    let clear_sky = mix(pv(36u), pv(52u), pow(clamp(abs(dir.z) * 2.0, 0.0, 1.0), 0.6));  // ja parou de chover: a poca mostra o ceu abrindo
    let mirror = mix(mix(clear_sky, rain_sky(vec3<f32>(dir.xy, abs(dir.z)), t), pf(35u)), seen.xyz, seen.w) + vec3<f32>(0.42, 0.48, 0.60) * pf(43u);
    let shine = clamp(mix(0.10 + 0.42 * fresnel, 0.24 + 0.72 * fresnel, pool), 0.0, 0.92) * level * amount;
    o = mix(o * mix(1.0, 0.72, pool * amount), mirror, shine);
    return clamp(o + vec3<f32>(0.75, 0.80, 0.86) * rings.z * level * 0.55, vec3<f32>(0.0), vec3<f32>(1.0));
}
// pingos caindo: camadas em volta da camera, cada uma escondida pelo que esta na frente dela
fn rain_drops(c: vec3<f32>, gid: vec2<u32>, far: f32, amount: f32) -> vec3<f32> {
    let way = air_way(gid);
    let flat_length = length(way.xy);
    let turn = atan2(way.y, way.x);
    let slope = way.z / max(flat_length, 0.05);
    let t = pf(17u);
    var marks = array<f32, 6>(150.0, 260.0, 440.0, 760.0, 1300.0, 2300.0);
    var glow = 0.0;
    for (var i = 0; i < 6; i = i + 1) {
        let d = marks[i];
        if (far < d * 0.9) {
            break;
        }
        let wide = 11.0 + d * 0.012;
        let long = 150.0 + d * 0.10;
        let z = slope * d;
        let across = turn * d + z * 0.16 * sin(turn - 0.53);  // o vento inclina a chuva
        let column = floor(across / wide);
        let seed = air_hash(vec3<f32>(column, f32(i) * 13.0, 5.0));
        let fall = (z + t * (1350.0 + 420.0 * seed)) / long + seed * 37.0;
        let row = floor(fall);
        let keep = air_hash(vec3<f32>(column, row, f32(i) + 21.0));
        if (keep > 0.30 + 0.42 * amount) {
            continue;
        }
        let u = (fract(across / wide) - 0.5 - 0.30 * (air_hash(vec3<f32>(column, row, 9.0)) - 0.5)) * wide;
        let v = fract(fall);
        let pixel = d / pf(18u) / f32(SCALE);  // um ponto da tela, nesta distancia
        let thick = max(0.34, pixel * 0.75);
        let body = exp(-u * u / (thick * thick)) * smoothstep(0.0, 0.10, v) * smoothstep(0.42, 0.12, v);
        glow = glow + body * min(1.0, 0.34 / pixel) * (0.50 - 0.045 * f32(i));
    }
    let light = clamp(glow * amount, 0.0, 0.62);
    return mix(c, c * 0.45 + vec3<f32>(0.52, 0.56, 0.62), light);
}

// ---- grama 3D (prm 27 = quanto, 0 a 1). Cada folha nasce numa casa de um quadriculado do mundo, so onde o chao do mapa e verde,
// e olha para a camera. O raio do ponto da tela percorre as casas da frente para tras ate bater numa folha.
fn is_green(c: vec3<f32>) -> f32 { return smoothstep(1.03, 1.16, c.y / max(c.x, 0.02)) * smoothstep(1.06, 1.22, c.y / max(c.z, 0.02)) * smoothstep(0.05, 0.10, c.y); }
var<private> after: bool = false;  // na segunda passada a distancia do chao e a guardada, sem os personagens
fn turf_place(gid: vec2<u32>) -> vec3<f32> {
    if (!after) { return air_place(gid); }
    return air_eye() + air_way(gid) * bitcast<f32>(scratch[air_deep() + gid.y * prm(3u) * SCALE + gid.x]);
}
// ---- folhas das arvores e moitas: o jogo tem uma foto chapada da copa. Aqui cada pedaco dela ganha folhas soltas, com frente e
// fundo, luz atravessando contra o sol e tremor de vento. As folhas moram no plano do proprio galho, entao nao escorregam
fn leaf_layer(q: vec2<f32>, seed0: f32, t: f32, gust: f32) -> vec2<f32> {  // x = luz da folha (0 = nenhuma), y = sorteio
    var best = vec2<f32>(0.0);
    var top = -1.0;
    let home = floor(q);
    for (var i = 0; i < 9; i = i + 1) {
        let c = home + vec2<f32>(f32(i % 3) - 1.0, f32(i / 3) - 1.0);
        let r = air_hash(vec3<f32>(c, seed0));
        let r2 = fract(r * 57.31);
        let r3 = fract(r * 913.7);
        let angle = r * 6.2832 + sin(t * (2.4 + 2.0 * r2) + r3 * 20.0) * (0.10 + 0.40 * gust);
        let d = q - c - vec2<f32>(0.2 + 0.6 * r2, 0.2 + 0.6 * r3);
        let along = dot(d, vec2<f32>(cos(angle), sin(angle)));
        let across = abs(dot(d, vec2<f32>(-sin(angle), cos(angle))));
        let half = 0.30 * (1.0 - pow(along / 0.62, 2.0));  // ponta dos dois lados
        if (abs(along) < 0.62 && across < half && r3 > top) {
            top = r3;
            let rib = smoothstep(0.0, 0.05, across);
            best = vec2<f32>(mix(0.72, 1.0, rib) * (0.72 + 0.5 * r2) * mix(0.86, 1.10, (along + 0.62) / 1.24), r2);
        }
    }
    return best;
}
fn air_foliage(c: vec3<f32>, gid: vec2<u32>, far: f32) -> vec3<f32> {
    let here = air_eye() + air_way(gid) * far;
    let reach = SCALE * 3u;  // longe o bastante para a profundidade nao tremer
    let right = select(gid.x + reach, gid.x - reach, gid.x + reach >= prm(3u) * SCALE);
    let below = select(gid.y + reach, gid.y - reach, gid.y + reach >= prm(4u) * SCALE);
    let a = air_place(vec2<u32>(right, gid.y)) - here;
    let b = air_place(vec2<u32>(gid.x, below)) - here;
    let n = cross(a, b);
    let big = max(length(n), 0.0001);
    let up = abs(n.z) / big;
    let green = is_green(c) * smoothstep(1.14, 1.30, c.y / max(c.x, 0.02));  // musgo e capim seco puxam para o amarelo: ficam como estao
    let stand = green * (1.0 - smoothstep(0.62, 0.86, up)) * (1.0 - smoothstep(3200.0, 5200.0, far));  // chao fica com a grama
    if (stand < 0.02 || length(a) > far * 0.12 || length(b) > far * 0.12) { return c; }
    let t = pf(17u);
    let face = round(atan2(n.x, -n.y) / 0.3927) * 0.3927;  // em 16 direcoes, para nao oscilar de um ponto para o outro
    let side = vec2<f32>(cos(face), sin(face));
    let plane = vec2<f32>(dot(here.xy, side), here.z);
    let gust = air_noise2(here.xy / 420.0 - AIR_WIND * t * 0.8);
    let lod = exp2(max(floor(log2(max(far, 1.0) / 700.0)), 0.0));
    let size = 11.0 * lod;
    let drift = vec2<f32>(sin(t * 1.9 + here.z * 0.02 + here.x * 0.01), cos(t * 1.5 + here.x * 0.02)) * (0.6 + 2.6 * gust) / size;
    let front = leaf_layer(plane / size + drift, 3.0, t, gust);
    let deep = leaf_layer(plane / size * 1.27 + 17.0 + drift * 0.5, 8.0, t, gust * 0.6);
    let light = max(dot(c, vec3<f32>(0.30, 0.55, 0.15)), 0.02);
    // o buraco entre as folhas e fundo e escuro; a cor de cada folha varia um pouco em volta da cor da copa
    var o = c * 0.60;
    if (deep.x > 0.0) { o = c * (0.52 + 0.36 * deep.x); }
    if (front.x > 0.0) {
        let tint = mix(vec3<f32>(0.92, 1.02, 0.86), vec3<f32>(1.16, 1.08, 0.80), front.y);
        o = c * tint * (0.62 + 0.62 * front.x);
        let toward = max(dot(normalize(air_way(gid)), pv(32u)), 0.0);
        o = o + vec3<f32>(0.70, 0.86, 0.22) * light * (0.10 + 0.55 * pow(toward, 4.0)) * front.x * (1.0 - pf(35u));  // sol atravessando
        o = o + vec3<f32>(0.55, 0.62, 0.70) * smoothstep(0.93, 1.06, front.x) * 0.16 * pf(39u);                   // molhada
    }
    return mix(c, clamp(o, vec3<f32>(0.0), vec3<f32>(1.0)), stand * 0.85);
}
struct Blade { color: vec3<f32>, far: f32, hit: bool, dim: f32 }
fn air_grass(gid: vec2<u32>, far: f32, ground: vec3<f32>) -> Blade {
    var o: Blade;
    o.hit = false;
    o.dim = 1.0;
    o.far = far;
    o.color = ground;
    let size = vec2<f32>(f32(prm(3u)), f32(prm(4u)));
    let p = (vec2<f32>(gid) + 0.5) / f32(SCALE);
    let eye = air_eye();
    let way = air_way(gid);
    let speed = max(length(way.xy), 0.05);
    let line = way.xy / speed;
    let side = vec2<f32>(-line.y, line.x);
    let t = pf(17u);
    // o chao que fica debaixo do raio aparece na tela na linha que vai deste ponto ate o ponto de fuga do "para baixo"
    let fall = select(-pf(30u), -0.0005, abs(pf(30u)) < 0.0005);
    let sink = 224.0 - pf(19u) * pf(26u) / fall - p.y;
    let slant = clamp((256.0 - p.x) / select(sink, 100000.0, abs(sink) < 1.0), -1.5, 1.5);
    let own = select(0.0, is_green(rain_color(i32(gid.x), i32(gid.y))), turf_place(gid).z > pf(12u));
    let own_far = dot(turf_place(gid) - eye, pv(28u));
    let grown = pf(27u);
    var best = 1.0e9;
    var tip = 0.0;
    var pick = 0.0;
    var tone = ground;
    var patchy = 0.0;
    var q = 0.0;             // quanto ja desceu na tela
    var last = vec3<f32>(0.0);
    var have = false;
    for (var i = 0; i < 26; i = i + 1) {
        let at = vec2<f32>(p.x + slant * q, p.y + q);
        if (at.x < 0.0 || at.x >= size.x || at.y >= size.y) { break; }
        let id = vec2<u32>(at * f32(SCALE));
        let g = turf_place(id);
        let w = dot(g - eye, pv(28u));
        let high = eye.z - g.z;
        if (w > 6500.0 || w < 25.0 || high < 8.0) {
            q = q + 1.0 + q * 0.12;
            have = false;
            continue;
        }
        // tamanho da casa: dobra com a distancia, para as folhas nunca ficarem menores que um ponto
        // a troca de tamanho nao cai numa linha reta: cada pedaco do chao troca num lugar
        let lod = exp2(max(floor(log2(max(w, 1.0) / 520.0) + 0.9 * (air_hash(vec3<f32>(floor(g.xy / 34.0), 3.0)) - 0.5)), 0.0));
        let cell = 5.0 * lod;
        let top = 38.0 * grown * (1.0 - smoothstep(3300.0, 6200.0, w));
        let reach = dot(g.xy - eye.xy, line) / speed;
        let height = eye.z + way.z * reach - g.z;
        if (height > top && i > 0 && reach < own_far * 0.98) { break; }  // daqui para baixo o raio ja passa por cima de tudo
        let color = rain_color(i32(id.x), i32(id.y));
        let green = select(0.0, is_green(color), g.z > pf(12u));  // abaixo desta altura e folha de vitoria-regia na agua
        var from_here = last;
        if (!have) { from_here = g; }
        let gap = g.xy - from_here.xy;
        let span = length(gap);
        let steep = abs(g.z - from_here.z) > span * 0.62 + 1.0;  // barranco e parede: sem folhas em pe
        let parts = clamp(i32(ceil(span / (cell * 0.7))), 1, select(4, 2, w > 1100.0));
        if (green > 0.05 && top > 1.0 && !steep && span < cell * 12.0) {
            for (var k = 1; k <= parts; k = k + 1) {
                let spot = mix(from_here, g, f32(k) / f32(parts));
                // grade girada, para nao formar fileiras com o cenario
                let turned = vec2<f32>(spot.x * 0.8253 + spot.y * 0.5646, spot.y * 0.8253 - spot.x * 0.5646) / cell;
                let home = floor(turned);
                let lean_to = vec2<f32>(side.x * 0.8253 + side.y * 0.5646, side.y * 0.8253 - side.x * 0.5646);
                let miss = dot(spot.xy - eye.xy, side);
                let hop = select(vec2<f32>(sign(lean_to.x), 0.0), vec2<f32>(0.0, sign(lean_to.y)), abs(lean_to.y) > abs(lean_to.x));
                // altura e vento mudam devagar: uma conta por ponto do chao, nao por folha
                let rise = eye.z + way.z * dot(spot.xy - eye.xy, line) / speed - spot.z;
                if (rise > top * 1.30 + abs(way.z) * cell * 3.0) { continue; }
                let tuft = air_noise2(spot.xy / 64.0) * 0.65 + air_noise2(spot.xy / 19.0) * 0.35;
                let tall = top * (0.30 + 0.62 * tuft) * mix(0.45, 1.0, green);
                if (rise > tall * 1.35 + abs(way.z) * cell * 3.0) { continue; }
                let gust = air_noise2(spot.xy / 260.0 - AIR_WIND * t * 0.9);
                let push = AIR_WIND * (0.04 + 0.30 * gust * gust);
                for (var n = select(0, 2, w > 1500.0); n < 6; n = n + 1) {
                    let c = home + hop * f32(n / 2 - 1);
                    let seed = air_hash(vec3<f32>(c, f32(n & 1) * 5.0 + lod));
                    let seed2 = fract(seed * 113.7);
                    let root_t = (c + vec2<f32>(fract(seed * 17.31), fract(seed * 41.17))) * cell;
                    let root = vec2<f32>(root_t.x * 0.8253 - root_t.y * 0.5646, root_t.y * 0.8253 + root_t.x * 0.5646);
                    let rel = root - eye.xy;
                    let when = dot(rel, line) / speed;
                    if (when >= best || when > far || when < 20.0) { continue; }
                    let long = tall * (0.55 + 0.45 * seed2) * select(1.0, 1.35, seed > 0.955);
                    let up = (eye.z + way.z * when - spot.z) / long;
                    if (up <= 0.0 || up >= 1.0 || green < 0.15 + 0.5 * fract(seed * 7.7)) { continue; }
                    // vento em ondas largas; cada folha cai um pouco para um lado, mais na ponta
                    let bend = push + (vec2<f32>(fract(seed * 57.3), fract(seed * 91.9)) - 0.5) * 0.62
                             + vec2<f32>(sin(t * 2.6 + seed * 40.0), cos(t * 2.2 + seed * 31.0)) * 0.025;
                    let off = dot(rel, side) + dot(bend, side) * long * up * up;
                    let wide = 0.62 * lod * (1.0 - up * up * 0.92) * (0.75 + 0.5 * seed2);
                    if (abs(off) < wide) {
                        best = when;
                        tip = up;
                        pick = seed;
                        tone = color;
                        patchy = tuft;
                    }
                }
            }
        }
        last = g;
        have = true;
        // desce meia casa por vez, medida no chao
        q = q + clamp(cell * 0.9 * pf(19u) * high / (w * w), 1.0 / f32(SCALE), 7.0) * (1.0 + 0.04 * f32(i));
    }
    if (best > 1.0e8) {
        if (own > 0.0 && own_far < 2000.0) {  // entre as folhas: terra na sombra
            o.dim = mix(1.0, 0.60, own * grown * (1.0 - smoothstep(700.0, 2000.0, own_far)));
            o.color = ground * o.dim;
        }
        return o;
    }
    // cor: a do proprio chao, com raiz escura, ponta clara, folhas mais secas aqui e ali
    let light = max(dot(tone, vec3<f32>(0.30, 0.55, 0.15)), 0.10);
    var c = mix(tone, vec3<f32>(0.78, 1.05, 0.46) * light, 0.38);
    c = mix(c, vec3<f32>(1.28, 1.12, 0.62) * light, smoothstep(0.80, 1.0, fract(pick * 29.0)) * 0.75);
    c = mix(c, vec3<f32>(0.62, 1.02, 0.56) * light, 0.30 * patchy);
    let toward = max(dot(normalize(way), pv(32u)), 0.0);  // contra o sol a folha acende
    let shine = pow(tip, 1.4) * (0.10 + 0.55 * pow(toward, 3.0)) * (1.0 - pf(35u));
    // de longe as folhas se juntam: sem raiz preta, que virava pontinho
    let blur = smoothstep(700.0, 2300.0, best);
    c = c * mix(mix(0.36, 0.94, blur), mix(1.22, 1.06, blur), smoothstep(0.0, 0.85, tip)) * (0.78 + 0.44 * fract(pick * 13.0));
    c = c + vec3<f32>(0.60, 0.62, 0.22) * light * shine;
    o.color = clamp(c, vec3<f32>(0.0), vec3<f32>(1.0));
    o.far = best;
    o.hit = true;
    return o;
}

@compute @workgroup_size(8, 8)
fn air_sun(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(3u) / 2u;
    if (gid.x >= w || gid.y >= prm(4u) / 2u) {
        return;
    }
    // quanto do caminho deste ponto ate o sol e ceu aberto: casas e arvores fazem sombra nos raios
    let here = vec2<f32>(gid.xy) * 2.0 + 1.0;
    let sun = vec2<f32>(pf(14u), pf(15u));
    let step = (sun - here) / 40.0;
    let turn = fract(52.9829189 * fract(dot(vec2<f32>(gid.xy), vec2<f32>(0.06711056, 0.00583715))));
    var open = 0.0;
    var total = 0.0;
    for (var i = 0; i < 40; i = i + 1) {
        let q = vec2<i32>(here + step * (f32(i) + turn));
        let weight = 0.35 + f32(i) / 40.0;
        total = total + weight;
        if (q.x < 0 || q.y < 0 || q.x >= i32(prm(3u)) || q.y >= i32(prm(4u))) {
            open = open + weight * 0.6;
            continue;
        }
        let z = f32(read_sample(prm(6u), prm(5u), prm(1u), u32(q.x), u32(q.y), 0u));
        open = open + weight * max(air_sky(z), 0.5 * smoothstep(3500.0, 16000.0, air_far(z)));  // o que esta longe, na nevoa, deixa passar um pouco
    }
    scratch[air_rays() + gid.y * w + gid.x] = bitcast<u32>(open / total);
}

fn air_ray(p: vec2<f32>) -> f32 {
    let w = i32(prm(3u) / 2u);
    let h = i32(prm(4u) / 2u);
    let at = p * 0.5 - 0.5;
    let o = floor(at);
    let f = at - o;
    var sum = 0.0;
    var total = 0.0;
    for (var j = -1; j <= 2; j = j + 1) {  // 4 x 4: apaga o granulado dos passos
        for (var i = -1; i <= 2; i = i + 1) {
            let q = vec2<i32>(clamp(i32(o.x) + i, 0, w - 1), clamp(i32(o.y) + j, 0, h - 1));
            let d = vec2<f32>(f32(i), f32(j)) - f;
            let weight = exp(-dot(d, d) * 0.7);
            sum = sum + bitcast<f32>(scratch[air_rays() + u32(q.y * w + q.x)]) * weight;
            total = total + weight;
        }
    }
    return sum / total;
}

// Em 3x ou mais as folhas sao calculadas uma linha sim, uma nao (elas ficam em pe: a de baixo e igual), e a outra linha copia.
// So metade do grupo trabalha, entao a placa faz mesmo metade da conta
var<workgroup> sod: array<vec4<f32>, 32>;   // cor e distancia
var<workgroup> sod_ground: array<vec2<f32>, 32>;  // distancia do chao, e quanto ele escurece; negativo: tem folha
fn sod_far(g: vec2<u32>) -> f32 {
    let z = f32(read_sample(prm(6u), prm(5u), prm(1u), g.x / SCALE, g.y / SCALE, (g.y % SCALE) * SCALE + g.x % SCALE));
    let way = air_way(g);
    return mix(air_far(z), air_far(z) * (1.0 - smoothstep(0.05, 0.16, -normalize(way).z)), step(0.001, air_sky(z)));
}
@compute @workgroup_size(8, 8)
fn air_apply(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(local_invocation_index) lane: u32, @builtin(workgroup_id) group: vec3<u32>, @builtin(local_invocation_id) local: vec3<u32>) {
    let shared_rows = SCALE >= 3u && pf(27u) > 0.0;
    if (shared_rows) {
        if (lane < 32u) {
            let g = group.xy * 8u + vec2<u32>(lane % 8u, (lane / 8u) * 2u);
            if (g.x < prm(3u) * SCALE && g.y < prm(4u) * SCALE) {
                let raw = load_at(locate(prm(2u), prm(0u), prm(1u), g.x / SCALE, g.y / SCALE), (g.y % SCALE) * SCALE + g.x % SCALE);
                let own = sod_far(g);
                let blade = air_grass(g, own, vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0);
                sod[lane] = vec4<f32>(blade.color, blade.far);
                sod_ground[lane] = vec2<f32>(own, select(blade.dim, -1.0, blade.hit));
            }
        }
        workgroupBarrier();
    }
    if (gid.x >= prm(3u) * SCALE || gid.y >= prm(4u) * SCALE) {
        return;
    }
    let x = gid.x / SCALE;
    let y = gid.y / SCALE;
    let k = (gid.y % SCALE) * SCALE + gid.x % SCALE;
    let l = locate(prm(2u), prm(0u), prm(1u), x, y);
    let raw = load_at(l, k);
    var c = vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0;
    let z = f32(read_sample(prm(6u), prm(5u), prm(1u), x, y, k));
    var far = air_far(z);
    var sky = air_sky(z);
    let p = (vec2<f32>(gid.xy) + 0.5) / f32(SCALE);
    let ray = normalize(pv(28u) + pv(20u) * ((p.x - 256.0) / pf(18u)) + pv(24u) * ((p.y - 224.0) / pf(19u)));
    if (sky > 0.0) {  // "ceu" bem abaixo do horizonte e reflexo em poca ou agua; perto do horizonte passa aos poucos
        let real = 1.0 - smoothstep(0.05, 0.16, -ray.z);
        sky = sky * real;
        far = far * real;
    }
    if (pf(27u) > 0.0) {
        var blade: Blade;
        let from_row = (local.y / 2u) * 8u + local.x;
        let twin = sod_ground[from_row];
        if (shared_rows && ((local.y & 1u) == 0u || abs(twin.x - far) < 6.0 + 0.10 * far)) {
            blade.hit = twin.y < 0.0;
            blade.color = select(c * twin.y, sod[from_row].xyz, blade.hit);
            blade.far = sod[from_row].w;
        } else {
            blade = air_grass(gid.xy, far, c);
        }
        c = blade.color;
        if (blade.hit) {
            far = blade.far;
            sky = 0.0;
        } else if (sky <= 0.0 && far > 60.0 && far < 5200.0) {
            c = air_foliage(c, gid.xy, far);
        }
    }
    if (pf(58u) > -1.0e8) {
        let down = air_way(gid.xy);
        if (down.z < -0.004) { far = min(far, max((pf(58u) - air_eye().z) / down.z, 60.0)); }
    }
    let storm = pf(11u);
    if (storm > 0.0 && far < 6000.0 && far > 60.0 && c.x > c.z + 0.06) {  // chao de areia
        let here = air_eye() + air_way(gid.xy) * far;
        let level = smoothstep(0.62, 0.88, air_flat(gid.xy, here));
        if (level > 0.0) {
            var sand = c * mix(1.0, air_sand(here.xy, far), level);
            // lencol de areia correndo rente ao chao
            let along = dot(here.xy, AIR_WIND);
            let across = dot(here.xy, vec2<f32>(-AIR_WIND.y, AIR_WIND.x));
            let run = air_noise2(vec2<f32>(along / 210.0 - pf(17u) * 2.6, across / 26.0 + air_noise2(here.xy / 300.0) * 3.0)) * air_noise2(vec2<f32>(along / 520.0 - pf(17u) * 1.1, across / 170.0));
            sand = mix(sand, vec3<f32>(0.93, 0.80, 0.60), clamp(smoothstep(0.26, 0.62, run) * 0.50 * storm * level, 0.0, 0.6));
            c = sand;
        }
    }
    let rain = pf(23u);
    let cloud = pf(35u);
    let damp = pf(39u);
    let flash = pf(43u);
    let surface = water_far(air_way(gid.xy), air_far(z));
    if (surface > 0.0) {
        c = water_face(c, gid.xy, surface, min(air_far(z), 60000.0));
        far = surface;
        sky = 0.0;
    } else if (damp > 0.0 && sky < 1.0 && far > 60.0) {
        c = mix(rain_wet(c, gid.xy, far, damp), c, sky);
    }
    if (cloud > 0.0 && sky > 0.0) {
        // as nuvens entram aos pedacos, vindas com o vento, ate fechar tudo
        let drift = ray.xy / max(ray.z + 0.16, 0.06) * 0.9 + AIR_WIND * pf(17u) * 0.03;
        let patch_noise = air_noise2(drift) * 0.65 + air_noise2(drift * 2.7 + 5.0) * 0.35;
        let cover = smoothstep(1.02 - 1.25 * cloud, 1.32 - 1.25 * cloud, patch_noise + 0.16);
        c = mix(c, rain_sky(ray, pf(17u)) * smoothstep(0.0, 0.07, max(c.x, max(c.y, c.z))) * mix(1.15, 1.0, rain), sky * cover * 0.90);
        if (flash > 0.0) {  // o raio, no lado em que caiu
            let turn = atan2(ray.y, ray.x) - atan2(pf(33u), pf(32u));
            let seed = floor(pf(32u) * 91.0);
            let zig = (air_noise2(vec2<f32>(ray.z * 13.0, seed)) - 0.5) * 0.20 + (air_noise2(vec2<f32>(ray.z * 47.0, seed + 9.0)) - 0.5) * 0.055;
            let arm = (air_noise2(vec2<f32>(ray.z * 17.0, seed + 31.0)) - 0.5) * 0.16 + (0.34 - ray.z) * 0.55;
            let core = exp(-pow((turn - zig) / 0.0032, 2.0)) + 0.55 * step(ray.z, 0.34) * exp(-pow((turn - zig - arm) / 0.0022, 2.0)) * smoothstep(0.05, 0.20, ray.z);
            let halo = exp(-abs(turn - zig) * 16.0) * 0.38 + 0.20;
            c = c + (vec3<f32>(0.90, 0.94, 1.0) * core + vec3<f32>(0.50, 0.56, 0.78) * halo) * flash * sky * smoothstep(0.75, 0.55, ray.z);
        }
    }
    c = clamp(c * (1.0 + 0.75 * flash * (1.0 - sky)), vec3<f32>(0.0), vec3<f32>(1.0));
    let toward = max(dot(ray, pv(32u)), 0.0) * (1.0 - cloud) * (1.0 - cloud);
    let power = pf(13u);
    let mist = pv(36u);
    let sunlight = pv(40u);
    let golden = pf(31u);  // fim de tarde dourado: nevoa quente mais perto e feixes largos
    let awake = smoothstep(0.0, 0.07, max(c.x, max(c.y, c.z)));  // o jogo escureceu a tela: a nevoa e o sol escurecem junto

    // 1. luz: claros dourados, escuros levemente azulados, um pouco mais de contraste
    let grey = dot(c, vec3<f32>(0.30, 0.55, 0.15));
    var lit = c * mix(pv(44u), pv(48u), smoothstep(0.10, 0.58, grey));
    lit = mix(vec3<f32>(dot(lit, vec3<f32>(0.30, 0.55, 0.15))), lit, 0.95);
    lit = mix(lit, lit * lit * (3.0 - 2.0 * lit), pf(47u));
    // 2. ceu: dourado perto do horizonte e do sol, violeta no alto
    let height = clamp(ray.z * 2.2 + 0.05, 0.0, 1.0);
    var dusk = mix(mist * 1.05, pv(52u), pow(height, 0.6));
    dusk = mix(dusk * mix(1.0, 0.86, pow(toward, 3.0)), sunlight, pow(toward, 60.0) * 0.55);
    lit = mix(lit, mix(dusk, lit, 0.35 + 0.16 * height), sky * pf(51u) * awake);
    // 3. nevoa: cresce com a distancia e para o lado do sol
    let depth = 1.0 - exp(-max(far - mix(3200.0, 1100.0, golden), 0.0) / (mix(30000.0, 11000.0, golden) - mix(9000.0, 5500.0, golden) * pow(toward, 4.0)));
    let glow = mix(mist * mix(1.0, 0.84, pow(toward, 3.0)), sunlight, pow(toward, 50.0) * 0.45);
    lit = mix(lit, glow, pf(55u) * awake * depth * (1.0 - sky) * mix(0.36 + 0.12 * toward, 0.62 + 0.20 * toward, golden));
    c = mix(c, lit, power);
    // 4. sol e raios
    let front = pf(16u);
    if (front > 0.0) {
        let open = air_ray(p);
        let d = (p - vec2<f32>(pf(14u), pf(15u))) / pf(19u) * vec2<f32>(pf(19u) / pf(18u), 1.0);
        let r = length(d);
        let a = atan2(d.y, d.x);
        // leque de raios de larguras diferentes, girando muito devagar
        let t = pf(17u) * 0.03;
        let fan = pow(0.5 + 0.5 * sin(a * 9.0 + t + sin(a * 4.0) * 1.3), 3.0) * 0.55 + pow(0.5 + 0.5 * sin(a * 17.0 - t * 1.7 + sin(a * 5.0)), 6.0) * 0.45;
        let beam = smoothstep(0.10, 0.80, open);
        var add = sunlight * beam * front * (0.20 * exp(-r * 3.4) + 0.42 * fan * exp(-r * 1.6));
        // feixes largos entre as sombras do cenario, como na nevoa do fim da tarde
        add = add + sunlight * golden * front * pow(open, 1.5) * (0.42 + 0.30 * fan) * exp(-r * 0.75) * smoothstep(250.0, 4000.0, far);
        c = c * (1.0 - 0.22 * golden * front * (1.0 - smoothstep(0.05, 0.55, open)) * exp(-r * 0.9) * smoothstep(400.0, 4000.0, far));
        add = add + vec3<f32>(1.0, 0.93, 0.74) * front * max(sky, 0.55 * smoothstep(3500.0, 16000.0, far)) * (0.90 * smoothstep(0.052, 0.034, r) + 0.45 * exp(-r * 10.0));
        c = 1.0 - (1.0 - c) * (1.0 - clamp(add * power * awake, vec3<f32>(0.0), vec3<f32>(1.0)));
    }
    if (rain > 0.0) {
        // cortinas de chuva ao longe e os pingos perto
        let veil = air_noise2(vec2<f32>(atan2(ray.y, ray.x) * 7.0 + pf(17u) * 0.05, pf(17u) * 0.35));
        let thick = (1.0 - exp(-max(far - 500.0, 0.0) / (9500.0 - 3000.0 * veil))) * (1.0 - sky) * mix(0.62, 1.0, pf(55u));
        c = mix(c, vec3<f32>(0.50, 0.54, 0.59) * awake, thick * 0.62 * rain);
        c = mix(c, rain_drops(c, gid.xy, far, rain), awake);
    }
    // 5. tempestade de areia: camadas de poeira que passam com o vento, mais densas perto do chao
    if (storm > 0.0) {
        let eye = air_eye();
        let way = air_way(gid.xy);
        let t = pf(17u);
        let low = eye.z - 245.0;
        var clear = 1.0;
        var glow = 0.0;
        var marks = array<f32, 5>(230.0, 520.0, 1050.0, 2100.0, 4300.0);
        for (var i = 0; i < 5; i = i + 1) {
            let d = marks[i];
            let at = eye + way * d;
            let size = 190.0 + d * 0.34;
            let carry = vec3<f32>(AIR_WIND * t * (430.0 + 40.0 * f32(i)), t * 16.0);
            let q = (at - carry) / vec3<f32>(size, size, size * 0.55) + f32(i) * 17.3;
            let n = air_noise3(q) * 0.62 + air_noise3(q * 2.3 + 5.0) * 0.27 + air_noise3(q * 5.1 + 11.0) * 0.11;
            let thick = smoothstep(0.44, 0.70, n) * exp(-max(at.z - low, 0.0) / (330.0 + d * 0.22)) * smoothstep(0.80, 1.05, far / d);
            clear = clear * (1.0 - 0.46 * thick * min(storm, 1.0));
            glow = max(glow, thick);
        }
        let haze = 1.0 - exp(-max(far - 500.0, 0.0) / 9000.0);
        clear = clear * (1.0 - 0.30 * haze * storm * (1.0 - 0.45 * sky));
        let dust = mix(vec3<f32>(0.70, 0.54, 0.36), vec3<f32>(0.95, 0.82, 0.60), 0.30 + 0.30 * glow + 0.40 * pow(toward, 6.0));
        c = mix(dust, c, mix(1.0, clear, awake));
    }
    store(l, k, fx_pack(c) | (raw & 0xFF000000u));
}

// Um grupo de 8 x 8 pontos por item da lista: {particula, x | y << 16}. Particula: centro (2), inversa dos eixos (4), distancia,
// cor RGBA, forma (0 folha, 1 grao, 2 fio de vento)
@compute @workgroup_size(8, 8)
fn air_leaf(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>) {
    let item = wid.y * 32768u + wid.x;
    if (item >= prm(9u)) {
        return;
    }
    let part = data[prm(8u) + item * 2u];
    let corner = data[prm(8u) + item * 2u + 1u];
    let gx = (corner & 0xFFFFu) * 8u + lid.x;
    let gy = (corner >> 16u) * 8u + lid.y;
    if (gx >= prm(3u) * SCALE || gy >= prm(4u) * SCALE) {
        return;
    }
    let d = vec2<f32>(f32(gx), f32(gy)) + 0.5 - vec2<f32>(fat(part), fat(part + 1u));
    let u = d.x * fat(part + 2u) + d.y * fat(part + 3u);
    let v = d.x * fat(part + 4u) + d.y * fat(part + 5u);
    if (abs(u) > 1.0 || abs(v) > 1.0) {
        return;
    }
    let shape = data[part + 8u];
    let color = unpack4x8unorm(data[part + 7u]);
    var tint = color.xyz;
    var alpha = color.w;
    if (shape == 0u) {  // folha: pontas nos dois lados, nervura no meio
        let edge = (1.0 - u * u) * (1.0 + 0.35 * u) - abs(v);
        alpha = alpha * smoothstep(0.0, 0.16, edge);
        tint = tint * (0.84 + 0.30 * smoothstep(-0.4, 0.4, v)) * (1.0 - 0.28 * smoothstep(0.10, 0.02, abs(v)));
    } else if (shape == 1u) {
        alpha = alpha * smoothstep(1.0, 0.1, length(vec2<f32>(u, v)));
    } else {
        alpha = alpha * (1.0 - v * v) * (1.0 - v * v);
    }
    if (alpha <= 0.004) {
        return;
    }
    let x = gx / SCALE;
    let y = gy / SCALE;
    let k = (gy % SCALE) * SCALE + gx % SCALE;
    let far = air_far(f32(read_sample(prm(6u), prm(5u), prm(1u), x, y, k)));
    alpha = alpha * smoothstep(-6.0, 14.0, far - fat(part + 6u));
    let l = locate(prm(2u), prm(0u), prm(1u), x, y);
    let raw = load_at(l, k);
    let c = vec3<f32>(f32(raw & 0xFFu), f32((raw >> 8u) & 0xFFu), f32((raw >> 16u) & 0xFFu)) / 255.0;
    store(l, k, fx_pack(mix(c, tint, alpha)) | (raw & 0xFF000000u));
}

// [Projeto Amaterasu] Trabalho a toa, para a placa nao dormir enquanto o jogo carrega. O resultado nunca e gravado
@compute @workgroup_size(64)
fn warm(@builtin(global_invocation_id) gid: vec3<u32>) {
    var v = vec4<f32>(vec3<f32>(gid) * 0.001, 1.0);
    for (var i = 0u; i < 256u; i = i + 1u) {
        v = fract(v.yzwx * 1.618 + v * v.wxyz + 0.137);
    }
    if (v.x + v.y + v.z + v.w > 1000.0) {
        scratch[0] = bitcast<u32>(v.x);
    }
}
