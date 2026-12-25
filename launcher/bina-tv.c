// bina-tv: a small fullscreen TV launcher that draws straight to KMS/DRM.
// It sleeps in poll() when nothing changes, and it releases the display while an app runs.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <SDL.h>
#include <SDL_ttf.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/uinput.h>
#include <math.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define W 1920
#define H 1080
#define MAXAPPS 12
#define MAXDEV 32
#define MPV_SOCK "/run/bina-tv/mpv.sock"
#define CTL_SOCK "/run/bina-tv/control.sock"  // commands from the phone remote (bina-remote)
#define STATE    "/run/bina-tv/state"
#define KBD_NAME "Bina TV phone remote"

typedef enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK, K_HOME, K_PLAY, K_STOP, K_NEXT, K_PREV, K_CHAR } Key;
typedef enum { T_CHANNELS, T_FILES, T_WEB, T_NETWORK, T_POWER, T_YOUTUBE } AppType;
typedef enum { S_HOME, S_LIST, S_NET, S_KEYS } Screen;
typedef struct { char name[64], target[512]; AppType type; SDL_Color col; } App;
enum { I_PLAY, I_DIR, I_SYSTEM, I_VIDEO, I_CHANNEL, I_COMMAND, I_KEYBOARD, I_WIFI };  // what OK does on a list row
typedef struct { char label[256], sub[160], arg[1024], chan[64], chname[128]; int kind; } Item;
typedef struct { char wifi[64], eth[64]; int clients; bool eth_link; } Net;

static App apps[MAXAPPS]; static int napps, sel;
static Item *items; static int nitems, isel; static float scroll_y;
static char list_title[256], cur_dir[1024], root_dir[1024], conf_dir[512];
static AppType list_type;
static Screen screen = S_HOME;
static Net net; static char ssid[96], signal_txt[32];
static struct { Item *items; int nitems, isel; char title[256]; } stack[8]; static int nstack;  // YouTube pages to go back to
static pid_t yt_pid; static int yt_in = -1, yt_out = -1, yt_len, yt_skip, yt_waiting;  // yt_waiting: requests not answered yet
static int ctl_fd = -1, kbd_fd = -1; static char pending[2100], now_title[300]; static const char *now_kind = ""; static bool now_live;
static bool yt_push; static char yt_buf[16384], busy[300];
static int wifi_fd = -1, wifi_len; static char wifi_buf[4096], join_name[64], join_id[70], join_sec[8]; static bool joining;  // the WiFi menu
static bool password, shift_down; static int layer;  // the keyboard asks for a WiFi password; its layer: small, capitals, symbols
static char query[100], typed; static int key_x, key_y; static bool typing;
static char toast[256]; static Uint32 toast_until;
static SDL_Window *win; static SDL_Renderer *ren;
static TTF_Font *f_mid, *f_small, *f_clock;
static float focus[MAXAPPS]; static bool dirty = true;
static struct { int fd; char path[300]; } devs[MAXDEV]; static int ndevs, ino_fd = -1, nl_fd = -1;
static volatile sig_atomic_t quit_flag;

static const SDL_Color WHITE = {245, 247, 250, 255}, MUTED = {150, 160, 178, 255};

static void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr);
}
static void show_toast(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(toast, sizeof toast, fmt, ap); va_end(ap);
    toast_until = SDL_GetTicks() + 5000; dirty = true;
}
static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

// ---------------------------------------------------------------- configuration
static void add_app(const char *name, AppType t, const char *target, unsigned rgb) {
    if (napps == MAXAPPS) return;
    App *a = &apps[napps++];
    snprintf(a->name, sizeof a->name, "%s", name);
    snprintf(a->target, sizeof a->target, "%s", target ? target : "");
    a->type = t; a->col = (SDL_Color){rgb >> 16, rgb >> 8, rgb, 255};
}
static void load_apps(void) {
    char path[600], line[1024];
    snprintf(path, sizeof path, "%s/apps.conf", conf_dir);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        char *p = trim(line), *fld[4] = {"", "", "", ""};
        if (!*p || *p == '#') continue;
        for (int i = 0; i < 4 && p; i++) fld[i] = trim(strsep(&p, "|"));
        static const char *types[] = {"channels", "files", "web", "network", "power", "youtube"};
        int t = -1;
        for (int i = 0; i < 6; i++) if (!strcasecmp(fld[1], types[i])) t = i;
        if (t < 0 || !*fld[0]) { say("apps.conf: ignored line for '%s'", fld[0]); continue; }
        unsigned rgb = 0x3b82f6;
        if (*fld[3] == '#') rgb = strtoul(fld[3] + 1, NULL, 16);
        add_app(fld[0], t, fld[2], rgb);
    }
    if (f) fclose(f);
    if (!napps) {  // the box must stay usable if the file is missing or broken
        add_app("Live TV", T_CHANNELS, "playlist.m3u", 0xe5484d);
        add_app("Videos", T_FILES, "/media", 0x8e4ec6);
        add_app("Network", T_NETWORK, "", 0x12a594);
        add_app("Power", T_POWER, "", 0x64748b);
    }
}

// ---------------------------------------------------------------- drawing
typedef struct { char key[300]; SDL_Texture *t; int w, h; unsigned used; } Cached;
static Cached cache[160]; static unsigned tick_no;

static void cache_clear(void) {
    for (int i = 0; i < 160; i++) { if (cache[i].t) SDL_DestroyTexture(cache[i].t); cache[i] = (Cached){0}; }
}
static Cached *cache_slot(const char *key, bool *hit) {
    Cached *old = &cache[0];
    for (int i = 0; i < 160; i++) {
        if (cache[i].t && !strcmp(cache[i].key, key)) { cache[i].used = ++tick_no; *hit = true; return &cache[i]; }
        if (cache[i].used < old->used) old = &cache[i];
    }
    if (old->t) SDL_DestroyTexture(old->t);
    memset(old, 0, sizeof *old);
    snprintf(old->key, sizeof old->key, "%s", key);
    old->used = ++tick_no; *hit = false;
    return old;
}
static void texture_from(Cached *c, SDL_Surface *s) {
    if (!s) return;
    c->w = s->w; c->h = s->h; c->t = SDL_CreateTextureFromSurface(ren, s); SDL_FreeSurface(s);
}
// align: 0 left, 1 centre, 2 right. maxw cuts long text with an ellipsis.
static void text(TTF_Font *f, const char *str, int x, int y, SDL_Color col, int align, int maxw) {
    if (!f || !str || !*str) return;
    char buf[260]; snprintf(buf, sizeof buf, "%s", str);
    int w = 0;
    if (maxw > 0 && !TTF_SizeUTF8(f, buf, &w, NULL) && w > maxw) {
        size_t n = strlen(buf);
        if (n > sizeof buf - 5) n = sizeof buf - 5;
        while (n > 0) {
            do n--; while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80);
            strcpy(buf + n, "\xE2\x80\xA6");
            if (TTF_SizeUTF8(f, buf, &w, NULL) || w <= maxw) break;
        }
    }
    char key[300]; bool hit;
    snprintf(key, sizeof key, "%p|%s", (void *)f, buf);
    Cached *c = cache_slot(key, &hit);
    if (!hit) texture_from(c, TTF_RenderUTF8_Blended(f, buf, (SDL_Color){255, 255, 255, 255}));
    if (!c->t) return;
    SDL_SetTextureColorMod(c->t, col.r, col.g, col.b); SDL_SetTextureAlphaMod(c->t, col.a);
    SDL_Rect d = {align == 1 ? x - c->w / 2 : align == 2 ? x - c->w : x, y, c->w, c->h};
    SDL_RenderCopy(ren, c->t, NULL, &d);
}
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float sd_box(float x, float y, float hw, float hh, float r) {
    float dx = fabsf(x) - hw + r, dy = fabsf(y) - hh + r;
    return hypotf(fmaxf(dx, 0), fmaxf(dy, 0)) + fminf(fmaxf(dx, dy), 0) - r;
}
static SDL_Surface *mask_surface(int w, int h) { return SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888); }
static void put(SDL_Surface *s, int x, int y, float a) {
    ((Uint32 *)((Uint8 *)s->pixels + y * s->pitch))[x] = ((Uint32)(clampf(a, 0, 1) * 255) << 24) | 0xffffff;
}
// Rounded rectangle; soft > 0 makes a blurred glow of that radius around it. Only the corners are computed:
// one small texture per radius is cut into nine pieces and its middle is stretched to any size.
static void rrect(float x, float y, int w, int h, int r, int soft, SDL_Color col, float scale) {
    char key[300]; bool hit;
    snprintf(key, sizeof key, "#r%d,%d", r, soft);
    Cached *c = cache_slot(key, &hit);
    int pad = soft ? soft : 1, k = pad + r, n = 2 * k + 2;
    if (!hit) {
        SDL_Surface *s = mask_surface(n, n);
        if (!s) return;
        for (int j = 0; j < n / 2; j++) for (int i = 0; i < n / 2; i++) {
            float d = sd_box(i + .5f - n / 2.f, j + .5f - n / 2.f, r + 1, r + 1, r), a = clampf(soft ? 1 - d / soft : .5f - d, 0, 1);
            if (soft) a *= a;
            put(s, i, j, a); put(s, n - 1 - i, j, a); put(s, i, n - 1 - j, a); put(s, n - 1 - i, n - 1 - j, a);
        }
        texture_from(c, s);
    }
    if (!c->t) return;
    float cx = x + w / 2.f, cy = y + h / 2.f, hw = w * scale / 2, hh = h * scale / 2, ks = k * scale, ps = pad * scale;
    float X[4] = {cx - hw - ps, cx - hw - ps + ks, cx + hw + ps - ks, cx + hw + ps}, Y[4] = {cy - hh - ps, cy - hh - ps + ks, cy + hh + ps - ks, cy + hh + ps};
    const float T[4] = {0, (float)k / n, (float)(k + 2) / n, 1};
    SDL_Vertex v[16]; int idx[54], m = 0;  // one mesh with shared corners, so there can be no gaps between the pieces
    for (int i = 0; i < 16; i++) v[i] = (SDL_Vertex){{X[i % 4], Y[i / 4]}, col, {T[i % 4], T[i / 4]}};
    for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
        int q = j * 4 + i; const int t[6] = {q, q + 1, q + 4, q + 1, q + 5, q + 4};
        for (int e = 0; e < 6; e++) idx[m++] = t[e];
    }
    SDL_RenderGeometry(ren, c->t, v, 16, idx, m);
}
static float icon_sdf(AppType t, float x, float y) {  // x and y in -1..1, returns a distance
    float r = hypotf(x, y);
    switch (t) {
    case T_CHANNELS: {
        float tv = fabsf(sd_box(x, y - .08f, .85f, .58f, .14f)) - .065f;
        float tri = fmaxf(-x - .2f, fabsf(y - .08f) * .866f + x * .5f - .17f);
        float ant = fmaxf(fabsf(fabsf(x) + (y + .5f) * .9f) - .06f, fmaxf(y + .5f, -y - .95f));
        return fminf(fminf(tv, tri), ant);
    }
    case T_FILES: {
        float body = sd_box(x, y - .1f, .85f, .55f, .1f), tab = sd_box(x + .45f, y + .45f, .4f, .2f, .08f);
        float tri = fmaxf(-x - .17f, fabsf(y - .1f) * .866f + x * .5f - .17f);
        return fmaxf(fminf(body, tab), -tri);
    }
    case T_WEB: {
        float ring = fabsf(r - .8f) - .06f, mer = fabsf(hypotf(x / .45f, y / 1.f) - .8f) * .45f - .05f;
        float bars = fminf(fabsf(y) - .05f, fminf(fabsf(y - .4f) - .045f, fabsf(y + .4f) - .045f));
        return fminf(fminf(ring, fmaxf(mer, r - .8f)), fmaxf(fminf(bars, fabsf(x) - .05f), r - .8f));
    }
    case T_NETWORK: {
        float yy = y - .6f, rr = hypotf(x, yy), wedge = (fabsf(x) + yy) * .707f;
        float arcs = fminf(fabsf(rr - .5f) - .08f, fminf(fabsf(rr - .88f) - .08f, fabsf(rr - 1.26f) - .08f));
        return fminf(rr - .16f, fmaxf(arcs, wedge));
    }
    case T_YOUTUBE: {
        float body = sd_box(x, y, .9f, .64f, .26f), tri = fmaxf(-x - .22f, fabsf(y) * .866f + x * .5f - .2f);
        return fmaxf(body, -tri);
    }
    default: {
        float ring = fmaxf(fabsf(hypotf(x, y - .08f) - .7f) - .075f, -fmaxf(fabsf(x) - .28f, y));
        return fminf(ring, sd_box(x, y + .5f, .075f, .42f, .07f));
    }
    }
}
static void icon(AppType t, float cx, float cy, int size, SDL_Color col) {
    char key[300]; bool hit;
    snprintf(key, sizeof key, "#i%d,%d", t, size);
    Cached *c = cache_slot(key, &hit);
    if (!hit) {
        SDL_Surface *s = mask_surface(size, size);
        if (!s) return;
        for (int j = 0; j < size; j++) for (int i = 0; i < size; i++)
            put(s, i, j, .5f - icon_sdf(t, (i + .5f) / size * 2 - 1, (j + .5f) / size * 2 - 1) * size / 2);
        texture_from(c, s);
    }
    if (!c->t) return;
    SDL_SetTextureColorMod(c->t, col.r, col.g, col.b); SDL_SetTextureAlphaMod(c->t, col.a);
    SDL_FRect d = {cx - size / 2.f, cy - size / 2.f, size, size};
    SDL_RenderCopyF(ren, c->t, NULL, &d);
}
static void background(void) {
    SDL_Color a = {16, 20, 32, 255}, b = {7, 9, 15, 255};
    SDL_Vertex v[4] = {{{0, 0}, a, {0, 0}}, {{W, 0}, a, {0, 0}}, {{0, H}, b, {0, 0}}, {{W, H}, b, {0, 0}}};
    int idx[6] = {0, 1, 2, 1, 3, 2};
    SDL_RenderGeometry(ren, NULL, v, 4, idx, 6);
}
static bool clock_ok(void) { return access("/run/systemd/timesync/synchronized", F_OK) == 0 || getenv("BINA_SHOT"); }

