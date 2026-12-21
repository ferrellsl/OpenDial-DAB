// OpenDial-DAB for Windows: the window. Win32 + Direct2D/DirectWrite, OpenDial for Windows'
// window with DAB in it, like the Android app: the VFD with the Band III channel, the service
// chip, favorites, the slideshow, the service name, programme type and DLS text, and a
// right-hand pane with the signal details (or the log). HD Radio's HD1-HD8, analog blend, RDS,
// maps and recording are left out: DAB has no such things (or not yet).
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <objbase.h>
#include <d2d1.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <dwrite_3.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../res/resource.h"
#include "coverart.hpp"
#include "dabsong.hpp"
#include "imaging.hpp"
#include "radio.hpp"
#include "rtl-sdr.h"
#include "store.hpp"
#include "util.hpp"

extern "C" void hidef_log_open(const char *path);

#define APP_VERSION "0.5.2"

namespace {

// ------------------------------------------------------------------ colors (Android colors.xml)

D2D1_COLOR_F rgb(uint32_t c, float a = 1.0f) {
    return D2D1::ColorF(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, a);
}
const uint32_t C_BG = 0x000000, C_TEXT = 0xECECEC, C_DIM = 0x9AA0A6, C_SURFACE = 0x121414;
const uint32_t C_VFD_ON = 0x4DF5D2, C_VFD_PANEL = 0x070D0C, C_VFD_EDGE = 0x1C2826;
const uint32_t C_BUTTON = 0xBB86FC, C_BUTTON_TEXT = 0x000000;
const uint32_t C_GOOD = 0x3DDC84, C_HOLDING = 0xFFB300, C_LOST = 0xFF5252, C_OFF = 0x808080;
const uint32_t C_STAR = 0xFFC107, C_TILE_EDGE = 0x808080;

// ------------------------------------------------------------------ hit areas

enum HitId {
    H_NONE, H_TUNE_DOWN, H_TUNE_UP, H_VFD, H_PAUSE, H_POWER, H_SETTINGS, H_VOLUME, H_SERVICE, H_PRESET,
    H_STAR, H_SIGNAL, H_DETAILS_HEAD, H_START, H_DETAILS, H_CHIP, H_STRIP, H_NOW_IMAGE,
    H_STRIP_LEFT, H_STRIP_RIGHT
};
struct Hit {
    D2D1_RECT_F r;
    HitId id;
    int arg;
};
bool inside(const D2D1_RECT_F &r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

struct Pic {
    std::string key;
    ID2D1Bitmap *bmp = nullptr;
    float w = 0, h = 0;
    void reset() {
        if (bmp) bmp->Release();
        bmp = nullptr;
        key.clear();
        w = h = 0;
    }
};

// ------------------------------------------------------------------ the app

struct App {
    HWND hwnd = nullptr;
    float dpi = 96;
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    IDWriteFontCollection *vfdFonts = nullptr;
    std::wstring vfdFamily = L"Consolas";
    ID2D1HwndRenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    std::map<std::wstring, IDWriteTextFormat *> formats;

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
    D2D1_RECT_F chip{};
    float detailsScroll = 0, detailsMaxScroll = 0;
    D2D1_RECT_F detailsArea{};
    bool winFull = false;
    std::string toast;
    long long toastUntilMs = 0;
    WINDOWPLACEMENT prevPlacement{sizeof(WINDOWPLACEMENT)};
    long long lastSaveMs = 0;
};
App app;

// ------------------------------------------------------------------ Direct2D helpers (from OpenDial)

IDWriteTextFormat *format(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, bool vfd = false) {
    std::wstring key = std::to_wstring((int)(size * 10)) + L"/" + std::to_wstring((int)weight) + (vfd ? L"/v" : L"");
    auto it = app.formats.find(key);
    if (it != app.formats.end()) return it->second;
    IDWriteTextFormat *f = nullptr;
    app.dw->CreateTextFormat(vfd ? app.vfdFamily.c_str() : L"Segoe UI", vfd ? app.vfdFonts : nullptr, weight,
                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f);
    app.formats[key] = f;
    return f;
}

void setColor(uint32_t c, float a = 1.0f) { app.brush->SetColor(rgb(c, a)); }

void fill(const D2D1_RECT_F &r, uint32_t c, float a = 1.0f, float radius = 0) {
    setColor(c, a);
    if (radius > 0) app.rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), app.brush);
    else app.rt->FillRectangle(r, app.brush);
}
void stroke(const D2D1_RECT_F &r, uint32_t c, float a, float radius, float width) {
    setColor(c, a);
    app.rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), app.brush, width);
}

enum Align { LEFT, CENTER, RIGHT };

IDWriteTextLayout *layout(const std::string &text, IDWriteTextFormat *f, float w, float h, Align align, bool wrap) {
    std::wstring t = widen(text);
    IDWriteTextLayout *l = nullptr;
    app.dw->CreateTextLayout(t.c_str(), (UINT32)t.size(), f, std::max(w, 1.0f), std::max(h, 1.0f), &l);
    if (!l) return nullptr;
    l->SetTextAlignment(align == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : align == RIGHT ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                                                      : DWRITE_TEXT_ALIGNMENT_LEADING);
    l->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        IDWriteInlineObject *dots = nullptr;
        app.dw->CreateEllipsisTrimmingSign(f, &dots);
        l->SetTrimming(&trim, dots);
        if (dots) dots->Release();
    }
    return l;
}

float text(const std::string &s, const D2D1_RECT_F &r, IDWriteTextFormat *f, uint32_t c, float a = 1.0f,
           Align align = LEFT, bool wrap = false, bool vcenter = false) {
    if (s.empty()) return 0;
    IDWriteTextLayout *l = layout(s, f, r.right - r.left, r.bottom - r.top, align, wrap);
    if (!l) return 0;
    if (vcenter) l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    setColor(c, a);
    app.rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), l, app.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    l->Release();
    return m.height;
}
float textHeight(const std::string &s, IDWriteTextFormat *f, float w) {
    IDWriteTextLayout *l = layout(s.empty() ? " " : s, f, w, 10000, LEFT, true);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.height;
}
float textWidth(const std::string &s, IDWriteTextFormat *f) {
    IDWriteTextLayout *l = layout(s, f, 10000, 1000, LEFT, false);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}

void addHit(const D2D1_RECT_F &r, HitId id, int arg = 0) { app.hits.push_back(Hit{r, id, arg}); }

