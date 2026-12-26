/* The panels. This file is C-style C++ because Dear ImGui's interface is C++:
 * no exceptions, RTTI, STL, templates, classes, references, lambdas or auto. */
#include "launcher.h"
#include "theme.h"

#include "imgui.h"
#include "imgui_internal.h"     /* for what is under the mouse */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Page { PAGE_SERVER, PAGE_SETTINGS, PAGE_BACKUPS, PAGE_SCHEDULE, PAGE_ADVANCED, PAGE_COUNT };
enum { SHOW_POPULAR = -1, SHOW_ALL = -2 };      /* besides the groups */

static struct {
    char        message[512];       /* what the dialog says */
    bool        message_wanted;     /* open the dialog in the next frame */
    bool        show_passwords;
    int         server, page;
    int         group;
    bool        only_changed;
    char        search[64];
    bool        ask_stop, ask_remove, ask_restore;      /* open the question in the next frame */
    char        restore[64];        /* the backup it is about */
    char        restore_text[128];
    char        command[256];
    float       control_height;     /* of the card with the buttons, in the last frame */
    double      save_at;            /* when to save what was typed; 0: nothing to save */
} ui;

static const ImGuiWindowFlags CARD = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

/* How much of the window the left side takes when the log is shown. */
static const float LEFT_SHARE = 0.47f;

static float round_px(float v) { return floorf(v + 0.5f); }
static float larger(float a, float b) { return a > b ? a : b; }
static float smaller(float a, float b) { return a < b ? a : b; }

void ui_say(const char *text) {
    snprintf(ui.message, sizeof ui.message, "%s", text);
    ui.message_wanted = true;
}

static void say(const char *text) { if (text) ui_say(text); }

/* A moment after the last change, so that typing does not write files. */
static void changed(void) { ui.save_at = ImGui::GetTime() + 1.5; }

static ImU32 amber(void) { return IM_COL32(224, 168, 72, 255); }

static ImU32 state_colour(const Server *s) {
    if (s->state == SERVER_RUNNING) return console_ready(s) ? theme_accent() : amber();
    if (s->state == SERVER_MISSING) return amber();
    return ImGui::GetColorU32(ImGuiCol_TextDisabled);
}

static void tip(const char *text) { if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", text); }

static void dim_text(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

/* What the server's own title bar would tell, and a little more. */
static void vitals(const Server *s, char *out, size_t cap) {
    char fps[24], players[24];
    if (console_fps(s) >= 0) snprintf(fps, sizeof fps, "%.0f FPS", console_fps(s));
    else snprintf(fps, sizeof fps, "FPS soon");
    if (console_players(s) >= 0) snprintf(players, sizeof players, "%d player%s", console_players(s), console_players(s) == 1 ? "" : "s");
    else snprintf(players, sizeof players, "players soon");
    snprintf(out, cap, "ASA %s | Process %lu | %s | %s | %s", console_game_version(s)[0] ? console_game_version(s) : "...", s->pid_count ? s->pids[s->pid_count - 1] : 0,
             console_memory(s)[0] ? console_memory(s) : "memory unknown", console_ready(s) ? fps : console_stage(s), players);
}

/* ---- where the mouse matters ------------------------------------------- */

/* Everything of the last frame that can change when the mouse comes over it.
 * Dear ImGui names each such item to a test engine, and that is all it is used
 * for here. */
enum { ITEM_LIMIT = 1024 };
static struct {
    ImRect   box[ITEM_LIMIT];
    ImGuiID  id[ITEM_LIMIT];
    int      count;             /* above the limit: there were more */
} items;

void ImGuiTestEngineHook_ItemAdd(ImGuiContext *, ImGuiID id, const ImRect &box, const ImGuiLastItemData *) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (box.Max.x <= 0 || box.Max.y <= 0 || box.Min.x >= size.x || box.Min.y >= size.y) return;
    if (items.count < ITEM_LIMIT) { items.box[items.count] = box; items.id[items.count] = id; }
    items.count++;
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext *, ImGuiID, const char *, ImGuiItemStatusFlags) {}
void ImGuiTestEngineHook_Log(ImGuiContext *, const char *, ...) {}
const char *ImGuiTestEngine_FindItemDebugLabel(ImGuiContext *, ImGuiID) { return NULL; }

static unsigned items_at(ImVec2 p) {
    unsigned h = 2166136261u;
    int i;
    for (i = 0; i < items.count; i++) if (items.box[i].Contains(p)) h = (h ^ items.id[i]) * 16777619u;
    return h;
}

int ui_mouse_matters(int x, int y) {
    const ImGuiContext *c = ImGui::GetCurrentContext();
    int i;
    if (items.count > ITEM_LIMIT) return 1;
    for (i = 0; i < c->Windows.Size; i++) if ((c->Windows.Data[i]->Flags & ImGuiWindowFlags_Tooltip) && c->Windows.Data[i]->Active) return 1;   /* it follows the mouse */
    return items_at(ImVec2((float)x, (float)y)) != items_at(c->IO.MousePos);
}

/* ---- the strip at the top -------------------------------------------- */

/* One of the buttons at the right of the strip, drawn as White Room draws
 * them. True when it was clicked. */
static bool strip_button(const char *id, bool is_close, ImVec2 a, ImVec2 b, float em, bool focused) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float line = larger(1.0f, round_px(em / 14)), r = round_px(em * 0.32f);
    const ImVec2 c = ImVec2(floorf((a.x + b.x) * 0.5f), floorf((a.y + b.y) * 0.5f));
    bool hit, hovered, held;
    ImU32 ink;

    ImGui::SetCursorScreenPos(a);
    hit = ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y));
    hovered = ImGui::IsItemHovered();
    held = ImGui::IsItemActive();
    if (hovered || held) {
        const float in = round_px(em * 0.25f);
        ImU32 back;
        if (is_close) back = held ? IM_COL32(158, 44, 52, 255) : IM_COL32(205, 58, 67, 255);
        else back = ImGui::GetColorU32(held ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered);
        dl->AddRectFilled(ImVec2(a.x + 1, a.y + in), ImVec2(b.x - 1, b.y - in), back, ImGui::GetStyle().FrameRounding);
    }
    ink = ImGui::GetColorU32(hovered || held || focused ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    if (is_close) {
        dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ink, line);
        dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), ink, line);
    } else {
        dl->AddRectFilled(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y + line), ink);
    }
    return hit;
}

