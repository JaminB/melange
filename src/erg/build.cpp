#include "erg/build.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "erg/hmp.h"
#include "erg/luagen.h"
#include "erg/voxels.h"
#include "erg/xomutil.h"

namespace melange::erg::build {
namespace {
using xom::Type;
using xom::Value;

bool Fail(std::string* err, std::string why) {
    if (err) *err = std::move(why);
    return false;
}

bool SafeStem(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

// Objects are grouped in TYPE-table order, so a new object of `cls` goes right after the last object whose type comes
// no later than cls in the table.
uint32_t InsertAt(const xom::Document& doc, std::string_view cls) {
    std::unordered_map<std::string, size_t> order;
    for (size_t i = 0; i < doc.types.size(); ++i) order[doc.types[i].className()] = i;
    const size_t mine = order.count(std::string(cls)) ? order[std::string(cls)] : doc.types.size();
    uint32_t n = 0;
    for (const auto& o : doc.objects)
        if (order[o.type] <= mine) ++n;
    return n + 1;
}

const xom::Object* FirstOf(const xom::Document& doc, std::string_view cls) {
    for (const auto& o : doc.objects)
        if (o.type == cls) return &o;
    return nullptr;
}

bool Serialize(const xom::Document& doc, const char* what, std::vector<uint8_t>* out, std::string* err) {
    std::string e;
    if (!xom::serialize(doc, *out, &e)) return Fail(err, std::string(what) + ": " + e);
    xom::Document again;
    xom::ParseOptions opt;
    opt.strict = true;
    std::vector<uint8_t> round;
    if (!xom::parse(out->data(), out->size(), again, &e, opt) || !xom::serialize(again, round, &e) || round != *out)
        return Fail(err, std::string(what) + ": the output does not re-parse identically" + (e.empty() ? "" : ": " + e));
    return true;
}

std::vector<uint8_t> Words(const std::vector<uint32_t>& v) {
    std::vector<uint8_t> b(v.size() * 4);
    for (size_t i = 0; i < v.size(); ++i)
        for (int k = 0; k < 4; ++k) b[i * 4 + k] = static_cast<uint8_t>(v[i] >> (8 * k));
    return b;
}

std::vector<uint32_t> FromBytes(const std::vector<uint8_t>& b) {
    std::vector<uint32_t> v(b.size() / 4);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = b[i * 4] | b[i * 4 + 1] << 8 | b[i * 4 + 2] << 16 | static_cast<uint32_t>(b[i * 4 + 3]) << 24;
    return v;
}

bool BuildXan(const load::Loaded& base, const Scene& edited, const VoxelEdits& voxels, std::vector<uint8_t>* out,
              std::string* err) {
    xom::Document x = base.xan;
    const Scene& bs = base.scene;
    std::vector<uint32_t> cur(x.objects.size() + 1);
    for (uint32_t i = 0; i < cur.size(); ++i) cur[i] = i;

    std::unordered_set<int64_t> baseSrcs;
    for (const auto& b : bs.details) baseSrcs.insert(*b.src);
    std::unordered_map<int64_t, const Detail*> bySrc;
    for (const auto& d : edited.details)
        if (d.src) {
            if (!baseSrcs.count(*d.src)) return Fail(err, "detail " + std::to_string(d.id) + ": src " + std::to_string(*d.src) + " is not in the base");
            bySrc[*d.src] = &d;
        }
    std::vector<uint32_t> gone;
    std::set<int64_t> goneFrames;
    for (const auto& b : bs.details) {
        auto it = bySrc.find(*b.src);
        if (it == bySrc.end()) {
            gone.push_back(static_cast<uint32_t>(*b.src));
            goneFrames.insert(b.frame);
            continue;
        }
        const Detail& e = *it->second;
        if (e.frame != b.frame) return Fail(err, "detail " + std::to_string(e.id) + ": moving a detail to another frame is not supported");
        xom::Object& o = x.objects[static_cast<size_t>(*b.src) - 1];
        bool ok = true;
        if (e.name != b.name) ok &= xomutil::SetStr(o, "Name", e.name);
        if (e.resource != b.resource) ok &= xomutil::SetStr(o, "ResourceName", e.resource);
        if (e.pos != b.pos) ok &= xomutil::SetVec(o, "Position", e.pos);
        if (e.rot != b.rot) ok &= xomutil::SetVec(o, "Orientation", e.rot);
        if (e.scale != b.scale) ok &= xomutil::SetVec(o, "Scale", e.scale);
        if (e.voxelPos != b.voxelPos) ok &= xomutil::SetVec(o, "VoxelPos", e.voxelPos);
        if (!ok) return Fail(err, "detail " + std::to_string(e.id) + ": the base object has an unexpected shape");
    }

    if (!gone.empty()) {
        std::sort(gone.begin(), gone.end());
        for (int64_t fid : goneFrames) {
            Value* list = x.objects[static_cast<size_t>(fid) - 1].field("Details");
            if (!list) return Fail(err, "frame " + std::to_string(fid) + " has no Details");
            std::erase_if(list->items, [&](const Value& v) { return std::binary_search(gone.begin(), gone.end(), v.asRef()); });
        }
        if (!xomutil::RemoveObjects(x, gone)) return Fail(err, "could not remove detail " + std::to_string(gone.front()));
        for (auto& c : cur) c = xomutil::RemovedMap(gone, c);
    }

    std::vector<xom::Object> fresh;
    std::vector<int64_t> freshFrames;
    std::optional<xom::Object> like;
    for (const auto& d : edited.details) {
        if (d.src) continue;
        if (!bs.FindFrame(d.frame)) return Fail(err, "detail " + std::to_string(d.id) + ": frame " + std::to_string(d.frame) + " is not in the base");
        if (!like) {
            if (!xomutil::EnsureType(x, "DetailEntityStore", "LandFrameStore")) return Fail(err, "no DetailEntityStore type");
            if (const xom::Object* first = FirstOf(x, "DetailEntityStore")) {
                like = *first;
            } else {
                xom::Object obj;
                std::string e;
                if (!xomutil::NewObject(x, "DetailEntityStore", &obj, &e)) return Fail(err, e);
                if (Value* b = obj.field("Bounds")) b->setComponents({0, 0, 0, -1});
                if (Value* m = obj.field("BoundMode")) m->setInt(1);
                like = std::move(obj);
            }
        }
        xom::Object obj = *like;
        // An object's knot is only a position: it always gets the non-visual marker, whatever the scene says.
        const auto spec = std::find_if(edited.objects.begin(), edited.objects.end(), [&](const ObjectSpec& o) { return o.knot == d.name; });
        const bool knot = spec != edited.objects.end();
        const std::string resource = knot ? std::string(kKnotResource) : d.resource;
        // The engine drops a telepad from its knot onto the ground below; one starting on or under the surface falls
        // through the level.
        Vec3 pos = d.pos;
        if (knot && spec->type == ObjectType::Telepad) pos[1] += kTelepadLift;
        if (!xomutil::SetStr(obj, "Name", d.name) || !xomutil::SetStr(obj, "ResourceName", resource) ||
            !xomutil::SetVec(obj, "Position", pos) || !xomutil::SetVec(obj, "Orientation", d.rot) ||
            !xomutil::SetVec(obj, "Scale", d.scale) || !xomutil::SetVec(obj, "VoxelPos", d.voxelPos))
            return Fail(err, "a new detail could not be built");
        fresh.push_back(std::move(obj));
        freshFrames.push_back(d.frame);
    }
    if (!fresh.empty()) {
        const uint32_t at = InsertAt(x, "DetailEntityStore"), n = static_cast<uint32_t>(fresh.size());
        if (!xomutil::InsertObjects(x, at, std::move(fresh))) return Fail(err, "could not insert a detail");
        for (auto& c : cur)
            if (c >= at) c += n;
        for (uint32_t k = 0; k < n; ++k) {
            Value* list = x.objects[cur[static_cast<size_t>(freshFrames[k])] - 1].field("Details");
            if (!list) return Fail(err, "frame " + std::to_string(freshFrames[k]) + " has no Details");
            list->items.push_back(xomutil::RefValue(at + k));
        }
    }

    // New frames copy the first solid frame of the base (edges, textures, shading), as M6.2's probe did, and go in
    // just before the root.
    std::vector<xom::Object> frames;
    std::vector<int64_t> parents;
    const xom::Object* solid = nullptr;
    for (const auto& o : x.objects)
        if (o.type == "LandFrameStore" && xomutil::Int(o, "XSize") * xomutil::Int(o, "ZSize") > 1 && o.field("Voxels") &&
            o.field("Voxels")->size()) {
            solid = &o;
            break;
        }
    for (const auto& f : edited.frames) {
        if (!f.isNew) continue;
        if (!solid) return Fail(err, "frame " + std::to_string(f.id) + ": the base has no solid frame to copy");
        xom::Object obj = *solid;
        const size_t cells = voxels::Cells(f), corners = static_cast<size_t>(f.size[0] + 1) * (f.size[2] + 1);
        auto words = voxels.find(f.id);
        Value *xs = obj.field("XSize"), *ys = obj.field("YSize"), *zs = obj.field("ZSize"), *vox = obj.field("Voxels"),
              *hm = obj.field("HeightMap"), *det = obj.field("Details"), *kids = obj.field("Children"), *vis = obj.field("Visible");
        if (!xs || !ys || !zs || !vox || !hm || !det || !kids || !xomutil::SetStr(obj, "Name", f.name) ||
            !xomutil::SetVec(obj, "Position", f.pos) || !xomutil::SetVec(obj, "Orientation", {0, 0, 0}) ||
            !xomutil::SetVec(obj, "Scale", f.scale) || !xomutil::SetVec(obj, "CentreOffset", {0, 0, 0}))
            return Fail(err, "frame " + std::to_string(f.id) + ": the base's frames have an unexpected shape");
        const std::vector<uint32_t> w = words != voxels.end() ? words->second : std::vector<uint32_t>(cells, 0);
        if (w.size() != cells) return Fail(err, "voxels: frame " + std::to_string(f.id) + " has another size");
        if (!std::all_of(w.begin(), w.end(), ValidRunValue))
            return Fail(err, "voxels: frame " + std::to_string(f.id) + " holds an invalid voxel");
        xs->setInt(f.size[0]);
        ys->setInt(f.size[1]);
        zs->setInt(f.size[2]);
        vox->raw = Words(w);
        hm->raw.assign(corners * 4, 0);
        if (!f.corners.empty()) {
            if (f.corners.size() != corners) return Fail(err, "frame " + std::to_string(f.id) + ": corners do not match its size");
            for (size_t i = 0; i < corners; ++i) {
                const float c = static_cast<float>(f.corners[i]);
                std::memcpy(hm->raw.data() + i * 4, &c, 4);
            }
        }
        det->items.clear();
        kids->items.clear();
        if (vis) vis->setInt(1);
        frames.push_back(std::move(obj));
        parents.push_back(f.parent);
    }
    if (!frames.empty()) {
        const uint32_t at = x.root, n = static_cast<uint32_t>(frames.size());
        if (!xomutil::InsertObjects(x, at, std::move(frames))) return Fail(err, "could not insert a frame");
        for (auto& c : cur)
            if (c >= at) c += n;
        for (uint32_t k = 0; k < n; ++k) {
            Value* list = x.objects[cur[static_cast<size_t>(parents[k])] - 1].field("Children");
            if (!list) return Fail(err, "frame " + std::to_string(parents[k]) + " has no Children");
            list->items.push_back(xomutil::RefValue(at + k));
        }
    }

    for (const auto& [fid, words] : voxels) {
        if (fid < 0) continue;
        const Frame* f = bs.FindFrame(fid);
        if (!f) return Fail(err, "voxels: frame " + std::to_string(fid) + " is not in the base");
        const size_t cells = static_cast<size_t>(f->size[0]) * f->size[1] * f->size[2];
        if (words.size() != cells || f->voxels < 0) return Fail(err, "voxels: frame " + std::to_string(fid) + " has another size");
        for (uint32_t w : words)
            if (!ValidRunValue(w)) return Fail(err, "voxels: frame " + std::to_string(fid) + " holds an invalid voxel");
        Value* v = x.objects[cur[static_cast<size_t>(fid)] - 1].field("Voxels");
        if (!v || v->raw.size() != cells * 4) return Fail(err, "voxels: frame " + std::to_string(fid) + " has no voxel array");
        v->raw = Words(words);
    }

    // Trims, last: the kept box of each trimmed frame's (edited) voxels and corner offsets. A box holding solid cells
    // moves the frame by the box's offset from the grid's centre, and its details and child frames back by as much, so
    // everything stays where it was in the level; an empty box leaves the frame (and all on it) where it is.
    for (const FrameTrim& t : edited.trims) {
        const Frame* f = bs.FindFrame(t.frame);
        if (!f || f->voxels < 0) return Fail(err, "trim: frame " + std::to_string(t.frame) + " is not a frame of the base with voxels");
        xom::Object& o = x.objects[cur[static_cast<size_t>(t.frame)] - 1];
        Value *xs = o.field("XSize"), *ys = o.field("YSize"), *zs = o.field("ZSize"), *vox = o.field("Voxels"), *hm = o.field("HeightMap");
        if (!xs || !ys || !zs || !vox || !hm || vox->raw.size() != static_cast<size_t>(f->size[0]) * f->size[1] * f->size[2] * 4)
            return Fail(err, "trim: frame " + std::to_string(t.frame) + " has an unexpected shape");
        const std::vector<uint32_t> all = FromBytes(vox->raw);
        const int X = f->size[0], Y = f->size[1], Z = f->size[2];
        std::vector<uint32_t> kept;
        kept.reserve(static_cast<size_t>(t.size[0]) * t.size[1] * t.size[2]);
        bool held = false;
        for (int z = t.min[2]; z < t.min[2] + t.size[2]; ++z)
            for (int xx = t.min[0]; xx < t.min[0] + t.size[0]; ++xx)
                for (int y = t.min[1]; y < t.min[1] + t.size[1]; ++y) {
                    const uint32_t w = all[(static_cast<size_t>(z) * X + xx) * Y + y];
                    held |= voxels::Solid(w);
                    kept.push_back(w);
                }
        size_t solidAll = 0;
        for (uint32_t w : all) solidAll += voxels::Solid(w);
        size_t solidKept = 0;
        for (uint32_t w : kept) solidKept += voxels::Solid(w);
        if (solidKept != solidAll)
            return Fail(err, "trim: frame " + std::to_string(t.frame) + " has " + std::to_string(solidAll - solidKept) +
                                 " solid voxels outside its kept box (carve them or widen the box)");
        if (hm->size() == static_cast<size_t>(X + 1) * (Z + 1)) {
            const std::vector<uint8_t> before = hm->raw;
            hm->raw.clear();
            for (int z = t.min[2]; z <= t.min[2] + t.size[2]; ++z)
                for (int xx = t.min[0]; xx <= t.min[0] + t.size[0]; ++xx) {
                    const size_t at = (static_cast<size_t>(z) * (X + 1) + xx) * 4;
                    hm->raw.insert(hm->raw.end(), before.begin() + at, before.begin() + at + 4);
                }
        }
        xs->setInt(t.size[0]);
        ys->setInt(t.size[1]);
        zs->setInt(t.size[2]);
        vox->raw = Words(kept);
        if (!held) continue;
        Vec3 d{};
        for (int k = 0; k < 3; ++k) d[k] = t.min[k] + t.size[k] / 2.0 - f->size[k] / 2.0;
        if (d == Vec3{0, 0, 0}) continue;
        Frame local = *f;
        local.pos = {0, 0, 0};
        const Vec3 shift = Apply(FrameLocal(local), d);
        Vec3 pos{};
        if (!xomutil::GetVec(o, "Position", &pos) || !xomutil::SetVec(o, "Position", {pos[0] + shift[0], pos[1] + shift[1], pos[2] + shift[2]}))
            return Fail(err, "trim: frame " + std::to_string(t.frame) + " has no position");
        std::vector<uint32_t> back;
        for (const char* list : {"Details", "Children"})
            if (const Value* refs = o.field(list))
                for (const Value& r : refs->items) back.push_back(r.asRef());
        for (uint32_t ref : back) {
            if (ref == 0 || ref > x.objects.size()) return Fail(err, "trim: frame " + std::to_string(t.frame) + " lists a bad reference");
            xom::Object& c = x.objects[ref - 1];
            Vec3 p{};
            if (!xomutil::GetVec(c, "Position", &p) || !xomutil::SetVec(c, "Position", {p[0] - d[0], p[1] - d[1], p[2] - d[2]}))
                return Fail(err, "trim: an object on frame " + std::to_string(t.frame) + " has no position");
        }
    }
    return Serialize(x, ".xan", out, err);
}

bool BuildXom(const load::Loaded& base, const DatabankInfo& want, std::vector<uint8_t>* out, std::string* err) {
    xom::Document d = base.xom;
    const DatabankInfo& have = base.scene.databank;
    const std::string* w[5] = {&want.theme, &want.timeOfDay, &want.materialFile, &want.heightmapBase, &want.heightmapSecond};
    const std::string* h[5] = {&have.theme, &have.timeOfDay, &have.materialFile, &have.heightmapBase, &have.heightmapSecond};
    for (int k = 0; k < 5; ++k) {
        if (*w[k] == *h[k]) continue;
        const char* key = load::kDatabankKeys[k];
        bool done = false;
        for (auto& o : d.objects)
            if (o.type == "XStringResourceDetails" && xomutil::Str(o, "Name") == key) {
                done = xomutil::SetStr(o, "Value", *w[k]);
                break;
            }
        if (done) continue;
        if (!xomutil::EnsureType(d, "XStringResourceDetails", "XDataBank")) return Fail(err, "level .XOM: no string resource type");
        xom::Object obj;
        if (const xom::Object* like = FirstOf(d, "XStringResourceDetails")) {
            obj = *like;
        } else {
            std::string e;
            if (!xomutil::NewObject(d, "XStringResourceDetails", &obj, &e)) return Fail(err, e);
            if (Value* f = obj.field("Flags")) f->setInt(64);
        }
        if (!xomutil::SetStr(obj, "Name", key) || !xomutil::SetStr(obj, "Value", *w[k])) return Fail(err, "level .XOM: bad string resource");
        const uint32_t at = InsertAt(d, "XStringResourceDetails");
        if (!xomutil::InsertObject(d, at, std::move(obj))) return Fail(err, "level .XOM: could not insert " + std::string(key));
        xom::Object* bank = nullptr;
        for (auto& o : d.objects)
            if (o.type == "XDataBank") {
                bank = &o;
                break;
            }
        Value* list = bank ? bank->field("StringResources") : nullptr;
        if (!list) return Fail(err, "level .XOM: no XDataBank");
        list->items.push_back(xomutil::RefValue(at));
    }
    return Serialize(d, "level .XOM", out, err);
}
}  // namespace

bool Build(const load::Loaded& base, const Scene& edited, const VoxelEdits& voxels, const Options& opt,
           std::vector<File>* out, std::string* err) {
    out->clear();
    std::string why;
    if (!ValidateScene(edited, &why)) return Fail(err, why);
    if (!SafeStem(edited.stem)) return Fail(err, "stem '" + edited.stem + "': only letters, digits, '_' and '-'");
    if (edited.base.key != base.scene.base.key || edited.base.sha256.xan != base.scene.base.sha256.xan ||
        edited.base.sha256.xom != base.scene.base.sha256.xom || edited.base.sha256.hmp != base.scene.base.sha256.hmp)
        return Fail(err, "the scene is for another base");
    DatabankInfo db = edited.databank;
    if (opt.materialTxt) db.materialFile = "Maps\\" + edited.stem + ".txt";
    std::string e;
    if (!DatabankShape(db, true, &e)) return Fail(err, e);

    File xan{"Maps/" + edited.stem + ".xan", {}}, lvl{edited.stem + ".XOM", {}};
    if (!BuildXan(base, edited, voxels, &xan.bytes, err) || !BuildXom(base, db, &lvl.bytes, err)) return false;
    out->push_back(std::move(xan));
    out->push_back(std::move(lvl));
    if (edited.hmp == HmpMode::Copy && base.hmp) {
        out->push_back({"Maps/" + edited.stem + ".hmp", *base.hmp});
    } else if (edited.hmp == HmpMode::Flat) {
        std::vector<uint8_t> h(load::kHmpBytes, 0);
        if (base.hmp) std::copy(base.hmp->begin() + load::kHmpSide * load::kHmpSide * 4, base.hmp->end(), h.begin() + load::kHmpSide * load::kHmpSide * 4);
        out->push_back({"Maps/" + edited.stem + ".hmp", std::move(h)});
    } else if (edited.hmp == HmpMode::Paint) {
        if (!voxels.hmp || voxels.hmp->size() != kHmpBytes) return Fail(err, "hmp.mode paint: no painted surround");
        out->push_back({"Maps/" + edited.stem + ".hmp", *voxels.hmp});
    }
    if (opt.materialTxt) out->push_back({"Maps/" + edited.stem + ".txt", *opt.materialTxt});
    if (opt.chunk && luagen::Needed(edited)) {
        const std::string lua = luagen::Chunk(edited);
        out->push_back({edited.stem + ".lub", std::vector<uint8_t>(lua.begin(), lua.end())});
    }
    return true;
}

std::vector<std::string> Stale(const std::string& stem, const std::vector<File>& files) {
    std::vector<std::string> out;
    for (const std::string rel : {"Maps/" + stem + ".hmp", "Maps/" + stem + ".txt", stem + ".lub"})
        if (std::none_of(files.begin(), files.end(), [&](const File& f) { return f.rel == rel; })) out.push_back(rel);
    return out;
}

bool Apply(const load::Loaded& base, const Patch& p, const PatchRules& rules, Scene* scene, VoxelEdits* voxels,
           std::string* err) {
    Scene s = base.scene;
    if (!ApplyPatch(s, p, rules, err)) return false;
    VoxelEdits edits;
    // A new frame starts empty, with its voxels as a blob of its own.
    int64_t nextRef = 0;
    for (const Blob& b : s.blobs) nextRef = std::max(nextRef, b.ref + 1);
    for (Frame& f : s.frames) {
        if (!f.isNew) continue;
        const size_t cells = voxels::Cells(f);
        f.voxels = nextRef++;
        s.blobs.push_back({f.voxels, "voxels", f.id, cells * 4});
        edits[f.id].assign(cells, 0);
    }
    for (size_t i = 0; i < p.ops.size(); ++i) {
        const Op& op = p.ops[i];
        if (op.kind != Op::Kind::Voxels) continue;
        const Frame* f = op.frame < 0 ? nullptr : base.scene.FindFrame(op.frame);
        auto blob = f ? base.blobs.find(f->voxels) : base.blobs.end();
        if (op.frame >= 0 && blob == base.blobs.end())
            return Fail(err, "ops[" + std::to_string(i) + "].frame: " + std::to_string(op.frame) + " has no voxels");
        auto [it, fresh] = edits.try_emplace(op.frame);
        if (fresh) it->second = FromBytes(blob->second);
        std::string why;
        if (!ApplyRuns(it->second, op.runs, &why)) return Fail(err, "ops[" + std::to_string(i) + "]." + why);
        const auto* bw = op.frame < 0 ? nullptr : reinterpret_cast<const uint8_t*>(blob->second.data());
        for (size_t k = 0; k < op.runs.size(); ++k)
            for (uint32_t j = 0; j < op.runs[k].count; ++j) {
                const size_t at = (size_t(op.runs[k].start) + j) * 4;
                const uint32_t was =
                    bw ? uint32_t(bw[at]) | uint32_t(bw[at + 1]) << 8 | uint32_t(bw[at + 2]) << 16 | uint32_t(bw[at + 3]) << 24 : 0;
                if (!voxels::ValidEdit(was, op.runs[k].value, rules.blend))
                    return Fail(err, "ops[" + std::to_string(i) + "].runs[" + std::to_string(k) +
                                         "]: a voxel may only be carved, filled or painted (second material and blend stay)");
            }
    }
    // A trimmed frame keeps every solid voxel in its box, and no detail on it is tied to a voxel (voxelPos indexes the
    // whole grid).
    for (const FrameTrim& t : s.trims) {
        const Frame* f = base.scene.FindFrame(t.frame);
        auto ed = edits.find(t.frame);
        auto blob = f ? base.blobs.find(f->voxels) : base.blobs.end();
        if (!f || (ed == edits.end() && blob == base.blobs.end())) return Fail(err, "trimFrame: frame " + std::to_string(t.frame) + " has no voxels");
        const std::vector<uint32_t> words = ed != edits.end() ? ed->second : FromBytes(blob->second);
        const int X = f->size[0], Y = f->size[1];
        size_t outside = 0;
        for (size_t i = 0; i < words.size(); ++i) {
            if (!voxels::Solid(words[i])) continue;
            const int y = static_cast<int>(i % Y), xx = static_cast<int>(i / Y % X), z = static_cast<int>(i / Y / X);
            outside += xx < t.min[0] || xx >= t.min[0] + t.size[0] || y < t.min[1] || y >= t.min[1] + t.size[1] || z < t.min[2] ||
                       z >= t.min[2] + t.size[2];
        }
        if (outside)
            return Fail(err, "trimFrame: frame " + std::to_string(t.frame) + " has " + std::to_string(outside) +
                                 " solid voxels outside its kept box (carve them or widen the box)");
        for (const Detail& d : s.details)
            if (d.frame == t.frame && d.voxelPos != Vec3{0, 0, 0})
                return Fail(err, "trimFrame: frame " + std::to_string(t.frame) + " holds detail '" + d.name +
                                     "', tied to one of its voxels (voxelPos): remove the detail or leave the frame whole");
    }
    if (s.hmp == HmpMode::Paint) {
        hmp::Surround sur;
        std::string why;
        if (base.hmp && !hmp::Read(*base.hmp, &sur, &why)) return Fail(err, "base " + why);
        for (size_t i = 0; i < p.ops.size(); ++i)
            if (p.ops[i].kind == Op::Kind::Hmp && !hmp::ApplyRuns(sur, p.ops[i].heights, p.ops[i].blend, &why))
                return Fail(err, "ops[" + std::to_string(i) + "]." + why);
        int64_t ref = 0;
        for (const Blob& b : s.blobs) ref = std::max(ref, b.ref + 1);
        s.hmpRef = ref;
        s.blobs.push_back({ref, "hmp", 0, kHmpBytes});
        edits.hmp = hmp::Write(sur);
    }
    *scene = std::move(s);
    if (voxels) *voxels = std::move(edits);
    return true;
}

Patch Diff(const Scene& base, const Scene& edited, const VoxelEdits& voxels, const std::map<int64_t, std::vector<uint8_t>>* baseBlobs,
           const std::vector<uint8_t>* baseHmp) {
    Patch p;
    p.stem = edited.stem;
    p.title = edited.title;
    p.base = base.base;
    p.base.file.clear();
    const std::string* w[5] = {&edited.databank.theme, &edited.databank.timeOfDay, &edited.databank.materialFile,
                               &edited.databank.heightmapBase, &edited.databank.heightmapSecond};
    const std::string* h[5] = {&base.databank.theme, &base.databank.timeOfDay, &base.databank.materialFile,
                               &base.databank.heightmapBase, &base.databank.heightmapSecond};
    std::optional<std::string>* d[5] = {&p.databank.theme, &p.databank.timeOfDay, &p.databank.materialFile,
                                        &p.databank.heightmapBase, &p.databank.heightmapSecond};
    for (int k = 0; k < 5; ++k)
        if (*w[k] != *h[k] && !w[k]->empty()) *d[k] = *w[k];
    p.water = edited.water;
    p.spawns = edited.spawns;
    p.spawnAreas = edited.spawnAreas;
    p.hmp = edited.hmp;
    p.objects = edited.objects;
    for (const auto& b : base.details) {
        if (!b.src) continue;
        const Detail* e = edited.FindDetailBySrc(*b.src);
        Op op;
        op.src = *b.src;
        if (!e) {
            op.kind = Op::Kind::Remove;
            p.ops.push_back(std::move(op));
            continue;
        }
        op.kind = Op::Kind::Set;
        if (e->name != b.name) op.fields.name = e->name;
        if (e->resource != b.resource) op.fields.resource = e->resource;
        if (e->pos != b.pos) op.fields.pos = e->pos;
        if (e->rot != b.rot) op.fields.rot = e->rot;
        if (e->scale != b.scale) op.fields.scale = e->scale;
        if (e->voxelPos != b.voxelPos) op.fields.voxelPos = e->voxelPos;
        if (!op.fields.Empty()) p.ops.push_back(std::move(op));
    }
    for (const auto& e : edited.details) {
        if (e.src) continue;
        Op op;
        op.kind = Op::Kind::Add;
        op.frame = e.frame;
        op.fields.name = e.name;
        op.fields.resource = e.resource;
        op.fields.pos = e.pos;
        if (e.rot != Vec3{0, 0, 0}) op.fields.rot = e.rot;
        if (e.scale != Vec3{1, 1, 1}) op.fields.scale = e.scale;
        if (e.voxelPos != Vec3{0, 0, 0}) op.fields.voxelPos = e.voxelPos;
        p.ops.push_back(std::move(op));
    }
    if (baseBlobs) {
        for (const auto& f : base.frames) {
            auto ed = voxels.find(f.id);
            auto bb = baseBlobs->find(f.voxels);
            if (f.voxels < 0 || ed == voxels.end() || bb == baseBlobs->end()) continue;
            const std::vector<uint32_t> before = FromBytes(bb->second);
            const std::vector<uint32_t>& after = ed->second;
            Op op;
            op.kind = Op::Kind::Voxels;
            op.frame = f.id;
            for (size_t i = 0; i < std::min(before.size(), after.size()); ++i) {
                if (before[i] == after[i]) continue;
                if (!op.runs.empty() && op.runs.back().start + op.runs.back().count == i && op.runs.back().value == after[i]) ++op.runs.back().count;
                else op.runs.push_back({static_cast<uint32_t>(i), 1, after[i]});
            }
            if (!op.runs.empty()) p.ops.push_back(std::move(op));
        }
    }
    for (const auto& f : edited.frames) {
        if (!f.isNew) continue;
        Op add;
        add.kind = Op::Kind::AddFrame;
        add.newFrame = {f.id, f.parent, f.name, f.pos, f.size, f.scale[0]};
        p.ops.push_back(std::move(add));
        auto ed = voxels.find(f.id);
        if (ed == voxels.end()) continue;
        Op op;
        op.kind = Op::Kind::Voxels;
        op.frame = f.id;
        op.runs = voxels::Runs(std::vector<uint32_t>(ed->second.size(), 0), ed->second);
        if (!op.runs.empty()) p.ops.push_back(std::move(op));
    }
    for (const FrameTrim& t : edited.trims) {
        Op op;
        op.kind = Op::Kind::TrimFrame;
        op.frame = t.frame;
        op.trim = t;
        p.ops.push_back(std::move(op));
    }
    hmp::Surround painted, before;
    if (edited.hmp == HmpMode::Paint && voxels.hmp && hmp::Read(*voxels.hmp, &painted, nullptr)) {
        const bool hasBase = baseHmp && hmp::Read(*baseHmp, &before, nullptr);
        Op op;
        op.kind = Op::Kind::Hmp;
        hmp::Runs(hasBase ? &before : nullptr, painted, &op.heights, &op.blend);
        if (!op.heights.empty() || !op.blend.empty()) p.ops.push_back(std::move(op));
    }
    return p;
}
}  // namespace melange::erg::build
