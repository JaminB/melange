// The match report card, opened by itself when a side is wiped out and from the clubhouse afterwards: what the match
// came to, a picture drawn from the map and props only that can be shared, and the way to play again.
import { useMemo, useState } from "preact/hooks";
import { fit, loadPicks } from "../app/localPicks";
import type { Session, View } from "../app/session";
import { levelName } from "../app/text";
import { pictureSize, RESULT_WORDS, type Report, reportSvg, reportText } from "../juice/report";
import { Burst } from "../juice/Art";
import { useLandImage } from "./Orders";

const OPEN = "melange.friends-open";

const svgAddress = (svg: string) => `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}`;

/** The picture as a PNG of `size`, drawn in a canvas from the SVG (itself made of the map and props only). */
export function picturePng(svg: string, size: [number, number]): Promise<Blob> {
  return new Promise((ok, fail) => {
    const img = new Image();
    // A data address, not a blob one: the app's page allows pictures from itself and from data only.
    img.onload = () => {
      const c = document.createElement("canvas");
      [c.width, c.height] = size;
      c.getContext("2d")!.drawImage(img, 0, 0, c.width, c.height);
      c.toBlob((b) => (b ? ok(b) : fail(new Error("no picture"))), "image/png");
    };
    img.onerror = () => fail(new Error("no picture"));
    img.src = svgAddress(svg);
  });
}

export function ReportCard({ session, view, report, close }: { session: Session; view: View; report: Report; close(): void }) {
  const land = useLandImage(report.props.land, report.props.water);
  const svg = useMemo(() => reportSvg(report, land), [report, land]);
  const [said, setSaid] = useState("");
  const { local, localAsk } = view;
  const solo = report.mode === "local";
  const ready = solo && local?.state === "menu" && !local.online && !!view.localOptions?.ready && localAsk?.ok !== null;
  const again = () => {
    if (solo) {
      if (session.localStart(fit(loadPicks(), view.localOptions))) close();
      return;
    }
    // With friends: back to the clubhouse with the friends list open, to ask them again.
    try { sessionStorage.setItem(OPEN, "1"); } catch { /* the clubhouse opens as usual */ }
    close();
  };
  const share = async () => {
    try {
      const file = new File([await picturePng(svg, pictureSize(report))], "match-report.png", { type: "image/png" });
      const text = reportText(report);
      if (navigator.canShare?.({ files: [file] })) await navigator.share({ files: [file], text, title: "Match report" });
      else {
        const a = document.createElement("a");
        a.href = URL.createObjectURL(file);
        a.download = file.name;
        a.click();
        setTimeout(() => URL.revokeObjectURL(a.href), 4000);
        setSaid("Picture saved.");
      }
    } catch (e) {
      if ((e as Error)?.name !== "AbortError") setSaid("Could not make the picture.");
    }
  };
  return (
    <div class="shelf report" data-screen="report" role="dialog" aria-label="Match report">
      <div class="shelf-card">
        <div class="row"><h1 class="grow">Match report</h1><button data-action="close-report" onClick={close}>Close</button></div>
        <div class="report-head" data-result={report.result}>
          <Burst word={report.result === "won" ? "YOU\nWIN!" : report.result === "lost" ? "OOF!" : "THE\nEND"} tone={report.result === "won" ? "hot" : "cool"} size={120} />
          <div><b>{RESULT_WORDS[report.result]}</b><small>{report.turns} {report.turns === 1 ? "turn" : "turns"} of your own</small></div>
        </div>
        {/* The numbers are in the picture only; its words are there too for a screen reader. */}
        <img class="report-pic" data-report-picture src={svgAddress(svg)} alt={`Your match, drawn from the map. ${reportText(report)}`} />
        {report.levels.length > 0 && <p class="note" data-report-levels>Levels: {report.levels.map((l) => (l === 0 ? "below zero" : levelName(l).toLowerCase())).join(", ")}.</p>}
        <button class="primary" data-action="share-report" onClick={share}>Share the picture</button>
        {said && <p class="note-line center" role="status">{said}</p>}
        {solo
          ? <button data-action="same-again" disabled={!ready} onClick={again}>Same again</button>
          : <button data-action="again" onClick={again}>Again?</button>}
        {solo && !ready && <p class="note-line center">{localAsk?.ok === null ? "Asking your PC…" : "Same again is ready when the game is back at its menu."}</p>}
        <p class="note">Drawn on this phone from the map. Nothing is sent anywhere until you share it.</p>
      </div>
    </div>
  );
}