/* The title and the buttons that the system would otherwise draw. Returns its
 * height. The window moves by the part to the left of the buttons. */
static float title_strip(const ImGuiViewport *vp, bool focused, const char *title, UiLayout *out) {
    const float em = ImGui::GetFontSize();
    const float pad = floorf(em * 0.45f), height = ImGui::GetFrameHeight() + pad * 2;
    const float button_w = round_px(em * 2.8f);
    const float left = vp->Pos.x, top = vp->Pos.y, right = vp->Pos.x + vp->Size.x;
    const float buttons = right - button_w * 2 - round_px(em * 0.25f);

    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    if (ImGui::Begin("##strip", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav)) {
        const ImVec2 size = ImGui::CalcTextSize(title);
        const float lo = left + em, hi = buttons - em;
        float x = round_px(left + (vp->Size.x - size.x) * 0.5f);
        const float y = round_px(top + (height - size.y) * 0.5f);

        if (x + size.x > hi) x = hi - size.x;
        if (x < lo) x = lo;
        ImGui::GetWindowDrawList()->PushClipRect(ImVec2(lo, top), ImVec2(hi, top + height), true);
        ImGui::GetWindowDrawList()->AddText(ImVec2(x, y), ImGui::GetColorU32(focused ? ImGuiCol_Text : ImGuiCol_TextDisabled), title);
        ImGui::GetWindowDrawList()->PopClipRect();

        if (strip_button("##minimize", false, ImVec2(buttons, top), ImVec2(buttons + button_w, top + height), em, focused)) out->minimize = 1;
        if (strip_button("##close", true, ImVec2(buttons + button_w, top), ImVec2(buttons + button_w * 2, top + height), em, focused)) out->close = 1;
    }
    ImGui::End();
    ImGui::PopStyleVar(3);

    out->title_height = height;
    out->buttons_left = buttons - left;
    return height;
}

/* ---- the servers ----------------------------------------------------- */

static void card_begin_style(void) {
    const float em = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em, round_px(em * 0.8f)));
}

