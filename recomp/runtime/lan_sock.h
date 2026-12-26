// The few socket calls the LAN races need (lan_server.cpp, lan_client.cpp), the same on Windows and on Android. IPv4: a home network and the
// virtual ones (Radmin, Tailscale) have it, and finding a game needs its broadcast. Nothing here waits but lan_wait and lan_connect(ed).
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct LanAddr {
    uint32_t ip = 0;                        // 192.168.0.5 is 0xC0A80005
    uint16_t port = 0;
    bool operator==(const LanAddr &o) const { return ip == o.ip && port == o.port; }
    std::string text() const;               // "192.168.0.5"
};
bool lan_addr(const std::string &text, LanAddr &out);       // "192.168.0.5", the port as it was in out; false: not an address

// a socket, closed when it goes
class LanSock {
public:
    ~LanSock();
    LanSock(const LanSock &) = delete;
    LanSock &operator=(const LanSock &) = delete;
    int send(const void *data, size_t n);                   // how much of it went; 0: no room now; -1: the connection is over
    int receive(void *to, size_t room);                     // 0: nothing now; -1: the connection is over
    bool send_to(const LanAddr &to, const void *data, size_t n);
    int receive_from(LanAddr &from, void *to, size_t room); // 0: nothing now
    void finish();                                          // no more from us: the other side reads what is on its way, then the end
    const intptr_t h;
    explicit LanSock(intptr_t handle) : h(handle) {}
};
typedef std::shared_ptr<LanSock> LanSockPtr;

// here: only this computer reaches it (tests: Windows' firewall asks nothing then)
LanSockPtr lan_udp(uint16_t port, bool here);               // port 0: any, given with the first packet; null: the port is taken
LanSockPtr lan_listen(uint16_t port, bool here);            // null: the port is taken
LanSockPtr lan_accept(const LanSock &listener, LanAddr &from);
LanSockPtr lan_connect(const LanAddr &to, int wait_ms);     // null: nobody answers there
// the same without the wait: lan_connected says how it goes. 1: there; 0: no answer yet; -1: refused, a computer is there and nobody listens;
// -2: no way to it
LanSockPtr lan_connect_begin(const LanAddr &to);
int lan_connected(const LanSock &s, int wait_ms = 0);

struct LanWait {
    const LanSock *s;
    bool room = false;                      // waits for room to send too
};
void lan_wait(const std::vector<LanWait> &on, int ms);      // until one of them has something, ms at most

struct LanNetwork {
    uint32_t ip, mask;
};
std::vector<LanNetwork> lan_networks();                     // this computer's addresses, but 127.0.0.1; the ones with a router first
