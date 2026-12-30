// Every bank whole and a piece of every stream, compared sample by sample with a second decoder (plain_decoder.h). The decoded samples
// are also left in the test's folder as plain 16-bit numbers for other programs to look at.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>

#include "core/bytes.h"
#include "core/testing.h"
#include "import/movies.h"
#include "import/sound/engine_curves.h"
#include "import/sounds.h"
#include "plain_decoder.h"

namespace {

using Samples = std::vector<std::int16_t>;

std::uint32_t number(std::span<const std::byte> b, std::size_t at) { return core::read_at<std::uint32_t>(b, at).value_or(0); }

bool leave(const std::string &name, std::span<const std::int16_t> samples)
{
    return core::write_file(std::filesystem::path(TEST_OUTPUT) / name, std::as_bytes(samples));
}

// The sound as a player hears it: round after round, the decoder going on over the loop.
Samples plain_sound(std::span<const std::byte> body, std::size_t at, std::size_t wanted, bool &loops)
{
    PlainDecoder decoder;
    Samples out;
    std::size_t loop = at;
    loops = false;
    for (std::size_t block = at; block + 16 <= body.size();) {
        const int flags = std::to_integer<int>(body[block + 1]);
        if (flags & 4) loop = block;
        decoder.block(body, block, out);
        block += 16;
        if (flags & 1) {
            if (!(flags & 2)) break;
            loops = true;
            if (out.size() >= wanted) break;
            block = loop;
        }
    }
    return out;
}

// The same length of a sample as the mixer would play it.
Samples played(const Samples &samples, const world::Sample &s, std::size_t wanted)
{
    Samples out;
    std::size_t at = 0;
    while (out.size() < wanted && at < samples.size()) {
        out.push_back(samples[at++]);
        if (s.loops && at == s.loop_end) at = s.loop_start;
    }
    return out;
}

void check_channel(std::span<const std::byte> body, std::size_t at, const Samples &samples, const world::Sample &s, std::size_t &compared, int &bad)
{
    bool loops = false;
    const std::size_t rounds = s.loops ? samples.size() * 3 : samples.size();
    Samples plain = plain_sound(body, at, rounds, loops);
    const Samples ours = played(samples, s, plain.size());
    if (loops != s.loops || !std::equal(plain.begin(), plain.end(), ours.begin(), ours.end())) {
        std::printf("differs: %s, %zu against %zu samples\n", s.name.c_str(), ours.size(), plain.size());
        ++bad;
    }
    compared += plain.size();
}

void test_banks(const core::FileTree &data, core::JobPool &jobs)
{
    const auto names = disc::list_sound_banks(data);
    CHECK(names.size() == 26);
    disc::Loading loading(data, jobs);
    std::size_t compared = 0, count = 0, stereo = 0, looped = 0;
    int bad = 0;
    std::string index;
    for (const std::string &name : names) {
        const auto bank = disc::load_sound_bank(loading, name);
        if (!CHECK(bank.ok())) {
            std::printf("%s: %s\n", name.c_str(), bank.error().c_str());
            continue;
        }
        const auto head = data.read("SOUND/" + name + ".MSH"), body = data.read("SOUND/" + name + ".MSB");
        if (!CHECK(head.ok() && body.ok())) continue;
        Samples all;
        std::size_t record = 0;
        for (const world::Sample &s : bank->samples) {
            const auto offset = [&](std::size_t r) { return std::size_t{number(*head, 12 + r * 52 + 40)}; };
            const bool two = !s.right.empty();
            check_channel(*body, offset(record + (two ? 1 : 0)), s.left, s, compared, bad);
            if (two) check_channel(*body, offset(record), s.right, s, compared, bad);
            CHECK(s.rate >= 8000 && s.rate <= 48000 && s.volume >= 0 && s.volume <= 1 && !s.name.empty());
            CHECK(!s.loops || (s.loop_start < s.loop_end && s.loop_end <= s.left.size()));
            CHECK(!two || s.right.size() == s.left.size());
            index += std::format("{} {} {} {} {} {} {} {}\n", name, offset(record + (two ? 1 : 0)), two ? offset(record) : 0, two ? 2 : 1, all.size(),
                                 s.left.size(), s.loops ? s.loop_start : 0, s.loops ? s.loop_end : 0);
            all.insert(all.end(), s.left.begin(), s.left.end());
            all.insert(all.end(), s.right.begin(), s.right.end());
            record += two ? 2 : 1;
            ++count;
            stereo += two;
            looped += s.loops;
        }
        CHECK(record == number(*head, 8));
        CHECK(leave("bank_" + name + ".pcm", all));
    }
    CHECK(core::write_file(std::filesystem::path(TEST_OUTPUT) / "banks.txt", std::as_bytes(std::span(index.data(), index.size()))));
    CHECK(bad == 0);
    std::printf("banks: %zu, %zu sounds (%zu stereo, %zu with a loop), %zu samples compared, %d sounds differ\n", names.size(), count, stereo,
                looped, compared, bad);

    const auto bmw = disc::load_sound_bank(loading, "NEWEBMW");
    if (CHECK(bmw.ok() && !bmw->samples.empty())) {
        const world::Envelope &e = bmw->samples[0].envelope;
        CHECK(core::testing::near(e.attack.seconds, 0.004267, 1e-5) && core::testing::near(e.release.seconds, 0.042666, 1e-5) && e.sustain == 1);
    }
    CHECK(!disc::load_sound_bank(loading, "NO_SUCH_BANK").ok());
}

// Reads the whole stream in uneven pieces; compares its first and its last seconds.
void check_stream(world::SoundStream &stream, std::span<const std::byte> file, std::size_t at, std::size_t channel_bytes, const std::string &name,
                  std::size_t &compared, int &bad)
{
    const auto channels = static_cast<std::size_t>(stream.channels());
    Samples ours, piece(9001 * channels);
    for (std::size_t want = 1; ; want = want * 7 % 9001 + 1) {
        const std::size_t got = stream.read(std::span(piece).first(want * channels));
        ours.insert(ours.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(got));
        if (got < want * channels) break;
    }
    Samples plain[2];
    for (std::size_t c = 0; c < channels; ++c) {
        PlainDecoder decoder;
        for (std::size_t b = 0; b + 16 <= channel_bytes; b += 16) {
            const std::size_t chunk = channels == 2 ? b / 0x8000 * 0x10000 + c * 0x8000 + b % 0x8000 : b;
            decoder.block(file, at + chunk, plain[c]);
        }
    }
    bool same = ours.size() == plain[0].size() * channels;
    for (std::size_t i = 0; same && i < ours.size(); ++i) same = ours[i] == plain[i % channels][i / channels];
    if (!same) {
        std::printf("differs: %s, %zu against %zu samples\n", name.c_str(), ours.size(), plain[0].size() * channels);
        ++bad;
    }
    compared += ours.size();
    const double seconds = static_cast<double>(ours.size() / channels) / stream.rate();
    CHECK(stream.length_seconds() == 0 || core::testing::near(seconds, stream.length_seconds(), 1e-6));
    CHECK(stream.rewind());
    Samples again(std::min<std::size_t>(ours.size(), 5000 * channels));
    CHECK(stream.read(again) == again.size() && std::equal(again.begin(), again.end(), ours.begin()));
    CHECK(leave(name + ".pcm", std::span(ours).first(std::min<std::size_t>(ours.size(), static_cast<std::size_t>(stream.rate()) * 3 * channels))));
}

core::Bytes part_of_file(const core::FileTree &data, std::string_view name, std::size_t at, std::size_t size)
{
    core::Bytes bytes(size);
    if (const auto file = data.open(name)) bytes.resize(file->read(at, bytes));
    return bytes;
}

void test_music(const core::FileTree &data)
{
    const auto music = disc::list_music(data);
    CHECK(music.size() == 23);
    if (music.size() != 23) return;
    CHECK(music[1].artist == "Bush" && music[1].title == "The People That We Love" && music[1].number == 1);
    const core::Bytes list = part_of_file(data, "SOUND/JUKEBOXM.JBC", 0, 4096);
    std::size_t compared = 0;
    int bad = 0;
    double seconds = 0;
    for (const disc::MusicInfo &m : music) {
        auto stream = disc::open_music(data, m.number);
        if (!CHECK(stream.ok())) continue;
        CHECK((**stream).channels() == 2 && (**stream).rate() == 32000 && (**stream).length_seconds() > 60);
        seconds += (**stream).length_seconds();
        const std::size_t entry = 96 + static_cast<std::size_t>(m.number) * 96;
        const core::Bytes file = part_of_file(data, "SOUND/JUKEBOXM.JBC", number(list, entry), number(list, entry + 4));
        std::size_t both = 0;                           // the part's own header says how much of it is sound, highest byte first
        for (std::size_t i = 12; i < 16; ++i) both = both * 256 + std::to_integer<std::size_t>(file[i]);
        check_stream(**stream, file, 48, both / 2, std::format("music_{:02}", m.number), compared, bad);
    }
    CHECK(bad == 0);
    CHECK(!disc::open_music(data, 23).ok() && !disc::open_music(data, -1).ok());
    std::printf("music: %zu tunes, %.0f seconds, %zu samples compared, %d tunes differ\n", music.size(), seconds, compared, bad);
}

void test_speech(const core::FileTree &data)
{
    std::size_t compared = 0, parts = 0;
    int bad = 0;
    for (const std::string language : {"ENGLISH", "FRENCH", "GERMAN", "ITALIAN", "SPANISH"}) {
        const std::string name = "SOUND/SPEECH/" + language + "DAT.PCK";
        const auto file = data.open(name);
        if (!CHECK(file != nullptr)) continue;
        // parts begin at multiples of 256: a few from the beginning and from further on in the file
        for (const std::size_t from : {std::size_t{0x100}, file->size() / 3 / 256 * 256, file->size() * 3 / 4 / 256 * 256}) {
            const core::Bytes piece = part_of_file(data, name, from, 1 << 20);
            int here = 0;
            for (std::size_t at = 0; at + 48 < piece.size() && here < 6; at += 256) {
                if (std::memcmp(piece.data() + at, "VAGp", 4) != 0) continue;
                std::size_t bytes = 0;
                for (std::size_t i = 12; i < 16; ++i) bytes = bytes * 256 + std::to_integer<std::size_t>(piece[at + i]);
                if (at + 48 + bytes > piece.size()) break;
                auto whole = disc::open_speech(data, name, from + at, bytes + 48), bare = disc::open_speech(data, name, from + at + 48, bytes);
                if (!CHECK(whole.ok() && bare.ok())) continue;
                CHECK((**whole).rate() == 24000 && (**whole).channels() == 1);
                const std::string label = std::format("speech_{}_{}", language, from + at);
                check_stream(**whole, piece, at + 48, bytes, label, compared, bad);
                check_stream(**bare, piece, at + 48, bytes, label, compared, bad);
                ++here;
                ++parts;
            }
            CHECK(here == 6);
        }
    }
    CHECK(bad == 0);
    CHECK(!disc::open_speech(data, "SOUND/SPEECH/ENGLISHDAT.PCK", 0x7fffffff, 1000).ok());
    std::printf("speech: %zu parts of 5 languages, %zu samples compared, %d parts differ\n", parts, compared, bad);
}

// The sound chunks of a movie in one piece, found in the plainest way.
core::Bytes movie_sound(const core::Bytes &file)
{
    core::Bytes out;
    std::size_t at = 0;
    while (at + 4 < file.size() && std::memcmp(file.data() + at, "movi", 4) != 0) ++at;
    for (at += 4; at + 8 <= file.size(); ) {
        const std::size_t size = number(file, at + 4);
        if (std::memcmp(file.data() + at, "idx1", 4) == 0 || at + 8 + size > file.size()) break;
        if (std::memcmp(file.data() + at, "01wb", 4) == 0)
            out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(at + 8), file.begin() + static_cast<std::ptrdiff_t>(at + 8 + size));
        at += 8 + size + size % 2;
    }
    return out;
}

