// Sending a link with a few words: the phone's own share sheet, or the clipboard where there is none. Call it straight from a
// tap: the share sheet opens for nothing else. The words end where the link goes on;
// `link` "" is for words alone.
export async function share(text: string, link: string): Promise<"sent" | "copied" | "closed" | "failed"> {
  if (typeof navigator.share === "function") {
    try {
      await navigator.share(link ? { text, url: link } : { text });
      return "sent";
    } catch (e) {
      if ((e as Error)?.name === "AbortError") return "closed";
    }
  }
  try {
    await navigator.clipboard.writeText(link ? `${text} ${link}` : text);
    return "copied";
  } catch {
    return "failed";
  }
}
