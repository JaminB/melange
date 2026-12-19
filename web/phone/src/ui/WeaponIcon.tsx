// A weapon's picture: the one on the player's own panel when this phone has it from their PC, else a drawing of ours.
import { armOf } from "../app/arsenal";
import type { View } from "../app/session";
import { Bomb, Crate, INK } from "../juice/Art";

export function WeaponIcon({ view, id, size = 28 }: { view: View; id: unknown; size?: number }) {
  const url = view.icons.get(armOf(view.arsenal, id)?.icon ?? "");
  if (url) return <img class="wicon" data-weapon-icon="game" src={url} width={size} height={size} alt="" />;
  const tool = /^k(Utility|Mystery)/.test(String(id));
  return (
    <svg class="wicon" data-weapon-icon="drawn" viewBox="0 0 64 64" width={size} height={size} aria-hidden="true">
      <rect x="2" y="2" width="60" height="60" rx="12" fill="#ffe9b0" stroke={INK} stroke-width="4" />
      {tool ? <Crate x={15} y={15} w={34} /> : <Bomb cx={29} cy={37} r={17} lit />}
    </svg>
  );
}
