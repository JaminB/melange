#pragma once
// wum.media.search and the radio station resolver (Melange 0.18.0, Holo). Implemented in search.cpp on
// netfeed::FetchInternal; the pure rules are in search_logic.h. Main thread only.
namespace melange::media::search {
// Registers the station resolver (media::station::SetResolver) and the per-frame pump (timeouts, answers that were
// ready at once). Called by the Media module's Install (inside DllMain: registrations only).
void Install();
}  // namespace melange::media::search
