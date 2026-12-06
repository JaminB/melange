import { useEffect, useState } from "preact/hooks";
import type { Client } from "../../sdk/client";
import { errorText } from "../../sdk/hooks";
import type { AiKeyTest, AiState } from "../api";
import { aiKeyTestOf, aiStateOf } from "../api";
import { AI_KEY_HINT, AI_MODELS, AI_NO_MELANGE, AI_RUNNING, aiBackendLine, aiClaudeLine, aiKeyLine } from "../copy";

// Settings > AI: which backend the in-game AI prompt would use, whether Claude Code was found, the API key (write-only:
// the page never receives it) and the model. The key is typed here, sent once to ai.setKey and dropped.
export function AiSettings({ client, running }: { client: Client; running: boolean }) {
  const [s, setS] = useState<AiState>();
  const [key, setKey] = useState("");
  const [busy, setBusy] = useState<string>();
  const [error, setError] = useState<string>();
  const [test, setTest] = useState<AiKeyTest>();

  useEffect(() => {
    client.call<unknown>("ai.status").then((r) => setS(aiStateOf(r))).catch((e) => setError(errorText(e)));
  }, [client, running]);

  const act = async (what: string, fn: () => Promise<void>) => {
    setBusy(what);
    setError(undefined);
    try { await fn(); } catch (e) { setError(errorText(e)); } finally { setBusy(undefined); }
  };
  const save = () => act("save", async () => {
    const next = aiStateOf(await client.call<unknown>("ai.setKey", { key }));
    setKey("");
    setTest(undefined);
    setS(next);
  });
  const clear = () => act("clear", async () => {
    setS(aiStateOf(await client.call<unknown>("ai.clearKey")));
    setKey("");
    setTest(undefined);
  });
  const runTest = () => act("test", async () => { setTest(aiKeyTestOf(await client.call<unknown>("ai.testKey"))); });
  const setModel = (model: string) => act("model", async () => {
    await client.call("ini.set", { section: "AI", key: "Model", value: model });
    setS(aiStateOf(await client.call<unknown>("ai.status")));
  });

  if (!s) return <p class="muted small">{error ?? "Looking for Claude Code…"}</p>;
  const blocked = s.refused ?? (running || s.running ? AI_RUNNING : undefined) ?? (!s.melangeIni ? AI_NO_MELANGE : undefined);
  const disabled = !!busy || !!blocked;
  const models = AI_MODELS.some((m) => m.id === s.model) || !s.model ? AI_MODELS : [...AI_MODELS, { id: s.model, label: s.model }];
  return (
    <div class="ls-ai" data-ai>
      {error ? <p class="error" role="alert">{error}</p> : null}
      <p data-ai-backend>{aiBackendLine(s)}</p>
      <div class="ls-row"><span class="ls-row-label">Claude Code</span><span data-ai-claude class={s.claude.found ? "tone-ok" : "muted"}>{aiClaudeLine(s)}</span></div>
      <div class="ls-row"><span class="ls-row-label">API key</span><span data-ai-key class={s.apiKey === "set" ? "tone-ok" : "muted"}>{aiKeyLine(s)}</span></div>
      {blocked ? <p class="hint" role="status" data-ai-refused>{blocked}</p> : null}
      <div class="row" style="gap:8px;align-items:center;margin-top:8px">
        <input type="password" autocomplete="off" spellcheck={false} placeholder="sk-ant-…" aria-label="Anthropic API key" data-ai-input
               style="flex:1;min-width:0" value={key} disabled={disabled}
               onInput={(e) => setKey((e.currentTarget as HTMLInputElement).value)} />
        <button class="btn" data-ai-save disabled={disabled || !key.trim()} title={blocked} onClick={save}>Save</button>
        <button class="btn" data-ai-test disabled={!!busy || s.apiKey === "unset"} onClick={runTest}>Test</button>
        <button class="btn danger" data-ai-clear disabled={disabled || s.apiKey === "unset"} title={blocked} onClick={clear}>Clear</button>
      </div>
      {test ? <p role="status" data-ai-test-result class={test.ok ? "tone-ok" : "tone-bad"}>{test.message}</p> : null}
      <p class="muted small">{AI_KEY_HINT}</p>
      <div class="row" style="gap:8px;align-items:center;margin-top:8px">
        <label for="ls-ai-model">Model</label>
        <select id="ls-ai-model" data-ai-model value={s.model || models[0].id} disabled={disabled} title={blocked}
                onChange={(e) => setModel((e.currentTarget as HTMLSelectElement).value)}>
          {models.map((m) => <option key={m.id} value={m.id}>{m.label}</option>)}
        </select>
      </div>
    </div>
  );
}