static void draw_header(const char *title) {
    text(f_mid, title, 110, 78, WHITE, 0, 1100);
    if (clock_ok()) {
        time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
        char b[64]; strftime(b, sizeof b, "%H:%M", &tm); text(f_clock, b, W - 110, 56, WHITE, 2, 0);
        strftime(b, sizeof b, "%A %-d %B", &tm); text(f_small, b, W - 110, 142, MUTED, 2, 0);
    }
}
// ---------------------------------------------------------------- health: what the box says about itself on the TV
static struct { char model[80], power[80], disk[60], failed[160], wifi[160]; int temp; bool power_bad, disk_bad, wifi_bad, booted; } health;
static struct { int fd, len; pid_t pid; Uint32 last; char buf[400]; } probe = {.fd = -1};
static Uint32 wifi_since;   // when the present WiFi trouble began
static bool read_line(const char *path, char *b, size_t n) {
    *b = 0; int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return false;
    ssize_t r = read(fd, b, n - 1); close(fd); b[r > 0 ? r : 0] = 0; b[strcspn(b, "\n")] = 0; return r > 0;
}
static void read_health(void) {
    char b[200], old[sizeof health]; memcpy(old, &health, sizeof health); const char *root = getenv("BINA_SYS"); if (!root) root = ""; char p[300];
    #define SYS(x) (snprintf(p, sizeof p, "%s" x, root), p)
    if (!*health.model) read_line(SYS("/proc/device-tree/model"), health.model, sizeof health.model);
    int t = read_line(SYS("/sys/class/thermal/thermal_zone0/temp"), b, sizeof b) ? atoi(b) / 1000 : 0;
    if (abs(t - health.temp) >= 2 || (t >= 80) != (health.temp >= 80)) health.temp = t;  // no redraw for every degree
    unsigned th = read_line(SYS("/sys/devices/platform/soc/soc:firmware/get_throttled"), b, sizeof b) ? strtoul(b, NULL, 16) : 0;
    health.power_bad = th & 1;   // bit 0: too low now, bit 16: was too low since start
    snprintf(health.power, sizeof health.power, "%s", th & 1 ? "Too low, use a 5 V 2.5 A supply" : th & 0x10000 ? "Was too low at times" : "Good");
    struct statvfs v; if (!statvfs("/", &v)) {
        double gb = (double)v.f_bavail * v.f_frsize / 1e9; bool ro = v.f_flag & ST_RDONLY; health.disk_bad = ro || gb < .2;
        snprintf(health.disk, sizeof health.disk, ro ? "Read-only, the card may be damaged" : health.disk_bad ? "Almost full" : "%.1f GB free", gb);
    }
    health.booted = access(SYS("/run/bina-booted"), F_OK) == 0;
    *health.failed = 0; FILE *f = fopen(SYS("/run/bina-failed"), "re"); char l[100];
    while (f && fgets(l, sizeof l, f)) if (!strstr(health.failed, trim(l)) && strlen(health.failed) + strlen(l) + 3 < sizeof health.failed) {
        if (*health.failed) strcat(health.failed, ", ");
        strcat(health.failed, trim(l));
    }
    if (f) fclose(f);
    if (memcmp(old, &health, sizeof health)) dirty = true;
}
// While WiFi is down, ask NetworkManager why, without holding up the screen.
static void probe_start(void) {
    int p[2]; if (probe.fd >= 0 || pipe2(p, O_CLOEXEC)) return;
    probe.last = SDL_GetTicks(); probe.len = 0;
    if (!(probe.pid = fork())) { dup2(p[1], 1); execlp("bina-netinfo", "bina-netinfo", NULL); _exit(127); }
    close(p[1]); probe.fd = p[0]; fcntl(probe.fd, F_SETFL, O_NONBLOCK);
}
static void wifi_explain(char *l) {
    char *f[4]; for (int i = 0; i < 4; i++) { f[i] = l ? strsep(&l, "\t") : NULL; if (!f[i]) f[i] = ""; }
    // A wrong password is never reported as such: NetworkManager just keeps trying, then gives up. So: in range, but joining fails.
    static Uint32 trying; static bool refused; Uint32 now = SDL_GetTicks() | 1, been = wifi_since ? now - wifi_since : 0;
    int st = atoi(f[0]), why = atoi(f[1]); bool joining = st >= 40 && st < 70, near = *f[3], was_bad = health.wifi_bad;
    char was[sizeof health.wifi]; strcpy(was, health.wifi);
    if (joining && near && !trying) trying = now;
    if (st >= 70 || !near) { trying = 0; refused = false; }
    if (why == 7 || (trying && (now - trying > 16000 || st == 30))) refused = true;
    const char *m = !st ? "WiFi: no adapter found" : st <= 20 ? "WiFi: switched off or not ready" : st >= 70 ? "WiFi: joined %s, waiting for an address" :
        refused ? "WiFi: could not join %s, is the password right?" : joining && near ? "WiFi: joining %s" : !near && been > 15000 ? "WiFi: %s is not in range" : "WiFi: looking for %s";
    health.wifi_bad = refused || been > 25000 || (!near && been > 15000);
    if (st == 100) { *health.wifi = 0; health.wifi_bad = false; } else {
        #pragma GCC diagnostic push
        #pragma GCC diagnostic ignored "-Wformat-nonliteral"
        snprintf(health.wifi, sizeof health.wifi, m, *f[2] ? f[2] : "the network");
        #pragma GCC diagnostic pop
    }
    if (was_bad != health.wifi_bad) dirty = true;
    if (strcmp(was, health.wifi)) { if (*health.wifi) say("%s", health.wifi); dirty = true; }
}
static void probe_read(void) {
    ssize_t n = read(probe.fd, probe.buf + probe.len, sizeof probe.buf - 1 - probe.len);
    if (n > 0) { probe.len += n; return; }
    if (n < 0 && errno == EAGAIN) return;
    close(probe.fd); probe.fd = -1; waitpid(probe.pid, NULL, 0);
    probe.buf[probe.len] = 0; probe.buf[strcspn(probe.buf, "\n")] = 0; if (probe.len) wifi_explain(probe.buf);
}
static void check_health(void) {
    static Uint32 online; Uint32 now = SDL_GetTicks() | 1; read_health();
    if (*net.wifi) { wifi_since = 0; health.wifi_bad = false; if (!online) online = now; } else { online = 0; if (!wifi_since) wifi_since = now; }
    if (*net.wifi) {  // no extra traffic: the clock service already tells whether the internet answers
        const char *m = clock_ok() || now - online < 30000 ? "" : "Internet: no answer from the time server";
        if (strcmp(health.wifi, m)) { snprintf(health.wifi, sizeof health.wifi, "%s", m); health.wifi_bad = *m; dirty = true; if (*m) say("%s", m); }
    } else if (!probe.last || now - probe.last > 3000) probe_start();
}
// Problems first, or the progress of starting up. Nothing when all is well.
static void draw_health(void) {
    SDL_Color bad = {255, 176, 32, 255}, busy_c = {120, 160, 255, 255}; int y = 870; char b[260];
    struct { char t[260]; bool bad; } l[5]; int n = 0;
    if (health.power_bad) { snprintf(l[n].t, sizeof l->t, "Power: the voltage is too low, use a 5 V 2.5 A supply"); l[n++].bad = true; }
    if (health.disk_bad) { snprintf(l[n].t, sizeof l->t, "Memory card: %s", health.disk); l[n++].bad = true; }
    if (health.temp >= 80) { snprintf(l[n].t, sizeof l->t, "Temperature: %d \xC2\xB0""C, the board is slowing down", health.temp); l[n++].bad = true; }
    if (*health.wifi) { snprintf(l[n].t, sizeof l->t, "%s", health.wifi); l[n++].bad = health.wifi_bad; }
    if (*health.failed) { snprintf(l[n].t, sizeof l->t, "Not working: %s", health.failed); l[n++].bad = true; }
    if (!n && !health.booted) { snprintf(l[n].t, sizeof l->t, "Starting\xE2\x80\xA6"); l[n++].bad = false; }
    for (int i = 0; i < n && i < 2; i++, y += 46) {
        rrect(110, y + 9, 16, 16, 8, 0, l[i].bad ? bad : busy_c, 1);
        if (i == 1 && n > 2) snprintf(b, sizeof b, "%s   (+%d more under Network)", l[i].t, n - 2); else snprintf(b, sizeof b, "%s", l[i].t);
        text(f_small, b, 142, y, l[i].bad ? WHITE : MUTED, 0, 1660);
    }
}
static void draw_status(void) {
    char b[200];
    SDL_Color ok = {48, 209, 134, 255}, bad = {255, 176, 32, 255};
    bool up = *net.wifi;
    rrect(110, 1003, 16, 16, 8, 0, up ? ok : bad, 1);
    snprintf(b, sizeof b, up ? "WiFi  %s" : health.wifi_bad ? "WiFi not connected" : "WiFi connecting\xE2\x80\xA6", net.wifi);
    text(f_small, b, 142, 994, MUTED, 0, 0);
    rrect(560, 1003, 16, 16, 8, 0, net.eth_link ? ok : (SDL_Color){80, 90, 108, 255}, 1);
    if (!net.eth_link) snprintf(b, sizeof b, "Ethernet  no cable");
    else snprintf(b, sizeof b, "Ethernet  %d device%s", net.clients, net.clients == 1 ? "" : "s");
    text(f_small, b, 592, 994, MUTED, 0, 0);
    if (up || net.clients) text(f_small, "Phone remote  http://bina-tv.local", W - 110, 994, MUTED, 2, 0);
}
static void draw_home(void) {
    draw_header("Bina TV");
    const int tw = 390, th = 260, gap = 40, cols = 4;
    int rows = (napps + cols - 1) / cols, top = rows > 2 ? 190 : 560 - (rows * th + (rows - 1) * gap) / 2;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < napps; i++) {
        if ((i == sel) != (pass == 1)) continue;  // draw the focused tile last, on top
        float x = 110 + (i % cols) * (tw + gap), y = top + (i / cols) * (th + gap), f = focus[i], s = 1 + .07f * f;
        App *a = &apps[i]; SDL_Color c = a->col, g = c;
        g.a = 130 * f; if (f > .02f) rrect(x, y, tw, th, 28, 60, g, s);
        SDL_Color base = {28 + (c.r - 28) * f, 34 + (c.g - 34) * f, 50 + (c.b - 50) * f, 255};
        rrect(x, y, tw, th, 28, 0, base, s);
        SDL_Color ic = {c.r + (255 - c.r) * f, c.g + (255 - c.g) * f, c.b + (255 - c.b) * f, 255};
        icon(a->type, x + tw / 2.f, y + th / 2.f - 34 * s, 96, ic);
        text(f_mid, a->name, x + tw / 2, y + th / 2 + 40 * s, WHITE, 1, tw - 40);
    }
    if (rows < 3 && !*toast) draw_health();
    draw_status();
}
static void draw_list(void) {
    draw_header(list_title);
    const int rowh = 92, top = 210, vis = 8, subw = list_type == T_YOUTUBE ? 560 : list_type == T_NETWORK ? 420 : 330;
    if (!nitems) {
        if (list_type == T_NETWORK) return;  // still looking
        if (list_type == T_YOUTUBE) { if (!*busy) text(f_mid, "Nothing found", W / 2, 460, WHITE, 1, 0); return; }
        text(f_mid, list_type == T_CHANNELS ? "No channels yet" : "No videos here", W / 2, 460, WHITE, 1, 0);
        text(f_small, list_type == T_CHANNELS ? "Add them to tv/playlist.m3u on the SD card's boot partition."
                                               : "Plug in a USB drive, or copy videos to the Share folder from a computer.", W / 2, 530, MUTED, 1, 0);
        return;
    }
    SDL_Rect clip = {0, top - 12, W, vis * rowh + 24}; SDL_RenderSetClipRect(ren, &clip);
    for (int i = 0; i < nitems; i++) {
        float y = top + i * rowh - scroll_y;
        if (y < top - rowh || y > top + vis * rowh) continue;
        if (i == isel) rrect(110, y, 1700, rowh - 12, 18, 0, (SDL_Color){52, 98, 220, 255}, 1);
        text(f_mid, items[i].label, 146, y + 16, i == isel ? WHITE : (SDL_Color){205, 212, 224, 255}, 0, 1590 - subw);
        text(f_small, items[i].sub, 1774, y + 24, i == isel ? WHITE : MUTED, 2, subw);
    }
    SDL_RenderSetClipRect(ren, NULL);
    char b[48]; snprintf(b, sizeof b, "%d / %d", isel + 1, nitems); text(f_small, b, W - 110, 994, MUTED, 2, 0);
    if (list_type == T_YOUTUBE && items[isel].kind == I_VIDEO) text(f_small, "OK  play      \xE2\x86\x92  go to channel", 110, 994, MUTED, 0, 0);
    if (list_type == T_NETWORK && items[isel].kind == I_WIFI) text(f_small, "OK  connect", 110, 994, MUTED, 0, 0);
}
static const char *const KEYS[4] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-.&"};
static const char *const SYMBOLS[4] = {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "`~&@#.-_!?"};
static char key_at(int y, int x) { return !password ? KEYS[y][x] : layer == 2 ? SYMBOLS[y][x] : layer ? toupper((unsigned char)KEYS[y][x]) : KEYS[y][x]; }
static int nbottom(void) { return password ? 5 : 4; }
static const char *bottom(int x) {
    static const char *const search[] = {"Space", "Delete", "Clear", "Search"}, *const pass[] = {"ABC", "#+=", "Space", "Delete", "Connect"};
    return !password ? search[x] : x == layer - 1 ? "abc" : pass[x];
}
static void draw_keys(void) {
    char head[120]; snprintf(head, sizeof head, "Password for %s", join_name); draw_header(password ? head : "Search YouTube");
    char b[110]; snprintf(b, sizeof b, "%s_", query);
    rrect(290, 220, 1340, 96, 24, 0, (SDL_Color){24, 29, 43, 255}, 1); text(f_mid, b, 330, 246, WHITE, 0, 1260);
    SDL_Color off = {28, 34, 50, 255}, on = {52, 98, 220, 255};
    for (int y = 0; y < 4; y++) for (int x = 0; x < 10; x++) {
        char k[2] = {key_at(y, x), 0}; int px = 290 + x * 135, py = 360 + y * 108;
        rrect(px, py, 125, 98, 18, 0, y == key_y && x == key_x ? on : off, 1); text(f_mid, k, px + 62, py + 26, WHITE, 1, 0);
    }
    for (int n = nbottom(), x = 0; x < n; x++) {
        int step = 1348 / n, px = 290 + x * step; bool f = key_y == 4 && key_x == x;
        rrect(px, 792, step - 8, 98, 18, 0, f ? on : off, 1); text(f_mid, bottom(x), px + step / 2 - 4, 818, WHITE, 1, 0);
    }
}
static void draw_net(void) {
    draw_header("Network and system");
    char cl[64], wf[200], bd[160]; snprintf(cl, sizeof cl, net.eth_link ? "%s  \xC2\xB7  %d device%s" : "No cable", *net.eth ? net.eth : "Starting", net.clients, net.clients == 1 ? "" : "s");
    if (*net.wifi) snprintf(wf, sizeof wf, "%s  \xC2\xB7  signal %s", *ssid ? ssid : "Connected", *signal_txt ? signal_txt : "unknown");
    else snprintf(wf, sizeof wf, "%s", !strncmp(health.wifi, "WiFi: ", 6) ? health.wifi + 6 : "Not connected");
    snprintf(bd, sizeof bd, health.temp ? "%s  \xC2\xB7  %d \xC2\xB0""C" : "%s", *health.model ? health.model : "Unknown", health.temp);
    const char *rows[][2] = {{"WiFi", wf}, {"WiFi address", *net.wifi ? net.wifi : "\xE2\x80\x93"}, {"Internet", !*net.wifi ? "\xE2\x80\x93" : clock_ok() ? "Working" : "No answer yet"},
        {"Ethernet port", cl}, {"Board", bd}, {"Power", health.power}, {"Memory card", health.disk}, {"Services", *health.failed ? health.failed : health.booted ? "All running" : "Starting\xE2\x80\xA6"}};
    const bool warn[] = {health.wifi_bad, false, false, false, health.temp >= 80, health.power_bad, health.disk_bad, *health.failed != 0};
    for (int i = 0; i < 8; i++) {
        int y = 215 + i * 94;
        rrect(110, y, 1700, 80, 18, 0, i ? (SDL_Color){24, 29, 43, 255} : (SDL_Color){52, 98, 220, 255}, 1);
        text(f_small, rows[i][0], 150, y + 20, i ? MUTED : WHITE, 0, 0);
        text(f_mid, rows[i][1], 1770, y + 14, warn[i] ? (SDL_Color){255, 176, 32, 255} : WHITE, 2, 1250);
    }
    text(f_small, "OK  choose a WiFi network", 110, 994, MUTED, 0, 0);
}
// What is on the screen, for the phone remote: one "name<TAB>value" per line, rewritten only when it changes.
static void write_state(void) {
    static char old[2000]; char b[2000], title[120]; const char *item = screen == S_LIST && nitems ? items[isel].label : ""; static const char *const names[] = {"home", "list", "network", "keyboard"};
    snprintf(title, sizeof title, password ? "Password for %s" : "Search YouTube", join_name);  // never the password itself
    snprintf(b, sizeof b, "screen\t%s\ntitle\t%s\nkind\t%s\nplaying\t%s\nlive\t%d\nbusy\t%s\nmessage\t%s\nitem\t%s\nwarning\t%s\n", names[screen],
             screen == S_HOME ? apps[sel].name : screen == S_NET ? "Network" : screen == S_KEYS ? title : list_title, now_kind, now_title, now_live, busy, toast, item,
             health.power_bad ? "The power supply is too weak" : health.disk_bad ? "The memory card is full or damaged" : *health.failed ? health.failed : "");
    if (ctl_fd < 0 || !strcmp(b, old)) return;
    FILE *f = fopen(STATE ".new", "we"); if (!f) return;
    fputs(b, f); if (!fclose(f) && !rename(STATE ".new", STATE)) strcpy(old, b);
}
static void draw(void) {
    write_state();
    if (!ren) return;
    background();
    if (screen == S_HOME) draw_home(); else if (screen == S_LIST) draw_list(); else if (screen == S_KEYS) draw_keys(); else draw_net();
    const char *note = *toast ? toast : busy;
    if (*note) {
        int w = 0; TTF_SizeUTF8(f_small, note, &w, NULL); w = w > 1500 ? 1500 : w;
        rrect(W / 2 - w / 2 - 40, 890, w + 80, 76, 38, 0, (SDL_Color){60, 68, 90, 255}, 1);
        text(f_small, note, W / 2, 908, WHITE, 1, 1500);
    }
    const char *shot = getenv("BINA_SHOT");
    if (shot) {
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
        if (s && !SDL_RenderReadPixels(ren, NULL, s->format->format, s->pixels, s->pitch)) SDL_SaveBMP(s, shot);
        SDL_FreeSurface(s);
    }
    SDL_RenderPresent(ren);
}
static bool animate(float dt) {  // returns true while something still moves
    bool moving = false; float k = 1 - expf(-dt * 16);
    for (int i = 0; i < napps; i++) {
        float t = i == sel, d = t - focus[i];
        if (fabsf(d) < .01f) focus[i] = t; else { focus[i] += d * k; moving = true; }
    }
    if (screen == S_LIST) {
        float max = nitems > 8 ? (nitems - 8) * 92 : 0, t = clampf((isel - 3) * 92.f, 0, max), d = t - scroll_y;
        if (fabsf(d) < 1) scroll_y = t; else { scroll_y += d * k; moving = true; }
    }
    return moving;
}

