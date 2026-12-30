#include "render/renderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <utility>

#include "core/big_block.h"
#include "core/log.h"
#include "render/card/card.h"
#include "render/card/level_check.h"
#include "render/diagnostics.h"
#include "render/packed_vertex.h"
#include "render/picture.h"
#include "render/stock.h"
#include "render/time_log.h"

namespace render {
namespace {

using Clock = std::chrono::steady_clock;

std::uint8_t byte_of_half(std::uint16_t h) { return static_cast<std::uint8_t>(std::clamp(from_half(h), 0.0f, 1.0f) * 255 + 0.5f); }

double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

struct NewVertices {
    std::shared_ptr<const StockDynamicMesh> mesh;
    std::uint32_t first = 0;
    std::vector<PackedVertex> vertices;
};
struct NewPixels {
    std::shared_ptr<const StockPicture> picture;
    std::vector<std::uint8_t> rgba;
};

} // namespace

struct Renderer::State {
    std::unique_ptr<Card> card;         // the first: everything below lives on it
    PictureFormats formats;
    std::shared_ptr<BufferPool> buffers;
    std::unique_ptr<Stock> stock;
    std::unique_ptr<PictureMaker> pictures;
    Window *window = nullptr;           // null: there is none
    bool past_white = false;            // the window shows more than white: pictures are drawn into `own_window` and laid from there
    std::shared_ptr<Image> own_window;  // drawn into instead, and for read_picture
    std::shared_ptr<Image> ungraded;    // before the player's own colours
    std::array<std::unique_ptr<DrawnFrame>, 2> frames;
    std::size_t next = 0;
    std::array<Told, 2> told{};
    std::array<FrameTimes, 2> measured{};               // what the processor knows of each when it is sent; the card tells the rest
    std::array<bool, 2> drawn{};

    core::JobPool *jobs = nullptr;
    RenderSettings settings;
    int width = 0, height = 0;
    bool lost = false, told_of_no_hdr = false;
    Clock::time_point asked_for_hdr{};  // when the window was looked at for it last, and how many times it had none
    int hdr_refusals = 0;
    std::string told_error;             // what went wrong is said once, not for every picture
    std::shared_ptr<const Step> step;
    float last_fraction = 1;
    bool has_drawn = false;
    std::vector<NewVertices> new_vertices;
    std::vector<NewPixels> new_pixels;
    FrameTimes times;
    TimeLog log;
    double card_ended_ms = 0;           // the last picture, by the card's clock

    ~State()
    {
        if (card) card->wait_idle();
    }

    bool check(Answer a)
    {
        if (a == Answer::lost && !std::exchange(lost, true)) {
            for (std::size_t i = 0; i < frames.size(); ++i) {                       // the older one first
                const std::string seen = frames[(next + i) % frames.size()]->last_seen();
                if (!seen.empty()) core::log_error("a picture was with the card, {}", seen);
            }
        }
        return a == Answer::fine;
    }

    bool cull_on_card() const
    {
        switch (diagnostics().cull_on) {
        case CullOn::card: return true;
        case CullOn::processor: return false;
        case CullOn::chosen_for_the_card: break;
        }
        return !card->info().integrated;                // measured: a UHD 630 is quicker with the processor's lists, an RTX 3090 with its own
    }

    void tell(const std::string &error)
    {
        if (told_error != error) core::log_error("{}", told_error = error);
    }

    Image *ready(DrawnFrame &frame, std::shared_ptr<Image> &picture, Extent size)
    {
        const ImageInfo info{.format = formats.window, .width = size.width, .height = size.height, .use = ImageUse::drawn_into | ImageUse::copied_from | ImageUse::sampled};
        if (!picture || picture->info() != info) {
            auto made = card->memory().image(info);
            if (!made) {
                tell(made.error());
                picture.reset();        // the one of another kind makes room for the next try
                return nullptr;
            }
            picture = *made;
        }
        frame.keep(picture);
        return picture.get();
    }

