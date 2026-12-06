#include "rules/fields.h"

#include <cctype>
#include <iterator>

namespace melange::rules {
namespace {
#include "rules/fields.inc"

bool IEq(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}
constexpr const char* kTagNames[kTagCount] = {"melee", "airstrike", "explosive", "thrown", "ballistic",
                                              "fire",  "animal",    "utility",   "movement"};
}  // namespace

const Field* Fields(size_t* n) {
    if (n) *n = std::size(kFields);
    return kFields;
}
const Weapon* Weapons(size_t* n) {
    if (n) *n = std::size(kWeapons);
    return kWeapons;
}
const Field* FindField(std::string_view name) {
    for (const Field& f : kFields)
        if (name == f.name) return &f;
    return nullptr;
}
const Weapon* FindWeapon(std::string_view key) {
    for (const Weapon& w : kWeapons)
        if (key == w.key) return &w;
    return nullptr;
}
const char* TagName(Tag t) {
    for (int i = 0; i < kTagCount; ++i)
        if (t == (1u << i)) return kTagNames[i];
    return "";
}
bool ParseTag(std::string_view name, Tag* out) {
    for (int i = 0; i < kTagCount; ++i)
        if (name == kTagNames[i]) {
            if (out) *out = static_cast<Tag>(1u << i);
            return true;
        }
    return false;
}
std::string TagsToString(uint16_t tags) {
    std::string s;
    for (int i = 0; i < kTagCount; ++i)
        if (tags & (1u << i)) {
            if (!s.empty()) s += ',';
            s += kTagNames[i];
        }
    return s;
}

uint8_t Uses(const Weapon& w) {
    if (w.kind == WeaponKind::Mystery || w.cell < 0) return kUseCrate;  // the mysteries, DoubleDamage, CrateShower, CrateSpy, Armour
    const std::string_view k = w.key;
    if (k == "SkipGo" || k == "Surrender") return kUseCrate;
    return kUseAll;
}

bool CheckInt(const Field& f, int64_t v, std::string* why) {
    auto fail = [&](std::string m) {
        if (why) *why = std::move(m);
        return false;
    };
    if (!f.editable) return fail(std::string(f.name) + " is not editable");
    if (f.type == FieldType::Bool) return v == 0 || v == 1 ? true : fail("must be true or false");
    if (f.type == FieldType::StrEnum) return fail("must be a string");
    if (f.type == FieldType::Enum) {
        for (int i = 0; i < f.nOptions; ++i)
            if (f.options[i].value == v) return true;
        return fail("not one of the allowed values");
    }
    if (v < f.min || v > f.max) return fail("outside " + std::to_string(f.min) + ".." + std::to_string(f.max));
    if (f.step > 1 && (v - f.min) % f.step != 0) return fail("not a multiple of " + std::to_string(f.step));
    return true;
}

bool CheckStr(const Field& f, std::string_view v, std::string* why) {
    if (f.type != FieldType::StrEnum || !f.editable) {
        if (why) *why = "must be a number";
        return false;
    }
    for (int i = 0; i < f.nOptions; ++i)
        if (v == f.options[i].key) return true;
    if (why) *why = "not one of the allowed values";
    return false;
}

bool CheckWeaponValue(std::string_view which, const Weapon& w, int64_t v, std::string* why) {
    int lo = 0, hi = 0;
    const bool mystery = w.kind == WeaponKind::Mystery;
    if (IEq(which, "ammo")) {
        lo = kAmmoMin, hi = kAmmoMax;
    } else if (IEq(which, "crate")) {
        lo = kCrateMin, hi = kCrateMax;
    } else if (IEq(which, "delay")) {
        lo = kDelayMin, hi = kDelayMax;
    } else {
        if (why) *why = "unknown weapon value";
        return false;
    }
    if (mystery && !IEq(which, "crate") && v != 0) {
        if (why) *why = "a mystery entry takes only crate";
        return false;
    }
    if (v < lo || v > hi) {
        if (why) *why = "outside " + std::to_string(lo) + ".." + std::to_string(hi);
        return false;
    }
    return true;
}

}  // namespace melange::rules
