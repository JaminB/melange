#include "rules/report.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "rules/fields.h"

namespace melange::rules {
namespace {
using json::Value;

std::string Scalar(const Value& v) {
    std::string s;
    if (v.IsString() || v.IsBool() || v.IsNumber()) return Canonical(v, &s) ? s : std::string();
    return "";
}

const Value* Obj(const Value& doc, const char* key) {
    const Value* v = doc.Get(key);
    return v && v->IsObject() ? v : nullptr;
}

bool ParseObj(std::string_view text, Value* out, std::string* why) {
    json::Error e;
    if (!json::Parse(text, out, &e, 1 << 20) || !out->IsObject()) {
        if (why) *why = "not a JSON object";
        return false;
    }
    return true;
}

const char* kWeaponFields[3] = {"ammo", "crate", "delay"};   // the resolved entry is [ammo, crate, delay]

std::string Num(int64_t v) { return std::to_string(v); }

std::string UnitText(int64_t v, const std::string& unit) {
    char buf[48];
    if (unit == "ms") return v % 1000 == 0 ? Num(v / 1000) + " s" : Num(v) + " ms";
    if (unit == "permille") {
        if (v % 10 == 0) return Num(v / 10) + "%";
        snprintf(buf, sizeof buf, "%lld.%lld%%", static_cast<long long>(v / 10), static_cast<long long>(v < 0 ? -(v % 10) : v % 10));
        return buf;
    }
    if (unit == "%") return Num(v) + "%";
    if (unit == "s") return Num(v) + " s";
    if (unit == "hp") return Num(v) + " hp";
    return Num(v);
}

std::string Unquote(const std::string& s) { return s.size() >= 2 && s.front() == '"' ? s.substr(1, s.size() - 2) : s; }

// A roster value for people: "" is "unset", a level 6 is "6 (God)", strings lose their quotes.
std::string AiText(const std::string& field, const std::string& v) {
    if (v.empty()) return "unset";
    if (field == "level") return v == "6" ? "6 (God)" : v;
    return Unquote(v);
}
// A side's canonical list (["ST:dbba0","ST:dbba1"] or [1,3]) as "ST:dbba0, ST:dbba1"; "" is "none".
std::string SideText(const std::string& v) {
    if (v.empty()) return "none";
    std::string s;
    for (char c : v)
        if (c != '[' && c != ']' && c != '"') s += c == ',' ? std::string(", ") : std::string(1, c);
    return s;
}

std::string FieldText(const Field& f, const std::string& s) {
    if (s.empty()) return "unset";
    if (f.type == FieldType::Bool) return s == "true" ? "on" : "off";
    if (f.type == FieldType::StrEnum) {
        const std::string key = Unquote(s);
        for (int i = 0; i < f.nOptions; ++i)
            if (f.options[i].key && key == f.options[i].key) return f.options[i].label;
        return key;
    }
    const int64_t v = strtoll(s.c_str(), nullptr, 10);
    if (f.type == FieldType::Enum)
        for (int i = 0; i < f.nOptions; ++i)
            if (f.options[i].value == v) return f.options[i].label;
    return UnitText(v, f.unit ? f.unit : "");
}

std::string WeaponText(const std::string& field, const std::string& s) {
    if (s.empty()) return "unset";
    const int64_t v = strtoll(s.c_str(), nullptr, 10);
    if (field == "ammo") return v < 0 ? "infinite" : v == 0 ? "none" : Num(v);
    if (field == "delay") return v == 0 ? "none" : Num(v) + (v == 1 ? " turn" : " turns");
    return Num(v);
}

std::string SettingText(const SettingDecl* d, const std::string& s) {
    if (s.empty()) return "unset";
    if (!d) return s;
    if (d->type == SettingType::Bool) return s == "true" ? "on" : "off";
    if (d->type == SettingType::Enum) {
        const std::string key = Unquote(s);
        for (size_t i = 0; i < d->options.size(); ++i)
            if (d->options[i] == key) return i < d->labels.size() && !d->labels[i].empty() ? d->labels[i] : key;
        return key;
    }
    return UnitText(strtoll(s.c_str(), nullptr, 10), d->unit);
}
}  // namespace

bool DiffResolved(std::string_view a, std::string_view b, std::vector<Change>* out, std::string* why) {
    Value da, db;
    if (!ParseObj(a, &da, why) || !ParseObj(b, &db, why)) return false;
    out->clear();
    auto str = [](const Value& d, const char* k) {
        const Value* v = d.Get(k);
        return v && v->IsString() ? v->string : std::string();
    };
    if (str(da, "mode") != str(db, "mode")) {
        Change c;
        c.kind = "mode", c.path = "mode", c.key = "mode";
        c.from = "\"" + str(da, "mode") + "\"", c.to = "\"" + str(db, "mode") + "\"";
        out->push_back(c);
    }
    const Value* sa = Obj(da, "scheme");
    const Value* sb = Obj(db, "scheme");
    size_t nf = 0;
    const Field* fields = Fields(&nf);
    for (size_t i = 0; i < nf; ++i) {
        const Value* va = sa ? sa->Get(fields[i].name) : nullptr;
        const Value* vb = sb ? sb->Get(fields[i].name) : nullptr;
        const std::string x = va ? Scalar(*va) : "", y = vb ? Scalar(*vb) : "";
        if (x == y) continue;
        Change c;
        c.kind = "scheme", c.key = fields[i].name, c.path = std::string("scheme.") + fields[i].name, c.from = x, c.to = y;
        out->push_back(c);
    }
    const Value* wa = Obj(da, "weapons");
    const Value* wb = Obj(db, "weapons");
    size_t nw = 0;
    const Weapon* weapons = Weapons(&nw);
    for (size_t i = 0; i < nw; ++i) {
        const Value* ea = wa ? wa->Get(weapons[i].key) : nullptr;
        const Value* eb = wb ? wb->Get(weapons[i].key) : nullptr;
        for (size_t k = 0; k < 3; ++k) {
            auto at = [&](const Value* e) {
                return e && e->IsArray() && e->items.size() == 3 ? Scalar(e->items[k]) : std::string();
            };
            const std::string x = at(ea), y = at(eb);
            if (x == y) continue;
            Change c;
            c.kind = "weapon", c.key = weapons[i].key, c.field = kWeaponFields[k];
            c.path = std::string("weapons.") + weapons[i].key + "." + kWeaponFields[k];
            c.from = x, c.to = y;
            out->push_back(c);
        }
    }
    {
        // teams: worms.1..worms.4 ("" = the lobby's own count) and spawns (an absent member is the engine's own).
        const Value* ta = Obj(da, "teams");
        const Value* tb = Obj(db, "teams");
        auto worm = [](const Value* t, size_t i) {
            const Value* w = t ? t->Get("worms") : nullptr;
            const std::string s = w && w->IsArray() && i < w->items.size() ? Scalar(w->items[i]) : std::string();
            return s == "0" ? std::string() : s;   // 0 and absent both keep the lobby's count
        };
        auto spawns = [](const Value* t) {
            const Value* v = t ? t->Get("spawns") : nullptr;
            return v && v->IsString() ? "\"" + v->string + "\"" : std::string("\"engine\"");
        };
        for (size_t i = 0; i < 4; ++i) {
            const std::string x = worm(ta, i), y = worm(tb, i);
            if (x == y) continue;
            Change c;
            c.kind = "teams", c.key = "worms." + std::to_string(i + 1), c.path = "teams." + c.key, c.from = x, c.to = y;
            out->push_back(c);
        }
        const std::string x = spawns(ta), y = spawns(tb);
        if (x != y) {
            Change c;
            c.kind = "teams", c.key = "spawns", c.path = "teams.spawns", c.from = x, c.to = y;
            out->push_back(c);
        }
        auto slots = [](const Value* t) {   // an absent key is 16
            const Value* v = t ? t->Get("slots") : nullptr;
            return v && v->IsInteger() ? Scalar(*v) : std::string("16");
        };
        const std::string sx = slots(ta), sy = slots(tb);
        if (sx != sy) {
            Change c;
            c.kind = "teams", c.key = "slots", c.path = "teams.slots", c.from = sx, c.to = sy;
            out->push_back(c);
        }
        // Melange 0.21's roster: max (absent = 4), sides.N (the side's list as JSON), ai.N.<field> (absent brain =
        // "mentat" while the entry exists) and takeover.on / level / afkTurns (absent = off).
        auto add = [&](const std::string& key, const std::string& field, const std::string& x, const std::string& y) {
            if (x == y) return;
            Change c;
            c.kind = "teams", c.key = key, c.field = field, c.path = "teams." + key, c.from = x, c.to = y;
            out->push_back(c);
        };
        auto maxOf = [](const Value* t) {
            const Value* v = t ? t->Get("max") : nullptr;
            return v && v->IsInteger() ? Scalar(*v) : std::string("4");
        };
        add("max", "", maxOf(ta), maxOf(tb));
        auto arr = [](const Value* t, const char* key) -> const Value* {
            const Value* v = t ? t->Get(key) : nullptr;
            return v && v->IsArray() ? v : nullptr;
        };
        const Value* sidesA = arr(ta, "sides");
        const Value* sidesB = arr(tb, "sides");
        const size_t ns = std::max(sidesA ? sidesA->items.size() : 0, sidesB ? sidesB->items.size() : 0);
        for (size_t i = 0; i < ns; ++i) {
            auto side = [&](const Value* s) {
                std::string j;
                return s && i < s->items.size() && Canonical(s->items[i], &j) ? j : std::string();
            };
            add("sides." + std::to_string(i + 1), "", side(sidesA), side(sidesB));
        }
        const Value* aa = arr(ta, "ai");
        const Value* ab = arr(tb, "ai");
        const size_t na = std::max(aa ? aa->items.size() : 0, ab ? ab->items.size() : 0);
        static const char* kAiFields[] = {"name", "level", "persona", "worms", "side", "owner", "seed", "brain"};
        for (size_t i = 0; i < na; ++i)
            for (const char* f : kAiFields) {
                auto at = [&](const Value* a) {
                    const Value* e = a && i < a->items.size() && a->items[i].IsObject() ? &a->items[i] : nullptr;
                    if (!e) return std::string();
                    const Value* v = e->Get(f);
                    if (!v) return std::strcmp(f, "brain") == 0 ? std::string("\"") + kDefaultBrain + "\"" : std::string();
                    return Scalar(*v);
                };
                add("ai." + std::to_string(i + 1) + "." + f, f, at(aa), at(ab));
            }
        auto take = [](const Value* t, const char* f) {
            const Value* o = t ? t->Get("takeover") : nullptr;
            const Value* v = o && o->IsObject() ? o->Get(f) : nullptr;
            if (!v) return std::strcmp(f, "on") == 0 ? std::string("false") : std::string();
            return Scalar(*v);
        };
        for (const char* f : {"on", "level", "afkTurns"}) add(std::string("takeover.") + f, f, take(ta, f), take(tb, f));
    }
    const Value* ma = Obj(da, "mods");
    const Value* mb = Obj(db, "mods");
    std::set<std::string> ids;
    for (const Value* m : {ma, mb})
        if (m)
            for (const auto& kv : m->members) ids.insert(kv.first);
    for (const std::string& id : ids) {
        const Value* oa = ma ? ma->Get(id) : nullptr;
        const Value* ob = mb ? mb->Get(id) : nullptr;
        std::set<std::string> keys;
        for (const Value* o : {oa, ob})
            if (o && o->IsObject())
                for (const auto& kv : o->members) keys.insert(kv.first);
        for (const std::string& key : keys) {
            const Value* va = oa && oa->IsObject() ? oa->Get(key) : nullptr;
            const Value* vb = ob && ob->IsObject() ? ob->Get(key) : nullptr;
            const std::string x = va ? Scalar(*va) : "", y = vb ? Scalar(*vb) : "";
            if (x == y) continue;
            Change c;
            c.kind = "setting", c.mod = id, c.key = key, c.path = "mods." + id + "." + key, c.from = x, c.to = y;
            out->push_back(c);
        }
    }
    return true;
}

std::string BaseOf(std::string_view modeId, const Registry& reg) {
    std::string text = std::string("{\"format\":\"") + kFormat + "\",\"mode\":\"";
    for (char c : modeId) {
        if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20) return "";
        text += c;
    }
    text += "\"}";
    Resolved r;
    return ValidateText(text, reg, &r).empty() ? r.canonical : std::string();
}

