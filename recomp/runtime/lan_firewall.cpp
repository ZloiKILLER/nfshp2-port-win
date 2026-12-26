#include "lan_firewall.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace {
bool same_text(const std::string &a, const std::string &b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) { return tolower(x) == tolower(y); });
}
bool has_port(const std::string &ports, int port)
{
    if (ports.empty() || ports == "*") return true;
    for (size_t at = 0; at < ports.size();) {
        const size_t end = std::min(ports.find(',', at), ports.size());
        const std::string one = ports.substr(at, end - at);
        at = end + 1;
        char *rest;
        const long from = strtol(one.c_str(), &rest, 10);
        if (rest == one.c_str()) continue;              // a name ("RPC")
        const long to = *rest == '-' ? strtol(rest + 1, nullptr, 10) : from;
        if (port >= from && port <= to) return true;
    }
    return false;
}
FwAnswer answer(const FwNetwork &n, const std::vector<FwRule> &rules, const std::string &exe, int port, int protocol)
{
    bool allowed = n.in_allowed;
    for (const FwRule &r : rules) {
        if (!r.on || !r.in || r.others || !(r.profiles & n.profile) || (r.protocol != protocol && r.protocol != 256)) continue;
        if ((!r.app.empty() && !same_text(r.app, exe)) || !has_port(r.ports, port)) continue;
        if (r.allow) allowed = true;
        else if (!r.some_only) return FW_BLOCKS;        // (one that forbids is over every one that allows)
    }
    return allowed ? FW_OPEN : n.asks ? FW_ASKS : FW_BLOCKS;
}
}   // namespace

FwAnswer fw_answer(const FwNetwork &n, const std::vector<FwRule> &rules, const std::string &exe, int port)
{
    if (!n.on) return FW_OPEN;
    if (n.block_all) return FW_BLOCKS;
    return std::max(answer(n, rules, exe, port, 6), answer(n, rules, exe, port, 17));      // a race needs both: TCP and UDP
}
FwState fw_state(const std::vector<FwNetwork> &networks, const std::vector<FwRule> &rules, const std::string &exe, int port)
{
    size_t open = 0, asks = 0;
    for (const FwNetwork &n : networks) {
        const FwAnswer a = fw_answer(n, rules, exe, port);
        open += a == FW_OPEN, asks += a == FW_ASKS;
    }
    return open == networks.size() ? FW_ALL_OPEN : open ? FW_PART_OPEN : asks ? FW_WILL_ASK : FW_CLOSED;
}