/* One server's button, with its state as a dot. True when it was clicked. */
static bool server_button(const Server *s, bool on, float w, float h) {
    const float em = ImGui::GetFontSize(), dot = round_px(em * 0.3f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImGuiStyle *st = &ImGui::GetStyle();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float text_x = at.x + round_px(em * 0.8f) + dot * 2 + round_px(em * 0.5f), text_y = floorf(at.y + (h - ImGui::GetTextLineHeight()) * 0.5f);
    bool hit, hovered;
    ImU32 back;

    ImGui::PushID(s->id);
    hit = ImGui::InvisibleButton("##server", ImVec2(w, h));
    hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    back = ImGui::GetColorU32(on ? ImGuiCol_WindowBg : hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button, on || hovered ? 1.0f : 0.45f);
    dl->AddRectFilled(at, ImVec2(at.x + w, at.y + h), back, st->FrameRounding);
    if (on) dl->AddRect(at, ImVec2(at.x + w, at.y + h), theme_accent(), st->FrameRounding, 0, larger(1.0f, round_px(em / 12)));
    dl->AddCircleFilled(ImVec2(at.x + round_px(em * 0.8f) + dot, floorf(at.y + h * 0.5f)), dot, state_colour(s));
    dl->PushClipRect(ImVec2(text_x, at.y), ImVec2(at.x + w - em * 0.6f, at.y + h), true);
    dl->AddText(ImVec2(text_x, text_y), ImGui::GetColorU32(on ? ImGuiCol_Text : ImGuiCol_TextDisabled), s->name);
    dl->PopClipRect();
    return hit;
}

/* Returns the row's height. */
static float server_row(float x, float y, float w) {
    const ImGuiStyle *st = &ImGui::GetStyle();
    const float em = ImGui::GetFontSize(), h = round_px(ImGui::GetFrameHeight() * 1.2f);
    const float add_w = ImGui::CalcTextSize("Add server").x + st->FramePadding.x * 4;
    const int n = core_count();
    float each;
    int i;

    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    if (ImGui::Begin("##servers", NULL, CARD | ImGuiWindowFlags_NoBackground)) {
        each = floorf((w - add_w - st->ItemSpacing.x * (float)n) / (float)n);
        each = smaller(each, round_px(em * 16.0f));
        for (i = 0; i < n; i++) {
            if (i) ImGui::SameLine();
            if (server_button(core_server(i), i == ui.server, each, h)) ui.server = i;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(n == SERVER_LIMIT);
        if (ImGui::Button("Add server", ImVec2(add_w, h))) {
            const int added = core_add(core_server(ui.server));
            if (added >= 0) { ui.server = added; ui.page = PAGE_SERVER; }
        }
        ImGui::EndDisabled();
        tip("Another server with its own world, ports and settings. It starts with the settings of this one and shares the installed files.");
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    return h;
}

/* ---- the pages ------------------------------------------------------- */

static void page_buttons(void) {
    static const char *const NAMES[PAGE_COUNT] = { "Server", "Settings", "Backups", "Schedule", "Advanced" };
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float each = floorf((ImGui::GetContentRegionAvail().x - gap * (PAGE_COUNT - 1)) / PAGE_COUNT);
    int i;
    for (i = 0; i < PAGE_COUNT; i++) {
        bool hit;
        if (i) ImGui::SameLine();
        theme_push_choice(ui.page == i);
        hit = ImGui::Button(NAMES[i], ImVec2(each, 0));
        theme_pop_choice();
        if (hit) ui.page = i;
    }
    ImGui::Spacing();
}

static bool line_input(const char *label, const char *hint, char *text, size_t cap, ImGuiInputTextFlags flags, const char *help) {
    const bool hit = ImGui::InputTextWithHint(label, hint, text, cap, flags);
    if (hit) changed();
    if (help) tip(help);
    return hit;
}

static bool number_input(const char *label, int *v, int step, const char *help) {
    const bool hit = ImGui::InputInt(label, v, step, step * 10);
    if (hit) changed();
    if (help) tip(help);
    return hit;
}

static bool switch_input(const char *label, int *v, const char *help) {
    bool on = *v != 0;
    const bool hit = ImGui::Checkbox(label, &on);
    if (hit) { *v = on ? 1 : 0; changed(); }
    if (help) tip(help);
    return hit;
}

/* On the pages whose fields a running server does not look at again. */
static void next_start(const Server *s) {
    if (s->state == SERVER_RUNNING) dim_text("The server is running. Changes here are used after its next start.");
}

static void server_page(Server *s) {
    const ImGuiInputTextFlags secret = ui.show_passwords ? 0 : ImGuiInputTextFlags_Password;
    int i;

    next_start(s);
    ImGui::PushItemWidth(round_px(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 8.5f));
    ImGui::SeparatorText("Server");
    line_input("Server name", "", s->name, sizeof s->name, 0, NULL);
    if (ImGui::BeginCombo("Map", s->map, ImGuiComboFlags_HeightLarge)) {
        for (i = 0; i < core_map_count(); i++) {
            const char *name = core_map_name(i);
            if (ImGui::Selectable(name, strcmp(name, s->map) == 0)) { snprintf(s->map, sizeof s->map, "%s", name); changed(); }
        }
        ImGui::EndCombo();
    }
    tip("Players need to own a map to join a server that runs it. Each map keeps its own world.");
    number_input("Max players", &s->max_players, 1, NULL);
    if (s->max_players < PLAYERS_MIN) s->max_players = PLAYERS_MIN;
    if (s->max_players > PLAYERS_MAX) s->max_players = PLAYERS_MAX;

    ImGui::Spacing();
    ImGui::SeparatorText("Passwords");
    line_input("Join password", "optional", s->join_password, sizeof s->join_password, secret, "Players type this to join. Leave it empty for an open server.");
    line_input("Admin password", "letters and numbers", s->admin_password, sizeof s->admin_password, secret, "For admin commands inside the game.");
    ImGui::Checkbox("Show passwords", &ui.show_passwords);

    ImGui::Spacing();
    ImGui::SeparatorText("Extras");
    line_input("Mod IDs", "optional", s->mods, sizeof s->mods, 0, "CurseForge mod numbers with commas between them, for example 928548,929420");
    switch_input("BattlEye anti-cheat", &s->battleye, NULL);
    switch_input("Show ARK's own window", &s->show_window, "The live log shows the same text, so this is normally off.");
    ImGui::PopItemWidth();
}

/* ---- the settings page ----------------------------------------------- */

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool contains(const char *text, const char *word, size_t n) {
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i] && lower(text[i]) == lower(word[i])) i++;
        if (i == n) return true;
    }
    return false;
}

/* Every word has to be somewhere in the setting's name or explanation. */
static bool matches(const Option *o, const char *search) {
    while (*search) {
        const size_t n = strcspn(search, " ");
        if (n && !contains(o->label, search, n) && !contains(o->key, search, n) && !contains(o->hint, search, n) &&
            !contains(option_group(o->group), search, n)) return false;
        search += n;
        search += strspn(search, " ");
    }
    return true;
}

static const char *file_name(OptionFile file) {
    if (file == FILE_GAME) return "Game.ini";
    if (file == FILE_LAUNCH) return "a launch option";
    return "GameUserSettings.ini";
}

