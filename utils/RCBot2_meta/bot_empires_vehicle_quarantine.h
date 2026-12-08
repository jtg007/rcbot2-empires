#ifndef BOT_EMPIRES_VEHICLE_QUARANTINE_H
#define BOT_EMPIRES_VEHICLE_QUARANTINE_H

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace EmpiresVehicleQuarantine
{

inline constexpr std::size_t kMaxQuarantinedVehicles = 24;
inline constexpr float kQuarantineTTLSeconds = 180.0f;
inline constexpr float kQuarantineInvalidateMoveDist = 200.0f;
inline constexpr float kQuarantinePenaltyRadius = 450.0f;
inline constexpr float kQuarantineCoreMargin = 140.0f;
inline constexpr float kQuarantineCorePenaltyFactor = 85.0f;
inline constexpr float kQuarantineNarrowCorePenaltyFactor = 115.0f;
inline constexpr float kQuarantineHaloPenaltyFactor = 48.0f;

inline constexpr float kEncounterLatchSeconds = 3.5f;
inline constexpr float kEncounterYieldReverseSeconds = 2.6f;
inline constexpr float kEncounterYieldHoldSeconds = 0.9f;
inline constexpr float kEncounterWinnerMaxWaitSeconds = 4.5f;

inline float Dist2DXY(float ax, float ay, float bx, float by)
{
    const float dx = ax - bx;
    const float dy = ay - by;
    return std::sqrt(dx * dx + dy * dy);
}

inline float PointToAabbDist2D(float px, float py,
                               float minX, float minY,
                               float maxX, float maxY)
{
    const float loX = (std::min)(minX, maxX);
    const float hiX = (std::max)(minX, maxX);
    const float loY = (std::min)(minY, maxY);
    const float hiY = (std::max)(minY, maxY);
    const float clampedX = (std::max)(loX, (std::min)(px, hiX));
    const float clampedY = (std::max)(loY, (std::min)(py, hiY));
    return Dist2DXY(px, py, clampedX, clampedY);
}

inline float PointToSegmentDist2D(float px, float py,
                                  float ax, float ay,
                                  float bx, float by)
{
    const float abx = bx - ax;
    const float aby = by - ay;
    const float abLenSq = abx * abx + aby * aby;
    if (abLenSq <= 1e-6f)
        return Dist2DXY(px, py, ax, ay);
    float t = ((px - ax) * abx + (py - ay) * aby) / abLenSq;
    t = (std::max)(0.0f, (std::min)(1.0f, t));
    const float cx = ax + t * abx;
    const float cy = ay + t * aby;
    return Dist2DXY(px, py, cx, cy);
}

struct QuarantineEntry
{
    bool active = false;
    int entIndex = -1;
    int serial = 0;
    int team = -1;
    int lastDriverUserId = -1;
    int abandonCount = 0;
    bool inFactoryBay = false;
    float wedgedX = 0.0f;
    float wedgedY = 0.0f;
    float wedgedZ = 0.0f;
    float halfWidth = 100.0f;
    float registeredAt = 0.0f;
    float quarantineUntil = 0.0f;
};

inline bool IsEntryExpired(const QuarantineEntry& e, float now)
{
    if (!e.active)
        return true;
    if (now >= e.quarantineUntil)
        return true;
    if (e.quarantineUntil > now + kQuarantineTTLSeconds + 10.0f)
        return true;
    return false;
}

struct QuarantinedVehicleRegistry
{
    QuarantineEntry entries[kMaxQuarantinedVehicles] = {};

    void Clear()
    {
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
            entries[i] = QuarantineEntry{};
    }

    void PruneExpired(float now)
    {
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            if (entries[i].active && IsEntryExpired(entries[i], now))
                entries[i] = QuarantineEntry{};
        }
    }

    bool RecordGiveUp(int entIndex, int serial, int team, int driverUserId,
                      float x, float y, float z, float halfWidth,
                      bool inFactoryBay, float now)
    {
        if (entIndex < 0)
            return false;

        PruneExpired(now);

        const float validHalfWidth = (halfWidth > 1.0f) ? halfWidth : 100.0f;

        // Update existing active slot for the same entity index.
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            QuarantineEntry& e = entries[i];
            if (!e.active || e.entIndex != entIndex)
                continue;

            if (e.serial == serial)
            {
                // Preserve and increment abandonCount; never reset to 1.
                e.abandonCount = (e.abandonCount > 0) ? (e.abandonCount + 1) : 2;
            }
            else
            {
                // Entity slot was recycled for a new vehicle serial.
                e.serial = serial;
                e.abandonCount = 1;
            }
            e.team = team;
            e.lastDriverUserId = driverUserId;
            e.inFactoryBay = inFactoryBay;
            e.wedgedX = x;
            e.wedgedY = y;
            e.wedgedZ = z;
            e.halfWidth = validHalfWidth;
            e.registeredAt = now;
            e.quarantineUntil = now + kQuarantineTTLSeconds;
            return true;
        }

        // Choose first free slot, or evict the oldest active slot if full.
        std::size_t target = kMaxQuarantinedVehicles;
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            if (!entries[i].active)
            {
                target = i;
                break;
            }
        }
        if (target == kMaxQuarantinedVehicles)
        {
            target = 0;
            for (std::size_t i = 1; i < kMaxQuarantinedVehicles; ++i)
            {
                if (entries[i].registeredAt < entries[target].registeredAt ||
                    (entries[i].registeredAt == entries[target].registeredAt &&
                     entries[i].quarantineUntil < entries[target].quarantineUntil))
                {
                    target = i;
                }
            }
        }

        QuarantineEntry& slot = entries[target];
        slot = QuarantineEntry{};
        slot.active = true;
        slot.entIndex = entIndex;
        slot.serial = serial;
        slot.team = team;
        slot.lastDriverUserId = driverUserId;
        slot.abandonCount = 1;
        slot.inFactoryBay = inFactoryBay;
        slot.wedgedX = x;
        slot.wedgedY = y;
        slot.wedgedZ = z;
        slot.halfWidth = validHalfWidth;
        slot.registeredAt = now;
        slot.quarantineUntil = now + kQuarantineTTLSeconds;
        return true;
    }

    bool Invalidate(int entIndex)
    {
        bool removed = false;
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            if (entries[i].active && entries[i].entIndex == entIndex)
            {
                entries[i] = QuarantineEntry{};
                removed = true;
            }
        }
        return removed;
    }

    bool ObserveLiveVehicle(int entIndex, int serial, bool alive,
                            float curX, float curY, float now)
    {
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            QuarantineEntry& e = entries[i];
            if (!e.active || e.entIndex != entIndex)
                continue;

            const bool expired = IsEntryExpired(e, now);
            const bool moved =
                Dist2DXY(curX, curY, e.wedgedX, e.wedgedY) > kQuarantineInvalidateMoveDist;
            if (!alive || serial != e.serial || expired || moved)
            {
                e = QuarantineEntry{};
                return true;
            }
            return false;
        }
        return false;
    }

    bool IsQuarantinedForAdoption(int entIndex, int serial, int candidateUserId,
                                  bool candidateClearingOwnFactoryBay,
                                  float now) const
    {
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            const QuarantineEntry& e = entries[i];
            if (!e.active || e.entIndex != entIndex || e.serial != serial)
                continue;
            if (IsEntryExpired(e, now))
                return false;

            const bool allowFactoryBayClearOnce =
                e.inFactoryBay &&
                candidateClearingOwnFactoryBay &&
                (e.abandonCount == 1) &&
                (candidateUserId != e.lastDriverUserId);
            return !allowFactoryBayClearOnce;
        }
        return false;
    }

    float ComputeAreaHotPenalty(float areaCenterX, float areaCenterY,
                                float areaMinX, float areaMinY,
                                float areaMaxX, float areaMaxY,
                                bool areaIsNarrow, int excludeEntIndex,
                                float now) const
    {
        float totalPenalty = 0.0f;
        const bool validAabb = (areaMaxX >= areaMinX) && (areaMaxY >= areaMinY);

        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            const QuarantineEntry& e = entries[i];
            if (IsEntryExpired(e, now))
                continue;
            if (e.inFactoryBay || e.entIndex == excludeEntIndex)
                continue;

            const float d = validAabb
                ? PointToAabbDist2D(e.wedgedX, e.wedgedY,
                                    areaMinX, areaMinY, areaMaxX, areaMaxY)
                : Dist2DXY(e.wedgedX, e.wedgedY, areaCenterX, areaCenterY);
            if (d > kQuarantinePenaltyRadius)
                continue;

            const float coreRadius = e.halfWidth + kQuarantineCoreMargin;
            if (d <= coreRadius)
            {
                totalPenalty += areaIsNarrow
                    ? kQuarantineNarrowCorePenaltyFactor
                    : kQuarantineCorePenaltyFactor;
            }
            else
            {
                const float span = kQuarantinePenaltyRadius - coreRadius;
                if (span > 1e-3f)
                {
                    const float t = (std::max)(0.0f, (std::min)(1.0f, (d - coreRadius) / span));
                    const float haloStart = 75.0f;
                    totalPenalty += haloStart - t * (haloStart - kQuarantineHaloPenaltyFactor);
                }
                else
                {
                    totalPenalty += kQuarantineHaloPenaltyFactor;
                }
            }
        }
        return totalPenalty;
    }

    bool IsPointInQuarantineZone(float x, float y, float radiusPad,
                                 int excludeEntIndex, float now) const
    {
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            const QuarantineEntry& e = entries[i];
            if (IsEntryExpired(e, now))
                continue;
            if (e.inFactoryBay || e.entIndex == excludeEntIndex)
                continue;

            const float radius = (std::max)(0.0f, e.halfWidth + kQuarantineCoreMargin + radiusPad);
            if (Dist2DXY(x, y, e.wedgedX, e.wedgedY) <= radius)
                return true;
        }
        return false;
    }

    bool RouteTouchesQuarantine(const float* ptsX, const float* ptsY,
                                std::size_t count, int excludeEntIndex,
                                float now) const
    {
        if (!ptsX || !ptsY || count == 0)
            return false;

        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            const QuarantineEntry& e = entries[i];
            if (IsEntryExpired(e, now))
                continue;
            if (e.inFactoryBay || e.entIndex == excludeEntIndex)
                continue;

            const float coreRadius = e.halfWidth + kQuarantineCoreMargin;
            if (count == 1)
            {
                if (Dist2DXY(ptsX[0], ptsY[0], e.wedgedX, e.wedgedY) <= coreRadius)
                    return true;
                continue;
            }

            for (std::size_t s = 0; s + 1 < count; ++s)
            {
                if (PointToSegmentDist2D(e.wedgedX, e.wedgedY,
                                         ptsX[s], ptsY[s],
                                         ptsX[s + 1], ptsY[s + 1]) <= coreRadius)
                {
                    return true;
                }
            }
        }
        return false;
    }

    std::size_t ActiveCount(float now) const
    {
        std::size_t count = 0;
        for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
        {
            if (!IsEntryExpired(entries[i], now))
                ++count;
        }
        return count;
    }

    const QuarantineEntry* Entries() const
    {
        return entries;
    }
};

