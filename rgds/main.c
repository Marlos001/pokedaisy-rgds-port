// PokeDaisy for the Anbernic RG DS / RG DS Plus (Linux): upstream PokeDaisy's 3DS session (game on the top panel,
// companion on the bottom one) driven by SDL2 instead of the 3DS's GPU, sound and HID.
//
// Everything the companion does (reading the game, the battle buttons, the QUICK MENU, HUD, EXPAND, BOXES, STATES,
// NUZLOCKE, ...) is upstream's: upstream/3ds/host/pd_session.c over upstream/3ds/core. This file only owns what a 3DS
// owns: the screens, the touch panel, the buttons, the sound and the files.
//
// Based on PokeDaisy by Lidor Itzhari - https://gitlab.com/pokedaisy/pokedaisy (GPL-3.0, see NOTICE)
#include <SDL.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <mgba-util/vfs.h>
#include <mgba/core/blip_buf.h>
#include <mgba/core/config.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/internal/gba/gba.h>
#include <mgba/internal/gba/audio.h>

#include "pd_canvas.h"
#include "pd_game.h"
#include "pd_romart.h"
#include "pd_settings.h"
#include "pd_style.h"
#include "pd_ui.h"
#include "../host/pd_session.h"
#include "../host/pd_writer.h"
#include "../emu/pd_armgba.h"
#include "pk_gb_audio.h"
#include "pk_host.h"
#include "pd_png.h"
#include "rgds_version.h"

#define TOP_W PD_TOP_W // the session's top canvas (the 3DS's 400x240): the overlay, EXPAND's window
#define TOP_H PD_TOP_H
#define GAME_W 240
#define GAME_H 160
#define STRIDE PD_GAME_STRIDE
#define AUDIO_RATE 48000
#define AUDIO_SAMPLES 512
#define MAX_BACKUPS 10
#define LEAVE_HOLD_MS 1000
// A GBA frame: 280896 cycles of 16.78 MHz.
#define GBA_FPS (16777216.0 / 280896.0)

enum layout { LAYOUT_AUTO, LAYOUT_STACKED, LAYOUT_DUAL, LAYOUT_WINDOW };

static struct {
    // Files.
    char home[PATH_MAX], saves[PATH_MAX], states[PATH_MAX], backups[PATH_MAX], settingsPath[PATH_MAX];
    char romArt[PATH_MAX], system[PATH_MAX], work[PATH_MAX];
    // Screens.
    enum layout layout;
    SDL_Window *winTop, *winBot;
    SDL_Renderer *renTop, *renBot;
    SDL_Texture *texGame, *texWide, *texOverlay, *texUi, *texPerf;
    bool stacked, bananaStack, rgdsTouch;
    // Pad.
    SDL_GameController* pad;
    bool nintendo; // A is the east button on a pad SDL maps by position (no --xbox)
    // Sound.
    SDL_AudioDeviceID audio;
    bool audioMuted;
    // What the player picked on the command line.
    bool useArmgba;
    const char* shotPath;
    int shotFrames;
} g;

static uint32_t video[STRIDE * GAME_H];
static uint32_t bottomPx[PD_UI_WIDTH * PD_UI_HEIGHT];
static uint32_t wideFilled[TOP_W * TOP_H];
static struct pd_settings settings;
static struct pd_session session;
static struct mAVStream stream;
static struct pk_gb_audio gbAudio;
static bool gbAudioOn;
static FILE* logFile;

// --- log ---

static void logf_(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    if (logFile) {
        va_start(ap, fmt);
        vfprintf(logFile, fmt, ap);
        va_end(ap);
        fputc('\n', logFile);
        fflush(logFile);
    }
}

static void noop_log(struct mLogger* log, int category, enum mLogLevel level, const char* format, va_list args) {
    (void) log; (void) category; (void) level; (void) format; (void) args;
}
static struct mLogger silentLogger = { .log = noop_log, .filter = NULL };

// --- files ---

static void mkdir_p(const char* path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static bool copy_file(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    if (!in) return false;
    FILE* out = fopen(to, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[16384];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        if (fwrite(buf, 1, n, out) != n) ok = false;
    fclose(in);
    if (fclose(out)) ok = false;
    return ok;
}

static int cmp_str(const void* a, const void* b) {
    return strcmp(*(const char* const*) a, *(const char* const*) b);
}

// "<base>-YYYYMMDD-HHMMSS.sav", the port's backup name (the RG DS port's earlier builds keep theirs in the same folder).
static bool is_backup_of(const char* name, const char* base) {
    size_t n = strlen(base);
    if (strncmp(name, base, n) || name[n] != '-') return false;
    const char* rest = name + n + 1;
    static const char PATTERN[] = "########-######.sav";
    if (strlen(rest) != sizeof(PATTERN) - 1) return false;
    for (size_t i = 0; PATTERN[i]; i++)
        if (PATTERN[i] == '#' ? (rest[i] < '0' || rest[i] > '9') : rest[i] != PATTERN[i]) return false;
    return true;
}

// Save files are sacred: a copy before every start (and before a state load replaces the game's memory), the newest
// MAX_BACKUPS per game kept.
static void backup_save(const char* base, const char* savePath) {
    struct stat st;
    if (stat(savePath, &st) || st.st_size == 0) return;
    char stamp[32], to[PATH_MAX];
    time_t now = time(NULL);
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", localtime(&now));
    snprintf(to, sizeof(to), "%s/%s-%s.sav", g.backups, base, stamp);
    if (!copy_file(savePath, to)) logf_("backup: couldn't copy %s to %s", savePath, to);
    char* names[256];
    int n = 0;
    DIR* d = opendir(g.backups);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) && n < 256)
        if (is_backup_of(e->d_name, base)) names[n++] = strdup(e->d_name);
    closedir(d);
    qsort(names, (size_t) n, sizeof(char*), cmp_str);
    for (int i = 0; i < n; i++) {
        if (i < n - MAX_BACKUPS) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", g.backups, names[i]);
            remove(p);
        }
        free(names[i]);
    }
}

struct game_files {
    char base[256];
    char save[PATH_MAX];
    const char* stateTag;
};

static void state_path(void* ctx, int slot, char* vf, size_t vfLen, char* path, size_t pathLen) {
    const struct game_files* f = ctx;
    snprintf(path, pathLen, "%s/%s%s.ss%d", g.states, f->base, f->stateTag, slot + 1);
    snprintf(vf, vfLen, "%s", path);
}

