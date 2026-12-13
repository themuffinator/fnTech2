/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
/*
 * Offline HTTP compatibility layer for UFO:AI 2.5 in fnTech2 (AGENTS.md Invariant 10:
 * optional legacy web/masterserver HTTP services fail honestly without contacting
 * defunct endpoints).
 */

#include "../ufoai_platform.h"
#include "http.h"
#include "../shared/shared.h"

namespace ufoai {

bool HTTP_Encode(const char* url, char* out, size_t outLength) {
    if (!out || outLength == 0) return false;
    if (!url) {
        out[0] = '\0';
        return true;
    }
    Q_strncpyz(out, url, outLength);
    return true;
}

bool HTTP_GetToFile(const char* /*url*/, FILE* /*file*/, const char* /*postfields*/) {
    return false;
}

bool HTTP_GetURL(const char* /*url*/, http_callback_t /*callback*/, void* /*userdata*/, const char* /*postfields*/) {
    return false;
}

bool HTTP_PutFile(const char* /*formName*/, const char* /*fileName*/, const char* /*url*/, const upparam_t* /*params*/) {
    return false;
}

size_t HTTP_Recv(void* /*ptr*/, size_t /*size*/, size_t /*nmemb*/, void* /*stream*/) {
    return 0;
}

size_t HTTP_Header(void* /*ptr*/, size_t /*size*/, size_t /*nmemb*/, void* /*stream*/) {
    return 0;
}

void HTTP_Cleanup(void) {}

bool HTTP_ExtractComponents(const char* url, char* server, size_t serverLength, char* path, size_t pathLength, int* port) {
    if (!url || !server || !path || serverLength == 0 || pathLength == 0) return false;
    const char* proto = "http://";
    const size_t protoLen = strlen(proto);
    if (Q_strncasecmp(proto, url, protoLen) != 0) return false;
    const char* host = url + protoLen;
    const char* slash = strchr(host, '/');
    const char* colon = strchr(host, ':');
    int p = 80;
    size_t hostLen = slash ? (size_t)(slash - host) : strlen(host);
    if (colon && (!slash || colon < slash)) {
        hostLen = (size_t)(colon - host);
        p = atoi(colon + 1);
    }
    if (hostLen >= serverLength) hostLen = serverLength - 1;
    memcpy(server, host, hostLen);
    server[hostLen] = '\0';
    Q_strncpyz(path, slash ? slash : "/", pathLength);
    if (port) *port = p;
    return true;
}

} // namespace ufoai
