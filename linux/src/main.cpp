// OpenDial-DAB for Linux: the window. GTK 3 + Cairo/Pango, drawn the same way as the Windows
// app (windows/src/main.cpp, Direct2D) - the VFD with the Band III channel, the service chip,
// favorites, the slideshow, the service name, programme type and DLS text, and a right-hand pane
// with the signal details (or the log). The layout code is the Windows app's, line for line;
// only the drawing calls, menus and dialogs are GTK's. Sources: a USB RTL-SDR, an rtl_tcp server
// or an IQ recording.
#include <gtk/gtk.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "coverart.hpp"
#include "dabsong.hpp"
#include "radio.hpp"
#include "rtl-sdr.h"
#include "store.hpp"
#include "util.hpp"

extern "C" void hidef_log_open(const char *path);

#ifndef APP_VERSION
#define APP_VERSION "0.5.2"
#endif
#define APP_ID "io.github.ferrellsl.OpenDialDAB"

namespace {

// ------------------------------------------------------------------ colors (Android colors.xml)

const uint32_t C_BG = 0x000000, C_TEXT = 0xECECEC, C_DIM = 0x9AA0A6, C_SURFACE = 0x121414;
const uint32_t C_VFD_ON = 0x4DF5D2, C_VFD_PANEL = 0x070D0C, C_VFD_EDGE = 0x1C2826;
const uint32_t C_BUTTON = 0xBB86FC, C_BUTTON_TEXT = 0x000000;
const uint32_t C_GOOD = 0x3DDC84, C_HOLDING = 0xFFB300, C_LOST = 0xFF5252, C_OFF = 0x808080;
const uint32_t C_STAR = 0xFFC107, C_TILE_EDGE = 0x808080;

// DirectWrite's weights, as Pango takes them
enum Weight { W_SEMI_LIGHT = 350, W_NORMAL = 400, W_SEMI_BOLD = 600, W_BOLD = 700 };

// ------------------------------------------------------------------ hit areas

struct R {
    float left = 0, top = 0, right = 0, bottom = 0;
};
R rect(float l, float t, float r, float b) { return R{l, t, r, b}; }

enum HitId {
    H_NONE, H_TUNE_DOWN, H_TUNE_UP, H_VFD, H_PAUSE, H_POWER, H_SETTINGS, H_VOLUME, H_SERVICE, H_PRESET,
    H_STAR, H_SIGNAL, H_DETAILS_HEAD, H_START, H_DETAILS, H_CHIP, H_STRIP, H_NOW_IMAGE,
    H_STRIP_LEFT, H_STRIP_RIGHT
};
struct Hit {
    R r;
    HitId id;
    int arg;
};
bool inside(const R &r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

struct Pic {
    std::string key;
    cairo_surface_t *surf = nullptr;
    float w = 0, h = 0;
    void reset() {
        if (surf) cairo_surface_destroy(surf);
        surf = nullptr;
        key.clear();
        w = h = 0;
    }
};

// ------------------------------------------------------------------ the app

struct App {
    GtkApplication *gapp = nullptr;
    GtkWidget *win = nullptr, *area = nullptr;
    cairo_t *cr = nullptr;                 // while drawing
    std::string uiFamily = "Sans";
    std::string vfdFamily = "Monospace";
    std::map<std::string, PangoFontDescription *> fonts;

    Settings cfg;
    std::unique_ptr<Radio> radio;
    std::vector<dab::Channel> channels;   // Band III
    std::vector<Hit> hits;
    Hit pressed{{0, 0, 0, 0}, H_NONE, 0};
    bool dragging = false;

    Snapshot snap;
    std::vector<std::string> log;
    unsigned pendingSid = 0;              // a favorite: play once its service shows up
    bool autoplay = false;                // test hook (--autoplay)
    std::string picKey;
    Pic nowPic;
    std::string nowPicBytes;              // what nowPic shows (for "Block this picture")
    dabsong::BlockList blocked;           // pictures the listener blocked
    std::map<std::string, Pic> presetPics;
    bool compact = false;
    bool programsOpen = false;
    long long programsCloseMs = 0;
    R chip{};
    float detailsScroll = 0, detailsMaxScroll = 0;
    R detailsArea{};
    bool winFull = false, winMaxed = false;
    std::string toast;
    long long toastUntilMs = 0;
    long long lastSaveMs = 0;
    bool handCursor = false;

    // the command line
    std::string argFile, argTcp, argChannel;
    bool tuneOnce = false;                 // --channel: tune it rather than scan first
    std::string snapPath;                  // test hook: --snapshot PATH SECONDS writes the window as a PNG, then quits
    int snapSeconds = 0, snapW = 0, snapH = 0;
};
App app;

// ------------------------------------------------------------------ Cairo/Pango helpers (the Direct2D ones, ported)

PangoFontDescription *format(float size, int weight = W_NORMAL, bool vfd = false) {
    std::string key = fmt("%d/%d/%d", (int)(size * 10), weight, vfd ? 1 : 0);
    auto it = app.fonts.find(key);
    if (it != app.fonts.end()) return it->second;
    PangoFontDescription *f = pango_font_description_new();
    pango_font_description_set_family(f, vfd ? app.vfdFamily.c_str() : app.uiFamily.c_str());
    pango_font_description_set_weight(f, (PangoWeight)weight);
    pango_font_description_set_absolute_size(f, size * PANGO_SCALE);
    app.fonts[key] = f;
    return f;
}

void setColor(uint32_t c, float a = 1.0f) {
    cairo_set_source_rgba(app.cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

void roundedPath(const R &r, float radius) {
    float w = r.right - r.left, h = r.bottom - r.top;
    radius = std::min(radius, std::min(w, h) / 2);
    cairo_new_sub_path(app.cr);
    if (radius <= 0) {
        cairo_rectangle(app.cr, r.left, r.top, w, h);
        return;
    }
    cairo_arc(app.cr, r.right - radius, r.top + radius, radius, -M_PI / 2, 0);
    cairo_arc(app.cr, r.right - radius, r.bottom - radius, radius, 0, M_PI / 2);
    cairo_arc(app.cr, r.left + radius, r.bottom - radius, radius, M_PI / 2, M_PI);
    cairo_arc(app.cr, r.left + radius, r.top + radius, radius, M_PI, 3 * M_PI / 2);
    cairo_close_path(app.cr);
}
void fill(const R &r, uint32_t c, float a = 1.0f, float radius = 0) {
    setColor(c, a);
    roundedPath(r, radius);
    cairo_fill(app.cr);
}
void stroke(const R &r, uint32_t c, float a, float radius, float width) {
    setColor(c, a);
    roundedPath(r, radius);
    cairo_set_line_width(app.cr, width);
    cairo_stroke(app.cr);
}
void clipTo(const R &r) {
    cairo_save(app.cr);
    cairo_rectangle(app.cr, r.left, r.top, r.right - r.left, r.bottom - r.top);
    cairo_clip(app.cr);
}
void unclip() { cairo_restore(app.cr); }

enum Align { LEFT, CENTER, RIGHT };

PangoLayout *layout(const std::string &text, PangoFontDescription *f, float w, Align align, bool wrap) {
    PangoLayout *l = pango_cairo_create_layout(app.cr);
    pango_layout_set_font_description(l, f);
    pango_layout_set_text(l, text.c_str(), (int)text.size());
    pango_layout_set_width(l, (int)(std::max(w, 1.0f) * PANGO_SCALE));
    pango_layout_set_alignment(l, align == CENTER ? PANGO_ALIGN_CENTER : align == RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    if (wrap) pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    else {
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
        pango_layout_set_single_paragraph_mode(l, TRUE);
    }
    return l;
}

float text(const std::string &s, const R &r, PangoFontDescription *f, uint32_t c, float a = 1.0f, Align align = LEFT,
           bool wrap = false, bool vcenter = false) {
    if (s.empty()) return 0;
    PangoLayout *l = layout(s, f, r.right - r.left, align, wrap);
    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(l, &lw, &lh);
    float y = r.top;
    if (vcenter) y = r.top + (r.bottom - r.top - lh) / 2;
    clipTo(r);
    setColor(c, a);
    cairo_move_to(app.cr, r.left, y);
    pango_cairo_show_layout(app.cr, l);
    unclip();
    g_object_unref(l);
    return (float)lh;
}
float textHeight(const std::string &s, PangoFontDescription *f, float w) {
    PangoLayout *l = layout(s.empty() ? " " : s, f, w, LEFT, true);
    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(l, &lw, &lh);
    g_object_unref(l);
    return (float)lh;
}
float textWidth(const std::string &s, PangoFontDescription *f) {
    PangoLayout *l = pango_cairo_create_layout(app.cr);
    pango_layout_set_font_description(l, f);
    pango_layout_set_text(l, s.c_str(), (int)s.size());
    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(l, &lw, &lh);
    g_object_unref(l);
    return (float)lw;
}

void addHit(const R &r, HitId id, int arg = 0) { app.hits.push_back(Hit{r, id, arg}); }

// Icons the Windows app takes from Segoe UI's symbols, drawn here so no font can miss them.
enum Icon { I_NONE, I_POWER, I_PAUSE, I_PLAY, I_STOP, I_GEAR, I_SPEAKER };
void icon(Icon which, const R &r, float size, uint32_t c, float a = 1.0f) {
    cairo_t *cr = app.cr;
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, s = size * 0.5f;
    setColor(c, a);
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, std::max(2.0f, size * 0.11f));
    switch (which) {
    case I_POWER:
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy + s * 0.08f, s * 0.78f, -M_PI / 2 + 0.75, 3 * M_PI / 2 - 0.75);
        cairo_stroke(cr);
        cairo_move_to(cr, cx, cy - s * 0.95f);
        cairo_line_to(cr, cx, cy - s * 0.05f);
        cairo_stroke(cr);
        break;
    case I_PAUSE:
        cairo_rectangle(cr, cx - s * 0.62f, cy - s * 0.75f, s * 0.42f, s * 1.5f);
        cairo_rectangle(cr, cx + s * 0.2f, cy - s * 0.75f, s * 0.42f, s * 1.5f);
        cairo_fill(cr);
        break;
    case I_PLAY:
        cairo_move_to(cr, cx - s * 0.55f, cy - s * 0.8f);
        cairo_line_to(cr, cx + s * 0.8f, cy);
        cairo_line_to(cr, cx - s * 0.55f, cy + s * 0.8f);
        cairo_close_path(cr);
        cairo_fill(cr);
        break;
    case I_STOP:
        cairo_rectangle(cr, cx - s * 0.62f, cy - s * 0.62f, s * 1.24f, s * 1.24f);
        cairo_fill(cr);
        break;
    case I_GEAR: {
        const int teeth = 8;
        float ro = s * 0.95f, ri = s * 0.7f;
        cairo_new_path(cr);
        for (int i = 0; i < teeth * 2; i++) {
            float a0 = (float)(i * M_PI / teeth - M_PI / (teeth * 2)), a1 = (float)((i + 1) * M_PI / teeth - M_PI / (teeth * 2));
            float rr = i % 2 == 0 ? ro : ri;
            if (i == 0) cairo_move_to(cr, cx + rr * cos(a0), cy + rr * sin(a0));
            else cairo_line_to(cr, cx + rr * cos(a0), cy + rr * sin(a0));
            cairo_line_to(cr, cx + rr * cos(a1), cy + rr * sin(a1));
        }
        cairo_close_path(cr);
        cairo_new_sub_path(cr);
        cairo_arc_negative(cr, cx, cy, s * 0.32f, 0, -2 * M_PI);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_fill(cr);
        break;
    }
    case I_SPEAKER:
        cairo_move_to(cr, cx - s * 0.9f, cy - s * 0.3f);
        cairo_line_to(cr, cx - s * 0.45f, cy - s * 0.3f);
        cairo_line_to(cr, cx + s * 0.05f, cy - s * 0.8f);
        cairo_line_to(cr, cx + s * 0.05f, cy + s * 0.8f);
        cairo_line_to(cr, cx - s * 0.45f, cy + s * 0.3f);
        cairo_line_to(cr, cx - s * 0.9f, cy + s * 0.3f);
        cairo_close_path(cr);
        cairo_fill(cr);
        cairo_set_line_width(cr, std::max(1.5f, size * 0.08f));
        for (float k : {0.45f, 0.8f}) {
            cairo_new_path(cr);
            cairo_arc(cr, cx + s * 0.05f, cy, s * k, -0.8, 0.8);
            cairo_stroke(cr);
        }
        break;
    default: break;
    }
    cairo_restore(cr);
}

void button(const R &r, const std::string &label, HitId id, int arg = 0, float size = 20, uint32_t bg = C_BUTTON,
            uint32_t fg = C_BUTTON_TEXT, float bgAlpha = 1.0f, Icon ic = I_NONE) {
    fill(r, bg, bgAlpha, 12);
    if (ic != I_NONE) icon(ic, r, size, fg);
    else text(label, r, format(size, W_SEMI_BOLD), fg, 1.0f, CENTER, false, true);
    addHit(r, id, arg);
}

bool makePic(Pic &p, const std::string &bytes, const std::string &key) {
    p.reset();
    p.key = key;
    if (bytes.empty()) return false;
    GdkPixbufLoader *ld = gdk_pixbuf_loader_new();
    bool ok = gdk_pixbuf_loader_write(ld, (const guchar *)bytes.data(), bytes.size(), nullptr);
    ok = gdk_pixbuf_loader_close(ld, nullptr) && ok;
    GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(ld) : nullptr;
    if (pb) {
        g_object_ref(pb);
        int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
        if (w > 1200 || h > 1200) {
            float s = 1200.0f / std::max(w, h);
            GdkPixbuf *small = gdk_pixbuf_scale_simple(pb, std::max(1, (int)(w * s)), std::max(1, (int)(h * s)), GDK_INTERP_HYPER);
            g_object_unref(pb);
            pb = small;
        }
        p.surf = gdk_cairo_surface_create_from_pixbuf(pb, 1, nullptr);
        p.w = (float)gdk_pixbuf_get_width(pb);
        p.h = (float)gdk_pixbuf_get_height(pb);
        g_object_unref(pb);
    }
    g_object_unref(ld);
    return p.surf != nullptr;
}

R drawFit(const Pic &p, const R &r) {
    if (!p.surf || p.w <= 0 || p.h <= 0) return rect(0, 0, 0, 0);
    float rw = r.right - r.left, rh = r.bottom - r.top;
    float s = std::min(rw / p.w, rh / p.h);
    float w = p.w * s, h = p.h * s;
    R d = rect(r.left + (rw - w) / 2, r.top + (rh - h) / 2, r.left + (rw - w) / 2 + w, r.top + (rh - h) / 2 + h);
    cairo_save(app.cr);
    cairo_rectangle(app.cr, d.left, d.top, w, h);
    cairo_clip(app.cr);
    cairo_translate(app.cr, d.left, d.top);
    cairo_scale(app.cr, s, s);
    cairo_set_source_surface(app.cr, p.surf, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(app.cr), CAIRO_FILTER_GOOD);
    cairo_paint(app.cr);
    cairo_restore(app.cr);
    return d;
}

// The DSEG7 font (the VFD digits) from data/fonts, without installing it.
void loadFonts() {
    std::string path = dataDir() + "/fonts/DSEG7Classic-Bold.ttf";
    if (fileExists(path) && FcConfigAppFontAddFile(FcConfigGetCurrent(), (const FcChar8 *)path.c_str())) app.vfdFamily = "DSEG7 Classic";
    // the desktop's own UI font ("Ubuntu 11" -> "Ubuntu")
    gchar *name = nullptr;
    g_object_get(gtk_settings_get_default(), "gtk-font-name", &name, nullptr);
    if (name) {
        PangoFontDescription *d = pango_font_description_from_string(name);
        const char *fam = pango_font_description_get_family(d);
        if (fam && *fam) app.uiFamily = fam;
        pango_font_description_free(d);
        g_free(name);
    }
}

void redraw() {
    if (app.area) gtk_widget_queue_draw(app.area);
}

// ------------------------------------------------------------------ what's on the air

bool running() { return app.radio && app.radio->on(); }
bool liveRunning() { return app.radio && app.radio->live(); }

// The channel on the display: the source's while it runs, else the one we'll tune.
std::string shownChannel() {
    if (running()) return app.radio->channel();
    return app.cfg.channel;
}
int channelHz(const std::string &ch) {
    for (auto &c : app.channels) if (c.name == ch) return c.hz;
    return 0;
}

std::vector<DabService> audioServices() {
    std::vector<DabService> v;
    for (auto &s : app.snap.services) if (s.audio()) v.push_back(s);
    return v;
}
const DabService *currentService() {
    unsigned sid = running() ? app.radio->playingSid() : 0;
    if (!sid) return nullptr;
    for (auto &s : app.snap.services) if (s.sid == sid) return &s;
    return nullptr;
}
std::string serviceName(const DabService &s) { return s.label.empty() ? fmt("%04X", s.sid) : s.label; }

// The slide, unless the song is on and the slide isn't the song's own (then the cover from online,
// when that is on and found): see engine/cover/dabsong.hpp.
void updatePicture() {
    unsigned sid = running() ? app.radio->playingSid() : 0;
    const Snapshot &s = app.snap;
    std::string slide = s.slide;
    bool songArt = s.slideIsSongArt;
    if (slide.empty() && sid) { slide = slides::load(shownChannel(), sid); songArt = false; }   // the last one we kept
    std::string cover;
    if (sid && dabsong::wantCover(app.cfg.coverArt, s.hasSong, songArt, app.blocked, slide))
        cover = coverart::picture(s.songArtist, s.songTitle);
    std::string key = fmt("%u/%d/%d/%s/%d/%d/%d/%d/%d", sid, s.slideGen, slides::version(), shownChannel().c_str(),
                          s.songSerial, coverart::version(), app.blocked.count(), app.cfg.coverArt ? 1 : 0, (int)cover.size());
    if (key == app.picKey) return;
    app.picKey = key;
    std::string bytes;
    if (sid) {
        switch (dabsong::choose(app.cfg.coverArt, s.hasSong, songArt, app.blocked, slide, cover)) {
        case dabsong::Shown::Cover: bytes = cover; break;
        case dabsong::Shown::Slide: bytes = slide; break;
        case dabsong::Shown::None: break;
        }
    }
    if (bytes != app.nowPicBytes && app.radio) {
        const char *what = bytes.empty() ? "none" : bytes == cover ? "cover art from online" : "the station's slide";
        app.radio->addLog(fmt("Picture: %s%s", what, s.hasSong ? fmt(" (%s / %s)", s.songArtist.c_str(), s.songTitle.c_str()).c_str() : ""));
    }
    app.nowPicBytes = bytes;
    makePic(app.nowPic, bytes, key);
}

// ------------------------------------------------------------------ cover art online

void showToast(const std::string &t, long long ms = 6000);

std::mutex g_coverLogM;
std::vector<std::string> g_coverLog;      // from the cover-art thread, to the Details log on the next tick
void coverLog(const char *line) {
    std::lock_guard<std::mutex> l(g_coverLogM);
    if (g_coverLog.size() < 50) g_coverLog.push_back(std::string("Cover art: ") + line);
}
void setupCoverArt() {
    coverart::setCacheDir(stateDir() + "/cover_art");
    coverart::setLogger(coverLog);
    coverart::setAppVersion(APP_VERSION);
    coverart::configure(app.cfg.coverArt, app.cfg.coverArtMb, app.cfg.coverArtDays);
    app.blocked.load(configDir() + "/blocked_pictures.txt");
}

bool isFavorite() {
    const DabService *s = currentService();
    if (!s) return false;
    for (const Preset &p : app.cfg.presets) if (p.channel == shownChannel() && p.sid == s->sid) return true;
    return false;
}

// ------------------------------------------------------------------ painting

void drawVfd(const R &r) {
    fill(r, C_VFD_PANEL, 1, 16);
    stroke(r, C_VFD_EDGE, 1, 16, 2);
    addHit(r, H_VFD);
    float h = r.bottom - r.top;
    std::string ch = shownChannel();
    int hz = channelHz(ch);
    // DSEG: '!' is a blank as wide as a digit, so the ghost "888.888" sits under every digit.
    std::string shown = hz ? fmt("%.3f", hz / 1e6) : std::string("---.---");
    while (shown.size() < 7) shown = "!" + shown;
    std::string ghost = "888.888";
    float unitW = h * 0.95f;
    R digits = rect(r.left + 12, r.top, r.right - unitW - 8, r.bottom);
    PangoFontDescription *vf = format(h * 0.56f, W_BOLD, true);
    text(ghost, digits, vf, C_VFD_ON, 0.12f, RIGHT, false, true);
    for (float dx : {-1.5f, 1.5f}) text(shown, rect(digits.left + dx, digits.top, digits.right + dx, digits.bottom), vf, C_VFD_ON, 0.25f, RIGHT, false, true);
    text(shown, digits, vf, C_VFD_ON, 1.0f, RIGHT, false, true);
    // the channel ("12B", lit while synced) where OpenDial has its "HD" lamp, and the unit
    bool lit = running() && app.snap.sync;
    std::string label = hz ? ch : (app.radio && app.radio->source() == Radio::FILE ? "IQ" : "--");
    R side = rect(r.right - unitW - 4, r.top + h * 0.14f, r.right - 8, r.top + h * 0.5f);
    text(label, side, format(h * 0.24f, W_BOLD), C_VFD_ON, lit ? 1.0f : 0.15f, LEFT, false, true);
    R unit = rect(side.left, r.top + h * 0.5f, side.right, r.bottom - h * 0.14f);
    text("MHz", unit, format(h * 0.24f), C_VFD_ON, 1.0f, LEFT, false, true);
}

void drawTopBar(float W) {
    float top = 12, bh = 84;
    button(rect(16, top, 80, top + bh), "\xE2\x9D\xAE", H_TUNE_DOWN, 0, 30);       // ❮
    float vfdW = std::min(480.0f, std::max(320.0f, W * 0.37f));
    drawVfd(rect(92, top, 92 + vfdW, top + bh));
    button(rect(104 + vfdW, top, 168 + vfdW, top + bh), "\xE2\x9D\xAF", H_TUNE_UP, 0, 30);   // ❯
    float x = 188 + vfdW;
    bool on = running();
    bool paused = on && app.radio->paused();
    R pr = rect(x, top + 14, x + 56, top + bh - 14);
    if (on) button(pr, "", H_PAUSE, 0, 22, C_SURFACE, C_TEXT, 1.0f, paused ? I_PLAY : I_PAUSE);
    x += 64;
    R sr = rect(x, top + 14, x + 56, top + bh - 14);
    button(sr, "", H_POWER, 0, on ? 20 : 26, C_SURFACE, on ? C_TEXT : C_GOOD, 1.0f, on ? I_STOP : I_POWER);
    x += 76;
    float vw = std::min(180.0f, W - x - 90);
    if (vw > 60) {
        R vr = rect(x, top + 30, x + vw, top + bh - 30);
        icon(I_SPEAKER, rect(x, top + 2, x + 22, top + 26), 16, C_DIM);
        float cy = (vr.top + vr.bottom) / 2;
        fill(rect(vr.left, cy - 2, vr.right, cy + 2), C_DIM, 0.4f, 2);
        float kx = vr.left + vw * app.cfg.volume / 100.0f;
        fill(rect(vr.left, cy - 2, kx, cy + 2), C_VFD_ON, 1, 2);
        setColor(C_VFD_ON);
        cairo_new_path(app.cr);
        cairo_arc(app.cr, kx, cy, 8, 0, 2 * M_PI);
        cairo_fill(app.cr);
        text(fmt("%d %%", app.cfg.volume), rect(x + 20, top, x + vw, top + 28), format(13), C_DIM, 1, RIGHT);
        addHit(rect(vr.left - 8, top + 20, vr.right + 8, top + bh - 20), H_VOLUME);
    }
    button(rect(W - 72, top + 14, W - 16, top + bh - 14), "", H_SETTINGS, 0, 26, C_SURFACE, C_TEXT, 1.0f, I_GEAR);
}

// The service chip (OpenDial's "HD1 ❯"): the service you hear; a click opens the strip with all
// of the ensemble's services. Returns the height used.
float drawServiceChip(float left, float y) {
    auto list = audioServices();
    if (!running() || list.empty()) {
        app.programsOpen = false;
        return 0;
    }
    const DabService *cur = currentService();
    std::string label = cur ? serviceName(*cur) : fmt("%d services", (int)list.size());
    PangoFontDescription *f = format(18, W_SEMI_BOLD);
    float tw = std::min(textWidth(label, f), 420.0f);
    R r = rect(left, y, left + tw + 64, y + 48);
    fill(r, C_BUTTON, 1, 10);
    text(label, rect(r.left + 18, r.top, r.left + 18 + tw + 4, r.bottom), f, C_BUTTON_TEXT, 1, LEFT, false, true);
    text("\xE2\x9D\xAF", rect(r.right - 36, r.top, r.right - 10, r.bottom), format(22, W_BOLD), C_BUTTON_TEXT, 1, CENTER, false, true);   // ❯
    addHit(r, H_CHIP);
    app.chip = r;
    return 58;
}

// The open strip: from the chip to the window's right edge, over everything: a button per
// service, its name over "DAB+ 64k". Scrolls with the wheel when they don't fit; then a faded
// edge with a ❮ / ❯ button shows there are more, and clicking it scrolls by most of a page.
float g_stripScroll = 0, g_stripPage = 0;
void drawServiceStrip(float W) {
    auto list = audioServices();
    if (!app.programsOpen || !running() || list.empty()) {
        app.programsOpen = false;
        return;
    }
    R box = rect(app.chip.left - 10, app.chip.top - 8, W - 16, app.chip.top + 56 + 8);
    fill(rect(box.left + 3, box.top + 4, box.right + 3, box.bottom + 4), 0x000000, 0.5f, 14);
    fill(box, 0x2A2D2E, 1, 14);
    stroke(box, C_TILE_EDGE, 0.5f, 14, 1);
    addHit(box, H_STRIP);
    int n = (int)list.size();
    const float gap = 8, minW = 150;
    float avail = box.right - box.left - 20;
    float w = std::max(minW, (avail - gap * (n - 1)) / n);
    float total = w * n + gap * (n - 1);
    g_stripScroll = std::min(std::max(g_stripScroll, 0.0f), std::max(0.0f, total - avail));
    R clip = rect(box.left + 10, box.top, box.right - 10, box.bottom);
    clipTo(clip);
    float x = box.left + 10 - g_stripScroll;
    unsigned playing = app.radio->playingSid();
    for (const DabService &s : list) {
        R r = rect(x, box.top + 8, x + w, box.bottom - 8);
        bool sel = s.sid == playing;
        fill(r, sel ? C_BUTTON : C_SURFACE, 1, 10);
        if (!sel) stroke(r, C_TILE_EDGE, 0.5f, 10, 1);
        uint32_t fg = sel ? C_BUTTON_TEXT : C_TEXT;
        text(serviceName(s), rect(r.left + 8, r.top + 4, r.right - 8, r.top + 27), format(16, W_SEMI_BOLD), fg, 1, CENTER, false, true);
        text(fmt("%s %dk", s.kind.c_str(), s.kbps), rect(r.left + 8, r.top + 26, r.right - 8, r.bottom - 4), format(13), fg, 0.85f, CENTER, false, true);
        R hit = rect(std::max(r.left, clip.left), r.top, std::min(r.right, clip.right), r.bottom);
        if (hit.right > hit.left) addHit(hit, H_SERVICE, (int)s.sid);
        x += w + gap;
    }
    unclip();

    g_stripPage = std::max(w + gap, avail - w);
    float maxScroll = std::max(0.0f, total - avail);
    auto edge = [&](bool left) {
        // fade the cut-off buttons into the strip's background, then a round arrow button
        const int steps = 12;
        const float fw = 56;
        for (int i = 0; i < steps; i++) {
            float a = (float)(i + 1) / steps;   // more opaque toward the edge
            float x0 = left ? clip.left + fw - (i + 1) * fw / steps : clip.right - fw + i * fw / steps;
            float x1 = x0 + fw / steps + 0.5f;
            fill(rect(x0, box.top + 1, x1, box.bottom - 1), 0x2A2D2E, a * 0.92f);
        }
        fill(rect(left ? box.left + 1 : clip.right - 2, box.top + 1, left ? clip.left + 2 : box.right - 1, box.bottom - 1),
             0x2A2D2E, 1);
        float cy = (box.top + box.bottom) / 2, cx = left ? clip.left + 14 : clip.right - 14;
        R b = rect(cx - 18, cy - 18, cx + 18, cy + 18);
        fill(b, C_BUTTON, 1, 18);
        text(left ? "\xE2\x9D\xAE" : "\xE2\x9D\xAF", rect(b.left, b.top, b.right, b.bottom - 2),
             format(18, W_BOLD), C_BUTTON_TEXT, 1, CENTER, false, true);   // ❮ ❯
        addHit(b, left ? H_STRIP_LEFT : H_STRIP_RIGHT);
    };
    if (g_stripScroll > 0.5f) edge(true);
    if (g_stripScroll < maxScroll - 0.5f) edge(false);
}

// The favorites as tiles across the left column, wrapping; returns the height used.
float drawPresets(float left, float right, float y) {
    const float tw = app.compact ? 114.0f : 150.0f, th = app.compact ? 80.0f : 112.0f;
    const float gap = app.compact ? 8.0f : 12.0f;
    const float k = th / 112;
    if (app.cfg.presets.empty()) {
        text("No favorites yet. Click \xE2\x98\x86 next to the service name to add one.", rect(left, y, right, y + 40),
             format(app.compact ? 14.0f : 15.0f), C_DIM, 1, LEFT, false, true);
        return 48;
    }
    float x = left, top = y;
    std::string ch = shownChannel();
    unsigned playing = running() ? app.radio->playingSid() : 0;
    for (size_t i = 0; i < app.cfg.presets.size(); i++) {
        const Preset &p = app.cfg.presets[i];
        if (x + tw > right && x > left) {
            x = left;
            y += th + gap;
        }
        R r = rect(x, y, x + tw, y + th);
        bool current = p.channel == ch && p.sid == playing;
        fill(r, C_SURFACE, 1, 14);
        stroke(r, current ? C_VFD_ON : C_TILE_EDGE, current ? 1.0f : 0.35f, 14, current ? 3.0f : 1.0f);
        std::string key = fmt("%s/%u/%d", p.channel.c_str(), p.sid, slides::version());
        Pic &pic = app.presetPics[fmt("%s/%u", p.channel.c_str(), p.sid)];
        if (pic.key != key) makePic(pic, slides::load(p.channel, p.sid), key);
        R logoArea = rect(r.left + 10, r.top + 8 * k, r.right - 10, r.top + 64 * k);
        if (pic.surf) drawFit(pic, logoArea);
        else text(p.shortLabel.empty() ? p.label : p.shortLabel, logoArea, format(20 * k, W_BOLD), C_TEXT, 0.5f, CENTER, false, true);
        text(p.label, rect(r.left + 6, r.top + 66 * k, r.right - 6, r.top + 88 * k), format(16 * k, W_BOLD), C_TEXT, 1, CENTER, false, true);
        int hz = channelHz(p.channel);
        std::string where = hz ? fmt("%s  %.3f", p.channel.c_str(), hz / 1e6) : std::string("IQ");
        text(where, rect(r.left + 6, r.top + 88 * k, r.right - 6, r.bottom - 6 * k), format(13 * std::max(k, 0.9f)), C_DIM, 1, CENTER, false, true);
        addHit(r, H_PRESET, (int)i);
        x += tw + gap;
    }
    return y + th + gap + 2 - top;
}

struct SigLine {
    uint32_t color;
    std::string text;
};
SigLine signalLine() {
    bool on = running();
    const Snapshot &s = app.snap;
    bool recentErrors = nowMs() - s.lastErrorMs < 3000 && s.lastErrorMs > 0;
    bool scanning = on && app.radio->scanning();
    SigLine l;
    l.color = !on || scanning ? C_OFF : s.sync && !recentErrors ? C_GOOD : s.sync ? C_HOLDING : s.everSynced ? C_LOST : C_OFF;
    if (!on) l.text = "Radio off";
    else if (scanning) l.text = "Scanning\xE2\x80\xA6";
    else if (!s.sync) l.text = s.everSynced ? "Sync lost" : "Searching\xE2\x80\xA6";
    else {
        const DabService *cur = currentService();
        std::string kind = cur ? fmt("%s %dk", cur->kind.c_str(), cur->kbps) : "DAB";
        l.text = fmt("%s   SNR %.0f dB   errors %lld", kind.c_str(), s.snr, s.frameErrors + s.aacErrors + s.rsUncorrected);
    }
    return l;
}

void drawSignalLine(const R &sl, float size) {
    SigLine line = signalLine();
    text("\xE2\x97\x8F", rect(sl.left, sl.top, sl.left + 24, sl.bottom), format(16), line.color, 1, LEFT, false, true);
    text(line.text, rect(sl.left + 26, sl.top, sl.right - 30, sl.bottom), format(size), C_TEXT, 0.9f, LEFT, false, true);
    text(app.cfg.detailsOpen ? "\xE2\x96\xB4" : "\xE2\x96\xBE", rect(sl.right - 26, sl.top, sl.right, sl.bottom), format(16), C_DIM, 1, CENTER, false, true);
    addHit(sl, H_SIGNAL);
}

std::string statusHint() {
    if (!app.radio) return "";
    if (app.radio->opening()) {
        std::string m = app.radio->message();
        return m.empty() ? "Opening\xE2\x80\xA6" : m;
    }
    if (!running()) {
        std::string m = app.radio->message();
        return m.empty() ? "Plug in the RTL-SDR, or use an rtl_tcp server or a recording from \xE2\x9A\x99." : m;
    }
    if (app.radio->scanning()) return "Scanning Band III (about a minute)\xE2\x80\xA6";
    if (app.radio->paused()) return "Paused";
    if (!app.snap.sync) {
        return app.snap.everSynced ? "The signal is gone. Check the antenna or the gain (\xE2\x9A\x99)." : "Looking for a DAB ensemble on this channel\xE2\x80\xA6";
    }
    if (!currentService() && !audioServices().empty()) return "Click the button above to choose a service.";
    return "";
}

void drawNowPlaying(const R &area) {
    bool on = running();
    const DabService *cur = currentService();
    float W = area.right - area.left;
    float y = area.top;

    // the slideshow: above the text when there's room, else beside it (as OpenDial does)
    float textBlock = 230;
    float picH = std::min(W * 0.75f, area.bottom - area.top - textBlock);
    bool side = app.compact || picH < 160;
    float left = area.left, picBottom = y;
    if (side) {
        float freeH = area.bottom - area.top;
        float besideSz = std::min(freeH - 40, W - 165);
        float aboveSz = std::min(W, freeH - 170);
        float sz = std::max(besideSz, aboveSz);
        if (app.nowPic.surf && sz >= 64) {
            if (besideSz >= aboveSz) {
                R where = drawFit(app.nowPic, rect(area.left, y, area.left + sz, y + sz));
                addHit(where, H_NOW_IMAGE);
                left = area.left + sz + 14;
                picBottom = y + sz + 8;
            } else {
                R where = drawFit(app.nowPic, rect(area.left, y, area.right, y + sz));
                addHit(where, H_NOW_IMAGE);
                y += sz + 10;
            }
        }
    } else if (app.nowPic.surf && picH > 80) {
        R where = drawFit(app.nowPic, rect(area.left, y, area.right, y + picH));
        addHit(where, H_NOW_IMAGE);
        y += picH + 14;
    } else if (picH > 80) {
        y += std::min(picH, 60.0f);
    }
    const float nameF = side ? 24.0f : 38.0f, progF = side ? 16.0f : 20.0f, titleF = side ? 19.0f : 26.0f;

    // name and star
    float rowH = side ? std::ceil(nameF * 1.35f) : 56;
    float starW = side ? 32 : 48;
    std::string name = cur ? serviceName(*cur) : !app.snap.ensemble.empty() ? app.snap.ensemble
                     : on ? app.radio->sourceName() : std::string("OpenDial-DAB");
    R star = rect(area.right - starW, y + 2, area.right, y + rowH - 2);
    text(name, rect(left, y, cur ? star.left - 6 : area.right, y + rowH), format(nameF, W_SEMI_LIGHT), C_TEXT, 1, LEFT, false, true);
    if (cur) {
        bool fav = isFavorite();
        text(fav ? "\xE2\x98\x85" : "\xE2\x98\x86", star, format(side ? 22.0f : 30.0f), fav ? C_STAR : C_TEXT, 1, CENTER, false, true);
        addHit(star, H_STAR);
    }
    y += side ? rowH : rowH + 4;

    // "DAB+ · Pop Music", or the ensemble and its size
    std::string prog;
    if (cur) {
        prog = cur->kind;
        std::string pty = ptyName(cur->pty);
        if (!pty.empty()) prog += " \xC2\xB7 " + pty;
    } else if (!app.snap.ensemble.empty()) {
        prog = fmt("%s \xC2\xB7 %d services", app.snap.ensemble.c_str(), (int)audioServices().size());
    }
    if (!prog.empty()) {
        float h = side ? std::ceil(progF * 1.35f) : 30;
        text(prog, rect(left, y, area.right, y + h), format(progF), C_VFD_ON, 1, LEFT, false, true);
        y += side ? h + 4 : 34;
    }

    // why it's silent / what it's doing
    std::string hint = statusHint();
    if (!hint.empty()) {
        float h = text(hint, rect(left, y + 6, area.right, y + 80), format(side ? 15.0f : 17.0f), on ? C_TEXT : C_HOLDING,
                       on ? 0.85f : 1.0f, LEFT, true);
        y += std::min(h, 74.0f) + (side ? 12 : 18);
    }
    if (!on && !app.radio->opening()) {
        R sb = rect(left, y, left + (side ? 180 : 220), y + (side ? 42 : 52));
        button(sb, "\xE2\x96\xB6  Start radio", H_START, 0, side ? 17 : 20);
        y += side ? 50 : 66;
    }
    // DLS: DAB's "now playing" text
    if (cur && !app.snap.dls.empty()) {
        float maxH = std::max(0.0f, area.bottom - 40 - y);
        float h = std::min(textHeight(app.snap.dls, format(titleF), area.right - left), std::min(maxH, side ? 80.0f : 110.0f));
        if (h > 0) {
            clipTo(rect(left, y, area.right, y + h));
            text(app.snap.dls, rect(left, y, area.right, y + h + 200), format(titleF, W_SEMI_BOLD), C_TEXT, 1, LEFT, true);
            unclip();
            y += h + 8;
        }
    }
    y = std::max(y + (side ? 6 : 10), picBottom);
    if (!app.compact) {
        if (side) y = area.bottom - 30;
        y = std::min(y, area.bottom - 30);
        drawSignalLine(rect(area.left, y, area.right, y + 30), side ? 16.0f : 18.0f);
    }
}

std::vector<std::pair<std::string, std::string>> detailRows() {
    std::vector<std::pair<std::string, std::string>> rows;
    bool on = running();
    const Snapshot &s = app.snap;
    std::string ch = shownChannel();
    int hz = channelHz(ch);
    rows.push_back({"Source", on ? app.radio->sourceName() : "off"});
    rows.push_back({"Channel", hz ? fmt("%s  (%.3f MHz)", ch.c_str(), hz / 1e6) : std::string("-")});
    rows.push_back({"Sync", on && s.sync ? "yes" : "no"});
    rows.push_back({"SNR", on && s.sync ? fmt("%.1f dB", s.snr) : std::string("-")});
    rows.push_back({"Ensemble", !s.ensemble.empty() ? fmt("%s  (%04X)", s.ensemble.c_str(), s.eid) : std::string("-")});
    int na = (int)audioServices().size();
    rows.push_back({"Services", s.services.empty() ? std::string("-") : fmt("%d audio, %d data", na, (int)s.services.size() - na)});
    if (const DabService *c = currentService()) {
        rows.push_back({"Service", fmt("%s  (SId %04X)", serviceName(*c).c_str(), c->sid)});
        std::string pty = ptyName(c->pty);
        rows.push_back({"Type", pty.empty() ? "none" : pty});
        rows.push_back({"Audio", fmt("%s, %d kbit/s", c->kind.c_str(), c->kbps)});
        if (!s.audioMode.empty()) rows.push_back({"Decoder", s.audioMode});
        if (s.audioRate > 0) rows.push_back({"Sample rate", fmt("%d Hz", s.audioRate)});
        rows.push_back({"Sub-channel", fmt("%d, protection %s", c->subch, c->protection.empty() ? "-" : c->protection.c_str())});
        rows.push_back({"Frame errors", fmt("%lld", s.frameErrors)});
        if (c->kind == "DAB+") {
            rows.push_back({"AAC errors", fmt("%lld", s.aacErrors)});
            rows.push_back({"RS errors", fmt("%lld fixed, %lld not", s.rsCorrected, s.rsUncorrected)});
        }
    }
    rows.push_back({"Gain", on ? app.radio->gainText() : "-"});
    if (on) {
        std::string d = app.radio->sourceDescription();
        for (auto &c : d) if (c == '\n') c = ' ';
        rows.push_back({"Receiver", d});
    }
    return rows;
}

// The right-hand pane: the details table, or (closed) the engine's log; both scroll with the wheel.
void drawPane(const R &area) {
    PangoFontDescription *f = format(app.compact ? 14.0f : 15.0f);
    std::vector<std::pair<std::string, std::string>> rows;
    if (app.cfg.detailsOpen) rows = detailRows();
    else for (auto it = app.log.rbegin(); it != app.log.rend(); ++it) rows.push_back({"", *it});   // newest first
    float nameW = 0, gap = 12;
    if (app.cfg.detailsOpen) {
        for (auto &r : rows) nameW = std::max(nameW, textWidth(r.first, f));
        nameW = std::min(std::ceil(nameW) + 2, 120.0f);
    } else gap = 0;
    float valueW = area.right - area.left - nameW - gap;
    float total = 0;
    std::vector<float> heights;
    for (auto &r : rows) {
        float h = textHeight(r.second, f, valueW) + 6;
        heights.push_back(h);
        total += h;
    }
    app.detailsArea = area;
    app.detailsMaxScroll = std::max(0.0f, total - (area.bottom - area.top));
    app.detailsScroll = std::min(std::max(app.detailsScroll, 0.0f), app.detailsMaxScroll);
    clipTo(area);
    float y = area.top - app.detailsScroll;
    for (size_t i = 0; i < rows.size(); i++) {
        if (y + heights[i] > area.top && y < area.bottom) {
            if (nameW > 0) text(rows[i].first, rect(area.left, y, area.left + nameW, y + heights[i]), f, C_TEXT, 0.65f);
            text(rows[i].second, rect(area.left + nameW + gap, y, area.right, y + heights[i]), f, C_TEXT,
                 app.cfg.detailsOpen ? 1.0f : 0.75f, LEFT, true);
        }
        y += heights[i];
    }
    unclip();
    addHit(area, H_DETAILS);
}

void paint(cairo_t *cr, float W, float H) {
    if (!app.radio) return;
    app.cr = cr;
    app.hits.clear();
    app.compact = H < 680 || W < 960;

    setColor(C_BG);
    cairo_paint(cr);
    updatePicture();

    drawTopBar(W);
    float top = 116;
    float split = std::floor(W * (app.compact ? 0.555f : 0.5f));
    float y = top;
    y += drawServiceChip(16, y);
    y += drawPresets(16, split - 16, y);
    drawNowPlaying(rect(16, y, split - 16, H - 16));
    // the right-hand pane
    y = top;
    float rx = split + 16;
    setColor(C_TILE_EDGE, 0.25f);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, split + 0.5, y);
    cairo_line_to(cr, split + 0.5, H - 16);
    cairo_stroke(cr);
    std::string headText = app.cfg.detailsOpen ? "Signal details  \xE2\x96\xB4" : "Signal details  \xE2\x96\xBE";
    PangoFontDescription *hf = format(app.compact ? 17.0f : 19.0f, W_SEMI_BOLD);
    float headW = textWidth(headText, hf) + 8;
    R head = rect(rx, y, rx + headW, y + 40);
    text(headText, head, hf, C_TEXT, 0.9f, LEFT, false, true);
    addHit(head, H_DETAILS_HEAD);
    if (!app.cfg.detailsOpen)
        text("Log", rect(head.right + 24, y, W - 16, y + 40), format(app.compact ? 15.0f : 16.0f), C_DIM, 1, LEFT, false, true);
    R pane = rect(rx, y + 50, W - 16, H - 12);
    if (app.compact) {
        drawSignalLine(rect(pane.left, pane.top - 6, pane.right, pane.top + 24), 15);
        drawPane(rect(pane.left, pane.top + 32, pane.right, pane.bottom));
    } else drawPane(pane);

    drawServiceStrip(W);
    if (!app.toast.empty() && nowMs() < app.toastUntilMs) {
        PangoFontDescription *tf = format(16);
        float tw = std::min(W - 64, 900.0f);
        float th = textHeight(app.toast, tf, tw - 32) + 24;
        R box = rect((W - tw) / 2, H - th - 24, (W + tw) / 2, H - 24);
        fill(box, 0x2A2D2E, 0.97f, 12);
        stroke(box, C_TILE_EDGE, 0.5f, 12, 1);
        text(app.toast, rect(box.left + 16, box.top + 12, box.right - 16, box.bottom - 12), tf, C_TEXT, 1, LEFT, true);
    }
    app.cr = nullptr;
}

// ------------------------------------------------------------------ menus (GTK popups; the Windows app's TrackPopupMenu ones)

// Builds a popup menu whose items call one function with their command number.
struct Menu {
    GtkWidget *menu;
    std::shared_ptr<std::function<void(int)>> onCmd;
    explicit Menu(std::function<void(int)> f) : menu(gtk_menu_new()), onCmd(std::make_shared<std::function<void(int)>>(std::move(f))) {}
    static void activated(GtkMenuItem *item, gpointer) {
        auto *f = (std::shared_ptr<std::function<void(int)>> *)g_object_get_data(G_OBJECT(item), "odab-cmd-fn");
        int cmd = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "odab-cmd"));
        if (f && *f && cmd) {
            (**f)(cmd);
            redraw();
        }
    }
    // label + optional right-hand text (the Windows "\t" column)
    GtkWidget *item(const std::string &label, int cmd, bool enabled = true, int checked = -1, const std::string &right = "") {
        GtkWidget *it;
        if (checked >= 0) {
            it = gtk_check_menu_item_new();
            gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(it), TRUE);
            gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(it), checked > 0);
        } else it = gtk_menu_item_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
        GtkWidget *l = gtk_label_new(label.c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_box_pack_start(GTK_BOX(box), l, TRUE, TRUE, 0);
        if (!right.empty()) {
            GtkWidget *rl = gtk_label_new(right.c_str());
            gtk_style_context_add_class(gtk_widget_get_style_context(rl), "dim-label");
            gtk_box_pack_end(GTK_BOX(box), rl, FALSE, FALSE, 0);
        }
        gtk_container_add(GTK_CONTAINER(it), box);
        gtk_widget_set_sensitive(it, enabled);
        g_object_set_data(G_OBJECT(it), "odab-cmd", GINT_TO_POINTER(cmd));
        auto *keep = new std::shared_ptr<std::function<void(int)>>(onCmd);
        g_object_set_data_full(G_OBJECT(it), "odab-cmd-fn", keep, [](gpointer p) { delete (std::shared_ptr<std::function<void(int)>> *)p; });
        g_signal_connect(it, "activate", G_CALLBACK(activated), nullptr);
        return it;
    }
    void add(const std::string &label, int cmd, bool enabled = true, int checked = -1, const std::string &right = "") {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item(label, cmd, enabled, checked, right));
    }
    void separator() { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); }
    void submenu(const std::string &label, Menu &sub, bool enabled = true) {
        GtkWidget *it = gtk_menu_item_new_with_label(label.c_str());
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(it), sub.menu);
        gtk_widget_set_sensitive(it, enabled);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    }
    static void done(GtkMenuShell *m, gpointer) {   // after the item's handler has run
        g_idle_add([](gpointer w) -> gboolean { gtk_widget_destroy(GTK_WIDGET(w)); return G_SOURCE_REMOVE; }, m);
    }
    void prepare() {
        gtk_widget_show_all(menu);
        gtk_menu_attach_to_widget(GTK_MENU(menu), app.area, nullptr);
        g_signal_connect(menu, "deactivate", G_CALLBACK(done), nullptr);
    }
    // under rectangle r (the Windows menuPoint)
    void popupUnder(const R &r) {
        prepare();
        GdkRectangle gr{(int)r.left, (int)r.top, std::max(1, (int)(r.right - r.left)), std::max(1, (int)(r.bottom - r.top))};
        GdkEvent *ev = gtk_get_current_event();
        gtk_menu_popup_at_rect(GTK_MENU(menu), gtk_widget_get_window(app.area), &gr, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, ev);
        if (ev) gdk_event_free(ev);
    }
    void popupAtPointer() {
        prepare();
        GdkEvent *ev = gtk_get_current_event();
        gtk_menu_popup_at_pointer(GTK_MENU(menu), ev);
        if (ev) gdk_event_free(ev);
    }
};

