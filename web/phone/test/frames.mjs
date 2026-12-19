// For the tests with the real helper: what a phone and the PC say to each other, read and written inside the page.
/** Keeps what the page decrypts, and lets the test put its own words in place of the app's next ping: what a changed
 *  app could send over that phone's link, with that phone's keys. */
export const tapChannel = () => {
  if (!crypto.subtle) return;   // about:blank
  const s = crypto.subtle, decrypt = s.decrypt.bind(s), encrypt = s.encrypt.bind(s);
  const ours = (a) => a?.additionalData?.length === 1 && a.additionalData[0] === 2;   // the secure channel's frames
  window.__say = [];
  s.decrypt = async (a, k, d) => {
    const plain = await decrypt(a, k, d);
    if (ours(a)) window.__frame(new TextDecoder().decode(plain));
    return plain;
  };
  s.encrypt = (a, k, d) => encrypt(a, k, ours(a) && window.__say.length && new TextDecoder().decode(d).startsWith('{"type":"ping"') ? new TextEncoder().encode(window.__say.shift()) : d);
};
