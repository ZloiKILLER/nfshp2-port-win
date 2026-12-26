#include "lan_finder.h"

#include <algorithm>

#include "lan_wire.h"

namespace {
const int kAskMs = 1000, kFoundMs = 3500;       // the network is asked this often; a race nobody has told of for so long is gone
const int kNoAnswerMs = 3000;                   // the typed address: nobody is there after this long
}   // namespace

void LanFinder::networks(int64_t t, const std::vector<LanNetwork> &list)
{
    networks_at_ = t;
    std::vector<uint32_t> ips = {0x7F000001u};                                  // (this computer: a second game here)
    if (!here_) {
        for (const LanNetwork &n : list) if (n.mask && n.mask != ~0u) ips.push_back(n.ip | ~n.mask);
        ips.push_back(~0u);
    }
    broadcasts_.clear();
    for (const uint32_t ip : ips) {
        LanAddr a;
        a.ip = ip, a.port = port_;
        if (std::find(broadcasts_.begin(), broadcasts_.end(), a) == broadcasts_.end()) broadcasts_.push_back(a);
    }
}

bool LanFinder::tick(int64_t t, const LanSock &udp)
{
    const std::string word = word_;
    const size_t many = races_.size();
    if (t >= ask_at_) {
        ask_at_ = t + kAskMs;
        const std::string ask = lan_packet(LAN_ASK, std::string(1, (char)kLanProtocol));
        for (const LanAddr &a : broadcasts_) const_cast<LanSock &>(udp).send_to(a, ask.data(), ask.size());
        if (LanAddr a; typed(a)) const_cast<LanSock &>(udp).send_to(a, ask.data(), ask.size());
    }
    ask_address(t);
    races_.erase(std::remove_if(races_.begin(), races_.end(), [&](const LanFound &f) { return t - f.seen > kFoundMs; }), races_.end());
    return word != word_ || many != races_.size();
}

bool LanFinder::told(int64_t t, const LanAddr &from, const char *card, size_t n)
{
    LanFound f;
    if (!lan_unpack(card, n, f.card) || f.card.id.empty()) return false;
    f.unfit = lan_unfit(f.card.fit, fit_), f.at = from, f.seen = t;
    for (LanFound &was : races_) {
        if (was.card.id != f.card.id) continue;
        // the same race by another of its computer's networks: the first way is kept while it answers
        if (!(was.at == from) && t - was.seen <= 2 * kAskMs) return false;
        const bool same = lan_pack(was.card) == lan_pack(f.card);
        was = f;
        return !same;
    }
    if (races_.size() >= 64) return false;
    races_.push_back(f);
    return true;
}

void LanFinder::forget(const std::string &race)
{
    races_.erase(std::remove_if(races_.begin(), races_.end(), [&](const LanFound &f) { return f.card.id == race; }), races_.end());
    ask_at_ = 0;
}
void LanFinder::stop() { probe_.reset(), probe_at_ = 0; }

bool LanFinder::typed(LanAddr &a) const
{
    a.port = port_;
    return lan_addr(address, a);
}

// The typed address, by TCP: a race whose host lets no UDP in is found by it as well
void LanFinder::ask_address(int64_t t)
{
    LanAddr a;
    const bool any = typed(a);
    if (!any || !(a == probed_)) probe_.reset(), probe_at_ = 0, probed_ = any ? a : LanAddr(), word_.clear();
    if (!any) return;
    if (!probe_) {
        if (t < probe_at_) return;
        probe_at_ = t, probe_in_.clear(), probe_there_ = probe_race_ = false;
        probe_ = lan_connect_begin(a);
        if (!probe_) return answered(t, "silent");
    }
    if (!probe_there_) {
        const int there = lan_connected(*probe_);
        if (there == -1) return answered(t, "free");
        if (there < 0 || (!there && t - probe_at_ > kNoAnswerMs)) return answered(t, "silent");
        if (!there) return;
        const std::string who = lan_frame(LAN_WHO, "", 0);
        if (probe_->send(who.data(), who.size()) != (int)who.size()) return answered(t, "silent");
        probe_there_ = true;
    }
    char part[4096];
    int n, got;
    while ((n = probe_->receive(part, sizeof part)) > 0) probe_in_.append(part, (size_t)n);
    uint8_t kind;
    std::string card;
    while ((got = lan_next_frame(probe_in_, kind, card)) > 0) {
        if (kind != LAN_RACE) continue;
        if (card.empty()) return answered(t, probe_race_ ? "race" : "free");
        probe_race_ = true;
        told(t, a, card.data(), card.size());
    }
    if (n < 0 || got < 0 || t - probe_at_ > 2 * kNoAnswerMs) answered(t, "free");       // (it is there, and no game of ours)
}
