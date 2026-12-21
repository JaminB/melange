// What the session needs from whatever carries secure-channel frames. RelayTransport is the only one today; a WebRTC
// data channel (docs/phone-protocol.md section 8) would be a second, with its own SecureChannel, and its offer, answer
// and candidates would travel as ordinary app messages over the first.
import type { Bytes } from "../proto/bytes";

export type TransportProblem = "replaced" | "bad_token" | "no_room" | "version";

export interface TransportEvents {
  /** The other end is (again) there: start a new secure session. Repeated calls are normal. */
  up(): void;
  /** Frames cannot get through for now; `connected` says whether our own side of the path is working. */
  down(connected: boolean): void;
  frame(frame: Bytes): void;
  problem(code: TransportProblem): void;
  /** Joined: the key to subscribe to "your turn" notifications with, or null where there are none. */
  joined?(pushKey: string | null): void;
}

export interface Transport {
  start(events: TransportEvents): void;
  send(frame: Bytes): void;
  /** A message for the path itself, not for the other end. */
  control?(message: object): void;
  /** Check the path now (the app came to the foreground, the network returned). */
  wake(): void;
  stop(): void;
}
