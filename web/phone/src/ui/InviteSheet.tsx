// The invite sheet, for both ways to play. Filled by package A3; nothing opens it yet.
import type { Session, View } from "../app/session";
import type { Way } from "./Ways";

export function InviteSheet(_: { way: Way; session: Session; view: View; close(): void }) {
  return null;
}
