// [Projeto N] Pecas do menu F1 (cartoes, linhas de opcao, chaves, botoes, icones). Desenhadas com o Dear ImGui.
#pragma once

#include "../third_party/imgui/imgui.h"

namespace pn_ui {

extern ImFont *font, *bold;
extern float scale;  // 1 = 720 linhas

inline constexpr ImU32 kAccent = IM_COL32(255, 138, 38, 255), kAccentDim = IM_COL32(214, 100, 18, 255), kText = IM_COL32(238, 240, 245, 255), kDim = IM_COL32(152, 158, 173, 255),
                       kCard = IM_COL32(27, 30, 40, 255), kLine = IM_COL32(50, 55, 70, 255), kBack = IM_COL32(15, 17, 24, 250), kSide = IM_COL32(20, 22, 31, 255),
                       kBlue = IM_COL32(86, 156, 255, 255), kGreen = IM_COL32(84, 200, 132, 255);

enum class Icon { home, scroll, picture, screen, sound, pad, save, info, play, folder };
void icon(ImDrawList *d, Icon i, ImVec2 center, float radius, ImU32 color);

void base_style();                      // cores e cantos, na escala 1
void apply_style(float scale);
void text(const char *s, float size, ImU32 color, bool strong = false);  // tamanho em pontos na escala 1; quebra linha
void page_title(const char *title, const char *subtitle);
void begin_card(const char *id, const char *title = nullptr, float width = 0.0f, float height = 0.0f);
void end_card();
void note(const char *s);
void chip(const char *s, ImU32 color);
enum class Kind { normal, primary, quiet };
bool button(const char *label, Kind kind = Kind::normal, ImVec2 size = ImVec2(0, 0));
bool toggle(const char *id, bool *v);
bool segments(const char *id, int *v, const char *const *names, int count);  // escolha entre poucas opcoes, lado a lado

// Uma linha: nome e explicacao a esquerda, o controle a direita.   { Row r("Volume", "..."); ImGui::SliderInt(...); }
struct Row {
    explicit Row(const char *label, const char *help = nullptr, float control = 0.42f);
    ~Row();
    Row(const Row &) = delete;
private:
    bool open_ = false;
};

}  // namespace pn_ui
