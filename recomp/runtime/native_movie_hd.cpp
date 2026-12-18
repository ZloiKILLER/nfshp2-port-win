// Movies in a larger picture (2026-12-04, the user: "есть идея сделать апскейл видео, как минимум интро от EA", then "ИИ апскейл").
//
// data\replace\movies\<NAME>.mp4 (with HP2_REPLACE=<folder>: <folder>\movies) is shown in place of the disc's ...\<NAME>.AVI, frame
// for frame. The game plays its own movie as always: its sound, its clock, its skip. Where it makes a frame into the movie's texture
// (native_movie.cpp, ToImage), the port notes the frame's number, and when that texture is drawn (native_tex.cpp) it takes the same
// frame of the MP4 in its place: a whole multiple of the disc's size (work/moviehd: Real-ESRGAN x4plus, 512 x 256 -> 2048 x 1024).
// Windows' Media Foundation decodes it (H.264 in MP4) on a thread of its own, a frame ahead of the game (Android: the phone's decoder, AMediaCodec). A frame of the MP4 is
// found by its time: frame n starts n / fps after the first. No MP4, an MP4 that will not open, or one of another shape: the disc's picture.
//
// The window round the 4:3 picture (native_vk.cpp, blit_to_window) is white while EALOGO_* plays: the user's "since the movie is
// white, keep it 4:3 and colour the black bars the same shade", then "leave the white background only for the intro movie". By the
// movie's name, whether or not it has an MP4. (The EA logo's own MP4 was made and shown, then put away on his word, 2026-12-04:
// work/parked/moviehd; the tools are in work/moviehd.)
#include "movie_hd.h"

#include "host.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#else
// Android: the NDK's media (AMediaExtractor finds the H.264 track, AMediaCodec decodes it: the phone's own decoder), its YUV made
// into the same picture Media Foundation gives on Windows
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace {

// the movie's name: the file's, without its folders and its extension, lower case ("cdrom0:\MOVIES\INTRO\EALOGO_EN.AVI;1" -> ealogo_en)
std::string movie_key(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    std::string key;
    for (const char *p = base; *p && *p != '.' && *p != ';'; p++) key += (char)tolower((unsigned char)*p);
    return key;
}

// the MP4 for a movie, by its name: empty when there is none
std::string find_file(const std::string &key)
{
    static std::unordered_map<std::string, std::string> files;
    static bool scanned;
    if (!scanned) {
        scanned = true;
        const char *env = getenv("HP2_REPLACE");
        const fs::path dir = (env && *env ? fs::path(env) : fs::path(host_exe_dir()) / "data" / "replace") / "movies";
        std::error_code ec;
        if (fs::is_directory(dir, ec))
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                std::string ext = it->path().extension().string();
                for (char &ch : ext) ch = (char)tolower((unsigned char)ch);
                if (!it->is_regular_file(ec) || ext != ".mp4") continue;
                std::string stem = it->path().stem().string();
                for (char &ch : stem) ch = (char)tolower((unsigned char)ch);
                files[stem] = it->path().string();
            }
        if (!files.empty()) fprintf(stderr, "moviehd: %zu movies in a larger picture\n", files.size());
    }
    auto found = files.find(key);
    return found == files.end() ? std::string() : found->second;
}

#ifdef _WIN32
// Media Foundation from its DLLs when a movie needs it: Windows' N editions have none without their Media Feature Pack, and the exe
// has to start there all the same (bound to them, it would not)
struct Mf {
    HRESULT(WINAPI *Startup)(ULONG, DWORD) = nullptr;
    HRESULT(WINAPI *Shutdown)() = nullptr;
    HRESULT(WINAPI *CreateAttributes)(IMFAttributes **, UINT32) = nullptr;
    HRESULT(WINAPI *CreateMediaType)(IMFMediaType **) = nullptr;
    HRESULT(WINAPI *CreateSourceReaderFromURL)(LPCWSTR, IMFAttributes *, IMFSourceReader **) = nullptr;
    bool ok = false;
};

