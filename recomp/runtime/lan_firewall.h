// Does this computer's firewall let the others in to a race hosted here? Read only, nothing of it is ever changed.
#pragma once
#include <string>
#include <vector>

struct FwRule {
    bool on = true, in = true, allow = true;
    int protocol = 256;                         // 6 TCP, 17 UDP, 256 any
    std::string ports;                          // here: "20362", "80,20000-21000"; "" or "*": any
    std::string app;                            // the exe's whole path; "": any
    int profiles = 0x7FFFFFFF;                  // 1 domain, 2 private, 4 public
    bool some_only = false;                     // for some addresses only
    bool others = false;                        // for a service or a store app: not ours
};
struct FwNetwork {                              // one of the kinds of network this computer is on now
    int profile = 0;
    bool on = true, block_all = false, in_allowed = false, asks = true;
};
enum FwAnswer { FW_OPEN, FW_ASKS, FW_BLOCKS };

FwAnswer fw_answer(const FwNetwork &n, const std::vector<FwRule> &rules, const std::string &exe, int port);

enum FwState { FW_ALL_OPEN, FW_PART_OPEN, FW_WILL_ASK, FW_CLOSED };
FwState fw_state(const std::vector<FwNetwork> &networks, const std::vector<FwRule> &rules, const std::string &exe, int port);

// Windows' own, asked of it on a thread of its own (a fraction of a second)
void lan_firewall_look(int port);               // look again now, if it is not looking
FwState lan_firewall();                         // what it saw last; FW_ALL_OPEN until then