// ------------------------------------------------------------------ actions

void showToast(const std::string &t, long long ms) {
    app.toast = t;
    app.toastUntilMs = nowMs() + ms;
}

// The first start scans Band III (no channels found yet), unless --channel named one.
bool scanFirst() {
    bool s = app.cfg.found.empty() && !app.tuneOnce;
    app.tuneOnce = false;
    return s;
}

void startUsb() {
    app.cfg.lastSource = "usb";
    app.radio->startUsb(app.cfg.device, app.cfg.channel, scanFirst(), app.cfg.gainIndex, app.cfg.agc);
    app.picKey.clear();
}

// "host", "host:port" or "[v6]:port" -> host, port (default 1234)
bool parseHostPort(std::string s, std::string &host, int &port) {
    s = trim(s);
    port = 1234;
    if (s.empty()) return false;
    if (s[0] == '[') {
        size_t e = s.find(']');
        if (e == std::string::npos) return false;
        host = s.substr(1, e - 1);
        if (e + 1 < s.size()) {
            if (s[e + 1] != ':') return false;
            port = atoi(s.c_str() + e + 2);
        }
    } else {
        size_t c = s.rfind(':');
        if (c != std::string::npos && s.find(':') == c) {
            host = s.substr(0, c);
            port = atoi(s.c_str() + c + 1);
        } else host = s;
    }
    return !host.empty() && port > 0 && port < 65536;
}