const Mf &mf()
{
    static Mf f;
    static bool tried;
    if (tried) return f;
    tried = true;
    HMODULE plat = LoadLibraryW(L"mfplat.dll"), rw = LoadLibraryW(L"mfreadwrite.dll");
    if (plat && rw) {
        f.Startup = (decltype(f.Startup))(void *)GetProcAddress(plat, "MFStartup");
        f.Shutdown = (decltype(f.Shutdown))(void *)GetProcAddress(plat, "MFShutdown");
        f.CreateAttributes = (decltype(f.CreateAttributes))(void *)GetProcAddress(plat, "MFCreateAttributes");
        f.CreateMediaType = (decltype(f.CreateMediaType))(void *)GetProcAddress(plat, "MFCreateMediaType");
        f.CreateSourceReaderFromURL = (decltype(f.CreateSourceReaderFromURL))(void *)GetProcAddress(rw, "MFCreateSourceReaderFromURL");
    }
    f.ok = f.Startup && f.Shutdown && f.CreateAttributes && f.CreateMediaType && f.CreateSourceReaderFromURL;
    if (!f.ok) fprintf(stderr, "moviehd: no Media Foundation in this Windows: the disc's pictures\n");
    return f;
}

template <typename T> void release(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}
#endif

// One movie's MP4, open while the game plays that movie.
struct Hd {
    std::string key, file;
    int game_w = 0, game_h = 0;
    bool flipped = false;

    std::mutex m;
    std::condition_variable cv;
    int want = -1;                                      // the frame the game is at
    std::map<int, std::vector<uint32_t>> ready;         // frames decoded (empty: the MP4 has none such)
    bool failed = false, quit = false;
    int w = 0, h = 0;                                   // the MP4's size
    std::thread th;

    // the reader's, on the thread alone
    double fps = 30.0;
    int last = -1;                                      // the frame the reader gave last
    long long base = -1;                                // the time of the file's first frame: frame n is n / fps after it (the MP4s
                                                        // of Windows' own encoder start a frame late)
#ifdef _WIN32
    IMFSourceReader *rd = nullptr;
    LONG stride = 0;
#else
    AMediaExtractor *ex = nullptr;
    AMediaCodec *codec = nullptr;
    int fd = -1;
    bool input_done = false;
    int32_t color = 0, stride = 0, slice = 0;           // the decoder's output: its colour format, row and plane heights
    int32_t crop_x = 0, crop_y = 0;
#endif

