/* TAME, the Tiny ARK Management Executable: a launcher for dedicated servers
 * of ARK: Survival Ascended.
 * SPDX-License-Identifier: MIT
 *
 * main.c       the window, in C
 * core.c       the servers: their settings, starting and finding them, in C
 * options.c    every gameplay setting, and the servers' own .ini files, in C
 * share.c      lets several servers use the same installed files, in C
 * rcon.c       commands to a running server, in C
 * console.c    a server's log, its own window, and what is sent to it, in C
 * backup.c     copies of the worlds, in C
 * schedule.c   restarts and updates at a time of day, in C
 * ui.cpp       the panels, in C-style C++ because Dear ImGui is C++
 * ui_log.cpp   the log in colour, and copying from it
 * ui_soft.cpp  draws the panels with the processor alone
 * gpu.c        draws them with the graphics card instead, in C
 * ui_win32.cpp hands the window and the graphics device to Dear ImGui
 * theme.cpp    the look, taken from White Room
 *
 * Text is UTF-8 everywhere in this interface, and paths are UTF-16. */
#ifndef LAUNCHER_H
#define LAUNCHER_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_NAME  "TAME"
#define APP_TITLE "TAME - ARK: Survival Ascended servers"

enum { NAME_CAP = 64, MAP_CAP = 64, PASSWORD_CAP = 64, MODS_CAP = 256, CLUSTER_CAP = 32, ARGS_CAP = 256 };
enum { VALUE_CAP = 256, MORE_CAP = 65536, PATH_CAP = 1024 };
enum { PLAYERS_MIN = 1, PLAYERS_MAX = 200 };
enum { SERVER_LIMIT = 8, OPTION_LIMIT = 480, PROCESS_LIMIT = 4 };

/* ---- options.c ------------------------------------------------------- */

typedef enum OptionFile {
    FILE_SETTINGS,      /* GameUserSettings.ini, [ServerSettings] */
    FILE_MESSAGE,       /* GameUserSettings.ini, [MessageOfTheDay] */
    FILE_GAME,          /* Game.ini */
    FILE_LAUNCH         /* no file: a switch on the server's command line */
} OptionFile;

typedef enum OptionKind {
    KIND_LEVEL,         /* the server's difficulty, shown as the highest wild level */
    KIND_NUMBER, KIND_WHOLE, KIND_SWITCH, KIND_TEXT
} OptionKind;

typedef struct Option {
    OptionFile  file;
    OptionKind  kind;
    int         group;
    const char *key;            /* as the server spells it */
    const char *normal;         /* what the server uses when nothing is set, or "" when that is not known */
    const char *label;          /* never NULL once options_init has run */
    const char *hint;
    int         popular;
} Option;

/* How many wild levels one step of the server's difficulty is worth. */
#define LEVELS_PER_DIFFICULTY 30

typedef struct Server Server;

void          options_init(void);
int           option_count(void);
const Option *option_get(int i);
int           option_group_count(void);
const char   *option_group(int i);
int           option_find(const char *key);             /* -1: there is none */
int           option_changed(const Server *s, int i);   /* it is set, and not to what is normal */
void          option_set(Server *s, int i, const char *text);     /* empty: leave it to the server */
void          option_tidy(Server *s, int i);
void          option_set_number(Server *s, int i, double v);
int           option_same(const char *a, const char *b);

/* Take over what the .ini files in `config_dir` say, except where something
 * was touched here. Files that are missing change nothing. */
void          options_read(Server *s, const wchar_t *config_dir);

/* Put what was touched into those files and leave everything else in them alone.
 * The server writes one of them when it stops, so only while it does not run.
 * An empty join password also takes the one out that ARK keeps there.
 * False when a file could not be written. */
int           options_write(Server *s, const wchar_t *config_dir);

/* Take a "name=value" over as the setting that it stands for, one from either
 * file. False when there is none. */
int           option_take(Server *s, const char *text, size_t n);

/* ARK writes both files anew when it stops, and what it leaves out or changes
 * would be lost. So keep copies of them at a start, and compare after the
 * stop: what differs is touched again, and goes back in at the next start.
 * Files that someone wrote later than the server's `log` are the truth.
 * Returns how many settings came back. The copies are gone after that. */
