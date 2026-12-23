#pragma once
// Idioma do programa que monta o jogo: o escolhido no menu do jogo (config.ini) ou, sem escolha, o do Windows.
#include <cstdlib>
#include <string>

#include <windows.h>

std::string read_config(const std::string &key);

inline bool english() {
    static const bool en = [] {
        const int choice = std::atoi(read_config("idioma").c_str());
        return choice ? choice == 2 : PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_PORTUGUESE;
    }();
    return en;
}
inline const char *T(const char *pt, const char *en) { return english() ? en : pt; }
