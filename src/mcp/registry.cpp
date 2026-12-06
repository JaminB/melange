#include "mcp/registry.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>

#include "tools/json_mini.h"

namespace melange::mcp::registry {
namespace {
struct Entry {
    int handle = 0;
    std::string name, mod, shortName, title, description, schemaJson;
    std::shared_ptr<const json::Value> schema;
    uint32_t flags = 0;
    std::vector<std::string> phases;
    bool core = false;
    Handler handler;  // mod tools
    int handlerHandle = 0;
    ToolFn cfn = nullptr;  // core tools
    void* user = nullptr;
};

struct Job {
    std::string name, args;
    std::function<void(ToolResult)> done;
    CallOptions opt;
};

std::mutex g_mx;
std::vector<Entry> g_tools;
std::map<std::string, std::shared_ptr<const ModTools>> g_mods;
Env g_env;
std::atomic<uint64_t> g_rev{1};
int g_nextHandle = 1;
std::vector<std::pair<int, std::pair<ChangeFn, void*>>> g_changeFns;
std::mutex g_jobMx;
std::deque<Job> g_jobs;

// ---------------------------------------------------------------- JSON out
std::string Dump(const json::Value& v) {
    char buf[40];
    switch (v.type) {
        case json::Type::Null: return "null";
        case json::Type::Bool: return v.boolean ? "true" : "false";
        case json::Type::Number:
            if (v.IsInteger()) snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v.number));
            else snprintf(buf, sizeof(buf), "%.17g", v.number);
            return buf;
        case json::Type::String: return "\"" + jsonmini::Escape(v.string) + "\"";
        case json::Type::Array: {
            std::string s = "[";
            for (size_t i = 0; i < v.items.size(); ++i) s += (i ? "," : "") + Dump(v.items[i]);
            return s + "]";
        }
        case json::Type::Object: {
            std::string s = "{";
            bool first = true;
            for (const auto& [k, x] : v.members) {
                if (!first) s += ",";
                first = false;
                s += "\"" + jsonmini::Escape(k) + "\":" + Dump(x);
            }
            return s + "}";
        }
    }
    return "null";
}

// ---------------------------------------------------------------- hints
size_t Distance(const std::string& a, const std::string& b) {
    std::vector<size_t> d(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) d[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t prev = d[0];
        d[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t t = d[j];
            d[j] = (std::min)({d[j] + 1, d[j - 1] + 1, prev + (a[i - 1] == b[j - 1] ? size_t{0} : size_t{1})});
            prev = t;
        }
    }
    return d[b.size()];
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s;
}

// " (did you mean x?)" for a name close to a known one (typo, case, or containment), else the known names when few.
std::string UnknownHint(const std::string& k, const std::vector<std::string>& known, const char* what) {
    const std::string low = Lower(k);
    std::vector<std::string> near;
    for (const std::string& n : known) {
        const std::string ln = Lower(n);
        if (ln == low || (!low.empty() && (ln.find(low) != std::string::npos || low.find(ln) != std::string::npos)) ||
            Distance(low, ln) <= (std::max<size_t>)(1, (std::min)(low.size(), ln.size()) / 3))
            near.push_back(n);
    }
    if (!near.empty()) {
        std::string s = " (did you mean ";
        for (size_t i = 0; i < near.size() && i < 3; ++i) s += (i ? " or " : "") + near[i];
        return s + "?)";
    }
    if (!known.empty() && known.size() <= 12) {
        std::string s = std::string(" (the ") + what + " are ";
        for (size_t i = 0; i < known.size(); ++i) s += (i ? ", " : "") + known[i];
        return s + ")";
    }
    return {};
}

// ---------------------------------------------------------------- schema subset
const std::set<std::string>& Keywords() {
    static const std::set<std::string> k = {"type",    "properties", "required",  "enum",      "const",
                                            "minimum", "maximum",    "items",     "additionalProperties",
                                            "oneOf",   "minLength",  "maxLength", "minItems",  "maxItems",
                                            "description", "title",  "default",   "examples",  "$comment", "$schema"};
    return k;
}

bool ValidTypeName(const std::string& t) {
    return t == "string" || t == "number" || t == "integer" || t == "boolean" || t == "object" || t == "array" || t == "null";
}