// ---------------------------------------------------------------- display
static void video_down(void) {
    cache_clear();
    if (ren) SDL_DestroyRenderer(ren);
    if (win) SDL_DestroyWindow(win);
    ren = NULL; win = NULL;
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
static bool video_up(int tries) {
    for (int i = 0; i < 750 && access("/dev/dri/card0", R_OK | W_OK) && access("/dev/dri/card1", R_OK | W_OK) && !getenv("BINA_SHOT") && !quit_flag; i++) usleep(20000);
    for (int i = 0; i < tries && !quit_flag; i++) {  // the GPU driver may still be loading at boot
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            win = SDL_CreateWindow("Bina TV", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, SDL_WINDOW_FULLSCREEN_DESKTOP);
            if (win) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
            if (win && !ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
            if (ren) {
                SDL_ShowCursor(SDL_DISABLE);
                SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
                SDL_RenderSetLogicalSize(ren, W, H); SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
                SDL_RendererInfo ri; SDL_GetRendererInfo(ren, &ri);
                if (i || !dirty) say("display ready: %s / %s", SDL_GetCurrentVideoDriver(), ri.name);
                dirty = true; return true;
            }
        }
        if (i == tries - 1) say("display: %s", SDL_GetError());
        video_down(); usleep(100000);
    }
    return false;
}

// ---------------------------------------------------------------- input
static void scan_inputs(void) {
    DIR *d = opendir("/dev/input"); struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, "event", 5) || ndevs == MAXDEV) continue;
        char p[300]; snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
        bool have = false;
        for (int i = 0; i < ndevs; i++) have |= !strcmp(devs[i].path, p);
        if (have) continue;
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char nm[64] = ""; ioctl(fd, EVIOCGNAME(sizeof nm - 1), nm);
        if (!strcmp(nm, KBD_NAME)) { close(fd); continue; }  // our own virtual keyboard
        devs[ndevs].fd = fd; strcpy(devs[ndevs++].path, p);
    }
    if (d) closedir(d);
    const char *t = getenv("BINA_INPUT");  // tests feed key events through a pipe
    if (t && !ndevs) { devs[0].fd = open(t, O_RDWR | O_NONBLOCK | O_CLOEXEC); strcpy(devs[0].path, "test"); ndevs = 1; }
}
static Key map_key(int c) {
    switch (c) {
    case KEY_UP: case KEY_CHANNELUP: return K_UP;
    case KEY_DOWN: case KEY_CHANNELDOWN: return K_DOWN;
    case KEY_LEFT: return K_LEFT;
    case KEY_RIGHT: return K_RIGHT;
    case KEY_ENTER: case KEY_KPENTER: case KEY_OK: case KEY_SELECT: case KEY_SPACE: return K_OK;
    case KEY_ESC: case KEY_BACKSPACE: case KEY_BACK: case KEY_EXIT: return K_BACK;
    case KEY_HOMEPAGE: case KEY_ROOT_MENU: case KEY_MENU: case KEY_F12: return K_HOME;
    case KEY_PLAY: case KEY_PAUSE: case KEY_PLAYPAUSE: case KEY_PLAYCD: case KEY_PAUSECD: return K_PLAY;
    case KEY_STOP: case KEY_STOPCD: return K_STOP;
    case KEY_FASTFORWARD: case KEY_NEXTSONG: return K_NEXT;
    case KEY_REWIND: case KEY_PREVIOUSSONG: return K_PREV;
    }
    return K_NONE;
}
static const struct { const char *plain, *shift; int first; } US[] = {{"1234567890-=", "!@#$%^&*()_+", KEY_1}, {"qwertyuiop[]", "QWERTYUIOP{}", KEY_Q},
    {"asdfghjkl;'`", "ASDFGHJKL:\"~", KEY_A}, {"\\zxcvbnm,./", "|ZXCVBNM<>?", KEY_BACKSLASH}, {" ", "", KEY_SPACE}, {"\b", "", KEY_BACKSPACE}};