static void backup_for_load(void* ctx) {
    const struct game_files* f = ctx;
    backup_save(f->base, f->save);
}

static void settings_changed(void* ctx) {
    (void) ctx;
    pd_settings_save(&settings, g.settingsPath);
}

static void cheat_path(void* ctx, uint32_t crc, char* path, size_t len) {
    (void) ctx;
    snprintf(path, len, "%s/cheats/%08lX.cheats", g.home, (unsigned long) crc);
}

static void nuzlocke_path(void* ctx, uint32_t crc, char* path, size_t len) {
    (void) ctx;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/nuzlocke", g.home);
    mkdir_p(dir);
    snprintf(path, len, "%s/%08lX.txt", dir, (unsigned long) crc);
}

static void flight_area_path(void* ctx, uint32_t crc, uint32_t key, char* path, size_t len) {
    (void) ctx;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/flight-area", g.home);
    mkdir_p(dir);
    snprintf(path, len, "%s/%08lX-%08lX.txt", dir, (unsigned long) crc, (unsigned long) key);
}

static uint64_t clock_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000000000u + (uint64_t) t.tv_nsec;
}

static int battery_pct(bool* charging) {
    static const char* const DIRS[] = { "/sys/class/power_supply/battery", "/sys/class/power_supply/BAT0",
                                        "/sys/class/power_supply/axp2202-battery" };
    for (size_t i = 0; i < sizeof(DIRS) / sizeof(*DIRS); i++) {
        char p[256];
        snprintf(p, sizeof(p), "%s/capacity", DIRS[i]);
        FILE* f = fopen(p, "r");
        if (!f) continue;
        int n = -1;
        if (fscanf(f, "%d", &n) != 1) n = -1;
        fclose(f);
        snprintf(p, sizeof(p), "%s/status", DIRS[i]);
        f = fopen(p, "r");
        if (f) {
            char st[32] = "";
            if (fscanf(f, "%31s", st) == 1) *charging = !strcmp(st, "Charging") || !strcmp(st, "Full");
            fclose(f);
        }
        if (n >= 0 && n <= 100) return n;
    }
    return -1;
}

// --- sound ---

static void queue_audio(const int16_t* stereo, size_t frames) {
    if (!g.audio || g.audioMuted || !frames) return;
    // More than ~120 ms waiting: the game is ahead of the card (fast-forward without SPED-UP): dropped.
    if (SDL_GetQueuedAudioSize(g.audio) > AUDIO_RATE * 4 / 8) return;
    SDL_QueueAudio(g.audio, stereo, (Uint32) (frames * 2 * sizeof(int16_t)));
}

static void post_audio(struct mAVStream* s, blip_t* left, blip_t* right) {
    (void) s;
    int16_t buf[AUDIO_SAMPLES * 2];
    int avail;
    while ((avail = blip_samples_avail(left)) > 0) {
        if (avail > AUDIO_SAMPLES) avail = AUDIO_SAMPLES;
        blip_read_samples(left, buf, avail, true);
        blip_read_samples(right, buf + 1, avail, true);
        queue_audio(buf, (size_t) avail);
    }
}

// armGBA's sound comes at its own 32768 Hz: SDL converts it (an audio stream), the card stays at AUDIO_RATE.
static SDL_AudioStream* armStream;
static void armgba_audio(void* ctx, const int16_t* stereo, size_t frames) {
    (void) ctx;
    if (!armStream || g.audioMuted) return;
    SDL_AudioStreamPut(armStream, stereo, (int) (frames * 2 * sizeof(int16_t)));
    int16_t out[2048 * 2];
    int got;
    while ((got = SDL_AudioStreamGet(armStream, out, sizeof(out))) > 0) queue_audio(out, (size_t) got / 4);
}

static void gb_audio_pump(void) {
    if (!gbAudioOn) return;
    int16_t buf[AUDIO_SAMPLES * 2];
    for (;;) {
        int n = pk_gb_audio_read(&gbAudio, buf, AUDIO_SAMPLES);
        if (n <= 0) return;
        queue_audio(buf, (size_t) n);
        if (n < AUDIO_SAMPLES) return;
    }
}

static void audio_init(void) {
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = AUDIO_SAMPLES;
    g.audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g.audio) SDL_PauseAudioDevice(g.audio, 0);
    else logf_("audio: %s", SDL_GetError());
}

static void apply_volume(void) {
    // SDL2's queue has no gain of its own: MUTE GAME silences it, GAME VOLUME is left to the system mixer.
    g.audioMuted = settings.gameMuted;
}

// --- screens ---

static SDL_Renderer* make_renderer(SDL_Window* w) {
    SDL_Renderer* r = SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!r) r = SDL_CreateRenderer(w, -1, 0);
    return r;
}

static SDL_Texture* make_texture(SDL_Renderer* r, Uint32 format, int w, int h, bool blend) {
    SDL_Texture* t = SDL_CreateTexture(r, format, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!t) return NULL;
    SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
    if (blend) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    return t;
}