bool CheckNode(const json::Value& s, const std::string& path, int depth, std::string* err) {
    auto fail = [&](const std::string& m) {
        *err = path + ": " + m;
        return false;
    };
    if (depth > 16) return fail("schema nested deeper than 16 levels");
    if (!s.IsObject()) return fail("must be an object");
    for (const auto& [k, v] : s.members) {
        (void)v;
        if (!Keywords().count(k)) {
            std::string list;
            for (const std::string& x : Keywords()) list += (list.empty() ? "" : ", ") + x;
            return fail("unsupported keyword '" + k + "' (supported: " + list + ")");
        }
    }
    if (const json::Value* t = s.Get("type")) {
        if (t->IsString()) {
            if (!ValidTypeName(t->string)) return fail("type '" + t->string + "' is not a JSON Schema type");
        } else if (t->IsArray() && !t->items.empty()) {
            for (const json::Value& x : t->items)
                if (!x.IsString() || !ValidTypeName(x.string)) return fail("type must be a type name or an array of them");
        } else {
            return fail("type must be a type name or an array of them");
        }
    }
    if (const json::Value* p = s.Get("properties")) {
        if (!p->IsObject()) return fail("properties must be an object");
        for (const auto& [k, v] : p->members)
            if (!CheckNode(v, path + "/properties/" + k, depth + 1, err)) return false;
    }
    if (const json::Value* r = s.Get("required")) {
        if (!r->IsArray()) return fail("required must be an array of names");
        for (const json::Value& x : r->items)
            if (!x.IsString()) return fail("required must be an array of names");
    }
    if (const json::Value* e = s.Get("enum"))
        if (!e->IsArray() || e->items.empty()) return fail("enum must be a non-empty array");
    for (const char* n : {"minimum", "maximum"})
        if (const json::Value* v = s.Get(n); v && !v->IsNumber()) return fail(std::string(n) + " must be a number");
    for (const char* n : {"minLength", "maxLength", "minItems", "maxItems"})
        if (const json::Value* v = s.Get(n); v && (!v->IsInteger() || v->number < 0)) return fail(std::string(n) + " must be a whole number >= 0");
    if (const json::Value* i = s.Get("items"))
        if (!CheckNode(*i, path + "/items", depth + 1, err)) return false;
    if (const json::Value* a = s.Get("additionalProperties")) {
        if (!a->IsBool() && !CheckNode(*a, path + "/additionalProperties", depth + 1, err)) return false;
    }
    if (const json::Value* o = s.Get("oneOf")) {
        if (!o->IsArray() || o->items.empty()) return fail("oneOf must be a non-empty array of schemas");
        for (size_t i = 0; i < o->items.size(); ++i)
            if (!CheckNode(o->items[i], path + "/oneOf/" + std::to_string(i), depth + 1, err)) return false;
    }
    return true;
}

// ---------------------------------------------------------------- validation helpers
bool TypeOk(const json::Value& t, const json::Value& v) {
    auto one = [&](const std::string& n) {
        if (n == "integer") return v.IsInteger();
        if (n == "number") return v.IsNumber();
        if (n == "string") return v.IsString();
        if (n == "boolean") return v.IsBool();
        if (n == "object") return v.IsObject();
        if (n == "array") return v.IsArray();
        return v.IsNull();
    };
    if (t.IsString()) return one(t.string);
    for (const json::Value& x : t.items)
        if (one(x.string)) return true;
    return false;
}

std::string TypePhrase(const json::Value& t) {
    auto one = [](const std::string& n) {
        if (n == "integer") return std::string("an integer");
        return std::string(strchr("aeiou", n[0]) ? "an " : "a ") + n;
    };
    if (t.IsString()) return one(t.string);
    std::string s;
    for (size_t i = 0; i < t.items.size(); ++i) s += (i ? " or " : "") + one(t.items[i].string);
    return s;
}

bool Same(const json::Value& a, const json::Value& b) {
    if (a.type != b.type) return false;
    switch (a.type) {
        case json::Type::Null: return true;
        case json::Type::Bool: return a.boolean == b.boolean;
        case json::Type::Number: return a.number == b.number;
        case json::Type::String: return a.string == b.string;
        default: return Dump(a) == Dump(b);
    }
}

