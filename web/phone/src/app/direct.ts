// The WebRTC data channel to the PC (protocol section 8), as far as the browser goes: one attempt. The session puts its
// own secure channel on it, carries the signalling over the relay and decides when to give up.
import type { Bytes } from "../proto/bytes";

export type Signal =
  | { type: "rtc.offer"; sdp: string }
  | { type: "rtc.ice"; candidate: string; mid: string };

export interface PeerEvents {
  signal(s: Signal): void;
  open(): void;
  frame(frame: Bytes): void;
  failed(): void;
  /** The PC's video track (section 9); it shows nothing until the PC is asked for it. */
  video?(stream: MediaStream): void;
}

export interface Peer {
  /** `video`: the PC can send it, so the offer asks to receive it. */
  start(events: PeerEvents, video?: boolean): void;
  answer(sdp: string): void;
  candidate(candidate: string, mid: string): void;
  send(frame: Bytes): void;
  close(): void;
}

/** null where the browser has no WebRTC. `stun`: "" for none (tests on one PC). */
export function rtcPeer(stun: string): Peer | null {
  if (typeof RTCPeerConnection === "undefined") return null;
  let pc: RTCPeerConnection | null = null;
  let dc: RTCDataChannel | null = null;
  let events: PeerEvents | null = null;
  let remote = false;   // the answer is set: the PC's candidates can be added
  const early: RTCIceCandidateInit[] = [];
  const failed = () => events?.failed();
  const add = (c: RTCIceCandidateInit) => void pc?.addIceCandidate(c).catch(() => {});
  return {
    start(e, video) {
      events = e;
      try {
        pc = new RTCPeerConnection({ iceServers: stun ? [{ urls: stun }] : [] });
        dc = pc.createDataChannel("melange", { ordered: true });
        dc.binaryType = "arraybuffer";
        if (video) {
          const { receiver } = pc.addTransceiver("video", { direction: "recvonly" });
          // Live play: as little buffering as the line allows, where the browser lets it be said.
          const r = receiver as RTCRtpReceiver & { jitterBufferTarget?: number | null; playoutDelayHint?: number };
          try {
            r.playoutDelayHint = 0;
            r.jitterBufferTarget = 0;
          } catch { /* its own buffering */ }
          pc.ontrack = (ev) => events?.video?.(ev.streams[0] ?? new MediaStream([ev.track]));
        }
        dc.onopen = () => events?.open();
        dc.onmessage = (m) => { if (typeof m.data !== "string") events?.frame(new Uint8Array(m.data as ArrayBuffer)); };
        dc.onclose = dc.onerror = failed;
        pc.onconnectionstatechange = () => {
          if (pc && ["disconnected", "failed", "closed"].includes(pc.connectionState)) failed();
        };
        // The offer goes first: candidates that turn up before it is sent wait for it.
        let offered = false;
        const found: Signal[] = [];
        pc.onicecandidate = (ev) => {
          if (!ev.candidate?.candidate) return;
          const s: Signal = { type: "rtc.ice", candidate: ev.candidate.candidate, mid: ev.candidate.sdpMid ?? "0" };
          if (offered) events?.signal(s);
          else found.push(s);
        };
        const own = pc;
        void own.createOffer()
          .then(async (offer) => {
            await own.setLocalDescription(offer);
            events?.signal({ type: "rtc.offer", sdp: offer.sdp! });
            offered = true;
            found.forEach((s) => events?.signal(s));
          })
          .catch(failed);
      } catch {
        queueMicrotask(failed);
      }
    },
    answer(sdp) {
      void pc?.setRemoteDescription({ type: "answer", sdp })
        .then(() => {
          remote = true;
          early.splice(0).forEach(add);
        })
        .catch(failed);
    },
    candidate(candidate, mid) {
      const c = { candidate, sdpMid: mid };
      if (remote) add(c);
      else early.push(c);
    },
    send(frame) {
      try { if (dc?.readyState === "open") dc.send(frame); } catch { failed(); }
    },
    close() {
      events = null;
      try { dc?.close(); pc?.close(); } catch { /* already gone */ }
      dc = pc = null;
    },
  };
}