// The layouts, as the RG DS port had them: two displays (dual), one display twice as tall (stacked: BananaOS's
// SDL_BANANA_PANELS=stack, or a 640x960 framebuffer), or a window on a PC.
static bool video_init(enum layout want) {
    int displays = SDL_GetNumVideoDisplays();
    const char* drv = getenv("SDL_VIDEODRIVER");
    const char* panels = getenv("SDL_BANANA_PANELS");
    g.bananaStack = panels && !strcmp(panels, "stack");
    g.rgdsTouch = !g.bananaStack && ((drv && !strcmp(drv, "wayland")) || getenv("WAYLAND_DISPLAY") != NULL);
    g.layout = want;
    SDL_DisplayMode dm;
    bool haveMode = SDL_GetCurrentDisplayMode(0, &dm) == 0;
    if (want == LAYOUT_AUTO) {
        g.layout = displays >= 2 ? LAYOUT_DUAL : LAYOUT_STACKED;
        if (displays == 1 && haveMode && !g.bananaStack && !(dm.w >= 640 && dm.h >= 920)) g.layout = LAYOUT_WINDOW;
    }
    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
    if (g.layout == LAYOUT_DUAL) {
        g.winTop = SDL_CreateWindow("PokeDaisy - game", SDL_WINDOWPOS_CENTERED_DISPLAY(0), SDL_WINDOWPOS_CENTERED_DISPLAY(0), 640,
                                    480, flags | SDL_WINDOW_FULLSCREEN_DESKTOP);
        int bot = displays >= 2 ? 1 : 0;
        g.winBot = SDL_CreateWindow("PokeDaisy - companion", SDL_WINDOWPOS_CENTERED_DISPLAY(bot),
                                    SDL_WINDOWPOS_CENTERED_DISPLAY(bot), 640, 480, flags | SDL_WINDOW_FULLSCREEN_DESKTOP);
        g.stacked = false;
    } else if (g.layout == LAYOUT_STACKED) {
        int w = 640, h = 960;
        Uint32 f = flags;
        if (haveMode) {
            if (g.bananaStack) {
                // The two panels as one tall display (1024x1536 on the RG DS Plus, 640x960 on the RG DS).
                w = dm.w;
                h = dm.h;
                f |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            } else if (dm.w <= 640 + 16 && dm.h <= h + 80) {
                f |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
        }
        g.winTop = g.winBot = SDL_CreateWindow("PokeDaisy - Anbernic RG DS", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, f);
        g.stacked = true;
    } else {
        g.winTop = g.winBot = SDL_CreateWindow("PokeDaisy - Anbernic RG DS", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640,
                                               960, flags | SDL_WINDOW_RESIZABLE);
        g.stacked = true;
    }
    if (!g.winTop || !g.winBot) return false;
    g.renTop = make_renderer(g.winTop);
    if (!g.renTop) return false;
    g.renBot = g.stacked ? g.renTop : make_renderer(g.winBot);
    if (!g.renBot) return false;
    // mGBA's pixels are 0x00BBGGRR; the overlay is ARGB; the companion's canvas 0x00RRGGBB.
    g.texGame = make_texture(g.renTop, SDL_PIXELFORMAT_XBGR8888, GAME_W, GAME_H, false);
    g.texWide = make_texture(g.renTop, SDL_PIXELFORMAT_XBGR8888, TOP_W, TOP_H, false);
    g.texOverlay = make_texture(g.renTop, SDL_PIXELFORMAT_ARGB8888, TOP_W, TOP_H, true);
    g.texPerf = make_texture(g.renTop, SDL_PIXELFORMAT_ARGB8888, PD_PERF_W, PD_PERF_H, true);
    g.texUi = make_texture(g.renBot, SDL_PIXELFORMAT_XRGB8888, PD_UI_WIDTH, PD_UI_HEIGHT, false);
    return g.texGame && g.texWide && g.texOverlay && g.texUi && g.texPerf;
}

// Where each panel is in its renderer's output.
static void panel_rects(SDL_Rect* top, SDL_Rect* bot) {
    int w, h;
    SDL_GetRendererOutputSize(g.renTop, &w, &h);
    if (g.stacked) {
        *top = (SDL_Rect) { 0, 0, w, h / 2 };
        *bot = (SDL_Rect) { 0, h / 2, w, h - h / 2 };
    } else {
        *top = (SDL_Rect) { 0, 0, w, h };
        int bw, bh;
        SDL_GetRendererOutputSize(g.renBot, &bw, &bh);
        *bot = (SDL_Rect) { 0, 0, bw, bh };
    }
}

// The session's 400x240 canvas (the overlay, EXPAND) on the top panel: as large as it fits, its shape kept.
static SDL_Rect canvas_rect(SDL_Rect panel) {
    float s = fminf((float) panel.w / TOP_W, (float) panel.h / TOP_H);
    SDL_Rect r = { 0, 0, (int) (TOP_W * s), (int) (TOP_H * s) };
    r.x = panel.x + (panel.w - r.w) / 2;
    r.y = panel.y + (panel.h - r.h) / 2;
    return r;
}

// The game's picture on the top panel for SCREEN (enum pd_screen_mode). STRETCH fills the whole panel (what the
// earlier RG DS Plus build gave); the others keep the GBA's 3:2 at the largest size that fits (SHARP) or a whole-number
// multiple of it (PIXEL), so a 4:3 panel shows thin bars above and below instead of the 3DS's at the sides.
static SDL_Rect game_rect(SDL_Rect panel, int mode, int gw, int gh) {
    SDL_Rect r = panel;
    if (mode == PD_SCREEN_STRETCH) return r;
    float s = fminf((float) panel.w / gw, (float) panel.h / gh);
    if (mode == PD_SCREEN_PIXEL) s = floorf(s) < 1 ? 1 : floorf(s);
    else if (mode == PD_SCREEN_SHARP_125) s *= 0.833f;
    r.w = (int) (gw * s);
    r.h = (int) (gh * s);
    r.x = panel.x + (panel.w - r.w) / 2;
    r.y = panel.y + (panel.h - r.h) / 2;
    return r;
}

static void upload_bottom(void) {
    SDL_UpdateTexture(g.texUi, NULL, bottomPx, PD_UI_WIDTH * 4);
}

static void present(const uint32_t* perf, int perfW) {
    SDL_Rect top, bot;
    panel_rects(&top, &bot);
    bool gb = pd_session_game_boy(&session);
    SDL_SetRenderDrawColor(g.renTop, gb ? 0xFF : 0, gb ? 0xFF : 0, gb ? 0xFF : 0, 255);
    SDL_RenderClear(g.renTop);
    unsigned gw = GAME_W, gh = GAME_H;
    session.core->desiredVideoDimensions(session.core, &gw, &gh);
    bool hold = pd_session_holds_frame(&session);
    SDL_Rect canvas = canvas_rect(top);
    if (session.wideReady) {
        // EXPAND: the window round the game, the game's own frame in its hole.
        int ww = session.wideW, wh = session.wideH;
        memcpy(wideFilled, pd_session_wide(&session), (size_t) ww * wh * sizeof(uint32_t));
        const struct pd_wide_hole* hole = &session.wideHole;
        for (int y = 0; y < hole->h; y++)
            memcpy(wideFilled + (hole->y + y) * ww + hole->x, session.video + (hole->gameY + y) * STRIDE + hole->gameX,
                   (size_t) hole->w * sizeof(uint32_t));
        SDL_Rect src = { 0, 0, ww, wh };
        SDL_UpdateTexture(g.texWide, &src, wideFilled, ww * 4);
        float k = fminf((float) top.w / ww, (float) top.h / wh);
        SDL_Rect dst = { 0, 0, (int) (ww * k), (int) (wh * k) };
        dst.x = top.x + (top.w - dst.w) / 2;
        dst.y = top.y + (top.h - dst.h) / 2;
        SDL_RenderCopy(g.renTop, g.texWide, &src, &dst);
    } else {
        if (!hold) {
            SDL_Rect src = { 0, 0, (int) gw, (int) gh };
            SDL_UpdateTexture(g.texGame, &src, session.video, STRIDE * 4);
        }
        SDL_Rect src = { 0, 0, (int) gw, (int) gh };
        SDL_Rect dst = game_rect(top, gb ? PD_SCREEN_SHARP : pd_session_screen(&session), (int) gw, (int) gh);
        SDL_RenderCopy(g.renTop, g.texGame, &src, &dst);
    }
    if (session.overlayDim) {
        SDL_SetRenderDrawBlendMode(g.renTop, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(g.renTop, 0, 0, 0, 0x55);
        SDL_RenderFillRect(g.renTop, &top);
    }
    if (session.overlayShown) {
        if (session.overlayDirty) SDL_UpdateTexture(g.texOverlay, NULL, pd_session_overlay(&session), TOP_W * 4);
        SDL_RenderCopy(g.renTop, g.texOverlay, NULL, &canvas);
    }
    if (perf && perfW > 0) {
        SDL_Rect src = { 0, 0, perfW, PD_PERF_H };
        SDL_UpdateTexture(g.texPerf, &src, perf, PD_PERF_W * 4);
        float k = (float) canvas.w / TOP_W;
        SDL_Rect dst = { canvas.x + (int) ((session.perfRight - perfW) * k), canvas.y + (int) (3 * k), (int) (perfW * k),
                         (int) (PD_PERF_H * k) };
        SDL_RenderCopy(g.renTop, g.texPerf, &src, &dst);
    }
    if (g.stacked) {
        SDL_RenderCopy(g.renTop, g.texUi, NULL, &bot);
        SDL_RenderPresent(g.renTop);
    } else {
        SDL_RenderPresent(g.renTop);
        SDL_SetRenderDrawColor(g.renBot, 0, 0, 0, 255);
        SDL_RenderClear(g.renBot);
        SDL_RenderCopy(g.renBot, g.texUi, NULL, &bot);
        SDL_RenderPresent(g.renBot);
    }
}

// Both panels as the player sees them (2x the session's canvases), for --shot.
static void write_shot(const char* path) {
    const int W = 800, H = 960;
    uint32_t* img = calloc((size_t) W * H, sizeof(uint32_t));
    if (!img) return;
    unsigned gw = GAME_W, gh = GAME_H;
    session.core->desiredVideoDimensions(session.core, &gw, &gh);
    const uint32_t* src = video;
    int sw = (int) gw, sh = (int) gh, stride = STRIDE;
    if (session.wideReady) {
        int ww = session.wideW, wh = session.wideH;
        memcpy(wideFilled, pd_session_wide(&session), (size_t) ww * wh * sizeof(uint32_t));
        const struct pd_wide_hole* hole = &session.wideHole;
        for (int y = 0; y < hole->h; y++)
            memcpy(wideFilled + (hole->y + y) * ww + hole->x, session.video + (hole->gameY + y) * STRIDE + hole->gameX,
                   (size_t) hole->w * sizeof(uint32_t));
        src = wideFilled, sw = ww, sh = wh, stride = ww;
    } else {
        src = session.video;
    }
    SDL_Rect panel = { 0, 0, W, H / 2 };
    SDL_Rect dst = session.wideReady ? canvas_rect(panel) : game_rect(panel, pd_session_screen(&session), sw, sh);
    for (int y = 0; y < dst.h; y++)
        for (int x = 0; x < dst.w; x++) {
            uint32_t p = src[(y * sh / dst.h) * stride + x * sw / dst.w];
            img[(dst.y + y) * W + dst.x + x] = (p & 0xFF) << 16 | (p & 0xFF00) | (p >> 16 & 0xFF);
        }
    SDL_Rect canvas = canvas_rect(panel);
    const uint32_t* ov = pd_session_overlay(&session);
    for (int y = 0; y < canvas.h && session.overlayShown; y++)
        for (int x = 0; x < canvas.w; x++) {
            uint32_t o = ov[(y * TOP_H / canvas.h) * TOP_W + x * TOP_W / canvas.w], a = o >> 24;
            uint32_t* d = &img[(canvas.y + y) * W + canvas.x + x], r = 0;
            for (int s = 0; s <= 16; s += 8) r |= ((((o >> s) & 0xFF) * a + ((*d >> s) & 0xFF) * (255 - a)) / 255) << s;
            *d = r;
        }
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W; x++)
            img[(H / 2 + y) * W + x] = bottomPx[(y * PD_UI_HEIGHT / (H / 2)) * PD_UI_WIDTH + x * PD_UI_WIDTH / W];
    for (int i = 0; i < W * H; i++) img[i] |= 0xFF000000u;
    pd_png_write(path, W, H, img);
    free(img);
}

// --- touch ---

// Goodix on the RG DS (Weston) is calibrated onto one half of the 1280-wide desktop: SDL still reports that half
// (0.5..1 or 0..0.5) for a 640 window. From the RG DS port (linux/host.c).
static float rgds_touch_x(float fx) {
    static int half;
    if (fx < 0.f) fx = 0.f;
    if (fx > 1.f) fx = 1.f;
    if (half == 0) {
        if (fx >= 0.62f) half = 1;
        else if (fx <= 0.38f) half = -1;
    }
    if (half > 0) {
        if (fx < 0.25f) return 1.f;
        if (fx < 0.5f) return 0.f;
        return (fx - 0.5f) * 2.f;
    }
    if (half < 0) {
        if (fx > 0.75f) return 0.f;
        if (fx > 0.5f) return 1.f;
        return fx * 2.f;
    }
    if (fx < 0.5f) return fx * 2.f;
    return (fx - 0.5f) * 2.f;
}

// A finger (0..1 over the touch panel) on the companion's 320x240. On BananaOS's stacked panels the glass is the
// bottom half of the tall display (the RG DS Plus's own scaling, PR #2 of the port).
static bool finger_to_ui(float fx, float fy, int* ox, int* oy) {
    if (g.bananaStack && g.stacked) {
        if (fy < 0.5f) return false;
        fy = (fy - 0.5f) * 2.f;
    }
    if (g.rgdsTouch) fx = rgds_touch_x(fx);
    fx = fx < 0.f ? 0.f : fx > 1.f ? 1.f : fx;
    fy = fy < 0.f ? 0.f : fy > 1.f ? 1.f : fy;
    *ox = (int) (fx * PD_UI_WIDTH);
    *oy = (int) (fy * PD_UI_HEIGHT);
    if (*ox >= PD_UI_WIDTH) *ox = PD_UI_WIDTH - 1;
    if (*oy >= PD_UI_HEIGHT) *oy = PD_UI_HEIGHT - 1;
    return true;
}

// A mouse pointer (window pixels) on the companion.
static bool mouse_to_ui(SDL_Window* win, int x, int y, int* ox, int* oy) {
    int ww, wh;
    SDL_GetWindowSize(win, &ww, &wh);
    if (g.stacked) {
        int topH = wh / 2;
        if (y < topH) return false;
        *ox = x * PD_UI_WIDTH / ww;
        *oy = (y - topH) * PD_UI_HEIGHT / (wh - topH);
        return true;
    }
    if (win != g.winBot) return false;
    *ox = x * PD_UI_WIDTH / ww;
    *oy = y * PD_UI_HEIGHT / wh;
    return true;
}

// --- buttons ---

// The player's buttons this loop, by what they do (a GBA key, or the app's own).
enum {
    B_A = 1 << 0, B_B = 1 << 1, B_SELECT = 1 << 2, B_START = 1 << 3, B_RIGHT = 1 << 4, B_LEFT = 1 << 5, B_UP = 1 << 6,
    B_DOWN = 1 << 7, B_R = 1 << 8, B_L = 1 << 9,
    B_X = 1 << 10,     // the companion's buttons (3DS X: the field's focus strip)
    B_Y = 1 << 11,     // QUICK MENU
    B_ZL = 1 << 12,    // the companion's previous tab
    B_ZR = 1 << 13,    // fast-forward, held
    B_QUICK = 1 << 14, // L3: QUICK MENU too
    B_TAB = 1 << 15,   // R3: the companion's next tab
};

static bool pad_labeled_nintendo(SDL_GameController* pad) {
    const char* n = SDL_GameControllerName(pad);
    return n && (strstr(n, "ANBERNIC") || strstr(n, "rk3568"));
}

static uint32_t buttons_from_pad(SDL_GameController* pad) {
    if (!pad) return 0;
    uint32_t b = 0;
    bool a = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A), bb = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B);
    bool x = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_X), y = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_Y);
    // SDL's standard map is by position (A = south). A map that names the buttons by their letters (the RG DS's, and
    // BananaOS's run-gba with --xbox) already has A on the east button.
    if (g.nintendo && !pad_labeled_nintendo(pad)) {
        bool t = a;
        a = bb, bb = t;
        t = x, x = y, y = t;
    }
    if (a) b |= B_A;
    if (bb) b |= B_B;
    if (x) b |= B_X;
    if (y) b |= B_Y;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START)) b |= B_START;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK)) b |= B_SELECT;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= B_UP;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= B_DOWN;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= B_LEFT;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= B_RIGHT;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) b |= B_L;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= B_R;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK)) b |= B_QUICK;
    if (SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK)) b |= B_TAB;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000) b |= B_ZL;
    if (SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000) b |= B_ZR;
    const int dead = 16000;
    Sint16 ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
    if (ay < -dead) b |= B_UP;
    if (ay > dead) b |= B_DOWN;
    if (ax < -dead) b |= B_LEFT;
    if (ax > dead) b |= B_RIGHT;
    return b;
}