void button(const D2D1_RECT_F &r, const std::string &label, HitId id, int arg = 0, float size = 20,
            uint32_t bg = C_BUTTON, uint32_t fg = C_BUTTON_TEXT, float bgAlpha = 1.0f) {
    fill(r, bg, bgAlpha, 12);
    text(label, r, format(size, DWRITE_FONT_WEIGHT_SEMI_BOLD), fg, 1.0f, CENTER, false, true);
    addHit(r, id, arg);
}

bool makePic(Pic &p, const std::string &bytes, const std::string &key) {
    p.reset();
    p.key = key;
    Image im;
    if (bytes.empty() || !app.rt || !img::decode(bytes, im)) return false;
    if (im.w > 1200 || im.h > 1200) {
        float s = 1200.0f / std::max(im.w, im.h);
        im = img::scale(im, std::max(1, (int)(im.w * s)), std::max(1, (int)(im.h * s)));
    }
    std::vector<uint32_t> pm(im.px.size());
    for (size_t i = 0; i < im.px.size(); i++) {
        uint32_t v = im.px[i], a = v >> 24;
        if (a == 255) pm[i] = v;
        else pm[i] = a << 24 | ((((v >> 16) & 255) * a / 255) << 16) | ((((v >> 8) & 255) * a / 255) << 8) | ((v & 255) * a / 255);
    }
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(app.rt->CreateBitmap(D2D1::SizeU(im.w, im.h), pm.data(), im.w * 4, props, &p.bmp))) return false;
    p.w = (float)im.w;
    p.h = (float)im.h;
    return true;
}

D2D1_RECT_F drawFit(const Pic &p, const D2D1_RECT_F &r) {
    if (!p.bmp || p.w <= 0 || p.h <= 0) return D2D1::RectF(0, 0, 0, 0);
    float rw = r.right - r.left, rh = r.bottom - r.top;
    float s = std::min(rw / p.w, rh / p.h);
    float w = p.w * s, h = p.h * s;
    D2D1_RECT_F d = D2D1::RectF(r.left + (rw - w) / 2, r.top + (rh - h) / 2, r.left + (rw - w) / 2 + w, r.top + (rh - h) / 2 + h);
    app.rt->DrawBitmap(p.bmp, d, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    return d;
}

void discardDevice() {
    app.nowPic.reset();
    for (auto &kv : app.presetPics) kv.second.reset();
    app.presetPics.clear();
    app.picKey.clear();
    if (app.brush) app.brush->Release();
    app.brush = nullptr;
    if (app.rt) app.rt->Release();
    app.rt = nullptr;
}

bool ensureDevice() {
    if (app.rt) return true;
    RECT rc;
    GetClientRect(app.hwnd, &rc);
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = props.dpiY = app.dpi;
    if (FAILED(app.d2d->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(app.hwnd, D2D1::SizeU(rc.right, rc.bottom)), &app.rt)))
        return false;
    app.rt->CreateSolidColorBrush(rgb(C_TEXT), &app.brush);
    app.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

// The DSEG7 font (the VFD digits) from data\fonts, without installing it.
void loadVfdFont() {
    IDWriteFactory5 *f5 = nullptr;
    if (FAILED(app.dw->QueryInterface(__uuidof(IDWriteFactory5), (void **)&f5))) return;
    IDWriteFontSetBuilder1 *builder = nullptr;
    IDWriteFontFile *file = nullptr;
    IDWriteFontSet *set = nullptr;
    IDWriteFontCollection1 *coll = nullptr;
    std::wstring path = dataDir() + L"\\fonts\\DSEG7Classic-Bold.ttf";
    if (SUCCEEDED(f5->CreateFontSetBuilder(&builder)) && SUCCEEDED(f5->CreateFontFileReference(path.c_str(), nullptr, &file)) &&
        SUCCEEDED(builder->AddFontFile(file)) && SUCCEEDED(builder->CreateFontSet(&set)) &&
        SUCCEEDED(f5->CreateFontCollectionFromFontSet(set, &coll))) {
        IDWriteFontFamily1 *fam = nullptr;
        IDWriteLocalizedStrings *names = nullptr;
        wchar_t name[100] = L"";
        if (coll->GetFontFamilyCount() > 0 && SUCCEEDED(coll->GetFontFamily(0, &fam)) &&
            SUCCEEDED(fam->GetFamilyNames(&names)) && SUCCEEDED(names->GetString(0, name, 100))) {
            app.vfdFamily = name;
            app.vfdFonts = coll;
            coll = nullptr;
        }
        if (names) names->Release();
        if (fam) fam->Release();
    }
    if (coll) coll->Release();
    if (set) set->Release();
    if (file) file->Release();
    if (builder) builder->Release();
    f5->Release();
}

// ------------------------------------------------------------------ what's on the air

bool running() { return app.radio && app.radio->on(); }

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
    coverart::setCacheDir(narrow(localDir() + L"\\cover_art"));
    coverart::setLogger(coverLog);
    coverart::setAppVersion(APP_VERSION);
    coverart::configure(app.cfg.coverArt, app.cfg.coverArtMb, app.cfg.coverArtDays);
    app.blocked.load(narrow(roamingDir() + L"\\blocked_pictures.txt"));
}
void pictureMenu(POINT screen) {
    if (app.nowPicBytes.empty()) return;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Block this picture");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, app.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd == 1) {
        app.blocked.block(app.nowPicBytes);
        app.picKey.clear();
        updatePicture();
        showToast("Blocked. \u2699 \u2192 Cover art \u2192 Clear blocked pictures brings it back.");
    }
}

bool isFavorite() {
    const DabService *s = currentService();
    if (!s) return false;
    for (const Preset &p : app.cfg.presets) if (p.channel == shownChannel() && p.sid == s->sid) return true;
    return false;
}

// ------------------------------------------------------------------ painting

