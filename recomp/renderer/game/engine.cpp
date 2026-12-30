#include "game/engine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "core/image.h"
#include "core/jobs.h"
#include "core/log.h"
#include "core/pace.h"
#include "game/game.h"
#include "game/screen.h"
#include "game/views.h"
#include "host.h"
#include "native.h"
#include "stall.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace game {
namespace {

using Clock = std::chrono::steady_clock;

double seconds_now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

// Says it and ends the program: without a renderer there is nothing to go on with.
[[noreturn]] void give_up(const std::string &message)
{
    core::log_error("{}", message);
    host_fatal(message);
    ExitProcess(1);
}

std::atomic<int> g_photos_written;      // photographs that are being made files of

struct Given {                          // a step
    render::Frame frame;
    std::vector<Change> changes;
    double begin = 0, length = 1.0 / 60;                    // when it begins to be shown, and for how long
    bool race = false;                                      // of a race, not of the menus
    bool for_photo = false;                                 // made after a photograph was asked for: nothing of the port's is written on it
};
constexpr std::size_t kAhead = 3;                           // steps that may wait to be shown

// How evenly things move from picture to picture, for the log.
class Evenness {
public:
    void note(double at, double now)                        // steps shown so far, with the part of the last one
    {
        if (now - last_ < 0.5 && at > at_) ways_.push_back(at - at_), longest_ = std::max(longest_, now - last_);
        if (ways_.empty()) since_ = now;
        at_ = at, last_ = now;
        if (now - since_ < 10 || ways_.size() < 200) return;
        std::sort(ways_.begin(), ways_.end());
        const double pictures = static_cast<double>(ways_.size()), middle = std::max(ways_[ways_.size() / 2], 1e-6);
        core::log_info("pace: {:.1f} pictures a second; a picture moves things by {:.2f}..{:.2f} of the usual way, at most {:.2f}; the longest wait for one {:.0f} ms", pictures / (now - since_),
                       ways_[ways_.size() / 20] / middle, ways_[ways_.size() * 19 / 20] / middle, ways_.back() / middle, longest_ * 1000);
        ways_.clear();
        since_ = now, longest_ = 0;
    }

private:
    std::vector<double> ways_;
    double at_ = 0, last_ = 0, since_ = 0, longest_ = 0;
};

render::Quality quality(int level) { return level <= 0 ? render::Quality::low : level == 1 ? render::Quality::medium : render::Quality::high; }

// The menus' rows as the renderer has them. The menus and their showrooms are without what the port adds to a race: the glow, the shade in
// corners, the lights past white of an HDR screen.
render::RenderSettings settings_now(int window_width, int window_height, bool race)
{
    render::RenderSettings s;
    float scale = static_cast<float>(g_cfg.render_scale) / 100;
    if (g_cfg.fullscreen && g_cfg.fs_w > 0 && g_cfg.fs_h > 0 && window_width > 0) scale *= static_cast<float>(g_cfg.fs_h) / static_cast<float>(window_height);
    s.resolution_scale = std::clamp(scale, 0.1f, 2.0f);
    s.vsync = g_cfg.vsync != 0;
    s.antialiasing = g_cfg.aa_mode == 3 ? render::Antialiasing::taa : g_cfg.aa_mode ? render::Antialiasing::smaa : render::Antialiasing::off;
    s.fine_edges = g_cfg.aa_level >= 4;
    s.sharpness = g_cfg.taa_sharpness == 2 ? 0.8f : g_cfg.taa_sharpness == 1 ? 0.5f : 0.0f;
    s.filter = g_cfg.aniso < 0 ? render::TextureFilter::nearest : g_cfg.aniso == 0 ? render::TextureFilter::own : render::TextureFilter::smooth;
    s.anisotropy = std::max(g_cfg.aniso, 1);
    s.ambient_occlusion = g_cfg.ao && race ? render::Quality::high : render::Quality::off;
    s.occlusion_strength = std::clamp(static_cast<float>(g_cfg.ao_strength) / 100, 0.1f, 3.0f);
    s.shadow_softness = std::clamp(static_cast<float>(g_cfg.shadow_softness) / 100, 0.25f, 2.0f);
    s.shadows = g_cfg.shadows == 0 ? render::Quality::off : g_cfg.shadows == 4 ? render::Quality::low : g_cfg.shadows == 1 ? render::Quality::medium : render::Quality::high;
    s.reflections = quality(g_cfg.reflections == 3 ? 0 : g_cfg.reflections);
    s.particles = g_cfg.particles == 2 ? render::Quality::medium : g_cfg.particles ? render::Quality::high : render::Quality::low;
    s.bloom = g_cfg.bloom && race ? static_cast<float>(g_cfg.bloom_strength) / 100 : 0;
    s.brightness = static_cast<float>(g_cfg.brightness) / 100;
    s.contrast = static_cast<float>(g_cfg.contrast) / 100;
    s.gamma = static_cast<float>(g_cfg.gamma) / 100;
    // Colors (recomp/runtime/shaders/native_grade.frag): Vivid, Warm, Cold
    if (g_cfg.colour == 1) s.saturation = 1.23f, s.contrast_after = 1.046f;
    if (g_cfg.colour == 2) s.red = 1.06f, s.blue = 0.88f;
    if (g_cfg.colour == 3) s.red = 0.90f, s.green = 0.98f, s.blue = 1.08f;
    if (const ScreenLight light = screen_light(); g_cfg.hdr && light.hdr) s.hdr = true, s.hdr_paper_white = light.white, s.hdr_peak = light.peak;
    s.past_white = race;
    return s;
}

class Engine {
public:
    Engine() : thread_([this] { run(); })
    {
        std::unique_lock hold(mutex_);
        changed_.wait(hold, [this] { return ready_ || !trouble_.empty(); });
        if (!trouble_.empty()) give_up("The picture could not be set up:\n" + trouble_ + "\nA newer driver of the graphics card may help.");
        if (api_ == chosen_api()) return;
        g_cfg.renderer = api_ == render::CardApi::direct3d11 ? 1 : 0;                              // what did not start is not tried each time
        pc_config_save();
    }

