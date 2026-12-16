#include "rules/phone_icons.h"

#include <miniz.h>

#include <algorithm>

#include "tools/hash.h"
#include "tools/json_mini.h"

namespace melange::rules::phone {
namespace jm = melange::jsonmini;
namespace {
constexpr size_t kBytes = static_cast<size_t>(kIconPx) * kIconPx * 4;

const Art* At(const std::map<std::string, Art>& m, const std::string& key) {
    const auto it = m.find(key);
    return it == m.end() ? nullptr : &it->second;
}

// The picture of a catalog weapon: its armed replacement, else the game's own.
const Art* VanillaArt(const Weapon& w, const std::string& container, const ArtSet& art, const LiveState& live) {
    if (live.reskins.count(container))
        if (const Art* a = At(art.reskins, container)) return a;
    const int slot = w.cell >= 0 ? IconSlot(VanillaIconCode(w.cell)) : -1;
    const auto it = art.slots.find(slot);
    return it == art.slots.end() ? nullptr : &it->second;
}
}  // namespace

bool Encode(const std::vector<uint8_t>& rgba64, Art* out) {
    if (rgba64.size() != kBytes) return false;
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(rgba64.data(), kIconPx, kIconPx, 4, &len, 6, MZ_FALSE);
    if (!png) return false;
    out->png.assign(static_cast<const char*>(png), len);
    mz_free(png);
    out->hash = hashutil::Sha256Hex(out->png.data(), out->png.size()).substr(0, kHashChars);
    return out->hash.size() == kHashChars;
}

void Blend(std::vector<uint8_t>* base, const std::vector<uint8_t>& over) {
    if (base->size() != kBytes || over.size() != kBytes) return;
    for (size_t i = 0; i < kBytes; i += 4) {
        const uint32_t a = over[i + 3];
        uint8_t* d = base->data() + i;
        for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>((over[i + c] * a + d[c] * (255 - a) + 127) / 255);
        d[3] = static_cast<uint8_t>(a + (d[3] * (255 - a) + 127) / 255);
    }
}

std::vector<Item> List(const std::vector<WeaponRow>& rows, const ArtSet& art, const LiveState& live) {
    std::vector<Item> out;
    for (const WeaponRow& r : rows) {
        const auto renamed = live.renames.find(r.container);
        const std::string name = renamed != live.renames.end() ? renamed->second
                                 : !r.vanillaName.empty()     ? r.vanillaName
                                                              : std::string(r.w->key);
        const Art* a = VanillaArt(*r.w, r.container, art, live);
        out.push_back({r.container, name, a ? a->hash : std::string()});
    }
    const size_t vanilla = out.size();
    for (const LiveClone& c : live.clones) {
        Item item{c.name, c.title, {}};
        const Art* a = c.ownIcon ? At(art.clones, c.name) : nullptr;
        for (size_t i = 0; i < vanilla; ++i) {
            if (rows[i].container != c.base) continue;
            if (item.name.empty()) item.name = out[i].name;
            if (!a) a = VanillaArt(*rows[i].w, rows[i].container, art, live);
        }
        if (item.name.empty()) item.name = c.name;
        if (a) item.hash = a->hash;
        out.push_back(std::move(item));
    }
    return out;
}

bool ParseWant(const json::Value& list, std::vector<std::string>* out) {
    out->clear();
    if (!list.IsArray() || list.items.size() > kMaxWant) return false;
    for (const json::Value& v : list.items) {
        if (!v.IsString() || v.string.size() != kHashChars ||
            !std::all_of(v.string.begin(), v.string.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
            return false;
        out->push_back(v.string);
    }
    return true;
}

std::string Base64(const std::string& in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const size_t n = std::min<size_t>(3, in.size() - i);
        uint32_t v = 0;
        for (size_t j = 0; j < 3; ++j) v = v << 8 | (j < n ? static_cast<uint8_t>(in[i + j]) : 0u);
        for (size_t j = 0; j < 4; ++j) out += j <= n ? k[(v >> (18 - 6 * j)) & 63] : '=';
    }
    return out;
}

std::string ListJson(bool ready, const std::vector<Item>& items) {
    jm::Arr list;
    for (const Item& i : items) {
        jm::Obj o;
        o.Str("id", i.id).Str("name", i.name);
        if (!i.hash.empty()) o.Str("icon", i.hash);
        list.Raw(o.End());
    }
    return jm::Obj().Bool("ready", ready).Raw("weapons", list.End()).End();
}

std::string IconsJson(bool ready, const ArtSet& art, const std::vector<std::string>& want) {
    jm::Arr list;
    for (const std::string& h : want) {
        const Art* found = nullptr;
        for (const auto& [slot, a] : art.slots)
            if (a.hash == h) found = &a;
        for (const auto* m : {&art.reskins, &art.clones})
            for (const auto& [name, a] : *m)
                if (a.hash == h) found = &a;
        if (found) list.Raw(jm::Obj().Str("hash", h).Str("png", Base64(found->png)).End());
    }
    return jm::Obj().Bool("ready", ready).Raw("icons", list.End()).End();
}

}  // namespace melange::rules::phone