    ~Hd()
    {
        {
            std::lock_guard<std::mutex> hold(m);
            quit = true;
        }
        cv.notify_all();
        if (th.joinable()) th.join();
    }

#ifdef _WIN32
    bool open()
    {
        IMFAttributes *at = nullptr;
        IMFMediaType *type = nullptr, *cur = nullptr;
        HRESULT hr = mf().CreateAttributes(&at, 1);
        if (SUCCEEDED(hr)) hr = at->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        const std::wstring wfile = fs::path(file).wstring();
        if (SUCCEEDED(hr)) hr = mf().CreateSourceReaderFromURL(wfile.c_str(), at, &rd);
        if (SUCCEEDED(hr)) hr = rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        if (SUCCEEDED(hr)) hr = rd->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
        if (SUCCEEDED(hr)) hr = mf().CreateMediaType(&type);
        if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(hr)) hr = type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (SUCCEEDED(hr)) hr = rd->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, type);
        if (SUCCEEDED(hr)) hr = rd->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur);
        UINT32 uw = 0, uh = 0, num = 0, den = 0;
        if (SUCCEEDED(hr)) hr = MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &uw, &uh);
        if (SUCCEEDED(hr) && SUCCEEDED(MFGetAttributeRatio(cur, MF_MT_FRAME_RATE, &num, &den)) && num && den) fps = (double)num / den;
        if (SUCCEEDED(hr)) {
            UINT32 s = 0;
            stride = SUCCEEDED(cur->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)) ? (LONG)(INT32)s : (LONG)uw * 4;
        }
        release(cur);
        release(type);
        release(at);
        if (FAILED(hr)) {
            fprintf(stderr, "moviehd: %s does not open (0x%08lx)\n", file.c_str(), (unsigned long)hr);
            return false;
        }
        const int k = game_w ? (int)uw / game_w : 0;
        if (k < 1 || (int)uw != k * game_w || (int)uh != k * game_h) {
            fprintf(stderr, "moviehd: %s is %ux%u, it has to be a whole multiple of %dx%d\n", file.c_str(), uw, uh, game_w, game_h);
            return false;
        }
        w = (int)uw, h = (int)uh;
        fprintf(stderr, "moviehd: %s: %dx%d at %.3f a second in place of %dx%d\n", key.c_str(), w, h, fps, game_w, game_h);
        return true;
    }

    // frame n of the MP4 (or the first after it, should the MP4 not have it), in the texture's byte order, alpha 0
    bool read(int n, std::vector<uint32_t> &out)
    {
        if (n <= last) {        // back: from the start (the movie played again)
            PROPVARIANT v;
            PropVariantInit(&v);
            v.vt = VT_I8;
            v.hVal.QuadPart = 0;
            const HRESULT hr = rd->SetCurrentPosition(GUID_NULL, v);
            PropVariantClear(&v);
            if (FAILED(hr)) return false;
            last = -1;
            base = -1;
        }
        for (;;) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample *s = nullptr;
            const HRESULT hr = rd->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &s);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                release(s);
                return false;
            }
            if (!s) continue;
            if (base < 0) base = ts;
            const int at = (int)std::llround((double)(ts - base) * fps / 1e7);
            last = at;
            if (at < n) {
                release(s);
                continue;
            }
            IMFMediaBuffer *b = nullptr;
            BYTE *p = nullptr;
            DWORD most = 0, len = 0;
            bool ok = SUCCEEDED(s->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&p, &most, &len));
            const size_t row = (size_t)std::labs(stride);
            ok = ok && row >= (size_t)w * 4 && len >= row * h;
            if (ok) {
                out.resize((size_t)w * h);
                for (int y = 0; y < h; y++) {
                    // a negative stride: the buffer's rows from the bottom up
                    const BYTE *src = p + (stride >= 0 ? (size_t)y : (size_t)(h - 1 - y)) * row;
                    uint32_t *dst = &out[(size_t)(flipped ? h - 1 - y : y) * w];
                    for (int x = 0; x < w; x++, src += 4) dst[x] = (uint32_t)src[2] | (uint32_t)src[1] << 8 | (uint32_t)src[0] << 16;
                }
            }
            if (p) b->Unlock();
            release(b);
            release(s);
            return ok;
        }
    }

    void run()
    {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool started = mf().ok && SUCCEEDED(mf().Startup(MF_VERSION, MFSTARTUP_FULL));
        const bool ok = started && open();
        {
            std::lock_guard<std::mutex> hold(m);
            failed = !ok;
        }
        cv.notify_all();
        while (ok) {
            int n;
            {
                std::unique_lock<std::mutex> hold(m);
                // the game's frame, then the next, ahead of it
                cv.wait(hold, [&] { return quit || (want >= 0 && (!ready.count(want) || !ready.count(want + 1))); });
                if (quit) break;
                n = ready.count(want) ? want + 1 : want;
                for (auto it = ready.begin(); it != ready.end() && it->first < want;) it = ready.erase(it);
            }
            std::vector<uint32_t> px;
            const bool got = read(n, px);
            {
                std::lock_guard<std::mutex> hold(m);
                ready[n] = got ? std::move(px) : std::vector<uint32_t>();
            }
            cv.notify_all();
        }
        release(rd);
        if (started) mf().Shutdown();
        if (SUCCEEDED(co)) CoUninitialize();
    }