    render::Renderer &renderer() { return *renderer_; }
    render::CardApi api() const { return api_; }
    int vulkan_works() const { return vulkan_works_; }      // 1 yes, 0 no, -1 not known yet
    core::JobPool &jobs() { return jobs_; }
    WindowSize window() const { return {width_.load(), height_.load()}; }
    int pictures_a_second() const { return a_second_; }

    void give(render::Frame &&frame, std::vector<Change> &&changes)
    {
        const std::size_t room = pc_picture_rate() > 60 ? kAhead : 1;
        std::unique_lock hold(mutex_);
        changed_.wait(hold, [&] { return given_.size() < room; });
        const double step = frame.seconds - frame.previous_seconds, usual = step > 0.001 && step < 0.1 ? step : 1.0 / 60;
        const double begin = step_clock_.begin(seconds_now(), usual);
        given_.push_back({std::move(frame), std::move(changes), begin, step_clock_.length(), pc_racing(), photo_busy()});
        changed_.notify_all();
    }

    void ask_photo(std::wstring path)
    {
        std::lock_guard hold(photo_);
        photo_path_ = std::move(path);
        const app::PictureBox box = picture_now();          // asked by the game's thread
        const WindowSize w = window();
        const auto part = [](int a, int whole) { return static_cast<float>(a) / static_cast<float>(std::max(whole, 1)); };
        photo_part_ = {{part(box.left, w.width), part(box.top, w.height)}, {part(box.left + box.width, w.width), part(box.top + box.height, w.height)}};
    }
    bool photo_busy()
    {
        std::lock_guard hold(photo_);
        return !photo_path_.empty();
    }

private:
    void look_at_window()
    {
        RECT r{};
        HWND w = static_cast<HWND>(window_handle());
        if (!w || IsIconic(w) || !GetClientRect(w, &r)) r = {};
        const int width = r.right - r.left, height = r.bottom - r.top;
        if (width == given_width_ && height == given_height_) return;
        renderer_->resize(given_width_ = width, given_height_ = height);        // nothing while it is minimised
        if (width > 0 && height > 0) width_ = width, height_ = height;
    }