    // A window that shows more than white, or back. Another kind of picture all through, so the card finishes first.
    void show_past_white(bool want)
    {
        if (want && !past_white && window && card->window_formats().bright == Format::none) {
            asked_for_hdr = Clock::now();               // it may have been switched on in the system since the start
            card->look_at_window_formats();
        }
        if (want && !diagnostics().past_white_alone && (!window || card->window_formats().bright == Format::none)) {
            if (!told_of_no_hdr) core::log_warning("HDR: the window has no format for it, the picture stays within white");
            told_of_no_hdr = true;
            ++hdr_refusals;
            want = false;
        }
        if (want == past_white) return;
        card->wait_idle();
        past_white = want;
        choose_formats();
        if (!card->change_window(formats)) core::log_error("the window's pipelines cannot be made for its new format");
        if (want) told_of_no_hdr = false, hdr_refusals = 0;
        if (window) window->show_past_white(want);
        own_window.reset();
        ungraded.reset();
        has_drawn = false;
    }

    void choose_formats()
    {
        const WindowFormats has = card->window_formats();
        formats.scene = past_white ? Format::rgba16f : Format::rgba8;
        formats.window = past_white ? Format::rgba16f : has.plain;
        formats.screen = past_white && window ? has.bright : has.plain;
    }

    // One finished picture made into another one, pixel by pixel.
    template <class T>
    void pass_over(DrawnFrame &frame, Commands &commands, Pipe pipe, Image &from, Image &to, const T &push)
    {
        commands.use(from, Use::sampled);
        commands.use(to, Use::color_target, true);
        const ColorTarget target{.image = &to, .forget = true};
        commands.begin_pass({.colors = {&target, 1}, .extent = to.extent()});
        commands.bind(pipe);
        std::array<Bound, 4> bound{};
        for (std::uint32_t i = 0; i < 4; ++i) bound[i] = Bound::sampled(i, from, Filter::nearest);
        commands.bind(frame.set(SetKind::screen, bound));
        commands.constants(push);
        commands.draw(3);
        commands.end_pass();
        frame.mark(name_of(pipe));
    }

    void lay_past_white(DrawnFrame &frame, Commands &commands, Image &from, Image &to)
    {
        const bool hdr10 = card->window_formats().hdr10;
        const struct {                  // bright.frag
            float scale, peak;
            std::int32_t hdr10;
        } push{hdr10 ? settings.hdr_paper_white : settings.hdr_paper_white / 80, settings.past_white ? peak_over_white() : 1.0f, hdr10 ? 1 : 0};
        pass_over(frame, commands, Pipe::bright, from, to, push);
    }

    // The player's own colours are the whole finished picture's. As they are at first there is nothing to do.
    bool has_own_colours() const
    {
        const RenderSettings &s = settings, plain;
        return s.brightness != plain.brightness || s.contrast != plain.contrast || s.gamma != plain.gamma || s.saturation != plain.saturation || s.red != plain.red ||
               s.green != plain.green || s.blue != plain.blue || s.contrast_after != plain.contrast_after;
    }
    void lay_own_colours(DrawnFrame &frame, Commands &commands, Image &from, Image &to)
    {
        const RenderSettings &s = settings;
        const struct {                  // grade.frag
            Vec4 grade, wash;
        } push{{s.brightness, s.contrast, 1 / std::max(s.gamma, 0.1f), s.saturation}, {s.red, s.green, s.blue, s.contrast_after}};
        pass_over(frame, commands, Pipe::grade, from, to, push);
    }
    float peak_over_white() const { return std::max(settings.hdr_peak / std::max(settings.hdr_paper_white, 1.0f), 1.0f); }