void test_movies(const core::FileTree &data)
{
    std::size_t compared = 0, with_sound = 0, opened = 0, pictures = 0;
    int bad = 0;
    for (const std::string &name : data.list("MOVIES", ".AVI")) {
        auto movie = disc::open_movie(data, name);
        if (!movie) {
            std::printf("%s\n", movie.error().c_str());
            continue;
        }
        ++opened;
        world::MovieStream &m = **movie;
        CHECK(m.width() % 16 == 0 && m.height() % 16 == 0 && m.frames_per_second() > 29 && m.frames_per_second() < 31);
        const std::string label = name.substr(name.rfind('/') + 1, name.rfind('.') - name.rfind('/') - 1);
        std::vector<std::uint8_t> picture(static_cast<std::size_t>(m.width()) * static_cast<std::size_t>(m.height()) * 4);
        std::vector<std::uint8_t> kept;
        for (int i = 0; i < 90 && m.next_picture(picture); ++i, ++pictures)
            if (i == 0 || i == 45 || i == 89) kept.insert(kept.end(), picture.begin(), picture.end());
        CHECK(core::write_file(std::filesystem::path(TEST_OUTPUT) / ("movie_" + label + ".rgba"), std::as_bytes(std::span(kept))));
        auto sound = m.take_sound();
        CHECK(m.take_sound() == nullptr);
        // those of INTRO have sound, but for the one the program's list of movies does not have
        CHECK((sound != nullptr) == (name.find("INTRO") != std::string::npos && label != "CREATION_EN"));
        if (!sound || label == "MAKEOF_EN") continue;   // eight minutes of the same kind take too long here
        ++with_sound;
        const auto file = data.read(name);
        if (!CHECK(file.ok())) continue;
        core::Bytes blocks = movie_sound(*file);
        const std::size_t pairs = (blocks.size() + 0xffff) / 0x10000;
        blocks.resize(pairs * 0x10000);
        CHECK(sound->rate() == 44100 && sound->channels() == 2);
        check_stream(*sound, blocks, 0, pairs * 0x8000, "movie_" + label, compared, bad);
    }
    CHECK(opened == 20);
    CHECK(bad == 0);
    std::printf("movies: %zu opened, %zu pictures read, %zu sounds, %zu samples compared, %d sounds differ\n", opened, pictures, with_sound,
                compared, bad);
}

void test_engine(const core::FileTree &data, core::JobPool &jobs)
{
    disc::Loading loading(data, jobs);
    const auto curves = disc::load_engine_curves(loading);
    if (!CHECK(curves.ok())) return;
    for (std::size_t loop = 0; loop < disc::kEngineLoops.size(); ++loop) {
        const auto &v = curves->volume[loop];
        const auto top = std::max_element(v.begin(), v.end());
        std::printf("engine %s: loudest %.2f at %.2f of the highest speed\n", disc::kEngineLoops[loop], static_cast<double>(*top),
                    static_cast<double>(top - v.begin()) / 440);
        CHECK(*top > 0.5f && *top <= 1.0f);
        CHECK(curves->at(loop, 0) == v[0] && curves->at(loop, 1) == v[440]);
    }
}

} // namespace

int main()
{
    const core::FileTree data(TEST_DATA);
    core::JobPool jobs;
    test_banks(data, jobs);
    test_music(data);
    test_speech(data);
    test_movies(data);
    test_engine(data, jobs);
    return core::testing::failures("import_sound");
}