static uint32_t buttons_from_keyboard(void) {
    const Uint8* k = SDL_GetKeyboardState(NULL);
    uint32_t b = 0;
    if (k[SDL_SCANCODE_UP]) b |= B_UP;
    if (k[SDL_SCANCODE_DOWN]) b |= B_DOWN;
    if (k[SDL_SCANCODE_LEFT]) b |= B_LEFT;
    if (k[SDL_SCANCODE_RIGHT]) b |= B_RIGHT;
    if (k[SDL_SCANCODE_Z]) b |= B_A;
    if (k[SDL_SCANCODE_X]) b |= B_B;
    if (k[SDL_SCANCODE_RETURN]) b |= B_START;
    if (k[SDL_SCANCODE_BACKSPACE]) b |= B_SELECT;
    if (k[SDL_SCANCODE_Q]) b |= B_L;
    if (k[SDL_SCANCODE_E]) b |= B_R;
    if (k[SDL_SCANCODE_TAB]) b |= B_X;
    if (k[SDL_SCANCODE_F]) b |= B_Y;
    if (k[SDL_SCANCODE_1]) b |= B_ZL;
    if (k[SDL_SCANCODE_SPACE]) b |= B_ZR;
    return b;
}

static uint32_t gba_keys(uint32_t b) {
    return b & 0x3FF; // B_A .. B_L are the GBA's own bits (PD_KEY_*)
}