void startTcp() {
    std::string host;
    int port = 1234;
    if (!parseHostPort(app.cfg.tcpHost, host, port)) return;
    app.cfg.lastSource = "tcp";
    app.radio->startTcp(host, port, app.cfg.channel, scanFirst(), app.cfg.gainIndex, app.cfg.agc);
    app.picKey.clear();
}

void openRecording(const std::string &path) {
    app.cfg.lastFile = path;
    app.cfg.lastSource = "file";
    app.radio->openFile(path);
    app.picKey.clear();
}

std::string pickRecording() {
    std::string result;
    GtkFileChooserNative *d = gtk_file_chooser_native_new("Open an IQ recording (2.048 MS/s, u8 like rtl_sdr makes)",
                                                          GTK_WINDOW(app.win), GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileFilter *iq = gtk_file_filter_new();
    gtk_file_filter_set_name(iq, "IQ recordings");
    for (const char *p : {"*.iq", "*.u8", "*.cu8", "*.s8", "*.cs8", "*.raw", "*.bin", "*.IQ", "*.CU8"}) gtk_file_filter_add_pattern(iq, p);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), iq);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), all);
    if (!app.cfg.lastFile.empty()) {
        std::string dir = app.cfg.lastFile.substr(0, app.cfg.lastFile.find_last_of('/'));
        if (fileExists(dir)) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d), dir.c_str());
    }
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        if (char *p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d))) {
            result = p;
            g_free(p);
        }
    }
    g_object_unref(d);
    return result;
}