    // What changed since the last picture: dents, movies.
    void bring_changes(DrawnFrame &frame, Commands &commands)
    {
        if (new_vertices.empty() && new_pixels.empty()) return;
        commands.wait(Wait::any_to_copy);
        for (const NewPixels &p : new_pixels) commands.use(*p.picture->image, Use::copied_to);
        for (std::size_t i = 0; i < new_vertices.size(); ++i) {
            NewVertices &v = new_vertices[i];
            const auto same_place = [&](const NewVertices &w) { return w.mesh == v.mesh && w.first < v.first + v.vertices.size() && v.first < w.first + w.vertices.size(); };
            if (std::any_of(new_vertices.begin(), new_vertices.begin() + static_cast<std::ptrdiff_t>(i), same_place)) commands.wait(Wait::any_to_copy);
            const Slice from = frame.memory.put(std::span<const PackedVertex>(v.vertices));
            if (!from.buffer) continue;
            const std::shared_ptr<Buffer> &to = stock->shelf()->chunks[v.mesh->mesh.chunk].vertices;
            commands.copy(*from.buffer, from.at, *to, std::uint64_t{v.mesh->mesh.first_vertex + v.first} * sizeof(PackedVertex), v.vertices.size() * sizeof(PackedVertex));
            frame.keep(v.mesh);
            v.vertices.clear();
        }
        for (NewPixels &p : new_pixels) {
            const Slice from = frame.memory.put(std::span<const std::uint8_t>(p.rgba));
            if (from.buffer) commands.copy(*from.buffer, from.at, *p.picture->image), p.rgba.clear();
            commands.use(*p.picture->image, Use::sampled);
            frame.keep(p.picture);
        }
        commands.wait(Wait::copy_to_any);
        // what there was no memory for is tried again with the next picture
        std::erase_if(new_vertices, [](const NewVertices &v) { return v.vertices.empty(); });
        std::erase_if(new_pixels, [](const NewPixels &p) { return p.rgba.empty(); });
    }

    void note_times(std::size_t index)
    {
        if (!drawn[index]) return;
        drawn[index] = false;
        const DrawnFrame &f = *frames[index];
        FrameTimes t = std::move(measured[index]);
        for (const PassTime &p : f.times()) {
            t.gpu_ms += p.ms;
            t.passes.push_back({p.name, p.ms});
        }
        t.draws = f.told().draws + told[index].draws;
        t.triangles = f.told().triangles + told[index].triangles;
        if (card_ended_ms > 0 && f.began_ms() > card_ended_ms) t.gpu_free_ms = f.began_ms() - card_ended_ms;
        card_ended_ms = f.ended_ms();
        times = std::move(t);
        for (const std::string &line : log.add(times, std::chrono::duration<double>(Clock::now().time_since_epoch()).count())) core::log_info("{}", line);
    }

    // A picture that is not for the window: copies of what is asked for.
    struct Aside {
        Extent size{};                  // of the picture; 0: the window's. The world has a pixel for each of it then, the quads are stretched
        Buffer *picture = nullptr, *world_depth = nullptr, *all_depth = nullptr;
    };

    // Where between the steps the picture is. If every player's view has just changed, all is of the step's end, what the views share too;
    // if one has, that one alone is (PictureMaker::draw).
    float moment_of(float fraction) const
    {
        bool any = false, all = true;
        for (const ViewPlan &v : step->views)
            if (v.view.kind == ViewKind::main || v.view.kind == ViewKind::player_two) any = true, all = all && v.view.cut;
        return any && all ? 1.0f : std::clamp(fraction, 0.0f, 1.0f);
    }

    // A picture nothing could be drawn into: black, and not what its memory held.
    void leave_black(Commands &commands, Image &picture)
    {
        commands.use(picture, Use::color_target, true);
        const ColorTarget target{.image = &picture, .clear = true, .alpha = 1};
        commands.begin_pass({.colors = {&target, 1}, .extent = picture.extent()});
        commands.end_pass();
    }