static int stick_angle(void) {
    if (!g.pad) return -1;
    float x = SDL_GameControllerGetAxis(g.pad, SDL_CONTROLLER_AXIS_RIGHTX) / 32768.f;
    float y = -SDL_GameControllerGetAxis(g.pad, SDL_CONTROLLER_AXIS_RIGHTY) / 32768.f;
    if (x * x + y * y < 0.45f * 0.45f) return -1;
    float a = atan2f(x, y) * 180.0f / 3.14159265f;
    return (int) (a < 0 ? a + 360 : a) % 360;
}

static void open_first_pad(void) {
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (!SDL_IsGameController(i)) continue;
        g.pad = SDL_GameControllerOpen(i);
        if (g.pad) {
            logf_("pad: %s", SDL_GameControllerName(g.pad));
            return;
        }
    }
}

// --- the game ---

static void base_of(const char* path, char* base, size_t len) {
    const char* slash = strrchr(path, '/');
    snprintf(base, len, "%s", slash ? slash + 1 : path);
    char* dot = strrchr(base, '.');
    if (dot) *dot = 0;
}

static uint8_t* read_whole(const char* path, size_t* len) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = n > 0 ? malloc((size_t) n) : NULL;
    if (buf && fread(buf, 1, (size_t) n, f) != (size_t) n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = buf ? (size_t) n : 0;
    return buf;
}