// Asks for the rtl_tcp server; true = connect.
bool askTcpServer() {
    GtkWidget *d = gtk_dialog_new_with_buttons("Connect to an rtl_tcp server", GTK_WINDOW(app.win),
                                               (GtkDialogFlags)(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
                                               "_Cancel", GTK_RESPONSE_CANCEL, "C_onnect", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 16);
    gtk_box_set_spacing(GTK_BOX(box), 10);
    GtkWidget *l = gtk_label_new("The computer running rtl_tcp, as host or host:port (port 1234 if left out).\n"
                                 "Start it there with:  rtl_tcp -a 0.0.0.0 -s 2048000");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(e), app.cfg.tcpHost.empty() ? "127.0.0.1:1234" : app.cfg.tcpHost.c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_entry_set_width_chars(GTK_ENTRY(e), 36);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
    gtk_widget_show_all(d);
    bool ok = false;
    while (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        std::string s = gtk_entry_get_text(GTK_ENTRY(e)), host;
        int port;
        if (parseHostPort(s, host, port)) {
            app.cfg.tcpHost = trim(s);
            ok = true;
            break;
        }
        gtk_widget_error_bell(e);
    }
    gtk_widget_destroy(d);
    return ok;
}

void connectTcp() {
    if (askTcpServer()) {
        startTcp();
        app.cfg.save();
    }
}

void tuneTo(const std::string &ch) {
    app.cfg.channel = ch;
    app.pendingSid = 0;
    app.programsOpen = false;
    if (liveRunning()) app.radio->tune(ch);
    app.picKey.clear();
}

std::vector<std::string> stepChannels() {
    std::vector<std::string> v;
    for (auto &c : app.channels)
        if (app.cfg.found.empty() || app.cfg.isFound(c.name)) v.push_back(c.name);
    return v;
}

void step(bool up) {
    if (running() && app.radio->source() == Radio::FILE) { showToast("A recording plays only what is in it."); return; }
    if (running() && app.radio->scanning()) return;
    auto list = stepChannels();
    if (list.empty()) return;
    std::string cur = shownChannel();
    auto it = std::find(list.begin(), list.end(), cur);
    int i = it == list.end() ? -1 : (int)(it - list.begin());
    int n = (int)list.size();
    std::string next = i < 0 ? list.front() : list[(i + (up ? 1 : n - 1)) % n];
    tuneTo(next);
}

void play(unsigned sid) {
    app.programsOpen = false;
    app.pendingSid = 0;
    if (running()) app.radio->play(sid);
    app.picKey.clear();
}

void toggleFavorite() {
    const DabService *s = currentService();
    if (!s) return;
    std::string ch = shownChannel();
    auto &ps = app.cfg.presets;
    for (size_t i = 0; i < ps.size(); i++)
        if (ps[i].channel == ch && ps[i].sid == s->sid) {
            ps.erase(ps.begin() + i);
            app.cfg.save();
            return;
        }
    ps.push_back(Preset{ch, s->sid, serviceName(*s), s->shortLabel});
    app.cfg.save();
}

void tunePreset(const Preset &p) {
    if (running() && p.channel == shownChannel()) {
        for (auto &s : app.snap.services)
            if (s.sid == p.sid) { play(s.sid); return; }
        app.pendingSid = p.sid;
        return;
    }
    if (!liveRunning()) {
        showToast("Start the radio with the RTL-SDR or an rtl_tcp server to tune a favorite.");
        return;
    }
    tuneTo(p.channel);
    app.pendingSid = p.sid;
}

void presetMenu(int index) {
    Menu m([index](int cmd) {
        auto &ps = app.cfg.presets;
        if (index >= (int)ps.size()) return;
        if (cmd == 1 && index > 0) std::swap(ps[index], ps[index - 1]);
        else if (cmd == 2 && index + 1 < (int)ps.size()) std::swap(ps[index], ps[index + 1]);
        else if (cmd == 3) ps.erase(ps.begin() + index);
        app.cfg.save();
    });
    m.add("Move left", 1, index > 0);
    m.add("Move right", 2, index + 1 < (int)app.cfg.presets.size());
    m.separator();
    m.add("Delete", 3);
    m.popupAtPointer();
}

void pictureMenu() {
    if (app.nowPicBytes.empty()) return;
    Menu m([](int cmd) {
        if (cmd != 1 || app.nowPicBytes.empty()) return;
        app.blocked.block(app.nowPicBytes);
        app.picKey.clear();
        updatePicture();
        showToast("Blocked. \xE2\x9A\x99 \xE2\x86\x92 Cover art \xE2\x86\x92 Clear blocked pictures brings it back.");
    });
    m.add("Block this picture", 1);
    m.popupAtPointer();
}

// Click the display: every Band III channel; the ones a scan found show their ensemble.
void channelMenu(const R &r) {
    if (running() && app.radio->source() == Radio::FILE) { showToast("A recording plays only what is in it."); return; }
    Menu m([](int cmd) {
        if (cmd >= 100 && cmd - 100 < (int)app.channels.size()) tuneTo(app.channels[cmd - 100].name);
    });
    std::string cur = shownChannel();
    const int rows = 19;   // columns of 19, like the Windows menu
    for (size_t i = 0; i < app.channels.size(); i++) {
        const dab::Channel &c = app.channels[i];
        std::string t = c.name;
        if (app.cfg.isFound(c.name)) {
            std::string l = app.cfg.foundLabel(c.name);
            t = fmt("%s   %s", c.name.c_str(), l.empty() ? "(ensemble)" : l.c_str());
        }
        GtkWidget *it = m.item(t, 100 + (int)i, true, c.name == cur ? 1 : 0, fmt("%.3f MHz", c.hz / 1e6));
        int col = (int)i / rows, row = (int)i % rows;
        gtk_menu_attach(GTK_MENU(m.menu), it, col, col + 1, row, row + 1);
    }
    m.popupUnder(r);
}

void about() {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(app.win), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
                                          "OpenDial-DAB " APP_VERSION " for Linux");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s",
        "DAB and DAB+ radio for an RTL-SDR, on this computer or through rtl_tcp.\n\n"
        "Built on welle.io's DAB decoder, with OpenDial's look. FAAD2, mpg123, librtlsdr (RTL-SDR Blog), "
        "libusb, GTK, DSEG7 font by Keshikan (SIL OFL). GPL-3.0.\n\ngithub.com/ferrellsl/OpenDial-DAB\n\n"
        "Keys: \xE2\x86\x90 \xE2\x86\x92 channels, Space pause, F favorite, D details, S scan, O open a recording, "
        "T rtl_tcp server, F11 full screen.\n\n"
        "Settings: ~/.config/opendial-dab   Slides and log: ~/.local/share/opendial-dab");
    gtk_window_set_title(GTK_WINDOW(d), "About OpenDial-DAB");
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

