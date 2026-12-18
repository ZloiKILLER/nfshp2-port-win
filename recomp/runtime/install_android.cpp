// The launcher's install (part 2, work/android/2026-12-16-android-part2-plan.md): the Windows installer's own code (install.cpp,
// setup_iso.h) called from dev.nfshp2.port.Installer in the launcher's process, which loads this library for it and nothing else
// (no SDL running there: the port's files come from the APK's assets by the AAssetManager it hands over, host_android.cpp).
// A disc image comes as a file descriptor the system's picker opened (/proc/self/fd/<n>); a folder of the disc's files as the
// descriptors of the files the installer reads, each by its place on the disc. The game goes into <root>/data, as in recompwin.
#include "install.h"
#include "setup_iso.h"

#include <android/asset_manager_jni.h>
#include <jni.h>

#include <atomic>
#include <string>

extern AAssetManager *g_launcher_assets;     // host_android.cpp

namespace {
std::atomic<bool> g_stop{false};

std::string text_of(JNIEnv *env, jstring s)
{
    if (!s) return std::string();
    const char *c = env->GetStringUTFChars(s, nullptr);
    std::string r = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return r;
}

std::wstring wide_of(const std::string &utf8) { return std::filesystem::path(utf8).wstring(); }

// install_game with its progress told to listener.onProgress(int permille, String what), on the caller's thread
jstring run(JNIEnv *env, Iso &iso, const std::string &root, jobject listener)
{
    jclass cls = listener ? env->GetObjectClass(listener) : nullptr;
    jmethodID on = cls ? env->GetMethodID(cls, "onProgress", "(ILjava/lang/String;)V") : nullptr;
    InstallSteps steps;
    g_stop = false;
    steps.stop = &g_stop;
    steps.progress = [env, listener, on](int permille, const std::wstring &what) {
        if (!on) return;
        const std::string utf8 = std::filesystem::path(what).string();
        jstring w = env->NewStringUTF(utf8.c_str());
        env->CallVoidMethod(listener, on, (jint)permille, w);
        env->DeleteLocalRef(w);
        if (env->ExceptionCheck()) env->ExceptionClear();
    };
    const bool ok = install_game(iso, wide_of(root), steps);
    fprintf(stderr, "install: %s%s\n", ok ? "done" : "failed: ", ok ? "" : steps.why.c_str());
    return ok ? nullptr : env->NewStringUTF(steps.why.empty() ? "The install failed." : steps.why.c_str());
}
}   // namespace

extern "C" {

JNIEXPORT void JNICALL Java_dev_nfshp2_port_Installer_nativeSetAssets(JNIEnv *env, jclass, jobject assets)
{
    g_launcher_assets = AAssetManager_fromJava(env, assets);
}

JNIEXPORT void JNICALL Java_dev_nfshp2_port_Installer_nativeCancel(JNIEnv *, jclass) { g_stop = true; }

// a disc image: null when installed, else what went wrong (the installer's own words)
JNIEXPORT jstring JNICALL Java_dev_nfshp2_port_Installer_nativeInstallIso(JNIEnv *env, jclass, jstring iso_path, jstring root, jobject listener)
{
    Iso iso;
    std::string why;
    if (!iso.open(wide_of(text_of(env, iso_path)), why)) return env->NewStringUTF(why.c_str());
    return run(env, iso, text_of(env, root), listener);
}

// the disc's files from a folder: their places on the disc ("/SYSTEM.CNF", "/NFSHP2/ZZDATA.BIN"), where each can be read now
// (/proc/self/fd/<n>) and their sizes, in one order
JNIEXPORT jstring JNICALL Java_dev_nfshp2_port_Installer_nativeInstallFiles(JNIEnv *env, jclass, jobjectArray places, jobjectArray hosts,
                                                                           jlongArray sizes, jstring root, jobject listener)
{
    Iso iso;
    const jsize n = env->GetArrayLength(places);
    jlong *sz = env->GetLongArrayElements(sizes, nullptr);
    for (jsize i = 0; i < n; i++) {
        Iso::File f;
        jstring place = (jstring)env->GetObjectArrayElement(places, i), host = (jstring)env->GetObjectArrayElement(hosts, i);
        f.path = text_of(env, place);
        f.host = text_of(env, host);
        env->DeleteLocalRef(place);
        env->DeleteLocalRef(host);
        f.size = (uint64_t)sz[i];
        iso.files.push_back(f);
    }
    env->ReleaseLongArrayElements(sizes, sz, JNI_ABORT);
    if (iso.files.empty()) return env->NewStringUTF("The folder has none of the disc's files.");
    return run(env, iso, text_of(env, root), listener);
}

}   // extern "C"