#else
    bool open()
    {
        fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st = {};
        if (fd < 0 || fstat(fd, &st) != 0) {
            fprintf(stderr, "moviehd: %s does not open\n", file.c_str());
            return false;
        }
        ex = AMediaExtractor_new();
        if (AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) != AMEDIA_OK) {
            fprintf(stderr, "moviehd: %s: not a movie the phone reads\n", file.c_str());
            return false;
        }
        int32_t uw = 0, uh = 0;
        for (size_t i = 0, n = AMediaExtractor_getTrackCount(ex); i < n && !codec; i++) {
            AMediaFormat *f = AMediaExtractor_getTrackFormat(ex, i);
            const char *mime = nullptr;
            if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && mime && !strncmp(mime, "video/", 6)) {
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &uw);
                AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &uh);
                float rate = 0;
                int32_t irate = 0;
                if (AMediaFormat_getFloat(f, AMEDIAFORMAT_KEY_FRAME_RATE, &rate) && rate > 0) fps = rate;
                else if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, &irate) && irate > 0) fps = irate;
                AMediaExtractor_selectTrack(ex, i);
                codec = AMediaCodec_createDecoderByType(mime);
                if (codec && (AMediaCodec_configure(codec, f, nullptr, nullptr, 0) != AMEDIA_OK || AMediaCodec_start(codec) != AMEDIA_OK)) {
                    AMediaCodec_delete(codec);
                    codec = nullptr;
                }
            }
            AMediaFormat_delete(f);
        }
        if (!codec) {
            fprintf(stderr, "moviehd: %s: no video the phone decodes\n", file.c_str());
            return false;
        }
        const int k = game_w ? uw / game_w : 0;
        if (k < 1 || uw != k * game_w || uh != k * game_h) {
            fprintf(stderr, "moviehd: %s is %dx%d, it has to be a whole multiple of %dx%d\n", file.c_str(), uw, uh, game_w, game_h);
            return false;
        }
        w = uw, h = uh;
        stride = uw, slice = uh;
        fprintf(stderr, "moviehd: %s: %dx%d at %.3f a second in place of %dx%d\n", key.c_str(), w, h, fps, game_w, game_h);
        return true;
    }

    void output_format()
    {
        AMediaFormat *f = AMediaCodec_getOutputFormat(codec);
        AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &color);
        if (!AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_STRIDE, &stride) || stride < w) stride = w;
        if (!AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &slice) || slice < h) slice = h;
        int32_t l = 0, t = 0, r = 0, b = 0;
        if (AMediaFormat_getRect(f, AMEDIAFORMAT_KEY_DISPLAY_CROP, &l, &t, &r, &b)) crop_x = l, crop_y = t;
        AMediaFormat_delete(f);
    }

    // a decoded frame (YUV 4:2:0, planar 19 or two-plane 21, the decoder's choice) into the texture's order, as Windows gives it:
    // studio-range BT.709 for a picture of HD size, BT.601 below
    void to_rgb(const uint8_t *p, size_t len, std::vector<uint32_t> &out) const
    {
        const bool planar = color == 19;            // COLOR_FormatYUV420Planar; else two-plane (21 and the vendors' alike)
        const size_t ys = (size_t)stride * slice;
        const size_t need = ys + (size_t)(stride / 2) * (slice / 2) * 2;
        if (len < need) return;
        const bool hd = h >= 720;
        const int kr = hd ? 459 : 409, kgu = hd ? 55 : 100, kgv = hd ? 136 : 208, kb = hd ? 541 : 516;     // x256
        out.resize((size_t)w * h);
        for (int y = 0; y < h; y++) {
            const int sy = y + crop_y;
            const uint8_t *yr = p + (size_t)sy * stride + crop_x;
            const uint8_t *ur, *vr;
            if (planar) {
                ur = p + ys + (size_t)(sy / 2) * (stride / 2) + crop_x / 2;
                vr = ur + (size_t)(stride / 2) * (slice / 2);
            } else {
                ur = p + ys + (size_t)(sy / 2) * stride + (crop_x & ~1);
                vr = ur + 1;
            }
            uint32_t *dst = &out[(size_t)(flipped ? h - 1 - y : y) * w];
            for (int x = 0; x < w; x++) {
                const int c = (yr[x] - 16) * 298;
                const int d = (planar ? ur[x / 2] : ur[(x / 2) * 2]) - 128, e = (planar ? vr[x / 2] : vr[(x / 2) * 2]) - 128;
                auto clamp = [](int v) { v = (v + 128) >> 8; return (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
                dst[x] = clamp(c + kr * e) | clamp(c - kgu * d - kgv * e) << 8 | clamp(c + kb * d) << 16;
            }
        }
    }

    // the frame decoded past a gap of the MP4's (its time a frame or more on from the one asked for): it answers for the frames
    // before it too, so that a gap is not taken for the movie going back
    int asked = -1, keep_at = -1;
    std::vector<uint32_t> keep;

    bool read(int n, std::vector<uint32_t> &out)
    {
        if (keep_at >= 0 && n <= keep_at && n > asked) {
            asked = n;
            out = keep;
            return !out.empty();
        }
        if (n <= last) {        // back: from the start (the movie played again)
            AMediaExtractor_seekTo(ex, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
            AMediaCodec_flush(codec);
            input_done = false;
            last = -1;
            base = -1;
            asked = keep_at = -1;
        }
        for (int idle = 0; idle < 400;) {
            if (!input_done) {
                const ssize_t in = AMediaCodec_dequeueInputBuffer(codec, 2000);
                if (in >= 0) {
                    size_t cap = 0;
                    uint8_t *buf = AMediaCodec_getInputBuffer(codec, (size_t)in, &cap);
                    const ssize_t got = buf ? AMediaExtractor_readSampleData(ex, buf, cap) : -1;
                    if (got < 0) {
                        AMediaCodec_queueInputBuffer(codec, (size_t)in, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        input_done = true;
                    } else {
                        AMediaCodec_queueInputBuffer(codec, (size_t)in, 0, (size_t)got, (uint64_t)AMediaExtractor_getSampleTime(ex), 0);
                        AMediaExtractor_advance(ex);
                    }
                }
            }
            AMediaCodecBufferInfo info = {};
            const ssize_t o = AMediaCodec_dequeueOutputBuffer(codec, &info, 10000);
            if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                output_format();
                continue;
            }
            if (o < 0) {
                idle++;
                continue;
            }
            idle = 0;
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                AMediaCodec_releaseOutputBuffer(codec, (size_t)o, false);
                return false;
            }
            if (base < 0) base = info.presentationTimeUs;
            const int at = (int)std::llround((double)(info.presentationTimeUs - base) * fps / 1e6);
            last = at;
            if (at < n) {
                AMediaCodec_releaseOutputBuffer(codec, (size_t)o, false);
                continue;
            }
            if (!color) output_format();
            size_t cap = 0;
            const uint8_t *buf = AMediaCodec_getOutputBuffer(codec, (size_t)o, &cap);
            out.clear();
            if (buf) to_rgb(buf + info.offset, (size_t)info.size, out);
            AMediaCodec_releaseOutputBuffer(codec, (size_t)o, false);
            asked = n;
            if (at > n) keep_at = at, keep = out;
            else keep_at = -1;
            return !out.empty();
        }
        return false;           // the decoder gave nothing for 4 s and more
    }

    void run()
    {
        const bool ok = open();
        {
            std::lock_guard<std::mutex> hold(m);
            failed = !ok;
        }
        cv.notify_all();
        while (ok) {
            int n;
            {
                std::unique_lock<std::mutex> hold(m);
                cv.wait(hold, [&] { return quit || (want >= 0 && (!ready.count(want) || !ready.count(want + 1))); });
                if (quit) break;
                n = ready.count(want) ? want + 1 : want;
                for (auto it = ready.begin(); it != ready.end() && it->first < want;) it = ready.erase(it);
            }
            std::vector<uint32_t> px;
            const bool got = read(n, px);
            {
                std::lock_guard<std::mutex> hold(m);
                ready[n] = got ? std::move(px) : std::vector<uint32_t>();
            }
            cv.notify_all();
        }
        if (codec) AMediaCodec_stop(codec), AMediaCodec_delete(codec);
        if (ex) AMediaExtractor_delete(ex);
        if (fd >= 0) ::close(fd);
    }
#endif
};

std::mutex g_lock;                      // g_hd
std::unique_ptr<Hd> g_hd;
// the frame now shown: its colour texture's pixels and its planes, while its movie has a larger picture (0: none)
std::atomic<uint32_t> g_rgba{0}, g_y{0}, g_u{0}, g_v{0};
std::atomic<uint32_t> g_stamp{0};       // its frame, + 1
std::atomic<uint32_t> g_white_y{0};     // the EA logo's brightness plane now
std::atomic<uint32_t> g_white_seen{~0u}; // the last frame that drew it

void forget()
{
    g_rgba = 0, g_y = 0, g_u = 0, g_v = 0;
}

// the frame now shown, ready: g_lock held
bool frame_ready(Hd *hd, std::unique_lock<std::mutex> &hold_hd, std::vector<uint32_t> **px)
{
    const int n = (int)g_stamp - 1;
    // a frame ahead as a rule; a frame late at worst, then the disc's picture for it
    hd->cv.wait_for(hold_hd, std::chrono::milliseconds(250), [&] { return hd->failed || hd->ready.count(n); });
    auto found = hd->ready.find(n);
    if (found == hd->ready.end() || found->second.empty()) {
        static int said;
        if (!hd->failed && said++ < 10) fprintf(stderr, "moviehd: %s: frame %d not ready, the disc's picture\n", hd->key.c_str(), n);
        return false;
    }
    if (px) *px = &found->second;
    return true;
}

}  // namespace