void scan() {
    if (!liveRunning()) { showToast("Scanning needs a receiver (the RTL-SDR or an rtl_tcp server): start the radio first."); return; }
    if (app.radio->scanning()) { app.radio->stopScan(); return; }
    app.cfg.found.clear();
    app.pendingSid = 0;
    app.radio->scan();
}

void settingsMenu(const R &r) {
    std::vector<int> steps = running() ? app.radio->gainSteps() : std::vector<int>();
    int sel = app.cfg.gainIndex >= 0 ? app.cfg.gainIndex : (int)steps.size() * 2 / 3;
    Menu m([sel](int cmd) {
        if (cmd == 1) scan();
        else if (cmd == 2) startUsb();
        else if (cmd == 3) {
            std::string f = pickRecording();
            if (!f.empty()) openRecording(f);
        } else if (cmd == 4) connectTcp();
        else if (cmd == 5) about();
        else if (cmd == 200) {
            app.cfg.agc = !app.cfg.agc;
            app.radio->setGain(sel, app.cfg.agc);
        } else if (cmd >= 300 && cmd < 400) {
            app.cfg.agc = false;
            app.cfg.gainIndex = cmd - 300;
            app.radio->setGain(app.cfg.gainIndex, false);
        } else if (cmd >= 400 && cmd < 500) {
            app.cfg.device = cmd - 400;
            startUsb();
        } else if (cmd >= 600 && cmd < 640) {
            static const int MBS[] = {20, 50, 100, 250, 500}, DAYS[] = {7, 30, 90, 365};
            if (cmd == 600) app.cfg.coverArt = !app.cfg.coverArt;
            else if (cmd >= 610 && cmd < 615) app.cfg.coverArtMb = MBS[cmd - 610];
            else if (cmd >= 620 && cmd < 624) app.cfg.coverArtDays = DAYS[cmd - 620];
            else if (cmd == 630) { coverart::clear(); showToast("Cover art cache cleared."); }
            else if (cmd == 631) { app.blocked.clear(); showToast("Blocked pictures cleared."); }
            coverart::configure(app.cfg.coverArt, app.cfg.coverArtMb, app.cfg.coverArtDays);
            if (cmd >= 610 && cmd < 624) coverart::trimSoon();
            app.picKey.clear();
            updatePicture();
        }
        app.cfg.save();
    });
    m.add(app.radio->scanning() ? "Stop the scan" : "Scan Band III", 1, liveRunning());
    m.add("Use the USB RTL-SDR", 2);
    m.add("Connect to an rtl_tcp server\xE2\x80\xA6", 4);
    m.add("Open an IQ recording\xE2\x80\xA6", 3);
    // gain: Auto (the tuner's AGC) and every step the tuner has
    Menu g(*m.onCmd);
    g.onCmd = m.onCmd;
    g.add("Auto (the tuner's AGC)", 200, true, app.cfg.agc ? 1 : 0);
    g.separator();
    for (size_t i = 0; i < steps.size(); i++)
        g.add(fmt("%.1f dB", steps[i] / 10.0), 300 + (int)i, true, !app.cfg.agc && (int)i == sel ? 1 : 0);
    m.submenu("Gain", g, !steps.empty());
    // receiver: which RTL-SDR
    Menu d(*m.onCmd);
    d.onCmd = m.onCmd;
    int n = (int)rtlsdr_get_device_count();
    for (int i = 0; i < n; i++) d.add(fmt("%d: %s", i, rtlsdr_get_device_name(i)), 400 + i, true, i == app.cfg.device ? 1 : 0);
    if (n == 0) d.add("No RTL-SDR found", 0, false);
    m.submenu("Receiver", d);
    // cover art online
    static const int MBS[] = {20, 50, 100, 250, 500}, DAYS[] = {7, 30, 90, 365};
    Menu c(*m.onCmd);
    c.onCmd = m.onCmd;
    c.add("Look up missing cover art online", 600, true, app.cfg.coverArt ? 1 : 0);
    c.separator();
    Menu cm(*m.onCmd);
    cm.onCmd = m.onCmd;
    for (int i = 0; i < 5; i++) cm.add(fmt("%d MB", MBS[i]), 610 + i, true, app.cfg.coverArtMb == MBS[i] ? 1 : 0);
    c.submenu("Cache size limit", cm);
    Menu cd(*m.onCmd);
    cd.onCmd = m.onCmd;
    for (int i = 0; i < 4; i++)
        cd.add(DAYS[i] == 365 ? std::string("1 year") : fmt("%d days", DAYS[i]), 620 + i, true, app.cfg.coverArtDays == DAYS[i] ? 1 : 0);
    c.submenu("Keep covers for", cd);
    auto use = coverart::usage();
    c.add(fmt("Clear cover art cache now (%d, %.1f MB)", use.second, use.first / 1048576.0), 630);
    c.add(fmt("Clear blocked pictures (%d)", app.blocked.count()), 631, app.blocked.count() > 0);
    c.separator();
    c.add("Online: only artist and title go to iTunes / MusicBrainz", 0, false);
    c.add("Right-click a picture to block it", 0, false);
    m.submenu("Cover art", c);
    m.separator();
    m.add("About OpenDial-DAB", 5);
    m.popupUnder(rect(r.left - 160, r.top, r.right, r.bottom));
}

