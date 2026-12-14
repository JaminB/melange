# Hosting the phone service (for the owner)

Players need two things on the internet, both on your Cloudflare account:

| What | Folder | Cloudflare name | Address it gets |
| --- | --- | --- | --- |
| The relay, which passes encrypted messages between phone and PC | `relay/` | `melange-relay` | `wss://melange-relay.<you>.workers.dev` |
| The phone app, static files | `web/phone/` | `melange-phone` | `https://melange-phone.<you>.workers.dev` |

`<you>` is your account's workers.dev subdomain. A free account is enough to start. Do this before you tag a release: both
addresses are built into `Melange.exe`.

## 1. Once

1. Make a Cloudflare account and turn on two-factor sign-in. Whoever controls this account controls the phone app, and
   the phone app holds every player's pairing key.
2. In the dashboard open **Workers & Pages** and pick your workers.dev subdomain.
3. Install Node.js 22 or newer (with npm). The portable Node in `tools\` has no npm.

All commands below are PowerShell, run from the repository root.

```powershell
cd relay
npm ci --ignore-scripts
npx wrangler login
cd ..
```

## 2. Put the two addresses in

Edit `web\phone\config.json`, the one place they are written, and commit it:

```json
{
  "relayUrl": "wss://melange-relay.<you>.workers.dev",
  "appUrl": "https://melange-phone.<you>.workers.dev"
}
```

No trailing slash. `Melange.exe` reads this file when it is configured by CMake, and `web\phone\build.ps1` when the app is
built. Until you change it, it holds `.invalid` addresses that can never resolve: the app will not build and Melange tells
the player that phones are not set up.

## 3. Deploy the relay

```powershell
cd relay
npm test
npx wrangler deploy
cd ..
```

Check the address that wrangler prints against `relayUrl`. Opening `https://melange-relay.<you>.workers.dev/` in a
browser should say `Not found`.

## 4. Build and deploy the app

```powershell
.\web\phone\fetch.ps1
.\web\phone\build.ps1
.\relay\node_modules\.bin\wrangler.cmd deploy --config web\phone\wrangler.toml
```

Check the address against `appUrl`, then open it on your phone: it should show **Connect to your PC**.

## 5. Release Melange

Tag the release as usual. The release build takes the addresses from the committed `config.json`. For a local build,
configure again (`cmake --preset x86-release`) and build `melange_launcher`.

Then try it end to end once: **Connect phone** on the PC, scan, and see the phone say it is connected.

## Updating

- **App:** repeat step 4. Phones pick the new version up by themselves, outside a match.
- **Relay:** repeat step 3. Connected players reconnect by themselves.
- If you change the protocol, deploy the relay and app before the release that needs them.

## Changing an address later

Do not do this casually. Installed copies of Melange keep the old addresses until they are updated, and a paired phone
keeps its keys under the old app address, so every player has to pair again. If you might want your own domain, set it up
before the first public release.

## Limits, cost and abuse

- The free plan cannot bill you: when a daily limit is reached, requests fail until it resets (00:00 UTC). Do not move to
  a paid plan without first setting up usage alerts.
- The relay has no accounts. Anyone who knows its address can open rooms and use up the daily allowance, which stops the
  phone feature for everyone for the rest of the day. It cannot expose or control anyone's game. Watch the Worker's
  request graph; if it is abused, a custom domain lets you add Cloudflare rate-limiting rules.
- Every paired PC keeps a connection open whenever it is on, so idle players use some allowance too. Check the current
  Durable Objects limits on Cloudflare's pricing page as the player count grows.
- A room's record (two hashes) is kept until you delete the Worker's storage.
- The relay writes no logs of its own and never stores messages.

## Turning it off

`npx wrangler delete` in `relay\` removes the relay, and
`.\relay\node_modules\.bin\wrangler.cmd delete --config web\phone\wrangler.toml` removes the app. Do not give up the
workers.dev subdomain while released copies of Melange still point at it: whoever took it over would receive your
players' pairing links.