void movie_hd_decoded(const char *path, int index, int w, int h, uint32_t rgba, bool flipped, uint32_t y, uint32_t u, uint32_t v)
{
    const std::string key = movie_key(path);
    // White round the picture in the frames that draw this movie's brightness plane (movie_white_seen): not by time, which blinked
    // at the start, where frames come late (the user, 2026-12-04: "видно мигание полос на старте"), nor until the next movie, which
    // blinked between the two ("некрасиво мигают полосы после окончания ролика")
    g_white_y = !key.compare(0, 6, "ealogo") ? y : 0;
    std::lock_guard<std::mutex> hold(g_lock);
    static std::string without;             // the movie playing now has no MP4 (said once)
    if (!g_hd && key == without) return;
    if (!g_hd || g_hd->key != key || g_hd->game_w != w || g_hd->game_h != h || g_hd->flipped != flipped) {
        forget();
        g_hd.reset();
        without.clear();
        const std::string file = index >= 0 && w > 0 && h > 0 ? find_file(key) : std::string();
        fprintf(stderr, "moviehd: %s (%s, %dx%d, from frame %d): %s\n", key.c_str(), path, w, h, index, file.empty() ? "the disc's picture" : file.c_str());
        if (file.empty()) {
            without = key;
            return;
        }
        auto hd = std::make_unique<Hd>();
        hd->key = key, hd->file = file, hd->game_w = w, hd->game_h = h, hd->flipped = flipped;
        Hd *p = hd.get();
        hd->th = std::thread([p] { p->run(); });
        g_hd = std::move(hd);
    }
    {
        std::lock_guard<std::mutex> hold_hd(g_hd->m);
        if (g_hd->failed) {
            forget();
            return;
        }
        g_hd->want = index;
    }
    g_hd->cv.notify_all();
    g_stamp = (uint32_t)index + 1;
    g_rgba = rgba, g_y = y, g_u = u, g_v = v;
}