std::string Show(const json::Value& v) { return v.IsString() ? v.string : Dump(v); }

size_t CodePoints(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

std::string NumText(double d) {
    char b[40];
    if (d == static_cast<double>(static_cast<long long>(d))) snprintf(b, sizeof(b), "%lld", static_cast<long long>(d));
    else snprintf(b, sizeof(b), "%.15g", d);
    return b;
}
}  // namespace

std::string ValidateValue(const json::Value& s, const json::Value& v, const std::string& path) {
    if (const json::Value* t = s.Get("type"); t && !TypeOk(*t, v)) return path + ": must be " + TypePhrase(*t);
    if (const json::Value* c = s.Get("const"); c && !Same(*c, v)) return path + ": must be " + Show(*c);
    if (const json::Value* e = s.Get("enum")) {
        bool hit = false;
        for (const json::Value& x : e->items) hit = hit || Same(x, v);
        if (!hit) {
            std::string list;
            for (size_t i = 0; i < e->items.size(); ++i) list += (i ? ", " : "") + Show(e->items[i]);
            return path + ": must be one of " + list;
        }
    }
    if (v.IsNumber()) {
        if (const json::Value* m = s.Get("minimum"); m && v.number < m->number) return path + ": must be at least " + NumText(m->number);
        if (const json::Value* m = s.Get("maximum"); m && v.number > m->number) return path + ": must be at most " + NumText(m->number);
    }
    if (v.IsString()) {
        const size_t n = CodePoints(v.string);
        if (const json::Value* m = s.Get("minLength"); m && n < static_cast<size_t>(m->number)) return path + ": needs at least " + NumText(m->number) + " characters";
        if (const json::Value* m = s.Get("maxLength"); m && n > static_cast<size_t>(m->number)) return path + ": takes at most " + NumText(m->number) + " characters";
    }
    if (v.IsArray()) {
        if (const json::Value* m = s.Get("minItems"); m && v.items.size() < static_cast<size_t>(m->number)) return path + ": needs at least " + NumText(m->number) + " items";
        if (const json::Value* m = s.Get("maxItems"); m && v.items.size() > static_cast<size_t>(m->number)) return path + ": takes at most " + NumText(m->number) + " items";
        if (const json::Value* it = s.Get("items"))
            for (size_t i = 0; i < v.items.size(); ++i) {
                const std::string e = ValidateValue(*it, v.items[i], path + "[" + std::to_string(i) + "]");
                if (!e.empty()) return e;
            }
    }
    if (v.IsObject()) {
        if (const json::Value* r = s.Get("required"))
            for (const json::Value& k : r->items)
                if (!v.Get(k.string)) return path + "." + k.string + ": is required";
        const json::Value* props = s.Get("properties");
        const json::Value* extra = s.Get("additionalProperties");
        for (const auto& [k, val] : v.members) {
            const json::Value* p = props ? props->Get(k) : nullptr;
            if (!p) {
                if (extra && extra->IsBool() && !extra->boolean) {
                    std::vector<std::string> known;
                    if (props)
                        for (const auto& m : props->members) known.push_back(m.first);
                    return path + "." + k + ": is not a known argument" + UnknownHint(k, known, "arguments");
                }
                if (extra && extra->IsObject()) {
                    const std::string e = ValidateValue(*extra, val, path + "." + k);
                    if (!e.empty()) return e;
                }
                continue;
            }
            const std::string e = ValidateValue(*p, val, path + "." + k);
            if (!e.empty()) return e;
        }
    }
    if (const json::Value* o = s.Get("oneOf")) {
        std::string first;
        int hits = 0;
        for (const json::Value& alt : o->items) {
            const std::string e = ValidateValue(alt, v, path);
            if (e.empty()) ++hits;
            else if (first.empty()) first = e;
        }
        if (hits == 0) return first.empty() ? path + ": matches none of the allowed shapes" : first + " (matches none of the allowed shapes)";
        if (hits > 1) return path + ": matches more than one of the allowed shapes";
    }
    return {};
}