void drawVfd(const D2D1_RECT_F &r) {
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
    D2D1_RECT_F digits = D2D1::RectF(r.left + 12, r.top, r.right - unitW - 8, r.bottom);
    IDWriteTextFormat *vf = format(h * 0.56f, DWRITE_FONT_WEIGHT_BOLD, true);
    text(ghost, digits, vf, C_VFD_ON, 0.12f, RIGHT, false, true);
    for (float dx : {-1.5f, 1.5f}) text(shown, D2D1::RectF(digits.left + dx, digits.top, digits.right + dx, digits.bottom), vf, C_VFD_ON, 0.25f, RIGHT, false, true);
    text(shown, digits, vf, C_VFD_ON, 1.0f, RIGHT, false, true);
    // the channel ("12B", lit while synced) where OpenDial has its "HD" lamp, and the unit
    bool lit = running() && app.snap.sync;
    std::string label = hz ? ch : (app.radio && app.radio->source() == Radio::FILE ? "IQ" : "--");
    D2D1_RECT_F side = D2D1::RectF(r.right - unitW - 4, r.top + h * 0.14f, r.right - 8, r.top + h * 0.5f);
    text(label, side, format(h * 0.24f, DWRITE_FONT_WEIGHT_BOLD), C_VFD_ON, lit ? 1.0f : 0.15f, LEFT, false, true);
    D2D1_RECT_F unit = D2D1::RectF(side.left, r.top + h * 0.5f, side.right, r.bottom - h * 0.14f);
    text("MHz", unit, format(h * 0.24f), C_VFD_ON, 1.0f, LEFT, false, true);
}