static char typed_char(int c) {  // from a real keyboard with the US layout, or digits from the remote
    for (size_t i = 0; i < sizeof US / sizeof *US; i++) {
        int n = c - US[i].first; if (n < 0 || n >= (int)strlen(US[i].plain)) continue;
        return shift_down && *US[i].shift ? US[i].shift[n] : US[i].plain[n];
    }
    return 0;
}
static Uint32 back_since;  // time that Back went down, 0 when it is up
static Key read_dev(int i) {
    struct input_event ev; ssize_t n;
    while ((n = read(devs[i].fd, &ev, sizeof ev)) == sizeof ev) {
        if (ev.type != EV_KEY) continue;
        Key k = map_key(ev.code);
        if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) shift_down = ev.value;
        if (screen == S_KEYS && ev.value && (typed = typed_char(ev.code))) return K_CHAR;
        if (k == K_BACK) { if (ev.value == 1) back_since = SDL_GetTicks() | 1; else if (!ev.value) back_since = 0; }
        if (ev.value == 1 || (ev.value == 2 && k >= K_UP && k <= K_RIGHT)) if (k) return k;
    }
    if (n < 0 && errno == ENODEV) { close(devs[i].fd); devs[i] = devs[--ndevs]; }
    return K_NONE;
}
static void drain_inputs(void) { for (int i = ndevs - 1; i >= 0; i--) while (i < ndevs && read_dev(i)) {} back_since = 0; }