std::string ExplainResolved(std::string_view resolved, std::string_view name, const Registry& reg) {
    Value doc;
    if (!ParseObj(resolved, &doc, nullptr)) return "";
    const Value* mv = doc.Get("mode");
    if (!mv || !mv->IsString()) return "";
    const std::string base = BaseOf(mv->string, reg);
    if (base.empty()) return "";
    std::vector<Change> ch;
    if (!DiffResolved(base, resolved, &ch, nullptr)) return "";
    const Mode* mode = reg.FindMode(mv->string);
    std::string t;
    if (!name.empty()) t += "Rules: " + std::string(name) + "\n";
    t += "Mode: " + (mode && !mode->title.empty() ? mode->title : mv->string) + " (" + mv->string + ")\n";
    if (ch.empty()) return t + "No changes from the mode's defaults.\n";
    t += Num(static_cast<int64_t>(ch.size())) + (ch.size() == 1 ? " change" : " changes") + " from the mode's defaults.\n";
    bool head = false;
    for (const Change& c : ch) {
        if (c.kind != "scheme") continue;
        if (!head) t += "Game style:\n", head = true;
        const Field* f = FindField(c.key);
        t += "- " + std::string(f && f->label ? f->label : c.key.c_str()) + ": " + (f ? FieldText(*f, c.to) : c.to) + " (was " +
             (f ? FieldText(*f, c.from) : c.from) + ")\n";
    }
    head = false;
    for (size_t i = 0; i < ch.size();) {
        if (ch[i].kind != "weapon") {
            ++i;
            continue;
        }
        if (!head) t += "Weapons:\n", head = true;
        const std::string key = ch[i].key;
        std::string line = "- " + key + ":";
        bool first = true;
        for (; i < ch.size() && ch[i].kind == "weapon" && ch[i].key == key; ++i) {
            line += std::string(first ? " " : ", ") + ch[i].field + " " + WeaponText(ch[i].field, ch[i].to) + " (was " +
                    WeaponText(ch[i].field, ch[i].from) + ")";
            first = false;
        }
        t += line + "\n";
    }
    head = false;
    std::set<std::string> aiDone;
    for (const Change& c : ch) {
        if (c.kind != "teams") continue;
        if (!head) t += "Teams:\n", head = true;
        if (c.key == "spawns") {
            t += std::string("- ") + (Unquote(c.to) == "safe" ? "Safe spawns on" : "Safe spawns off") + "\n";
            continue;
        }
        if (c.key == "slots") {
            t += std::string("- ") + (c.to == "32" ? "Up to 32 worms" : "Up to 16 worms") + "\n";
            continue;
        }
        if (c.key == "max") {
            t += "- Up to " + c.to + " teams\n";
            continue;
        }
        if (c.key.compare(0, 6, "sides.") == 0) {
            t += "- Side " + c.key.substr(6) + ": " + SideText(c.to) + " (was " + SideText(c.from) + ")\n";
            continue;
        }
        if (c.key.compare(0, 9, "takeover.") == 0) {
            if (c.field == "on") t += std::string("- Seat takeover ") + (c.to == "true" ? "on" : "off") + "\n";
            else if (c.field == "level") t += "- Seat takeover level " + AiText("level", c.to) + " (was " + AiText("level", c.from) + ")\n";
            else t += "- Seat takeover after " + AiText("", c.to) + " idle turns (was " + AiText("", c.from) + ")\n";
            continue;
        }
        if (c.key.compare(0, 3, "ai.") == 0) {
            // One line per AI team: its changed fields in kAiFields order.
            const std::string n = c.key.substr(3, c.key.find('.', 3) - 3);
            if (aiDone.count(n)) continue;
            aiDone.insert(n);
            std::string line = "- AI team " + n + ":";
            bool first = true;
            for (const Change& x : ch)
                if (x.kind == "teams" && x.key.compare(0, 4 + n.size(), "ai." + n + ".") == 0) {
                    line += std::string(first ? " " : ", ") + x.field + " " + AiText(x.field, x.to) + " (was " + AiText(x.field, x.from) + ")";
                    first = false;
                }
            t += line + "\n";
            continue;
        }
        auto cnt = [](const std::string& v) { return v.empty() || v == "0" ? std::string("the lobby's count") : v; };
        t += "- Team " + c.key.substr(6) + " worms " + cnt(c.from) + " -> " + cnt(c.to) + "\n";
    }
    head = false;
    for (const Change& c : ch) {
        if (c.kind != "setting") continue;
        if (!head) t += "Mod settings:\n", head = true;
        const SettingDecl* d = nullptr;
        for (const SettingDecl* x : reg.MatchSettings(c.mod))
            if (x->key == c.key) d = x;
        const ModEntry* me = reg.FindMod(c.mod);
        t += "- " + (me && !me->name.empty() ? me->name : c.mod) + ", " + (d && !d->label.empty() ? d->label : c.key) + ": " +
             SettingText(d, c.to) + " (was " + SettingText(d, c.from) + ")\n";
    }
    return t;
}

