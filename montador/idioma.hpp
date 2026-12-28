#pragma once
// Idioma do programa que monta o jogo: o escolhido no menu do jogo (config.ini) ou, sem escolha, o do Windows.
#include <cstdlib>
#include <string>

#include <windows.h>

std::string read_config(const std::string &key);

inline int g_language = 0;  // 1 portugues, 2 ingles, 0 ainda nao visto
inline bool english() {
    if (!g_language) {
        const int choice = std::atoi(read_config("idioma").c_str());
        g_language = choice ? (choice == 2 ? 2 : 1) : PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_PORTUGUESE ? 2 : 1;
    }
    return g_language == 2;
}
inline const char *T(const char *pt, const char *en) { return english() ? en : pt; }