// ---------------------------------------------------------------- phone remote
static void ctl_open(void) {
    struct sockaddr_un a = {.sun_family = AF_UNIX}; strcpy(a.sun_path, CTL_SOCK); unlink(CTL_SOCK);
    ctl_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); mode_t m = umask(0177);
    if (ctl_fd >= 0 && bind(ctl_fd, (struct sockaddr *)&a, sizeof a)) { close(ctl_fd); ctl_fd = -1; }
    umask(m);
}
static bool ctl_read(char *b, size_t size) {  // one command per message
    ssize_t n = ctl_fd < 0 ? -1 : recv(ctl_fd, b, size - 1, 0);
    if (n < 0) return false;
    b[n] = 0; return true;
}
static Key key_named(const char *s, int *code) {
    static const struct { const char *name; Key k; int code; } t[] = {{"up", K_UP, KEY_UP}, {"down", K_DOWN, KEY_DOWN}, {"left", K_LEFT, KEY_LEFT},
        {"right", K_RIGHT, KEY_RIGHT}, {"ok", K_OK, KEY_ENTER}, {"back", K_BACK, KEY_ESC}, {"home", K_HOME, 0}, {"play", K_PLAY, KEY_PLAYPAUSE},
        {"stop", K_STOP, 0}, {"next", K_NEXT, KEY_FASTFORWARD}, {"prev", K_PREV, KEY_REWIND}};
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(s, t[i].name)) { *code = t[i].code; return t[i].k; }
    *code = 0; return K_NONE;
}
// Web pages get their keys from a virtual keyboard, created the first time a browser starts.
static void kbd_open(void) {
    if (kbd_fd >= 0 || ctl_fd < 0 || (kbd_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0) return;
    struct uinput_setup u = {.id = {.bustype = BUS_VIRTUAL, .vendor = 1, .product = 1}}; strcpy(u.name, KBD_NAME);
    ioctl(kbd_fd, UI_SET_EVBIT, EV_KEY);
    for (int i = 1; i < 0x100; i++) ioctl(kbd_fd, UI_SET_KEYBIT, i);
    if (ioctl(kbd_fd, UI_DEV_SETUP, &u) || ioctl(kbd_fd, UI_DEV_CREATE)) { say("virtual keyboard: %s", strerror(errno)); close(kbd_fd); kbd_fd = -1; }
}
static void kbd_event(int type, int code, int v) {
    struct input_event e = {.type = type, .code = code, .value = v};
    if (kbd_fd >= 0 && write(kbd_fd, &e, sizeof e) < 0) {}
}
static void kbd_tap(int code, bool shift) {
    if (!code) return;
    if (shift) { kbd_event(EV_KEY, KEY_LEFTSHIFT, 1); kbd_event(EV_SYN, SYN_REPORT, 0); }
    kbd_event(EV_KEY, code, 1); kbd_event(EV_SYN, SYN_REPORT, 0); kbd_event(EV_KEY, code, 0); kbd_event(EV_SYN, SYN_REPORT, 0);
    if (shift) { kbd_event(EV_KEY, KEY_LEFTSHIFT, 0); kbd_event(EV_SYN, SYN_REPORT, 0); }
}
static void kbd_type(const char *s) {  // US layout, which is what the browser session uses
    for (; *s; s++) for (size_t i = 0; i < sizeof US / sizeof *US; i++) {
        const char *p = strchr(US[i].plain, *s), *q = strchr(US[i].shift, *s);
        if (p) kbd_tap(US[i].first + (p - US[i].plain), false); else if (q) kbd_tap(US[i].first + (q - US[i].shift), true); else continue;
        usleep(4000); break;
    }
}

// ---------------------------------------------------------------- network state
static void read_net(void) {
    Net n = {0}; struct ifaddrs *ifs = NULL, *i;
    if (!getifaddrs(&ifs)) for (i = ifs; i; i = i->ifa_next) {
        bool wl = !strncmp(i->ifa_name, "wl", 2), en = !strncmp(i->ifa_name, "e", 1);
        if (en && (i->ifa_flags & IFF_RUNNING)) n.eth_link = true;
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        void *a = &((struct sockaddr_in *)i->ifa_addr)->sin_addr;
        if (wl) inet_ntop(AF_INET, a, n.wifi, sizeof n.wifi);
        if (en) inet_ntop(AF_INET, a, n.eth, sizeof n.eth);
    }
    freeifaddrs(ifs);
    FILE *f = fopen("/proc/net/arp", "r"); char l[256], ip[64], mac[32], dev[32]; unsigned fl;
    while (f && fgets(l, sizeof l, f))
        if (sscanf(l, "%63s %*s %x %31s %*s %31s", ip, &fl, mac, dev) == 4 && dev[0] == 'e' && (fl & 2)) n.clients++;
    if (f) fclose(f);
    if (memcmp(&n, &net, sizeof n)) { net = n; dirty = true; }
}
static void read_wifi_details(void) {
    *ssid = *signal_txt = 0;
    FILE *p = popen("nmcli -e no -t -f IN-USE,SIGNAL,SSID device wifi list --rescan no 2>/dev/null", "r"); char l[256];
    while (p && fgets(l, sizeof l, p)) if (*l == '*') {
        char *s = trim(l + 2), *c = strchr(s, ':');
        if (c) { *c = 0; snprintf(signal_txt, sizeof signal_txt, "%s%%", s); snprintf(ssid, sizeof ssid, "%s", c + 1); }
    }
    if (p) pclose(p);
}

// ---------------------------------------------------------------- lists
static Item *add_item(void) {
    if (nitems % 64 == 0) items = realloc(items, (nitems + 64) * sizeof *items);
    items[nitems] = (Item){0}; return &items[nitems++];
}
static void clear_list(const char *title, AppType t) {
    free(items); items = NULL; nitems = isel = 0; scroll_y = 0; list_type = t; screen = S_LIST; dirty = true;
    snprintf(list_title, sizeof list_title, "%s", title);
}
static void load_channels(const char *title, const char *target) {
    clear_list(title, T_CHANNELS);
    char path[1100], line[2048], name[256] = "", group[96] = "";
    snprintf(path, sizeof path, *target == '/' ? "%s%s" : "%s/%s", *target == '/' ? "" : conf_dir, target);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f) && nitems < 5000) {
        char *p = trim(line);
        if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
        if (!strncmp(p, "#EXTINF", 7)) {
            char *g = strstr(p, "group-title=\""), *c = NULL; bool q = false;
            for (char *s = p; *s; s++) { if (*s == '"') q = !q; else if (*s == ',' && !q) { c = s; break; } }
            snprintf(name, sizeof name, "%s", c ? trim(c + 1) : ""); *group = 0;
            if (g) { snprintf(group, sizeof group, "%s", g + 13); char *e = strchr(group, '"'); if (e) *e = 0; }
        } else if (*p && *p != '#') {
            Item *it = add_item();
            snprintf(it->label, sizeof it->label, "%s", *name ? name : p);
            snprintf(it->sub, sizeof it->sub, "%s", group); snprintf(it->arg, sizeof it->arg, "%s", p);
            *name = *group = 0;
        }
    }
    if (f) fclose(f);
}
static bool is_video(const char *n) {
    static const char *x[] = {"mp4", "mkv", "avi", "mov", "m4v", "ts", "m2ts", "webm", "mpg", "mpeg", "wmv", "flv", "mp3", "flac", "ogg", "m4a"};
    const char *d = strrchr(n, '.');
    for (size_t i = 0; d && i < sizeof x / sizeof *x; i++) if (!strcasecmp(d + 1, x[i])) return true;
    return false;
}
static int by_name(const void *a, const void *b) {
    const Item *x = a, *y = b;
    return x->kind != y->kind ? y->kind - x->kind : strcasecmp(x->label, y->label);
}
static void load_dir(const char *title, const char *dir) {
    char d2[1024]; snprintf(d2, sizeof d2, "%s", dir);
    clear_list(title, T_FILES); snprintf(cur_dir, sizeof cur_dir, "%s", d2);
    DIR *d = opendir(cur_dir); struct dirent *e;
    while (d && (e = readdir(d)) && nitems < 5000) {
        if (*e->d_name == '.') continue;
        char p[1024]; struct stat st;
        if (snprintf(p, sizeof p, "%s/%s", cur_dir, e->d_name) >= (int)sizeof p || stat(p, &st)) continue;
        bool isdir = S_ISDIR(st.st_mode);
        if (!isdir && !is_video(e->d_name)) continue;
        Item *it = add_item();
        it->kind = isdir ? I_DIR : I_PLAY; snprintf(it->label, sizeof it->label, "%s", e->d_name); strcpy(it->arg, p);
        if (isdir) strcpy(it->sub, "Folder"); else snprintf(it->sub, sizeof it->sub, "%.0f MB", st.st_size / 1e6);
    }
    if (d) closedir(d);
    if (nitems) qsort(items, nitems, sizeof *items, by_name);
}
static void load_power(void) {
    clear_list("Power", T_POWER);
    const char *r[][2] = {{"Power off", "poweroff"}, {"Restart", "reboot"}};
    for (int i = 0; i < 2; i++) { Item *it = add_item(); strcpy(it->label, r[i][0]); strcpy(it->arg, r[i][1]); it->kind = I_SYSTEM; }
}

