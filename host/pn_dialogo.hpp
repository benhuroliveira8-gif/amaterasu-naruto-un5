// [Projeto N] Janelas do Windows para escolher arquivo ou pasta, numa thread propria: o jogo e o menu continuam na tela.
#pragma once

#include <SDL.h>

#include <filesystem>
#include <functional>

namespace pn_dialogo {
using Done = std::function<void(const std::filesystem::path &)>;  // vazio = cancelou; chamado na thread da janela
void file(SDL_Window *owner, const wchar_t *title, const wchar_t *filter_name, const wchar_t *filter, Done done);
void folder(SDL_Window *owner, const wchar_t *title, Done done);
bool open();   // ha uma janela dessas aberta
void poll();   // thread da janela
}
