// The rules draft file (draft.h). No game state: only the folder and file it is given.
#include "rules/draft.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>

#include "tools/json_read.h"

namespace melange::rules {
namespace fs = std::filesystem;

std::wstring ResolveDir(const std::string& iniDir, const std::wstring& gameDir, const std::wstring& documentsDir) {
    std::wstring d(iniDir.begin(), iniDir.end());   // the ini value is ASCII in practice; wider text is not supported
    for (wchar_t& c : d)
        if (c == L'/') c = L'\\';
    while (!d.empty() && (d.back() == L'\\' || d.back() == L' ')) d.pop_back();
    while (!d.empty() && d.front() == L' ') d.erase(d.begin());
    if (d.empty()) return documentsDir.empty() ? gameDir + L"\\Melange\\rules" : documentsDir + L"\\Melange\\rules";
    if ((d.size() > 1 && d[1] == L':') || d.rfind(L"\\\\", 0) == 0) return d;
    return gameDir + L"\\" + d;
}

std::string DraftJson(const DraftFile& d) {
    return std::string("{\"doc\":") + (d.doc.empty() ? "null" : d.doc) + ",\"format\":\"" + kDraftFormat + "\",\"rev\":" + std::to_string(d.rev) + "}";
}

bool ParseDraftJson(std::string_view text, DraftFile* out, std::string* why) {
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e)) {
        if (why) *why = "line " + std::to_string(e.line) + ": " + e.text;
        return false;
    }
    const json::Value* f = v.Get("format");
    const json::Value* rev = v.Get("rev");
    const json::Value* doc = v.Get("doc");
    if (!f || !f->IsString() || f->string != kDraftFormat || !rev || !rev->IsInteger() || rev->number < 0 || !doc) {
        if (why) *why = std::string("not a ") + kDraftFormat + " file";
        return false;
    }
    DraftFile d;
    d.rev = static_cast<uint64_t>(rev->number);
    if (!doc->IsNull() && !Canonical(*doc, &d.doc)) {
        if (why) *why = "the draft holds a number with a fraction";
        return false;
    }
    *out = std::move(d);
    return true;
}

bool ReadDraft(const std::wstring& dir, DraftFile* out, std::string* why) {
    const fs::path p = fs::path(dir) / L"draft.json";
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        *out = {};
        return true;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        if (why) *why = "cannot open draft.json";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return ParseDraftJson(text, out, why);
}

bool WriteDraft(const std::wstring& dir, const DraftFile& d, std::string* why) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path p = fs::path(dir) / L"draft.json";
    fs::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        const std::string text = DraftJson(d) + "\n";
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) {
            if (why) *why = "cannot write " + tmp.string();
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        if (why) *why = "cannot replace " + p.string();
        return false;
    }
    return true;
}

}  // namespace melange::rules
