// Whose shape and colour is whose, as drawn: in Table talk by who speaks, and in the map's list of teams by name.
// `dashed` is the neutral mark. Shapes and colours are read as the browser has them, not by a class or number of the app's.
export const marks = (page) => page.evaluate(() => {
  const look = (el) => {
    const shape = el?.querySelector("path");
    return shape ? `${shape.getAttribute("d")} ${getComputedStyle(shape).fill}` : el ? getComputedStyle(el).borderTopStyle : "";
  };
  const chat = {}, teams = {};
  for (const li of document.querySelectorAll('[data-card="table-talk"] li[data-talk-item]')) (chat[li.dataset.talkItem] ??= new Set()).add(look(li.querySelector(".talk-token")));
  for (const l of document.querySelectorAll(".legend")) teams[l.textContent.trim()] = look(l);
  // Somebody with two marks has none that could be right.
  return { chat: Object.fromEntries(Object.entries(chat).map(([who, all]) => [who, [...all].join(" and ")])), teams };
});