// ---------------------------------------------------------------- running apps
static int mpv_cmd(int fd, const char *cmd) {
    if (fd < 0) {
        struct sockaddr_un a = {.sun_family = AF_UNIX}; strcpy(a.sun_path, MPV_SOCK);
        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    }
    char junk[4096]; while (recv(fd, junk, sizeof junk, MSG_DONTWAIT) > 0) {}
    if (send(fd, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) { close(fd); return -1; }
    return fd;
}
static const char *mpv_for(Key k, bool live) {
    switch (k) {
    case K_OK: case K_PLAY: return "{\"command\":[\"cycle\",\"pause\"]}\n{\"command\":[\"show-progress\"]}\n";
    case K_RIGHT: return live ? NULL : "{\"command\":[\"osd-msg-bar\",\"seek\",10]}\n";
    case K_LEFT: return live ? NULL : "{\"command\":[\"osd-msg-bar\",\"seek\",-10]}\n";
    case K_NEXT: return live ? NULL : "{\"command\":[\"osd-msg-bar\",\"seek\",60]}\n";
    case K_PREV: return live ? NULL : "{\"command\":[\"osd-msg-bar\",\"seek\",-60]}\n";
    default: return NULL;
    }
}
// Runs a program that owns the screen. Returns 0 normally, or +1/-1 to switch channel.
static int run_app(char *const argv[], bool is_mpv, bool live, const char *label) {
    if (!is_mpv) kbd_open();
    unlink(MPV_SOCK); video_down(); toast[0] = busy[0] = 0;
    now_kind = is_mpv ? "video" : "web"; now_live = live; snprintf(now_title, sizeof now_title, "%s", label); write_state();
    Uint32 t0 = SDL_GetTicks(), term_at = 0; int step = 0, sock = -1, status = 0; bool asked = false;
    pid_t pid = fork();
    if (!pid) {
        setpgid(0, 0); sigset_t none; sigemptyset(&none); sigprocmask(SIG_SETMASK, &none, NULL);
        int o = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);  // out of memory: lose the app, keep the launcher
        if (o >= 0 && write(o, "300", 3) < 0) {}
        execvp(argv[0], argv); _exit(127);
    }
    setpgid(pid, pid);
    int pfd = syscall(SYS_pidfd_open, pid, 0);
    say("start: %s", label);
    while (waitpid(pid, &status, WNOHANG) == 0) {
        struct pollfd p[MAXDEV + 3]; int n = ndevs;
        for (int i = 0; i < n; i++) p[i] = (struct pollfd){devs[i].fd, POLLIN, 0};
        p[n] = (struct pollfd){pfd, POLLIN, 0}; p[n + 1] = (struct pollfd){ino_fd, POLLIN, 0}; p[n + 2] = (struct pollfd){ctl_fd, POLLIN, 0};
        poll(p, n + 3, back_since || asked ? 100 : 5000);
        bool stop = quit_flag;
        if (back_since && SDL_GetTicks() - back_since > 1200) stop = true;  // hold Back to leave any app
        char cmd[sizeof pending];
        for (int i = n; i >= 0; i--) {
            Key k; int code;
            if (i == n) {  // the phone remote
                if (!ctl_read(cmd, sizeof cmd)) continue;
                i++;       // there may be more
                if (!strncmp(cmd, "text\t", 5)) { if (!is_mpv) kbd_type(cmd + 5); continue; }
                if (strncmp(cmd, "key\t", 4)) { strcpy(pending, cmd); stop = true; continue; }  // something else to show: leave this app first
                k = key_named(cmd + 4, &code);
                if (!is_mpv) kbd_tap(code, false);
                if (k == K_STOP) stop = true;
            } else if (p[i].revents) k = read_dev(i); else continue;
            if (k == K_HOME) { stop = true; strcpy(pending, "key\thome"); }  // all the way to the home screen
            if (!is_mpv || !k) continue;
            if (k == K_BACK || k == K_STOP) stop = true;
            if (live && (k == K_UP || k == K_DOWN)) { step = k == K_UP ? -1 : 1; stop = true; }
            const char *c = mpv_for(k, live); if (c) sock = mpv_cmd(sock, c);
        }
        if (p[n + 1].revents) { char b[4096]; while (read(ino_fd, b, sizeof b) > 0) {} scan_inputs(); }
        if (stop && !asked) { asked = true; term_at = SDL_GetTicks(); kill(-pid, SIGTERM); }
        if (asked && SDL_GetTicks() - term_at > 3000) kill(-pid, SIGKILL);
    }
    kill(-pid, SIGKILL);  // leave no helper processes behind
    if (sock >= 0) close(sock);
    if (pfd >= 0) close(pfd);
    drain_inputs(); now_kind = ""; *now_title = 0; now_live = false; dirty = true;
    if (*pending) step = 0;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    say("end: %s (code %d, %u s)", label, code, (SDL_GetTicks() - t0) / 1000);
    if (step && !quit_flag) return step;
    if (!quit_flag && !video_up(50)) quit_flag = 1;  // systemd restarts us with a clean state
    if (!asked && code) show_toast(is_mpv ? "Could not play %s" : "%s closed unexpectedly", label);
    return 0;
}
// ---------------------------------------------------------------- YouTube (the bina-yt helper does the talking)
static void yt_stop(void) {
    if (yt_in >= 0) close(yt_in);
    if (yt_out >= 0) close(yt_out);
    if (yt_pid > 0) { kill(yt_pid, SIGKILL); waitpid(yt_pid, NULL, 0); }
    yt_pid = 0; yt_in = yt_out = -1; yt_len = yt_skip = yt_waiting = 0; *busy = 0;
    while (nstack) free(stack[--nstack].items);
}
static bool yt_start(void) {
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC)) return false;
    if (pipe2(out, O_CLOEXEC)) { close(in[0]); close(in[1]); return false; }
    if (!(yt_pid = fork())) {
        dup2(in[0], 0); dup2(out[1], 1);
        int o = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
        if (o >= 0 && write(o, "300", 3) < 0) {}
        execlp("bina-yt", "bina-yt", NULL); _exit(127);
    }
    close(in[0]); close(out[1]); yt_in = in[1]; yt_out = out[0]; fcntl(yt_out, F_SETFL, O_NONBLOCK);
    return yt_pid > 0;
}
static void yt_send(bool push, const char *wait, const char *fmt, ...) {
    char l[1400]; va_list ap; va_start(ap, fmt); vsnprintf(l, sizeof l - 1, fmt, ap); va_end(ap); strcat(l, "\n");
    if (yt_out < 0 && !yt_start()) { show_toast("YouTube could not start"); return; }
    yt_push = push; snprintf(busy, sizeof busy, "%s", wait); dirty = true;
    yt_waiting++;
    if (write(yt_in, l, strlen(l)) < 0) { yt_stop(); show_toast("YouTube stopped, please try again"); }
}
static void yt_back(void) {  // to the previous page, or home
    if (!nstack) { yt_stop(); screen = S_HOME; return; }
    free(items); nstack--; items = stack[nstack].items; nitems = stack[nstack].nitems; isel = stack[nstack].isel;
    strcpy(list_title, stack[nstack].title); screen = S_LIST; scroll_y = clampf((isel - 3) * 92.f, 0, nitems > 8 ? (nitems - 8) * 92 : 0);
    if (!nstack) yt_send(false, "", "home");  // instant, and shows channels that were just added
}
static void yt_line(char *l) {
    char *f[7]; for (int i = 0; i < 7; i++) { f[i] = l ? strsep(&l, "\t") : NULL; if (!f[i]) f[i] = ""; }
    char c = *f[0]; bool last = c == 'E' || c == 'X' || c == 'P';
    yt_waiting -= last;
    if (yt_skip) { yt_skip -= last; return; }  // the user has already gone elsewhere
    if (c == 'T') {
        if (yt_push && nitems) {
            if (nstack == 8) { free(stack[0].items); memmove(stack, stack + 1, 7 * sizeof *stack); nstack--; }
            stack[nstack].items = items; stack[nstack].nitems = nitems; stack[nstack].isel = isel; strcpy(stack[nstack++].title, list_title);
            items = NULL;
        }
        clear_list(f[1], T_YOUTUBE);
    } else if (c == 'I' && list_type == T_YOUTUBE) {
        Item *it = add_item(); const char *k = f[1];
        it->kind = !strcmp(k, "video") ? I_VIDEO : !strcmp(k, "channel") ? I_CHANNEL : !strcmp(k, "keyboard") ? I_KEYBOARD : I_COMMAND;
        snprintf(it->label, sizeof it->label, "%s", f[2]); snprintf(it->sub, sizeof it->sub, "%s", f[3]); snprintf(it->arg, sizeof it->arg, "%s", f[4]);
        snprintf(it->chan, sizeof it->chan, "%s", f[5]); snprintf(it->chname, sizeof it->chname, "%s", f[6]);
    }
    if (last && !yt_waiting) *busy = 0;
    if (c == 'X') show_toast("%s", f[1]);
    if (c == 'P') {
        char title[400], audio[4096]; snprintf(title, sizeof title, "--force-media-title=%s", f[3]); snprintf(audio, sizeof audio, "--audio-file=%s", f[2]);
        char *argv[] = {"bina-play", title, "--ytdl=no", "--", f[1], NULL}, *argv2[] = {"bina-play", title, "--ytdl=no", audio, "--", f[1], NULL};
        run_app(*f[2] ? argv2 : argv, true, false, f[3]);
    }
    dirty = true;
}
static void yt_read(void) {
    ssize_t n;
    while (yt_out >= 0 && (n = read(yt_out, yt_buf + yt_len, sizeof yt_buf - 1 - yt_len)) != 0) {
        if (n < 0) return;
        yt_len += n; yt_buf[yt_len] = 0;
        for (char *e; (e = strchr(yt_buf, '\n'));) {
            static char l[sizeof yt_buf]; *e = 0; strcpy(l, yt_buf); yt_len -= e + 1 - yt_buf; memmove(yt_buf, e + 1, yt_len + 1);
            yt_line(l);
        }
        if (yt_len == sizeof yt_buf - 1) yt_len = 0;
    }
    if (yt_out >= 0) { say("bina-yt ended"); yt_stop(); show_toast("YouTube stopped, please try again"); screen = S_HOME; }
}
static void open_keys(bool pass) { screen = S_KEYS; password = pass; layer = 0; *query = 0; key_x = 0; key_y = 1; typing = false; dirty = true; }
static void yt_ok(Item *it) {
    char w[300];
    switch (it->kind) {
    case I_VIDEO: snprintf(w, sizeof w, "Loading  %s", it->label); yt_send(false, w, "play\t%s", it->arg); break;
    case I_CHANNEL: yt_send(true, "Opening channel\xE2\x80\xA6", "channel\t%s\t%s", it->chan, it->chname); break;
    case I_KEYBOARD: open_keys(false); break;
    default: yt_send(strncmp(it->arg, "save", 4) && strncmp(it->arg, "forget", 6), "Loading\xE2\x80\xA6", "%s", it->arg);
    }
}
static void join_typed(void);
static void keys_type(Key k) {
    size_t n = strlen(query); char c = 0; bool go = false;
    if (k == K_CHAR) { c = typed; typing = true; }
    else if (k == K_OK && typing) go = true;
    else if (k == K_OK && key_y < 4) c = key_at(key_y, key_x);
    else if (k == K_OK && password) {
        if (key_x < 2) layer = layer == key_x + 1 ? 0 : key_x + 1; else if (key_x == 2) c = ' '; else if (key_x == 3) c = '\b'; else go = true;
    } else if (k == K_OK) { if (key_x == 0) c = ' '; else if (key_x == 1) c = '\b'; else if (key_x == 2) *query = 0; else go = true; }
    else {
        typing = false; int was = key_y;
        if (k == K_UP) key_y = (key_y + 4) % 5;
        if (k == K_DOWN) key_y = (key_y + 1) % 5;
        if (was < 4 && key_y == 4) key_x = key_x * nbottom() / 10; else if (was == 4 && key_y < 4) key_x = key_x * 10 / nbottom() + 1;
        int cols = key_y == 4 ? nbottom() : 10;
        if (k == K_LEFT) key_x = (key_x + cols - 1) % cols;
        if (k == K_RIGHT) key_x = (key_x + 1) % cols;
        if (k == K_BACK) screen = S_LIST;
    }
    if (c == '\b') { if (n) query[n - 1] = 0; }
    else if (c && n < sizeof query - 1) { query[n] = c; query[n + 1] = 0; }
    if (go && password) join_typed();
    else if (go && *trim(query)) { screen = S_LIST; yt_send(true, "Searching\xE2\x80\xA6", "search\t%s", trim(query)); }
}