namespace {
void Fill(const SettingDecl& d, const Value* v, SettingValue* out) {
    *out = {};
    switch (d.type) {
        case SettingType::Int:
            out->kind = SettingValue::Number;
            out->number = v && v->IsNumber() ? v->number : static_cast<double>(d.def.i);
            break;
        case SettingType::Bool:
            out->kind = SettingValue::Bool;
            out->boolean = v && v->IsBool() ? v->boolean : d.def.i != 0;
            break;
        case SettingType::Enum:
            out->kind = SettingValue::String;
            out->text = v && v->IsString() ? v->string : d.def.s;
            break;
    }
}
}  // namespace

bool ReadSetting(const Value* resolved, const Registry& reg, std::string_view mod, std::string_view key, SettingValue* out) {
    for (const SettingDecl* d : reg.MatchSettings(mod)) {
        if (d->key != key) continue;
        const Value* m = resolved ? resolved->Get("mods") : nullptr;
        const Value* o = m && m->IsObject() ? m->Get(mod) : nullptr;
        Fill(*d, o && o->IsObject() ? o->Get(key) : nullptr, out);
        return true;
    }
    return false;
}

std::vector<std::pair<std::string, SettingValue>> ReadSettings(const Value* resolved, const Registry& reg, std::string_view mod) {
    std::vector<std::pair<std::string, SettingValue>> out;
    for (const SettingDecl* d : reg.MatchSettings(mod)) {
        SettingValue v;
        ReadSetting(resolved, reg, mod, d->key, &v);
        out.emplace_back(d->key, std::move(v));
    }
    return out;
}

const json::Value* DocCache::Get(const std::string& sha256, const std::string& canonical) {
    if (sha != sha256 || sha.empty()) {
        json::Error e;
        doc = {};
        ok = json::Parse(canonical, &doc, &e, 1 << 20) && doc.IsObject();
        sha = sha256;
    }
    return ok ? &doc : nullptr;
}

}  // namespace melange::rules
