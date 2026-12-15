/*
Copyright (C) 2026 fnTech2 contributors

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

#include "bot_combat.hpp"
#include "bot_physics.hpp"

#include <algorithm>
#include <cmath>

namespace fntech2::bot::BotCombat {

namespace {

bool TraceWorldLine(const bot_world_bridge_t &bridge,
                    const Vec3 &a,
                    const Vec3 &b,
                    int32_t passEnt,
                    uint32_t mask,
                    float radius,
                    bot_trace_t &outTr) {
    if (!bridge.trace) {
        outTr = {};
        outTr.fraction = 1.0f;
        b.ToArray(outTr.endpos);
        outTr.entnum = -1;
        return false;
    }
    float sa[3], sb[3];
    a.ToArray(sa);
    b.ToArray(sb);
    float mins[3] = {-radius, -radius, -radius};
    float maxs[3] = {radius, radius, radius};
    outTr = bridge.trace(bridge.user_data, sa,
                         radius > 0.0f ? mins : nullptr,
                         radius > 0.0f ? maxs : nullptr,
                         sb, passEnt, mask);
    return outTr.fraction < 1.0f || outTr.startsolid || outTr.allsolid;
}

bool RayHitsEntityAabb(const Vec3 &origin, const Vec3 &dir, float maxDist,
                       const bot_entity_snapshot_t &ent, float pad, float &outT) {
    const Vec3 bMin = Vec3{ent.origin} + Vec3{ent.mins[0] - pad, ent.mins[1] - pad, ent.mins[2] - pad};
    const Vec3 bMax = Vec3{ent.origin} + Vec3{ent.maxs[0] + pad, ent.maxs[1] + pad, ent.maxs[2] + pad};

    float tmin = 0.0f;
    float tmax = maxDist;
    for (int a = 0; a < 3; ++a) {
        const float d = dir[a];
        if (std::fabs(d) < 1e-6f) {
            if (origin[a] < bMin[a] || origin[a] > bMax[a]) {
                return false;
            }
        } else {
            const float inv = 1.0f / d;
            float t1 = (bMin[a] - origin[a]) * inv;
            float t2 = (bMax[a] - origin[a]) * inv;
            if (t1 > t2) {
                std::swap(t1, t2);
            }
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) {
                return false;
            }
        }
    }
    outT = tmin;
    return tmax >= 0.0f && tmin <= maxDist;
}

/* Check if knocking a teammate from matePos along knockVel puts them into lava/slime or a lethal void */
bool WouldKnockbackThrowIntoVoidOrHazard(const bot_world_bridge_t &bridge,
                                         const Vec3 &matePos,
                                         const Vec3 &blastOrigin,
                                         float splashRadius,
                                         float splashDamage,
                                         float gravity,
                                         int32_t mateEnt) {
    const Vec3 away = matePos - blastOrigin;
    const float dist = away.Length();
    if (dist >= splashRadius) {
        return false;
    }
    const float frac = 1.0f - (dist / std::max(1.0f, splashRadius));
    const float knockSpeed = Clamp(splashDamage * frac * 4.2f, 120.0f, 520.0f);
    Vec3 dir = away.Normalized();
    if (dir.LengthSq() < 0.01f) {
        dir = {1.0f, 0.0f, 0.2f};
    }
    Vec3 launchVel = dir * knockSpeed;
    launchVel.z = std::max(launchVel.z + 120.0f, 140.0f);

    Vec3 landPos{};
    float impactVz = 0.0f;
    uint32_t landContents = 0u;
    const bool landed = SampleLandingFloor(bridge, matePos + Vec3{0.0f, 0.0f, 4.0f},
                                           launchVel, gravity, mateEnt,
                                           &landPos, &impactVz, &landContents);
    if (!landed) {
        return true; /* Knocked out into open void! */
    }
    if (landContents & BOT_MASK_HAZARD) {
        return true; /* Knocked into lava or slime! */
    }
    if ((matePos.z - landPos.z) > 220.0f) {
        return true; /* Knocked off a high ledge into a deep pit! */
    }
    return false;
}

float EffectiveHealth(const bot_entity_snapshot_t &snap) {
    const float hp = static_cast<float>(std::max(0, snap.health));
    const float ar = static_cast<float>(std::max(0, snap.armor_value));
    /* Standard Q2 armor absorbs roughly 0.5..0.8 of damage */
    return hp + ar * 0.65f;
}

} // namespace