// -----------------------------------------------------------------------------
// Strict Asymmetric Total Order & Encounter Yield Contract
// -----------------------------------------------------------------------------

inline int ChassisWeightTier(int chassis)
{
    switch (chassis)
    {
    case 5:
    case 13:
        return 4; // Heavy
    case 3:
    case 4:
    case 11:
    case 12:
        return 3; // Medium / Arty
    case 1:
    case 9:
        return 2; // APC
    case 2:
    case 10:
        return 1; // Light / AFV
    default:
        return 0; // Jeep / other
    }
}

struct EncounterParticipant
{
    int vehicleIndex = -1;
    bool hasDriver = false;
    bool isHumanDriver = false;
    bool isCommanderCV = false;
    bool exitingFactoryOrGateThroat = false;
    int chassis = 0;
    bool hasCombatAssignment = false;
};

// Strict lexicographical total order on distinct vehicles:
// 1. Human driver > Bot driver
// 2. Commander CV > non-CV
// 3. Exiting factory bay or gate throat > normal transit
// 4. Higher ChassisWeightTier wins
// 5. Combat assignment > retreat/roam
// 6. Smaller vehicleIndex wins
inline bool HasRightOfWay(const EncounterParticipant& a, const EncounterParticipant& b)
{
    if (a.isHumanDriver != b.isHumanDriver)
        return a.isHumanDriver;
    if (a.isCommanderCV != b.isCommanderCV)
        return a.isCommanderCV;
    if (a.exitingFactoryOrGateThroat != b.exitingFactoryOrGateThroat)
        return a.exitingFactoryOrGateThroat;
    const int tierA = ChassisWeightTier(a.chassis);
    const int tierB = ChassisWeightTier(b.chassis);
    if (tierA != tierB)
        return tierA > tierB;
    if (a.hasCombatAssignment != b.hasCombatAssignment)
        return a.hasCombatAssignment;
    return a.vehicleIndex < b.vehicleIndex;
}

