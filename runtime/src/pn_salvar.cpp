// [Amaterasu] Salvar e carregar sem perguntas.
// "Carregar jogo" abre direto o save mais novo; o ponto de salvar do mapa grava direto no espaco em uso.
// O trabalho continua sendo do proprio jogo: a rotina que le e grava o cartao recebe ordens por uma estrutura na memoria
// (kCommand/kMessage/kKind) e aqui so respondemos no lugar das telas. Se algo foge do normal (cartao cheio, defeito,
// tres espacos ocupados por outras partidas), as telas originais assumem e a pessoa escolhe.
// As chamadas vem da entrada de duas funcoes: a das telas (eerecomp --text-hook 1E9D20:64) e a do menu que o ponto de
// salvar do mapa abre (--text-hook 7CE380:65).
#include "ps2/salvar.hpp"

#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace ps2 {
void save_hook(Cpu &c);
void save_point_hook(Cpu &c);

namespace {

std::atomic<bool> g_on{std::getenv("AMATERASU_SALVAR") != nullptr};
std::atomic<int> g_notice{0};

// trabalhador do cartao (gp - 0x1FC): 4 espacos de 16 bytes, e depois:
constexpr std::uint32_t kGp = 0x617EF0;  // registrador gp do jogo
constexpr std::uint32_t kPort = 0x40, kSlot = 0x44, kCommand = 0x48, kMessage = 0x4C, kKind = 0x50, kMode = 0x54;
// telas (primeiro argumento da funcao)
constexpr std::uint32_t kUiSlot = 4, kUiState = 8, kUiCount = 0xC, kUiPhase = 0x10, kUiFade = 0x18;
// estados nossos: o jogo nao conhece estes numeros e so espera enquanto eles estao la
enum : std::uint32_t { kLook = 0x51, kPrepare = 0x52, kLoad = 0x53, kSave = 0x54 };

bool g_manual = false;
std::uint64_t g_last = 0;
int g_tries = 0;
std::uint64_t g_point_last = 0;
std::uint32_t g_point_step = 0;
bool g_point_saved = false;

void order(std::uint32_t s, std::uint32_t command, std::uint32_t message, std::uint32_t kind) {
    st32(s + kCommand, command);
    st32(s + kMessage, message);
    st32(s + kKind, kind);
}

void look(std::uint32_t s, std::uint32_t u) {
    for (std::uint32_t i = 0; i < 4; ++i) {
        st32(s + i * 16, 0);
        st32(s + i * 16 + 4, 0);
        st32(s + i * 16 + 8, 0xFFFFFF00u);
        st32(s + i * 16 + 12, 0xFFFFFFFFu);
    }
    st32(s + kPort, 0);
    order(s, 3, 4, 0);
    st32(u + kUiState, kLook);
}

bool used(std::uint32_t s, std::uint32_t slot) { return ld8(s + slot * 16) == 1; }
// ano, mes, dia, hora, minuto, segundo num numero so, para comparar
std::uint64_t date(std::uint32_t s, std::uint32_t slot) {
    const std::uint32_t at = s + slot * 16;
    std::uint64_t v = ld16(at + 14);
    for (std::uint32_t i = 13; i >= 9; --i) v = v << 8 | ld8(at + i);
    return v;
}

int newest(std::uint32_t s) {
    int best = -1;
    for (std::uint32_t i = 0; i < 3; ++i)
        if (used(s, i) && (best < 0 || date(s, i) > date(s, static_cast<std::uint32_t>(best)))) best = static_cast<int>(i);
    return best;
}

int where_to_save(std::uint32_t s, std::uint32_t played) {
    const std::uint32_t now = ld32(s + kSlot);
    // um save com mais tempo de jogo do que a partida atual e de outra partida: nao mexe nele
    if (now < 3 && (!used(s, now) || ld32(s + now * 16 + 4) <= played)) return static_cast<int>(now);
    for (std::uint32_t i = 0; i < 3; ++i)
        if (!used(s, i)) return static_cast<int>(i);
    return -1;
}

void hand_back(std::uint32_t s, std::uint32_t u) {
    order(s, 2, 0xD, 0);
    st32(u + kUiState, 0);
    st32(u + kUiCount, 0);
    st32(u + kUiPhase, 0);
    g_manual = true;
    g_notice = static_cast<int>(salvar::Aviso::parou);
}

void done(std::uint32_t s, std::uint32_t u, salvar::Aviso notice) {
    st32(s + kMessage, 1);
    st32(s + kKind, 0);
    st32(u + kUiState, 7);  // dali o jogo fecha as janelas e segue como sempre
    g_notice = static_cast<int>(notice);
}

}

namespace salvar {
void set_enabled(bool on) { g_on = on; }
// Partida nova: o jogo continua lembrando o espaco da partida anterior; esquece, para o primeiro save nao cair em cima dela.
void tick() {
    static std::uint32_t before = 0;
    const std::uint32_t s = ld32(kGp - 0x1FC), game = ld32(kGp - 0x1F8);
    if (s < 0x100000 || s >= kRamSize - 0x60 || game < 0x100000 || game >= kRamSize - 8) return;
    const std::uint32_t played = ld32(game + 4);  // 25 por segundo
    if (g_on && played < 75 && before >= 75) st32(s + kSlot, 0xFFFFFFFFu);
    before = played;
}
Aviso take_notice() { return static_cast<Aviso>(g_notice.exchange(0)); }
}

