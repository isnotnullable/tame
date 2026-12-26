/* SPDX-License-Identifier: MIT */
/* The colours and sizes are White Room's (src/app/theme.cpp). */
#include "theme.h"

#include <math.h>

/* Greys with a little blue, from back to front. */
#define BACKDROP_R 19
#define BACKDROP_G 21
#define BACKDROP_B 24

#define ACCENT_R 0.22f
#define ACCENT_G 0.78f
#define ACCENT_B 0.86f

static ImVec4 grey(int r, int g, int b, float a) { return ImVec4((float)r / 255, (float)g / 255, (float)b / 255, a); }
static ImVec4 accent(float a) { return ImVec4(ACCENT_R, ACCENT_G, ACCENT_B, a); }
static ImVec4 on_accent(void) { return ImVec4(0.03f, 0.09f, 0.11f, 1); }

void theme_apply(ImGuiStyle *st) {
    ImVec4 *c = st->Colors;

    ImGui::StyleColorsDark(st);
    st->WindowRounding = 12;
    st->ChildRounding = st->PopupRounding = 10;
    st->FrameRounding = 8;
    st->ImageRounding = 8;
    st->TabRounding = 8;
    st->SelectableRounding = st->MenuItemRounding = 6;
    st->GrabRounding = 9;
    st->GrabMinSize = 18;
    st->ScrollbarSize = 12;
    st->ScrollbarRounding = 6;
    st->WindowBorderSize = st->FrameBorderSize = 0;
    st->ChildBorderSize = st->PopupBorderSize = 1;
    st->WindowPadding = ImVec2(10, 10);
    st->FramePadding = ImVec2(8, 3);
    st->ItemSpacing = ImVec2(6, 4);
    st->ItemInnerSpacing = ImVec2(7, 4);
    st->SeparatorTextBorderSize = 1;
    st->SeparatorTextPadding = ImVec2(2, 3);

    c[ImGuiCol_Text] = grey(232, 235, 239, 1);
    c[ImGuiCol_TextDisabled] = grey(139, 146, 156, 1);
    c[ImGuiCol_WindowBg] = grey(38, 41, 47, 1);
    c[ImGuiCol_ChildBg] = grey(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = grey(45, 49, 56, 1);
    c[ImGuiCol_Border] = grey(66, 72, 82, 1);
    c[ImGuiCol_FrameBg] = grey(25, 27, 31, 1);
    c[ImGuiCol_FrameBgHovered] = grey(31, 34, 39, 1);
    c[ImGuiCol_FrameBgActive] = grey(35, 39, 45, 1);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = grey(51, 56, 64, 1);
    c[ImGuiCol_MenuBarBg] = grey(BACKDROP_R, BACKDROP_G, BACKDROP_B, 1);
    c[ImGuiCol_ScrollbarBg] = grey(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = grey(74, 81, 92, 1);
    c[ImGuiCol_ScrollbarGrabHovered] = grey(92, 100, 113, 1);
    c[ImGuiCol_ScrollbarGrabActive] = grey(110, 119, 133, 1);
    c[ImGuiCol_CheckMark] = on_accent();
    c[ImGuiCol_CheckboxSelectedBg] = accent(1);
    /* A slider's value is written across its knob, so the knob stays dim. */
    c[ImGuiCol_SliderGrab] = grey(38, 121, 136, 1);
    c[ImGuiCol_SliderGrabActive] = grey(45, 140, 157, 1);
    c[ImGuiCol_Button] = grey(58, 63, 72, 1);
    c[ImGuiCol_ButtonHovered] = grey(71, 77, 88, 1);
    c[ImGuiCol_ButtonActive] = grey(38, 121, 136, 1);
    c[ImGuiCol_Header] = accent(0.24f);
    c[ImGuiCol_HeaderHovered] = accent(0.32f);
    c[ImGuiCol_HeaderActive] = accent(0.42f);
    c[ImGuiCol_Separator] = grey(62, 67, 76, 1);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = accent(1);
    c[ImGuiCol_ResizeGrip] = grey(74, 81, 92, 0.6f);
    c[ImGuiCol_ResizeGripHovered] = accent(0.6f);
    c[ImGuiCol_ResizeGripActive] = accent(1);
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = grey(48, 52, 60, 1);
    c[ImGuiCol_TabHovered] = grey(71, 77, 88, 1);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = grey(38, 121, 136, 1);
    c[ImGuiCol_TableHeaderBg] = grey(51, 56, 64, 1);
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_TableBorderLight] = grey(62, 67, 76, 1);
    c[ImGuiCol_TableRowBgAlt] = grey(255, 255, 255, 0.04f);
    c[ImGuiCol_TextSelectedBg] = accent(0.35f);
    c[ImGuiCol_TextLink] = c[ImGuiCol_NavCursor] = c[ImGuiCol_DragDropTarget] = c[ImGuiCol_PlotHistogram] = accent(1);
    c[ImGuiCol_ModalWindowDimBg] = grey(0, 0, 0, 0.5f);
}

/* The cards' own padding already follows the display scale. */
float theme_gap(void) { return floorf(ImGui::GetStyle().WindowPadding.x * 0.6f + 0.5f); }
ImU32 theme_backdrop(void) { return IM_COL32(BACKDROP_R, BACKDROP_G, BACKDROP_B, 255); }
ImU32 theme_accent(void) { return ImGui::ColorConvertFloat4ToU32(accent(1)); }

void theme_push_choice(bool on) {
    const ImGuiStyle *st = &ImGui::GetStyle();
    const ImVec4 text = on ? on_accent() : st->Colors[ImGuiCol_Text];
    const ImVec4 hover = on ? accent(1) : st->Colors[ImGuiCol_ButtonHovered];
    ImGui::PushStyleColor(ImGuiCol_Button, on ? accent(1) : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
}

void theme_pop_choice(void) { ImGui::PopStyleColor(3); }

bool theme_primary(const char *label, ImVec2 size) {
    bool hit;
    theme_push_choice(true);
    hit = ImGui::Button(label, size);
    theme_pop_choice();
    return hit;
}