// ---------------------------------------------------------------- WiFi menu (bina-wifi does the work, as root, behind a socket)
static void wifi_stop(void) { if (wifi_fd >= 0) close(wifi_fd); wifi_fd = -1; wifi_len = 0; *busy = joining = 0; }
static void show_net(void) { wifi_stop(); read_net(); read_wifi_details(); check_health(); screen = S_NET; dirty = true; }
static bool wifi_ask(const char *wait, const char *line) {
    const char *path = getenv("BINA_WIFI_SOCK"); struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path ? path : "/run/bina-wifi.sock"); wifi_stop();
    wifi_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (connect(wifi_fd, (struct sockaddr *)&a, sizeof a) || send(wifi_fd, line, strlen(line), MSG_NOSIGNAL) < 0) { wifi_stop(); show_toast("WiFi is not ready yet, please try again"); return false; }
    fcntl(wifi_fd, F_SETFL, O_NONBLOCK); snprintf(busy, sizeof busy, "%s", wait); dirty = true; return true;
}
static void wifi_scan(void) { if (wifi_ask("Looking for networks\xE2\x80\xA6", "scan\n")) clear_list("Choose a WiFi network", T_NETWORK); }
static void wifi_join(const char *pass) {
    char w[100], l[260]; snprintf(w, sizeof w, "Joining %s\xE2\x80\xA6", join_name); snprintf(l, sizeof l, "join\t%s\t%s\t%s\n", join_id, join_sec, pass);
    if (wifi_ask(w, l)) { joining = true; say("joining a WiFi network"); }
    memset(l, 0, sizeof l);
}
static void join_typed(void) {
    if (strlen(query) < 8 || (strlen(query) > 63 && (strlen(query) != 64 || strspn(query, "0123456789abcdefABCDEF") != 64))) show_toast("A WiFi password has 8 to 63 characters");
    else wifi_join(query);
}
static void wifi_ok(Item *it) {
    if (it->kind != I_WIFI) { wifi_scan(); return; }
    if (!strcmp(it->chan, "other")) { show_toast("%s uses a kind of sign-in that Bina TV cannot do", it->label); return; }
    if (!strcmp(it->chname, "active")) { show_toast("Already connected to %s", it->label); return; }
    snprintf(join_name, sizeof join_name, "%s", it->label); snprintf(join_id, sizeof join_id, "%s", it->arg); snprintf(join_sec, sizeof join_sec, "%s", it->chan);
    if (!strcmp(it->chan, "open") || *it->chname) wifi_join(""); else open_keys(true);
}
static void wifi_line(char *l) {
    char *f[6]; for (int i = 0; i < 6; i++) { f[i] = l ? strsep(&l, "\t") : NULL; if (!f[i]) f[i] = ""; }
    dirty = true;
    if (*f[0] == 'N' && list_type == T_NETWORK) {
        Item *it = add_item(); it->kind = I_WIFI; snprintf(it->label, sizeof it->label, "%s", f[5]); snprintf(it->arg, sizeof it->arg, "%s", f[1]);
        snprintf(it->chan, sizeof it->chan, "%s", f[3]); snprintf(it->chname, sizeof it->chname, "%s", f[4]);
        const char *s = !strcmp(f[4], "active") ? "Connected" : *f[4] ? "Saved" : !strcmp(f[3], "open") ? "No password" : !strcmp(f[3], "other") ? "Not supported" : "Password needed";
        snprintf(it->sub, sizeof it->sub, "%s  \xC2\xB7  %s%%", s, f[2]);
    } else if (*f[0] == 'E' && joining) { memset(query, 0, sizeof query); show_net(); show_toast("Connected to %s", join_name); say("joined"); }
    else if (*f[0] == 'E') {
        wifi_stop(); if (!nitems) show_toast("No WiFi network found");
        Item *it = add_item(); it->kind = I_COMMAND; strcpy(it->label, "Look again");
    } else if (*f[0] == 'X' && joining) {
        bool pw = !strcmp(f[1], "password") && strcmp(join_sec, "open"); wifi_stop(); say("not joined: %s", f[1]);
        if (pw && screen != S_KEYS) open_keys(true);  // the saved password is no longer right
        if (pw) show_toast(strcmp(join_sec, "sae") ? "Could not join %s. Is the password right?" : "Could not join %s. Wrong password, or its WPA3 does not work on this board", join_name);
        else show_toast(!strcmp(f[1], "range") ? "%s is not in range any more" : !strcmp(f[1], "address") ? "%s did not give an address" : "Could not join %s", join_name);
    } else if (*f[0] == 'X') { show_net(); show_toast("Could not look for networks, please try again"); }
}
static void wifi_read(void) {
    ssize_t n;
    while (wifi_fd >= 0 && (n = read(wifi_fd, wifi_buf + wifi_len, sizeof wifi_buf - 1 - wifi_len)) != 0) {
        if (n < 0) { if (errno == EAGAIN) return; break; }
        wifi_len += n; wifi_buf[wifi_len] = 0;
        for (char *e; wifi_fd >= 0 && (e = strchr(wifi_buf, '\n'));) {
            char l[sizeof wifi_buf]; *e = 0; strcpy(l, wifi_buf); wifi_len -= e + 1 - wifi_buf; memmove(wifi_buf, e + 1, wifi_len + 1); wifi_line(l);
        }
        if (wifi_len == sizeof wifi_buf - 1) wifi_len = 0;
    }
    if (wifi_fd >= 0) { char l[] = "X\terror"; wifi_line(l); }  // it ended without an answer
}

static void play_selected(void) {
    bool live = list_type == T_CHANNELS; int step;
    if (!strncmp(items[isel].arg, "web:", 4)) {  // a channel that only plays in its own web player
        char *argv[] = {"bina-web", items[isel].arg + 4, NULL}; run_app(argv, false, false, items[isel].label); return;
    }
    do {
        char title[300]; snprintf(title, sizeof title, "--force-media-title=%s", items[isel].label);
        char *argv[] = {"bina-play", title, "--", items[isel].arg, NULL};
        step = run_app(argv, true, live, items[isel].label);
        do isel = (isel + step + nitems) % nitems; while (step && !strncmp(items[isel].arg, "web:", 4));
    } while (step);
}
static void open_app(App *a) {
    say("open: %s", a->name);
    switch (a->type) {
    case T_CHANNELS: load_channels(a->name, a->target); break;
    case T_FILES: snprintf(root_dir, sizeof root_dir, "%s", *a->target ? a->target : "/media"); load_dir(a->name, root_dir); break;
    case T_WEB: { char *argv[] = {"bina-web", a->target, NULL}; run_app(argv, false, false, a->name); break; }
    case T_NETWORK: show_net(); break;
    case T_POWER: load_power(); break;
    case T_YOUTUBE: clear_list(a->name, T_YOUTUBE); yt_send(false, "Loading\xE2\x80\xA6", "home"); break;
    }
    dirty = true;
}
static void power(const char *label, const char *verb) {
    // only the Pi's service sets BINA_POWER, so running this program on a PC can never switch the PC off
    const char *on = getenv("BINA_POWER"); bool off = !strcmp(verb, "poweroff");
    if (!off && strcmp(verb, "reboot")) return;
    if (!on || strcmp(on, "1")) { say("power command ignored: %s", verb); show_toast("%s is off in test mode", label); return; }
    say("systemctl %s", verb); show_toast("%s\xE2\x80\xA6", label); draw();
    if (system(off ? "systemctl poweroff" : "systemctl reboot")) show_toast("%s failed", label);
}
static void handle_key(Key k) {
    dirty = true;
    if (screen == S_HOME) {
        if (k == K_LEFT && sel > 0) sel--;
        else if (k == K_RIGHT && sel < napps - 1) sel++;
        else if (k == K_UP && sel >= 4) sel -= 4;
        else if (k == K_DOWN && sel / 4 < (napps - 1) / 4) sel = sel + 4 < napps ? sel + 4 : napps - 1;
        else if (k == K_OK) open_app(&apps[sel]);
        return;
    }
    if (k == K_HOME) { if (yt_pid) yt_stop(); wifi_stop(); screen = S_HOME; return; }
    if (wifi_fd >= 0 && k != K_BACK) return;  // looking or joining; Back leaves
    if (screen == S_KEYS) { if (wifi_fd >= 0) wifi_stop(); keys_type(k); return; }
    if (screen == S_NET && k == K_OK) { wifi_scan(); return; }
    if (screen == S_LIST && list_type == T_NETWORK) {
        if (k == K_BACK) { show_net(); return; }
        if (nitems && k == K_OK) { wifi_ok(&items[isel]); return; }
    }
    if (screen == S_LIST && list_type == T_YOUTUBE) {
        if (*busy) { if (k == K_BACK) { yt_skip = yt_waiting; *busy = 0; if (!nitems) yt_back(); } return; }
        if (k == K_BACK) { yt_back(); return; }
        if (nitems && k == K_OK) { yt_ok(&items[isel]); return; }
        if (nitems && k == K_RIGHT && items[isel].kind == I_VIDEO && *items[isel].chan) {
            yt_send(true, "Opening channel\xE2\x80\xA6", "channel\t%s\t%s", items[isel].chan, items[isel].chname); return;
        }
    }
    if (k == K_BACK) {
        if (screen == S_LIST && list_type == T_FILES && strcmp(cur_dir, root_dir)) {
            char up[1024], was[1024]; strcpy(up, cur_dir); strcpy(was, cur_dir); *strrchr(up, '/') = 0;
            load_dir(strcmp(up, root_dir) ? strrchr(up, '/') + 1 : apps[sel].name, up);
            for (int i = 0; i < nitems; i++) if (!strcmp(items[i].arg, was)) isel = i;
        } else screen = S_HOME;
        return;
    }
    if (screen != S_LIST || !nitems) return;
    if (k == K_UP) isel = (isel + nitems - 1) % nitems;
    else if (k == K_DOWN) isel = (isel + 1) % nitems;
    else if (k == K_LEFT) isel = isel > 8 ? isel - 8 : 0;
    else if (k == K_RIGHT) isel = isel + 8 < nitems ? isel + 8 : nitems - 1;
    else if (k == K_OK || k == K_PLAY) {
        Item *it = &items[isel];
        if (it->kind == I_DIR) { char t[256], p[1024]; strcpy(t, it->label); strcpy(p, it->arg); load_dir(t, p); }
        else if (it->kind == I_SYSTEM) {
            power(it->label, it->arg);
        } else play_selected();
    }
}