static int run_game(const char* romPath) {
    struct game_files files;
    base_of(romPath, files.base, sizeof(files.base));
    snprintf(files.save, sizeof(files.save), "%s/%s.sav", g.saves, files.base);

    size_t romLen = 0;
    // The whole ROM in memory, kept for the run: a GPIO write swaps mGBA's own mapping of a mapped file (FireRed),
    // which would leave the session's pointer dangling (upstream's pd_sim does the same).
    uint8_t* romBytes = read_whole(romPath, &romLen);
    if (!romBytes) {
        logf_("can't read %s: %s", romPath, strerror(errno));
        return 1;
    }
    struct pd_game game;
    pd_game_detect(&game, romBytes, romLen);
    backup_save(files.base, files.save);

    struct mCore* core = NULL;
    bool armgba = g.useArmgba && pd_armgba_wants(romBytes, romLen);
    if (armgba) {
        struct pd_armgba_host emu = { .audio = armgba_audio, .systemDir = g.system, .workDir = g.work, .threaded = true };
        char error[256] = "";
        core = pd_armgba_load(romPath, files.save, &emu, error, sizeof(error));
        if (!core) {
            logf_("armGBA: %s; trying mGBA", error);
            armgba = false;
        } else {
            free(romBytes);
            romBytes = NULL;
            armStream = SDL_NewAudioStream(AUDIO_S16SYS, 2, PD_ARMGBA_SAMPLE_RATE, AUDIO_S16SYS, 2, AUDIO_RATE);
            core->setVideoBuffer(core, (color_t*) video, STRIDE);
            core->reset(core);
            logf_("game: %s on armGBA (%s)", files.base, pd_armgba_recompiling() ? "recompiler" : "interpreter");
        }
    }
    if (!core) {
        struct VFile* rom = VFileFromMemory(romBytes, romLen);
        core = rom ? mCoreFindVF(rom) : NULL;
        if (!core || !core->init(core)) {
            logf_("not a game mGBA plays: %s", romPath);
            return 1;
        }
        mCoreInitConfig(core, NULL);
        core->setVideoBuffer(core, (color_t*) video, STRIDE);
        if (core->platform(core) == mPLATFORM_GB) {
            mCoreConfigSetIntValue(&core->config, "sgb.borders", 0);
            core->reloadConfigOption(core, "sgb.borders", &core->config);
            mCoreConfigSetIntValue(&core->config, "volume", 0x80);
            core->reloadConfigOption(core, "volume", &core->config);
        }
        core->setAudioBufferSize(core, AUDIO_SAMPLES);
        if (!core->loadROM(core, rom)) {
            logf_("mGBA couldn't load %s", romPath);
            return 1;
        }
        struct VFile* save = VFileOpen(files.save, O_CREAT | O_RDWR);
        if (save) core->loadSave(core, save);
        else logf_("save: can't open %s: %s", files.save, strerror(errno));
        if (core->platform(core) == mPLATFORM_GBA) ((struct GBA*) core->board)->idleOptimization = IDLE_LOOP_DETECT;
        double ratio = GBAAudioCalculateRatio(1, GBA_FPS, 1);
        if (core->platform(core) == mPLATFORM_GB) {
            gbAudioOn = pk_gb_audio_attach(&gbAudio, core, AUDIO_RATE * ratio);
        } else {
            stream.postAudioBuffer = post_audio;
            core->setAVStream(core, &stream);
            blip_set_rates(core->getAudioChannel(core, 0), core->frequency(core), AUDIO_RATE * ratio);
            blip_set_rates(core->getAudioChannel(core, 1), core->frequency(core), AUDIO_RATE * ratio);
        }
        core->reset(core);
        logf_("game: %s on mGBA", files.base);
    }
    files.stateTag = armgba ? "" : core->platform(core) == mPLATFORM_GBA ? ".mgba" : "";
    pk_heal_rtc(core);

    memset(&session, 0, sizeof(session));
    session.game = game;
    session.game.sha1[0] = 0;
    struct pd_session_host host = { .statePath = state_path, .backupSave = backup_for_load, .settingsChanged = settings_changed,
                                    .cheatPath = cheat_path, .ctx = &files, .flightAreaPath = flight_area_path,
                                    .nuzlockePath = nuzlocke_path };
    session.host = (struct pd_host_info) { .count = 3 };
    session.host.labels[0] = "FILE";
    snprintf(session.host.values[0], sizeof(session.host.values[0]), "%s", files.base);
    session.host.labels[1] = "SPEED|emulation";
    snprintf(session.host.values[1], sizeof(session.host.values[1]), "-");
    session.host.labels[2] = "BUILD";
    snprintf(session.host.values[2], sizeof(session.host.values[2]), "%s", RGDS_VERSION);
    bool charging = false;
    int pct = battery_pct(&charging);
    session.host.batteryPct = pct >= 0 ? pct : 100;
    session.host.charging = charging;
    pd_session_start(&session, core, video, &settings, &host);
    logf_("%s (%s rev %d, sha1 %s): %s", session.game.title, session.game.code, session.game.revision, session.game.sha1,
          session.game.cfg ? "companion supported" : session.game.unsupported);
    apply_volume();

    struct pd_canvas bottom;
    pd_canvas_init(&bottom, PD_UI_WIDTH, PD_UI_HEIGHT, bottomPx);
    session.redraw = true;

    uint32_t prev = 0, withheld = 0;
    bool touching = false, leave = false, quit = false;
    int heldFor[4] = { 0 };
    uint64_t leaveSince = 0;
    uint64_t start = clock_ns(), lastTick = start, nextFrame = start, fpsStart = start, batteryAt = start;
    const uint64_t frameNs = (uint64_t) (1e9 / GBA_FPS);
    unsigned fpsFrames = 0, loops = 0;
    const uint32_t* perf = NULL;
    int perfW = 0;
    while (!leave && !quit) {
        // Touch and mouse first: a tap is the companion's.
        SDL_Event e;
        int tx = -1, ty = -1;
        bool up = false;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit = true; break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!g.pad) open_first_pad();
                break;
            case SDL_FINGERDOWN:
            case SDL_FINGERMOTION:
                if (finger_to_ui(e.tfinger.x, e.tfinger.y, &tx, &ty)) touching = true;
                break;
            case SDL_FINGERUP:
                if (touching) up = true;
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEMOTION:
                if (e.type == SDL_MOUSEMOTION && !(e.motion.state & SDL_BUTTON_LMASK)) break;
                if (e.type == SDL_MOUSEBUTTONDOWN && e.button.which == SDL_TOUCH_MOUSEID) break;
                if (e.type == SDL_MOUSEMOTION && e.motion.which == SDL_TOUCH_MOUSEID) break;
                {
                    int x = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x, y = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
                    if (mouse_to_ui(SDL_GetWindowFromID(e.type == SDL_MOUSEMOTION ? e.motion.windowID : e.button.windowID), x, y, &tx, &ty))
                        touching = true;
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.which != SDL_TOUCH_MOUSEID && touching) up = true;
                break;
            case SDL_MOUSEWHEEL: {
                int mx, my, ox, oy;
                SDL_GetMouseState(&mx, &my);
                if (mouse_to_ui(SDL_GetMouseFocus(), mx, my, &ox, &oy) && pd_ui_wheel(&session.ui, ox, oy, e.wheel.y)) session.redraw = true;
                break;
            }
            case SDL_KEYDOWN:
                if (e.key.keysym.sym == SDLK_F11 && !g.stacked) {
                    Uint32 fs = SDL_GetWindowFlags(g.winTop) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(g.winTop, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                }
                if (e.key.keysym.sym == SDLK_F12) write_shot("pokedaisy-shot.png");
                break;
            default: break;
            }
        }
        if (tx >= 0) {
            if (pd_ui_touch(&session.ui, tx, ty, true)) {
                if (session.ui.touchScrollOnly) session.redrawScroll = true;
                else session.redraw = true;
            }
        }
        bool urgent = false;
        if (up) {
            if (pd_ui_touch(&session.ui, 0, 0, false)) {
                if (session.ui.touchScrollOnly) session.redrawScroll = true;
                else session.redraw = true;
            }
            touching = false;
            urgent = true;
        }

        uint32_t held = buttons_from_pad(g.pad) | buttons_from_keyboard();
        uint32_t down = held & ~prev;
        prev = held;
        if ((down & (B_X | B_ZL | B_TAB)) || (session.ui.keyFocus && down)) urgent = true;

        // X + Y held a second: leave the game (the RG DS port's), as SELECT + START is the game's own soft reset.
        if ((held & (B_X | B_Y)) == (B_X | B_Y)) {
            uint64_t now = clock_ns();
            if (!leaveSince) leaveSince = now;
            else if (now - leaveSince >= (uint64_t) LEAVE_HOLD_MS * 1000000u) leave = true;
            withheld |= held;
        } else {
            leaveSince = 0;
        }

        // The companion's buttons (the 3DS's X focus, ZL / R3 the tabs).
        if (session.ui.keyFocus) {
            static const uint32_t DIRS[4] = { B_UP, B_DOWN, B_LEFT, B_RIGHT };
            if (down & (B_X | B_START)) pd_session_set_focus(&session, false);
            else if ((down & B_B) && !pd_ui_back(&session.ui)) pd_session_set_focus(&session, false);
            else if (down & B_A) pd_ui_focus_press(&session.ui);
            else if (down & (B_L | B_R)) pd_ui_next_tab(&session.ui, (down & B_L) ? -1 : 1);
            for (int i = 0; i < 4; i++) {
                heldFor[i] = held & DIRS[i] ? heldFor[i] + 1 : 0;
                if ((down & DIRS[i]) || (heldFor[i] >= 24 && heldFor[i] % 6 == 0)) {
                    pd_ui_focus_move(&session.ui, i);
                    session.redraw = true;
                }
            }
            if (down) session.redraw = true;
            withheld |= held;
        } else {
            if ((down & B_X) && !(held & B_Y)) {
                if (pd_session_can_focus(&session)) {
                    pd_session_set_focus(&session, true);
                    withheld |= held;
                } else {
                    pd_ui_back(&session.ui);
                }
                session.redraw = true;
            }
            if (down & B_ZL) { pd_ui_next_tab(&session.ui, -1); session.redraw = true; }
            if (down & B_TAB) { pd_ui_next_tab(&session.ui, 1); session.redraw = true; }
        }
        withheld &= held;
        if (urgent) session.snapshotRequested = true;

        enum pd_action action = pd_ui_take_action(&session.ui);
        if (!pd_session_action(&session, action)) {
            switch (action) {
            case PD_ACTION_LEAVE_GAME: leave = true; break;
            case PD_ACTION_RESTART_GAME:
                pk_finish_save(core, PK_FINISH_SAVE_FRAMES, NULL);
                pd_writer_drain();
                core->reset(core);
                pk_heal_rtc(core);
                break;
            case PD_ACTION_SETTINGS_CHANGED:
                pd_settings_save(&settings, g.settingsPath);
                apply_volume();
                break;
            default: break;
            }
        }
        if (leave) break;

        uint64_t now = clock_ns();
        struct pd_input in = { .held = gba_keys(held & ~withheld), .down = gba_keys(down & ~withheld),
                               .quickMenu = (down & (B_Y | B_QUICK)) && !(held & B_X) && !session.ui.keyFocus,
                               .ffHeld = (held & B_ZR) != 0, .stickAngle = stick_angle() };
        unsigned before = session.frame;
        pd_session_tick(&session, &in, (unsigned) ((now - lastTick) / 1000000u));
        lastTick = now;
        gb_audio_pump();
        unsigned frames = session.frame - before;
        g.audioMuted = settings.gameMuted || (session.ff && settings.ffMusicOff);
        fpsFrames += frames;
        loops++;

        if (now - fpsStart >= 1000000000u) {
            unsigned pct = (unsigned) ((uint64_t) fpsFrames * 100 * 1000000000u / ((now - fpsStart) * GBA_FPS));
            snprintf(session.host.values[1], sizeof(session.host.values[1]), "%u%% (%u FPS)", pct,
                     (unsigned) ((uint64_t) fpsFrames * 1000000000u / (now - fpsStart)));
            perf = settings.showPerf ? pd_session_perf(fpsFrames * 10, 0, &perfW) : NULL;
            fpsFrames = 0;
            fpsStart = now;
            if (session.ui.tab == PD_TAB_SETTINGS) session.redraw = true;
        }
        if (now - batteryAt >= 30000000000ull) {
            batteryAt = now;
            pct = battery_pct(&charging);
            if (pct >= 0) session.host.batteryPct = pct;
            session.host.charging = charging;
        }

        if (session.redraw || session.redrawScroll) {
            pd_session_draw(&session, &bottom);
            upload_bottom();
        }
        present(perf, perfW);
        if (session.overlayDirty) session.overlayDirty = false;

        if (g.shotPath && loops >= (unsigned) g.shotFrames) {
            pd_session_draw(&session, &bottom);
            write_shot(g.shotPath);
            logf_("shot: %s", g.shotPath);
            leave = true;
        }

        // Pacing: one GBA frame a loop at 1x (the session runs several itself in fast-forward); vsync, where SDL has
        // it, may already have waited.
        nextFrame += frameNs;
        now = clock_ns();
        if (nextFrame > now) {
            uint64_t wait = nextFrame - now;
            if (wait > 1000000) SDL_Delay((Uint32) (wait / 1000000));
        } else if (now - nextFrame > 4 * frameNs) {
            nextFrame = now; // too far behind (a slow scene, a long load): don't race to catch up
        }
    }

    g.audioMuted = true;
    pk_finish_save(core, PK_FINISH_SAVE_FRAMES, NULL);
    pd_writer_drain();
    if (gbAudioOn) pk_gb_audio_detach(&gbAudio, core);
    gbAudioOn = false;
    pd_session_wide_finish();
    core->deinit(core);
    if (armStream) SDL_FreeAudioStream(armStream);
    armStream = NULL;
    if (g.audio) SDL_ClearQueuedAudio(g.audio);
    g.audioMuted = false;
    free(romBytes);
    logf_("game: closed");
    return quit ? 2 : 0;
}

