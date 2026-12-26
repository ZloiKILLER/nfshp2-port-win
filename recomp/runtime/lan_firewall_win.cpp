// Windows' own firewall, read by its COM objects (netfw.h). Read only.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <netfw.h>
#include <oleauto.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>

#include "lan_firewall.h"

namespace {
std::atomic<int> g_state{FW_ALL_OPEN};
std::atomic<bool> g_looking{false};

template <class T> struct Com {
    T *p = nullptr;
    ~Com() { if (p) p->Release(); }
    T *operator->() const { return p; }
};
// a word of a rule's
template <class R> std::string word(R *rule, HRESULT (STDMETHODCALLTYPE R::*get)(BSTR *))
{
    BSTR b = nullptr;
    std::string s;
    if (SUCCEEDED((rule->*get)(&b)) && b) {
        char text[1024];
        const int n = WideCharToMultiByte(CP_UTF8, 0, b, -1, text, sizeof text, nullptr, nullptr);
        if (n > 1) s.assign(text, (size_t)n - 1);
    }
    SysFreeString(b);
    return s;
}
template <class R, class V> V value(R *rule, HRESULT (STDMETHODCALLTYPE R::*get)(V *), V other)
{
    V v = other;
    return SUCCEEDED((rule->*get)(&v)) ? v : other;
}
std::string whole_path(const std::string &app)          // "%ProgramFiles%\\..."
{
    if (app.find('%') == std::string::npos) return app;
    wchar_t w[1024], out[1024];
    char text[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, app.c_str(), -1, w, 1024)) return app;
    const DWORD n = ExpandEnvironmentStringsW(w, out, 1024);
    return n && n <= 1024 && WideCharToMultiByte(CP_UTF8, 0, out, -1, text, sizeof text, nullptr, nullptr) ? text : app;
}

// the rules for what comes in, those that are on
bool read_rules(INetFwPolicy2 *policy, std::vector<FwRule> &rules)
{
    Com<INetFwRules> all;
    Com<IUnknown> list;
    Com<IEnumVARIANT> each;
    if (FAILED(policy->get_Rules(&all.p)) || FAILED(all->get__NewEnum(&list.p)) || FAILED(list->QueryInterface(__uuidof(IEnumVARIANT), (void **)&each.p))) return false;
    for (;;) {
        VARIANT v;
        VariantInit(&v);
        ULONG n = 0;
        if (each->Next(1, &v, &n) != S_OK || !n) break;
        Com<INetFwRule> r;
        if (v.vt == VT_DISPATCH && v.pdispVal) v.pdispVal->QueryInterface(__uuidof(INetFwRule), (void **)&r.p);
        VariantClear(&v);
        if (!r.p || value(r.p, &INetFwRule::get_Enabled, (VARIANT_BOOL)VARIANT_FALSE) == VARIANT_FALSE) continue;
        if (value(r.p, &INetFwRule::get_Direction, NET_FW_RULE_DIR_OUT) != NET_FW_RULE_DIR_IN) continue;
        FwRule f;
        f.allow = value(r.p, &INetFwRule::get_Action, NET_FW_ACTION_BLOCK) == NET_FW_ACTION_ALLOW;
        f.protocol = (int)value(r.p, &INetFwRule::get_Protocol, 256L);
        if (f.protocol != 6 && f.protocol != 17 && f.protocol != 256) continue;
        f.ports = word(r.p, &INetFwRule::get_LocalPorts);
        f.app = whole_path(word(r.p, &INetFwRule::get_ApplicationName));
        f.profiles = (int)value(r.p, &INetFwRule::get_Profiles, 0x7FFFFFFFL);
        const std::string from = word(r.p, &INetFwRule::get_RemoteAddresses);
        f.some_only = !from.empty() && from != "*" && from.find("LocalSubnet") == std::string::npos;
        f.others = !word(r.p, &INetFwRule::get_ServiceName).empty();
        VARIANT on;                             // for some network adapters only (the containers' and the virtual machines')
        VariantInit(&on);
        if (SUCCEEDED(r->get_Interfaces(&on)) && on.vt != VT_EMPTY && on.vt != VT_NULL) f.others = true;
        VariantClear(&on);
        // a store app's rule names no program: some have its package, some only the user it is installed for
        Com<INetFwRule3> more;
        if (SUCCEEDED(r->QueryInterface(__uuidof(INetFwRule3), (void **)&more.p)) &&
            (!word(more.p, &INetFwRule3::get_LocalAppPackageId).empty() || (f.app.empty() && !word(more.p, &INetFwRule3::get_LocalUserOwner).empty()))) f.others = true;
        rules.push_back(f);
    }
    return true;
}

// false: it does not say
bool look(int port, FwState &state)
{
    Com<INetFwPolicy2> policy;
    if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2), (void **)&policy.p))) return false;
    long now = 0;
    if (FAILED(policy->get_CurrentProfileTypes(&now))) return false;
    std::vector<FwNetwork> networks;
    bool any_on = false;
    for (const NET_FW_PROFILE_TYPE2 kind : {NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC}) {
        if (!(now & kind)) continue;
        VARIANT_BOOL on = VARIANT_FALSE, all = VARIANT_FALSE, quiet = VARIANT_FALSE;
        NET_FW_ACTION other = NET_FW_ACTION_BLOCK;
        policy->get_FirewallEnabled(kind, &on);
        policy->get_BlockAllInboundTraffic(kind, &all);
        policy->get_NotificationsDisabled(kind, &quiet);
        policy->get_DefaultInboundAction(kind, &other);
        networks.push_back({(int)kind, on != VARIANT_FALSE, all != VARIANT_FALSE, other == NET_FW_ACTION_ALLOW, quiet == VARIANT_FALSE});
        any_on |= on != VARIANT_FALSE;
    }
    std::vector<FwRule> rules;
    if (any_on && !read_rules(policy.p, rules)) return false;
    wchar_t w[1024];
    char exe[2048] = "";
    GetModuleFileNameW(nullptr, w, 1024);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, exe, sizeof exe, nullptr, nullptr);
    state = fw_state(networks, rules, exe, port);
    return true;
}
}   // namespace

void lan_firewall_look(int port)
{
    if (g_looking.exchange(true)) return;
    std::thread([port] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        FwState s = FW_ALL_OPEN;
        const bool known = look(port, s);
        if (SUCCEEDED(com)) CoUninitialize();
        static const char *const words[] = {"open", "open on some of the networks", "will ask", "holds the others back"};
        static std::atomic<int> said{-1};
        if (const int now = known ? s : 4; said.exchange(now) != now) fprintf(stderr, "lan: Windows' firewall: %s\n", known ? words[s] : "says nothing");
        g_state = known ? s : FW_ALL_OPEN;
        g_looking = false;
    }).detach();
}
FwState lan_firewall() { return (FwState)g_state.load(); }
