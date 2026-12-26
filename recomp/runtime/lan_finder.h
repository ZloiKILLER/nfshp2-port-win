// The open races on the network, for who is in none (lan_client.cpp): everybody is asked, who hosts answers; and a computer whose address was typed is
// asked by itself too, where a broadcast does not get. On the client's thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "lan_msg.h"
#include "lan_sock.h"

struct LanFound {
    LanCard card;
    std::string unfit;                          // why our game cannot race there (lan_unfit), "" if it can
    LanAddr at;
    int64_t seen = 0;
};

class LanFinder {
public:
    LanFinder(uint16_t port, bool here, const std::string &fit) : port_(port), here_(here), fit_(fit) {}
    std::string address;                        // the typed one
    // what that computer says to it: "" (none typed, or not known yet), "race" (one is open there), "free" (it is there and hosts none), "silent" (no
    // answer: off, or its firewall lets nothing in)
    const std::string &address_word() const { return word_; }
    const std::vector<LanFound> &races() const { return races_; }

    bool networks_due(int64_t t) const { return t - networks_at_ > 5000; }
    void networks(int64_t t, const std::vector<LanNetwork> &list);
    bool tick(int64_t t, const LanSock &udp);                                       // true: something is another than it was
    bool told(int64_t t, const LanAddr &from, const char *card, size_t n);          // a LanCard came
    void forget(const std::string &race);
    void stop();                                // we are in a race: no more questions

private:
    const uint16_t port_;
    const bool here_;
    const std::string fit_;
    std::vector<LanFound> races_;
    std::vector<LanAddr> broadcasts_;
    int64_t ask_at_ = 0, networks_at_ = -1000000;

    std::string word_;                          // the typed address, asked by TCP: a broadcast says nothing of who does not answer, a connection does
    LanSockPtr probe_;
    LanAddr probed_;
    std::string probe_in_;
    int64_t probe_at_ = 0;                      // when it began, or the next one's time
    bool probe_there_ = false, probe_race_ = false;

    bool typed(LanAddr &a) const;
    void ask_address(int64_t t);
    void answered(int64_t t, const char *word) { probe_.reset(), probe_at_ = t + 1500, word_ = word; }
};
