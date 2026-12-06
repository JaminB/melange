// netfeed keys (Melange 0.18.0), included by netfeed_selftest.cpp: finding a pasted key in clipboard text, the hint, the SEC
// contact's shape, and that the ini keys wum.net stores keys under are secret (masked, DPAPI).
void TestKeys() {
    namespace nk = netfeed::keys;
    const netfeed::Source* fred = netfeed::FindSource("fred-api");
    Expect(fred && fred->keyParam && fred->keyPattern, "fred-api has a key slot and a key pattern");
    if (!fred) return;
    const std::string good = "0123456789abcdefghijklmnopqrstuv";  // 32 lower-case alphanumerics
    ExpectEq(good.size(), size_t(32), "the dummy key is 32 characters");
    ExpectEq(nk::FindKey(good, fred->keyPattern), good, "a bare key is found");
    ExpectEq(nk::FindKey("  \r\n" + good + "\r\n", fred->keyPattern), good, "whitespace around a key is ignored");
    ExpectEq(nk::FindKey("api_key=" + good + "&file_type=json", fred->keyPattern), good, "a key inside a URL query is found");
    ExpectEq(nk::FindKey("\"" + good + "\"", fred->keyPattern), good, "quotes around a key are ignored");
    ExpectEq(nk::FindKey("not it, 12345 then " + good + " and " + good.substr(0, 31) + "z", fred->keyPattern), good, "the first match wins");
    // no match: the clipboard must be refused
    ExpectEq(nk::FindKey("", fred->keyPattern), std::string(), "an empty clipboard has no key");
    ExpectEq(nk::FindKey("hello world", fred->keyPattern), std::string(), "plain text has no key");
    ExpectEq(nk::FindKey(good.substr(0, 31), fred->keyPattern), std::string(), "31 characters is not a key");
    ExpectEq(nk::FindKey(good + "a", fred->keyPattern), std::string(), "33 characters is not a key (a longer run is not cut)");
    ExpectEq(nk::FindKey("0123456789ABCDEFGHIJKLMNOPQRSTUV", fred->keyPattern), std::string(), "upper case is not a FRED key");
    ExpectEq(nk::FindKey(good, ""), std::string(), "no pattern finds nothing");
    ExpectEq(nk::FindKey(good, "^[0-9"), std::string(), "a broken pattern finds nothing");
    ExpectEq(nk::FindKey(std::string(100000, 'x') + " " + good, fred->keyPattern), std::string(), "text is cut at the cap, the key behind it is not read");
    const netfeed::Source* td = netfeed::FindSource("twelvedata");
    if (td) {
        const std::string hex = "0123456789abcdef0123456789abcdef";
        ExpectEq(nk::FindKey("key: " + hex, td->keyPattern), hex, "a Twelve Data key is 32 hex characters");
        ExpectEq(nk::FindKey(good, td->keyPattern), std::string(), "g-z are not hex");
    }
    // the hint
    ExpectEq(nk::Hint(good), std::string("\xE2\x80\xA6") + "stuv", "the hint is an ellipsis and the last four characters");
    ExpectEq(nk::Hint("short"), std::string("\xE2\x80\xA6"), "a short key shows nothing of itself");
    Expect(nk::Hint(good).find(good.substr(0, 8)) == std::string::npos, "the hint holds no more than four characters of the key");
    // the SEC contact
    Expect(nk::ValidContact("Fred Example"), "a name is a contact");
    Expect(nk::ValidContact("fred@example.com"), "an email is a contact");
    Expect(!nk::ValidContact(""), "an empty contact is refused");
    Expect(!nk::ValidContact("ab"), "two characters are refused");
    Expect(!nk::ValidContact("   "), "blanks are refused");
    Expect(!nk::ValidContact(std::string(121, 'a')), "121 characters are refused");
    Expect(!nk::ValidContact("a\r\nX-Evil: 1"), "a line break (header injection) is refused");
    Expect(!nk::ValidContact("caf\xC3\xA9 owner"), "non-ASCII is refused (it goes into a header)");
    Expect(nk::ValidContact(std::string(120, 'a')), "120 characters are accepted");
    Expect(netfeed::rx::Match(nk::kContactRegex, "fred@example.com") && !netfeed::rx::Match(nk::kContactRegex, "a\nbcd"),
           "the modal's regex agrees on the same cases");
    // masking and storage: what pasteKey stores and what setContact stores
    for (const char* id : {"fred-api", "twelvedata", "bls"}) Expect(secrets::IsSecret("NetKeys", id), std::string("[NetKeys] ") + id + " is a secret key");
    Expect(secrets::IsSecret("NetFeeds", "SecContact"), "[NetFeeds] SecContact is a secret key");
    Expect(!secrets::IsSecret("NetFeeds", "Enabled"), "[NetFeeds] Enabled is not");
    std::string stored, plain;
    Expect(secrets::Protect(good, &stored), "Protect works");
    Expect(stored.rfind("dpapi:", 0) == 0 && stored.find(good) == std::string::npos, "the stored value is dpapi:... and not the key");
    Expect(secrets::Unprotect(stored, &plain) && plain == good, "it decrypts to the key");
    Expect(secrets::Redact("saved " + stored + " ok").find("dpapi:") == std::string::npos, "log redaction hides the stored value");
}
