/* SPDX-License-Identifier: MIT */
/* How the launcher looks, taken from White Room's src/app/theme.cpp: rounded
 * cards on a dark backdrop, rounded controls, and one accent colour for
 * whatever is switched on. Ordinary Dear ImGui widgets take all of this from
 * the style. The functions below are for the few things the style cannot
 * express. */
#ifndef APP_THEME_H
#define APP_THEME_H

#include "imgui.h"

/* Fill a style with our sizes, at a display scale of 1, and our colours. */
void  theme_apply(ImGuiStyle *st);

float theme_gap(void);                  /* between cards, at the current scale */
ImU32 theme_backdrop(void);             /* behind the cards */
ImU32 theme_accent(void);

/* Between push and pop, buttons look switched on, or take the look of a quiet
 * list entry when `on` is false. */
void  theme_push_choice(bool on);
void  theme_pop_choice(void);

/* The button that a window is about. */
bool  theme_primary(const char *label, ImVec2 size);

#endif