bool CheckSchema(const json::Value& schema, std::string* err) {
    if (!CheckNode(schema, "inputSchema", 0, err)) return false;
    const json::Value* t = schema.Get("type");
    if (!t || !t->IsString() || t->string != "object") {
        *err = "inputSchema: type must be \"object\"";
        return false;
    }
    return true;
}

std::string FullName(const std::string& modId, const std::string& name) {
    std::string out;
    for (char c : modId) out += (c == '-' || c == '.') ? '_' : c;
    return out + "_" + name;
}

bool ValidToolName(const std::string& n) {
    if (n.empty() || n.size() > 41 || n[0] < 'a' || n[0] > 'z') return false;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}

namespace {
std::string At(const std::string& what, size_t i) { return "tools[" + std::to_string(i) + "]." + what; }
}  // namespace

bool ParseToolsFile(std::string_view text, std::vector<ToolDecl>* out, std::string* err) {
    out->clear();
    json::Value doc;
    json::Error je;
    if (!json::Parse(text, &doc, &je, kMaxToolsFileBytes)) {
        *err = "tools.json:" + std::to_string(je.line) + ":" + std::to_string(je.col) + ": " + je.text;
        return false;
    }
    if (!doc.IsObject()) {
        *err = "tools.json: must be an object";
        return false;
    }
    for (const auto& [k, v] : doc.members) {
        (void)v;
        if (k != "format" && k != "tools") {
            *err = "tools.json: unknown key '" + k + "'";
            return false;
        }
    }
    const json::Value* f = doc.Get("format");
    if (!f || !f->IsString() || f->string != kFormat) {
        *err = std::string("tools.json: format must be \"") + kFormat + "\"";
        return false;
    }
    const json::Value* ts = doc.Get("tools");
    if (!ts || !ts->IsArray()) {
        *err = "tools.json: tools must be an array";
        return false;
    }
    if (ts->items.size() > kMaxTools) {
        *err = "tools.json: at most " + std::to_string(kMaxTools) + " tools per mod (this has " + std::to_string(ts->items.size()) + ")";
        return false;
    }
    std::set<std::string> seen;
    for (size_t i = 0; i < ts->items.size(); ++i) {
        const json::Value& t = ts->items[i];
        if (!t.IsObject()) {
            *err = "tools[" + std::to_string(i) + "]: must be an object";
            return false;
        }
        static const std::set<std::string> known = {"name", "title", "description", "inputSchema", "mutating", "destructive", "idempotent", "phases"};
        for (const auto& [k, v] : t.members) {
            (void)v;
            if (!known.count(k)) {
                *err = At(k, i) + ": unknown key";
                return false;
            }
        }
        ToolDecl d;
        const json::Value* n = t.Get("name");
        if (!n || !n->IsString() || !ValidToolName(n->string)) {
            *err = At("name", i) + ": must match [a-z][a-z0-9_]{0,40}";
            return false;
        }
        d.name = n->string;
        if (!seen.insert(d.name).second) {
            *err = At("name", i) + ": '" + d.name + "' is declared twice";
            return false;
        }
        const std::string pre = "tool '" + d.name + "'";
        if (const json::Value* x = t.Get("title")) {
            if (!x->IsString() || x->string.size() > kMaxTitle) {
                *err = pre + ": title must be a string of at most " + std::to_string(kMaxTitle) + " bytes";
                return false;
            }
            d.title = x->string;
        } else {
            d.title = d.name;
        }
        const json::Value* de = t.Get("description");
        if (!de || !de->IsString() || de->string.empty() || de->string.size() > kMaxDescription) {
            *err = pre + ": description is required, a string of 1 to " + std::to_string(kMaxDescription) + " bytes";
            return false;
        }
        d.description = de->string;
        for (const char* b : {"mutating", "destructive", "idempotent"})
            if (const json::Value* x = t.Get(b); x && !x->IsBool()) {
                *err = pre + ": " + b + " must be true or false";
                return false;
            }
        if (const json::Value* x = t.Get("mutating")) d.mutating = x->boolean;
        if (const json::Value* x = t.Get("destructive")) d.destructive = x->boolean;
        if (const json::Value* x = t.Get("idempotent")) d.idempotent = x->boolean;
        if (d.destructive && !d.mutating) {
            *err = pre + ": destructive needs mutating: true";
            return false;
        }
        const json::Value* sch = t.Get("inputSchema");
        if (!sch) {
            *err = pre + ": inputSchema is required (use {\"type\":\"object\",\"additionalProperties\":false} for no arguments)";
            return false;
        }
        std::string se;
        if (!CheckSchema(*sch, &se)) {
            *err = pre + ": " + se;
            return false;
        }
        d.schemaJson = Dump(*sch);
        if (d.schemaJson.size() > kMaxSchemaBytes) {
            *err = pre + ": inputSchema is " + std::to_string(d.schemaJson.size()) + " bytes, at most " + std::to_string(kMaxSchemaBytes);
            return false;
        }
        if (const json::Value* ph = t.Get("phases")) {
            if (!ph->IsArray() || ph->items.empty()) {
                *err = pre + ": phases must be a non-empty array of menu, lobby, match";
                return false;
            }
            for (const json::Value& x : ph->items) {
                if (!x.IsString() || (x.string != "menu" && x.string != "lobby" && x.string != "match")) {
                    *err = pre + ": phases must be a non-empty array of menu, lobby, match";
                    return false;
                }
                if (std::find(d.phases.begin(), d.phases.end(), x.string) == d.phases.end()) d.phases.push_back(x.string);
            }
        } else {
            d.phases = {"menu", "lobby", "match"};
        }
        out->push_back(std::move(d));
    }
    return true;
}

