#pragma once
// Secret redaction as a header-only function: the log sinks (core/log.cpp, core/jlog.cpp) and the log export use it, and
// they are linked into dozens of targets, so it must not need any other source file.
//
// What is masked: an Anthropic API key (sk-ant-<letters, digits, '_' or '-'>) and a DPAPI-protected ini value
// (dpapi:<base64>), as stored by melange::secrets. Both become "********". The scan is a plain substring search first, so a
// line with neither costs two memchr-class passes and no allocation.
#include <string>
#include <string_view>

namespace melange::secrets {
namespace redact_detail {
inline bool KeyChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
// base64 plus the escapes a JSON line can put in front of '/' (the writer never escapes it, but a quoted copy might).
inline bool BlobChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=' ||
           c == '\\';
}
}  // namespace redact_detail

inline constexpr std::string_view kSkAntPrefix = "sk-ant-";
inline constexpr std::string_view kDpapiPrefix = "dpapi:";

// True when Redact(text) would change something.
inline bool NeedsRedact(std::string_view text) {
    return text.find(kSkAntPrefix) != std::string_view::npos || text.find(kDpapiPrefix) != std::string_view::npos;
}

inline std::string Redact(std::string_view text) {
    if (!NeedsRedact(text)) return std::string(text);
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        const std::string_view rest = text.substr(i);
        size_t n = 0;
        if (rest.substr(0, kSkAntPrefix.size()) == kSkAntPrefix) {
            n = kSkAntPrefix.size();
            while (i + n < text.size() && redact_detail::KeyChar(text[i + n])) ++n;
            if (n == kSkAntPrefix.size()) n = 0;  // "sk-ant-" alone is prose, not a key
        } else if (rest.substr(0, kDpapiPrefix.size()) == kDpapiPrefix) {
            n = kDpapiPrefix.size();
            while (i + n < text.size() && redact_detail::BlobChar(text[i + n])) ++n;
            if (n == kDpapiPrefix.size()) n = 0;
        }
        if (n) {
            out += "********";
            i += n;
        } else {
            out += text[i++];
        }
    }
    return out;
}
}  // namespace melange::secrets