void drawTopBar(float W) {
    float top = 12, bh = 84;
    button(D2D1::RectF(16, top, 80, top + bh), "\xE2\x9D\xAE", H_TUNE_DOWN, 0, 30);       // ❮
    float vfdW = std::min(480.0f, std::max(320.0f, W * 0.37f));
    drawVfd(D2D1::RectF(92, top, 92 + vfdW, top + bh));
    button(D2D1::RectF(104 + vfdW, top, 168 + vfdW, top + bh), "\xE2\x9D\xAF", H_TUNE_UP, 0, 30);   // ❯
    float x = 188 + vfdW;
    bool on = running();
    bool paused = on && app.radio->paused();
    D2D1_RECT_F pr = D2D1::RectF(x, top + 14, x + 56, top + bh - 14);
    if (on) button(pr, paused ? "\xE2\x96\xB6" : "\xE2\x8F\xB8", H_PAUSE, 0, 22, C_SURFACE, C_TEXT);   // ▶ ⏸
    x += 64;
    D2D1_RECT_F sr = D2D1::RectF(x, top + 14, x + 56, top + bh - 14);
    button(sr, on ? "\xE2\x96\xA0" : "\xE2\x8F\xBB", H_POWER, 0, 22, C_SURFACE, on ? C_TEXT : C_GOOD);  // ■ ⏻
    x += 76;
    float vw = std::min(180.0f, W - x - 90);
    if (vw > 60) {
        D2D1_RECT_F vr = D2D1::RectF(x, top + 30, x + vw, top + bh - 30);
        text("\xF0\x9F\x94\x8A", D2D1::RectF(x, top, x + 30, top + 28), format(14), C_DIM);
        float cy = (vr.top + vr.bottom) / 2;
        fill(D2D1::RectF(vr.left, cy - 2, vr.right, cy + 2), C_DIM, 0.4f, 2);
        float kx = vr.left + vw * app.cfg.volume / 100.0f;
        fill(D2D1::RectF(vr.left, cy - 2, kx, cy + 2), C_VFD_ON, 1, 2);
        setColor(C_VFD_ON);
        app.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, cy), 8, 8), app.brush);
        text(fmt("%d %%", app.cfg.volume), D2D1::RectF(x + 20, top, x + vw, top + 28), format(13), C_DIM, 1, RIGHT);
        addHit(D2D1::RectF(vr.left - 8, top + 20, vr.right + 8, top + bh - 20), H_VOLUME);
    }
    button(D2D1::RectF(W - 72, top + 14, W - 16, top + bh - 14), "\xE2\x9A\x99", H_SETTINGS, 0, 24, C_SURFACE, C_TEXT);   // ⚙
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
    IDWriteTextFormat *f = format(18, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    float tw = std::min(textWidth(label, f), 420.0f);
    D2D1_RECT_F r = D2D1::RectF(left, y, left + tw + 64, y + 48);
    fill(r, C_BUTTON, 1, 10);
    text(label, D2D1::RectF(r.left + 18, r.top, r.left + 18 + tw + 4, r.bottom), f, C_BUTTON_TEXT, 1, LEFT, false, true);
    text("\xE2\x9D\xAF", D2D1::RectF(r.right - 36, r.top, r.right - 10, r.bottom), format(22, DWRITE_FONT_WEIGHT_BOLD),
         C_BUTTON_TEXT, 1, CENTER, false, true);   // ❯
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
    D2D1_RECT_F box = D2D1::RectF(app.chip.left - 10, app.chip.top - 8, W - 16, app.chip.top + 56 + 8);
    fill(D2D1::RectF(box.left + 3, box.top + 4, box.right + 3, box.bottom + 4), 0x000000, 0.5f, 14);
    fill(box, 0x2A2D2E, 1, 14);
    stroke(box, C_TILE_EDGE, 0.5f, 14, 1);
    addHit(box, H_STRIP);
    int n = (int)list.size();
    const float gap = 8, minW = 150;
    float avail = box.right - box.left - 20;
    float w = std::max(minW, (avail - gap * (n - 1)) / n);
    float total = w * n + gap * (n - 1);
    g_stripScroll = std::min(std::max(g_stripScroll, 0.0f), std::max(0.0f, total - avail));
    D2D1_RECT_F clip = D2D1::RectF(box.left + 10, box.top, box.right - 10, box.bottom);
    app.rt->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    float x = box.left + 10 - g_stripScroll;
    unsigned playing = app.radio->playingSid();
    for (const DabService &s : list) {
        D2D1_RECT_F r = D2D1::RectF(x, box.top + 8, x + w, box.bottom - 8);
        bool sel = s.sid == playing;
        fill(r, sel ? C_BUTTON : C_SURFACE, 1, 10);
        if (!sel) stroke(r, C_TILE_EDGE, 0.5f, 10, 1);
        uint32_t fg = sel ? C_BUTTON_TEXT : C_TEXT;
        text(serviceName(s), D2D1::RectF(r.left + 8, r.top + 4, r.right - 8, r.top + 27), format(16, DWRITE_FONT_WEIGHT_SEMI_BOLD), fg, 1, CENTER, false, true);
        text(fmt("%s %dk", s.kind.c_str(), s.kbps), D2D1::RectF(r.left + 8, r.top + 26, r.right - 8, r.bottom - 4), format(13), fg, 0.85f, CENTER, false, true);
        D2D1_RECT_F hit = D2D1::RectF(std::max(r.left, clip.left), r.top, std::min(r.right, clip.right), r.bottom);
        if (hit.right > hit.left) addHit(hit, H_SERVICE, (int)s.sid);
        x += w + gap;
    }
    app.rt->PopAxisAlignedClip();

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
            fill(D2D1::RectF(x0, box.top + 1, x1, box.bottom - 1), 0x2A2D2E, a * 0.92f);
        }
        fill(D2D1::RectF(left ? box.left + 1 : clip.right - 2, box.top + 1, left ? clip.left + 2 : box.right - 1, box.bottom - 1),
             0x2A2D2E, 1);
        float cy = (box.top + box.bottom) / 2, cx = left ? clip.left + 14 : clip.right - 14;
        D2D1_RECT_F b = D2D1::RectF(cx - 18, cy - 18, cx + 18, cy + 18);
        fill(b, C_BUTTON, 1, 18);
        text(left ? "\xE2\x9D\xAE" : "\xE2\x9D\xAF", D2D1::RectF(b.left, b.top, b.right, b.bottom - 2),
             format(18, DWRITE_FONT_WEIGHT_BOLD), C_BUTTON_TEXT, 1, CENTER, false, true);   // ❮ ❯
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
        text("No favorites yet. Click \xE2\x98\x86 next to the service name to add one.", D2D1::RectF(left, y, right, y + 40),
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
        D2D1_RECT_F r = D2D1::RectF(x, y, x + tw, y + th);
        bool current = p.channel == ch && p.sid == playing;
        fill(r, C_SURFACE, 1, 14);
        stroke(r, current ? C_VFD_ON : C_TILE_EDGE, current ? 1.0f : 0.35f, 14, current ? 3.0f : 1.0f);
        std::string key = fmt("%s/%u/%d", p.channel.c_str(), p.sid, slides::version());
        Pic &pic = app.presetPics[fmt("%s/%u", p.channel.c_str(), p.sid)];
        if (pic.key != key) makePic(pic, slides::load(p.channel, p.sid), key);
        D2D1_RECT_F logoArea = D2D1::RectF(r.left + 10, r.top + 8 * k, r.right - 10, r.top + 64 * k);
        if (pic.bmp) drawFit(pic, logoArea);
        else text(p.shortLabel.empty() ? p.label : p.shortLabel, logoArea, format(20 * k, DWRITE_FONT_WEIGHT_BOLD), C_TEXT, 0.5f, CENTER, false, true);
        text(p.label, D2D1::RectF(r.left + 6, r.top + 66 * k, r.right - 6, r.top + 88 * k), format(16 * k, DWRITE_FONT_WEIGHT_BOLD), C_TEXT, 1, CENTER, false, true);
        int hz = channelHz(p.channel);
        std::string where = hz ? fmt("%s  %.3f", p.channel.c_str(), hz / 1e6) : std::string("IQ");
        text(where, D2D1::RectF(r.left + 6, r.top + 88 * k, r.right - 6, r.bottom - 6 * k), format(13 * std::max(k, 0.9f)), C_DIM, 1, CENTER, false, true);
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

void drawSignalLine(const D2D1_RECT_F &sl, float size) {
    SigLine line = signalLine();
    text("\xE2\x97\x8F", D2D1::RectF(sl.left, sl.top, sl.left + 24, sl.bottom), format(16), line.color, 1, LEFT, false, true);
    text(line.text, D2D1::RectF(sl.left + 26, sl.top, sl.right - 30, sl.bottom), format(size), C_TEXT, 0.9f, LEFT, false, true);
    text(app.cfg.detailsOpen ? "\xE2\x96\xB4" : "\xE2\x96\xBE", D2D1::RectF(sl.right - 26, sl.top, sl.right, sl.bottom), format(16), C_DIM, 1, CENTER, false, true);
    addHit(sl, H_SIGNAL);
}

std::string statusHint() {
    if (!app.radio) return "";
    if (app.radio->opening()) return "Opening\xE2\x80\xA6";
    if (!running()) {
        std::string m = app.radio->message();
        return m.empty() ? "Plug in the RTL-SDR, or open a recording from \xE2\x9A\x99." : m;
    }
    if (app.radio->scanning()) return "Scanning Band III (about a minute)\xE2\x80\xA6";
    if (app.radio->paused()) return "\xE2\x8F\xB8 Paused";
    if (!app.snap.sync) return app.snap.everSynced ? "The signal is gone. Check the antenna or the gain (\xE2\x9A\x99)." : "Looking for a DAB ensemble on this channel\xE2\x80\xA6";
    if (!currentService() && !audioServices().empty()) return "Click the button above to choose a service.";
    return "";
}

void drawNowPlaying(const D2D1_RECT_F &area) {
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
        if (app.nowPic.bmp && sz >= 64) {
            if (besideSz >= aboveSz) {
                D2D1_RECT_F where = drawFit(app.nowPic, D2D1::RectF(area.left, y, area.left + sz, y + sz));
                addHit(where, H_NOW_IMAGE);
                left = area.left + sz + 14;
                picBottom = y + sz + 8;
            } else {
                D2D1_RECT_F where = drawFit(app.nowPic, D2D1::RectF(area.left, y, area.right, y + sz));
                addHit(where, H_NOW_IMAGE);
                y += sz + 10;
            }
        }
    } else if (app.nowPic.bmp && picH > 80) {
        D2D1_RECT_F where = drawFit(app.nowPic, D2D1::RectF(area.left, y, area.right, y + picH));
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
    D2D1_RECT_F star = D2D1::RectF(area.right - starW, y + 2, area.right, y + rowH - 2);
    text(name, D2D1::RectF(left, y, cur ? star.left - 6 : area.right, y + rowH), format(nameF, DWRITE_FONT_WEIGHT_SEMI_LIGHT), C_TEXT, 1, LEFT, false, true);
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
        text(prog, D2D1::RectF(left, y, area.right, y + h), format(progF), C_VFD_ON, 1, LEFT, false, true);
        y += side ? h + 4 : 34;
    }

    // why it's silent / what it's doing
    std::string hint = statusHint();
    if (!hint.empty()) {
        float h = text(hint, D2D1::RectF(left, y + 6, area.right, y + 80), format(side ? 15.0f : 17.0f),
                       on ? C_TEXT : C_HOLDING, on ? 0.85f : 1.0f, LEFT, true);
        y += h + (side ? 12 : 18);
    }
    if (!on && !app.radio->opening()) {
        D2D1_RECT_F sb = D2D1::RectF(left, y, left + (side ? 180 : 220), y + (side ? 42 : 52));
        button(sb, "\xE2\x96\xB6  Start radio", H_START, 0, side ? 17 : 20);
        y += side ? 50 : 66;
    }
    // DLS: DAB's "now playing" text
    if (cur && !app.snap.dls.empty()) {
        float maxH = std::max(0.0f, area.bottom - 40 - y);
        float h = std::min(textHeight(app.snap.dls, format(titleF), area.right - left), std::min(maxH, side ? 80.0f : 110.0f));
        if (h > 0) {
            app.rt->PushAxisAlignedClip(D2D1::RectF(left, y, area.right, y + h), D2D1_ANTIALIAS_MODE_ALIASED);
            text(app.snap.dls, D2D1::RectF(left, y, area.right, y + h + 200), format(titleF, DWRITE_FONT_WEIGHT_SEMI_BOLD), C_TEXT, 1, LEFT, true);
            app.rt->PopAxisAlignedClip();
            y += h + 8;
        }
    }
    y = std::max(y + (side ? 6 : 10), picBottom);
    if (!app.compact) {
        if (side) y = area.bottom - 30;
        y = std::min(y, area.bottom - 30);
        drawSignalLine(D2D1::RectF(area.left, y, area.right, y + 30), side ? 16.0f : 18.0f);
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
void drawPane(const D2D1_RECT_F &area) {
    IDWriteTextFormat *f = format(app.compact ? 14.0f : 15.0f);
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
    app.rt->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
    float y = area.top - app.detailsScroll;
    for (size_t i = 0; i < rows.size(); i++) {
        if (y + heights[i] > area.top && y < area.bottom) {
            if (nameW > 0) text(rows[i].first, D2D1::RectF(area.left, y, area.left + nameW, y + heights[i]), f, C_TEXT, 0.65f);
            text(rows[i].second, D2D1::RectF(area.left + nameW + gap, y, area.right, y + heights[i]), f, C_TEXT,
                 app.cfg.detailsOpen ? 1.0f : 0.75f, LEFT, true);
        }
        y += heights[i];
    }
    app.rt->PopAxisAlignedClip();
    addHit(area, H_DETAILS);
}

void paint() {
    if (!app.radio || !ensureDevice()) return;
    app.hits.clear();
    D2D1_SIZE_F size = app.rt->GetSize();
    float W = size.width, H = size.height;
    app.compact = H < 680 || W < 960;

    app.rt->BeginDraw();
    app.rt->Clear(rgb(C_BG));
    updatePicture();

    drawTopBar(W);
    float top = 116;
    float split = std::floor(W * (app.compact ? 0.555f : 0.5f));
    float y = top;
    y += drawServiceChip(16, y);
    y += drawPresets(16, split - 16, y);
    drawNowPlaying(D2D1::RectF(16, y, split - 16, H - 16));
    // the right-hand pane
    y = top;
    float rx = split + 16;
    setColor(C_TILE_EDGE, 0.25f);
    app.rt->DrawLine(D2D1::Point2F(split, y), D2D1::Point2F(split, H - 16), app.brush, 1);
    std::string headText = app.cfg.detailsOpen ? "Signal details  \xE2\x96\xB4" : "Signal details  \xE2\x96\xBE";
    IDWriteTextFormat *hf = format(app.compact ? 17.0f : 19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    float headW = textWidth(headText, hf) + 8;
    D2D1_RECT_F head = D2D1::RectF(rx, y, rx + headW, y + 40);
    text(headText, head, hf, C_TEXT, 0.9f, LEFT, false, true);
    addHit(head, H_DETAILS_HEAD);
    if (!app.cfg.detailsOpen)
        text("Log", D2D1::RectF(head.right + 24, y, W - 16, y + 40), format(app.compact ? 15.0f : 16.0f), C_DIM, 1, LEFT, false, true);
    D2D1_RECT_F pane = D2D1::RectF(rx, y + 50, W - 16, H - 12);
    if (app.compact) {
        drawSignalLine(D2D1::RectF(pane.left, pane.top - 6, pane.right, pane.top + 24), 15);
        drawPane(D2D1::RectF(pane.left, pane.top + 32, pane.right, pane.bottom));
    } else drawPane(pane);

    drawServiceStrip(W);
    if (!app.toast.empty() && nowMs() < app.toastUntilMs) {
        IDWriteTextFormat *tf = format(16);
        float tw = std::min(W - 64, 900.0f);
        float th = textHeight(app.toast, tf, tw - 32) + 24;
        D2D1_RECT_F box = D2D1::RectF((W - tw) / 2, H - th - 24, (W + tw) / 2, H - 24);
        fill(box, 0x2A2D2E, 0.97f, 12);
        stroke(box, C_TILE_EDGE, 0.5f, 12, 1);
        text(app.toast, D2D1::RectF(box.left + 16, box.top + 12, box.right - 16, box.bottom - 12), tf, C_TEXT, 1, LEFT, true);
    }
    HRESULT hr = app.rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) discardDevice();
}

// ------------------------------------------------------------------ actions

void showToast(const std::string &t, long long ms) {
    app.toast = t;
    app.toastUntilMs = nowMs() + ms;
}

void startUsb() {
    app.radio->startUsb(app.cfg.device, app.cfg.channel, app.cfg.found.empty(), app.cfg.gainIndex, app.cfg.agc);
    app.picKey.clear();
}

void openRecording(const std::wstring &path) {
    app.cfg.lastFile = path;
    app.radio->openFile(path);
    app.picKey.clear();
}

std::wstring pickRecording() {
    std::wstring result;
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return result;
    COMDLG_FILTERSPEC types[] = {{L"IQ recordings", L"*.iq;*.u8;*.cu8;*.s8;*.cs8;*.raw;*.bin"}, {L"All files", L"*.*"}};
    d->SetFileTypes(2, types);
    d->SetTitle(L"Open an IQ recording (2.048 MS/s, u8 like rtl_sdr makes)");
    if (SUCCEEDED(d->Show(app.hwnd))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(d->GetResult(&item))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) result = p;
            CoTaskMemFree(p);
            item->Release();
        }
    }
    d->Release();
    return result;
}

