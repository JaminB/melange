// Sending a link with a few words: the phone's own share sheet, or the clipboard where there is none. Call it straight from a
// tap: the share sheet opens for nothing else. The words end where the link goes on.
export async function share(text: string, link: string): Promise<"sent" | "copied" | "closed" | "failed"> {
  if (typeof navigator.share === "function") {
    try {
      await navigator.share({ text, url: link });
      return "sent";
    } catch (e) {
      if ((e as Error)?.name === "AbortError") return "closed";
    }
  }
  try {
    await navigator.clipboard.writeText(`${text} ${link}`);
    return "copied";
  } catch {
    return "failed";
  }
}
