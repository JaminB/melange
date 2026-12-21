import { AppIcon } from "../shell/Art";
import type { JSX } from "preact";
import { useEffect, useReducer, useState } from "preact/hooks";
import type { Client, ClientState } from "../sdk/client";
import { errorText, useConnection } from "../sdk/hooks";
import { Store } from "../panels/store";
import { launchLaaFailure, launchWaitsForMaps, launcherStateOf, mapsEventOf, mapsStatusOf, type MapsStatus, phoneStatusOf, type PhoneStatus, setupEventOf, setupStatusOf, updateEventOf, updateStatusOf, type LauncherState, type SetupStatus, type Theme, type UpdateStatus, type VanillaResult } from "./api";
import { laaLaunchFailed, mapsLine } from "./copy";
import { VanillaDone } from "./components/VanillaDone";
import { ExternalLinkIcon, GearIcon, LifeBuoyIcon, PhoneIcon, PlayIcon, PuzzleIcon, SparkleIcon, StoreIcon } from "./icons";
import { Help } from "./pages/Help";
import { Home } from "./pages/Home";
import { Import } from "./pages/Import";
import { Phone } from "./pages/Phone";
import { Plugins } from "./pages/Plugins";
import { Settings } from "./pages/Settings";
import { initialWizard, wizardReducer } from "./state";
import { CheckGame } from "./wizard/CheckGame";
import { FindGame } from "./wizard/FindGame";
import { Install } from "./wizard/Install";
import { Ready } from "./wizard/Ready";
import { Recommended } from "./wizard/Recommended";
import { Welcome } from "./wizard/Welcome";
import { StepRail } from "./components/StepRail";
import { UpdateBanner } from "./components/UpdateBanner";

type Page = "home" | "plugins" | "store" | "phone" | "settings" | "help";
const PAGES: { id: Page; label: string; icon: (s: number) => JSX.Element }[] = [
  { id: "home", label: "Home", icon: (s) => <SparkleIcon size={s} /> },
  { id: "phone", label: "Play with your phone", icon: (s) => <PhoneIcon size={s} /> },
  { id: "plugins", label: "Plugins", icon: (s) => <PuzzleIcon size={s} /> },
  { id: "store", label: "Store", icon: (s) => <StoreIcon size={s} /> },
  { id: "settings", label: "Settings", icon: (s) => <GearIcon size={s} /> },
  { id: "help", label: "Help", icon: (s) => <LifeBuoyIcon size={s} /> },
];

function applyTheme(t: Theme) {
  const root = document.documentElement;
  if (t === "system") delete root.dataset.theme;
  else root.dataset.theme = t;
}

function Brand() {
  return (
    <span class="la-brand">
      <AppIcon />
      <span>Melange</span>
    </span>
  );
}

const STATE_TEXT: Record<ClientState, string> = { connecting: "Connecting", open: "Connected", closed: "Reconnecting", offline: "Offline" };