// ---------------------------------------------------------------- state
void SetEnv(const Env& e) {
    std::lock_guard lk(g_mx);
    g_env = e;
}

namespace {
void Notify() {
    g_rev.fetch_add(1);
    std::vector<std::pair<ChangeFn, void*>> fns;
    {
        std::lock_guard lk(g_mx);
        for (const auto& f : g_changeFns) fns.push_back(f.second);
    }
    for (const auto& [fn, user] : fns) fn(user);
}

Entry FromDecl(const std::string& modId, const ToolDecl& d) {
    Entry e;
    e.handle = g_nextHandle++;
    e.mod = modId;
    e.shortName = d.name;
    e.name = FullName(modId, d.name);
    e.title = d.title;
    e.description = d.description;
    e.schemaJson = d.schemaJson;
    auto sch = std::make_shared<json::Value>();
    json::Error je;
    json::Parse(d.schemaJson, sch.get(), &je, kMaxSchemaBytes + 1024);
    e.schema = sch;
    e.flags = (d.mutating ? kToolMutating : kToolReadOnly) | (d.destructive ? kToolDestructive : 0) | (d.idempotent ? kToolIdempotent : 0);
    e.phases = d.phases;
    return e;
}

const char* WhyPhase(const std::string& p) {
    if (p == "lobby") return "not in a lobby";
    if (p == "match") return "not in a match";
    return "not at the menu";
}

// "" = available now. Called without the registry lock (it calls into the game).
std::string Unavailable(const Entry& e, const Env& env, const std::string& phase) {
    if (e.core) {
        if ((e.flags & kToolTesting) && !(env.testingEnabled && env.testingEnabled())) return "needs [Testing] Enabled=1 in Melange.ini";
        return {};
    }
    if (env.modAllowed && !env.modAllowed(e.mod)) return "mod '" + e.mod + "' is not in [AI] ToolMods";
    if (!e.handler) return "the mod has not bound a handler for it (wum.web.tool)";
    if (std::find(e.phases.begin(), e.phases.end(), phase) == e.phases.end()) {
        if (e.phases.size() == 1) return WhyPhase(e.phases[0]);
        std::string list;
        for (size_t i = 0; i < e.phases.size(); ++i) list += (i ? ", " : "") + e.phases[i];
        return "not available at the " + phase + " (works in: " + list + ")";
    }
    return {};
}

ToolResult Err(std::string text) {
    ToolResult r;
    r.isError = true;
    r.text = std::move(text);
    return r;
}
}  // namespace

std::string ModError(const std::string& modId) {
    std::lock_guard lk(g_mx);
    auto it = g_mods.find(modId);
    return it == g_mods.end() ? std::string() : it->second->error;
}

bool Declares(const ModTools& m, const std::string& name) {
    return std::any_of(m.tools.begin(), m.tools.end(), [&](const ToolDecl& d) { return d.name == name; });
}

