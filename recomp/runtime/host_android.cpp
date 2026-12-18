// host.h on Android (work/android/2026-12-16-android-part1-plan.md, Task 3): the game's folder is the app's own on the shared storage
// (SDL_GetAndroidExternalStoragePath: /sdcard/Android/data/dev.nfshp2.port/files), with data/, hp2.ini, saves/ and the shaders'
// caches in it as beside speed.exe. The files speed.rc puts in the exe are the APK's assets, assets/hp2/<their name>
// (tools/android/rc_assets.py). The log is speed.log there, 4 MB at most, and each line in Android's log as well (tag hp2).
#include <android/asset_manager.h>
#include "host.h"

#include <SDL3/SDL.h>
#include <android/log.h>

#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

std::string host_exe_dir()
{
    static const std::string dir = [] {
        const char *p = SDL_GetAndroidExternalStoragePath();
        std::string d = p ? p : "";
        if (!d.empty() && d.back() != '/') d += '/';
        return d;
    }();
    return dir;
}

// The launcher's process (install_android.cpp) has no SDL running: its assets are read by the AAssetManager it hands over
AAssetManager *g_launcher_assets;

bool host_resource(const char *name, const uint8_t *&p, size_t &n)
{
    static std::mutex lock;
    static std::map<std::string, std::pair<void *, size_t>> loaded;     // kept until the end, as a resource of the exe is
    std::lock_guard<std::mutex> hold(lock);
    auto it = loaded.find(name);
    if (it == loaded.end()) {
        size_t size = 0;
        void *data = nullptr;
        const std::string path = std::string("hp2/") + name;
        if (g_launcher_assets) {
            if (AAsset *a = AAssetManager_open(g_launcher_assets, path.c_str(), AASSET_MODE_BUFFER)) {
                size = (size_t)AAsset_getLength64(a);
                data = malloc(size ? size : 1);
                if (AAsset_read(a, data, size) != (int)size) free(data), data = nullptr, size = 0;
                AAsset_close(a);
            }
        } else {
            data = SDL_LoadFile(path.c_str(), &size);
        }
        it = loaded.emplace(name, std::make_pair(data, size)).first;
    }
    p = (const uint8_t *)it->second.first;
    n = it->second.second;
    return p != nullptr;
}

static FILE *g_file;
static int g_pipe[2] = {-1, -1};
static std::mutex g_log_lock;
static const long kLogMost = 4 << 20;

// what was written to stderr, line by line, into speed.log and Android's log
static void log_thread()
{
    char buf[4096];
    std::string line;
    for (;;) {
        const ssize_t got = read(g_pipe[0], buf, sizeof buf);
        if (got <= 0) return;
        std::lock_guard<std::mutex> hold(g_log_lock);
        for (ssize_t i = 0; i < got; i++) {
            if (buf[i] != '\n') {
                line += buf[i];
                continue;
            }
            __android_log_write(ANDROID_LOG_INFO, "hp2", line.c_str());
            if (g_file && ftell(g_file) < kLogMost) fprintf(g_file, "%s\n", line.c_str());
            line.clear();
        }
        if (g_file) fflush(g_file);
    }
}

// a fault: its signal and address in the log, then the handler that was there before (debuggerd's: the tombstone, the backtrace)
static struct sigaction g_old_sa[32];
static void crash_to_log(int sig, siginfo_t *info, void *uc)
{
    char text[128];
    const int n = snprintf(text, sizeof text, "crash: signal %d at %p\n", sig, info ? info->si_addr : nullptr);
    if (g_file) {
        fwrite(text, 1, n, g_file);
        fflush(g_file);
    }
    __android_log_write(ANDROID_LOG_FATAL, "hp2", text);
    const struct sigaction &old = g_old_sa[sig & 31];
    if (old.sa_flags & SA_SIGINFO) {
        if (old.sa_sigaction) {
            old.sa_sigaction(sig, info, uc);
            return;
        }
    } else if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN) {
        old.sa_handler(sig);
        return;
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

void host_log_start(bool wanted)
{
    if (!wanted) {
        if (freopen("/dev/null", "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);
        return;
    }
    const std::string dir = host_exe_dir();
    rename((dir + "speed.log").c_str(), (dir + "speed_prev.log").c_str());
    g_file = fopen((dir + "speed.log").c_str(), "w");
    if (pipe(g_pipe) == 0) {
        dup2(g_pipe[1], 2);
        setvbuf(stderr, nullptr, _IONBF, 0);
        std::thread(log_thread).detach();
    }
    struct sigaction sa = {};
    sa.sa_sigaction = crash_to_log;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(sig, &sa, &g_old_sa[sig & 31]);
}

void host_log_flush()
{
    fflush(stderr);
    usleep(30000);                      // the log's thread takes what is in the pipe
    std::lock_guard<std::mutex> hold(g_log_lock);
    if (g_file) fflush(g_file);
}

void host_log_close()
{
    host_log_flush();
    std::lock_guard<std::mutex> hold(g_log_lock);
    if (g_file) fclose(g_file);
    g_file = nullptr;
}

void host_fatal(const std::string &msg)
{
    fprintf(stderr, "%s\n", msg.c_str());
    host_log_flush();
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Need for Speed: Hot Pursuit 2", msg.c_str(), nullptr);
}