export function LauncherApp({ client }: { client: Client }) {
  const conn = useConnection(client);
  const [launcher, setLauncher] = useState<LauncherState>();
  const [status, setStatus] = useState<SetupStatus>();
  const [inWizard, setInWizard] = useState<boolean>();
  const [page, setPage] = useState<Page>("home");
  const [importPlugin, setImportPlugin] = useState<string>();
  const [wizard, dispatch] = useReducer(wizardReducer, undefined, initialWizard);
  const [launchError, setLaunchError] = useState<string>();
  const [launching, setLaunching] = useState(false);
  const [laaNotice, setLaaNotice] = useState<string>();
  const [oasisError, setOasisError] = useState<string>();
  const [vanilla, setVanilla] = useState<VanillaResult>();
  const [maps, setMaps] = useState<MapsStatus>();
  const [waitingMaps, setWaitingMaps] = useState(false);
  const [phone, setPhone] = useState<PhoneStatus>();

  // The paired phone, for the header and Home: what the phone helper wrote last.
  useEffect(() => {
    if (!conn.open || !client.has("launcher.phone.status")) return;
    let dead = false;
    const read = () => client.call<unknown>("launcher.phone.status").then((r) => { if (!dead) setPhone(phoneStatusOf(r)); }).catch(() => {});
    read();
    const timer = setInterval(read, 3000);
    return () => { dead = true; clearInterval(timer); };
  }, [conn.open, client]);

  useEffect(() => {
    if (!conn.open) return;
    client.call<unknown>("launcher.state").then((r) => {
      const s = launcherStateOf(r);
      setLauncher(s);
      setInWizard((prev) => prev ?? s.firstRun);
      // Restarted as administrator to finish Restore vanilla: straight back to its dialog.
      if (s.resume === "vanilla" && !s.firstRun) setPage("settings");
    }).catch(() => {});
  }, [conn.open, client]);

  // Melange updating itself: the banner over every page, Home's Melange card and Settings › Updates.
  const [update, setUpdate] = useState<UpdateStatus>();
  useEffect(() => {
    if (!conn.open || !client.has("update.status")) return;
    client.call<unknown>("update.status").then((r) => setUpdate(updateStatusOf(r))).catch(() => {});
    if (!client.has("update")) return;
    return client.subscribe<unknown>("update", undefined, (m) => {
      const u = updateEventOf(m);
      if (u) setUpdate(u);
    });
  }, [conn.open, client]);

  const loadStatus = () => client.call<unknown>("setup.status").then((r) => setStatus(setupStatusOf(r))).catch(() => {});
  useEffect(() => {
    if (!conn.open || inWizard !== false) return;
    loadStatus();
    if (!client.has("setup")) return;
    return client.subscribe<unknown>("setup", undefined, (m) => {
      const ev = setupEventOf(m);
      if (ev.status) setStatus(ev.status);
    });
  }, [conn.open, inWizard, client]);

  // Map packs Melange.exe builds by itself: a status line while it builds, and the launch that waited for it.
  useEffect(() => {
    if (!conn.open || !client.has("maps.status")) return;
    client.call<unknown>("maps.status").then((r) => setMaps(mapsStatusOf(r))).catch(() => {});
    if (!client.has("maps")) return;
    return client.subscribe<unknown>("maps", undefined, (m) => {
      const ev = mapsEventOf(m);
      if (ev.status) setMaps(ev.status);
      if (ev.launch) {
        setWaitingMaps(false);
        setLaunching(false);
        if (!ev.launch.ok) setLaunchError(ev.launch.error ?? "The game did not start.");
      }
    });
  }, [conn.open, client]);

  const setTheme = (t: Theme) => {
    setLauncher((l) => (l ? { ...l, theme: t } : l));
    applyTheme(t);
    client.call("launcher.setTheme", { theme: t }).catch(() => {});
  };
  useEffect(() => { if (launcher) applyTheme(launcher.theme); }, [launcher?.theme]);

  // The Import page's own place (spec §12.1 `#/plugins/<id>/import`): read once on load, written back so the URL
  // reflects it, but otherwise a plain piece of state like every other page here (no router).
  useEffect(() => {
    const m = /^#\/plugins\/([^/]+)\/import$/.exec(location.hash);
    if (m) { setPage("plugins"); setImportPlugin(decodeURIComponent(m[1])); }
  }, []);
  useEffect(() => {
    if (importPlugin) history.replaceState(null, "", `#/plugins/${encodeURIComponent(importPlugin)}/import`);
    else if (location.hash.startsWith("#/plugins/")) history.replaceState(null, "", "#/plugins");
  }, [importPlugin]);

  // The game starts even when the 4 GB switch fails; say so without blocking anything.
  const noteLaa = (result: unknown) => {
    const why = launchLaaFailure(result);
    setLaaNotice(why ? laaLaunchFailed(why) : undefined);
  };

  const openOasis = (panel?: string) => {
    setOasisError(undefined);
    client.call("launcher.openOasis", panel ? { panel } : {}).catch((e) => setOasisError(errorText(e)));
  };
  const launch = async () => {
    setLaunching(true);
    setLaunchError(undefined);
    setLaaNotice(undefined);
    let waits = false;
    try {
      const r = await client.call<unknown>("launcher.launch");
      waits = launchWaitsForMaps(r);
      if (waits) setWaitingMaps(true);
      else noteLaa(r);
    } catch (e) { setLaunchError(errorText(e)); } finally { if (!waits) setLaunching(false); }
  };

  if (inWizard === undefined || !conn.open) {
    return <div class="lw" aria-label="Starting Melange"><div class="lw-col"><div class="lw-skel" style="margin-top:80px"><div class="lw-skel-row" /></div></div></div>;
  }

  // Restore vanilla ran: the game folder is stock and Melange has forgotten it. Nothing else to do here but close.
  if (vanilla) return <VanillaDone client={client} result={vanilla} />;

  if (inWizard) {
    return (
      <div class="lw">
        <div class="lw-col">
          {wizard.step === "welcome" ? (
            <div class="lw-brand" aria-hidden="true">
              <AppIcon />
              <span class="lw-brand-name">Melange</span>
            </div>
          ) : <StepRail step={wizard.step} />}
          {wizard.step === "welcome" ? <Welcome client={client} state={wizard} dispatch={dispatch} />
            : wizard.step === "find" ? <FindGame client={client} state={wizard} dispatch={dispatch} />
            : wizard.step === "check" ? <CheckGame client={client} state={wizard} dispatch={dispatch} />
            : wizard.step === "install" ? <Install client={client} state={wizard} dispatch={dispatch} />
            : wizard.step === "recommended" ? <Recommended client={client} state={wizard} dispatch={dispatch} />
            : <Ready client={client} state={wizard} dispatch={dispatch} onFinish={(result) => { noteLaa(result); setInWizard(false); setLauncher((l) => (l ? { ...l, firstRun: false } : l)); }} />}
        </div>
      </div>
    );
  }

  const runLabel = status?.running ? "Running" : !status || status.melange.state === "missing" ? "Launch without Melange" : "Launch game";

  return (
    <div class="la">
      <header class="la-top">
        <Brand />
        {/* Plain words: the connection to Melange only when it is not there, otherwise the paired phone. */}
        {conn.state !== "open" ? <div class={`la-status-badge badge-${conn.state}`} role="status" aria-live="polite"><span class="dot" />{STATE_TEXT[conn.state]}</div>
          : phone?.paired ? (
            <button class={`la-status-badge la-phone-pill${phone.phoneOnline ? " on" : ""}`} data-phone-pill={phone.phoneOnline ? "online" : "paired"} onClick={() => setPage("phone")}>
              <span class="dot" />{phone.phoneOnline ? "Phone connected" : "Phone paired"}
            </button>
          ) : null}
        <button class="btn btn-primary la-launch" disabled={status?.running || launching} title={launchError} onClick={launch}>
          <PlayIcon size={14} />{waitingMaps ? "Building maps…" : launching ? "Launching…" : runLabel}
        </button>
      </header>
      <div class="la-body">
        <nav class="la-side" aria-label="Sections">
          {PAGES.map((p) => (
            <button key={p.id} class="la-tab" aria-current={page === p.id ? "page" : undefined} data-page-tab={p.id} onClick={() => { setImportPlugin(undefined); setPage(p.id); }}>
              {p.icon(16)}<span class="la-tab-label">{p.label}</span>
            </button>
          ))}
          <div class="la-side-heading" role="presentation">For tinkerers</div>
          <button class="la-tab" data-open-oasis="" onClick={() => openOasis()}><ExternalLinkIcon size={16} /><span class="la-tab-label">Oasis tools</span></button>
          <button class="la-tab" data-open-oasis="erg" onClick={() => openOasis("erg")}><ExternalLinkIcon size={16} /><span class="la-tab-label">Map editor (Erg)</span></button>
        </nav>
        <main class="la-content" aria-label={PAGES.find((p) => p.id === page)?.label}>
          <div class="la-content-inner">
            {oasisError ? <p class="hint" role="status" data-oasis-error>{oasisError}</p> : null}
            {laaNotice ? <p class="hint" role="status" data-laa-launch-failed>{laaNotice}</p> : null}
            {mapsLine(maps) ? <p class={`hint${maps?.active || waitingMaps ? "" : " warn"}`} role="status" aria-live="polite" data-maps-status={maps?.active ? "building" : "note"}>
              {maps?.active ? <span class="spin" /> : null}{mapsLine(maps)}</p> : null}
            <UpdateBanner client={client} update={update} gameRunning={!!status?.running} />
            {importPlugin ? <Import client={client} plugin={importPlugin} onBack={() => setImportPlugin(undefined)} />
              : page === "home" ? <Home client={client} status={status} update={update} onFixGame={() => { dispatch({ type: "goto", step: "find" }); setInWizard(true); }}
                                      onOpenPlugins={() => setPage("plugins")} onOpenErg={() => openOasis("erg")} onOpenSettings={() => setPage("settings")}
                                      phone={phone} onOpenPhone={() => setPage("phone")} onLaunch={launch} launchBusy={status?.running || launching}
                                      launchLabel={waitingMaps ? "Building maps…" : launching ? "Launching…" : runLabel} />
              : page === "plugins" ? <Plugins client={client} status={status} onOpenStore={() => setPage("store")} onOpenImport={setImportPlugin} />
              : page === "store" ? <Store client={client} />
              : page === "phone" ? <Phone client={client} />
              : page === "settings" ? <Settings client={client} status={status} update={update} theme={launcher?.theme ?? "system"} onTheme={setTheme}
                                                 onChangeFolder={() => { dispatch({ type: "goto", step: "find" }); setInWizard(true); }}
                                                 resumeVanilla={launcher?.resume === "vanilla"} onVanillaDone={setVanilla} />
              : <Help client={client} version={launcher?.version ?? ""} />}
          </div>
        </main>
      </div>
    </div>
  );
}
