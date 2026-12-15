# Melange phone protocol, version 1

The contract between the phone app (`web/phone/`), the relay (`relay/`) and the PC helper
(`Melange.exe --phone`, `src/launcher/phone/`). Change this file first, then the code.

## The rule that outranks the others

A player needs no technical knowledge. They press "Connect phone" on the PC and scan one code.
No accounts, addresses, ports, settings files, API keys or firewall steps. Everything below that
could fail recovers on its own, and anything the player must do is said in plain words.

- The app and relay addresses are built into the app and the helper.
- The helper turns on whatever it needs (the game's Oasis server) without asking the player to.
- After the first pairing, the helper and phone find each other again with no action.
- Both ends reconnect with backoff (1 s doubling to 30 s, at once when the app returns to the
  foreground) and then resynchronise in full. No message is assumed delivered without an `ack`.
- Versions are negotiated. A mismatch says which side to update.

## 1. Relay

`wss://<relay>/r/<room>`, `room` = 16 random bytes, base64url. All base64 here is base64url, unpadded.
One Durable Object per room. One host and one active phone.

Text frames are relay control, JSON:

| From | Message | Meaning |
| --- | --- | --- |
| host | `{"t":"join","v":1,"role":"host","token":H,"joinHash":b64(SHA-256(J))}` | First join claims the room by storing SHA-256(H). `joinHash` may be replaced later by the host (revokes). |
| phone | `{"t":"join","v":1,"role":"phone","token":J}` | |
| relay | `{"t":"joined","peer":bool}` | |
| relay | `{"t":"peer","online":bool}` | |
| relay | `{"t":"error","code":"bad_token"\|"version"\|"no_room"\|"too_big"\|"rate"\|"replaced"}` | Then closes. |

`H` and `J` are 32 and 16 random bytes. Tokens are never in the URL. Binary frames are forwarded
unchanged to the other side, never stored. Keepalive: text `ping` / `pong`, answered without waking the object.

Limits (`relay/src/room.mjs`). Breaking one closes the socket with the error shown:

| Limit | Value | Error |
| --- | --- | --- |
| Binary frame | 65536 bytes | `too_big` |
| Text frame | 4096 characters | `too_big` |
| Messages per socket | burst of 120, refilled at 30 a second | `rate` |
| Sockets in a room that have not joined | 8 | `rate` (the new one) |
| Time to join | 10 s | `bad_token` |

Replacement and revocation:

- A newer joined socket of the same role replaces the older, which gets `replaced` and is closed. The other
  side is not told that its partner left; it gets `{"t":"peer","online":true}` for the newcomer.
- A host join with the right `H` and a different `joinHash` revokes the old pairing: joined phones get
  `bad_token` and are closed. A host join with a wrong `H` gets `bad_token` and changes nothing.
- A phone join before any host has claimed the room gets `no_room`.
- What each end does: the helper waits at least 30 s before it retries after `replaced`, `rate`, `version`
  or `bad_token`. The app stops after `replaced` (it offers "Use it here") and after `version` (it offers an
  update), and keeps retrying after the others.

**The paired phone's own `J`.** The `J` of a pairing link lets a phone in only until the link is used: a QR code is on a
screen, and a link may have been pasted into a chat or a mail. Once a phone has paired, the helper joins with the hash of
that phone's own token instead, `J' = HKDF-SHA256(ss, salt "melange-join-salt", info "melange-join-v1", 16 bytes)`, `ss`
the static ECDH of section 3, which only the PC and that phone can compute. Anyone else who has the link is refused
(`bad_token`) from then on: it can no longer knock the phone off the relay or see when it is there.

- The helper joins again with `J'` once the newly paired phone has sent its first message (the app has stored the PC by
  then) or has left the room, and at its start when it holds a phone paired by an older helper. A code for a different
  phone has a new random `J` as before; the phone's `J'` is given back when that code goes unused.
- The app joins with the link's `J` until the PC has confirmed the code; refused (`bad_token`), the code has been used
  or replaced, and the app says it has run out (and goes back to the PC it was paired with, if any). Paired, and refused
  with any token but `J'`, it stores `J'` and joins again at once; refused `J'`, it says so and keeps trying.

## 2. Pairing

The PC shows a QR code and the same string as a copyable link:

`https://<app>/#p=1&r=<room>&h=<helper static public key>&s=<16-byte one-time secret>&j=<J>`

Keys are P-256, public keys in the 65-byte uncompressed form. The secret expires after 5 minutes and
pairs one device. A new device that presents a used or expired code gets `expired`. The app can scan the
code itself and accepts the pasted link.

**iPhone and iPad.** The browser and the app on the Home Screen keep separate storage, and the Camera app
opens the browser. So in an iOS browser tab the app never pairs: it explains how to add Melange to the Home
Screen and leaves the code unused. The installed app starts unpaired and scans the same code (or a new one,
when five minutes have passed). Elsewhere the link pairs at once.

## 3. Secure channel

Binary frame, first byte is the type.

`0x01` hello, followed by UTF-8 JSON:

- phone: `{"v":1,"device":b64(static pub),"eph":b64(pub),"nonce":b64(16),"pair":b64(mac)}`.
  `pair` only on first pairing: HMAC-SHA256(s, "melange-pair-v1" || device || eph || nonce), raw bytes.
- helper: `{"v":1,"eph":b64(pub),"nonce":b64(16),"confirm":b64(mac)}`, or `{"v":1,"error":"unpaired"|"expired"|"version"}`.
  `v` in the reply is the helper's own protocol version, also in an error: for `version`, an app that is
  behind it updates itself and otherwise tells the player to update Melange on the PC.

A device that is already paired may send `pair` again (it may never have seen the helper's first answer): it
is accepted on its stored key, whether the secret is spent or not. `unpaired`: an unknown device without
`pair`. `expired`: an unknown device whose `pair` does not match a live secret.

Key derivation:

- `ee` = ECDH(ephemeral, ephemeral), `ss` = ECDH(static, static). Each is the 32-byte X coordinate,
  **big-endian** as WebCrypto returns it. Windows BCrypt returns little-endian and must be reversed.
- HKDF-SHA256(ikm = ee || ss, salt = noncePhone || nonceHelper, info = "melange-phone-v1", 64 bytes)
  = `kP2H` (first 32) || `kH2P` (last 32).
- `confirm` = HMAC-SHA256(kH2P, "confirm" || device || ephPhone || ephHelper).

`0x02` data: `counter` (8 bytes, big-endian) || AES-256-GCM ciphertext and 16-byte tag.
IV = 4 zero bytes || counter. AAD = the single byte `0x02`. Each direction counts from 1; a receiver
drops any frame whose counter is not above the last accepted one. New hellos reset the counters.

`tests/fixtures/phone/vectors.json` holds fixed keys, nonces and expected bytes; C++ and JavaScript
tests both check against it.

## 4. App messages

Each data frame is one JSON object with `type`. A message of a type the receiver does not know is dropped.

Phone to helper:

| Type | Fields |
| --- | --- |
| `sync` | `app` (app version). Answered by `status`. The phone sends it after every new secure session. |

Helper to phone:

| Type | Fields |
| --- | --- |
| `status` | `message` (only when the player should do something on the PC; plain words, shown as they are) |

The helper sends `status` again whenever `message` changes.

Sections 5 to 7 (the game, levels and the puzzle pack) belong to turn play, which this version does not have yet.

## 8. Direct connection

Not in this version: every message goes through the relay. Section 3 is written so that a second transport (a
WebRTC data channel with its own hello, keys and counters) can be added here later.
