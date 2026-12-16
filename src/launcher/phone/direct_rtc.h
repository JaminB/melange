#pragma once
// DirectPeer over libdatachannel. Only compiled with MELANGE_PHONE_DIRECT. Its ICE agent binds a UDP socket, so the
// helper makes one only where Melange's firewall rule is there (docs/phone-protocol.md section 8).
#include <string>

#include "launcher/phone/direct.h"

namespace melange::launcher::phone {
// stunServer "host:port", "" for none. bindAddress "" for every interface; tests give 127.0.0.1.
DirectFactory RtcDirect(std::string stunServer, std::string bindAddress);
void ShutdownRtc();   // once, after the last peer is gone
}  // namespace melange::launcher::phone