    bool make()
    {
        for (int tries = 0; !window_handle() && tries < 2000; ++tries) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        RECT r{};
        GetClientRect(static_cast<HWND>(window_handle()), &r);
        width_ = std::max<int>(r.right, 16), height_ = std::max<int>(r.bottom, 16);
        render::RendererSetup setup;
        setup.window = {core::WindowSystem::windows, GetModuleHandleW(nullptr), window_handle()};
        setup.width = given_width_ = width_, setup.height = given_height_ = height_;
        setup.jobs = &jobs_;
        setup.cache_folder = std::filesystem::path(host_exe_dir()) / "cache";
        setup.counts_draws = g_cfg.card_counts_draws != 0;
        setup.settings = settings_ = settings_now(width_, height_, false);
        std::string trouble;
        auto made = start(setup, trouble);
        std::lock_guard hold(mutex_);
        if (made) renderer_ = std::move(made), ready_ = true;
        else trouble_ = trouble;
        changed_.notify_all();
        return ready_;
    }

    static render::CardApi chosen_api() { return g_cfg.renderer == 1 ? render::CardApi::direct3d11 : render::CardApi::vulkan; }

    // By the renderer of the settings on their card, else by the other one; the card may be gone since it was chosen: then on any.
    std::unique_ptr<render::Renderer> start(render::RendererSetup &setup, std::string &trouble)
    {
        const render::CardApi chosen = chosen_api(), other = chosen == render::CardApi::vulkan ? render::CardApi::direct3d11 : render::CardApi::vulkan;
        std::vector<std::string> cards{""};
        if (g_cfg.gpu[0] != 0) cards.insert(cards.begin(), g_cfg.gpu);
        for (const std::string &card : cards) {
            trouble.clear();
            for (const render::CardApi api : {chosen, other}) {
                setup.gpu = card, setup.api = api;
                const char *const name = api == render::CardApi::vulkan ? "Vulkan" : "Direct3D 11";
                auto made = render::Renderer::create(setup);
                if (made) {
                    core::log_info("the game is drawn with {}", name);
                    api_ = api;
                    if (api == render::CardApi::vulkan) vulkan_works_ = 1;
                    else if (chosen == render::CardApi::vulkan) vulkan_works_ = 0;
                    else look_for_vulkan();
                    return std::move(*made);
                }
                core::log_error("{} does not start: {}", name, made.error());
                trouble += std::string(name) + ": " + made.error() + "\n";
            }
        }
        return nullptr;
    }

    // For the menu's list of renderers; beside the game, as a driver may take a second to be loaded.
    void look_for_vulkan()
    {
        std::thread([this] {
            const auto cards = render::list_devices(render::CardApi::vulkan);
            vulkan_works_ = cards && std::ranges::any_of(*cards, [](const render::DeviceInfo &c) { return c.lacks.empty(); }) ? 1 : 0;
        }).detach();
    }

    // The picture is read here and made a file on a thread of its own: that takes a second or two, and the game goes on.
    void take_photo()
    {
        std::wstring path;
        render::Rect part;
        {
            std::lock_guard hold(photo_);
            path = photo_path_, part = photo_part_;
        }
        if (path.empty()) return;
        if (auto picture = renderer_->read_photo(part)) {
            ++g_photos_written;
            std::thread([file = std::filesystem::path(path), whole = std::move(*picture)] {
                std::error_code ignored;
                std::filesystem::create_directories(file.parent_path(), ignored);
                const bool saved = core::write_png(file, whole);
                core::log_info("photo: {} {}", saved ? "saved" : "NOT saved", file.filename().string());
                --g_photos_written;
            }).detach();
        } else {
            core::log_error("photo: {}", picture.error());
        }
        std::lock_guard hold(photo_);
        if (photo_path_ == path) photo_path_.clear();
    }

