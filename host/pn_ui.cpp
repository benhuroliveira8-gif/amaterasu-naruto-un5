// [Projeto N] Ver pn_ui.hpp.
#include "pn_ui.hpp"
#include "../third_party/imgui/imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pn_ui {

ImFont *font = nullptr, *bold = nullptr;
float scale = 1.0f;

namespace {
ImGuiStyle g_base;
ImVec4 rgb(ImU32 c, float a = -1.0f) { ImVec4 v = ImGui::ColorConvertU32ToFloat4(c); if (a >= 0.0f) v.w = a; return v; }
ImU32 fade(ImU32 c, float a) { return ImGui::GetColorU32(rgb(c, rgb(c).w * a)); }
}  // namespace

void focus_last() {  // SetKeyboardFocusHere nao tira o destaque de dentro de um cartao
    ImGuiContext &g = *ImGui::GetCurrentContext();
    ImGui::SetFocusID(g.LastItemData.ID, g.CurrentWindow);
    ImGui::SetNavCursorVisible(true);
}
unsigned focused() { return ImGui::GetCurrentContext()->NavId; }
void plain_navigation() { ImGui::GetCurrentContext()->ConfigNavWindowingWithGamepad = false; }

void icon(ImDrawList *d, Icon i, ImVec2 c, float r, ImU32 col) {
    const float t = std::max(1.0f, r * 0.17f);
    const auto p = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
    switch (i) {
    case Icon::home: {
        const ImVec2 roof[] = {p(-1.0f, -0.05f), p(0.0f, -0.95f), p(1.0f, -0.05f)};
        d->AddPolyline(roof, 3, col, 0, t);
        const ImVec2 wall[] = {p(-0.7f, -0.2f), p(-0.7f, 0.85f), p(0.7f, 0.85f), p(0.7f, -0.2f)};
        d->AddPolyline(wall, 4, col, 0, t);
        d->AddRectFilled(p(-0.2f, 0.25f), p(0.2f, 0.85f), col);
        break;
    }
    case Icon::scroll:  // pergaminho
        d->AddRect(p(-0.65f, -0.6f), p(0.65f, 0.6f), col, 0, 0, t);
        d->AddRectFilled(p(-0.95f, -0.95f), p(0.95f, -0.6f), col, r * 0.18f);
        d->AddRectFilled(p(-0.95f, 0.6f), p(0.95f, 0.95f), col, r * 0.18f);
        d->AddLine(p(-0.35f, -0.2f), p(0.35f, -0.2f), col, t * 0.8f);
        d->AddLine(p(-0.35f, 0.2f), p(0.35f, 0.2f), col, t * 0.8f);
        break;
    case Icon::picture: {
        d->AddRect(p(-0.95f, -0.75f), p(0.95f, 0.75f), col, r * 0.2f, 0, t);
        d->AddCircleFilled(p(-0.4f, -0.28f), r * 0.17f, col);
        const ImVec2 hill[] = {p(-0.8f, 0.55f), p(-0.15f, -0.02f), p(0.2f, 0.28f), p(0.5f, 0.0f), p(0.85f, 0.4f)};
        d->AddPolyline(hill, 5, col, 0, t);
        break;
    }
    case Icon::screen:
        d->AddRect(p(-1.0f, -0.8f), p(1.0f, 0.45f), col, r * 0.18f, 0, t);
        d->AddLine(p(0.0f, 0.45f), p(0.0f, 0.85f), col, t);
        d->AddLine(p(-0.45f, 0.85f), p(0.45f, 0.85f), col, t);
        break;
    case Icon::sound: {
        const ImVec2 box[] = {p(-0.95f, -0.3f), p(-0.5f, -0.3f), p(-0.05f, -0.75f), p(-0.05f, 0.75f), p(-0.5f, 0.3f), p(-0.95f, 0.3f)};
        d->AddPolyline(box, 6, col, ImDrawFlags_Closed, t);
        for (const float k : {0.45f, 0.85f}) { d->PathArcTo(p(0.05f, 0.0f), r * k, -0.75f, 0.75f, 12); d->PathStroke(col, 0, t); }
        break;
    }
    case Icon::pad:
        d->AddRect(p(-1.0f, -0.55f), p(1.0f, 0.6f), col, r * 0.5f, 0, t);
        d->AddLine(p(-0.7f, 0.0f), p(-0.22f, 0.0f), col, t);
        d->AddLine(p(-0.46f, -0.24f), p(-0.46f, 0.24f), col, t);
        d->AddCircleFilled(p(0.32f, 0.14f), r * 0.13f, col);
        d->AddCircleFilled(p(0.62f, -0.14f), r * 0.13f, col);
        break;
    case Icon::save:
        d->AddRect(p(-0.85f, -0.85f), p(0.85f, 0.85f), col, r * 0.15f, 0, t);
        d->AddRectFilled(p(-0.42f, -0.85f), p(0.42f, -0.3f), col);
        d->AddRect(p(-0.5f, 0.15f), p(0.5f, 0.85f), col, 0, 0, t);
        break;
    case Icon::info:
        d->AddCircle(c, r * 0.95f, col, 24, t);
        d->AddCircleFilled(p(0.0f, -0.42f), r * 0.13f, col);
        d->AddLine(p(0.0f, -0.08f), p(0.0f, 0.5f), col, t * 1.2f);
        break;
    case Icon::gauge: {
        d->PathArcTo(p(0.0f, 0.25f), r * 0.95f, 3.14159f * 0.92f, 3.14159f * 2.08f, 24);
        d->PathStroke(col, 0, t);
        d->AddLine(p(0.0f, 0.25f), p(0.5f, -0.3f), col, t * 1.2f);
        d->AddCircleFilled(p(0.0f, 0.25f), r * 0.17f, col);
        break;
    }
    case Icon::play: d->AddTriangleFilled(p(-0.55f, -0.8f), p(0.85f, 0.0f), p(-0.55f, 0.8f), col); break;
    case Icon::folder: {
        const ImVec2 f[] = {p(-0.95f, 0.75f), p(-0.95f, -0.7f), p(-0.3f, -0.7f), p(-0.05f, -0.4f), p(0.95f, -0.4f), p(0.95f, 0.75f)};
        d->AddPolyline(f, 6, col, ImDrawFlags_Closed, t);
        break;
    }
    }
}

