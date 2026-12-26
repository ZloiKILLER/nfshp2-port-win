// The server of a LAN race, inside the game of who hosts it: the lobby, the start, and passing the cars' places on (lan_wire.h). The host's own game is a
// player of it like any other, by 127.0.0.1. The race is the host's: when the host leaves, it is over for everybody. On a thread of its own, which stays
// for a while after that: the host may open the next one.
#pragma once
#include <cstdint>
#include <memory>
#include <string>

struct LanServerOptions {
    uint16_t port = 0;                      // TCP and UDP
    bool here = false;                      // only for this computer (tests)
    std::string owner;                      // who says this opens the race
    std::string fit;                        // what a game must be to race with ours (lan_client.h)
    int hold_ms = 10000;                    // how long a place is kept for a player whose connection broke
    int load_ms = 60000;                    // how long a race waits for a player to load
};

class LanServer {
public:
    static std::unique_ptr<LanServer> open(const LanServerOptions &options);       // null: the port is taken
    ~LanServer();
    bool stay();                            // the next race is about to be opened on it. false: too late, it has ended or is about to

private:
    struct Impl;
    explicit LanServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> d;
};
