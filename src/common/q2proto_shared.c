/*
Copyright (C) 2024 Frank Richter

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include <errno.h>
#include <limits.h>

#include "shared/shared.h"
#include "common/msg.h"
#include "common/q2proto_shared.h"

static const q2proto_packed_entity_state_t nullServerEntityState;

bool Q2PROTO_MakeEntityDelta(q2proto_servercontext_t *context, q2proto_entity_state_delta_t *delta, const q2proto_packed_entity_state_t *from, const q2proto_packed_entity_state_t *to, msgEsFlags_t flags)
{
    if (!from)
        from = &nullServerEntityState;

    bool has_beam_old_origin_fix = context->features.has_beam_old_origin_fix;
    bool write_old_origin =
        ((flags & MSG_ES_NEWENTITY) && !VectorCompare(to->old_origin, from->origin))
        || ((to->renderfx & RF_FRAMELERP) && !VectorCompare(to->old_origin, from->origin))
        || ((to->renderfx & RF_BEAM) && (!has_beam_old_origin_fix || !VectorCompare(to->old_origin, from->old_origin)));
    q2proto_server_make_entity_state_delta(context, from, to, !(flags & MSG_ES_FIRSTPERSON) && write_old_origin, delta);
    if (flags & MSG_ES_FIRSTPERSON)
    {
        memcpy(&delta->origin.write.current, &delta->origin.write.prev, sizeof(delta->origin.write.current));
        delta->angle.delta_bits = 0;
    }
    return (delta->delta_bits != 0) || (memcmp(&delta->origin.write.current, &delta->origin.write.prev, sizeof(delta->origin.write.current)) != 0) || (delta->angle.delta_bits != 0);
}

q2proto_error_t Q2PROTO_ParseChallenge(const char *challenge_args,
                                       const q2proto_protocol_t *accepted_protocols,
                                       size_t num_accepted_protocols,
                                       q2proto_challenge_t *out_challenge)
{
    if (!challenge_args || !out_challenge)
        return Q2P_ERR_BAD_DATA;

    q2proto_error_t err = q2proto_parse_challenge(challenge_args, accepted_protocols,
                                                  num_accepted_protocols, out_challenge);
    if (err == Q2P_ERR_SUCCESS)
        return err;

    /* Upstream q2proto_parse_challenge() has two edge cases on classic/Windows servers:
     * 1. It sets server_protocol = Q2P_PROTOCOL_INVALID (returning Q2P_ERR_NO_ACCEPTABLE_PROTOCOL)
     *    when a classic retail Quake II server omits "p=" from its challenge response.
     * 2. It uses strtol() (32-bit signed long on Windows), returning Q2P_ERR_BAD_DATA for
     *    unsigned 32-bit challenge values in (INT32_MAX, UINT32_MAX]. */
    if (err != Q2P_ERR_NO_ACCEPTABLE_PROTOCOL && err != Q2P_ERR_BAD_DATA)
        return err;

    const char *p = challenge_args;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return err;

    errno = 0;
    char *endptr = NULL;
    long long chal = strtoll(p, &endptr, 10);
    if (errno != 0 || endptr == p || (*endptr && *endptr != ' ' && *endptr != '\t'))
        return err;
    if (chal < (long long)INT32_MIN || chal > (long long)UINT32_MAX)
        return err;

    /* Check whether an explicit "p=" token is present in the remaining arguments. */
    bool has_proto_arg = false;
    const char *rest = endptr;
    while (*rest) {
        while (*rest == ' ' || *rest == '\t')
            rest++;
        if (!*rest)
            break;
        if (rest[0] == 'p' && rest[1] == '=') {
            has_proto_arg = true;
            break;
        }
        while (*rest && *rest != ' ' && *rest != '\t')
            rest++;
    }

    if (has_proto_arg) {
        if (err != Q2P_ERR_BAD_DATA)
            return err;
        /* Re-run upstream protocol negotiation with an in-range dummy challenge prefix. */
        char rewritten[256];
        if (Q_snprintf(rewritten, sizeof(rewritten), "0%s", endptr) >= sizeof(rewritten))
            return err;
        err = q2proto_parse_challenge(rewritten, accepted_protocols,
                                      num_accepted_protocols, out_challenge);
        if (err == Q2P_ERR_SUCCESS)
            out_challenge->challenge = (int32_t)(uint32_t)chal;
        return err;
    }

    bool accepts_vanilla = false;
    for (size_t i = 0; i < num_accepted_protocols; i++) {
        if (accepted_protocols[i] == Q2P_PROTOCOL_VANILLA) {
            accepts_vanilla = true;
            break;
        }
    }
    if (!accepts_vanilla)
        return Q2P_ERR_NO_ACCEPTABLE_PROTOCOL;

    out_challenge->challenge = (int32_t)(uint32_t)chal;
    out_challenge->server_protocol = Q2P_PROTOCOL_VANILLA;
    return Q2P_ERR_SUCCESS;
}