void          options_keep(const wchar_t *config_dir);
int           options_restore(Server *s, const wchar_t *config_dir, const wchar_t *log);

/* The join password that is in the server's file, or "". */
void          options_password(const wchar_t *config_dir, char *out, size_t cap);

/* ---- the servers: core.c --------------------------------------------- */

typedef enum ServerState { SERVER_MISSING, SERVER_STOPPED, SERVER_RUNNING } ServerState;
typedef enum Folder { FOLDER_CONFIG, FOLDER_SAVES, FOLDER_BACKUPS, FOLDER_LOGS, LOG_FILE } Folder;

struct Server {
    int   slot;                             /* its place in memory, below SERVER_LIMIT */
    int   id;                               /* 1 is the one in the folder "server" */
    char  name[NAME_CAP];
    char  map[MAP_CAP];
    int   max_players;
    int   port, rcon_port;
    char  join_password[PASSWORD_CAP];      /* empty: anyone may join */
    char  admin_password[PASSWORD_CAP];
    char  mods[MODS_CAP];                   /* numbers with commas between them */
    char  cluster[CLUSTER_CAP];             /* servers with the same one can exchange players */
    char  extra_args[ARGS_CAP];
    int   battleye;                         /* 1: on */
    int   show_window;                      /* 1: leave the server's own window on the screen */

    int   backup_on, backup_minutes, backup_keep;

    char  value[OPTION_LIMIT][VALUE_CAP];   /* empty: not set, so the server decides */
    char  more[MORE_CAP];                   /* the lines of Game.ini that no option stands for */
    int   more_too_long;                    /* they did not fit, so they are left alone */
    unsigned char touched[OPTION_LIMIT];    /* 1: changed here, and not yet in the server's files */
    int   more_touched;

    /* The server that this launcher started, and what it was started with. */
    unsigned long started_pid;
    char  started_password[PASSWORD_CAP];
    int   started_rcon_port;
    char  started_map[MAP_CAP];
    char  started_mods[MODS_CAP];

    /* Found out while running, and not saved. */
    ServerState   state;
    unsigned long pids[PROCESS_LIMIT];
    int           pid_count, ours;
    int           kept;                     /* there may be copies from options_keep */
};

/* Find the folder this program is in, and the servers in it. */
void        core_init(void);
void        core_save_all(void);
void        core_leave(void);

/* Follow the servers. Call it often. Returns something to tell, or NULL. */
const char *core_tick(void);
void        core_look(void);                /* look for running servers at once */

int         core_log_shown(void);          /* whether the live log is part of the window */
void        core_show_log(int on);

int         core_count(void);
Server     *core_server(int i);
int         core_add(const Server *like);   /* a new server with the same settings. Its index, or -1 */
const char *core_remove(int i);             /* off the list. Its folder stays */

void        core_tidy(Server *s);
const char *core_check(const Server *s);    /* what keeps these settings from being used, or NULL */

/* These return NULL when they worked, and otherwise what went wrong. */
const char *core_start(Server *s);
const char *core_update(void);
const char *core_open(const Server *s, Folder which);

int         core_map_count(void);
const char *core_map_name(int i);

const char *core_password(const Server *s); /* the admin password that it runs with */

/* Where a server keeps its things. `out` has room for PATH_CAP. */
void        core_saved_dir(const Server *s, wchar_t *out);      /* ...\ShooterGame\Saved */
void        core_log_file(const Server *s, wchar_t *out);
void        core_backup_dir(const Server *s, wchar_t *out);
void        path_join(wchar_t *out, const wchar_t *a, const wchar_t *b);    /* simply one after the other */
int         path_make(const wchar_t *dir);  /* with every folder on the way */
int         path_exists(const wchar_t *path);
void        core_root_file(wchar_t *out, const wchar_t *name);  /* in this program's folder */

/* ---- share.c --------------------------------------------------------- */

/* Make `dir` a server of its own out of the installed files in `installed`:
 * everything but the folder for saved things is shared. NULL when it worked. */
const char *share_make(const wchar_t *installed, const wchar_t *dir);

