// Just enough chess to draw a FEN and group the PC's legal moves; the PC decides what is legal.
export const FILES = "abcdefgh";

/** square ("e4") to FEN piece letter; uppercase is White. */
export function pieces(fen: string): Map<string, string> {
  const out = new Map<string, string>();
  fen.split(" ")[0].split("/").slice(0, 8).forEach((row, r) => {
    let f = 0;
    for (const c of row) {
      if (c >= "1" && c <= "8") f += +c;
      else if (f < 8 && /[pnbrqk]/i.test(c)) out.set(`${FILES[f++]}${8 - r}`, c);
    }
  });
  return out;
}

export const whiteToMove = (fen: string) => fen.split(" ")[1] !== "b";

/** The 64 squares in screen order, the player's side at the bottom. */
export function squares(white: boolean): string[] {
  const out: string[] = [];
  for (let r = 8; r >= 1; r--) for (let f = 0; f < 8; f++) out.push(`${FILES[f]}${r}`);
  return white ? out : out.reverse();
}

export const targetsFrom = (moves: string[], from: string) => new Set(moves.filter((m) => m.startsWith(from)).map((m) => m.slice(2, 4)));

/** The moves between two squares: one, or four when it is a promotion. */
export const movesBetween = (moves: string[], from: string, to: string) => moves.filter((m) => m.startsWith(from + to));

export const PIECE_NAME: Record<string, string> = { k: "king", q: "queen", r: "rook", b: "bishop", n: "knight", p: "pawn" };
const cap = (s: string) => s[0]!.toUpperCase() + s.slice(1);

/** A move said in words, so the tap before "Play it!" is a real confirmation: "Rook b7 to b3, takes the pawn." */
export function moveWords(fen: string, uci: string): string {
  const board = pieces(fen);
  const from = uci.slice(0, 2), to = uci.slice(2, 4);
  const p = board.get(from)?.toLowerCase();
  if (!p) return `${from} to ${to}.`;
  if (p === "k" && Math.abs(from.charCodeAt(0) - to.charCodeAt(0)) === 2) return `King ${from} to ${to}: castles.`;
  const taken = board.get(to)?.toLowerCase() ?? (p === "p" && from[0] !== to[0] ? "p" : undefined);
  const promo = uci[4] ? `, becomes a ${PIECE_NAME[uci[4]]}` : "";
  return `${cap(PIECE_NAME[p]!)} ${from} to ${to}${taken ? `, takes the ${PIECE_NAME[taken]}` : ""}${promo}.`;
}

/**
 * A move in a few words for the "best was" line: "Knight to f7". When another piece of the same kind could also go there (the
 * puzzle's own move list says), the square it starts from is named too: "Knight e5 to f7". Castling and promotion are said.
 */
export function bestWords(fen: string, moves: string[], uci: string): string {
  const board = pieces(fen);
  const from = uci.slice(0, 2), to = uci.slice(2, 4);
  const p = board.get(from)?.toLowerCase();
  if (!p) return `${from} to ${to}`;
  if (p === "k" && Math.abs(from.charCodeAt(0) - to.charCodeAt(0)) === 2) return "Castle";
  const rival = moves.some((m) => m.slice(2, 4) === to && m.slice(0, 2) !== from && board.get(m.slice(0, 2))?.toLowerCase() === p);
  const promo = uci[4] ? `, becomes a ${PIECE_NAME[uci[4]]}` : "";
  return `${cap(PIECE_NAME[p]!)}${rival ? ` ${from}` : ""} to ${to}${promo}`;
}
