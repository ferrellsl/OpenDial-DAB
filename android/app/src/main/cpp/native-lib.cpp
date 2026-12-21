// native-lib.cpp - the JNI layer between the Kotlin UI (DabNative.kt) and dab::Engine.
//
// Control calls (open, tune, scan, play ...) come from Kotlin threads, one at a time (the UI
// runs them on its single worker thread). The engine's Listener is called from welle.io's
// decoder threads; each call attaches that thread to the JVM once (thread_local) and hands the
// data to DabNative's static callbacks, which only copy it and post to the UI.
#include <jni.h>
#include <android/log.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <unistd.h>

#include "dab_engine.hpp"
#include "dabsong.hpp"
#include "iqsource_file.hpp"
#include "iqsource_usb.hpp"

#define TAG "OpenDialDAB"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

namespace {

JavaVM *gVm = nullptr;
jclass gCls = nullptr;   // io.github.ferrellsl.opendialdab.DabNative
jmethodID mSync, mSnr, mAudio, mDls, mSlide, mScanFound, mEnded, mEnsemble, mErrors, mMessage;

// Attaches the calling native thread to the JVM once, and detaches it when the thread ends.
struct ThreadEnv {
    JNIEnv *env = nullptr;
    bool attached = false;
    ~ThreadEnv() { if (attached) gVm->DetachCurrentThread(); }
    JNIEnv *get() {
        if (env) return env;
        if (gVm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
            gVm->AttachCurrentThread(&env, nullptr);
            attached = true;
        }
        return env;
    }
};
thread_local ThreadEnv tEnv;

jstring str(JNIEnv *e, const std::string &s) { return e->NewStringUTF(s.c_str()); }

std::string cstr(JNIEnv *e, jstring s) {
    if (!s) return {};
    const char *c = e->GetStringUTFChars(s, nullptr);
    std::string r(c);
    e->ReleaseStringUTFChars(s, c);
    return r;
}

// NewStringUTF wants modified UTF-8; DAB labels are UTF-8 already and almost never contain
// characters outside the BMP or NUL. Replace anything that is not valid UTF-8 to be safe.
std::string safeUtf8(const std::string &in) {
    std::string out;
    size_t i = 0;
    while (i < in.size()) {
        unsigned char c = in[i];
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 0;
        if (c == 0 || n == 0 || i + n > in.size()) { out += '?'; i++; continue; }
        bool ok = true;
        for (int k = 1; k < n; k++) if ((in[i + k] & 0xC0) != 0x80) ok = false;
        if (!ok) { out += '?'; i++; continue; }
        out.append(in, i, n);
        i += n;
    }
    return out;
}

struct JniListener : dab::Listener {
    void onSync(bool s) override { auto e = tEnv.get(); e->CallStaticVoidMethod(gCls, mSync, jboolean(s)); }
    void onSnr(float s) override { auto e = tEnv.get(); e->CallStaticVoidMethod(gCls, mSnr, jfloat(s)); }
    void onEnsemble(uint16_t, const std::string &label) override {
        auto e = tEnv.get();
        jstring l = str(e, safeUtf8(label));
        e->CallStaticVoidMethod(gCls, mEnsemble, l);
        e->DeleteLocalRef(l);
    }
    void onAudio(const int16_t *pcm, size_t n, int rate, const std::string &mode) override {
        auto e = tEnv.get();
        jshortArray a = e->NewShortArray(jsize(n));
        e->SetShortArrayRegion(a, 0, jsize(n), pcm);
        jstring m = str(e, safeUtf8(mode));
        e->CallStaticVoidMethod(gCls, mAudio, a, jint(rate), m);   // blocks in AudioTrack.write: paces the decoder
        e->DeleteLocalRef(m);
        e->DeleteLocalRef(a);
    }
    void onErrors(int frame, int aac, bool rsUncorrected, int rsCorrected) override {
        auto e = tEnv.get();
        e->CallStaticVoidMethod(gCls, mErrors, jint(frame), jint(aac), jboolean(rsUncorrected), jint(rsCorrected));
    }
    // cover art online: which song is on (DL Plus, else the DLS) and whether the newest slide is the
    // song's own (engine/cover/dabsong.hpp); the app asks with songState()
    std::mutex songM;
    dabsong::Tracker song;
    dabsong::SlideJudge judge;
    std::string lastSlide;
    void resetSong() {
        std::lock_guard<std::mutex> l(songM);
        song.reset();
        judge.reset();
        lastSlide.clear();
    }
    static long long nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void onDlPlus(const std::string &artist, const std::string &title, bool running) override {
        bool changed;
        {
            std::lock_guard<std::mutex> l(songM);
            changed = song.onDlPlus(artist, title, running, nowMs());
        }
        if (changed) {
            auto e = tEnv.get();
            jstring s = str(e, safeUtf8(running && !artist.empty() && !title.empty() ? "DL Plus: " + artist + " / " + title
                                                                                      : std::string("DL Plus: no song now")));
            e->CallStaticVoidMethod(gCls, mMessage, jboolean(false), s);
            e->DeleteLocalRef(s);
        }
    }
    void onDls(const std::string &t) override {
        {
            std::lock_guard<std::mutex> l(songM);
            song.onDls(t, nowMs());
        }
        auto e = tEnv.get();
        jstring s = str(e, safeUtf8(t));
        e->CallStaticVoidMethod(gCls, mDls, s);
        e->DeleteLocalRef(s);
    }
    void onSlide(const dab::Slide &sl) override {
        {
            std::lock_guard<std::mutex> l(songM);
            lastSlide.assign(sl.data.begin(), sl.data.end());
            judge.onSlide(lastSlide, song.serial(), song.hasSong());
        }
        auto e = tEnv.get();
        jbyteArray a = e->NewByteArray(jsize(sl.data.size()));
        e->SetByteArrayRegion(a, 0, jsize(sl.data.size()), reinterpret_cast<const jbyte *>(sl.data.data()));
        e->CallStaticVoidMethod(gCls, mSlide, a);
        e->DeleteLocalRef(a);
    }
    void onMessage(bool err, const std::string &t) override {
        LOGI("%s: %s", err ? "error" : "info", t.c_str());
        auto e = tEnv.get();
        jstring s = str(e, safeUtf8(t));
        e->CallStaticVoidMethod(gCls, mMessage, jboolean(err), s);
        e->DeleteLocalRef(s);
    }
    void onInputEnded() override { auto e = tEnv.get(); e->CallStaticVoidMethod(gCls, mEnded); }
};

JniListener gListener;
std::unique_ptr<dab::Engine> gEngine;
std::atomic<bool> gStopScan{false};

dab::Engine &engine() {
    if (!gEngine) gEngine = std::make_unique<dab::Engine>(gListener);
    return *gEngine;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *) {
    gVm = vm;
    JNIEnv *e = nullptr;
    vm->GetEnv(reinterpret_cast<void **>(&e), JNI_VERSION_1_6);
    jclass c = e->FindClass("io/github/ferrellsl/opendialdab/DabNative");
    gCls = static_cast<jclass>(e->NewGlobalRef(c));
    mSync = e->GetStaticMethodID(gCls, "cbSync", "(Z)V");
    mSnr = e->GetStaticMethodID(gCls, "cbSnr", "(F)V");
    mAudio = e->GetStaticMethodID(gCls, "cbAudio", "([SILjava/lang/String;)V");
    mErrors = e->GetStaticMethodID(gCls, "cbErrors", "(IIZI)V");
    mMessage = e->GetStaticMethodID(gCls, "cbMessage", "(ZLjava/lang/String;)V");
    mDls = e->GetStaticMethodID(gCls, "cbDls", "(Ljava/lang/String;)V");
    mSlide = e->GetStaticMethodID(gCls, "cbSlide", "([B)V");
    mScanFound = e->GetStaticMethodID(gCls, "cbScanFound", "(Ljava/lang/String;Ljava/lang/String;)V");
    mEnded = e->GetStaticMethodID(gCls, "cbEnded", "()V");
    mEnsemble = e->GetStaticMethodID(gCls, "cbEnsemble", "(Ljava/lang/String;)V");
    return JNI_VERSION_1_6;
}

#define FN(name) Java_io_github_ferrellsl_opendialdab_DabNative_##name

// Returns "" when the dongle opened, else what went wrong.
JNIEXPORT jstring JNICALL FN(openUsb)(JNIEnv *e, jobject, jint fd) {
    std::string report;
    auto src = iq::UsbSource::open(fd, &report);
    if (!src) return str(e, "The RTL-SDR did not open.\n" + report);
    engine().open(std::move(src), false);
    LOGI("USB source open: %s", report.c_str());
    return str(e, "");
}

// A recording, played at its real speed (like a live signal).
JNIEXPORT jstring JNICALL FN(openFile)(JNIEnv *e, jobject, jint fd, jstring name, jboolean s8) {
    auto src = std::make_unique<iq::FileSource>(int(fd), cstr(e, name),
        s8 ? iq::FileSource::Format::S8 : iq::FileSource::Format::U8, true, true);
    if (!src->ok()) { close(fd); return str(e, "The file did not open."); }
    engine().open(std::move(src), false);
    engine().start();
    return str(e, "");
}

JNIEXPORT jboolean JNICALL FN(tune)(JNIEnv *e, jobject, jstring ch) { return engine().tune(cstr(e, ch)); }

JNIEXPORT void JNICALL FN(scan)(JNIEnv *e, jobject, jint dwellMs) {
    gStopScan = false;
    engine().scan(dwellMs, [&](const dab::Channel &c, const std::string &label) {
        jstring a = str(e, c.name), b = str(e, safeUtf8(label));
        e->CallStaticVoidMethod(gCls, mScanFound, a, b);
        e->DeleteLocalRef(a);
        e->DeleteLocalRef(b);
    }, [] { return gStopScan.load(); });
}

JNIEXPORT void JNICALL FN(stopScan)(JNIEnv *, jobject) { gStopScan = true; }

// Each service as one line: "sid<TAB>label<TAB>kind<TAB>kbps<TAB>pty<TAB>subch<TAB>protection<TAB>short label",
// kind = DAB+ / DAB / data.
JNIEXPORT jobjectArray JNICALL FN(services)(JNIEnv *e, jobject) {
    auto list = engine().services();
    jobjectArray arr = e->NewObjectArray(jsize(list.size()), e->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < list.size(); i++) {
        const auto &s = list[i];
        std::string line = std::to_string(s.sid) + "\t" + safeUtf8(s.label) + "\t" +
                           (s.audio ? (s.dabPlus ? "DAB+" : "DAB") : "data") + "\t" + std::to_string(s.bitrate) + "\t" +
                           std::to_string(s.pty) + "\t" + std::to_string(s.subchId) + "\t" + s.protection + "\t" +
                           safeUtf8(s.shortLabel);
        jstring js = str(e, line);
        e->SetObjectArrayElement(arr, jsize(i), js);
        e->DeleteLocalRef(js);
    }
    return arr;
}

// "label<TAB>EId"
JNIEXPORT jstring JNICALL FN(ensemble)(JNIEnv *e, jobject) {
    return str(e, safeUtf8(engine().ensembleLabel()) + "\t" + std::to_string(engine().ensembleId()));
}

JNIEXPORT jboolean JNICALL FN(play)(JNIEnv *, jobject, jint sid) {
    gListener.resetSong();
    return engine().play(uint32_t(sid));
}

// Cover art online: {has song "1"/"0", artist, title, serial, newest slide is the song's own "1"/"0"}.
JNIEXPORT jobjectArray JNICALL FN(songState)(JNIEnv *e, jobject) {
    std::string v[5];
    {
        std::lock_guard<std::mutex> l(gListener.songM);
        gListener.song.tick(JniListener::nowMs());
        const auto &s = gListener.song;
        v[0] = s.hasSong() ? "1" : "0";
        v[1] = safeUtf8(s.song().artist);
        v[2] = safeUtf8(s.song().title);
        v[3] = std::to_string(s.serial());
        v[4] = gListener.judge.isSongArt(gListener.lastSlide, s.serial(), s.hasSong()) ? "1" : "0";
    }
    jobjectArray arr = e->NewObjectArray(5, e->FindClass("java/lang/String"), nullptr);
    for (int i = 0; i < 5; i++) {
        jstring js = str(e, v[i]);
        e->SetObjectArrayElement(arr, i, js);
        e->DeleteLocalRef(js);
    }
    return arr;
}

JNIEXPORT jintArray JNICALL FN(gainSteps)(JNIEnv *e, jobject) {
    auto steps = engine().gainSteps();
    jintArray a = e->NewIntArray(jsize(steps.size()));
    if (!steps.empty()) e->SetIntArrayRegion(a, 0, jsize(steps.size()), reinterpret_cast<const jint *>(steps.data()));
    return a;
}

JNIEXPORT void JNICALL FN(setGain)(JNIEnv *, jobject, jint tenths, jboolean agc) { engine().setGain(tenths, agc); }

JNIEXPORT void JNICALL FN(close)(JNIEnv *, jobject) {
    gStopScan = true;
    if (gEngine) gEngine->close();
    gListener.resetSong();
}

// Band III: "5A<TAB>174928000" ...
JNIEXPORT jobjectArray JNICALL FN(channels)(JNIEnv *e, jobject) {
    auto list = dab::bandIII();
    jobjectArray arr = e->NewObjectArray(jsize(list.size()), e->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < list.size(); i++) {
        jstring js = str(e, list[i].name + "\t" + std::to_string(list[i].hz));
        e->SetObjectArrayElement(arr, jsize(i), js);
        e->DeleteLocalRef(js);
    }
    return arr;
}

}  // extern "C"