void save_hook(Cpu &c) {
    const std::uint32_t gp = c.r[28].w[0], u = c.r[4].w[0];
    const bool loading = c.r[5].w[0] == 1;
    const std::uint32_t s = ld32(gp - 0x1FC);
    if (!s || !u) return;
    if (frame_count() > g_last + 4) g_manual = false;  // outra visita
    g_last = frame_count();
    std::uint32_t state = ld32(u + kUiState);
    const bool ours = state >= kLook && state <= kSave;
    static const bool log = std::getenv("PN_SALVAR_LOG") != nullptr;
    if (log) {
        static std::uint32_t before = 0;
        const std::uint32_t now = state << 24 | ld32(s + kCommand) << 16 | ld32(s + kMessage) << 8 | ld32(s + kKind) << 4 | ld32(u + kUiPhase);
        if (now != before)
            std::fprintf(stderr, "[salvar] quadro %llu modo %d estado %X fase %u ordem %X mensagem %X/%u espaco %d some %u de %08X\n", static_cast<unsigned long long>(frame_count()),
                         loading, state, ld32(u + kUiPhase), ld32(s + kCommand), ld32(s + kMessage), ld32(s + kKind), static_cast<int>(ld32(s + kSlot)), ld8(u + kUiFade), c.r[31].w[0]);
        before = now;
    }
    if (!ours) {
        if (!g_on || g_manual) return;
        const bool start = loading ? state == 0 : (state == 0 && ld8(u + kUiFade) == 0) || (state == 2 && ld32(u + kUiPhase) == 0);
        if (!start) return;
        st32(s + kMode, loading ? 1 : 2);
        st32(u + kUiPhase, 0);
        g_tries = 0;
        g_notice = static_cast<int>(loading ? salvar::Aviso::carregando : salvar::Aviso::salvando);
        look(s, u);
        return;
    }
    const std::uint32_t message = ld32(s + kMessage), kind = ld32(s + kKind);
    const bool answered = ld32(s + kCommand) == 1 && ((kind >= 1 && kind <= 3) || kind == 5);
    switch (state) {
    case kLook:
        if (ld32(s + kCommand) == 1 && kind == 0 && message == 1) {
            const int slot = loading ? newest(s) : where_to_save(s, ld32(ld32(gp - 0x1F8) + 4));
            if (slot < 0) return hand_back(s, u);
            st32(s + kSlot, static_cast<std::uint32_t>(slot));
            st32(u + kUiSlot, static_cast<std::uint32_t>(slot));
            order(s, loading ? 6 : used(s, static_cast<std::uint32_t>(slot)) ? 10 : 9, 4, 0);
            st32(u + kUiState, loading ? kLoad : kSave);
        } else if (answered) {
            if (++g_tries > 6) return hand_back(s, u);
            if (message == 8 || message == 9) return look(s, u);
            if (loading || (message != 0xA && message != 0xC)) return hand_back(s, u);
            if (message == 0xA) order(s, 11, 0x1C, 4);  // cartao novo: formata
            else order(s, 12, 0x20, 4);                 // cria o arquivo do jogo
            st32(u + kUiState, kPrepare);
        }
        return;
    case kPrepare:
        if (!answered) return;
        if (message == 0x1E || message == 0x22) return look(s, u);
        return hand_back(s, u);
    case kLoad:
        if (!answered) return;
        return message == 0x13 ? done(s, u, salvar::Aviso::carregou) : hand_back(s, u);
    default:
        if (!answered) return;
        return message == 0x18 ? done(s, u, salvar::Aviso::salvou) : hand_back(s, u);
    }
}

// O menu do ponto de salvar: +4 diz se ja da para viajar entre os pontos, +5 e o passo em que ele esta.
// Tocou no ponto, salvou. Se a viagem pelo mapa ja existe, o menu aparece depois de salvar; senao, volta direto ao jogo.
void save_point_hook(Cpu &c) {
    // o mesmo endereco guarda outro codigo em outras partes do jogo
    if (ld32(0x7CE380) != 0x27BDFFF0u || ld32(0x7CE388) != 0x90820005u || ld32(0x7CE38C) != 0x2C410019u) return;
    const std::uint32_t gp = c.r[28].w[0], menu = c.r[4].w[0];
    if (!g_on) return;
    constexpr std::uint8_t kChoosing = 0, kSaving = 1, kAskLeave = 3, kReopen = 9, kEnd = 0x18;
    const std::uint32_t step = ld8(menu + 5);
    const std::uint32_t screen = ld32(gp + 0x138);
    const std::uint32_t boxes = screen ? ld32(screen + 0x1F4) : 0;
    const std::uint32_t choice = boxes ? ld32(boxes + 8) : 0;
    if (!choice) return;
    // fecha a caixa de escolha como se a pessoa tivesse escolhido
    const auto close = [&] { st32(choice + 0x18, 3); st8(choice + 0x1C, 1); };
    // o menu reaberto depois de salvar (viagem) nao salva de novo; o de outra visita, sim
    if (step == kChoosing && (frame_count() > g_point_last + 8 || (g_point_step != kChoosing && g_point_step != kReopen))) g_point_saved = false;
    g_point_last = frame_count();
    g_point_step = step;
    if (step == kChoosing && !g_point_saved) {
        g_point_saved = true;
        close();
        st8(menu + 5, kSaving);
    } else if (step == kAskLeave) {  // "deseja voltar para a tela de modos?"
        const bool travel = ld8(menu + 4) == 1;
        st8(menu + 5, travel ? kReopen : kEnd);
        g_point_step = travel ? kReopen : kEnd;
    }
}

}