// Start radio: what was used last - the rtl_tcp server, else the dongle (or, with no dongle
// plugged in, the last recording).
void startDefault() {
    if (app.cfg.lastSource == "tcp" && !app.cfg.tcpHost.empty()) startTcp();
    else if (rtlsdr_get_device_count() == 0 && !app.cfg.lastFile.empty() && fileExists(app.cfg.lastFile)) openRecording(app.cfg.lastFile);
    else startUsb();
}

void setVolumeFromX(float x, const R &r) {
    float v = (x - (r.left + 8)) / (r.right - r.left - 16);
    int pct = (int)std::lround(std::min(std::max(v, 0.0f), 1.0f) * 100);
    if (app.radio) app.radio->setVolume(pct);
    app.cfg.volume = pct;
}

void toggleWindowFull() {
    if (app.winFull) gtk_window_unfullscreen(GTK_WINDOW(app.win));
    else gtk_window_fullscreen(GTK_WINDOW(app.win));
}

const Hit *hitAt(float x, float y) {
    for (auto it = app.hits.rbegin(); it != app.hits.rend(); ++it)
        if (inside(it->r, x, y)) return &*it;
    return nullptr;
}

void click(const Hit &h, float x) {
    switch (h.id) {
    case H_TUNE_DOWN: step(false); break;
    case H_TUNE_UP: step(true); break;
    case H_VFD: channelMenu(h.r); break;
    case H_PAUSE: if (running()) app.radio->setPaused(!app.radio->paused()); break;
    case H_POWER:
    case H_START:
        if (running() || app.radio->opening()) app.radio->stop();
        else startDefault();
        app.picKey.clear();
        break;
    case H_SETTINGS: settingsMenu(h.r); break;
    case H_VOLUME: setVolumeFromX(x, h.r); break;
    case H_CHIP:
        app.programsOpen = !app.programsOpen;
        app.programsCloseMs = nowMs() + 6000;
        g_stripScroll = 0;
        break;
    case H_STRIP: app.programsCloseMs = nowMs() + 6000; break;
    case H_STRIP_LEFT:
    case H_STRIP_RIGHT:
        g_stripScroll += h.id == H_STRIP_LEFT ? -g_stripPage : g_stripPage;   // clamped when drawn
        app.programsCloseMs = nowMs() + 6000;
        break;
    case H_SERVICE: play((unsigned)h.arg); break;
    case H_PRESET: if (h.arg < (int)app.cfg.presets.size()) tunePreset(app.cfg.presets[h.arg]); break;
    case H_STAR: toggleFavorite(); break;
    case H_SIGNAL:
    case H_DETAILS_HEAD:
        app.cfg.detailsOpen = !app.cfg.detailsOpen;
        app.detailsScroll = 0;
        break;
    default: break;
    }
    redraw();
}