/* ---- rcon.c ---------------------------------------------------------- */

typedef uintptr_t Rcon;                     /* 0: not connected */

void        rcon_init(void);
Rcon        rcon_open(int port, const char *password, char *error, size_t cap);
int         rcon_ask(Rcon r, const char *command, char *reply, size_t cap);
void        rcon_close(Rcon r);
int         rcon_save_world(Rcon r, char *error, size_t cap);   /* true once the server says that it did */

/* ---- console.c ------------------------------------------------------- */

typedef enum LogKind { LOG_PLAIN, LOG_WARNING, LOG_ERROR, LOG_OURS } LogKind;
typedef struct LogLine {
    char     *text;             /* with stars for passwords */
    char     *open_text;        /* with the passwords, or NULL when there are none */
    LogKind   kind;
    long long key;              /* grows from line to line, and stays when older lines go */
    int       cells;            /* characters */
} LogLine;

typedef struct LogPlace { long long key; int cell; } LogPlace;

const char    *console_tick(const Server *s);
/* Keep the windows of this new process, a HANDLE, from flashing up. */
void           console_watch(const Server *s, void *process, unsigned long pid);
void           console_reset(const Server *s);          /* another server takes this place */
void           console_leave(const Server *s);          /* gives the server its window back, minimised */
void           console_say(const Server *s, const char *text, LogKind kind);

int            console_count(const Server *s);
const LogLine *console_line(const Server *s, int i);
unsigned       console_version(const Server *s);        /* another number whenever a line has come or gone */
long long      console_file_size(const Server *s);
int            console_stirred(const Server *s);        /* the log has grown since this was last asked */

/* The lines are the newest ones, or an older part of the file. */
void           console_look_back(const Server *s, long long key);   /* the part around that line */
void           console_look_live(const Server *s);
int            console_is_live(const Server *s);
int            console_has_older(const Server *s);      /* the file has more before the first line */
long long      console_live_from(const Server *s);      /* the first of the newest ones */
double         console_file_place(const Server *s, long long key);  /* from 0 to 1 */

/* The text between two places, to be freed. `to` is not before `from`. */
char          *console_copy(const Server *s, LogPlace from, LogPlace to, int with_passwords);

int            console_ready(const Server *s);          /* the server has finished starting */
float          console_fps(const Server *s);            /* below 0: not known. The server tells once a minute */
int            console_players(const Server *s);        /* below 0: not known */
const char    *console_memory(const Server *s);
const char    *console_uptime(const Server *s);
const char    *console_game_version(const Server *s);
const char    *console_stage(const Server *s);         /* "Loading map" and so on */
int            console_busy(const Server *s);           /* a command is under way */

/* False when another command is still under way. Replies go into the log. */
int            console_send(const Server *s, const char *command);
int            console_stop(const Server *s);   /* save the world first, and stop only if that worked */
int            console_stop_failed(const Server *s);    /* the last time it was tried */

/* ---- backup.c -------------------------------------------------------- */

typedef enum BackupWhy { BACKUP_AUTO, BACKUP_START, BACKUP_STOP, BACKUP_MANUAL, BACKUP_BEFORE_RESTORE } BackupWhy;

typedef struct Backup {
    char      folder[64];
    char      when[24];         /* for people */
    BackupWhy why;
    char      map[MAP_CAP];
    double    megabytes;
} Backup;

void          backup_reset(const Server *s);    /* another server takes this place */
const char   *backup_tick(Server *s);           /* the automatic ones. Returns something to tell, or NULL */
int           backup_now(Server *s, BackupWhy why);     /* false when one is under way */
void          backup_at_start(Server *s);       /* before the server runs, and at once */
int           backup_restore(Server *s, const char *folder);
int           backup_busy(const Server *s);
const char   *backup_status(const Server *s);
int           backup_count(Server *s);          /* newest first */
const Backup *backup_get(Server *s, int i);
const char   *backup_why(BackupWhy why);
void          backup_leave(void);               /* waits for what is under way */

/* ---- schedule.c ------------------------------------------------------ */

