#include "rules/presets.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "rules/report.h"
#include "tools/json_read.h"

namespace melange::rules::presets {
namespace fs = std::filesystem;

std::string Slug(std::string_view name) {
    std::string out;
    bool dash = false;
    for (char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7f) return "";
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (alnum) {
            if (dash && !out.empty()) out += '-';
            dash = false;
            out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        } else {
            dash = true;
        }
        if (out.size() >= kMaxSlug) break;
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

bool ValidSlug(std::string_view s) {
    if (s.empty() || s.size() > kMaxSlug || s.front() == '-' || s.back() == '-') return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

const char* ResultName(Result r) {
    switch (r) {
        case Result::Ok: return "ok";
        case Result::NotFound: return "not-found";
        case Result::Exists: return "exists";
        case Result::Full: return "full";
        case Result::BadName: return "bad-name";
        case Result::Invalid: return "invalid";
        case Result::Io: return "io";
    }
    return "?";
}

namespace {
fs::path FileOf(const std::wstring& dir, std::string_view slug) {
    return fs::path(dir) / fs::path(std::wstring(slug.begin(), slug.end()) + L".json");
}

bool ReadAll(const fs::path& p, std::string* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool WriteAtomic(const fs::path& p, const std::string& text) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!f) {
            f.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// `text` with its "name" member set; canonical JSON. "" when the text is not a JSON object.
std::string WithName(std::string_view text, std::string_view name) {
    json::Value v;
    json::Error e;
    if (!json::Parse(text, &v, &e, kMaxDocBytes) || !v.IsObject()) return "";
    bool found = false;
    for (auto& [k, x] : v.members)
        if (k == "name") {
            x = json::Value{};
            x.type = json::Type::String;
            x.string = std::string(name);
            found = true;
        }
    if (!found) {
        json::Value s;
        s.type = json::Type::String;
        s.string = std::string(name);
        v.members.emplace_back("name", std::move(s));
    }
    std::string out;
    return Canonical(v, &out) ? out : std::string();
}

int64_t Modified(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return 0;
    // file_time_type -> seconds since 1970 (the file clock's epoch is 1601 on Windows).
    const auto sys = std::chrono::time_point_cast<std::chrono::seconds>(t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return sys.time_since_epoch().count();
}

std::string DisplayName(const std::string& text) {
    json::Value v;
    json::Error e;
    if (json::Parse(text, &v, &e, kMaxDocBytes) && v.IsObject())
        if (const json::Value* n = v.Get("name"); n && n->IsString()) return n->string;
    return "";
}

size_t CountFiles(const std::wstring& dir) {
    std::error_code ec;
    size_t n = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        if (p.extension() == L".json" && ValidSlug(p.stem().string())) ++n;
    }
    return n;
}
}  // namespace

std::vector<Info> List(const std::wstring& dir, const Registry& reg) {
    std::vector<Info> out;
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        std::error_code e2;
        if (!it->is_regular_file(e2) || p.extension() != L".json" || !ValidSlug(p.stem().string())) continue;
        files.push_back(p);
    }
    std::sort(files.begin(), files.end());
    if (files.size() > kMaxPresets) files.resize(kMaxPresets);
    for (const fs::path& p : files) {
        Info i;
        i.slug = p.stem().string();
        std::error_code e2;
        i.bytes = static_cast<uint64_t>(fs::file_size(p, e2));
        i.modified = Modified(p);
        std::string text;
        if (!ReadAll(p, &text)) {
            i.problems.push_back({"", "format", "the file cannot be read", false, 0, 0, {}});
            i.name = i.slug;
            out.push_back(std::move(i));
            continue;
        }
        Resolved r;
        i.problems = ValidateText(text, reg, &r);
        i.valid = i.problems.empty();
        i.name = DisplayName(text);
        if (i.name.empty()) i.name = i.slug;
        if (i.valid) {
            i.mode = r.mode;
            std::vector<Change> ch;
            const std::string base = BaseOf(r.mode, reg);
            if (!base.empty() && DiffResolved(base, r.canonical, &ch, nullptr)) i.changes = static_cast<int>(ch.size());
        }
        out.push_back(std::move(i));
    }
    return out;
}

Result Load(const std::wstring& dir, std::string_view slug, const Registry& reg, std::string* text, std::vector<Problem>* problems) {
    if (!ValidSlug(slug)) return Result::NotFound;
    std::string t;
    if (!ReadAll(FileOf(dir, slug), &t)) return Result::NotFound;
    if (text) *text = t;
    auto found = ValidateText(t, reg, nullptr);
    if (!found.empty()) {
        if (problems) *problems = std::move(found);
        return Result::Invalid;
    }
    return Result::Ok;
}

Result Save(const std::wstring& dir, std::string_view name, std::string_view docText, bool overwrite, const Registry& reg,
            std::string* slugOut, std::vector<Problem>* problems) {
    const std::string slug = Slug(name);
    size_t chars = 0;
    for (char c : name)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++chars;
    if (slug.empty() || chars > kMaxNameChars) return Result::BadName;
    auto found = ValidateText(docText, reg, nullptr);
    if (!found.empty()) {
        if (problems) *problems = std::move(found);
        return Result::Invalid;
    }
    const fs::path p = FileOf(dir, slug);
    std::error_code ec;
    const bool exists = fs::exists(p, ec);
    if (exists && !overwrite) return Result::Exists;
    if (!exists && CountFiles(dir) >= kMaxPresets) return Result::Full;
    const std::string text = WithName(docText, name);
    if (text.empty() || text.size() > kMaxDocBytes) return Result::Invalid;
    if (!WriteAtomic(p, text + "\n")) return Result::Io;
    if (slugOut) *slugOut = slug;
    return Result::Ok;
}

Result Delete(const std::wstring& dir, std::string_view slug) {
    if (!ValidSlug(slug)) return Result::NotFound;
    std::error_code ec;
    return fs::remove(FileOf(dir, slug), ec) ? Result::Ok : (ec ? Result::Io : Result::NotFound);
}

Result Rename(const std::wstring& dir, std::string_view slug, std::string_view newName, std::string* newSlug) {
    if (!ValidSlug(slug)) return Result::NotFound;
    const std::string ns = Slug(newName);
    size_t chars = 0;
    for (char c : newName)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++chars;
    if (ns.empty() || chars > kMaxNameChars) return Result::BadName;
    const fs::path from = FileOf(dir, slug), to = FileOf(dir, ns);
    std::string text;
    if (!ReadAll(from, &text)) return Result::NotFound;
    std::error_code ec;
    if (ns != slug && fs::exists(to, ec)) return Result::Exists;
    const std::string renamed = WithName(text, newName);
    if (renamed.empty()) return Result::Invalid;
    if (!WriteAtomic(to, renamed + "\n")) return Result::Io;
    if (ns != slug) fs::remove(from, ec);
    if (newSlug) *newSlug = ns;
    return Result::Ok;
}

}  // namespace melange::rules::presets