// Five times a second: the radio's timer, what the screen shows, a scan's results.
gboolean onTick(gpointer) {
    if (!app.radio) return G_SOURCE_CONTINUE;
    app.radio->tick();
    {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> l(g_coverLogM);
            lines.swap(g_coverLog);
        }
        for (auto &line : lines) app.radio->addLog(line);
    }
    app.snap = app.radio->snapshot();
    app.log = app.radio->log();
    bool ended = false;
    auto found = app.radio->takeScanFound(ended);
    for (auto &f : found) {
        if (!app.cfg.isFound(f.first)) app.cfg.found.push_back(f);
    }
    auto byHz = [](const std::pair<std::string, std::string> &a, const std::pair<std::string, std::string> &b) {
        return channelHz(a.first) < channelHz(b.first);
    };
    if (!found.empty() || ended) {   // keep Band III order
        std::sort(app.cfg.found.begin(), app.cfg.found.end(), byHz);
        app.cfg.save();
    }
    if (ended && liveRunning()) {   // (a receiver that never opened scanned nothing: its message says why)
        if (app.cfg.found.empty()) showToast("No ensembles found. Check the antenna and the gain (\xE2\x9A\x99), then scan again.", 9000);
        else {
            showToast(fmt("Found %d ensemble(s).", (int)app.cfg.found.size()));
            std::string ch = app.cfg.isFound(app.cfg.channel) ? app.cfg.channel : app.cfg.found.front().first;
            tuneTo(ch);
        }
    }
    if (running() && app.radio->source() == Radio::TCP && app.snap.inputEnded && !app.radio->scanning()) {
        // the server went away (or the network): off, with the Start radio button to reconnect
        app.radio->stop();
        app.radio->setMessage("The rtl_tcp server closed the connection. Click Start radio to connect again.");
        app.snap = app.radio->snapshot();
    }
    if (running()) {
        // the ensemble's name for the channel list
        std::string ch = app.radio->channel();
        if (app.radio->live() && !app.snap.ensemble.empty() && !ch.empty() && app.cfg.foundLabel(ch) != app.snap.ensemble) {
            bool had = false;
            for (auto &f : app.cfg.found) if (f.first == ch) { f.second = app.snap.ensemble; had = true; }
            if (!had) app.cfg.found.push_back({ch, app.snap.ensemble});
            std::sort(app.cfg.found.begin(), app.cfg.found.end(), byHz);
        }
        // a favorite waiting for its service; the test hook's autoplay (DAB+ first)
        if (app.pendingSid)
            for (auto &s : app.snap.services)
                if (s.sid == app.pendingSid && !s.label.empty()) { play(s.sid); break; }
        if (app.autoplay && app.radio->playingSid() == 0 && !app.snap.services.empty()) {
            bool labels = true;
            for (auto &s : app.snap.services) if (s.label.empty()) labels = false;
            if (labels) {
                const DabService *pick = nullptr;
                for (auto &s : app.snap.services) if (s.kind == "DAB+") { pick = &s; break; }
                if (!pick) for (auto &s : app.snap.services) if (s.audio()) { pick = &s; break; }
                if (pick) { app.autoplay = false; play(pick->sid); }
            }
        }
    }
    if (app.programsOpen && nowMs() > app.programsCloseMs) app.programsOpen = false;
    static long long startMs = nowMs();
    if (!app.snapPath.empty() && nowMs() - startMs > app.snapSeconds * 1000LL) {
        int w = app.snapW > 0 ? app.snapW : gtk_widget_get_allocated_width(app.area);
        int h = app.snapH > 0 ? app.snapH : gtk_widget_get_allocated_height(app.area);
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
        cairo_t *cr = cairo_create(s);
        paint(cr, (float)w, (float)h);
        cairo_destroy(cr);
        cairo_surface_write_to_png(s, app.snapPath.c_str());
        cairo_surface_destroy(s);
        printf("snapshot %s (%dx%d)\n", app.snapPath.c_str(), w, h);
        app.snapPath.clear();
        gtk_window_close(GTK_WINDOW(app.win));
        return G_SOURCE_REMOVE;
    }
    if (nowMs() - app.lastSaveMs > 30000) {
        app.lastSaveMs = nowMs();
        app.cfg.save();
    }
    redraw();
    return G_SOURCE_CONTINUE;
}

// ------------------------------------------------------------------ GTK events

gboolean onDraw(GtkWidget *w, cairo_t *cr, gpointer) {
    paint(cr, (float)gtk_widget_get_allocated_width(w), (float)gtk_widget_get_allocated_height(w));
    return TRUE;
}

void setHand(bool hand) {
    if (hand == app.handCursor) return;
    app.handCursor = hand;
    GdkWindow *gw = gtk_widget_get_window(app.area);
    if (!gw) return;
    GdkCursor *c = hand ? gdk_cursor_new_from_name(gdk_window_get_display(gw), "pointer") : nullptr;
    gdk_window_set_cursor(gw, c);
    if (c) g_object_unref(c);
}

gboolean onPress(GtkWidget *, GdkEventButton *e, gpointer) {
    gtk_widget_grab_focus(app.area);
    float x = (float)e->x, y = (float)e->y;
    const Hit *h = hitAt(x, y);
    if (e->button == 1 && e->type == GDK_2BUTTON_PRESS) {   // a fast second click steps again
        if (h && (h->id == H_TUNE_DOWN || h->id == H_TUNE_UP)) {
            Hit copy = *h;
            click(copy, 0);
        }
        return TRUE;
    }
    if (e->type != GDK_BUTTON_PRESS) return TRUE;
    if (e->button == 3) {
        if (h && h->id == H_PRESET) presetMenu(h->arg);
        else if (h && h->id == H_NOW_IMAGE) pictureMenu();
        redraw();
        return TRUE;
    }
    if (e->button != 1) return TRUE;
    if (app.programsOpen && !(h && (h->id == H_SERVICE || h->id == H_STRIP || h->id == H_CHIP ||
                                    h->id == H_STRIP_LEFT || h->id == H_STRIP_RIGHT))) {
        app.programsOpen = false;
        app.pressed = Hit{{0, 0, 0, 0}, H_NONE, 0};
        redraw();
        return TRUE;
    }
    app.pressed = h ? *h : Hit{{0, 0, 0, 0}, H_NONE, 0};
    if (h && h->id == H_VOLUME) {
        app.dragging = true;
        click(*h, x);
    }
    return TRUE;
}

gboolean onRelease(GtkWidget *, GdkEventButton *e, gpointer) {
    if (e->button != 1) return TRUE;
    float x = (float)e->x, y = (float)e->y;
    if (app.dragging) {
        app.dragging = false;
        app.pressed.id = H_NONE;
        return TRUE;
    }
    const Hit *h = hitAt(x, y);
    if (h && h->id == app.pressed.id && h->arg == app.pressed.arg && h->id != H_NONE) {
        Hit copy = *h;
        app.pressed.id = H_NONE;
        click(copy, x);
    }
    app.pressed.id = H_NONE;
    return TRUE;
}

