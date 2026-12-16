#include "launcher/phone/firewall.h"

#include <windows.h>

#include <netfw.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <vector>

#include "launcher/util.h"

namespace melange::launcher::phone {
namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t kRuleName[] = L"Melange phone video";

struct Com {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Com() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

struct Bstr {
    BSTR s;
    explicit Bstr(const wchar_t* text = nullptr) : s(text ? SysAllocString(text) : nullptr) {}
    Bstr(const Bstr&) = delete;
    ~Bstr() { SysFreeString(s); }
    std::wstring str() const { return s ? std::wstring(s, SysStringLen(s)) : std::wstring(); }
};

ComPtr<INetFwRules> Rules() {
    ComPtr<INetFwPolicy2> policy;
    ComPtr<INetFwRules> rules;
    if (SUCCEEDED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy)))) policy->get_Rules(&rules);
    return rules;
}

std::wstring Key(const std::wstring& path) {
    std::wstring full(32768, L'\0');
    const DWORD n = ExpandEnvironmentStringsW(path.c_str(), full.data(), static_cast<DWORD>(full.size()));
    return PathKey(n && n <= full.size() ? full.substr(0, n - 1) : path);
}

// Calls f(rule) for every enabled inbound UDP rule that names `program`.
template <class F>
void ForProgram(INetFwRules* rules, const std::wstring& program, F f) {
    ComPtr<IUnknown> unknown;
    ComPtr<IEnumVARIANT> each;
    if (!rules || FAILED(rules->get__NewEnum(&unknown)) || FAILED(unknown.As(&each))) return;
    const std::wstring want = Key(program);
    VARIANT v;
    VariantInit(&v);
    ULONG got = 0;
    while (each->Next(1, &v, &got) == S_OK && got) {
        ComPtr<INetFwRule> rule;
        if (v.vt == VT_DISPATCH && v.pdispVal && SUCCEEDED(v.pdispVal->QueryInterface(IID_PPV_ARGS(&rule)))) {
            Bstr app;
            NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
            VARIANT_BOOL on = VARIANT_FALSE;
            LONG protocol = 0;
            if (SUCCEEDED(rule->get_ApplicationName(&app.s)) && app.s && SUCCEEDED(rule->get_Direction(&dir)) && dir == NET_FW_RULE_DIR_IN &&
                SUCCEEDED(rule->get_Enabled(&on)) && on && SUCCEEDED(rule->get_Protocol(&protocol)) &&
                (protocol == NET_FW_IP_PROTOCOL_UDP || protocol == NET_FW_IP_PROTOCOL_ANY) && Key(app.str()) == want)
                f(rule.Get());
        }
        VariantClear(&v);
    }
}

bool Add(const std::wstring& program) {
    const ComPtr<INetFwRules> rules = Rules();
    if (!rules) return false;
    // Block rules (left by "Cancel" on a Windows prompt) would win over ours. Rules are only removed by name, which other
    // programs' rules may share: each is renamed to a name of ours first. Found first and removed after: the collection is
    // not changed while it is being walked.
    std::vector<ComPtr<INetFwRule>> blocks;
    ForProgram(rules.Get(), program, [&](INetFwRule* r) {
        NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
        if (SUCCEEDED(r->get_Action(&action)) && action == NET_FW_ACTION_BLOCK) blocks.emplace_back(r);
    });
    const Bstr old((std::wstring(kRuleName) + L" (old block)").c_str());
    for (const ComPtr<INetFwRule>& r : blocks)
        if (SUCCEEDED(r->put_Name(old.s))) rules->Remove(old.s);
    const Bstr name(kRuleName), app(program.c_str()), subnet(L"LocalSubnet"),
        about(L"Lets your phone show the game's picture over your home network. Added by Melange when you allowed it.");
    ComPtr<INetFwRule> rule;
    if (FAILED(CoCreateInstance(__uuidof(NetFwRule), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&rule)))) return false;
    rules->Remove(name.s);
    return SUCCEEDED(rule->put_Name(name.s)) && SUCCEEDED(rule->put_Description(about.s)) && SUCCEEDED(rule->put_ApplicationName(app.s)) &&
           SUCCEEDED(rule->put_Protocol(NET_FW_IP_PROTOCOL_UDP)) && SUCCEEDED(rule->put_RemoteAddresses(subnet.s)) &&
           SUCCEEDED(rule->put_Direction(NET_FW_RULE_DIR_IN)) && SUCCEEDED(rule->put_Action(NET_FW_ACTION_ALLOW)) &&
           SUCCEEDED(rule->put_Profiles(NET_FW_PROFILE2_ALL)) && SUCCEEDED(rule->put_Enabled(VARIANT_TRUE)) && SUCCEEDED(rules->Add(rule.Get()));
}

bool Remove() {
    const ComPtr<INetFwRules> rules = Rules();
    const Bstr name(kRuleName);
    return rules && SUCCEEDED(rules->Remove(name.s));
}
}  // namespace

Firewall FirewallState(const std::wstring& program) {
    const Com com;
    bool allow = false, block = false;
    ForProgram(Rules().Get(), program, [&](INetFwRule* r) {
        NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
        if (SUCCEEDED(r->get_Action(&action))) (action == NET_FW_ACTION_ALLOW ? allow : block) = true;
    });
    return block ? Firewall::Blocked : allow ? Firewall::Allowed : Firewall::Missing;
}

Asked AskFirewall(const std::wstring& runner, bool add) {
    const Com com;
    SHELLEXECUTEINFOW x{};
    x.cbSize = sizeof x;
    x.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    x.lpVerb = L"runas";
    x.lpFile = runner.c_str();
    x.lpParameters = add ? L"--phone-firewall add" : L"--phone-firewall remove";
    x.nShow = SW_HIDE;
    // Comes back once the prompt is answered, however long that takes: what is waited for below has the rights already.
    if (!ShellExecuteExW(&x)) return GetLastError() == ERROR_CANCELLED ? Asked::Refused : Asked::Failed;
    if (!x.hProcess) return Asked::Failed;
    DWORD code = 1;
    if (WaitForSingleObject(x.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(x.hProcess, &code);
    CloseHandle(x.hProcess);
    return code == 0 ? Asked::Done : Asked::Failed;
}

int FirewallMain(const std::vector<std::wstring>& args) {
    const Com com;
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] != L"--phone-firewall") continue;
        if (args[i + 1] == L"add") return Add(ExePath()) ? 0 : 1;
        if (args[i + 1] == L"remove") return Remove() ? 0 : 1;
    }
    return 2;
}
}  // namespace melange::launcher::phone
