// Home: one hero card that says whether the game is ready to play (and the one thing to fix when it is not), then the
// state of each part in plain words. Build numbers, versions and paths are behind each card's "details".
import { useEffect, useState } from "preact/hooks";
import type { Client } from "../../sdk/client";
import { errorText } from "../../sdk/hooks";
import { loadedSinceInstall, whenText, type PhoneStatus, type SetupStatus, type UpdateStatus } from "../api";
import { busyNotice } from "../copy";
import { ExportLogs } from "../components/ExportLogs";
import { StatusCard, type Tone } from "../components/StatusCard";
import { ExternalLinkIcon, FolderIcon, PhoneIcon, PlayIcon, PuzzleIcon, SparkleIcon } from "../icons";
import { type Kind, Picture } from "../../shell/Art";

export interface HomeProps {
  client: Client; status: SetupStatus | undefined; update?: UpdateStatus; phone?: PhoneStatus;
  onFixGame: () => void; onOpenPlugins: () => void; onOpenErg?: () => void; onOpenSettings: () => void; onOpenPhone?: () => void;
  onLaunch?: () => void; launchLabel?: string; launchBusy?: boolean;
}

const STORE_LABEL: Record<string, string> = { steam: "Steam", gog: "GOG", unknown: "" };

interface Hero { art: Kind; word?: string; title: string; text: string; action?: string; onAction?: () => void; tone: "ready" | "problem" | "running" }

