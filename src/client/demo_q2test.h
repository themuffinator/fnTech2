/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * October 1997 Quake II Technology Test (q2-test) protocol 25 demo stream
 * decoder. Translates pre-retail protocol 25 wire messages into standard
 * q2proto_svc_message_t structs with strict bounds validation.
 */

#pragma once

#include "shared/shared.h"
#include "shared/q2test_game.h"
#include "common/sizebuf.h"
#include "q2proto/q2proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct q2test_demo_ctx_s {
    bool    in_packetentities;
    byte    areabits_buf[32];
} q2test_demo_ctx_t;

void Q2TestDemo_Init(q2test_demo_ctx_t *ctx);

/*
 * Returns true if the packet starts with Q2Test svc_serverdata (7) carrying
 * protocol 25 (little-endian int32).
 */
bool Q2TestDemo_IsProtocol25Packet(const byte *data, size_t len);

/*
 * Decode the next Q2Test protocol 25 message from msg into out.
 * Returns:
 *   Q2P_ERR_SUCCESS       on a decoded message
 *   Q2P_ERR_NO_MORE_INPUT when msg->readcount == msg->cursize
 *   Q2P_ERR_BAD_DATA      on truncated, out-of-range, or malformed input
 */
q2proto_error_t Q2TestDemo_ReadMessage(q2test_demo_ctx_t *ctx, sizebuf_t *msg, q2proto_svc_message_t *out);

#ifdef __cplusplus
}
#endif
