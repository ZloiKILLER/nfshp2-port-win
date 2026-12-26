// What the LAN tells its players: in a race who left, the time left to finish; on the lobby's pages and over the loading screen what they
// wait for and what the host says. RaceNotices and PageNotices keep the words (lan_hub.cpp has them), NoticeRows makes rows of them, and pcmenu.cpp
// shows the rows by objects of the game's own interface, a dark stripe each, as the lap table's. (Before, they were a box in a Windows font; the user,
// 2026-12-29: "a short notice at the top of the game, drawn by the game's own UI", and 2026-12-30, of the menus' too: "I want one and the same UI
// here".) Nothing of the game's in here: the numbers are the layout's, 640 x 480.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// A notice's text: the player's name, "\x03", the words after it; or the words alone
struct NoticeWords {
    std::string who, words;
};
inline NoticeWords notice_words(const std::string &text)
{
    const size_t at = text.find('\x03');
    return at == std::string::npos ? NoticeWords{"", text} : NoticeWords{text.substr(0, at), text.substr(at + 1)};
}
inline std::string notice_plain(std::string text)
{
    std::replace(text.begin(), text.end(), '\x03', ' ');
    return text;
}

struct RaceNotices {
    std::string line;                                   // stays until it is taken away: the time left to finish
    std::vector<std::pair<std::string, int64_t>> news;  // text, until (ms): 3 at most, newest last

    void say(const std::string &text, int64_t t)        // the same one again: once, as the newest
    {
        news.erase(std::remove_if(news.begin(), news.end(), [&](const auto &n) { return n.first == text; }), news.end());
        news.emplace_back(text, t + 5000);
        if (news.size() > 3) news.erase(news.begin());
    }
    void at(int64_t t)
    {
        news.erase(std::remove_if(news.begin(), news.end(), [&](const auto &n) { return n.second <= t; }), news.end());
    }
};

// The pages' news: one at a time, where the race has three, for there is room for the line and one more under the rows. Each waits till a page that shows
// it is up, stays 5 s, or 2.5 when others wait after it, and the next one comes when it has faded
struct PageNotices {
    std::vector<std::string> waiting;
    std::string now;
    int64_t since = 0, free_at = 0;

    void say(const std::string &text)
    {
        if (text == now || (!waiting.empty() && waiting.back() == text)) return;
        waiting.push_back(text);
        if (waiting.size() > 6) waiting.erase(waiting.begin());
    }
    const std::string &at(int64_t t, bool page_up)
    {
        if (!now.empty() && (!page_up || t - since >= (waiting.empty() ? 5000 : 2500))) now.clear(), free_at = t + 350;
        if (now.empty() && page_up && t >= free_at && !waiting.empty()) now = waiting.front(), since = t, waiting.erase(waiting.begin());
        return now;
    }
};

struct NoticeRow {
    std::string text;
    bool line = false, going = false;       // the line's row, the first; one that fades out
    float shown = 0, y = 0;                 // 0 to 1; the stripe's upper edge
    uint32_t id = 0;                        // this row and no other, whatever its text
    size_t slot = 0;                        // the objects that show it, below kMost
};
struct NoticeBlock {
    float y0, y1;                           // taken by something of the game's
};

class NoticeRows {
public:
    static constexpr size_t kMost = 5;                                          // the line, three news, one that fades out
    static constexpr float kHigh = 17, kStep = 19, kGap = kStep - kHigh;        // the lap table's own stripes
    static constexpr float kFade = 0.3f, kSlide = 120;                          // seconds; units a second

    std::vector<NoticeRow> rows;            // from the top down

    // once a frame. top: where the first may stand
    void frame(const std::string &line, const std::vector<std::string> &news, const std::vector<NoticeBlock> &blocks, float top, float dt)
    {
        for (NoticeRow &r : rows) r.going = r.line ? line.empty() : std::find(news.begin(), news.end(), r.text) == news.end();
        const size_t was = rows.size();
        std::vector<NoticeRow> fresh;
        if (!line.empty()) {
            const auto it = std::find_if(rows.begin(), rows.end(), [](const NoticeRow &r) { return r.line; });
            if (it != rows.end()) it->text = line;
            else fresh.push_back(made(line, true));
        }
        for (const std::string &n : news)
            if (std::none_of(rows.begin(), rows.end(), [&](const NoticeRow &r) { return !r.line && r.text == n; })) fresh.push_back(made(n, false));
        for (size_t over = was + fresh.size() > kMost ? was + fresh.size() - kMost : 0; over; over--) {
            const auto it = std::find_if(rows.begin(), rows.end(), [](const NoticeRow &r) { return r.going; });
            rows.erase(it != rows.end() ? it : rows.begin());
        }
        for (NoticeRow &f : fresh) {
            while (std::any_of(rows.begin(), rows.end(), [&](const NoticeRow &r) { return r.slot == f.slot; })) f.slot++;
            rows.insert(f.line ? rows.begin() : rows.end(), f);
        }
        for (NoticeRow &r : rows) r.shown = std::clamp(r.shown + (r.going ? -dt : dt) / kFade, 0.0f, 1.0f);
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const NoticeRow &r) { return r.going && r.shown <= 0; }), rows.end());
        float y = top;
        for (NoticeRow &r : rows) {
            y = clear_of(blocks, y);
            const bool fresh_one = r.id > last_id_;
            if (fresh_one || top != top_) r.y = y;
            else r.y = r.y < y ? std::min(y, r.y + kSlide * dt) : std::max(y, r.y - kSlide * dt);
            y += kStep;
        }
        top_ = top, last_id_ = next_id_;
    }

private:
    float top_ = 0;
    uint32_t next_id_ = 0, last_id_ = 0;

    NoticeRow made(const std::string &text, bool line)
    {
        NoticeRow r;
        r.text = text, r.line = line, r.id = ++next_id_;
        return r;
    }
    static float clear_of(const std::vector<NoticeBlock> &blocks, float y)
    {
        for (size_t moves = 0; moves <= blocks.size(); moves++)
            for (const NoticeBlock &b : blocks)
                if (y < b.y1 + kGap && y + kHigh + kGap > b.y0) y = b.y1 + kGap;
        return y;
    }
};