void tuneTo(const std::string &ch) {
    app.cfg.channel = ch;
    app.pendingSid = 0;
    app.programsOpen = false;
    if (running() && app.radio->source() == Radio::USB) app.radio->tune(ch);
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
    if (!running() || app.radio->source() != Radio::USB) {
        showToast("Start the radio with the RTL-SDR to tune a favorite.");
        return;
    }
    tuneTo(p.channel);
    app.pendingSid = p.sid;
}

void presetMenu(int index, POINT screen) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (index == 0 ? MF_GRAYED : 0), 1, L"Move left");
    AppendMenuW(m, MF_STRING | (index + 1 >= (int)app.cfg.presets.size() ? MF_GRAYED : 0), 2, L"Move right");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, L"Delete");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, app.hwnd, nullptr);
    DestroyMenu(m);
    auto &ps = app.cfg.presets;
    if (cmd == 1 && index > 0) std::swap(ps[index], ps[index - 1]);
    else if (cmd == 2 && index + 1 < (int)ps.size()) std::swap(ps[index], ps[index + 1]);
    else if (cmd == 3) ps.erase(ps.begin() + index);
    if (cmd) app.cfg.save();
}

POINT menuPoint(const D2D1_RECT_F &r) {
    POINT p{(LONG)(r.left * app.dpi / 96), (LONG)(r.bottom * app.dpi / 96)};
    ClientToScreen(app.hwnd, &p);
    return p;
}