// Commands from the phone remote, fields separated by tabs:
//   key name | text string | app number | chan app-number address | play address title | web address title | yt video-id title | power poweroff/reboot
static void do_command(char *l) {
    char *f[4]; for (int i = 0; i < 4; i++) { f[i] = l ? strsep(&l, "\t") : NULL; if (!f[i]) f[i] = ""; }
    dirty = true;
    if (!strcmp(f[0], "key")) { int code; Key k = key_named(f[1], &code); if (k) handle_key(k); return; }
    if (!strcmp(f[0], "text")) {
        if (screen != S_KEYS || wifi_fd >= 0) return;
        for (char *c = f[1]; *c; c++) { size_t n = strlen(query); if (*c == '\b') { if (n) query[n - 1] = 0; } else if (n < sizeof query - 1) { query[n] = *c; query[n + 1] = 0; } }
        typing = true; return;
    }
    if (!strcmp(f[0], "power")) { power(!strcmp(f[1], "poweroff") ? "Power off" : "Restart", f[1]); return; }
    int n = atoi(f[1]); bool web = !strncmp(f[1], "http://", 7) || !strncmp(f[1], "https://", 8);
    if (yt_pid) yt_stop();
    wifi_stop(); screen = S_HOME;
    if (!strcmp(f[0], "app") && n >= 0 && n < napps) { sel = n; open_app(&apps[n]); }
    else if (!strcmp(f[0], "chan") && n >= 0 && n < napps && apps[n].type == T_CHANNELS) {
        sel = n; load_channels(apps[n].name, apps[n].target);
        for (int i = 0; i < nitems; i++) if (!strcmp(items[i].arg, f[2])) { isel = i; play_selected(); break; }
    } else if (!strcmp(f[0], "web") && web) { char *argv[] = {"bina-web", f[1], NULL}; run_app(argv, false, false, *f[2] ? f[2] : f[1]); }
    else if (!strcmp(f[0], "play") && (web || *f[1] == '/')) {
        char title[300]; snprintf(title, sizeof title, "--force-media-title=%s", *f[2] ? f[2] : f[1]);
        char *argv[] = {"bina-play", title, "--", f[1], NULL}; run_app(argv, true, false, *f[2] ? f[2] : f[1]);
    } else if (!strcmp(f[0], "yt") && *f[1]) {
        for (int i = 0; i < napps; i++) if (apps[i].type == T_YOUTUBE) sel = i;
        char w[300]; snprintf(w, sizeof w, "Loading  %s", f[2]);
        clear_list("YouTube", T_YOUTUBE); yt_send(false, w, "home"); yt_send(false, w, "play\t%s", f[1]);
    }
}

static void on_signal(int s) { (void)s; quit_flag = 1; }

int main(void) {
    const char *cd = getenv("BINA_CONF"), *fd = getenv("BINA_FONTS"); char p[600];
    snprintf(conf_dir, sizeof conf_dir, "%s", cd ? cd : "/boot/firmware/tv");
    struct sigaction sa = {.sa_handler = on_signal}; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1"); SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
    int kb = -1; bool vt = !ioctl(0, KDGKBMODE, &kb);
    if (vt) { ioctl(0, KDSKBMODE, K_OFF); ioctl(0, KDSETMODE, KD_GRAPHICS); }

    load_apps(); TTF_Init();
    if (!fd) fd = "/usr/share/bina-tv/fonts";
    snprintf(p, sizeof p, "%s/bold.ttf", fd);
    f_clock = TTF_OpenFont(p, 68); f_mid = TTF_OpenFont(p, 34);
    snprintf(p, sizeof p, "%s/regular.ttf", fd); f_small = TTF_OpenFont(p, 28);
    if (!f_mid || !f_small) say("fonts: %s", TTF_GetError());

    ino_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    inotify_add_watch(ino_fd, "/dev/input", IN_CREATE | IN_ATTRIB);
    nl_fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
    struct sockaddr_nl nl = {.nl_family = AF_NETLINK, .nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_NEIGH};
    bind(nl_fd, (struct sockaddr *)&nl, sizeof nl);
    ctl_open(); scan_inputs(); read_net(); check_health();
    if (!video_up(50)) {  // no picture possible: say why in plain text, on the console that is still visible
        if (!*net.wifi) { probe_start(); for (int i = 0; i < 40 && probe.fd >= 0; i++) { usleep(100000); probe_read(); } }
        if (vt) { ioctl(0, KDSETMODE, KD_TEXT); ioctl(0, KDSKBMODE, kb); }
        dprintf(0, "\r\nBina TV: the TV screen could not start (%s).\r\n  Board: %s, %d C, power: %s\r\n  Memory card: %s\r\n  %s%s\r\n  Not working: %s\r\n  Trying again...\r\n",
                SDL_GetError(), health.model, health.temp, health.power, health.disk, *net.wifi ? "WiFi address: " : "", *net.wifi ? net.wifi : *health.wifi ? health.wifi : "WiFi: not connected", *health.failed ? health.failed : "-");
        return 1;
    }
    focus[0] = 1;

    Uint32 last = SDL_GetTicks(); bool first = true;
    while (!quit_flag) {
        if (*pending) { char c[sizeof pending]; strcpy(c, pending); *pending = 0; do_command(c); }
        Uint32 now = SDL_GetTicks();
        if (*toast && (Sint32)(now - toast_until) >= 0) { *toast = 0; dirty = true; }
        bool moving = animate(clampf((now - last) / 1000.f, 0, .05f)); last = now;
        if (dirty || moving) {
            dirty = false; draw();
            if (first) {
                struct timespec ts; clock_gettime(CLOCK_BOOTTIME, &ts);
                say("first frame %.1f s after kernel start", ts.tv_sec + ts.tv_nsec / 1e9);
                first = false;
                if (getenv("BINA_ONESHOT")) break;
            }
        }
        int wait = 0;
        if (!moving) {
            time_t t = time(NULL);
            wait = clock_ok() ? (60 - t % 60) * 1000 + 50 : 2000;  // wake for the next minute
            if ((!health.booted || *health.wifi || !*net.wifi) && wait > 1500) wait = 1500;  // watch closely while starting or in trouble
            if (*toast && toast_until - SDL_GetTicks() < (Uint32)wait) wait = toast_until - SDL_GetTicks() + 1;
        }
        if (*pending) continue;
        struct pollfd pf[MAXDEV + 6]; int n = ndevs;
        for (int i = 0; i < n; i++) pf[i] = (struct pollfd){devs[i].fd, POLLIN, 0};
        pf[n] = (struct pollfd){ino_fd, POLLIN, 0}; pf[n + 1] = (struct pollfd){nl_fd, POLLIN, 0};
        pf[n + 2] = (struct pollfd){yt_out, POLLIN, 0};  // ignored while it is -1
        pf[n + 3] = (struct pollfd){ctl_fd, POLLIN, 0};
        pf[n + 4] = (struct pollfd){probe.fd, POLLIN, 0};
        pf[n + 5] = (struct pollfd){wifi_fd, POLLIN, 0};
        int r = poll(pf, n + 6, wait);
        if (r == 0 && !moving) {  // redraw only when the clock has changed
            static time_t shown; time_t m = clock_ok() ? time(NULL) / 60 : 0;
            if (m != shown) { shown = m; dirty = true; }
            read_net(); check_health();
        }
        if (r <= 0) continue;
        if (pf[n + 4].revents) probe_read();
        if (pf[n + 5].revents) { wifi_read(); continue; }
        char b[8192];
        if (pf[n].revents) { while (read(ino_fd, b, sizeof b) > 0) {} scan_inputs(); }
        if (pf[n + 1].revents) { while (recv(nl_fd, b, sizeof b, 0) > 0) {} read_net(); }
        if (pf[n + 3].revents) { if (ctl_read(pending, sizeof pending)) continue; }
        if (pf[n + 2].revents) { yt_read(); continue; }
        for (int i = n - 1; i >= 0; i--) if (pf[i].revents) { Key k = read_dev(i); if (k) { handle_key(k); break; } }
    }
    yt_stop(); video_down(); TTF_Quit(); SDL_Quit();
    if (vt) { ioctl(0, KDSETMODE, KD_TEXT); ioctl(0, KDSKBMODE, kb); }
    return 0;
}