    // How long after a picture the next one is begun. Where the screen's own refresh is to pace them, a little sooner than that: a wait as long
    // as the refresh would miss one now and then.
    double apart()
    {
        const int rate = pc_picture_rate();
        if (const double now = seconds_now(); now - screen_asked_ > 1) {
            screen_asked_ = now;
            MONITORINFOEXW monitor{};
            monitor.cbSize = sizeof monitor;
            DEVMODEW mode{};
            mode.dmSize = sizeof mode;
            const bool known = GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(window_handle()), MONITOR_DEFAULTTONEAREST), &monitor) &&
                               EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode);
            screen_rate_ = known ? static_cast<int>(mode.dmDisplayFrequency) : 0;
        }
        return (settings_.vsync && std::abs(rate - screen_rate_) <= 1 ? 0.97 : 1.0) / rate;
    }

    // Until the time a picture is due: sleeps the most of it, the rest by the clock.
    void wait_until(double due)
    {
        if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
        const double left = due - seconds_now();
        if (left <= 0) return;
        if (timer_ && left > 0.0008) {
            LARGE_INTEGER t;
            t.QuadPart = -static_cast<long long>((left - 0.0005) * 1e7);
            if (SetWaitableTimer(timer_, &t, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer_, 100);
        }
        while (seconds_now() < due) YieldProcessor();
    }

    void end_if_lost()
    {
        if (renderer_->lost()) give_up(g_cfg.log ? "The graphics card stopped answering.\nrender.log beside the game says more." : "The graphics card stopped answering.");
    }

    void draw(float fraction)
    {
        const auto result = renderer_->draw(fraction);
        end_if_lost();
        if (result == render::DrawResult::skipped) std::this_thread::sleep_for(std::chrono::milliseconds(8));
        else {
            stall_frame();
            if (for_photo_) take_photo(), end_if_lost();
            ++counted_;
            if (const double now = seconds_now(); now - counted_since_ >= 0.5) {
                a_second_ = static_cast<int>(counted_ / (now - counted_since_) + 0.5);
                counted_ = 0, counted_since_ = now;
            }
        }
    }

    void run()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        stall_render_thread();
        if (!make()) return;
        core::PictureClock pictures;
        Evenness evenness;
        double begin = 0, length = 1.0 / 60, due = 0, steps = 0;        // of the step on the screen
        bool any = false;
        std::vector<Given> taken;
        for (;;) {
            const bool between = pc_picture_rate() > 60;
            double shown = 0;
            if (between && any) {
                due = std::max(due + apart(), seconds_now() - 0.002);
                wait_until(due);
                shown = pictures.next(seconds_now());
            }
            taken.clear();
            {
                std::unique_lock hold(mutex_);
                if (!between || !any) changed_.wait(hold, [this] { return !given_.empty(); });
                while (!given_.empty() && (!between || !any || given_.front().begin <= shown)) {
                    taken.push_back(std::move(given_.front()));
                    given_.pop_front();
                }
                if (!taken.empty()) changed_.notify_all();
            }
            if (!taken.empty()) {
                const Given &last = taken.back();
                look_at_window();
                if (const auto wanted = settings_now(width_, height_, last.race); wanted != settings_) renderer_->set_settings(settings_ = wanted);
                // of steps that came due together only the last is seen; what they change is changed all the same
                for (const Given &g : taken)
                    for (const Change &change : g.changes) change(*renderer_);
                if (const auto fine = renderer_->submit(last.frame); !fine) {
                    if (told_ != fine.error()) core::log_error("a frame was not taken: {}", told_ = fine.error());
                    end_if_lost();
                    continue;
                }
                begin = last.begin, length = last.length;
                for_photo_ = last.for_photo;
                steps += static_cast<double>(taken.size());
                any = true;
            }
            if (!between) {
                draw(1);
                continue;
            }
            const double part = std::clamp((shown - begin) / length, 0.0, 1.0);
            evenness.note(steps + part, seconds_now());
            draw(static_cast<float>(part));
        }
    }

    core::JobPool jobs_{std::max(2u, std::thread::hardware_concurrency() / 2)};
    std::unique_ptr<render::Renderer> renderer_;
    render::CardApi api_ = render::CardApi::vulkan;
    std::atomic<int> vulkan_works_ = -1;
    render::RenderSettings settings_;
    std::mutex mutex_, photo_;
    std::condition_variable changed_;
    std::deque<Given> given_;
    core::StepClock step_clock_;        // of the game's thread
    std::string trouble_, told_;
    std::wstring photo_path_;
    std::atomic<int> width_ = 0, height_ = 0, a_second_ = 0;
    render::Rect photo_part_{{0, 0}, {1, 1}};           // of the window: the picture without the black round it
    bool for_photo_ = false;            // the step on the screen is Given::for_photo
    int given_width_ = 0, given_height_ = 0;            // to the renderer; 0: the window is minimised
    int counted_ = 0, screen_rate_ = 0;
    double counted_since_ = 0, screen_asked_ = 0;
    HANDLE timer_ = nullptr;
    bool ready_ = false;
    std::thread thread_;                // last: it runs from the moment it is made
};