const Theme kThemes[] = {{"Fogo", "Fire", IM_COL32(255, 138, 38, 255), IM_COL32(214, 100, 18, 255), IM_COL32(255, 158, 69, 255)},
                         {"Água", "Water", IM_COL32(74, 168, 255, 255), IM_COL32(34, 122, 208, 255), IM_COL32(118, 190, 255, 255)},
                         {"Vento", "Wind", IM_COL32(92, 211, 142, 255), IM_COL32(46, 160, 98, 255), IM_COL32(134, 227, 172, 255)},
                         {"Raio", "Lightning", IM_COL32(250, 208, 66, 255), IM_COL32(206, 160, 24, 255), IM_COL32(255, 222, 112, 255)},
                         {"Noite", "Night", IM_COL32(176, 138, 255, 255), IM_COL32(128, 90, 214, 255), IM_COL32(197, 168, 255, 255)},
                         {"Lua", "Moon", IM_COL32(214, 220, 234, 255), IM_COL32(150, 160, 182, 255), IM_COL32(236, 240, 248, 255)}};

void set_theme(int i) {
    const Theme &t = kThemes[std::clamp(i, 0, kThemeCount - 1)];
    kAccent = t.accent, kAccentDim = t.dim, kAccentHot = t.hot;
    base_style();
    apply_style(scale);
}

