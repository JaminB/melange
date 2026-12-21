// sandbox_selftest fakes for wum.game.turn/ui (owner: C1): the turn snapshot, the UI flags and wum::Phase. Included
// inside namespace melange, after the other fakes.
// wum.game.nav: the graph the game side would have built.
namespace nav {
Graph g_graph;
const char* g_why = "not-in-match";   // nullptr: g_graph is ready
uint32_t g_id = 1;
const Graph* Get(uint32_t* id, const char** why, float* progress) {
    *id = g_id, *why = g_why, *progress = 0.5f;
    return g_why ? nullptr : &g_graph;
}
}  // namespace nav