ShotSafetyResult EvaluateShotSafety(const bot_world_bridge_t &bridge,
                                    const bot_entity_snapshot_t &botSnap,
                                    const WeaponSpec &weapon,
                                    const Vec3 &muzzleOrigin,
                                    const Vec3 &aimDir,
                                    int32_t targetEnt,
                                    const Vec3 &targetPos,
                                    const EntityFrameCache &entities,
                                    const bot_gamemode_info_t &mode,
                                    bool doorwaySuppressionAllowed) {
    ShotSafetyResult res{};
    res.safe = true;

    /* 1. Underwater discharge guard for electric / energy-discharge weapons */
    if (weapon.unsafeUnderwater && (botSnap.waterlevel >= 2 || botSnap.in_water)) {
        res.safe = false;
        res.reason = ShotRejectReason::UnderwaterDischarge;
        return res;
    }

    const Vec3 dir = aimDir.Normalized();
    if (dir.LengthSq() < 0.01f) {
        res.safe = false;
        res.reason = ShotRejectReason::BlockedByWall;
        return res;
    }

    const float targetDist = std::max(16.0f, Dist(muzzleOrigin, targetPos));
    const float traceMaxDist = weapon.isPiercing
                                   ? std::max(targetDist + 1024.0f, 2048.0f)
                                   : std::max(targetDist + 256.0f, 1200.0f);

    /* 2. Trace projectile path along actual view/muzzle axis (ballistic arc if gravity > 0) */
    Vec3 impactPos = muzzleOrigin + dir * traceMaxDist;
    int32_t hitEnt = -1;
    bool hitWorldOrEnt = false;

    if (weapon.projectileGravity > 1.0f && weapon.projectileSpeed > 1.0f) {
        const float grav = (mode.gravity > 1.0f) ? mode.gravity : weapon.projectileGravity;
        Vec3 cur = muzzleOrigin;
        Vec3 vel = dir * weapon.projectileSpeed;
        constexpr float stepDt = 0.06f;
        for (int s = 0; s < 24; ++s) {
            const Vec3 next = cur + vel * stepDt + Vec3{0.0f, 0.0f, -0.5f * grav * stepDt * stepDt};
            vel.z -= grav * stepDt;
            bot_trace_t tr{};
            if (TraceWorldLine(bridge, cur, next, botSnap.entnum, BOT_MASK_SHOT, weapon.projectileRadius, tr)) {
                impactPos = Vec3{tr.endpos};
                hitEnt = tr.entnum;
                hitWorldOrEnt = true;
                break;
            }
            cur = next;
            if (Dist(muzzleOrigin, cur) >= targetDist + 96.0f) {
                impactPos = cur;
                break;
            }
        }
    } else {
        const Vec3 endPt = muzzleOrigin + dir * traceMaxDist;
        bot_trace_t tr{};
        if (TraceWorldLine(bridge, muzzleOrigin, endPt, botSnap.entnum, BOT_MASK_SHOT, weapon.projectileRadius, tr)) {
            impactPos = Vec3{tr.endpos};
            hitEnt = tr.entnum;
            hitWorldOrEnt = true;
        }
    }
    res.predictedImpact = impactPos;

    const float impactDist = Dist(muzzleOrigin, impactPos);

    /* 3. Refuse useless wall impacts well short of target (except bounded doorway suppression) */
    if (hitWorldOrEnt && hitEnt != targetEnt && (hitEnt <= 0)) {
        const bool splashReachesTarget = weapon.isExplosive &&
                                         Dist(impactPos, targetPos) <= (weapon.splashRadius * 0.92f);
        if (!splashReachesTarget && impactDist + 48.0f < targetDist) {
            if (!doorwaySuppressionAllowed || impactDist < 72.0f) {
                res.safe = false;
                res.reason = ShotRejectReason::BlockedByWall;
                return res;
            }
        }
    }

    /* 4. Check teammates in line of fire AND behind target for piercing railgun */
    const bool friendlyFireOn = (mode.dmflags & BOT_DMFLAG_NO_FRIENDLY_FIRE) == 0;
    const float quadMul = botSnap.has_quad ? 4.0f : 1.0f;

    for (int32_t idx : entities.players) {
        const bot_entity_snapshot_t &mate = entities.all[static_cast<size_t>(idx)];
        if (!IsTeammate(botSnap, mate, mode) || mate.is_dead) {
            continue;
        }

        float hitT = 0.0f;
        const float rayCheckDist = weapon.isPiercing ? traceMaxDist : impactDist;
        if (RayHitsEntityAabb(muzzleOrigin, dir, rayCheckDist, mate, weapon.projectileRadius + 6.0f, hitT)) {
            if (hitT < targetDist - 12.0f) {
                /* Teammate directly in front of muzzle */
                if (friendlyFireOn || weapon.isExplosive) {
                    res.safe = false;
                    res.reason = ShotRejectReason::TeammateInLineOfFire;
                    return res;
                }
            } else if (weapon.isPiercing && hitT >= targetDist - 12.0f) {
                /* Piercing railgun beam continues THROUGH target into teammate behind! */
                /* Confirm no solid wall separates target and teammate */
                bot_trace_t behindTr{};
                const Vec3 mateCenter = Vec3{mate.origin} + Vec3{0.0f, 0.0f, 8.0f};
                if (!TraceWorldLine(bridge, targetPos, mateCenter, targetEnt, BOT_MASK_SOLID, 0.0f, behindTr)) {
                    res.safe = false;
                    res.reason = ShotRejectReason::RailgunTeammateBehindTarget;
                    return res;
                }
            }
        }

        /* Explosive blast check on teammates */
        if (weapon.isExplosive && weapon.splashRadius > 0.0f) {
            const Vec3 mateCenter = Vec3{mate.origin} + Vec3{0.0f, 0.0f, 8.0f};
            const float mateDist = Dist(impactPos, mateCenter);
            if (mateDist < weapon.splashRadius) {
                /* Check if solid cover shields the teammate */
                bot_trace_t shieldTr{};
                const bool shielded = TraceWorldLine(bridge, impactPos, mateCenter, botSnap.entnum,
                                                     BOT_MASK_SOLID, 0.0f, shieldTr);
                if (!shielded) {
                    if (friendlyFireOn) {
                        res.safe = false;
                        res.reason = ShotRejectReason::TeammateSplashFriendlyFire;
                        return res;
                    }
                    /* EVEN with friendly fire OFF, reject if blast knockback throws teammate into void/lava! */
                    if (WouldKnockbackThrowIntoVoidOrHazard(
                            bridge, Vec3{mate.origin}, impactPos, weapon.splashRadius,
                            weapon.directDamage * quadMul, mode.gravity > 1.0f ? mode.gravity : kDefaultGravity,
                            mate.entnum)) {
                        res.safe = false;
                        res.reason = ShotRejectReason::TeammateVoidKnockback;
                        return res;
                    }
                }
            }
        }
    }

    /* 5. Self-splash safety: honor solid cover blocking splash + scale for Quad */
    if (weapon.isExplosive && weapon.splashRadius > 0.0f && !botSnap.has_protection) {
        const Vec3 botCenter = Vec3{botSnap.origin} + Vec3{0.0f, 0.0f, 8.0f};
        const float selfDist = Dist(impactPos, botCenter);
        if (selfDist < weapon.splashRadius) {
            /* Solid cover between impact point and bot blocks self-splash! */
            bot_trace_t coverTr{};
            const bool coverBlocked = TraceWorldLine(bridge, impactPos, botCenter, botSnap.entnum,
                                                     BOT_MASK_SOLID, 0.0f, coverTr) &&
                                      !coverTr.startsolid && !coverTr.allsolid &&
                                      coverTr.fraction < 0.92f;
            if (!coverBlocked) {
                const float falloff = Clamp(1.0f - (selfDist / weapon.splashRadius), 0.0f, 1.0f);
                const float selfDmg = weapon.selfSplashDamage * falloff * quadMul;
                res.estimatedSelfDamage = selfDmg;
                const float effHp = EffectiveHealth(botSnap);
                /* Reject suicidal or crippling self-splash */
                if (selfDmg >= effHp * 0.65f || (botSnap.has_quad && selfDmg >= 55.0f)) {
                    res.safe = false;
                    res.reason = ShotRejectReason::SelfSplashLethal;
                    return res;
                }
            }
        }
    }

    return res;
}

