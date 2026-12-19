// Our own small icons, drawn in the theme's ink: no emoji, no borrowed art.
const PATHS: Record<string, [string, string]> = {
  tent: ["M3 20L12 5L21 20Z", "M12 5V20M9 20L12 13L15 20M1 20H23"],
  mail: ["M3 6H21V18H3Z", "M3 6L12 13L21 6"],
  cup: ["M7 3H17V9Q17 14 12 14Q7 14 7 9Z", "M7 5H4Q4 10 8 11M17 5H20Q20 10 16 11M12 14V18M8 21H16L15 18H9Z"],
  help: ["M12 2A10 10 0 1 1 11.99 2Z", "M9 9Q9 6 12 6Q15 6 15 9Q15 11 12 12V14M12 17V17.5"],
  gear: ["M12 8A4 4 0 1 1 11.99 8Z", "M12 2V5M12 19V22M2 12H5M19 12H22M5 5L7 7M17 17L19 19M5 19L7 17M17 7L19 5"],
  plane: ["M2 12L22 4L16 20L11 14Z", "M11 14L22 4"],
  pawn: ["M12 3A3 3 0 1 1 11.99 3Z", "M10 10H14L15 17H9ZM7 21H17M9 17L8 21M15 17L16 21"],
};
const FILL: Record<string, string> = { tent: "#ffd92e", mail: "#fff", cup: "#ffd92e", help: "#35a7ff", gear: "#fff6dc", plane: "#fff", pawn: "#ffd92e" };

export function Icon({ name, size = 28 }: { name: keyof typeof PATHS | string; size?: number }) {
  const [shape, lines] = PATHS[name] ?? PATHS.help!;
  return (
    <svg class="icon" viewBox="0 0 24 24" width={size} height={size} aria-hidden="true">
      <path d={shape} fill={FILL[name] ?? "#fff"} stroke="currentColor" stroke-width="1.8" stroke-linejoin="round" />
      <path d={lines} fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" />
    </svg>
  );
}