static void usage(void) {
    fprintf(stderr,
            "PokeDaisy for the Anbernic RG DS (%s)\n"
            "usage: pokedaisy [options] GAME.gba|.gb|.gbc\n"
            "  --home DIR        data folder: saves/, states/, backups/, settings (default ~/.local/share/pokedaisy)\n"
            "  --layout MODE     auto | stacked | dual | window\n"
            "  --xbox            SDL's A is the GBA's A (BananaOS's run-gba maps A to the east button already)\n"
            "  --core mgba|armgba  the GBA emulator (default mgba; armgba uses its aarch64 recompiler)\n"
            "  --shot FILE [N]   run N loops (default 600), write both panels to FILE (PNG) and quit\n"
            "  --version\n",
            RGDS_VERSION);
}

int main(int argc, char** argv) {
    const char* home = getenv("POKEDAISY_HOME");
    const char* rom = NULL;
    enum layout layout = LAYOUT_AUTO;
    g.nintendo = true;
    const char* coreName = getenv("POKEDAISY_CORE");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--home") && i + 1 < argc) home = argv[++i];
        else if (!strcmp(argv[i], "--layout") && i + 1 < argc) {
            const char* m = argv[++i];
            layout = !strcmp(m, "stacked") ? LAYOUT_STACKED : !strcmp(m, "dual") ? LAYOUT_DUAL
                   : !strcmp(m, "window") ? LAYOUT_WINDOW : LAYOUT_AUTO;
        } else if (!strcmp(argv[i], "--xbox")) g.nintendo = false;
        else if (!strcmp(argv[i], "--core") && i + 1 < argc) coreName = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            g.shotPath = argv[++i];
            g.shotFrames = 600;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') g.shotFrames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--version")) {
            printf("%s\n", RGDS_VERSION);
            return 0;
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage();
            return 0;
        } else if (argv[i][0] != '-') rom = argv[i];
        else {
            usage();
            return 2;
        }
    }
    if (!rom) {
        usage();
        return 2;
    }
    g.useArmgba = coreName && !strcasecmp(coreName, "armgba");

    if (home) snprintf(g.home, sizeof(g.home), "%s", home);
    else snprintf(g.home, sizeof(g.home), "%s/.local/share/pokedaisy", getenv("HOME") ? getenv("HOME") : ".");
    snprintf(g.saves, sizeof(g.saves), "%s/saves", g.home);
    snprintf(g.states, sizeof(g.states), "%s/states", g.home);
    snprintf(g.backups, sizeof(g.backups), "%s/backups", g.home);
    snprintf(g.romArt, sizeof(g.romArt), "%s/rom-art", g.home);
    snprintf(g.system, sizeof(g.system), "%s/system", g.home);
    snprintf(g.work, sizeof(g.work), "%s/armgba", g.home);
    // Upstream's settings.ini is not the earlier RG DS port's (the same keys mean other things): a file of its own.
    snprintf(g.settingsPath, sizeof(g.settingsPath), "%s/pokedaisy-1.7.ini", g.home);
    mkdir_p(g.saves);
    mkdir_p(g.states);
    mkdir_p(g.backups);
    mkdir_p(g.romArt);
    mkdir_p(g.work);
    char logPath[PATH_MAX];
    snprintf(logPath, sizeof(logPath), "%s/pokedaisy-1.7.log", g.home);
    logFile = fopen(logPath, "w");
    logf_("PokeDaisy RG DS %s", RGDS_VERSION);

    mLogSetDefaultLogger(&silentLogger);
    pd_settings_defaults(&settings);
    if (!pd_settings_load(&settings, g.settingsPath)) {
        // First start: the whole top panel, as the earlier RG DS Plus build had it.
        settings.screenMode = PD_SCREEN_STRETCH;
        pd_settings_save(&settings, g.settingsPath);
    }
    pd_romart_cache_dir(g.romArt);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        logf_("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (!video_init(layout)) {
        logf_("video: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_Rect top, bot;
    panel_rects(&top, &bot);
    logf_("screens: %s, top %dx%d, bottom %dx%d%s", g.layout == LAYOUT_DUAL ? "dual" : g.layout == LAYOUT_STACKED ? "stacked" : "window",
          top.w, top.h, bot.w, bot.h, g.bananaStack ? " (BananaOS stack)" : "");
    audio_init();
    open_first_pad();
    int rc = run_game(rom);
    pd_settings_save(&settings, g.settingsPath);
    pd_writer_exit();
    if (g.pad) SDL_GameControllerClose(g.pad);
    if (g.audio) SDL_CloseAudioDevice(g.audio);
    SDL_Quit();
    if (logFile) fclose(logFile);
    return rc == 2 ? 0 : rc;
}
