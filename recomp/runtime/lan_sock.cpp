#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)       // (some SDKs have it for drivers only)
#endif
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "lan_sock.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace {
#ifdef _WIN32
typedef SOCKET Handle;
const Handle kNone = INVALID_SOCKET;
bool ready()
{
    static const bool ok = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
    return ok;
}
bool no_room() { return WSAGetLastError() == WSAEWOULDBLOCK; }
void no_wait(Handle s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
void shut(Handle s) { closesocket(s); }
int wait_on(WSAPOLLFD *p, size_t n, int ms) { return WSAPoll(p, (ULONG)n, ms); }
typedef WSAPOLLFD Poll;
const int kSendFlags = 0;
#else
typedef int Handle;
const Handle kNone = -1;
bool ready() { return true; }
bool no_room() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }
void no_wait(Handle s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
void shut(Handle s) { close(s); }
int wait_on(pollfd *p, size_t n, int ms) { return poll(p, (nfds_t)n, ms); }
typedef pollfd Poll;
const int kSendFlags = MSG_NOSIGNAL;
#endif

sockaddr_in place(const LanAddr &a)
{
    sockaddr_in s = {};
    s.sin_family = AF_INET;
    s.sin_port = htons(a.port);
    s.sin_addr.s_addr = htonl(a.ip);
    return s;
}
LanAddr address(const sockaddr_in &s)
{
    LanAddr a;
    a.ip = ntohl(s.sin_addr.s_addr), a.port = ntohs(s.sin_port);
    return a;
}
void option(Handle s, int level, int name, int value) { setsockopt(s, level, name, (const char *)&value, sizeof value); }

LanSockPtr made(int type, int protocol)
{
    if (!ready()) return nullptr;
    const Handle s = socket(AF_INET, type, protocol);
    if (s == kNone) return nullptr;
    no_wait(s);
    return std::make_shared<LanSock>((intptr_t)s);
}
bool take_port(const LanSock &s, uint16_t port, bool here)
{
#ifdef _WIN32
    option((Handle)s.h, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);        // another game that hosts here keeps its port, and we are told
#else
    option((Handle)s.h, SOL_SOCKET, SO_REUSEADDR, 1);               // (there it only means: a port just let go can be had again)
#endif
    LanAddr a;
    a.ip = here ? 0x7F000001u : 0, a.port = port;
    const sockaddr_in at = place(a);
    return bind((Handle)s.h, (const sockaddr *)&at, sizeof at) == 0;
}
}   // namespace

std::string LanAddr::text() const
{
    return std::to_string(ip >> 24) + "." + std::to_string(ip >> 16 & 255) + "." + std::to_string(ip >> 8 & 255) + "." + std::to_string(ip & 255);
}

bool lan_addr(const std::string &text, LanAddr &out)
{
    uint32_t ip = 0;
    size_t at = 0;
    for (int part = 0; part < 4; part++) {
        size_t n = 0;
        uint32_t v = 0;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9' && n < 4) v = v * 10 + (uint32_t)(text[at++] - '0'), n++;
        if (!n || n > 3 || v > 255) return false;
        ip = ip << 8 | v;
        if (part < 3 && (at >= text.size() || text[at++] != '.')) return false;
    }
    if (at != text.size() || !ip) return false;
    out.ip = ip;
    return true;
}

LanSock::~LanSock() { shut((Handle)h); }

int LanSock::send(const void *data, size_t n)
{
    const auto k = ::send((Handle)h, (const char *)data, (int)n, kSendFlags);
    return k >= 0 ? (int)k : no_room() ? 0 : -1;
}
int LanSock::receive(void *to, size_t room)
{
    const auto k = recv((Handle)h, (char *)to, (int)room, 0);
    return k > 0 ? (int)k : k < 0 && no_room() ? 0 : -1;
}
bool LanSock::send_to(const LanAddr &to, const void *data, size_t n)
{
    const sockaddr_in at = place(to);
    return sendto((Handle)h, (const char *)data, (int)n, kSendFlags, (const sockaddr *)&at, sizeof at) == (int)n;
}
int LanSock::receive_from(LanAddr &from, void *to, size_t room)
{
    sockaddr_in at = {};
    socklen_t len = sizeof at;
    const auto k = recvfrom((Handle)h, (char *)to, (int)room, 0, (sockaddr *)&at, &len);
    if (k <= 0) return 0;
    from = address(at);
    return (int)k;
}
void LanSock::finish()
{
#ifdef _WIN32
    shutdown((Handle)h, SD_SEND);
#else
    shutdown((Handle)h, SHUT_WR);
#endif
}

