// The QR code of a link, drawn on this phone: a picture from the PC could hold another link than the one beside it.
import qrcode from "qrcode-generator";

const drawn = new Map<string, string[]>();   // the messages that carry a link come again and again

/** Rows of 0 and 1 with no border; [] when it cannot be drawn. */
export function qrRows(link: string): string[] {
  const kept = drawn.get(link);
  if (kept) return kept;
  let rows: string[] = [];
  try {
    const qr = qrcode(0, "M");
    qr.addData(link);
    qr.make();
    const side = Array.from({ length: qr.getModuleCount() }, (_, i) => i);
    rows = side.map((y) => side.map((x) => (qr.isDark(y, x) ? "1" : "0")).join(""));
  } catch { /* too long for one: the link is there without it */ }
  if (drawn.size >= 8) drawn.clear();
  drawn.set(link, rows);
  return rows;
}
