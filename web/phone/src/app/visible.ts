// Text from another person, or from a PC, as a screen may show it: without what cannot be seen. Two names that look the same
// would otherwise be two names, and one of nothing but such characters would look like none.

// Soft hyphen, joiners and marks with no look of their own, the bidi controls, the fillers of Hangul, Khmer, Mongolian and
// Braille, the tag characters, variation selectors, and halves of characters.
const UNSEEN = "[\\u00ad\\u034f\\u061c\\u115f\\u1160\\u17b4\\u17b5\\u180b-\\u180f\\u200b-\\u200f\\u2028-\\u202f\\u2060-\\u206f\\u2800\\u3164\\ufe00-\\ufe0f\\ufeff\\uffa0\\ufff9-\\ufffb\\u{e0000}-\\u{e0fff}\\p{Cs}]";
// An emoji may be several joined ones: the joiner and the colour mark stay inside of it. (No lookbehind: Safari 16.0 has none.)
const PART = "\\p{Extended_Pictographic}(?:\\ufe0f|\\p{Emoji_Modifier})?";
const CLEAN = new RegExp(`(${PART}(?:\\u200d${PART})*|[#*0-9]\\ufe0f\\u20e3)|${UNSEEN}`, "gu");
const SEEN = /[\p{L}\p{N}\p{P}\p{S}]/u;

/** "" when nothing of it can be seen. */
export function visible(text: string): string {
  if (/^[ -~]*$/.test(text)) return text.trim() ? text : "";
  const left = text.replace(CLEAN, (_, emoji: string | undefined) => emoji ?? "");
  return SEEN.test(left) ? left : "";
}
/** Cut at `max` characters, with no half of a joined emoji left hanging at the end. */
export const cut = (text: string, max: number): string => visible([...text].slice(0, max).join("")).trim();