uint32_t movie_hd_stamp(uint32_t image, MovieHdKind &kind)
{
    kind = MOVIE_HD_NONE;
    if (!image) return 0;
    if (image == g_rgba || image == g_y) kind = MOVIE_HD_PICTURE;
    else if (image == g_u || image == g_v) kind = MOVIE_HD_BLANK;
    else return 0;
    return g_stamp.load();
}

bool movie_hd_pixels(std::vector<uint32_t> &px, int &w, int &h, uint8_t alpha)
{
    std::lock_guard<std::mutex> hold(g_lock);
    Hd *hd = g_hd.get();
    if (!hd) return false;
    std::unique_lock<std::mutex> hold_hd(hd->m);
    std::vector<uint32_t> *src = nullptr;
    if (!frame_ready(hd, hold_hd, &src)) return false;
    px.resize(src->size());
    const uint32_t a = (uint32_t)alpha << 24;
    for (size_t i = 0; i < src->size(); i++) px[i] = (*src)[i] | a;
    w = hd->w, h = hd->h;
    return true;
}

bool movie_hd_ready()
{
    std::lock_guard<std::mutex> hold(g_lock);
    Hd *hd = g_hd.get();
    if (!hd) return false;
    std::unique_lock<std::mutex> hold_hd(hd->m);
    return frame_ready(hd, hold_hd, nullptr);
}

void movie_white_texture(uint32_t image, uint32_t frame)
{
    const uint32_t y = g_white_y.load(std::memory_order_relaxed);
    if (y && image == y) g_white_seen.store(frame, std::memory_order_relaxed);
}

bool movie_white_now(uint32_t frame)
{
    return g_white_y.load() && g_white_seen.load() == frame;
}