struct EncounterYieldState
{
    int peerVehicle = -1;
    bool latchedYielder = false;
    float latchUntil = 0.0f;
    float reverseUntil = 0.0f;
    float holdSideUntil = 0.0f;
    float steerSign = 1.0f;
    float winnerWaitSince = 0.0f;
};

enum class EncounterActionKind
{
    NONE,
    LEADER_PROCEED,
    FOLLOWER_QUEUE_YIELD,
    WINNER_PROCEED,
    YIELDER_REVERSE_LATERAL,
    YIELDER_HOLD_ASIDE
};

struct EncounterEvalInput
{
    float now = 0.0f;
    float maxMove = 368.0f;
    float forwardSpeed = 0.0f;
    EncounterParticipant self;
    EncounterParticipant other;
    bool hasPeer = false;
    bool stuckFrontPeer = false;
    bool atPassageNow = false;
    bool rearSafe = true;
    float dist = 9999.0f;
    float fwdDot = 0.0f;
    float headingAlignDot = 0.0f;
    float otherSpeed = 0.0f;
    bool otherReversing = false;
    bool otherParkedOrHeld = false;
    float selfLeftClear = 200.0f;
    float selfRightClear = 200.0f;
    float peerLateralOffset = 0.0f; // > 0: peer is left of our forward axis, < 0: right
};