static void option_tip(const Option *o) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) || !ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::TextUnformatted(o->label);
    ImGui::TextUnformatted(o->hint);
    if (o->kind == KIND_LEVEL) ImGui::TextDisabled("Normally: the map's own level");
    else if (o->normal[0]) ImGui::TextDisabled("Normally: %s", o->kind != KIND_SWITCH ? o->normal : option_same(o->normal, "True") ? "on" : "off");
    ImGui::TextDisabled("%s, %s", o->key, file_name(o->file));
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

/* What the value is set with. Its cell is as wide as the item width. */
static void option_control(Server *s, int i) {
    const Option *o = option_get(i);
    const char *now = s->value[i][0] ? s->value[i] : o->normal;

    if (o->kind == KIND_SWITCH) {
        bool on = option_same(now, "True") != 0;
        if (ImGui::Checkbox("##value", &on)) { option_set(s, i, on ? "True" : "False"); changed(); }
    } else if (o->kind == KIND_LEVEL) {
        const int level = (int)(atof(now) * LEVELS_PER_DIFFICULTY + 0.5);
        int steps = (int)(atof(now) + 0.5);
        char text[32];
        snprintf(text, sizeof text, level > 0 ? "%d" : "map's own", level);
        if (ImGui::SliderInt("##value", &steps, 0, 40, text, ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp)) {
            if (steps) option_set_number(s, i, steps);
            else option_set(s, i, "");
            changed();
        }
    } else {
        char text[VALUE_CAP];
        snprintf(text, sizeof text, "%s", s->value[i]);
        if (ImGui::InputTextWithHint("##value", o->normal, text, sizeof text, o->kind == KIND_TEXT ? 0 : ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll)) {
            option_set(s, i, text);
            changed();
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) option_tidy(s, i);
    }
}