export function Home({ client, status, update, phone, onFixGame, onOpenPlugins, onOpenErg, onOpenSettings, onOpenPhone, onLaunch, launchLabel, launchBusy }: HomeProps) {
  const [counts, setCounts] = useState<{ on: number; updates: number; names: string[] } | undefined>();
  const [storeDown, setStoreDown] = useState(false);
  const [restoreBusy, setRestoreBusy] = useState(false);
  const [notice, setNotice] = useState(true);

  useEffect(() => {
    let dead = false;
    (async () => {
      try {
        const mods = await client.call<unknown[]>("mods.list");
        const on = Array.isArray(mods) ? mods.filter((m) => (m as { on?: boolean })?.on) : [];
        const names = on.map((m) => String((m as { name?: unknown; id?: unknown }).name ?? (m as { id?: unknown }).id ?? "")).filter(Boolean);
        let updates = 0;
        try { updates = ((await client.call<unknown[]>("store.list", { filter: "updates" })) ?? []).length; } catch { /* store not reachable */ }
        if (!dead) { setCounts({ on: on.length, updates, names }); setStoreDown(false); }
      } catch {
        if (!dead) setStoreDown(true);
      }
    })();
    return () => { dead = true; };
  }, [client, status?.melange.state]);

  if (!status) return <div class="lc-grid"><SkeletonCards /></div>;

  const game = status.game;
  const store = game ? STORE_LABEL[game.store] : "";
  const gameOk = !!game && game.verdict === "ok";
  const gameCard: { tone: Tone; text: string; action?: string; onAction?: () => void } =
    status.running ? { tone: "warn", text: "Running now" }
    : !gameOk ? { tone: "bad", text: game?.verdict === "wrongBuild" ? "A version Melange can't use" : "Not found", action: "Fix", onAction: onFixGame }
    : { tone: "ok", text: "Found and up to date" };

  const loader = status.loader;
  const ualOther = status.otherLoaders.find((d) => d.kind === "ual");
  const loaderOk = loader.state === "ual" || (loader.state === "none" && !!ualOther);
  const loaderText = loader.state === "ual" ? `${loader.dll?.description || loader.dll?.product || "Ultimate ASI Loader"} ${loader.dll?.version ?? ""}`.trim()
    : loader.state === "none" && ualOther ? `Using ${ualOther.file} as loader`
    : loader.state === "none" ? "Missing"
    : `${loader.dll?.description || loader.dll?.product || "Unknown program"}'s dinput8.dll`;

  const m = status.melange;
  const loaded = !!m.lastLoad && loadedSinceInstall(status);
  // A newer Melange than this app, from Melange.exe's own update check (the banner above has the button).
  const newer = update?.phase === "ready" ? `Melange ${update.latest} is ready to install`
    : update?.phase === "downloading" ? `Downloading Melange ${update.latest}…` : undefined;
  const melangeCard: { tone: Tone; text: string; action?: string } =
    m.state === "missing" ? { tone: "bad", text: "Not installed", action: "Install" }
    : m.state === "damaged" ? { tone: "bad", text: "Needs repairing", action: "Repair" }
    : !loaderOk ? { tone: "bad", text: "The game can't load it yet", action: "Repair" }
    : m.state === "disabled" ? { tone: "warn", text: "Switched off", action: "Enable" }
    : m.state === "older" ? { tone: "warn", text: "Installed, an update is ready", action: "Update" }
    : newer ? { tone: "ok", text: "Installed, an update is ready" }
    : loaded ? { tone: "ok", text: "Installed and working" }
    : { tone: "ok", text: "Installed, not played yet" };

  const pluginsCard: { tone: Tone; text: string } =
    storeDown ? { tone: "warn", text: "Can't reach the store" }
    : counts ? { tone: counts.updates ? "warn" : "ok", text: `${counts.on} on${counts.updates ? `, ${counts.updates} to update` : ""}` }
    : { tone: "ok", text: "…" };

  const phoneCard: { tone: Tone; text: string; action: string } | undefined = !phone ? undefined
    : !phone.paired ? { tone: "warn", text: "Not set up", action: "Set up" }
    : phone.phoneOnline ? { tone: "ok", text: "Your phone, here now", action: "Open" }
    : { tone: "ok", text: "Paired. Open Melange on it to play", action: "Open" };

  // One card on top: ready, or the single thing in the way and its fix.
  const hero: Hero = status.running ? { tone: "running", art: "boom", word: "GAME\nON!", title: "The game is running", text: "Have fun! Changes here wait until you close it." }
    : !gameOk ? { tone: "problem", art: "fuse", title: game?.verdict === "wrongBuild" ? "This copy of the game won't work" : "Where is your game?", text: game?.verdict === "wrongBuild" ? "Melange needs build #1077 of Worms Ultimate Mayhem." : "Melange can't find Worms Ultimate Mayhem.", action: "Find the game", onAction: onFixGame }
    : m.state === "missing" || m.state === "damaged" ? { tone: "problem", art: "smoke", title: m.state === "missing" ? "Melange isn't installed" : "Melange needs repairing", text: "It only takes a moment.", action: m.state === "missing" ? "Install it" : "Repair it", onAction: onOpenSettings }
    : !loaderOk ? { tone: "problem", art: "fuse", title: "The game can't load Melange yet", text: "Another program's file is in the way. Settings can put it right.", action: "Fix it", onAction: onOpenSettings }
    : { tone: "ready", art: "party", word: "READY!", title: "Ready to play!", text: phone?.paired ? "Everything is set up, your phone too." : "Everything is set up." };

  const canRestore = notice && status.install?.loader === "replaced" && status.backups.length > 0;
  const busy = status.busy;
  const restore = async () => {
    const backup = status.backups[0];
    if (!backup) return;
    setRestoreBusy(true);
    try { await client.call("setup.restore", { backupId: backup.id }); } catch (e) { void errorText(e); } finally { setRestoreBusy(false); setNotice(false); }
  };

  return (
    <div data-page="home">
      {busy ? <div class="lc-notice" role="status" aria-live="polite" data-notice="busy">{busyNotice(busy)}</div> : null}
      {canRestore ? (
        <div class="lc-notice" role="status" data-notice="restore">
          <span>You replaced the previous dinput8.dll. <button class="link" disabled={restoreBusy || !!busy} title={busy ? busyNotice(busy) : undefined} onClick={restore}>Restore it</button></span>
          <button class="link" onClick={() => setNotice(false)} aria-label="Dismiss">Dismiss</button>
        </div>
      ) : null}
      <section class={`lc-hero lc-hero-${hero.tone}`} data-hero={hero.tone} aria-label={hero.title}
               data-notice={hero.tone === "running" ? "running" : undefined} role={hero.tone === "running" ? "status" : undefined}>
        <div class="lc-hero-art"><Picture kind={hero.art} word={hero.word} size={112} /></div>
        <div class="lc-hero-text">
          <h1>{hero.title}</h1>
          <p>{hero.text}</p>
        </div>
        {hero.action ? <button class="btn btn-primary btn-lg lc-hero-go" data-hero-action onClick={hero.onAction}>{hero.action}</button>
          : hero.tone === "ready" && onLaunch ? (
            <button class="btn btn-primary btn-lg lc-hero-go" data-hero-action="launch" disabled={launchBusy} onClick={onLaunch}><PlayIcon size={18} />{launchLabel ?? "Launch game"}</button>
          ) : null}
      </section>
      <div class="lc-grid lc-grid-3">
        <StatusCard id="game" icon={<FolderIcon />} label="The game" tone={gameCard.tone} status={gameCard.text}
                    actionLabel={gameCard.action} onAction={gameCard.onAction}
                    more={game ? <>{store ? `${store} · ` : ""}{game.verdict === "ok" ? "build #1077" : game.exe?.build ? `build ${game.exe.build}, not #1077` : "not build #1077"}<br /><span class="mono">{game.path}</span></> : undefined} />
        <StatusCard id="melange" icon={<SparkleIcon />} label="Melange" tone={melangeCard.tone} status={melangeCard.text}
                    actionLabel={melangeCard.action} onAction={onOpenSettings}
                    more={<>
                      Melange {m.version}{m.lastLoad ? `, last loaded ${whenText(m.lastLoad.at)}` : ""}{newer ? <><br />{newer}</> : null}
                      <br />Loader: {loaderText}
                    </>} />
        {phoneCard ? (
          <StatusCard id="phone" icon={<PhoneIcon />} label="Your phone" tone={phoneCard.tone} status={phoneCard.text}
                      actionLabel={phoneCard.action} onAction={onOpenPhone} />
        ) : null}
        <StatusCard id="plugins" icon={<PuzzleIcon />} label="Plugins" tone={pluginsCard.tone} status={pluginsCard.text}
                    detail={counts?.names.length ? `${counts.names.slice(0, 3).join(", ")}${counts.names.length > 3 ? ", …" : ""}` : undefined}
                    actionLabel={!storeDown ? "Manage" : undefined} onAction={onOpenPlugins} />
      </div>
      {onOpenErg ? (
        <>
          <h2 class="lc-section">Make your own</h2>
          <div class="lc-grid">
            <StatusCard id="erg" icon={<ExternalLinkIcon />} label="Make a map" tone="ok" status="Erg map editor"
                        detail="Shape terrain, place objects and spawns, then test or export it. Opens in your browser."
                        actionLabel="Open editor" onAction={onOpenErg} />
          </div>
        </>
      ) : null}
      {/* Only once Melange has run in the game: before that there is no game to export. */}
      {m.lastLoad ? (
        <div class="lc-foot" data-foot="export">
          <span class="muted">Something went wrong in your last game?</span>
          <ExportLogs client={client} compact />
        </div>
      ) : null}
    </div>
  );
}

function SkeletonCards() {
  return <>{[0, 1, 2, 3].map((i) => <div class="lc-card" key={i}><div class="lw-skel-row" style="height:64px" /></div>)}</>;
}