struct EncounterAction
{
    EncounterActionKind kind = EncounterActionKind::NONE;
    bool overrideControls = false;
    float forwardMove = 0.0f;
    float sideMove = 0.0f;
    float speedCap = 0.0f;
    bool suppressStuckTimer = false;
    bool suppressEdgeBlock = false;
};

// Empires reverse kinematics (v_f < 0):
//   sideMove > 0 (+1.0f) swings the rear RIGHT (nose LEFT) -> vehicle tucks into RIGHT flank.
//   sideMove < 0 (-1.0f) swings the rear LEFT  (nose RIGHT) -> vehicle tucks into LEFT flank.
// Choose the freer flank when clearances differ noticeably (> 40 HU), otherwise tuck away
// from the winner's lateral offset (peer on left > 0 -> tuck right +1.0f; peer on right < 0 -> tuck left -1.0f).
inline float ChooseYieldSteerSign(float selfLeftClear,
                                  float selfRightClear,
                                  float peerLateralOffset)
{
    const float clearDiff = selfRightClear - selfLeftClear;
    if (std::fabs(clearDiff) > 40.0f)
        return (clearDiff > 0.0f) ? 1.0f : -1.0f;

    if (std::fabs(peerLateralOffset) > 1.0f)
        return (peerLateralOffset > 0.0f) ? 1.0f : -1.0f;

    if (clearDiff < 0.0f)
        return -1.0f;
    return 1.0f;
}

