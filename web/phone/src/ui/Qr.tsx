/** A QR code from its rows, black on white with the empty border a camera needs. */
export function Qr({ rows }: { rows: string[] }) {
  const n = rows.length, edge = 4;
  let d = "";
  rows.forEach((row, y) => {
    for (const run of row.matchAll(/1+/g)) d += `M${run.index} ${y}h${run[0].length}v1h-${run[0].length}z`;
  });
  return (
    <svg class="qr" data-qr={n} viewBox={`${-edge} ${-edge} ${n + 2 * edge} ${n + 2 * edge}`} shape-rendering="crispEdges" role="img" aria-label="The code to scan">
      <rect x={-edge} y={-edge} width={n + 2 * edge} height={n + 2 * edge} fill="#fff" />
      <path d={d} fill="#000" />
    </svg>
  );
}