LanSockPtr lan_udp(uint16_t port, bool here)
{
    LanSockPtr s = made(SOCK_DGRAM, IPPROTO_UDP);
    if (!s) return nullptr;
#ifdef _WIN32
    // a packet to somebody who has gone comes back as an error of the next receive_from, in place of what is there: not wanted
    BOOL off = FALSE;
    DWORD got = 0;
    WSAIoctl((Handle)s->h, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
#endif
    option((Handle)s->h, SOL_SOCKET, SO_BROADCAST, 1);
    if ((port || here) && !take_port(*s, port, here)) return nullptr;
    return s;
}
LanSockPtr lan_listen(uint16_t port, bool here)
{
    LanSockPtr s = made(SOCK_STREAM, IPPROTO_TCP);
    if (!s || !take_port(*s, port, here) || listen((Handle)s->h, 16) != 0) return nullptr;
    return s;
}
LanSockPtr lan_accept(const LanSock &listener, LanAddr &from)
{
    sockaddr_in at = {};
    socklen_t len = sizeof at;
    const Handle s = accept((Handle)listener.h, (sockaddr *)&at, &len);
    if (s == kNone) return nullptr;
    no_wait(s);
    option(s, IPPROTO_TCP, TCP_NODELAY, 1);
    from = address(at);
    return std::make_shared<LanSock>((intptr_t)s);
}
LanSockPtr lan_connect_begin(const LanAddr &to)
{
    LanSockPtr s = made(SOCK_STREAM, IPPROTO_TCP);
    if (!s) return nullptr;
    option((Handle)s->h, IPPROTO_TCP, TCP_NODELAY, 1);
    const sockaddr_in at = place(to);
    return connect((Handle)s->h, (const sockaddr *)&at, sizeof at) == 0 || no_room() ? s : nullptr;
}
int lan_connected(const LanSock &s, int wait_ms)
{
#ifdef _WIN32
    // (not by WSAPoll: it says nothing of a refused connection on older ones)
    fd_set room, bad;
    FD_ZERO(&room);
    FD_ZERO(&bad);
    FD_SET((Handle)s.h, &room);
    FD_SET((Handle)s.h, &bad);
    timeval t = {wait_ms / 1000, (wait_ms % 1000) * 1000};
    if (select((int)s.h + 1, nullptr, &room, &bad, &t) <= 0) return 0;
    const int refused = WSAECONNREFUSED;
#else
    pollfd p = {(Handle)s.h, POLLOUT, 0};
    if (poll(&p, 1, wait_ms) <= 0) return 0;
    const int refused = ECONNREFUSED;
#endif
    int error = 0;
    socklen_t len = sizeof error;
    if (getsockopt((Handle)s.h, SOL_SOCKET, SO_ERROR, (char *)&error, &len) != 0) return -2;
    return !error ? 1 : error == refused ? -1 : -2;
}
LanSockPtr lan_connect(const LanAddr &to, int wait_ms)
{
    const LanSockPtr s = lan_connect_begin(to);
    return s && lan_connected(*s, wait_ms) > 0 ? s : nullptr;
}

void lan_wait(const std::vector<LanWait> &on, int ms)
{
    std::vector<Poll> p;
    for (const LanWait &w : on) {
        Poll x = {};
        x.fd = (Handle)w.s->h;
        x.events = (short)(POLLIN | (w.room ? POLLOUT : 0));
        p.push_back(x);
    }
    if (p.empty() || wait_on(p.data(), p.size(), ms) < 0) std::this_thread::sleep_for(std::chrono::milliseconds(std::min(ms, 10)));
}

std::vector<LanNetwork> lan_networks()
{
    std::vector<LanNetwork> with, without;          // a router: the home network; none: Radmin's and other virtual ones, as a rule
    const auto add = [](std::vector<LanNetwork> &to, uint32_t ip, uint32_t mask) {
        if (ip >> 24 != 127 && ip >> 16 != 0xA9FE && ip) to.push_back({ip, mask});      // (169.254: no network has given it an address)
    };
#ifdef _WIN32
    ULONG size = 32768;
    std::vector<char> room(size);
    const auto first = [&] { return (IP_ADAPTER_ADDRESSES *)room.data(); };
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG e = GetAdaptersAddresses(AF_INET, flags, nullptr, first(), &size);
    if (e == ERROR_BUFFER_OVERFLOW) room.resize(size), e = GetAdaptersAddresses(AF_INET, flags, nullptr, first(), &size);
    if (e != NO_ERROR) return with;
    for (const IP_ADAPTER_ADDRESSES *a = first(); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (const IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
            const uint32_t bits = u->OnLinkPrefixLength;
            add(a->FirstGatewayAddress ? with : without, address(*(const sockaddr_in *)u->Address.lpSockaddr).ip, bits >= 32 ? ~0u : bits ? ~0u << (32 - bits) : 0);
        }
    }
#else
    ifaddrs *all = nullptr;
    if (getifaddrs(&all) != 0) return with;
    for (const ifaddrs *a = all; a; a = a->ifa_next)
        if (a->ifa_addr && a->ifa_netmask && a->ifa_addr->sa_family == AF_INET && (a->ifa_flags & IFF_UP))
            add(with, address(*(const sockaddr_in *)a->ifa_addr).ip, address(*(const sockaddr_in *)a->ifa_netmask).ip);
    freeifaddrs(all);
#endif
    with.insert(with.end(), without.begin(), without.end());
    return with;
}