ProjectileThreat ScanProjectileThreats(const bot_world_bridge_t &bridge,
                                       const bot_entity_snapshot_t &botSnap,
                                       const EntityFrameCache &entities) {
    ProjectileThreat best{};
    const Vec3 botPos{botSnap.origin};
    const Vec3 botCenter = botPos + Vec3{0.0f, 0.0f, 12.0f};

    for (int32_t idx : entities.projectiles) {
        const bot_entity_snapshot_t &proj = entities.all[static_cast<size_t>(idx)];
        if (!proj.inuse) {
            continue;
        }
        const bool isOwn = (proj.owner_num == botSnap.entnum);
        const bool isExplosive = (proj.categories & BOT_ENTCAT_EXPLOSIVE) != 0;
        if (isOwn && !isExplosive) {
            continue;
        }

        const Vec3 pPos{proj.origin};
        const Vec3 pVel{proj.velocity};
        const float dist = Dist(pPos, botCenter);
        const float maxScan = isExplosive ? 520.0f : 360.0f;
        if (dist > maxScan) {
            continue;
        }

        const float speed = pVel.Length();
        Vec3 dodge{};
        float urgency = 0.0f;

        if (speed < 40.0f) {
            /* Resting explosive (grenade / prox mine): dodge straight away if within blast radius */
            if (!isExplosive || dist > 200.0f) {
                continue;
            }
            /* Verify no solid wall intercepts blast */
            bot_trace_t tr{};
            if (TraceWorldLine(bridge, pPos, botCenter, botSnap.entnum, BOT_MASK_SOLID, 0.0f, tr) &&
                tr.fraction < 0.94f) {
                continue;
            }
            dodge = (botCenter - pPos).Normalized2D();
            urgency = Clamp(1.5f * (1.0f - dist / 210.0f), 0.25f, 1.5f);
        } else {
            /* Moving projectile: compute closest point of approach (CPA) */
            const Vec3 toBot = botCenter - pPos;
            const Vec3 vDir = pVel / speed;
            const float projAlong = toBot.Dot(vDir);
            if (isOwn && projAlong <= 0.0f) {
                continue; /* Never dodge own fresh rockets/grenades flying away */
            }
            if (projAlong < -24.0f) {
                continue; /* Moving away */
            }
            const float tCpa = Clamp(projAlong / speed, 0.0f, 0.85f);
            const Vec3 cpa = pPos + pVel * tCpa;
            const float missDist = Dist(cpa, botCenter);
            const float dangerRadius = isExplosive ? 135.0f : 64.0f;
            if (missDist > dangerRadius) {
                continue;
            }

            /* Check if a solid wall intercepts the projectile before it reaches CPA */
            bot_trace_t tr{};
            if (TraceWorldLine(bridge, pPos, cpa, proj.entnum, BOT_MASK_SOLID, 2.0f, tr) &&
                tr.fraction < 0.92f) {
                /* If explosive hits wall right next to bot, still dangerous! */
                if (!isExplosive || Dist(Vec3{tr.endpos}, botCenter) > 140.0f) {
                    continue;
                }
            }

            /* Dodge perpendicular to projectile velocity + slightly away */
            Vec3 perp{-vDir.y, vDir.x, 0.0f};
            if (perp.Length2DSq() < 1e-4f) {
                perp = {1.0f, 0.0f, 0.0f};
            } else {
                perp = perp.Normalized2D();
            }
            if (perp.Dot(botCenter - cpa) < 0.0f) {
                perp = -perp;
            }
            dodge = (perp * 0.85f + (botCenter - pPos).Normalized2D() * 0.35f).Normalized2D();
            urgency = Clamp((1.0f - missDist / dangerRadius) * (1.0f - tCpa * 0.7f) * (isExplosive ? 1.4f : 1.0f),
                            0.2f, 1.8f);
        }

        if (urgency > best.urgency) {
            best.active = true;
            best.dodgeDir = dodge;
            best.urgency = urgency;
            best.threatEnt = proj.entnum;
        }
    }

    return best;
}

