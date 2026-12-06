#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "erg/scene.h"
#include "xom/json.h"

// Shared JSON helpers of the scene and patch codecs (internal).
namespace melange::erg::jsonio {
using xom::Json;

std::string Compact(const Json& v);                   // no whitespace; numbers as their literal text
Json Num(double v);                                   // shortest round-trip text; integers without ".0"
Json Int(int64_t v);
Json Vec(const Vec3& v);
Json Str(std::string_view s);

// Readers set *err ("<path>: <why>") and return false; the path is passed in by the caller.
bool Obj(const Json* v, const std::string& path, std::string* err);
bool GetString(const Json& o, const char* key, const std::string& path, std::string* out, std::string* err,
               bool required = true);
bool GetInt(const Json& o, const char* key, const std::string& path, int64_t lo, int64_t hi, int64_t* out,
            std::string* err, bool required = true);
bool GetNumber(const Json& v, const std::string& path, double lo, double hi, double* out, std::string* err);
bool GetVec(const Json& o, const char* key, const std::string& path, Vec3* out, std::string* err, bool required,
            double limit = 1e6);
bool OnlyKeys(const Json& o, std::initializer_list<std::string_view> keys, const std::string& path, std::string* err);
bool IsHex64(std::string_view s);
// A new frame's optional "corners": (size[0]+1)*(size[2]+1) numbers within kMaxCornerOffset; absent leaves *out empty.
bool GetCorners(const Json& o, const std::string& path, const std::array<int, 3>& size, std::vector<double>* out, std::string* err);
Json CornersJson(const std::vector<double>& corners);
// A trim's fields (frame, min, size) in a scene's `trims` entry or a patch's trimFrame op; shape only (ValidTrim checks
// it against the frame).
bool ParseTrim(const Json& o, const std::string& path, FrameTrim* out, std::string* err);
void TrimFields(const FrameTrim& t, Json* o);

// erg-scene/2 and erg-patch/2 share these blocks.
bool GetBool(const Json& o, const char* key, const std::string& path, bool* out, std::string* err, bool required = true);
bool ParseObjects(const Json* arr, std::vector<ObjectSpec>* out, std::string* err);
Json ObjectsJson(const std::vector<ObjectSpec>& objects);
bool ParseKind(const Json* o, bool* survivor, std::string* err);
Json KindJson(bool survivor);
bool ParseScript(const Json* o, ScriptMeta* out, std::string* err);
Json ScriptJson(const ScriptMeta& m);
// The "spawns" block: {mode} and, with mode areas only, {areas: [{name, group, knots}], pattern: ["group",
// "group:opposite"], opposite: [[a, b]]} (pattern and opposite optional). Areas are validated (ValidateSpawnAreas).
bool ParseSpawns(const Json* o, SpawnMode* mode, SpawnAreas* areas, std::string* err);
Json SpawnsJson(SpawnMode mode, const SpawnAreas& areas);
}  // namespace melange::erg::jsonio