gboolean onMotion(GtkWidget *, GdkEventMotion *e, gpointer) {
    if (app.dragging) {
        setVolumeFromX((float)e->x, app.pressed.r);
        redraw();
        return TRUE;
    }
    const Hit *h = hitAt((float)e->x, (float)e->y);
    setHand(h && h->id != H_DETAILS && h->id != H_STRIP && h->id != H_NOW_IMAGE);
    return TRUE;
}

gboolean onScroll(GtkWidget *, GdkEventScroll *e, gpointer) {
    float x = (float)e->x, y = (float)e->y;
    double dy = 0;
    if (e->direction == GDK_SCROLL_UP) dy = -1;
    else if (e->direction == GDK_SCROLL_DOWN) dy = 1;
    else if (e->direction == GDK_SCROLL_SMOOTH) gdk_event_get_scroll_deltas((GdkEvent *)e, nullptr, &dy);
    if (dy == 0) return TRUE;
    int delta = (int)std::lround(-dy * 120);   // Windows wheel units (+120 = one notch away from you)
    if (delta == 0) delta = dy < 0 ? 1 : -1;
    const Hit *h = hitAt(x, y);
    if (h && (h->id == H_VFD || h->id == H_TUNE_DOWN || h->id == H_TUNE_UP)) {
        static double acc = 0;              // touchpads: one step per notch's worth of scrolling
        acc += -dy;
        if (std::fabs(acc) >= 1) { step(acc > 0); acc = 0; }
    } else if (h && (h->id == H_STRIP || h->id == H_SERVICE || h->id == H_STRIP_LEFT || h->id == H_STRIP_RIGHT)) {
        g_stripScroll -= delta / 2.0f;
        app.programsCloseMs = nowMs() + 6000;
    } else if (h && h->id == H_VOLUME) {
        int v = std::min(100, std::max(0, app.cfg.volume + (delta > 0 ? 5 : -5)));
        app.cfg.volume = v;
        if (app.radio) app.radio->setVolume(v);
    } else if (inside(app.detailsArea, x, y))
        app.detailsScroll = std::min(std::max(app.detailsScroll - delta / 2.0f, 0.0f), app.detailsMaxScroll);
    redraw();
    return TRUE;
}

gboolean onKey(GtkWidget *, GdkEventKey *e, gpointer) {
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) {
        if ((e->state & GDK_CONTROL_MASK) && (e->keyval == GDK_KEY_q || e->keyval == GDK_KEY_Q)) {
            gtk_window_close(GTK_WINDOW(app.win));
            return TRUE;
        }
        return FALSE;
    }
    switch (e->keyval) {
    case GDK_KEY_Left: case GDK_KEY_Down: step(false); break;
    case GDK_KEY_Right: case GDK_KEY_Up: step(true); break;
    case GDK_KEY_space: if (running()) app.radio->setPaused(!app.radio->paused()); break;
    case GDK_KEY_Escape:
        if (app.programsOpen) app.programsOpen = false;
        else if (app.winFull) toggleWindowFull();
        break;
    case GDK_KEY_F11: toggleWindowFull(); break;
    case GDK_KEY_d: case GDK_KEY_D: app.cfg.detailsOpen = !app.cfg.detailsOpen; break;
    case GDK_KEY_f: case GDK_KEY_F: toggleFavorite(); break;
    case GDK_KEY_s: case GDK_KEY_S: scan(); break;
    case GDK_KEY_t: case GDK_KEY_T: connectTcp(); break;
    case GDK_KEY_o: case GDK_KEY_O: {
        std::string f = pickRecording();
        if (!f.empty()) openRecording(f);
        break;
    }
    default: return FALSE;
    }
    redraw();
    return TRUE;
}

gboolean onWindowState(GtkWidget *, GdkEventWindowState *e, gpointer) {
    app.winFull = (e->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
    app.winMaxed = (e->new_window_state & GDK_WINDOW_STATE_MAXIMIZED) != 0;
    return FALSE;
}

void saveWindow() {
    if (!app.winFull && !app.winMaxed) {
        int w = 0, h = 0;
        gtk_window_get_size(GTK_WINDOW(app.win), &w, &h);
        if (w > 0 && h > 0) {
            app.cfg.winW = w;
            app.cfg.winH = h;
        }
    }
    app.cfg.winMax = app.winMaxed;
}

gboolean onDelete(GtkWidget *, GdkEvent *, gpointer) {
    saveWindow();
    app.cfg.save();
    return FALSE;   // let GTK destroy the window; the app quits after it
}

// drop a recording on the window
void onDrop(GtkWidget *, GdkDragContext *ctx, int, int, GtkSelectionData *data, guint, guint time, gpointer) {
    gchar **uris = gtk_selection_data_get_uris(data);
    bool ok = false;
    if (uris && uris[0]) {
        if (gchar *path = g_filename_from_uri(uris[0], nullptr, nullptr)) {
            openRecording(path);
            g_free(path);
            ok = true;
        }
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, ok, FALSE, time);
    redraw();
}

void setIcon(GtkWindow *w) {
    gtk_window_set_icon_name(w, "opendial-dab");
    std::string png = dataDir() + "/icons/opendial-dab.png";   // the tarball (no icon theme install)
    if (fileExists(png)) gtk_window_set_icon_from_file(w, png.c_str(), nullptr);
}

void onActivate(GtkApplication *gapp, gpointer) {
    if (app.win) {                    // a second start: one dongle, one radio
        gtk_window_present(GTK_WINDOW(app.win));
        return;
    }
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, nullptr);
    loadFonts();
    app.cfg.load();
    setupCoverArt();
    app.channels = dab::bandIII();

    app.win = gtk_application_window_new(gapp);
    gtk_window_set_title(GTK_WINDOW(app.win), "OpenDial-DAB");
    setIcon(GTK_WINDOW(app.win));
    gtk_window_set_default_size(GTK_WINDOW(app.win), std::max(820, app.cfg.winW), std::max(480, app.cfg.winH));
    if (app.cfg.winMax) gtk_window_maximize(GTK_WINDOW(app.win));

    app.area = gtk_drawing_area_new();
    gtk_widget_set_size_request(app.area, 820, 480);
    gtk_widget_set_can_focus(app.area, TRUE);
    gtk_widget_add_events(app.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                    GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    g_signal_connect(app.area, "draw", G_CALLBACK(onDraw), nullptr);
    g_signal_connect(app.area, "button-press-event", G_CALLBACK(onPress), nullptr);
    g_signal_connect(app.area, "button-release-event", G_CALLBACK(onRelease), nullptr);
    g_signal_connect(app.area, "motion-notify-event", G_CALLBACK(onMotion), nullptr);
    g_signal_connect(app.area, "scroll-event", G_CALLBACK(onScroll), nullptr);
    g_signal_connect(app.area, "key-press-event", G_CALLBACK(onKey), nullptr);
    gtk_drag_dest_set(app.area, GTK_DEST_DEFAULT_ALL, nullptr, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(app.area);
    g_signal_connect(app.area, "drag-data-received", G_CALLBACK(onDrop), nullptr);
    gtk_container_add(GTK_CONTAINER(app.win), app.area);
    g_signal_connect(app.win, "window-state-event", G_CALLBACK(onWindowState), nullptr);
    g_signal_connect(app.win, "delete-event", G_CALLBACK(onDelete), nullptr);

    app.radio.reset(new Radio());
    app.radio->setVolume(app.cfg.volume);
    gtk_widget_show_all(app.win);
    gtk_widget_grab_focus(app.area);
    g_timeout_add(200, onTick, nullptr);

    if (!app.argChannel.empty()) {
        app.cfg.channel = upper(app.argChannel);
        app.tuneOnce = true;
    }
    if (!app.argFile.empty()) openRecording(app.argFile);
    else if (!app.argTcp.empty()) {
        app.cfg.tcpHost = app.argTcp;
        startTcp();
    } else if (rtlsdr_get_device_count() > 0) startUsb();   // like the Android app with the dongle plugged in
    else if (app.cfg.lastSource == "tcp" && !app.cfg.tcpHost.empty()) startTcp();
}

void usage() {
    printf("usage: opendial-dab [recording.iq] [--iqfile PATH] [--rtltcp HOST[:PORT]] [--channel 12B] [--autoplay]\n"
           "  A recording is raw I/Q at 2.048 MS/s (u8 as rtl_sdr makes; \".s8\" in the name = s8).\n"
           "  --rtltcp connects to an rtl_tcp server; --channel tunes that Band III channel first.\n"
           "  For the command-line decoder see opendial-dab-cli.\n");
}

}  // namespace

int main(int argc, char **argv) {
    // Command line: a recording to play ("opendial-dab 12B.iq", or --iqfile <path>), an rtl_tcp
    // server, and the test hook --autoplay (plays the first DAB+ service once the labels are in).
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--autoplay") app.autoplay = true;
        else if (a == "--iqfile" && i + 1 < argc) app.argFile = argv[++i];
        else if (a == "--logfile" && i + 1 < argc) Radio::setLogFile(argv[++i]);
        else if (a == "--rtltcp" && i + 1 < argc) app.argTcp = argv[++i];
        else if (a == "--channel" && i + 1 < argc) app.argChannel = argv[++i];
        else if (a == "--snapshot" && i + 2 < argc) {
            app.snapPath = argv[++i];
            app.snapSeconds = atoi(argv[++i]);
        } else if (a == "--snapshot-size" && i + 1 < argc) sscanf(argv[++i], "%dx%d", &app.snapW, &app.snapH);
        else if (a == "--version") { printf("OpenDial-DAB %s\n", APP_VERSION); return 0; }
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (!a.empty() && a[0] != '-') app.argFile = a;
    }
    if (!app.argFile.empty() && app.argFile[0] != '/') {   // relative to where it was started
        if (char *abs = realpath(app.argFile.c_str(), nullptr)) {
            app.argFile = abs;
            free(abs);
        }
    }
    hidef_log_open((stateDir() + "/opendial-dab.log").c_str());
    g_set_prgname("opendial-dab");
    g_set_application_name("OpenDial-DAB");
    app.gapp = gtk_application_new(APP_ID, G_APPLICATION_FLAGS_NONE);
    g_signal_connect(app.gapp, "activate", G_CALLBACK(onActivate), nullptr);
    char *args[] = {argv[0], nullptr};
    int status = g_application_run(G_APPLICATION(app.gapp), 1, args);
    coverart::shutdown();
    if (app.radio) app.radio->stop();
    app.radio.reset();
    app.nowPic.reset();
    for (auto &kv : app.presetPics) kv.second.reset();
    for (auto &kv : app.fonts) pango_font_description_free(kv.second);
    g_object_unref(app.gapp);
    return status;
}
