#pragma once
// Radio stations for wum.media (protocol 2): a player opened with url "radio:<uuid>" gets its stream URL from the
// station resolver, never from a mod or a peer. The core's own resolver (Radio Browser through netfeed, ho-core-search)
// installs itself with SetResolver; without one, such an open answers "radio". Implemented in media.cpp. Main thread.
#include <functional>
#include <string>

namespace melange::media::station {
// ok: `text` is the station's stream URL (the core checks it with url::ValidStreamUrl and [Media] AllowHttpRadio before
// the helper sees it, and the helper checks it again). !ok: `text` is a short reason for the log. Call it once, on the
// main thread, now or later; a player closed meanwhile simply ignores it.
using Done = std::function<void(bool ok, const std::string& text)>;
using Resolver = std::function<void(const std::string& uuid, Done done)>;

void SetResolver(Resolver r);  // an empty function removes it
bool HaveResolver();
}  // namespace melange::media::station
