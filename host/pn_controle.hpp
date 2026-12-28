// [Projeto N] Controle nos menus (F1 e Montador): junta todos os controles ligados e faz o analogico esquerdo andar
// pelas opcoes como as setas. O backend do ImGui so usa o direcional para isso.
#pragma once
#include <SDL.h>

#include <algorithm>
#include <cstdlib>

#include "../third_party/imgui/imgui.h"

namespace pn_controle {

template <class F> void each(F &&f) {
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_GameController *pad = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i))) f(pad);
}
inline bool any() { bool yes = false; each([&](SDL_GameController *) { yes = true; }); return yes; }
inline float axis(SDL_GameControllerAxis a) {  // de -1 a 1, o mais inclinado entre os controles, com folga no centro
    int most = 0;
    each([&](SDL_GameController *p) { const int v = SDL_GameControllerGetAxis(p, a); if (std::abs(v) > std::abs(most)) most = v; });
    const float v = static_cast<float>(most) / 32767.0f, m = std::max(std::abs(v) - 0.22f, 0.0f) / 0.78f;
    return v < 0 ? -m : m;
}

// Chamar todo quadro antes do ImGui::NewFrame. active = o menu esta aberto e pode andar.
inline void stick_moves(bool active) {
    static bool held[4] = {};
    const ImGuiKey keys[4] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow};
    const float x = active ? axis(SDL_CONTROLLER_AXIS_LEFTX) : 0.0f, y = active ? axis(SDL_CONTROLLER_AXIS_LEFTY) : 0.0f;
    const bool sideways = std::abs(x) > std::abs(y);  // uma direcao de cada vez
    const float push[4] = {sideways ? -x : 0, sideways ? x : 0, sideways ? 0 : -y, sideways ? 0 : y};
    for (int i = 0; i < 4; ++i) {
        const bool now = push[i] > (held[i] ? 0.25f : 0.45f);
        if (now != held[i]) ImGui::GetIO().AddKeyEvent(keys[i], now);
        held[i] = now;
    }
}

// Teste sem controle de verdade: PN_CONTROLE="ms:b0 ms:a1=32767:duracao ..." (botao ou eixo do SDL)
inline void test_pad() {
    static const char *const script = std::getenv("PN_CONTROLE");
    static SDL_Joystick *joy = nullptr;
    if (!script) return;
    if (!joy) {
        const int i = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
        if (i < 0 || !(joy = SDL_JoystickOpen(i))) return;
        for (int a = 4; a < 6; ++a) SDL_JoystickSetVirtualAxis(joy, a, -32768);
    }
    const long now = static_cast<long>(SDL_GetTicks());
    for (const char *p = script; *p;) {
        char *e = nullptr;
        const long at = std::strtol(p, &e, 10);
        if (*e != ':') return;
        const char kind = e[1];
        const int id = static_cast<int>(std::strtol(e + 2, &e, 10));
        const int value = *e == '=' ? static_cast<int>(std::strtol(e + 1, &e, 10)) : 1;
        const long time = *e == ':' ? std::strtol(e + 1, &e, 10) : 120;
        const bool on = now >= at && now < at + time, over = now >= at + time && now < at + time + 100;
        if (kind == 'b' && (on || over)) SDL_JoystickSetVirtualButton(joy, id, on);
        if (kind == 'a' && (on || over)) SDL_JoystickSetVirtualAxis(joy, id, static_cast<Sint16>(on ? value : id >= 4 ? -32768 : 0));
        while (*e == ' ') ++e;
        p = e;
    }
}

}  // namespace pn_controle
