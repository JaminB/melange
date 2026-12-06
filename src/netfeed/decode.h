#pragma once
// netfeed's decoders (Melange 0.18.0): an answer's body becomes a compact tree off the main thread, which the frame pump
// later turns into Lua tables (wum_net.cpp) within [NetFeeds] ConvertMsPerFrame. Pure code, no I/O, no globals:
// tests/netfeed_selftest.cpp runs every decoder on the fixtures in tests/fixtures/netfeed.
//
//   json  plain values; JSON null is a Null node (wum.json.null in Lua), an empty array an Arr node with no items (tagged
//         as an array in Lua, like wum.json.decode). Integers without a fraction or exponent that fit int64 are Int.
//   csv   {header = {...}, rows = {{...}, ...}}: RFC 4180 quoting, CRLF or LF, cells that are entirely a number become
//         numbers, at most 100000 cells.
//   rss   RSS 2.0, RSS 1.0 (RDF) or Atom: {title, items = {{title, linkId, link, published, source, summary}, ...}}. A small
//         tolerant pull parser: no DTD (a DOCTYPE is skipped, its entities never defined), no external entities, at
//         most 32 levels deep, at most 200 items; tags and entities are stripped from text, summary is cut to 400
//         bytes. `link` is display text; linkId is filled by the caller (the link registry) for https links only.
//
// Every decoder caps the tree at 250000 nodes and 8 MB of strings; a bigger answer is a decode error.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace melange::netfeed::decode {
constexpr size_t kMaxNodes = 250000;
constexpr size_t kMaxStringBytes = 8u << 20;
constexpr size_t kMaxCsvCells = 100000;
constexpr int kMaxJsonDepth = 64;
constexpr int kMaxXmlDepth = 32;
constexpr size_t kMaxRssItems = 200;
constexpr size_t kMaxSummaryBytes = 400;
constexpr size_t kMaxTitleBytes = 1000;

enum class NodeType : uint8_t { Null, False, True, Int, Num, Str, Arr, Obj };

struct Node {
    NodeType type = NodeType::Null;
    uint32_t a = 0;  // Str: offset into Tree::strs; Arr/Obj: index of the first entry in Tree::kids
    uint32_t n = 0;  // Str: byte length; Arr: item count; Obj: member count (kids holds key, value pairs: 2n entries)
    int64_t i = 0;   // Int
    double d = 0;    // Num
};

struct Tree {
    std::vector<Node> nodes;
    std::vector<uint32_t> kids;
    std::string strs;
    uint32_t root = 0;
    bool full = false;  // a cap was hit while building

    size_t Bytes() const { return nodes.size() * sizeof(Node) + kids.size() * sizeof(uint32_t) + strs.size(); }
    std::string_view Str(const Node& s) const { return std::string_view(strs).substr(s.a, s.n); }
    const Node& At(uint32_t idx) const { return nodes[idx]; }
    // Arr item k / Obj key k and value k.
    uint32_t Item(const Node& arr, uint32_t k) const { return kids[arr.a + k]; }
    uint32_t Key(const Node& obj, uint32_t k) const { return kids[obj.a + 2 * k]; }
    uint32_t Val(const Node& obj, uint32_t k) const { return kids[obj.a + 2 * k + 1]; }
    // The value of member `key` of the object at `obj`, or -1.
    int64_t Get(uint32_t obj, std::string_view key) const;

    // Builders (decoders and tests). Each returns the new node's index; once a cap is hit `full` is set and they return 0.
    uint32_t AddNull();
    uint32_t AddBool(bool v);
    uint32_t AddInt(int64_t v);
    uint32_t AddNum(double v);
    uint32_t AddStr(std::string_view s);
    uint32_t AddArr(const std::vector<uint32_t>& items);
    uint32_t AddObj(const std::vector<std::pair<uint32_t, uint32_t>>& members);  // (key Str node, value node)
};

// A decoded answer: the tree plus, for RSS items and GDELT articles, the https links it holds (item order).
struct Decoded {
    Tree tree;
    // RSS: one entry per item ("" when the item has no https link); the caller assigns ids and stores them in the
    // item's linkId member (the node index is linkSlots[k]). JSON: every https "url" member when asked for (GDELT).
    std::vector<std::string> links;
    std::vector<uint32_t> linkSlots;  // the Int node to overwrite with the link's id (0: none)
};

bool DecodeJson(std::string_view body, Decoded* out, std::string* why, bool collectUrls = false);
bool DecodeCsv(std::string_view body, Decoded* out, std::string* why);
bool DecodeRss(std::string_view body, Decoded* out, std::string* why);

// ---- helpers, exposed for the self-test
// RFC 822/1123 (RSS pubDate: "Wed, 25 Nov 2026 20:00:00 GMT", seconds optional, numeric or named zones) and RFC 3339 /
// ISO 8601 (Atom: "2026-11-25T14:30:00Z", "+01:00", fractions). Unix seconds UTC, or false.
bool ParseFeedDate(std::string_view s, int64_t* unixOut);
// Text as a reader sees it: entities decoded (the XML five, numeric, a few common HTML names), tags stripped, whitespace
// collapsed, invalid UTF-8 replaced by U+FFFD, then cut to `maxBytes` on a character boundary.
std::string CleanText(std::string_view raw, size_t maxBytes);
// Replaces invalid UTF-8 sequences with U+FFFD.
std::string SanitizeUtf8(std::string_view s);
// A CSV cell that is entirely a number (optional sign, digits, optional fraction, optional exponent; no spaces).
bool CsvNumber(std::string_view s, bool* isInt, int64_t* i, double* d);
}  // namespace melange::netfeed::decode