std::shared_ptr<ModTools> MakeModTools(const std::string& modId, std::string_view toolsText, const std::string& readError,
                                       std::string_view instructions) {
    auto m = std::make_shared<ModTools>();
    m->modId = modId;
    auto fail = [&](std::string e) {
        m->tools.clear();
        m->instructions.clear();
        m->error = std::move(e);
        return m;
    };
    if (!readError.empty()) return fail(readError);
    std::string err;
    if (!ParseToolsFile(toolsText, &m->tools, &err)) return fail(err);
    if (instructions.size() > kMaxInstructions)
        return fail("mcp instructions are " + std::to_string(instructions.size()) + " bytes, at most " + std::to_string(kMaxInstructions));
    m->instructions.assign(instructions);
    {
        std::lock_guard lk(g_mx);
        for (const ToolDecl& d : m->tools) {
            const std::string full = FullName(modId, d.name);
            if (full.size() > 64) return fail("tool '" + d.name + "': the MCP name '" + full + "' is longer than 64 characters");
            for (const Entry& e : g_tools)
                if (e.name == full && (e.core || e.mod != modId))
                    return fail("tool '" + d.name + "': the MCP name '" + full + "' is already taken" + (e.core ? " by a core tool" : " by mod '" + e.mod + "'"));
        }
    }
    return m;
}

void SetMod(std::shared_ptr<const ModTools> m) {
    if (!m) return;
    {
        std::lock_guard lk(g_mx);
        g_tools.erase(std::remove_if(g_tools.begin(), g_tools.end(), [&](const Entry& e) { return !e.core && e.mod == m->modId; }), g_tools.end());
        for (const ToolDecl& d : m->tools) g_tools.push_back(FromDecl(m->modId, d));
        g_mods[m->modId] = std::move(m);
    }
    Notify();
}

void ClearMod(const std::string& modId) {
    bool had = false;
    {
        std::lock_guard lk(g_mx);
        const size_t n = g_tools.size();
        g_tools.erase(std::remove_if(g_tools.begin(), g_tools.end(), [&](const Entry& e) { return !e.core && e.mod == modId; }), g_tools.end());
        const bool hadRecord = g_mods.erase(modId) != 0;
        had = g_tools.size() != n || hadRecord;
    }
    if (had) Notify();
}

int BindHandler(const std::string& modId, const std::string& name, Handler fn) {
    int h = 0;
    {
        std::lock_guard lk(g_mx);
        for (Entry& e : g_tools)
            if (!e.core && e.mod == modId && e.shortName == name) {
                if (e.handler) return 0;
                e.handler = std::move(fn);
                e.handlerHandle = h = g_nextHandle++;
                break;
            }
    }
    if (h) Notify();
    return h;
}

void UnbindHandler(int handle) {
    if (!handle) return;
    bool hit = false;
    {
        std::lock_guard lk(g_mx);
        for (Entry& e : g_tools)
            if (e.handlerHandle == handle) {
                e.handler = nullptr;
                e.handlerHandle = 0;
                hit = true;
            }
    }
    if (hit) Notify();
}

uint64_t Rev() { return g_rev.load(); }
void Touch() { Notify(); }

int OnChange(ChangeFn fn, void* user) {
    if (!fn) return 0;
    std::lock_guard lk(g_mx);
    const int h = g_nextHandle++;
    g_changeFns.push_back({h, {fn, user}});
    return h;
}

void RemoveOnChange(int handle) {
    std::lock_guard lk(g_mx);
    g_changeFns.erase(std::remove_if(g_changeFns.begin(), g_changeFns.end(), [&](const auto& f) { return f.first == handle; }), g_changeFns.end());
}