WeaponChoice SelectBestWeapon(const bot_entity_snapshot_t &botSnap,
                              WeaponKind currentWeapon,
                              float targetDist,
                              float targetHealth,
                              bool targetAirborne,
                              int32_t enemyClusterCount,
                              const BotTraits &traits,
                              const WeaponCatalog &catalog,
                              const bot_gamemode_info_t &mode) {
    WeaponChoice best{};
    best.weapon = WeaponKind::Blaster;
    best.cadence = catalog.Spec(WeaponKind::Blaster).cadence;
    best.score = -1e9f;

    const bool infiniteAmmo = (mode.dmflags & BOT_DMFLAG_INFINITE_AMMO) != 0;
    const bool underwater = (botSnap.waterlevel >= 2 || botSnap.in_water);
    const float selfEffHp = EffectiveHealth(botSnap);

    for (size_t i = 1; i < kWeaponCount; ++i) {
        const WeaponKind wk = static_cast<WeaponKind>(i);
        if (!catalog.HasWeaponAndAmmo(botSnap, wk, mode.is_rerelease, infiniteAmmo)) {
            continue;
        }

        const WeaponSpec &spec = catalog.Spec(wk);

        /* Underwater electric discharge guard */
        if (underwater && spec.unsafeUnderwater) {
            continue;
        }

        float score = spec.basePower * traits.weaponBias[i];

        /* 1. Range fit curve */
        if (targetDist < spec.idealMinRange) {
            const float deficit = (spec.idealMinRange - targetDist) / std::max(60.0f, spec.idealMinRange);
            score *= Clamp(1.0f - deficit * 0.75f, 0.15f, 1.0f);
        } else if (targetDist > spec.idealMaxRange) {
            const float excess = (targetDist - spec.idealMaxRange) / std::max(180.0f, spec.idealMaxRange);
            score *= Clamp(1.0f - excess * 0.80f, 0.10f, 1.0f);
        } else {
            score *= 1.15f;
        }

        /* 2. Low-HP hitscan finisher bonus (reliable instant kill vs dodging slow projectile) */
        if (targetHealth > 0.0f && targetHealth <= 38.0f && spec.isHitscan) {
            score *= 1.38f;
        }

        /* 3. Airborne target: prefer hitscan / fast bolts over floor-splash explosives */
        if (targetAirborne) {
            if (spec.isHitscan) {
                score *= 1.28f;
            } else if (spec.isExplosive && spec.projectileGravity > 0.0f) {
                score *= 0.40f;
            } else if (spec.isExplosive) {
                score *= 0.65f;
            }
        }

        /* 4. Multi-enemy cluster bonus for splash weapons */
        if (enemyClusterCount >= 2 && spec.isExplosive) {
            score *= 1.0f + 0.30f * static_cast<float>(std::min(enemyClusterCount - 1, 3));
        }

        /* 5. Self-low-HP close-range splash safety penalty */
        if (spec.isExplosive && targetDist < spec.splashRadius * 1.15f && !botSnap.has_protection) {
            const float quadMul = botSnap.has_quad ? 3.5f : 1.0f;
            if (selfEffHp < spec.selfSplashDamage * quadMul * 1.4f || targetDist < 96.0f) {
                score *= 0.12f;
            } else {
                score *= 0.55f;
            }
        }

        /* 6. Switch hysteresis to prevent thrashing between similarly-scored weapons */
        if (wk == currentWeapon) {
            score *= 1.18f;
        }

        if (score > best.score) {
            best.score = score;
            best.weapon = wk;
            best.cadence = spec.cadence;
        }
    }

    return best;
}

float ComputeCombatAdvantage(const bot_entity_snapshot_t &botSnap,
                             const EnemyMemorySlot &enemy,
                             WeaponKind activeWeapon,
                             const WeaponCatalog &catalog) {
    const float myEff = EffectiveHealth(botSnap);
    const float enEff = std::max(25.0f, enemy.lastHealth);
    float adv = Clamp((myEff - enEff) / 140.0f, -0.75f, 0.75f);

    if (botSnap.has_quad) {
        adv += 0.45f;
    }
    if (botSnap.has_protection) {
        adv += 0.60f;
    }
    if (enemy.hasQuad) {
        adv -= 0.50f;
    }
    const float wPower = catalog.Spec(activeWeapon).basePower;
    adv += Clamp((wPower - 0.85f) * 0.35f, -0.25f, 0.30f);

    return Clamp(adv, -1.0f, 1.0f);
}

} // namespace fntech2::bot::BotCombat