// Click the display: every Band III channel; the ones a scan found show their ensemble.
void channelMenu(const D2D1_RECT_F &r) {
    if (running() && app.radio->source() == Radio::FILE) { showToast("A recording plays only what is in it."); return; }
    HMENU m = CreatePopupMenu();
    std::string cur = shownChannel();
    for (size_t i = 0; i < app.channels.size(); i++) {
        const dab::Channel &c = app.channels[i];
        std::string t = fmt("%s\t%.3f MHz", c.name.c_str(), c.hz / 1e6);
        if (app.cfg.isFound(c.name)) {
            std::string l = app.cfg.foundLabel(c.name);
            t = fmt("%s   %s\t%.3f MHz", c.name.c_str(), l.empty() ? "(ensemble)" : l.c_str(), c.hz / 1e6);
        }
        UINT flags = MF_STRING | (c.name == cur ? MF_CHECKED : 0) | (i > 0 && i % 19 == 0 ? MF_MENUBARBREAK : 0);
        AppendMenuW(m, flags, 100 + i, widen(t).c_str());
    }
    POINT p = menuPoint(r);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, app.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd >= 100) tuneTo(app.channels[cmd - 100].name);
}

void about() {
    std::wstring t = widen("OpenDial-DAB " APP_VERSION " for Windows: DAB and DAB+ radio for an RTL-SDR.\n\n"
                           "Built on welle.io's DAB decoder, with OpenDial's look. FAAD2, mpg123, librtlsdr (RTL-SDR Blog), "
                           "libusb, DSEG7 font by Keshikan (SIL OFL). GPL-3.0.\n\ngithub.com/ferrellsl/OpenDial-DAB\n\n"
                           "Keys: \xE2\x86\x90 \xE2\x86\x92 channels, Space pause, F favorite, D details, S scan, O open a recording, F11 full screen.");
    MessageBoxW(app.hwnd, t.c_str(), L"About OpenDial-DAB", MB_OK | MB_ICONINFORMATION);
}

void scan() {
    if (!running() || app.radio->source() != Radio::USB) { showToast("Scanning needs the RTL-SDR: start the radio first."); return; }
    if (app.radio->scanning()) { app.radio->stopScan(); return; }
    app.cfg.found.clear();
    app.pendingSid = 0;
    app.radio->scan();
}

void settingsMenu(const D2D1_RECT_F &r) {
    HMENU m = CreatePopupMenu();
    bool usb = running() && app.radio->source() == Radio::USB;
    AppendMenuW(m, MF_STRING | (usb ? 0 : MF_GRAYED), 1, app.radio->scanning() ? L"Stop the scan" : L"Scan Band III");
    AppendMenuW(m, MF_STRING, 2, L"Use the USB RTL-SDR");
    AppendMenuW(m, MF_STRING, 3, L"Open an IQ recording\u2026");
    // gain: Auto (the tuner's AGC) and every step the tuner has
    HMENU g = CreatePopupMenu();
    std::vector<int> steps = running() ? app.radio->gainSteps() : std::vector<int>();
    AppendMenuW(g, MF_STRING | (app.cfg.agc ? MF_CHECKED : 0), 200, L"Auto (the tuner's AGC)");
    AppendMenuW(g, MF_SEPARATOR, 0, nullptr);
    int sel = app.cfg.gainIndex >= 0 ? app.cfg.gainIndex : (int)steps.size() * 2 / 3;
    for (size_t i = 0; i < steps.size(); i++)
        AppendMenuW(g, MF_STRING | (!app.cfg.agc && (int)i == sel ? MF_CHECKED : 0) | (i > 0 && i % 15 == 0 ? MF_MENUBARBREAK : 0),
                    300 + i, widen(fmt("%.1f dB", steps[i] / 10.0)).c_str());
    AppendMenuW(m, MF_POPUP | (steps.empty() ? MF_GRAYED : 0), (UINT_PTR)g, L"Gain");
    // receiver: which RTL-SDR
    HMENU d = CreatePopupMenu();
    int n = (int)rtlsdr_get_device_count();
    for (int i = 0; i < n; i++)
        AppendMenuW(d, MF_STRING | (i == app.cfg.device ? MF_CHECKED : 0), 400 + i, widen(fmt("%d: %s", i, rtlsdr_get_device_name(i))).c_str());
    if (n == 0) AppendMenuW(d, MF_STRING | MF_GRAYED, 0, L"No RTL-SDR found");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)d, L"Receiver");
    // cover art online
    static const int MBS[] = {20, 50, 100, 250, 500}, DAYS[] = {7, 30, 90, 365};
    HMENU c = CreatePopupMenu();
    AppendMenuW(c, MF_STRING | (app.cfg.coverArt ? MF_CHECKED : 0), 600, L"Look up missing cover art online");
    AppendMenuW(c, MF_SEPARATOR, 0, nullptr);
    HMENU cm = CreatePopupMenu();
    for (int i = 0; i < 5; i++) AppendMenuW(cm, MF_STRING | (app.cfg.coverArtMb == MBS[i] ? MF_CHECKED : 0), 610 + i, widen(fmt("%d MB", MBS[i])).c_str());
    AppendMenuW(c, MF_POPUP, (UINT_PTR)cm, L"Cache size limit");
    HMENU cd = CreatePopupMenu();
    for (int i = 0; i < 4; i++) AppendMenuW(cd, MF_STRING | (app.cfg.coverArtDays == DAYS[i] ? MF_CHECKED : 0), 620 + i, widen(DAYS[i] == 365 ? std::string("1 year") : fmt("%d days", DAYS[i])).c_str());
    AppendMenuW(c, MF_POPUP, (UINT_PTR)cd, L"Keep covers for");
    auto use = coverart::usage();
    AppendMenuW(c, MF_STRING, 630, widen(fmt("Clear cover art cache now (%d, %.1f MB)", use.second, use.first / 1048576.0)).c_str());
    AppendMenuW(c, MF_STRING | (app.blocked.count() ? 0 : MF_GRAYED), 631, widen(fmt("Clear blocked pictures (%d)", app.blocked.count())).c_str());
    AppendMenuW(c, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(c, MF_STRING | MF_GRAYED, 0, L"Online: only artist and title go to iTunes / MusicBrainz");
    AppendMenuW(c, MF_STRING | MF_GRAYED, 0, L"Right-click a picture to block it");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)c, L"Cover art");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 5, L"About OpenDial-DAB");
    POINT p = menuPoint(D2D1::RectF(r.left - 160, r.top, r.right, r.bottom));
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, app.hwnd, nullptr);
    DestroyMenu(m);
    if (cmd == 1) scan();
    else if (cmd == 2) startUsb();
    else if (cmd == 3) {
        std::wstring f = pickRecording();
        if (!f.empty()) openRecording(f);
    } else if (cmd == 5) about();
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
    if (cmd) app.cfg.save();
}