inline EncounterAction EvaluateVehicleEncounter(EncounterYieldState& st,
                                                const EncounterEvalInput& in)
{
    EncounterAction act;

    // Guard against curtime wrap across map restarts.
    const float maxStateFuture =
        (std::max)(kEncounterLatchSeconds,
                   kEncounterYieldReverseSeconds + kEncounterYieldHoldSeconds) + 10.0f;
    if (st.latchUntil > in.now + maxStateFuture ||
        st.reverseUntil > in.now + maxStateFuture ||
        st.holdSideUntil > in.now + maxStateFuture ||
        st.winnerWaitSince > in.now + 1.0f)
    {
        st = EncounterYieldState{};
    }

    // Never wait for or yield to an empty/unmanned vehicle.
    if (in.hasPeer && !in.other.hasDriver)
    {
        st = EncounterYieldState{};
        return act;
    }

    // Continue an active yield (reverse-lateral window, then hold-aside window).
    const bool inReverseWindow = st.latchedYielder && (in.now < st.reverseUntil);
    const bool inHoldWindow =
        st.latchedYielder && (in.now >= st.reverseUntil) && (in.now < st.holdSideUntil);
    if (inReverseWindow || inHoldWindow)
    {
        const bool peerValidAndNear =
            in.hasPeer && in.other.hasDriver && (in.dist < 650.0f || in.stuckFrontPeer);
        const bool peerExplicitlyFar =
            in.hasPeer && in.other.hasDriver && !in.stuckFrontPeer && (in.dist >= 800.0f);

        if (inReverseWindow && !peerExplicitlyFar)
        {
            act.kind = EncounterActionKind::YIELDER_REVERSE_LATERAL;
            act.overrideControls = true;
            act.forwardMove = in.rearSafe ? -in.maxMove : 0.0f;
            act.sideMove = st.steerSign * 0.85f * in.maxMove;
            act.suppressStuckTimer = true;
            act.suppressEdgeBlock = true;
            return act;
        }
        if (inHoldWindow && peerValidAndNear)
        {
            act.kind = EncounterActionKind::YIELDER_HOLD_ASIDE;
            act.overrideControls = true;
            act.forwardMove = 0.0f;
            act.sideMove = 0.0f;
            act.suppressStuckTimer = true;
            act.suppressEdgeBlock = true;
            return act;
        }

        // Peer cleared out; end active yield cleanly.
        st.reverseUntil = 0.0f;
        st.holdSideUntil = 0.0f;
    }

    if (!in.hasPeer || !in.other.hasDriver)
    {
        st.winnerWaitSince = 0.0f;
        return act;
    }

    // Case 1: Same-direction column (strict leader right-of-way).
    if (in.headingAlignDot > 0.35f)
    {
        st.winnerWaitSince = 0.0f;
        const float queueDist = in.atPassageNow ? 440.0f : 360.0f;
        if (in.fwdDot > 0.65f && !in.otherParkedOrHeld && in.dist < queueDist)
        {
            act.kind = EncounterActionKind::FOLLOWER_QUEUE_YIELD;
            act.overrideControls = true;
            if (in.otherReversing && in.dist < 240.0f && in.rearSafe)
            {
                act.forwardMove = -0.55f * in.maxMove;
            }
            else
            {
                act.forwardMove = (in.forwardSpeed > 40.0f) ? (-0.45f * in.maxMove) : 0.0f;
            }
            act.sideMove = 0.0f;
            act.suppressStuckTimer = true;
            return act;
        }

        act.kind = EncounterActionKind::LEADER_PROCEED;
        return act;
    }

    // Case 2: Head-on or crossing encounter.
    const bool headOnActive = (in.dist < 520.0f && in.fwdDot > 0.45f) || in.stuckFrontPeer;
    if (!headOnActive)
    {
        st.winnerWaitSince = 0.0f;
        return act;
    }

    const bool samePeer = (st.peerVehicle == in.other.vehicleIndex);
    bool selfWins = false;
    if (samePeer && in.now < st.latchUntil)
    {
        selfWins = !st.latchedYielder;
    }
    else
    {
        selfWins = HasRightOfWay(in.self, in.other);
        if (!samePeer || !selfWins)
            st.winnerWaitSince = 0.0f;
        st.peerVehicle = in.other.vehicleIndex;
        st.latchedYielder = !selfWins;
        st.latchUntil = in.now + kEncounterLatchSeconds;
    }

    if (selfWins)
    {
        act.kind = EncounterActionKind::WINNER_PROCEED;
        act.overrideControls = false;
        act.speedCap = (in.dist < 300.0f) ? 200.0f : 0.0f;

        const bool closeWait = in.stuckFrontPeer || (in.dist < 260.0f);
        if (closeWait)
        {
            if (st.winnerWaitSince <= 0.0f)
                st.winnerWaitSince = (in.now > 0.0f) ? in.now : 1e-4f;
            const float waitElapsed = (std::max)(0.0f, in.now - st.winnerWaitSince);
            const bool withinWaitBudget = (waitElapsed < kEncounterWinnerMaxWaitSeconds);
            act.suppressStuckTimer = withinWaitBudget;
            act.suppressEdgeBlock = withinWaitBudget;
        }
        else
        {
            st.winnerWaitSince = 0.0f;
            act.suppressStuckTimer = false;
            act.suppressEdgeBlock = false;
        }
        return act;
    }

    // Loser yields: reverse laterally onto freer flank / away from winner, then hold aside.
    st.winnerWaitSince = 0.0f;
    st.reverseUntil = in.now + kEncounterYieldReverseSeconds;
    st.holdSideUntil = st.reverseUntil + kEncounterYieldHoldSeconds;
    st.latchUntil = (std::max)(st.latchUntil, st.holdSideUntil);
    st.steerSign = ChooseYieldSteerSign(in.selfLeftClear, in.selfRightClear, in.peerLateralOffset);

    act.kind = EncounterActionKind::YIELDER_REVERSE_LATERAL;
    act.overrideControls = true;
    act.forwardMove = in.rearSafe ? -in.maxMove : 0.0f;
    act.sideMove = st.steerSign * 0.85f * in.maxMove;
    act.speedCap = 0.0f;
    act.suppressStuckTimer = true;
    act.suppressEdgeBlock = true;
    return act;
}

} // namespace EmpiresVehicleQuarantine

#endif // BOT_EMPIRES_VEHICLE_QUARANTINE_H