    // One picture into the window or aside, into our own.
    DrawResult draw(float fraction, const Aside *aside = nullptr)
    {
        if (lost) return DrawResult::lost;
        if (!step || width <= 0 || height <= 0) return DrawResult::skipped;
        const Clock::time_point start = Clock::now();
        // The settings ask for HDR when the screen is in it (game/screen.cpp); the window's formats may come a moment later. A question takes a
        // Vulkan driver up to 5 ms, so it is not asked for ever.
        constexpr int kHdrTries = 30;
        if (settings.hdr && !past_white && !aside && hdr_refusals > 0 && hdr_refusals < kHdrTries && ms_since(asked_for_hdr) > 1000) show_past_white(true);
        const std::size_t index = next;
        DrawnFrame &frame = *frames[index];
        const Clock::time_point asked_card = Clock::now();
        if (!check(frame.wait())) return lost ? DrawResult::lost : DrawResult::skipped;
        const double card_wait_ms = ms_since(asked_card);
        note_times(index);
        told[index] = {};
        FrameTimes &now = measured[index] = {.card_wait_ms = card_wait_ms};

        const bool to_window = window && !aside;
        const Extent asked{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
        const bool own_size = aside && aside->size.width > 0;
        // What can go wrong before the window's picture is taken does so first: once taken it has to be shown.
        if (!check(card->copies().send())) return lost ? DrawResult::lost : DrawResult::skipped;             // what the step needs is among them
        Image *shown = nullptr, *finished = nullptr;    // the window's picture; the finished one, which it may be
        if (to_window) {
            Answer answer = Answer::fine;
            const Clock::time_point asked_window = Clock::now();
            finished = shown = window->acquire(frame, answer);
            now.window_wait_ms = ms_since(asked_window);
            if (!shown) {
                check(answer);
                return lost ? DrawResult::lost : DrawResult::skipped;
            }
        }
        if (!to_window || past_white) {
            finished = ready(frame, own_window, shown ? shown->extent() : own_size ? aside->size : asked);
        }
        Image *drawn_into = finished;
        if (finished && has_own_colours()) drawn_into = ready(frame, ungraded, finished->extent());
        if (!drawn_into && !shown) return DrawResult::skipped;

        Commands &commands = frame.begin();
        bring_changes(frame, commands);
        RenderSettings chosen = settings;
        if (own_size) chosen.resolution_scale = 1;
        const PictureOrder order{.step = step, .fraction = moment_of(fraction), .settings = chosen, .cull_on_card = cull_on_card(), .occlusion = diagnostics().occlusion,
                           .quads_in = own_size ? asked : Extent{},
                           .past_white = past_white && settings.past_white && (shown || diagnostics().past_white_alone) ? peak_over_white() : 1.0f,
                           .world_depth_to = aside ? aside->world_depth : nullptr, .all_depth_to = aside ? aside->all_depth : nullptr};
        const auto done = drawn_into ? pictures->draw(order, frame, commands, *drawn_into, told[index]) : core::Result<bool>(core::Error{"no memory for the picture"});
        if (!done) {
            tell(done.error());
            leave_black(commands, shown ? *shown : *finished);
        } else {
            if (drawn_into != finished) lay_own_colours(frame, commands, *drawn_into, *finished);
            if (shown && shown != finished) lay_past_white(frame, commands, *finished, *shown);
        }
        commands.wait(Wait::compute_to_read_back);
        if (shown) {
            commands.use(*shown, Use::shown);
        } else if (aside && aside->picture) {
            commands.use(*finished, Use::copied_from);
            commands.copy(*finished, *aside->picture);
        }
        if (aside) commands.wait(Wait::copy_to_read_back);
        if (!check(frame.submit(to_window ? window : nullptr))) return lost ? DrawResult::lost : DrawResult::skipped;
        now.cpu_ms = ms_since(start);
        if (const SmokeDrawn &smoke = pictures->smoke(); smoke.views > 0) now.smoke = smoke.all / smoke.views, now.smoke_smaller = smoke.smaller / smoke.views;
        drawn[index] = true;
        next = (next + 1) % frames.size();
        if (to_window) {
            const Clock::time_point showing = Clock::now();
            if (!check(window->present())) return lost ? DrawResult::lost : DrawResult::skipped;
            now.show_ms = ms_since(showing);
        }
        if (!done) return DrawResult::skipped;
        if (!aside) {
            last_fraction = fraction;
            has_drawn = true;
        }
        return DrawResult::drawn;
    }

    core::Result<std::shared_ptr<Buffer>> read_back(std::size_t bytes) { return card->memory().buffer(bytes, BufferUse::copied_to, MemoryKind::read_back); }

    core::Result<std::shared_ptr<Buffer>> drawn_again(Extent size, bool own_size);
    core::Result<core::Image> read(Extent size, bool own_size);

    core::Error why(DrawResult r) const { return core::Error{r == DrawResult::lost ? "the card is gone" : "there is no picture yet"}; }
};

core::Result<std::vector<DeviceInfo>> list_devices(CardApi api) { return api == CardApi::direct3d11 ? d3d11::find_devices() : vulkan::find_devices(); }

core::Result<std::unique_ptr<Renderer>> Renderer::create(const RendererSetup &setup)
{
    const Clock::time_point start = Clock::now();
    auto s = std::make_unique<State>();
    s->settings = setup.settings;
    s->width = setup.width;
    s->height = setup.height;
    s->jobs = setup.jobs;
    if (diagnostics().shader_costs) shader_costs().clear();
    const CardSetup wanted{.window = setup.window, .gpu = setup.gpu, .jobs = setup.jobs, .cache_folder = setup.cache_folder, .anisotropy = setup.settings.anisotropy,
                           .checks = setup.checks, .shader_costs = diagnostics().shader_costs, .counts_draws = setup.counts_draws,
                           .empties_rest = diagnostics().misread_counts};
    auto card = setup.api == CardApi::direct3d11 ? d3d11::make_card(wanted) : vulkan::make_card(wanted);
    if (!card) return core::Error{card.error()};
    s->card = std::move(*card);
    s->choose_formats();
    if (const auto made = s->card->make_pipes(s->formats); !made) return core::Error{made.error()};
    s->buffers = std::make_shared<BufferPool>(s->card->memory());
    choose_filter(*s->card, s->buffers, s->formats, setup.settings.filter, setup.settings.anisotropy);
    s->stock = std::make_unique<Stock>(*s->card, setup.jobs);
    const auto tables = load_smaa_tables(*s->card);
    if (!tables) return core::Error{tables.error()};
    s->pictures = std::make_unique<PictureMaker>(*s->card, setup.jobs, *tables, s->formats);
    s->window = s->card->window();
    if (s->window) s->window->ask(s->width, s->height, s->settings.vsync);
    for (auto &f : s->frames) {
        auto made = s->card->frame(s->buffers);
        if (!made) return core::Error{made.error()};
        f = std::move(*made);
    }
    core::log_info("the renderer is ready in {:.0f} ms on {}", ms_since(start), s->card->info().name);
    std::unique_ptr<Renderer> out(new Renderer(std::move(s)));
    out->set_settings(setup.settings);
    return out;
}

Renderer::Renderer(std::unique_ptr<State> state) : state_(std::move(state)) {}
Renderer::~Renderer() = default;

const DeviceInfo &Renderer::device() const { return state_->card->info(); }

void Renderer::resize(int width, int height)
{
    state_->width = width;
    state_->height = height;
    if (state_->window) state_->window->ask(width, height, state_->settings.vsync);
}

void Renderer::set_settings(const RenderSettings &settings)
{
    State &s = *state_;
    if (settings.filter != s.settings.filter || settings.anisotropy != s.settings.anisotropy) {
        s.card->wait_idle();
        choose_filter(*s.card, s.buffers, s.formats, settings.filter, settings.anisotropy);
    }
    if (settings.hdr != s.settings.hdr) s.hdr_refusals = 0;
    s.show_past_white(settings.hdr);
    s.settings = settings;
    s.settings.resolution_scale = std::clamp(settings.resolution_scale, 0.2f, 4.0f);
    if (s.window) s.window->ask(s.width, s.height, settings.vsync);
}

core::Result<world::LibraryId> Renderer::add_library(const world::AssetLibrary &assets) { return state_->stock->add_library(assets); }
void Renderer::remove_library(world::LibraryId library) { state_->stock->remove(library); }
core::Result<SceneryId> Renderer::add_scenery(world::LibraryId library, std::span<const world::Instance> instances, const world::SurfaceRanks &ranks) { return state_->stock->add_scenery(library, instances, ranks); }
void Renderer::remove_scenery(SceneryId scenery) { state_->stock->remove(scenery); }
core::Result<world::DynamicMeshId> Renderer::add_dynamic_mesh(world::LibraryId library, world::MeshId mesh) { return state_->stock->add_dynamic_mesh(library, mesh); }
void Renderer::remove_dynamic_mesh(world::DynamicMeshId mesh) { state_->stock->remove(mesh); }
core::Result<world::TextureRef> Renderer::add_picture(int width, int height) { return state_->stock->add_picture(width, height); }
void Renderer::remove_picture(world::TextureRef picture) { state_->stock->remove(picture); }

void Renderer::update_dynamic_mesh(world::DynamicMeshId mesh, std::uint32_t first, std::span<const world::Vertex> vertices)
{
    const auto shelf = state_->stock->shelf();
    if (mesh.index >= shelf->dynamic_meshes.size() || !shelf->dynamic_meshes[mesh.index] || vertices.empty()) return;
    const auto &there = shelf->dynamic_meshes[mesh.index];
    if (std::uint64_t{first} + vertices.size() > there->mesh.vertex_count) {
        core::log_error("a changing mesh is given vertices past its end");
        return;
    }
    NewVertices v{there, first, std::vector<PackedVertex>(vertices.size())};
    pack(vertices, v.vertices);
    // an earlier one of the same places, not on the card yet, is of no use any more
    std::erase_if(state_->new_vertices, [&](const NewVertices &w) { return w.mesh == there && w.first >= first && w.first + w.vertices.size() <= first + vertices.size(); });
    state_->new_vertices.push_back(std::move(v));
}

void Renderer::update_picture(world::TextureRef picture, std::span<const std::uint8_t> rgba)
{
    const auto shelf = state_->stock->shelf();
    if (picture.library.index >= shelf->pictures.size() || !shelf->pictures[picture.library.index]) return;
    const auto &there = shelf->pictures[picture.library.index];
    if (rgba.size() != std::size_t{there->image->info().width} * there->image->info().height * 4) {
        core::log_error("a changing picture is given pixels of another size");
        return;
    }
    std::erase_if(state_->new_pixels, [&](const NewPixels &p) { return p.picture == there; });
    state_->new_pixels.push_back({there, {rgba.begin(), rgba.end()}});
}

world::TextureRef Renderer::view_picture(ViewKind kind) const { return {kViewPictures, world::TextureId{static_cast<std::uint32_t>(kind)}}; }

core::Result<bool> Renderer::submit(const Frame &frame)
{
    State &s = *state_;
    if (s.lost) return core::Error{"the card is gone"};
    const auto mirror = s.pictures->mirror_for(frame);
    if (!mirror) return core::Error{mirror.error()};
    const Clock::time_point start = Clock::now();
    auto step = plan_step(frame, {.shelf = s.stock->shelf(), .textures = &s.card->textures(), .buffers = s.buffers, .jobs = s.jobs, .mirror = *mirror, .past_white = s.past_white});
    if (!step) return core::Error{step.error()};
    s.step = std::move(*step);
    s.log.planned(ms_since(start));
    return true;
}

DrawResult Renderer::draw(float fraction) { return state_->draw(fraction); }
bool Renderer::lost() const { return state_->lost; }

FrameTimes Renderer::times() const { return state_->times; }

core::Result<core::Image> Renderer::read_picture()
{
    return state_->read({static_cast<std::uint32_t>(state_->width), static_cast<std::uint32_t>(state_->height)}, false);
}

core::Result<std::vector<float>> Renderer::read_light()
{
    State &s = *state_;
    if (!s.past_white) return core::Error{"the picture shows no more than white"};
    const auto to = s.drawn_again({static_cast<std::uint32_t>(s.width), static_cast<std::uint32_t>(s.height)}, false);
    if (!to) return core::Error{to.error()};
    std::vector<std::uint16_t> half(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height) * 4);
    std::memcpy(half.data(), (*to)->mapped().data(), half.size() * sizeof half[0]);
    std::vector<float> out(half.size());
    std::ranges::transform(half, out.begin(), from_half);
    return out;
}

core::Result<core::Image> Renderer::read_photo(const Rect &part)
{
    State &s = *state_;
    if (s.width <= 0 || s.height <= 0) return s.why(DrawResult::skipped);
    const Extent size = picture_size({{0, 0}, {1, 1}}, {static_cast<std::uint32_t>(s.width), static_cast<std::uint32_t>(s.height)}, s.settings.resolution_scale);
    auto whole = s.read(size, true);
    if (!whole) return whole;
    const PixelRect cut = pixels_of(part, size);
    if (cut.size.width == size.width && cut.size.height == size.height) return whole;
    core::Image out;
    out.width = static_cast<int>(cut.size.width);
    out.height = static_cast<int>(cut.size.height);
    const std::size_t row = std::size_t{size.width} * 4, first = static_cast<std::size_t>(cut.x) * 4, bytes = std::size_t{cut.size.width} * 4;
    for (std::size_t y = 0; y < cut.size.height; ++y) {
        const std::uint8_t *from = whole->rgba.data() + (static_cast<std::size_t>(cut.y) + y) * row + first;
        out.rgba.insert(out.rgba.end(), from, from + bytes);
    }
    return out;
}

// The last picture drawn once more, into a buffer.
core::Result<std::shared_ptr<Buffer>> Renderer::State::drawn_again(Extent size, bool own_size)
{
    if (!has_drawn || size.width == 0 || size.height == 0) return why(DrawResult::skipped);
    auto to = read_back(std::size_t{size.width} * size.height * (past_white ? 8 : 4));
    if (!to) return core::Error{to.error()};
    const Aside aside{.size = own_size ? size : Extent{}, .picture = to->get()};
    if (const DrawResult r = draw(last_fraction, &aside); r != DrawResult::drawn) return why(r);
    card->wait_idle();
    return to;
}

core::Result<core::Image> Renderer::State::read(Extent size, bool own_size)
{
    State &s = *this;
    const auto to = s.drawn_again(size, own_size);
    if (!to) return core::Error{to.error()};
    const std::size_t pixels = std::size_t{size.width} * size.height;
    const core::BigBlockOwner owner(core::BigBlock::picture_read_back);
    core::Image out;
    out.width = static_cast<int>(size.width);
    out.height = static_cast<int>(size.height);
    out.rgba.resize(pixels * 4);
    if (s.past_white) {
        std::vector<std::uint16_t> half(out.rgba.size());
        std::memcpy(half.data(), (*to)->mapped().data(), half.size() * sizeof half[0]);
        for (std::size_t i = 0; i < out.rgba.size(); ++i) out.rgba[i] = i % 4 == 3 ? 255 : byte_of_half(half[i]);
        return out;
    }
    std::memcpy(out.rgba.data(), (*to)->mapped().data(), out.rgba.size());
    const bool blue_first = s.formats.window == Format::bgra8;
    for (std::size_t i = 0; i < out.rgba.size(); i += 4) {
        if (blue_first) std::swap(out.rgba[i], out.rgba[i + 2]);
        out.rgba[i + 3] = 255;
    }
    return out;
}

core::Result<core::FloatImage> Renderer::read_depth(Depth which)
{
    State &s = *state_;
    if (!s.has_drawn || s.pictures->main_size().width == 0) return s.why(DrawResult::skipped);
    const Extent size = s.pictures->main_size();
    const std::size_t count = std::size_t{size.width} * size.height;
    auto to = s.read_back(count * sizeof(float));
    if (!to) return core::Error{to.error()};
    const State::Aside aside{.world_depth = which == Depth::world ? to->get() : nullptr, .all_depth = which == Depth::all ? to->get() : nullptr};
    if (const DrawResult r = s.draw(s.last_fraction, &aside); r != DrawResult::drawn) return s.why(r);
    s.card->wait_idle();
    if (s.pictures->main_size().width != size.width || s.pictures->main_size().height != size.height) return core::Error{"the picture changed its size meanwhile"};
    const core::BigBlockOwner owner(core::BigBlock::depth_read_back);
    core::FloatImage out;
    out.width = static_cast<int>(size.width);
    out.height = static_cast<int>(size.height);
    out.values.resize(count);
    std::memcpy(out.values.data(), (*to)->mapped().data(), count * sizeof(float));
    for (float &v : out.values) v = world::distance_of_depth(s.pictures->main_camera(), v);
    return out;
}

} // namespace render
