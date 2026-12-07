#pragma once
// Marks the input posts wum.pilot makes itself (src/pilot/pilot.cpp), so the pilot's input lock lets them through and the
// Controls module leaves their numbers alone. Main thread only, like every input post.
namespace melange::pilot {
inline bool g_posting = false;
inline bool Posting() { return g_posting; }
struct PostScope {
    PostScope() { g_posting = true; }
    ~PostScope() { g_posting = false; }
};
}  // namespace melange::pilot