void setVolumeFromX(float x, const D2D1_RECT_F &r) {
    float v = (x - (r.left + 8)) / (r.right - r.left - 16);
    int pct = (int)std::lround(std::min(std::max(v, 0.0f), 1.0f) * 100);
    if (app.radio) app.radio->setVolume(pct);
    app.cfg.volume = pct;
}

void toggleWindowFull() {
    DWORD style = GetWindowLongW(app.hwnd, GWL_STYLE);
    if (!app.winFull) {
        MONITORINFO mi{sizeof mi};
        if (GetWindowPlacement(app.hwnd, &app.prevPlacement) && GetMonitorInfoW(MonitorFromWindow(app.hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(app.hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(app.hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            app.winFull = true;
        }
    } else {
        SetWindowLongW(app.hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(app.hwnd, &app.prevPlacement);
        SetWindowPos(app.hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        app.winFull = false;
    }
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
        else if (h.id == H_START && rtlsdr_get_device_count() == 0 && !app.cfg.lastFile.empty() &&
                 GetFileAttributesW(app.cfg.lastFile.c_str()) != INVALID_FILE_ATTRIBUTES) openRecording(app.cfg.lastFile);
        else startUsb();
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
    case H_PRESET: tunePreset(app.cfg.presets[h.arg]); break;
    case H_STAR: toggleFavorite(); break;
    case H_SIGNAL:
    case H_DETAILS_HEAD:
        app.cfg.detailsOpen = !app.cfg.detailsOpen;
        app.detailsScroll = 0;
        break;
    default: break;
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

// Five times a second: the radio's timer, what the screen shows, a scan's results.
void onTick() {
    if (!app.radio) return;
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
    if (!found.empty() || ended) {   // keep Band III order
        std::sort(app.cfg.found.begin(), app.cfg.found.end(), [](const std::pair<std::string, std::string> &a, const std::pair<std::string, std::string> &b) {
            return channelHz(a.first) < channelHz(b.first);
        });
        app.cfg.save();
    }
    if (ended) {
        if (app.cfg.found.empty()) showToast("No ensembles found. Check the antenna and the gain (\xE2\x9A\x99), then scan again.", 9000);
        else {
            showToast(fmt("Found %d ensemble(s).", (int)app.cfg.found.size()));
            std::string ch = app.cfg.isFound(app.cfg.channel) ? app.cfg.channel : app.cfg.found.front().first;
            tuneTo(ch);
        }
    }
    if (running()) {
        // the ensemble's name for the channel list
        std::string ch = app.radio->channel();
        if (app.radio->source() == Radio::USB && !app.snap.ensemble.empty() && !ch.empty() &&
            app.cfg.foundLabel(ch) != app.snap.ensemble) {
            bool had = false;
            for (auto &f : app.cfg.found) if (f.first == ch) { f.second = app.snap.ensemble; had = true; }
            if (!had) app.cfg.found.push_back({ch, app.snap.ensemble});
            std::sort(app.cfg.found.begin(), app.cfg.found.end(), [](const std::pair<std::string, std::string> &a, const std::pair<std::string, std::string> &b) {
                return channelHz(a.first) < channelHz(b.first);
            });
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
    if (nowMs() - app.lastSaveMs > 30000) {
        app.lastSaveMs = nowMs();
        app.cfg.save();
    }
    InvalidateRect(app.hwnd, nullptr, FALSE);
}

void saveWindow() {
    WINDOWPLACEMENT wp{sizeof wp};
    if (app.winFull) wp = app.prevPlacement;
    else GetWindowPlacement(app.hwnd, &wp);
    app.cfg.winX = wp.rcNormalPosition.left;
    app.cfg.winY = wp.rcNormalPosition.top;
    app.cfg.winW = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
    app.cfg.winH = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
    app.cfg.winMax = wp.showCmd == SW_SHOWMAXIMIZED;
}

float dips(int px) { return px * 96.0f / app.dpi; }

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        app.hwnd = hwnd;
        app.dpi = (float)GetDpiForWindow(hwnd);
        SetTimer(hwnd, 1, 200, nullptr);
        DragAcceptFiles(hwnd, TRUE);
        return 0;
    case WM_TIMER:
        onTick();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (app.rt) app.rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        app.dpi = (float)HIWORD(wp);
        if (app.rt) app.rt->SetDpi(app.dpi, app.dpi);
        RECT *r = (RECT *)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = MulDiv(820, (int)app.dpi, 96);
        mm->ptMinTrackSize.y = MulDiv(480, (int)app.dpi, 96);
        return 0;
    }
    case WM_DROPFILES: {   // drop a recording on the window
        wchar_t path[MAX_PATH] = L"";
        DragQueryFileW((HDROP)wp, 0, path, MAX_PATH);
        DragFinish((HDROP)wp);
        if (path[0]) openRecording(path);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            const Hit *h = hitAt(dips(p.x), dips(p.y));
            bool hand = h && h->id != H_DETAILS && h->id != H_STRIP && h->id != H_NOW_IMAGE;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        float x = dips(GET_X_LPARAM(lp)), y = dips(GET_Y_LPARAM(lp));
        const Hit *h = hitAt(x, y);
        if (app.programsOpen && !(h && (h->id == H_SERVICE || h->id == H_STRIP || h->id == H_CHIP ||
                                        h->id == H_STRIP_LEFT || h->id == H_STRIP_RIGHT))) {
            app.programsOpen = false;
            app.pressed = Hit{{0, 0, 0, 0}, H_NONE, 0};
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        app.pressed = h ? *h : Hit{{0, 0, 0, 0}, H_NONE, 0};
        if (h && h->id == H_VOLUME) {
            app.dragging = true;
            SetCapture(hwnd);
            click(*h, x);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (app.dragging) {
            setVolumeFromX(dips(GET_X_LPARAM(lp)), app.pressed.r);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        float x = dips(GET_X_LPARAM(lp)), y = dips(GET_Y_LPARAM(lp));
        if (app.dragging) {
            app.dragging = false;
            ReleaseCapture();
            app.pressed.id = H_NONE;
            return 0;
        }
        const Hit *h = hitAt(x, y);
        if (h && h->id == app.pressed.id && h->arg == app.pressed.arg && h->id != H_NONE) {
            Hit copy = *h;
            click(copy, x);
        }
        app.pressed.id = H_NONE;
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        const Hit *h = hitAt(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)));
        if (h && (h->id == H_TUNE_DOWN || h->id == H_TUNE_UP)) {   // a fast second click steps again
            Hit copy = *h;
            click(copy, 0);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        const Hit *h = hitAt(dips(GET_X_LPARAM(lp)), dips(GET_Y_LPARAM(lp)));
        POINT sp{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(hwnd, &sp);
        if (h && h->id == H_PRESET) presetMenu(h->arg, sp);
        else if (h && h->id == H_NOW_IMAGE) pictureMenu(sp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        float x = dips(p.x), y = dips(p.y);
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const Hit *h = hitAt(x, y);
        if (h && (h->id == H_VFD || h->id == H_TUNE_DOWN || h->id == H_TUNE_UP)) step(delta > 0);
        else if (h && (h->id == H_STRIP || h->id == H_SERVICE || h->id == H_STRIP_LEFT || h->id == H_STRIP_RIGHT)) {
            g_stripScroll -= delta / 2.0f;
            app.programsCloseMs = nowMs() + 6000;
        } else if (h && h->id == H_VOLUME) {
            int v = std::min(100, std::max(0, app.cfg.volume + (delta > 0 ? 5 : -5)));
            app.cfg.volume = v;
            if (app.radio) app.radio->setVolume(v);
        } else if (inside(app.detailsArea, x, y))
            app.detailsScroll = std::min(std::max(app.detailsScroll - delta / 2.0f, 0.0f), app.detailsMaxScroll);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT: case VK_DOWN: step(false); break;
        case VK_RIGHT: case VK_UP: step(true); break;
        case VK_SPACE: if (running()) app.radio->setPaused(!app.radio->paused()); break;
        case VK_ESCAPE:
            if (app.programsOpen) app.programsOpen = false;
            else if (app.winFull) toggleWindowFull();
            break;
        case VK_F11: toggleWindowFull(); break;
        case 'D': app.cfg.detailsOpen = !app.cfg.detailsOpen; break;
        case 'F': toggleFavorite(); break;
        case 'S': scan(); break;
        case 'O': {
            std::wstring f = pickRecording();
            if (!f.empty()) openRecording(f);
            break;
        }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_CLOSE:
        saveWindow();
        app.cfg.save();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        coverart::shutdown();
        if (app.radio) app.radio->stop();
        app.radio.reset();
        discardDevice();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"OpenDialDABWindowsSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {        // one dongle, one radio
        HWND other = FindWindowW(L"OpenDialDABWindow", nullptr);
        if (other) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    hidef_log_open(narrow(localDir() + L"\\opendial-dab.log").c_str());
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    // Command line: a recording to play ("OpenDial-DAB.exe 12B.iq", or --iqfile <path>), and the
    // test hooks --autoplay (plays the first DAB+ service once the labels are in) and
    // --logfile <path> (the Details log, also to a file).
    std::wstring iqfile;
    int argc = 0;
    if (LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; i++) {
            std::wstring a = argv[i];
            if (a == L"--autoplay") app.autoplay = true;
            else if (a == L"--iqfile" && i + 1 < argc) iqfile = argv[++i];
            else if (a == L"--logfile" && i + 1 < argc) Radio::setLogFile(argv[++i]);
            else if (!a.empty() && a[0] != L'-') iqfile = a;
        }
        LocalFree(argv);
    }

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &app.d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&app.dw);
    loadVfdFont();
    app.cfg.load();
    setupCoverArt();
    app.channels = dab::bandIII();

    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 16, 16, 0);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"OpenDialDABWindow";
    RegisterClassExW(&wc);

    int x = app.cfg.winX, y = app.cfg.winY, w = app.cfg.winW, h = app.cfg.winH;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"OpenDial-DAB", WS_OVERLAPPEDWINDOW,
                                x >= 0 ? x : CW_USEDEFAULT, y >= 0 ? y : CW_USEDEFAULT, w, h, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    BOOL dark = TRUE;   // dark title bar, like the rest of the window
    typedef HRESULT(WINAPI * DwmSet)(HWND, DWORD, LPCVOID, DWORD);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
        if (auto set = (DwmSet)GetProcAddress(dwm, "DwmSetWindowAttribute")) set(hwnd, 20, &dark, sizeof dark);
    if (x < 0 || y < 0) {
        float s = app.dpi / 96.0f;
        SetWindowPos(hwnd, nullptr, 0, 0, (int)(1280 * s), (int)(820 * s), SWP_NOMOVE | SWP_NOZORDER);
    }
    app.radio.reset(new Radio());
    app.radio->setVolume(app.cfg.volume);
    ShowWindow(hwnd, app.cfg.winMax ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(hwnd);
    if (!iqfile.empty()) openRecording(iqfile);
    else if (rtlsdr_get_device_count() > 0) startUsb();   // like the Android app with the dongle plugged in

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (auto &kv : app.formats) if (kv.second) kv.second->Release();
    if (app.vfdFonts) app.vfdFonts->Release();
    if (app.dw) app.dw->Release();
    if (app.d2d) app.d2d->Release();
    CoUninitialize();
    ReleaseMutex(single);
    return 0;
}