Engine &the_engine()
{
    static Engine *e = [] {
        if (g_cfg.log) core::open_log(std::filesystem::path(host_exe_dir()) / "render.log");       // Extras, Logs
        return new Engine;              // for as long as the program runs: its end is ExitProcess, not this thread's
    }();
    return *e;
}

std::atomic<bool> g_started;

} // namespace

render::Renderer &engine()
{
    g_started = true;
    return the_engine().renderer();
}
void engine_give(render::Frame &&frame, std::vector<Change> &&changes)
{
    stall_step();
    the_engine().give(std::move(frame), std::move(changes));
}
core::JobPool &engine_jobs() { return the_engine().jobs(); }
int engine_pictures_a_second() { return g_started ? the_engine().pictures_a_second() : 0; }
WindowSize engine_window() { return g_started ? the_engine().window() : WindowSize{}; }

} // namespace game

// ---- what the menus and Photo Mode ask of a renderer ---------------------------------------------------------------------------------

int native_vk_width43() { return static_cast<int>(static_cast<float>(game::engine_window().height) * 4 / 3 + 0.5f); }
bool native_vk_limits(int &aniso)
{
    aniso = 16;
    return true;
}
int native_vk_works() { return game::g_started ? game::the_engine().vulkan_works() : -1; }
bool native_vk_d3d11() { return game::g_started && game::the_engine().api() == render::CardApi::direct3d11; }
int native_vk_check_run() { return -1; }
void native_vk_cache_exit()             // the program ends: a photograph just taken is written first
{
    for (int waited = 0; game::g_photos_written > 0 && waited < 3000; waited += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}
bool native_hdr_display() { return game::screen_in_hdr(); }
void native_vk_gpus(std::vector<std::string> &names, std::string &now)
{
    names.clear();
    if (const auto all = render::list_devices(native_vk_d3d11() ? render::CardApi::direct3d11 : render::CardApi::vulkan))
        for (const auto &d : *all)
            if (d.lacks.empty()) names.push_back(d.name);
    now = game::g_started ? game::engine().device().name : "";
}
void native_photo_shot(const std::wstring &path) { game::the_engine().ask_photo(path); }
bool native_photo_busy() { return game::the_engine().photo_busy(); }
void native_photo_cancel() { game::the_engine().ask_photo({}); }
