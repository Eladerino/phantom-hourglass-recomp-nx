// A plain HTTPS GET, for the few things the PC program fetches when the player asks (the trophy icons). Windows only
// for now (WinHTTP, part of the system); elsewhere it reports that it can't.
#pragma once

#include <string>

namespace ntr {

// Whether http_get works on this system.
bool http_available();

// GETs `url` into `body`. Returns the HTTP status (200: fine), or 0 if it could not connect. `url` is never logged (it
// may carry the player's key).
int http_get(const std::string& url, std::string& body);

}  // namespace ntr
