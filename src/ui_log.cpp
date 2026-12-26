/* The log in colour, and copying from it. C-style C++ like ui.cpp.
 *
 * The font has one width for all characters, so a place in the text is a line
 * and a cell, as in a terminal, and long lines break at the edge. */
#include "launcher.h"
#include "theme.h"

#include "imgui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    int       server;               /* its id: another one begins anew */
    bool      follow;               /* keep the newest line in view */
    LogPlace  top;                  /* the line at the top, and the pixels of it that are above that */
    float     top_hidden;
    unsigned  version;
    int       columns;
    bool      selecting, selected;
    LogPlace  anchor, caret;
    LogPlace  word_from, word_to;   /* a double click takes whole words */
    bool      by_word;
} view;

/* ---- colours --------------------------------------------------------- */

enum Ink { INK_TEXT, INK_DIM, INK_NAME, INK_NUMBER, INK_STRING, INK_GOOD, INK_WARNING, INK_ERROR, INK_OURS, INK_COUNT };

static ImU32 ink_colour(int ink) {
    switch (ink) {
    case INK_DIM:     return ImGui::GetColorU32(ImGuiCol_TextDisabled);
    case INK_NAME:    return IM_COL32(104, 178, 196, 255);
    case INK_NUMBER:  return IM_COL32(150, 214, 226, 255);
    case INK_STRING:  return IM_COL32(168, 200, 160, 255);
    case INK_GOOD:    return IM_COL32(120, 208, 150, 255);
    case INK_WARNING: return IM_COL32(224, 168, 72, 255);
    case INK_ERROR:   return IM_COL32(236, 110, 116, 255);
    case INK_OURS:    return theme_accent();
    default:          return ImGui::GetColorU32(ImGuiCol_Text);
    }
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_word(char c) { return is_digit(c) || is_letter(c) || (c & 0x80); }

static void paint(unsigned char *ink, int from, int to, int colour) { while (from < to) ink[from++] = (unsigned char)colour; }

/* One colour for each byte of the line. */
static void colour_line(const LogLine *l, unsigned char *ink, int n) {
    static const char *const GOOD[] = { "successfully started", "Full Startup", "has joined", "joined this ARK", "Saved", "Save Complete", "Success" };
    const char *t = l->text;
    int i = 0, k;

    paint(ink, 0, n, INK_TEXT);
    if (l->kind == LOG_OURS) { paint(ink, 0, n, INK_OURS); return; }
    if (n >= 10 && is_digit(t[0]) && t[2] == ':' && t[5] == ':' && t[8] == ' ') { paint(ink, 0, 8, INK_DIM); i = 10; }
    for (k = i; k < n && is_word(t[k]); k++) {}
    if (k > i && k + 1 < n && t[k] == ':' && t[k + 1] == ' ' && !is_digit(t[i])) { paint(ink, i, k + 1, INK_NAME); i = k + 1; }

    while (i < n) {
        if (t[i] == '"') {
            for (k = i + 1; k < n && t[k] != '"'; k++) {}
            if (k < n) k++;
            paint(ink, i, k, INK_STRING);
            i = k;
        } else if (is_word(t[i])) {
            const bool number = is_digit(t[i]) || (t[i] == '0' && t[i + 1] == 'x');
            for (k = i; k < n && (is_word(t[k]) || (number && t[k] == '.' && is_digit(t[k + 1]))); k++) {}
            if (number) paint(ink, i, k, INK_NUMBER);
            else if (k < n && t[k] == '=') paint(ink, i, k, INK_NAME);
            else if (!strncmp(t + i, "Warning", 7) && k == i + 7) paint(ink, i, k, INK_WARNING);
            else if (!strncmp(t + i, "Error", 5) && k == i + 5) paint(ink, i, k, INK_ERROR);
            i = k;
        } else {
            if (strchr("[]{}()?|", t[i])) ink[i] = INK_DIM;
            i++;
        }
    }
    if (l->kind == LOG_PLAIN) {
        for (k = 0; k < (int)(sizeof GOOD / sizeof GOOD[0]); k++) {
            const char *p = strstr(t, GOOD[k]);
            if (p) paint(ink, (int)(p - t), (int)(p - t) + (int)strlen(GOOD[k]), INK_GOOD);
        }
        return;
    }
    /* All that is plain in a warning or an error takes its colour. */
    for (k = 0; k < n; k++) if (ink[k] == INK_TEXT) ink[k] = l->kind == LOG_ERROR ? INK_ERROR : INK_WARNING;
}

/* ---- places ------------------------------------------------------------ */

static bool before(LogPlace a, LogPlace b) { return a.key != b.key ? a.key < b.key : a.cell < b.cell; }
static LogPlace place(long long key, int cell) { LogPlace p; p.key = key; p.cell = cell; return p; }
static int rows_of(const LogLine *l, int columns) { return l->cells > columns ? (l->cells + columns - 1) / columns : 1; }

static void copy_selection(const Server *s, bool with_passwords) {
    char *text;
    if (!view.selected) return;
    text = before(view.anchor, view.caret) ? console_copy(s, view.anchor, view.caret, with_passwords) : console_copy(s, view.caret, view.anchor, with_passwords);
    if (text) ImGui::SetClipboardText(text);
    free(text);
}

static void select_all(const Server *s) {
    const int n = console_count(s);
    if (!n) return;
    /* What is shown is the end of the log: take its start as well. */
    view.anchor = console_has_older(s) ? place(0, 0) : place(console_line(s, 0)->key, 0);
    view.caret = place(console_line(s, n - 1)->key, console_line(s, n - 1)->cells);
    view.selected = true;
}

/* The word around a place, in cells. */
static void word_at(const LogLine *l, int cell, LogPlace *from, LogPlace *to) {
    int first = 0, c = 0, i;
    from->key = to->key = l->key;
    from->cell = cell;
    to->cell = cell < l->cells ? cell + 1 : cell;
    for (i = 0; l->text[i]; i++) {
        if ((l->text[i] & 0xC0) == 0x80) continue;
        if (!is_word(l->text[i]) && l->text[i] != '.' && l->text[i] != '-') {
            if (c > cell) { from->cell = first; to->cell = c; return; }
            if (c == cell) return;
            first = c + 1;
        }
        c++;
    }
    if (cell < c) { from->cell = first; to->cell = c; }
}

/* ---- drawing --------------------------------------------------------- */

static void draw_line(ImDrawList *dl, const LogLine *l, ImVec2 at, int columns, float cell_w, float row_h, float top, float bottom) {
    static unsigned char ink[4096];
    const LogPlace from = before(view.anchor, view.caret) ? view.anchor : view.caret, to = before(view.anchor, view.caret) ? view.caret : view.anchor;
    const int n = (int)strlen(l->text) < (int)sizeof ink ? (int)strlen(l->text) : (int)sizeof ink - 1;
    int i = 0, cell = 0;

    if (view.selected && l->key >= from.key && l->key <= to.key) {
        const int a = l->key == from.key ? from.cell : 0, b = l->key == to.key ? to.cell : l->cells + 1;
        int row;
        for (row = 0; row < rows_of(l, columns); row++) {
            int x0 = a - row * columns, x1 = b - row * columns;
            if (x0 < 0) x0 = 0;
            if (x1 > columns) x1 = columns;
            if (x1 > x0) dl->AddRectFilled(ImVec2(at.x + cell_w * (float)x0, at.y + row_h * (float)row),
                                           ImVec2(at.x + cell_w * (float)x1, at.y + row_h * (float)(row + 1)), ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
        }
    }
    colour_line(l, ink, n);
    while (i < n) {                         /* pieces of one colour in one row */
        const int start = i, start_cell = cell, row = cell / columns;
        const bool wide = (l->text[i] & 0x80) != 0;     /* what is not ASCII gets a cell of its own */
        const float y = at.y + row_h * (float)row;
        do {
            i++;
            while (i < n && (l->text[i] & 0xC0) == 0x80) i++;
            cell++;
        } while (!wide && i < n && ink[i] == ink[start] && cell / columns == row && !(l->text[i] & 0x80));
        if (y + row_h < top || y > bottom) continue;
        dl->AddText(ImVec2(at.x + cell_w * (float)(start_cell - row * columns), y), ink_colour(ink[start]), l->text + start, l->text + i);
    }
}

void ui_log(const Server *s, float width, float height) {
    const ImGuiStyle *st = &ImGui::GetStyle();
    const ImGuiIO *io = &ImGui::GetIO();
    const float cell_w = ImGui::GetFontBaked()->GetCharAdvance('M') * (ImGui::GetFontSize() / ImGui::GetFontBaked()->Size), row_h = ImGui::GetTextLineHeight();
    const float pad = st->FramePadding.x, inside = width - pad * 2 - st->ScrollbarSize;
    int columns = (int)(inside / cell_w), n, i, rows = 0;
    float total, page = height - pad * 2, scroll;
    bool menu_copy = false, menu_open = false;

    if (columns < 10) columns = 10;
    if (view.server != s->id) {
        if (view.server) memset(&view, 0, sizeof view);
        view.server = s->id;
        view.follow = true;
        console_look_live(s);
    }
    n = console_count(s);
    for (i = 0; i < n; i++) rows += rows_of(console_line(s, i), columns);
    total = row_h * (float)rows;

    /* Lines come at the end, go at the start, and break elsewhere in another
     * width. Whoever reads must not notice. */
    if (view.version != console_version(s) || view.columns != columns) {
        if (view.follow) {
            ImGui::SetNextWindowScroll(ImVec2(0, total > page ? total - page : 0));
        } else {
            float y = 0;
            for (i = 0; i < n && console_line(s, i)->key < view.top.key; i++) y += row_h * (float)rows_of(console_line(s, i), columns);
            ImGui::SetNextWindowScroll(ImVec2(0, y + (i < n && console_line(s, i)->key == view.top.key ? view.top_hidden : 0)));
        }
        view.version = console_version(s);
        view.columns = columns;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, st->Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::SetNextWindowContentSize(ImVec2(0, total));
    if (ImGui::BeginChild("##lines", ImVec2(width, height), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_NoNav)) {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();      /* of the first line, which may be far above */
        const float top = ImGui::GetWindowPos().y, bottom = top + height;
        const ImVec2 mouse = io->MousePos;
        LogPlace under = place(0, 0);
        const LogLine *under_line = NULL;
        float y = at.y;
        bool hovered;

        scroll = ImGui::GetScrollY();
        view.follow = scroll >= ImGui::GetScrollMaxY() - 1 && console_is_live(s);
        view.top_hidden = 0;
        ImGui::InvisibleButton("##text", ImVec2(inside + pad, total > page ? total : page));
        hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

        if (n) view.top = place(console_line(s, 0)->key, 0);
        for (i = 0; i < n; i++) {
            const LogLine *l = console_line(s, i);
            const float h = row_h * (float)rows_of(l, columns);
            if (y - at.y <= scroll && scroll < y - at.y + h) { view.top.key = l->key; view.top_hidden = scroll - (y - at.y); }
            if (mouse.y >= y || i == 0) {
                int row = (int)((mouse.y - y) / row_h), cell = (int)floorf((mouse.x - at.x) / cell_w + 0.5f);
                if (cell < 0) cell = 0;
                if (cell > columns) cell = columns;
                if (mouse.y < y) { row = 0; cell = 0; }
                if (row >= rows_of(l, columns)) { row = rows_of(l, columns) - 1; cell = columns; }
                cell += row * columns;
                under = place(l->key, cell > l->cells ? l->cells : cell);
                under_line = l;
            }
            if (y + h >= top && y <= bottom) draw_line(dl, l, ImVec2(at.x, y), columns, cell_w, row_h, top, bottom);
            y += h;
        }

        /* Drag to select, and click to let go of it. */
        if (under_line && ImGui::IsItemActivated()) {
            view.by_word = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            view.selecting = true;
            if (view.by_word) {
                word_at(under_line, under.cell, &view.word_from, &view.word_to);
                view.anchor = view.word_from;
                view.caret = view.word_to;
                view.selected = true;
            } else if (io->KeyShift && view.selected) {
                view.caret = under;
            } else {
                view.anchor = view.caret = under;
                view.selected = false;
            }
        }
        if (view.selecting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) view.selecting = false;
        if (view.selecting && under_line) {
            const float past = mouse.y < top ? mouse.y - top : mouse.y > bottom ? mouse.y - bottom : 0;
            if (view.by_word) {
                LogPlace from, to;
                word_at(under_line, under.cell, &from, &to);
                view.anchor = before(from, view.word_from) ? view.word_to : view.word_from;
                view.caret = before(from, view.word_from) ? from : before(view.word_to, to) ? to : view.word_to;
            } else {
                view.caret = under;
            }
            view.selected = view.anchor.key != view.caret.key || view.anchor.cell != view.caret.cell;
            if (past != 0) ImGui::SetScrollY(scroll + past * io->DeltaTime * 12.0f);
        }

        if (ImGui::IsWindowFocused() && io->KeyCtrl && !io->WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_C, false)) copy_selection(s, false);
            if (ImGui::IsKeyPressed(ImGuiKey_A, false)) select_all(s);
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) menu_open = true;

        /* Near an end of what is loaded: go on in the file. */
        if (n && !view.follow && scroll < page && console_has_older(s)) console_look_back(s, view.top.key);
        else if (n && !console_is_live(s)) {
            if (view.top.key > console_live_from(s)) console_look_live(s);
            else if (scroll > ImGui::GetScrollMaxY() - page) console_look_back(s, view.top.key);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    /* The way back, while something older is shown. */
    if (!view.follow && n) {
        char text[64];
        const ImVec2 low = ImGui::GetItemRectMax(), after = ImGui::GetCursorScreenPos();
        float w;
        if (console_is_live(s)) snprintf(text, sizeof text, "To the newest###newest");
        else snprintf(text, sizeof text, "%.0f%% of the file. To the newest###newest", console_file_place(s, view.top.key) * 100);
        w = ImGui::CalcTextSize(text, NULL, true).x + st->FramePadding.x * 2;
        ImGui::SetCursorScreenPos(ImVec2(floorf(low.x - w - st->ScrollbarSize - pad * 2), floorf(low.y - ImGui::GetFrameHeight() - pad)));
        if (ImGui::BeginChild("##back", ImVec2(w, ImGui::GetFrameHeight())) && ImGui::Button(text)) {
            console_look_live(s);
            view.follow = true;
            view.version = console_version(s) - 1;
        }
        ImGui::EndChild();
        ImGui::SetCursorScreenPos(after);
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::SetCursorScreenPos(after);
    }

    if (menu_open) ImGui::OpenPopup("##logmenu");
    if (ImGui::BeginPopup("##logmenu")) {
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, view.selected)) menu_copy = true;
        if (ImGui::MenuItem("Copy with passwords", NULL, false, view.selected)) copy_selection(s, true);
        ImGui::Separator();
        if (ImGui::MenuItem("Select all", "Ctrl+A")) select_all(s);
        ImGui::EndPopup();
    }
    if (menu_copy) copy_selection(s, false);
}
