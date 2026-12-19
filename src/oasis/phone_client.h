#pragma once
// Which Oasis client is the phone companion's helper (Melange.exe --phone): a native connection (the launch token and no
// Origin header, so no web page and no panel) whose hello said "client":"melange-phone". The name is no secret; what it is
// worth against whom is in docs/phone-protocol.md section 13.

namespace melange::oasis {
inline constexpr char kPhoneClient[] = "melange-phone";
// `client`: Call::client. Any thread.
bool IsPhoneHelper(int client);
}  // namespace melange::oasis