void base_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 14.0f; st.ChildRounding = 12.0f; st.FrameRounding = 8.0f; st.PopupRounding = 10.0f; st.GrabRounding = 8.0f;
    st.ScrollbarRounding = 8.0f; st.ScrollbarSize = 10.0f;
    st.WindowPadding = ImVec2(18, 16);
    st.FramePadding = ImVec2(12, 7);
    st.ItemSpacing = ImVec2(10, 9);
    st.CellPadding = ImVec2(4, 5);
    st.WindowBorderSize = 1.0f; st.ChildBorderSize = 1.0f; st.PopupBorderSize = 1.0f;
    st.FontSizeBase = 17.0f;
    st.DisabledAlpha = 0.45f;
    ImVec4 *c = st.Colors;
    c[ImGuiCol_Text] = rgb(kText);
    c[ImGuiCol_TextDisabled] = rgb(kDim);
    c[ImGuiCol_WindowBg] = rgb(kBack);
    c[ImGuiCol_ChildBg] = rgb(kCard);
    c[ImGuiCol_PopupBg] = ImVec4(0.105f, 0.115f, 0.155f, 0.99f);
    c[ImGuiCol_Border] = rgb(kLine);
    c[ImGuiCol_FrameBg] = ImVec4(0.165f, 0.18f, 0.235f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.21f, 0.23f, 0.30f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.25f, 0.27f, 0.35f, 1.0f);
    c[ImGuiCol_CheckMark] = rgb(kAccent);
    c[ImGuiCol_SliderGrab] = rgb(kAccent);
    c[ImGuiCol_SliderGrabActive] = rgb(kAccentHot);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.20f, 0.26f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.25f, 0.28f, 0.37f, 1.0f);
    c[ImGuiCol_ButtonActive] = rgb(kAccentDim);
    c[ImGuiCol_Header] = ImVec4(0.22f, 0.24f, 0.32f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.28f, 0.31f, 0.41f, 1.0f);
    c[ImGuiCol_HeaderActive] = rgb(kAccentDim);
    c[ImGuiCol_NavCursor] = rgb(kAccent);
    c[ImGuiCol_Separator] = rgb(kLine);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.27f, 0.30f, 0.39f, 1.0f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.155f, 0.21f, 1.0f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.14f, 0.155f, 0.21f, 1.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.025f);
    c[ImGuiCol_TableBorderLight] = ImVec4(0.18f, 0.20f, 0.26f, 1.0f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.55f);
    g_base = st;
}

void apply_style(float s) {
    scale = s;
    ImGui::GetStyle() = g_base;
    ImGui::GetStyle().ScaleAllSizes(s);
    ImGui::GetStyle().FontScaleMain = s;
}

void text(const char *s, float size, ImU32 color, bool strong) {
    ImGui::PushFont(strong && bold ? bold : font, size);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", s);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void page_title(const char *title, const char *subtitle) {
    text(title, 28.0f, kText, true);
    if (subtitle && *subtitle) { ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 5.0f * scale); text(subtitle, 15.5f, kDim); }
    ImGui::Dummy(ImVec2(0, 2.0f * scale));
}

void begin_card(const char *id, const char *title, float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale, 14.0f * scale));
    ImGui::BeginChild(id, ImVec2(width, height), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened | (height > 0.0f ? 0 : ImGuiChildFlags_AutoResizeY),
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (title) text(title, 17.0f, kAccent, true);
}
void end_card() { ImGui::EndChild(); }

void note(const char *s) { text(s, 14.5f, kDim); }

void chip(const char *s, ImU32 color) {
    ImGui::PushFont(bold ? bold : font, 12.5f);
    const ImVec2 size = ImGui::CalcTextSize(s), at = ImGui::GetCursorScreenPos(), pad(8.0f * scale, 3.0f * scale);
    ImDrawList *d = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + size.x + pad.x * 2, at.y + size.y + pad.y * 2);
    d->AddRectFilled(at, end, fade(color, 0.18f), 6.0f * scale);
    d->AddText(ImVec2(at.x + pad.x, at.y + pad.y), color, s);
    ImGui::Dummy(ImVec2(end.x - at.x, end.y - at.y));
    ImGui::PopFont();
}