Listing List() {
    Listing out;
    out.rev = Rev();
    std::vector<Entry> tools;
    std::map<std::string, std::shared_ptr<const ModTools>> mods;
    Env env;
    {
        std::lock_guard lk(g_mx);
        tools = g_tools;
        mods = g_mods;
        env = g_env;
    }
    out.phase = env.phase ? env.phase() : "menu";
    for (const Entry& e : tools) {
        ToolInfo t;
        t.name = e.name;
        t.title = e.title;
        t.description = e.description;
        t.schemaJson = e.schemaJson;
        t.mod = e.mod;
        t.mutating = (e.flags & kToolMutating) != 0;
        t.readOnly = !t.mutating;
        t.destructive = (e.flags & kToolDestructive) != 0;
        t.idempotent = (e.flags & kToolIdempotent) != 0;
        t.why = Unavailable(e, env, out.phase);
        t.available = t.why.empty();
        out.tools.push_back(std::move(t));
    }
    std::sort(out.tools.begin(), out.tools.end(), [](const ToolInfo& a, const ToolInfo& b) { return a.name < b.name; });
    for (const auto& [id, m] : mods) {
        if (m->instructions.empty() || !m->error.empty() || m->tools.empty()) continue;
        if (env.modAllowed && !env.modAllowed(id)) continue;
        if (!out.instructions.empty()) out.instructions += "\n\n";
        out.instructions += "## " + id + "\n" + m->instructions;
    }
    return out;
}

std::string ListJson() {
    const Listing l = List();
    jsonmini::Arr arr;
    for (const ToolInfo& t : l.tools) {
        jsonmini::Obj o;
        o.Str("name", t.name).Str("title", t.title).Str("description", t.description).Raw("inputSchema", t.schemaJson);
        o.Raw("annotations", jsonmini::Obj().Bool("readOnlyHint", t.readOnly).Bool("destructiveHint", t.destructive).Bool("idempotentHint", t.idempotent).End());
        o.Str("mod", t.mod.empty() ? "core" : t.mod).Bool("mutating", t.mutating).Bool("available", t.available);
        if (!t.available) o.Str("why", t.why);
        arr.Raw(o.End());
    }
    return jsonmini::Obj().Bool("available", true).UInt("rev", l.rev).Str("phase", l.phase).Raw("tools", arr.End()).Str("instructions", l.instructions).End();
}

bool IsMutating(const std::string& name) {
    std::lock_guard lk(g_mx);
    for (const Entry& e : g_tools)
        if (e.name == name) return (e.flags & kToolMutating) != 0;
    return false;
}

ToolResult Call(const std::string& name, std::string_view argsJson, const CallCtx& ctx, bool* mutating) {
    Entry e;
    std::vector<std::string> names;
    Env env;
    bool found = false;
    {
        std::lock_guard lk(g_mx);
        for (const Entry& x : g_tools) {
            names.push_back(x.name);
            if (x.name == name) {
                e = x;
                found = true;
            }
        }
        env = g_env;
    }
    if (mutating) *mutating = found && (e.flags & kToolMutating) != 0;
    if (!found) return Err("unknown tool '" + name + "'" + UnknownHint(name, names, "tools"));
    const std::string phase = env.phase ? env.phase() : "menu";
    if (const std::string why = Unavailable(e, env, phase); !why.empty()) return Err("tool '" + name + "' is not available: " + why);
    json::Value args;
    json::Error je;
    if (argsJson.empty()) argsJson = "{}";
    if (!json::Parse(argsJson, &args, &je) || !args.IsObject())
        return Err("arguments: must be a JSON object" + (je.text.empty() ? std::string() : " (" + je.text + " at " + std::to_string(je.line) + ":" + std::to_string(je.col) + ")"));
    if (e.schema)
        if (const std::string bad = ValidateValue(*e.schema, args); !bad.empty()) return Err(bad);
    ToolResult out;
    const std::string compact = Dump(args);
    if (e.core) {
        if (e.cfn) e.cfn(compact, out, e.user);
        else out = Err("tool has no handler");
    } else {
        e.handler(compact, ctx, out);
    }
    if (!out.structuredJson.empty()) {
        json::Value sv;
        json::Error se;
        if (!json::Parse(out.structuredJson, &sv, &se, 8u << 20) || !sv.IsObject()) {
            out.structuredJson.clear();
            if (!out.isError) out = Err("tool '" + name + "' returned a structured result that is not a JSON object");
        }
    }
    if (out.text.empty() && out.structuredJson.empty() && out.images.empty() && !out.isError) out.text = "ok";
    if (out.text.empty() && !out.structuredJson.empty()) out.text = out.structuredJson;
    return out;
}

