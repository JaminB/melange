#pragma once
// DirectPeer over libdatachannel. Only compiled with MELANGE_PHONE_DIRECT: its ICE agent binds a UDP socket, which is
// why release builds leave it out (docs/phone-protocol.md section 8).
#include <string>

#include "launcher/phone/direct.h"

namespace melange::launcher::phone {
// stunServer "host:port", "" for none. bindAddress "" for every interface; tests give 127.0.0.1.
DirectFactory RtcDirect(std::string stunServer, std::string bindAddress);
void ShutdownRtc();   // once, after the last peer is gone
}  // namespace melange::launcher::phone
