#include "app/options.h"

#include <optional>

#include "app/card_choice.h"
#include "app/version.h"
#include "app/words.h"

namespace app {
namespace {

Options bad(std::string why)
{
    Options o;
    o.action = Options::Action::bad;
    o.complaint = std::move(why);
    return o;
}

std::optional<int> whole(const std::string &word, int low, int high)
{
    const auto n = number_of(word);
    if (!n || *n != static_cast<double>(static_cast<int>(*n)) || *n < low || *n > high) return std::nullopt;
    return static_cast<int>(*n);
}

} // namespace

Options read_options(const std::vector<std::string> &words)
{
    using Action = Options::Action;
    Options o;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string &word = words[i];
        const auto left = words.size() - i - 1;
        auto action = [&](Action a) {
            if (o.action != Action::run) return false;
            o.action = a;
            return true;
        };
        bool fits = true;
        if (word == "--version") fits = action(Action::version);
        else if (word == "--help") fits = action(Action::help);
        else if (word == "--list") fits = action(Action::list);
        else if (word == "--selftest") fits = action(Action::selftest);
        else if (word == "--shot") {
            if (left < 3) return bad("--shot needs a track, a camera and a file");
            fits = action(Action::shot);
            const auto track = whole(words[i + 1], 1, 999);
            if (!track) return bad("no track number: " + words[i + 1]);
            o.shot.track = *track;
            o.shot.camera = words[i + 2];
            o.shot.file = words[i + 3];
            i += 3;
        } else if (word == "all" && o.action == Action::selftest) {
            o.everything = true;
        } else if (word == "--backward") {
            o.shot.backward = true;
        } else if (word == "--checks") {
            o.shot.checks = true;
        } else if (word == "--card" || word == "--by" || word == "--size" || word == "--weather" || word == "--after" || word == "--cars" || word == "--measure" || word == "--from") {
            if (left < 1) return bad(word + " needs a word after it");
            const std::string &value = words[++i];
            if (word == "--card") o.shot.card = value;
            else if (word == "--by") {
                o.shot.api = renderer_called(value);
                if (!o.shot.api) return bad("vulkan or direct3d11, not " + value);
            }
            else if (word == "--weather") o.shot.weather = value;
            else if (word == "--cars") o.shot.cars = split(value, " ,;");
            else if (word == "--from") {
                const auto track = whole(value, 1, 999);
                if (!track) return bad("no track number: " + value);
                o.shot.from = *track;
            }
            else if (word == "--after" || word == "--measure") {
                const auto seconds = number_of(value);
                if (!seconds || *seconds < 0 || *seconds > 600) return bad("seconds from 0 to 600, not " + value);
                (word == "--after" ? o.shot.after : o.shot.measure) = *seconds;
            } else {
                const auto sides = split(value, "xX");
                const auto w = sides.size() == 2 ? whole(sides[0], 16, 16384) : std::nullopt, h = sides.size() == 2 ? whole(sides[1], 16, 16384) : std::nullopt;
                if (!w || !h) return bad("a size is like 1920x1080, not " + value);
                o.shot.width = *w;
                o.shot.height = *h;
            }
        } else {
            return bad("unknown word: " + word);
        }
        if (!fits) return bad("one thing at a time: " + word);
    }
    return o;
}

std::string help_text()
{
    return std::string(kName) + "\n"
           "  (nothing)   the window: fly round a track. F1 there lists the keys; speed2.ini beside the program has the settings\n"
           "  --shot TRACK CAMERA FILE.png\n"
           "              one picture without a window. CAMERA: start, a number or name of the track's cameras (--list), or\n"
           "              x,y,z,heading,pitch[,angle]: metres and degrees, as F12 writes them into speed2.log, or\n"
           "              car,N,AWAY,HEIGHT,TURN: car N of the grid (from 0) from so many metres; TURN 0 is its front, 90 its left, or\n"
           "              ride: along with the first car, as the keys 1 and F do it at the start\n"
           "      --card intel|nvidia     a part of the card's name\n"
           "      --by vulkan|direct3d11  how the card is talked to; else as speed2.ini says\n"
           "      --size 1920x1080\n"
           "      --backward              the track driven the other way\n"
           "      --from TRACK            that track was shown before\n"
           "      --weather NAME          own, clear, mist, rain, snow, dusk\n"
           "      --after SECONDS         with two cars driving for that long\n"
           "      --cars F50,TAXI         on the start grid\n"
           "      --measure SECONDS       draws that long before the picture is kept: the card is warm then, the times are the middle ones\n"
           "      --checks                the system's own checks watch how the card is talked to; a complaint is a failure\n"
           "  --selftest [all]            draws a small picture on each card; all: reads every track and car as well\n"
           "  --list      the cards, tracks and cars there are\n"
           "  --version   the program's number and what it is built of\n"
           "  --help      this\n";
}

} // namespace app