std::string ResultJson(const ToolResult& r) {
    jsonmini::Arr content;
    if (!r.text.empty() || r.images.empty()) content.Raw(jsonmini::Obj().Str("type", "text").Str("text", r.text).End());
    for (const Image& i : r.images) content.Raw(jsonmini::Obj().Str("type", "image").Str("data", i.data).Str("mimeType", i.mimeType).End());
    jsonmini::Obj o;
    o.Raw("content", content.End());
    if (!r.structuredJson.empty()) o.Raw("structuredContent", r.structuredJson);
    o.Bool("isError", r.isError);
    return o.End();
}

void PumpMain() {
    for (int i = 0; i < 8; ++i) {
        Job j;
        {
            std::lock_guard lk(g_jobMx);
            if (g_jobs.empty()) return;
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        CallCtx ctx;
        ctx.client = "ai";
        ctx.caller = j.opt.caller;
        ctx.job = j.opt.job;
        ToolResult r = Call(j.name, j.args, ctx);
        if (j.done) j.done(std::move(r));
    }
}

void ResetForTest() {
    {
        std::lock_guard lk(g_mx);
        g_tools.clear();
        g_mods.clear();
        g_env = {};
        g_changeFns.clear();
    }
    std::lock_guard jl(g_jobMx);
    g_jobs.clear();
}

// ---------------------------------------------------------------- sdk/melange/mcp.h
int AddCoreTool(const char* name, const char* title, const char* description, const char* inputSchemaJson, ToolFn fn, void* user,
                uint32_t flags) {
    if (!name || !description || !inputSchemaJson || !fn) return 0;
    const std::string n = name;
    const bool reserved = n.rfind("test_", 0) == 0 || n.rfind("melange_", 0) == 0;
    if (!reserved || n.size() > 64 || n.size() < 6) return 0;
    for (char c : n)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return 0;
    auto sch = std::make_shared<json::Value>();
    json::Error je;
    std::string err;
    if (!json::Parse(inputSchemaJson, sch.get(), &je, kMaxSchemaBytes + 1024) || !CheckSchema(*sch, &err)) return 0;
    const std::string dumped = Dump(*sch);
    if (dumped.size() > kMaxSchemaBytes || strlen(description) > kMaxDescription) return 0;
    if (!(flags & (kToolReadOnly | kToolMutating))) flags |= kToolReadOnly;
    int handle = 0;
    {
        std::lock_guard lk(g_mx);
        for (const Entry& e : g_tools)
            if (e.name == n) return 0;
        Entry e;
        e.handle = handle = g_nextHandle++;
        e.name = n;
        e.shortName = n;
        e.title = title && *title ? title : n;
        e.description = description;
        e.schemaJson = dumped;
        e.schema = sch;
        e.flags = flags;
        e.phases = {"menu", "lobby", "match"};
        e.core = true;
        e.cfn = fn;
        e.user = user;
        g_tools.push_back(std::move(e));
    }
    Notify();
    return handle;
}

void RemoveCoreTool(int handle) {
    if (!handle) return;
    bool hit = false;
    {
        std::lock_guard lk(g_mx);
        const size_t n = g_tools.size();
        g_tools.erase(std::remove_if(g_tools.begin(), g_tools.end(), [&](const Entry& e) { return e.core && e.handle == handle; }), g_tools.end());
        hit = g_tools.size() != n;
    }
    if (hit) Notify();
}

void QueueCall(std::string name, std::string argsJson, std::function<void(ToolResult)> done, const CallOptions& opt) {
    std::lock_guard lk(g_jobMx);
    g_jobs.push_back({std::move(name), std::move(argsJson), std::move(done), opt});
}
}  // namespace melange::mcp::registry

namespace melange::mcp {
int AddTool(const char* name, const char* title, const char* description, const char* inputSchemaJson, ToolFn fn, void* user, uint32_t flags) {
    return registry::AddCoreTool(name, title, description, inputSchemaJson, fn, user, flags);
}
void RemoveTool(int handle) { registry::RemoveCoreTool(handle); }
void CallAsync(std::string name, std::string argsJson, std::function<void(ToolResult)> done, const CallOptions& opt) {
    registry::QueueCall(std::move(name), std::move(argsJson), std::move(done), opt);
}
}  // namespace melange::mcp