static void option_row(Server *s, int i, float label_w, float control_w) {
    const Option *o = option_get(i);
    const bool set = option_changed(s, i) != 0;
    const float x = ImGui::GetCursorPosX();
    const ImVec2 at = ImGui::GetCursorScreenPos();

    ImGui::PushID(i);
    ImGui::AlignTextToFramePadding();
    if (set) ImGui::PushStyleColor(ImGuiCol_Text, theme_accent());
    ImGui::PushClipRect(at, ImVec2(at.x + label_w, at.y + ImGui::GetFrameHeight()), true);
    ImGui::TextUnformatted(o->label);
    ImGui::PopClipRect();
    if (set) ImGui::PopStyleColor();
    option_tip(o);
    ImGui::SameLine(x + label_w + ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(control_w);
    option_control(s, i);
    option_tip(o);
    if (set) {
        ImGui::SameLine(x + label_w + control_w + ImGui::GetStyle().ItemSpacing.x * 2);
        if (ImGui::Button("Reset")) { option_set(s, i, ""); changed(); }
        tip("Back to normal.");
    }
    ImGui::PopID();
}

static void settings_page(Server *s) {
    const ImGuiStyle *st = &ImGui::GetStyle();
    const float em = ImGui::GetFontSize(), row = ImGui::GetFrameHeightWithSpacing();
    const char *shown = ui.group == SHOW_POPULAR ? "Popular" : ui.group == SHOW_ALL ? "Everything" : option_group(ui.group);
    int i, last = -1, count = 0, set = 0;

    for (i = 0; i < option_count(); i++) if (option_changed(s, i)) set++;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::InputTextWithHint("##search", "Search all settings, for example \"stack\" or \"baby\"", ui.search, sizeof ui.search);
    ImGui::SetNextItemWidth(round_px(ImGui::GetContentRegionAvail().x * 0.55f));
    ImGui::BeginDisabled(ui.search[0] != 0);
    if (ImGui::BeginCombo("##group", ui.search[0] ? "Everything" : shown, ImGuiComboFlags_HeightLargest)) {
        if (ImGui::Selectable("Popular", ui.group == SHOW_POPULAR)) ui.group = SHOW_POPULAR;
        if (ImGui::Selectable("Everything", ui.group == SHOW_ALL)) ui.group = SHOW_ALL;
        for (i = 0; i < option_group_count(); i++) if (ImGui::Selectable(option_group(i), ui.group == i)) ui.group = i;
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    {
        char text[48];
        snprintf(text, sizeof text, "Only changed (%d)###only", set);
        ImGui::Checkbox(text, &ui.only_changed);
    }

    if (ImGui::BeginChild("##options", ImVec2(0, -row + st->ItemSpacing.y))) {
        const float reset_w = ImGui::CalcTextSize("Reset").x + st->FramePadding.x * 2;
        const float control_w = round_px(em * 8.5f);
        const float label_w = ImGui::GetContentRegionAvail().x - control_w - reset_w - st->ItemSpacing.x * 2;
        for (i = 0; i < option_count(); i++) {
            const Option *o = option_get(i);
            if (ui.search[0]) { if (!matches(o, ui.search)) continue; }
            else if (ui.group == SHOW_POPULAR ? !o->popular && !ui.only_changed : ui.group != SHOW_ALL && o->group != ui.group) continue;
            if (ui.only_changed && !option_changed(s, i)) continue;
            if (o->group != last) ImGui::SeparatorText(option_group(o->group));
            last = o->group;
            option_row(s, i, label_w, control_w);
            count++;
        }
        if (!count) ImGui::TextDisabled("%s", ui.only_changed ? "Nothing is changed here." : "No setting has that in its name.");
    }
    ImGui::EndChild();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", s->state == SERVER_RUNNING ? "Changes are used after the next start of the server." : "Changes are used when the server starts.");
}

/* ---- the backups page ------------------------------------------------ */

static void backups_page(Server *s) {
    const float em = ImGui::GetFontSize();
    const ImGuiStyle *st = &ImGui::GetStyle();
    const bool busy = backup_busy(s) != 0;
    const float each = floorf((ImGui::GetContentRegionAvail().x - st->ItemSpacing.x) * 0.5f);
    int i, n;

    ImGui::SeparatorText("World backups");
    switch_input("Make backups automatically", &s->backup_on, "While the server runs, and also before each start and after each stop.");
    ImGui::BeginDisabled(!s->backup_on);
    ImGui::PushItemWidth(round_px(em * 8.0f));
    number_input("minutes between backups", &s->backup_minutes, 5, "At least 5. There is no new one while nobody plays.");
    number_input("backups to keep", &s->backup_keep, 1, "Older automatic ones are thrown away. Those made by hand or before a restore always stay.");
    ImGui::PopItemWidth();
    ImGui::EndDisabled();
    dim_text("The launcher makes them, so it has to stay open. It may be minimised.");
    ImGui::Spacing();
    ImGui::BeginDisabled(busy);
    if (theme_primary(busy ? "Working...###now" : "Back up now###now", ImVec2(each, 0))) { core_tidy(s); backup_now(s, BACKUP_MANUAL); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Backups folder", ImVec2(each, 0))) say(core_open(s, FOLDER_BACKUPS));
    if (backup_status(s)[0]) dim_text(backup_status(s));

    ImGui::Spacing();
    n = backup_count(s);
    if (!n) { ImGui::TextDisabled("%s", "No backups yet."); return; }
    if (ImGui::BeginTable("##backups", 4, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH, ImVec2(0, 0))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, em * 4.5f);
        ImGui::TableSetupColumn("##restore", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Restore").x + st->FramePadding.x * 2);
        ImGui::TableHeadersRow();
        for (i = 0; i < n; i++) {
            const Backup *b = backup_get(s, i);
            ImGui::PushID(b->folder);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(b->when);
            tip(b->map);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(backup_why(b->why));
            ImGui::TableNextColumn();
            ImGui::Text("%.1f MB", b->megabytes);
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(busy || s->state == SERVER_RUNNING);
            if (ImGui::Button("Restore")) {
                snprintf(ui.restore, sizeof ui.restore, "%s", b->folder);
                snprintf(ui.restore_text, sizeof ui.restore_text, "%s, %s", b->when, b->map);
                ui.ask_restore = true;
            }
            ImGui::EndDisabled();
            if (s->state == SERVER_RUNNING && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", "Stop the server first.");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

/* ---- the advanced page ------------------------------------------------ */

/* For all servers together, because they share the installed files. */
static void schedule_page(void) {
    static const char *const WHAT[] = { "Update and restart", "Only when there is an update", "Restart without updating" };
    static const char *const SILENT[] = { "Wait and ask again later", "Go ahead" };
    Schedule *set = schedule_settings();
    const float em = ImGui::GetFontSize();
    int i;

    ImGui::SeparatorText("Restarts and updates");
    switch_input("Every day at", &set->on, "For all servers that are running. TAME has to be open at that time, and minimised is fine.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 2.4f);
    if (ImGui::DragInt("##hour", &set->hour, 0.1f, 0, 23, "%02d", ImGuiSliderFlags_AlwaysClamp)) changed();
    tip("Drag it, or double-click to type.");
    ImGui::SameLine(0, em * 0.3f);
    ImGui::TextUnformatted(":");
    ImGui::SameLine(0, em * 0.3f);
    ImGui::SetNextItemWidth(em * 2.4f);
    if (ImGui::DragInt("##minute", &set->minute, 0.2f, 0, 59, "%02d", ImGuiSliderFlags_AlwaysClamp)) changed();
    tip("Drag it, or double-click to type.");

    ImGui::PushItemWidth(round_px(em * 18.0f));
    if (ImGui::BeginCombo("What to do", WHAT[set->what])) {
        for (i = 0; i < 3; i++) if (ImGui::Selectable(WHAT[i], i == set->what)) { set->what = i; changed(); }
        ImGui::EndCombo();
    }
    tip("The world is saved and backed up first, and servers that were running are started again.");
    number_input("Warn players, minutes", &set->warn_minutes, 1, "How long before the restart everyone gets a message in chat. 0 is no warning.");

    ImGui::Spacing();
    ImGui::SeparatorText("When an admin is playing");
    switch_input("Ask them in chat first", &set->ask, "The admin answers yes, no or later in the game's chat. When no admin is playing, it simply goes ahead.");
    ImGui::BeginDisabled(!set->ask);
    line_input("Admins", "player names, with commas", set->admins, sizeof set->admins, 0,
               "Player names as ListPlayers shows them, or account numbers. Everyone in the server's AllowedCheaterAccountIDs.txt counts as well.");
    number_input("Wait for an answer, minutes", &set->answer_minutes, 1, NULL);
    if (ImGui::BeginCombo("Without an answer", SILENT[set->silent_go != 0])) {
        for (i = 0; i < 2; i++) if (ImGui::Selectable(SILENT[i], i == (set->silent_go != 0))) { set->silent_go = i; changed(); }
        ImGui::EndCombo();
    }
    number_input("Ask again after, minutes", &set->again_minutes, 5, NULL);
    ImGui::EndDisabled();
    ImGui::PopItemWidth();
    if (!ImGui::IsAnyItemActive()) schedule_tidy();

    ImGui::Spacing();
    if (!schedule_active()) {
        if (ImGui::Button("Do it now")) say(schedule_run());
        tip("The same as at the set time, with the question and the warning.");
    } else {
        ImGui::BeginDisabled(schedule_working() != 0);
        if (ImGui::Button("Cancel")) schedule_cancel();
        ImGui::EndDisabled();
    }
    if (schedule_status()[0]) dim_text(schedule_status());
}

static void advanced_page(Server *s) {
    const float em = ImGui::GetFontSize();

    next_start(s);
    ImGui::PushItemWidth(round_px(em * 11.0f));
    ImGui::SeparatorText("Network");
    number_input("Game port", &s->port, 1, "Players connect to this port and the one after it, over UDP. Forward both in your router. Each server needs its own.");
    number_input("Command port", &s->rcon_port, 1, "The launcher sends commands through this port (RCON, TCP). Do not forward it.");
    line_input("Cluster name", "optional", s->cluster, sizeof s->cluster, 0, "Players can take characters, creatures and items between servers with the same cluster name.");
    ImGui::PopItemWidth();

    ImGui::Spacing();
    ImGui::SeparatorText("Launch options");
    ImGui::SetNextItemWidth(-1);
    line_input("##args", "Extra launch options, for example -SomeOption", s->extra_args, sizeof s->extra_args, 0, "Added to the end of the server's command line as they are.");

    ImGui::Spacing();
    ImGui::SeparatorText("Other lines for Game.ini");
    dim_text("For what has no control here, such as engram overrides, item costs and creature spawns. One setting on each line.");
    if (s->more_too_long) {
        ImGui::TextWrapped("%s", "There are too many to edit here. Edit Game.ini itself: the launcher leaves them alone.");
    } else {
        const float below = s->id == 1 ? 0 : ImGui::GetFrameHeightWithSpacing();
        const float room = ImGui::GetContentRegionAvail().y - below;
        if (ImGui::InputTextMultiline("##more", s->more, sizeof s->more, ImVec2(-1, larger(room, em * 6.0f)))) { s->more_touched = 1; changed(); }
    }
    if (s->id != 1 && ImGui::Button("Remove this server from the launcher")) ui.ask_remove = true;
}

/* ---- the cards ------------------------------------------------------- */

static void pages_card(Server *s, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    card_begin_style();
    if (ImGui::Begin("##pages", NULL, CARD)) {
        page_buttons();
        ImGui::PushID(s->id);
        ImGui::PushID(ui.page);
        if (ui.page == PAGE_SETTINGS) {
            settings_page(s);
        } else if (ImGui::BeginChild("##page", ImVec2(0, 0))) {
            if (ui.page == PAGE_SERVER) server_page(s);
            else if (ui.page == PAGE_BACKUPS) backups_page(s);
            else if (ui.page == PAGE_SCHEDULE) schedule_page();
            else advanced_page(s);
            ImGui::EndChild();
        } else {
            ImGui::EndChild();
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

static void start_server(Server *s) {
    say(core_start(s));
}

static void update_server(Server *s) {
    core_tidy(s);
    core_save_all();
    say(core_update());
}

/* Whether the server runs, and the buttons. Returns the card's height. */
static float server_card(Server *s, float x, float y, float w) {
    const float em = ImGui::GetFontSize();
    float height = 0;

    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, 0));
    card_begin_style();
    if (ImGui::Begin("##server", NULL, CARD)) {
        const ImGuiStyle *st = &ImGui::GetStyle();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float text_h = ImGui::GetTextLineHeight(), dot = round_px(em * 0.3f);
        const float each = floorf((ImGui::GetContentRegionAvail().x - st->ItemSpacing.x) * 0.5f);
        const float third = floorf((ImGui::GetContentRegionAvail().x - st->ItemSpacing.x * 2) / 3);
        const float tall = round_px(ImGui::GetFrameHeight() * 1.45f);
        const bool running = s->state == SERVER_RUNNING, ready = console_ready(s) != 0;
        char text[200], about[160];
        const ImU32 colour = state_colour(s);

        about[0] = 0;
        if (running) {
            snprintf(text, sizeof text, ready ? "%s for %s" : "%s, started %s ago", console_stage(s), console_uptime(s));
            vitals(s, about, sizeof about);
        } else {
            snprintf(text, sizeof text, "%s", s->state == SERVER_MISSING ? "Server is not installed yet" : "Server is stopped");
        }
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + dot, floorf(at.y + text_h * 0.5f)), dot, colour);
        ImGui::Dummy(ImVec2(dot * 2, text_h));
        ImGui::SameLine();
        ImGui::TextUnformatted(text);
        if (running) {
            ImGui::TextDisabled("%s", about);
            tip("The server tells its FPS and players once a minute, and first about a minute after it has started. 30 FPS is full speed.");
        }
        ImGui::Spacing();

        if (running) {
            ImGui::BeginDisabled(console_busy(s) != 0);
            if (theme_primary(console_busy(s) ? "Working...###stop" : "Save and stop###stop", ImVec2(each, tall))) ui.ask_stop = true;
            ImGui::EndDisabled();
        } else {
            ImGui::BeginDisabled(s->state != SERVER_STOPPED || schedule_working());
            if (theme_primary("Start server", ImVec2(each, tall))) start_server(s);
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(s->state == SERVER_RUNNING || schedule_working());
        if (ImGui::Button(s->state == SERVER_MISSING ? "Install server###update" : "Update server###update", ImVec2(each, tall))) update_server(s);
        ImGui::EndDisabled();

        if (ImGui::Button("Settings folder", ImVec2(third, 0))) say(core_open(s, FOLDER_CONFIG));
        ImGui::SameLine();
        if (ImGui::Button("Saves folder", ImVec2(third, 0))) say(core_open(s, FOLDER_SAVES));
        ImGui::SameLine();
        if (ImGui::Button(core_log_shown() ? "Hide live log###log" : "Show live log###log", ImVec2(third, 0))) core_show_log(!core_log_shown());

        ImGui::Spacing();
        if (schedule_active()) snprintf(text, sizeof text, "Schedule: %s", schedule_status());
        dim_text(schedule_active() ? text : "Save and stop saves the world first. The server keeps running when you close this launcher, "
                                 "and its own window then comes back in the taskbar.");
        height = ImGui::GetWindowSize().y;
    }
    ImGui::End();
    ImGui::PopStyleVar();
    return height;
}

static void size_text(long long bytes, char *out, size_t cap) {
    if (bytes < 1024 * 1024) snprintf(out, cap, "%.1f KB", (double)bytes / 1024.0);
    else if (bytes < 1024LL * 1024 * 1024) snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else snprintf(out, cap, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

/* What the server says, and a line for commands to it. */
static void log_card(Server *s, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    card_begin_style();
    if (ImGui::Begin("##log", NULL, CARD)) {
        const ImGuiStyle *st = &ImGui::GetStyle();
        const float row = ImGui::GetFrameHeightWithSpacing();
        const float send_w = ImGui::CalcTextSize("Send").x + st->FramePadding.x * 4;
        const float open_w = ImGui::CalcTextSize("Open log file").x + st->FramePadding.x * 2, folder_w = ImGui::CalcTextSize("Logs folder").x + st->FramePadding.x * 2;
        const bool can_send = s->state == SERVER_RUNNING && !console_busy(s);
        char size[32];
        bool enter;

        ImGui::SeparatorText("Server log");
        if (s->state != SERVER_RUNNING) ImGui::TextDisabled("%s", console_count(s) ? "From the last run" : "The log appears here once the server starts.");
        ui_log(s, ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - row * 2);

        ImGui::BeginDisabled(s->state != SERVER_RUNNING);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - send_w - st->ItemSpacing.x);
        enter = ImGui::InputTextWithHint("##command", "Admin command, for example ListPlayers", ui.command, sizeof ui.command, ImGuiInputTextFlags_EnterReturnsTrue);
        if (enter) ImGui::SetKeyboardFocusHere(-1);
        ImGui::SameLine();
        if (ImGui::Button("Send", ImVec2(send_w, 0))) enter = true;
        ImGui::EndDisabled();
        if (enter && can_send && ui.command[0] && console_send(s, ui.command)) ui.command[0] = 0;

        size_text(console_file_size(s), size, sizeof size);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s on disk", size);
        tip("The size of the server's log file. The server begins a new file at every start and keeps the old ones in the same folder.");
        ImGui::SameLine(ImGui::GetWindowWidth() - st->WindowPadding.x - open_w - folder_w - st->ItemSpacing.x);
        if (ImGui::Button("Logs folder")) say(core_open(s, FOLDER_LOGS));
        ImGui::SameLine();
        if (ImGui::Button("Open log file")) say(core_open(s, LOG_FILE));
        tip("Opens the file itself, in which passwords can be read.");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

/* A question with two answers. True when the first was given. */
static bool question(const char *title, bool *wanted, const char *text, const char *yes, const char *no, const ImGuiViewport *vp) {
    const float em = ImGui::GetFontSize();
    bool hit = false;
    if (*wanted) {
        ImGui::OpenPopup(title);
        *wanted = false;
    }
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) return false;
    ImGui::PushTextWrapPos(em * 24.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (theme_primary(yes, ImVec2(em * 9.0f, 0))) hit = true;
    ImGui::SameLine();
    if (ImGui::Button(no, ImVec2(em * 9.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || hit) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return hit;
}

static void questions(Server *s, const ImGuiViewport *vp) {
    char text[512];
    if (question("Stop the server?", &ui.ask_stop, "The world is saved first. Everyone who is playing gets disconnected.", "Save and stop", "Keep running", vp)) console_stop(s);
    snprintf(text, sizeof text, "%s\n\nThis world takes the place of the one that the server has now. The one of now is backed up first, so you can go back to it. "
                                "Settings stay as they are.", ui.restore_text);
    if (question("Restore this backup?", &ui.ask_restore, text, "Restore", "Cancel", vp) && !backup_restore(s, ui.restore)) {
        say("Stop the server first, and let other backups finish.");
    }
    snprintf(text, sizeof text, "%s leaves this list. Its world and settings stay on the drive, in servers\\server-%d.", s->name, s->id);
    if (question("Remove this server?", &ui.ask_remove, text, "Remove", "Cancel", vp)) {
        const char *wrong = core_remove(ui.server);
        if (wrong) say(wrong);
        else ui.server = 0;
    }
}

/* One dialog for whatever has to be said. */
static void dialog(const ImGuiViewport *vp) {
    const float em = ImGui::GetFontSize();

    if (ui.message_wanted) {
        ImGui::OpenPopup(APP_NAME);
        ui.message_wanted = false;
    }
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(APP_NAME, NULL, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        ImGui::PushTextWrapPos(em * 22.0f);
        ImGui::TextUnformatted(ui.message);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (theme_primary("OK", ImVec2(em * 7.0f, 0)) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

/* ---- public ---------------------------------------------------------- */

void ui_rescale(float scale) {
    ImGuiStyle st;
    theme_apply(&st);
    st.FontSizeBase = 15.0f;
    if (scale > 0.0f) {
        st.ScaleAllSizes(scale);
        st.FontScaleDpi = scale;
    }
    ImGui::GetStyle() = st;
}

void ui_create(float scale, int on_gpu) {
    ImGuiIO *io;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    io = &ImGui::GetIO();
    io->IniFilename = NULL;
    io->LogFilename = NULL;
    /* How much a pixel is covered is all that ui_soft.cpp needs. */
    if (!on_gpu) io->Fonts->TexDesiredFormat = ImTextureFormat_Alpha8;
    io->Fonts->AddFontDefaultVector();
    ui_rescale(scale);
    ui.group = SHOW_POPULAR;
}

float ui_width(float now, int with_log) {
    const float gap = theme_gap();
    return with_log ? (now - gap * 2) / LEFT_SHARE + gap * 3 : (now - gap * 3) * LEFT_SHARE + gap * 2;
}

void ui_destroy(void) { ImGui::DestroyContext(); }

void ui_backdrop(float rgba[4]) {
    const ImVec4 c = ImGui::ColorConvertU32ToFloat4(theme_backdrop());
    rgba[0] = c.x; rgba[1] = c.y; rgba[2] = c.z; rgba[3] = c.w;
}

static unsigned mixed(unsigned h, const char *text) {
    while (*text) h = (h ^ (unsigned char)*text++) * 16777619u;
    return (h ^ 1) * 16777619u;
}

int ui_stale(void) {
    static unsigned last;
    unsigned h = 2166136261u;
    int i;
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        h = (h ^ (unsigned)s->state ^ (unsigned)console_ready(s) << 4) * 16777619u;
        if (i != ui.server) continue;
        h = (h ^ console_version(s) ^ (unsigned)console_busy(s) << 31) * 16777619u;
        h = (h ^ (unsigned)console_players(s) ^ (unsigned)(int)console_fps(s) << 8) * 16777619u;
        h = mixed(mixed(mixed(h, console_uptime(s)), console_memory(s)), console_stage(s));
        h = mixed(h, backup_status(s));
        h = (h ^ (unsigned)console_file_size(s)) * 16777619u;
    }
    h = mixed(h, schedule_status());
    i = h != last;
    last = h;
    return i || ui.save_at > 0 || ui.message_wanted;
}

void ui_build(int focused, UiLayout *out) {
    const ImGuiViewport *vp;
    Server *s;
    char title[200];
    float gap, x, y, w, h;

    memset(out, 0, sizeof *out);
    items.count = 0;
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
    ImGui::NewFrame();
    say(core_tick());
    if (ui.save_at > 0 && ImGui::GetTime() >= ui.save_at) {
        ui.save_at = 0;
        core_save_all();
    }

    vp = ImGui::GetMainViewport();
    gap = theme_gap();
    x = vp->Pos.x + gap;
    s = core_server(ui.server);
    if (s->state == SERVER_RUNNING) {
        char now[160];
        vitals(s, now, sizeof now);
        snprintf(title, sizeof title, "%s | %s", APP_NAME, now);
    } else {
        snprintf(title, sizeof title, "%s", APP_TITLE);
    }
    y = vp->Pos.y + title_strip(vp, focused != 0, title, out);
    y += server_row(x, y, vp->Size.x - gap * 2) + gap;
    h = vp->Pos.y + vp->Size.y - gap - y;
    w = core_log_shown() ? round_px((vp->Size.x - gap * 3) * LEFT_SHARE) : vp->Size.x - gap * 2;
    s = core_server(ui.server);
    pages_card(s, x, y, w, larger(h - ui.control_height - gap, 1));
    ui.control_height = server_card(s, x, vp->Pos.y + vp->Size.y - gap - ui.control_height, w);
    if (core_log_shown()) log_card(s, x + w + gap, y, vp->Size.x - w - gap * 3, h);
    questions(s, vp);
    dialog(vp);

    out->busy = ImGui::GetIO().WantTextInput ? 1 : 0;
    ImGui::Render();
}
