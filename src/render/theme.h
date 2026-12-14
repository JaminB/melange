#pragma once
// The overlay's look, "Sunny Skirmish" (docs/theme.md): the palette as a night-time version that stays readable over
// the game (cream text on plum, dirt title bars, explosion-orange actions) and the theme's display face for window
// titles and the menu bar. Body text stays ImGui's own font, which is what reads best at the overlay's small sizes.
struct ImFont;

namespace melange::render::theme {
// Sets the ImGui style and loads the fonts. Call once, right after ImGui::CreateContext().
void Apply();
// The display face (Lilita One, embedded from web/public/app/fonts), or nullptr when the resource is missing.
ImFont* Display();
// Push/pop the display face for a heading; both do nothing without it.
bool PushDisplay(float extraPx = 2.f);
void PopDisplay(bool pushed);
// Back to the body face inside something begun with the display face pushed.
bool PushBody();
void PopBody(bool pushed);
}  // namespace melange::render::theme