bool button(const char *label, Kind kind, ImVec2 size) {
    if (kind == Kind::primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, rgb(kAccent));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kAccentHot));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kAccentDim));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.09f, 0.06f, 0.03f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(1, 1, 1, 1));
        ImGui::PushFont(bold ? bold : font, 0.0f);
    } else if (kind == Kind::quiet) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f * scale, 8.0f * scale));
    const bool r = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    if (kind == Kind::primary) { ImGui::PopFont(); ImGui::PopStyleColor(5); }
    else if (kind == Kind::quiet) ImGui::PopStyleColor();
    return r;
}

bool toggle(const char *id, bool *v) {
    const float h = 25.0f * scale, w = 46.0f * scale, r = h * 0.5f;
    const float right = ImGui::GetContentRegionAvail().x - w;
    if (right > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + right);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    if (pressed) *v = !*v;
    float *t = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(id), *v ? 1.0f : 0.0f);
    *t += std::clamp((*v ? 1.0f : 0.0f) - *t, -ImGui::GetIO().DeltaTime * 8.0f, ImGui::GetIO().DeltaTime * 8.0f);
    const ImVec4 off = ImGui::IsItemHovered() ? ImVec4(0.29f, 0.32f, 0.42f, 1) : ImVec4(0.23f, 0.25f, 0.33f, 1), on = rgb(kAccent);
    ImDrawList *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImLerp(off, on, *t)), r);
    d->AddCircleFilled(ImVec2(p.x + r + *t * (w - h), p.y + r), r - 3.0f * scale, ImGui::GetColorU32(ImVec4(1, 1, 1, 1)), 24);
    return pressed;
}

bool segments(const char *id, int *v, const char *const *names, int count) {
    ImGui::PushID(id);
    const float full = ImGui::GetContentRegionAvail().x, h = 34.0f * scale, gap = 3.0f * scale;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + full, p.y + h), ImGui::GetColorU32(ImGuiCol_FrameBg), 9.0f * scale);
    const float w = (full - gap * 2) / static_cast<float>(count);
    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushFont(nullptr, 15.0f);
    for (int i = 0; i < count; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + gap + w * static_cast<float>(i), p.y + gap));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("s", ImVec2(w, h - gap * 2), ImGuiButtonFlags_EnableNav) && *v != i) { *v = i; changed = true; }
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const bool sel = *v == i;
        if (sel || ImGui::IsItemHovered()) d->AddRectFilled(a, b, sel ? ImGui::GetColorU32(kAccent) : ImGui::GetColorU32(ImGuiCol_FrameBgActive), 7.0f * scale);
        const ImVec2 s = ImGui::CalcTextSize(names[i]);
        d->PushClipRect(a, b, true);
        d->AddText(ImVec2(std::max(a.x + 3.0f * scale, (a.x + b.x - s.x) * 0.5f), (a.y + b.y - s.y) * 0.5f), ImGui::GetColorU32(sel ? IM_COL32(24, 14, 6, 255) : kText), names[i]);
        d->PopClipRect();
        ImGui::PopID();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(full, h));
    ImGui::PopID();
    return changed;
}

Row::Row(const char *label, const char *help, float control) {
    ImGui::PushID(label);
    open_ = ImGui::BeginTable("linha", 2, ImGuiTableFlags_SizingStretchProp);
    if (!open_) return;  // fora da parte visivel: os controles de dentro tambem nao desenham
    ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch, 1.0f - control);
    ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch, control);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    if (help) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 1.0f * scale));
        text(label, 17.0f, ImGui::GetColorU32(ImGuiCol_Text));
        text(help, 14.0f, ImGui::GetColorU32(kDim));
        ImGui::PopStyleVar();
    } else {
        ImGui::AlignTextToFramePadding();
        text(label, 17.0f, ImGui::GetColorU32(ImGuiCol_Text));
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}
Row::~Row() {
    if (open_) ImGui::EndTable();
    ImGui::PopID();
}

}  // namespace pn_ui