typedef enum ScheduleWhat { SCHEDULE_UPDATE, SCHEDULE_IF_NEW, SCHEDULE_RESTART } ScheduleWhat;

typedef struct Schedule {
    int  on, hour, minute;
    int  what;                  /* a ScheduleWhat */
    int  warn_minutes;          /* how long players are warned. 0: not at all */
    int  ask;                   /* ask an admin who is playing */
    int  answer_minutes;        /* how long to wait for the answer */
    int  silent_go;             /* no answer: 1 goes ahead, 0 asks again later */
    int  again_minutes;
    char admins[256];           /* names or account numbers with commas between them */
} Schedule;

Schedule     *schedule_settings(void);
void          schedule_init(void);              /* back to how it is without settings */
void          schedule_tidy(void);
void          schedule_take(const char *key, const char *value);
void          schedule_save(void *file);        /* a FILE */
int           schedule_due(const Schedule *set, long long before, long long now);   /* in minutes */
const char   *schedule_run(void);               /* now. NULL when it began */
void          schedule_cancel(void);
int           schedule_active(void);
int           schedule_working(void);           /* servers are being stopped or updated: leave them alone */
const char   *schedule_status(void);            /* what it does, or how it went */
const char   *schedule_tick(void);              /* returns something to tell, or NULL */
void          schedule_leave(void);
void          schedule_speed(long minute);      /* for the tests: how many milliseconds a minute takes */

/* ---- ui.cpp ---------------------------------------------------------- */

/* What the window has to know about a frame, in pixels of the window. */
typedef struct UiLayout {
    float title_height;         /* the strip at the top, which moves the window */
    float buttons_left;         /* where the buttons in that strip begin */
    int   minimize, close;      /* asked for in this frame */
    int   busy;                 /* a text cursor is blinking: draw again soon */
} UiLayout;

/* `scale` is 1 at 96 DPI. `on_gpu`: the graphics card is going to draw. */
void        ui_create(float scale, int on_gpu);
void        ui_destroy(void);
void        ui_rescale(float scale);

/* How wide a window of this width gets when the live log is put in or taken
 * out, so that the rest keeps its width. */
float       ui_width(float now, int with_log);

/* One frame of the interface. Call ui_new_frame before it and ui_draw after. */
void        ui_build(int focused, UiLayout *out);

/* Whether something that is shown has changed since this was last asked. */
int         ui_stale(void);
int         ui_mouse_matters(int x, int y); /* moving there from where it was may change the picture */

/* Say this in a dialog, in the next frame. */
void        ui_say(const char *text);

/* The colour behind the cards, as red, green, blue and alpha from 0 to 1. */
void        ui_backdrop(float rgba[4]);

/* ---- ui_log.cpp ------------------------------------------------------ */

/* The log as a terminal shows it: coloured, and to select and copy from. */
void        ui_log(const Server *s, float width, float height);

/* ---- ui_soft.cpp ----------------------------------------------------- */

/* Drawing with the processor alone. `hwnd` is the window, or NULL when it
 * cannot be seen yet. Unless it is `all`, only what has changed is drawn. */
void        soft_start(void);
int         soft_draw(void *hwnd, int all);    /* whether anything was drawn */
void        soft_stop(void);

/* ---- gpu.c ----------------------------------------------------------- */

/* Drawing with the graphics card. `window` is an HWND, and the device and the
 * context are an ID3D11Device and its ID3D11DeviceContext. */
int         gpu_start(void *window);
void        gpu_stop(void);
void       *gpu_device(void);
void       *gpu_context(void);
void        gpu_resize(unsigned w, unsigned h);
int         gpu_begin(const float colour[4]);
void        gpu_present(void);

/* ---- ui_win32.cpp ---------------------------------------------------- */

/* Without a device, the processor draws. False when Dear ImGui could not use
 * what it was given. */
int         ui_attach(void *window, void *device, void *context);
void        ui_detach(void);
void        ui_new_frame(void);
void        ui_draw_on_gpu(void);

/* Give a window message to the interface. Not 0 when it was taken. */
intptr_t    ui_message(void *window, unsigned msg, uintptr_t wp, intptr_t lp);

#ifdef __cplusplus
}
#endif
#endif
