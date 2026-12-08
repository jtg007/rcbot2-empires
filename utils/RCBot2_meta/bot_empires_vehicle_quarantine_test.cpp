#include "bot_empires_vehicle_quarantine.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace EmpiresVehicleQuarantine;

namespace
{

int g_failed = 0;

void Check(bool cond, const char* expr, int line)
{
    if (!cond)
    {
        std::printf("FAIL [line %d]: %s\n", line, expr);
        ++g_failed;
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void TestWestGateQuarantineAndReroute()
{
    QuarantinedVehicleRegistry reg;

    const int kWestVeh = 77;
    const int kWestSerial = 1001;
    const float kWestX = -4200.0f;
    const float kWestY = 5200.0f;
    const float kNow = 50.0f;

    CHECK(reg.RecordGiveUp(kWestVeh, kWestSerial, 3, 12,
                           kWestX, kWestY, 128.0f, 100.0f, false, kNow));
    CHECK(reg.ActiveCount(kNow) == 1);

    // Non-VF-bay quarantine blocks adoption for everyone (same driver, other bots,
    // adopt-abandoned, baseEligible, guard-vehicle-drive, seat-0 re-adopt).
    CHECK(reg.IsQuarantinedForAdoption(kWestVeh, kWestSerial, 12, false, kNow));
    CHECK(reg.IsQuarantinedForAdoption(kWestVeh, kWestSerial, 12, true, kNow));
    CHECK(reg.IsQuarantinedForAdoption(kWestVeh, kWestSerial, 15, false, kNow));
    CHECK(reg.IsQuarantinedForAdoption(kWestVeh, kWestSerial, 15, true, kNow));

    // VF-bay clearing exception: allows exactly 1 clearing attempt by a different bot.
    const int kBayVeh = 88;
    const int kBaySerial = 2002;
    CHECK(reg.RecordGiveUp(kBayVeh, kBaySerial, 3, 20,
                           -1200.0f, 3400.0f, 64.0f, 100.0f, true, kNow));
    CHECK(reg.ActiveCount(kNow) == 2);

    // Same driver blocked even when clearing own VF bay.
    CHECK(reg.IsQuarantinedForAdoption(kBayVeh, kBaySerial, 20, true, kNow));
    // Different bot NOT clearing own VF bay blocked.
    CHECK(reg.IsQuarantinedForAdoption(kBayVeh, kBaySerial, 21, false, kNow));
    // Different bot clearing own VF bay allowed on abandonCount == 1.
    CHECK(!reg.IsQuarantinedForAdoption(kBayVeh, kBaySerial, 21, true, kNow));

    // Second give-up in VF bay increments abandonCount -> 2 (never resets to 1).
    CHECK(reg.RecordGiveUp(kBayVeh, kBaySerial, 3, 21,
                           -1205.0f, 3405.0f, 64.0f, 100.0f, true, kNow + 10.0f));
    int bayAbandonCount = 0;
    for (std::size_t i = 0; i < kMaxQuarantinedVehicles; ++i)
    {
        if (reg.Entries()[i].active && reg.Entries()[i].entIndex == kBayVeh)
            bayAbandonCount = reg.Entries()[i].abandonCount;
    }
    CHECK(bayAbandonCount == 2);

    // At abandonCount == 2, even a third bot clearing own VF bay is blocked.
    CHECK(reg.IsQuarantinedForAdoption(kBayVeh, kBaySerial, 22, true, kNow + 11.0f));

    // VF-bay entry must NOT add hot-area routing penalty or mark routes/points.
    CHECK(reg.ComputeAreaHotPenalty(-1200.0f, 3400.0f,
                                    -1250.0f, 3350.0f, -1150.0f, 3450.0f,
                                    true, -1, kNow + 11.0f) == 0.0f);
    CHECK(!reg.IsPointInQuarantineZone(-1200.0f, 3400.0f, 0.0f, -1, kNow + 11.0f));

    // West gate hot penalty over a 450 HU narrow gate stretch must exceed +25,000 HU
    // (clearly outweighing a 10,000 HU detour via the free east gate).
    float westGateExtraCost = 0.0f;
    const float segLen = 90.0f;
    for (int s = 0; s < 5; ++s)
    {
        const float yMin = (kWestY - 225.0f) + static_cast<float>(s) * segLen;
        const float yMax = yMin + segLen;
        const float yCenter = 0.5f * (yMin + yMax);
        const float factor = reg.ComputeAreaHotPenalty(
            kWestX, yCenter, kWestX - 60.0f, yMin, kWestX + 60.0f, yMax,
            true, -1, kNow + 11.0f);
        CHECK(factor >= kQuarantineNarrowCorePenaltyFactor - 0.01f);
        westGateExtraCost += segLen * factor;
    }
    CHECK(westGateExtraCost > 25000.0f);
    CHECK(westGateExtraCost > 10000.0f * 2.5f);

    // Check normal core, halo, out-of-range, and excludeEntIndex behavior.
    const float normalCoreFactor = reg.ComputeAreaHotPenalty(
        kWestX, kWestY, kWestX - 50.0f, kWestY - 50.0f, kWestX + 50.0f, kWestY + 50.0f,
        false, -1, kNow + 11.0f);
    CHECK(std::fabs(normalCoreFactor - kQuarantineCorePenaltyFactor) < 1e-3f);

    // Halo distance: AABB edge at d = 320 HU (> core 240, <= radius 450).
    const float haloFactor = reg.ComputeAreaHotPenalty(
        kWestX + 350.0f, kWestY,
        kWestX + 320.0f, kWestY - 20.0f, kWestX + 380.0f, kWestY + 20.0f,
        false, -1, kNow + 11.0f);
    CHECK(haloFactor >= kQuarantineHaloPenaltyFactor);
    CHECK(haloFactor <= 75.0f);

    // Beyond 450 HU -> zero penalty.
    const float farFactor = reg.ComputeAreaHotPenalty(
        kWestX + 520.0f, kWestY,
        kWestX + 460.0f, kWestY - 20.0f, kWestX + 580.0f, kWestY + 20.0f,
        true, -1, kNow + 11.0f);
    CHECK(farFactor == 0.0f);

    // Excluded entity does not penalize itself.
    CHECK(reg.ComputeAreaHotPenalty(
              kWestX, kWestY,
              kWestX - 50.0f, kWestY - 50.0f, kWestX + 50.0f, kWestY + 50.0f,
              true, kWestVeh, kNow + 11.0f) == 0.0f);

    // RouteTouchesQuarantine detects a route slicing through the West Gate even when
    // waypoints lie outside the core zone, and allows the free East Gate detour.
    const float westRouteX[2] = { kWestX, kWestX };
    const float westRouteY[2] = { kWestY - 600.0f, kWestY + 600.0f };
    CHECK(reg.RouteTouchesQuarantine(westRouteX, westRouteY, 2, -1, kNow + 11.0f));
    CHECK(!reg.RouteTouchesQuarantine(westRouteX, westRouteY, 2, kWestVeh, kNow + 11.0f));

    const float eastRouteX[3] = { -1500.0f, 3800.0f, 3800.0f };
    const float eastRouteY[3] = { 4600.0f, 4600.0f, 5800.0f };
    CHECK(!reg.RouteTouchesQuarantine(eastRouteX, eastRouteY, 3, -1, kNow + 11.0f));

    CHECK(reg.IsPointInQuarantineZone(kWestX + 120.0f, kWestY, 0.0f, -1, kNow + 11.0f));
    CHECK(!reg.IsPointInQuarantineZone(3800.0f, 5200.0f, 0.0f, -1, kNow + 11.0f));

    // Bounded capacity check: inserting > kMaxQuarantinedVehicles stays bounded.
    QuarantinedVehicleRegistry fullReg;
    for (int i = 1; i <= 30; ++i)
    {
        CHECK(fullReg.RecordGiveUp(100 + i, 500 + i, 2, i,
                                   static_cast<float>(i) * 100.0f, 0.0f, 0.0f,
                                   100.0f, false, static_cast<float>(i)));
    }
    CHECK(fullReg.ActiveCount(31.0f) == kMaxQuarantinedVehicles);
    // Oldest entry (entIndex 101) should have been evicted; newest (130) must remain.
    CHECK(!fullReg.IsQuarantinedForAdoption(101, 501, 99, false, 31.0f));
    CHECK(fullReg.IsQuarantinedForAdoption(130, 530, 99, false, 31.0f));
}

void TestQuarantineInvalidationAndTTL()
{
    QuarantinedVehicleRegistry reg;
    const float t0 = 100.0f;

    // 1. Movement threshold: 199 HU stays active, 205 HU invalidates immediately.
    CHECK(reg.RecordGiveUp(40, 700, 2, 5, 1000.0f, 2000.0f, 0.0f, 100.0f, false, t0));
    CHECK(!reg.ObserveLiveVehicle(40, 700, true, 1199.0f, 2000.0f, t0 + 5.0f));
    CHECK(reg.ActiveCount(t0 + 5.0f) == 1);
    CHECK(reg.IsQuarantinedForAdoption(40, 700, 6, false, t0 + 5.0f));

    CHECK(reg.ObserveLiveVehicle(40, 700, true, 1205.0f, 2000.0f, t0 + 6.0f));
    CHECK(reg.ActiveCount(t0 + 6.0f) == 0);
    CHECK(!reg.IsQuarantinedForAdoption(40, 700, 6, false, t0 + 6.0f));
    CHECK(reg.ComputeAreaHotPenalty(1000.0f, 2000.0f,
                                    950.0f, 1950.0f, 1050.0f, 2050.0f,
                                    true, -1, t0 + 6.0f) == 0.0f);

    // 2. !alive invalidates immediately.
    CHECK(reg.RecordGiveUp(41, 701, 2, 5, 1000.0f, 2000.0f, 0.0f, 100.0f, false, t0));
    CHECK(reg.ObserveLiveVehicle(41, 701, false, 1000.0f, 2000.0f, t0 + 1.0f));
    CHECK(reg.ActiveCount(t0 + 1.0f) == 0);

    // 3. serial change invalidates immediately.
    CHECK(reg.RecordGiveUp(42, 702, 2, 5, 1000.0f, 2000.0f, 0.0f, 100.0f, false, t0));
    CHECK(reg.ObserveLiveVehicle(42, 703, true, 1000.0f, 2000.0f, t0 + 1.0f));
    CHECK(reg.ActiveCount(t0 + 1.0f) == 0);

    // 4. Explicit Invalidate & Clear (map reset).
    CHECK(reg.RecordGiveUp(43, 704, 2, 5, 1000.0f, 2000.0f, 0.0f, 100.0f, false, t0));
    CHECK(reg.RecordGiveUp(44, 705, 3, 6, 1500.0f, 2500.0f, 0.0f, 100.0f, false, t0));
    CHECK(reg.Invalidate(43));
    CHECK(!reg.Invalidate(43));
    CHECK(reg.ActiveCount(t0 + 1.0f) == 1);
    reg.Clear();
    CHECK(reg.ActiveCount(t0 + 1.0f) == 0);

    // 5. TTL expiration at 180 s.
    CHECK(reg.RecordGiveUp(45, 706, 3, 7, 1000.0f, 2000.0f, 0.0f, 100.0f, false, t0));
    CHECK(reg.IsQuarantinedForAdoption(45, 706, 8, false, t0 + kQuarantineTTLSeconds - 0.1f));
    CHECK(!reg.IsQuarantinedForAdoption(45, 706, 8, false, t0 + kQuarantineTTLSeconds));
    CHECK(reg.ActiveCount(t0 + kQuarantineTTLSeconds) == 0);
    CHECK(reg.ObserveLiveVehicle(45, 706, true, 1000.0f, 2000.0f, t0 + kQuarantineTTLSeconds));

    // 6. curtime wrap (map restart without Clear).
    CHECK(reg.RecordGiveUp(46, 707, 3, 7, 1000.0f, 2000.0f, 0.0f, 100.0f, false, 600.0f));
    CHECK(reg.ActiveCount(5.0f) == 0);
    CHECK(!reg.IsQuarantinedForAdoption(46, 707, 8, false, 5.0f));
    reg.PruneExpired(5.0f);
    CHECK(!reg.Entries()[0].active);
}

void TestEncounterOrderAndYielding()
{
    // Verify chassis weight tiers.
    CHECK(ChassisWeightTier(5) == 4 && ChassisWeightTier(13) == 4);
    CHECK(ChassisWeightTier(3) == 3 && ChassisWeightTier(4) == 3 &&
          ChassisWeightTier(11) == 3 && ChassisWeightTier(12) == 3);
    CHECK(ChassisWeightTier(1) == 2 && ChassisWeightTier(9) == 2);
    CHECK(ChassisWeightTier(2) == 1 && ChassisWeightTier(10) == 1);
    CHECK(ChassisWeightTier(0) == 0 && ChassisWeightTier(8) == 0);

    // Build Cartesian test set spanning every priority axis with distinct vehicle IDs.
    std::vector<EncounterParticipant> participants;
    const int chassisSamples[] = { 5, 13, 3, 12, 1, 9, 2, 10, 0, 8 };
    int nextId = 10;
    for (int human = 0; human <= 1; ++human)
    {
        for (int cv = 0; cv <= 1; ++cv)
        {
            for (int exitThroat = 0; exitThroat <= 1; ++exitThroat)
            {
                for (int combat = 0; combat <= 1; ++combat)
                {
                    for (std::size_t ci = 0; ci < sizeof(chassisSamples) / sizeof(chassisSamples[0]); ++ci)
                    {
                        EncounterParticipant p;
                        p.vehicleIndex = nextId++;
                        p.hasDriver = true;
                        p.isHumanDriver = (human != 0);
                        p.isCommanderCV = (cv != 0);
                        p.exitingFactoryOrGateThroat = (exitThroat != 0);
                        p.chassis = chassisSamples[ci];
                        p.hasCombatAssignment = (combat != 0);
                        participants.push_back(p);
                    }
                }
            }
        }
    }

    // Exhaustive irreflexivity and strict antisymmetry on all pairs (A != B).
    for (std::size_t i = 0; i < participants.size(); ++i)
    {
        CHECK(!HasRightOfWay(participants[i], participants[i]));
        for (std::size_t j = i + 1; j < participants.size(); ++j)
        {
            const bool ab = HasRightOfWay(participants[i], participants[j]);
            const bool ba = HasRightOfWay(participants[j], participants[i]);
            CHECK(ab != ba);
        }
    }

    // Exhaustive transitivity on a representative 40-element slice covering all tiers.
    std::vector<EncounterParticipant> transSlice;
    for (std::size_t i = 0; i < participants.size(); i += 4)
        transSlice.push_back(participants[i]);
    for (std::size_t i = 0; i < transSlice.size(); ++i)
    {
        for (std::size_t j = 0; j < transSlice.size(); ++j)
        {
            if (i == j || !HasRightOfWay(transSlice[i], transSlice[j]))
                continue;
            for (std::size_t k = 0; k < transSlice.size(); ++k)
            {
                if (k == i || k == j)
                    continue;
                if (HasRightOfWay(transSlice[j], transSlice[k]))
                    CHECK(HasRightOfWay(transSlice[i], transSlice[k]));
            }
        }
    }

    // Priority dominance spot checks.
    EncounterParticipant humanJeep{ 99, true, true, false, false, 0, false };
    EncounterParticipant botCV{ 1, true, false, true, true, 5, true };
    EncounterParticipant botExitJeep{ 90, true, false, false, true, 0, false };
    EncounterParticipant botHeavyCombat{ 2, true, false, false, false, 5, true };
    EncounterParticipant botMedCombat{ 3, true, false, false, false, 3, true };
    EncounterParticipant botApcCombat{ 4, true, false, false, false, 1, true };
    EncounterParticipant botLightCombat{ 5, true, false, false, false, 2, true };
    EncounterParticipant botJeepCombat{ 6, true, false, false, false, 0, true };
    EncounterParticipant botJeepRetreatA{ 7, true, false, false, false, 0, false };
    EncounterParticipant botJeepRetreatB{ 8, true, false, false, false, 0, false };

    CHECK(HasRightOfWay(humanJeep, botCV));
    CHECK(HasRightOfWay(botCV, botExitJeep));
    CHECK(HasRightOfWay(botExitJeep, botHeavyCombat));
    CHECK(HasRightOfWay(botHeavyCombat, botMedCombat));
    CHECK(HasRightOfWay(botMedCombat, botApcCombat));
    CHECK(HasRightOfWay(botApcCombat, botLightCombat));
    CHECK(HasRightOfWay(botLightCombat, botJeepCombat));
    CHECK(HasRightOfWay(botJeepCombat, botJeepRetreatA));
    CHECK(HasRightOfWay(botJeepRetreatA, botJeepRetreatB));

    // Reverse steering kinematics checks (v_f < 0: +1 swings rear RIGHT, -1 swings rear LEFT).
    CHECK(ChooseYieldSteerSign(200.0f, 200.0f, +30.0f) > 0.0f);  // peer left -> tuck right
    CHECK(ChooseYieldSteerSign(200.0f, 200.0f, -30.0f) < 0.0f);  // peer right -> tuck left
    CHECK(ChooseYieldSteerSign(240.0f, 40.0f, +20.0f) < 0.0f);   // wall on right -> tuck left
    CHECK(ChooseYieldSteerSign(40.0f, 240.0f, -20.0f) > 0.0f);   // wall on left -> tuck right

    // Head-on encounter between two bots: MUST produce exactly 1 WINNER_PROCEED
    // and exactly 1 YIELDER_REVERSE_LATERAL.
    struct Matchup { EncounterParticipant a; EncounterParticipant b; };
    const Matchup matchups[] = {
        { botHeavyCombat, botApcCombat },
        { botExitJeep, botHeavyCombat },
        { botJeepRetreatA, botJeepRetreatB },
        { humanJeep, botCV },
    };

    for (std::size_t m = 0; m < sizeof(matchups) / sizeof(matchups[0]); ++m)
    {
        EncounterYieldState stA;
        EncounterYieldState stB;

        EncounterEvalInput inA;
        inA.now = 20.0f;
        inA.maxMove = 368.0f;
        inA.self = matchups[m].a;
        inA.other = matchups[m].b;
        inA.hasPeer = true;
        inA.dist = 240.0f;
        inA.fwdDot = 0.92f;
        inA.headingAlignDot = -0.95f;
        inA.rearSafe = true;
        inA.peerLateralOffset = 15.0f;

        EncounterEvalInput inB = inA;
        inB.self = matchups[m].b;
        inB.other = matchups[m].a;

        const EncounterAction actA = EvaluateVehicleEncounter(stA, inA);
        const EncounterAction actB = EvaluateVehicleEncounter(stB, inB);

        const int winners =
            (actA.kind == EncounterActionKind::WINNER_PROCEED ? 1 : 0) +
            (actB.kind == EncounterActionKind::WINNER_PROCEED ? 1 : 0);
        const int yielders =
            (actA.kind == EncounterActionKind::YIELDER_REVERSE_LATERAL ? 1 : 0) +
            (actB.kind == EncounterActionKind::YIELDER_REVERSE_LATERAL ? 1 : 0);
        CHECK(winners == 1);
        CHECK(yielders == 1);
    }

    // Trace full yielder reverse -> hold-aside -> release cycle and winner 4.5s fallback.
    EncounterYieldState stWin;
    EncounterYieldState stYield;

    EncounterEvalInput inWin;
    inWin.now = 100.0f;
    inWin.maxMove = 368.0f;
    inWin.self = botHeavyCombat;
    inWin.other = botApcCombat;
    inWin.hasPeer = true;
    inWin.dist = 240.0f;
    inWin.fwdDot = 0.90f;
    inWin.headingAlignDot = -0.90f;

    EncounterEvalInput inYield = inWin;
    inYield.self = botApcCombat;
    inYield.other = botHeavyCombat;
    inYield.peerLateralOffset = 25.0f; // winner on left -> steerSign +1.0f

    EncounterAction aW = EvaluateVehicleEncounter(stWin, inWin);
    EncounterAction aY = EvaluateVehicleEncounter(stYield, inYield);
    CHECK(aW.kind == EncounterActionKind::WINNER_PROCEED);
    CHECK(aW.speedCap == 200.0f);
    CHECK(aW.suppressStuckTimer && aW.suppressEdgeBlock);

    CHECK(aY.kind == EncounterActionKind::YIELDER_REVERSE_LATERAL);
    CHECK(aY.overrideControls);
    CHECK(aY.forwardMove == -368.0f);
    CHECK(aY.sideMove > 300.0f); // +1.0f * 0.85 * 368
    CHECK(aY.suppressStuckTimer && aY.suppressEdgeBlock);

    // Mid-reverse with rear blocked: stops reversing longitudinally but keeps steering.
    inYield.now = 101.5f;
    inYield.rearSafe = false;
    aY = EvaluateVehicleEncounter(stYield, inYield);
    CHECK(aY.kind == EncounterActionKind::YIELDER_REVERSE_LATERAL);
    CHECK(aY.forwardMove == 0.0f);
    CHECK(aY.sideMove > 300.0f);

    // Hold-aside window (102.6 .. 103.5): holds at 0/0 while winner passes.
    inYield.now = 103.0f;
    inYield.rearSafe = true;
    aY = EvaluateVehicleEncounter(stYield, inYield);
    CHECK(aY.kind == EncounterActionKind::YIELDER_HOLD_ASIDE);
    CHECK(aY.overrideControls);
    CHECK(aY.forwardMove == 0.0f && aY.sideMove == 0.0f);
    CHECK(aY.suppressStuckTimer && aY.suppressEdgeBlock);

    // Winner wait fallback: still suppressed at +4.0s (even past 3.5s latch), then
    // drops suppression at +4.6s if yielder is physically wedged.
    inWin.now = 104.0f;
    aW = EvaluateVehicleEncounter(stWin, inWin);
    CHECK(aW.kind == EncounterActionKind::WINNER_PROCEED);
    CHECK(aW.suppressStuckTimer && aW.suppressEdgeBlock);

    inWin.now = 104.6f;
    aW = EvaluateVehicleEncounter(stWin, inWin);
    CHECK(aW.kind == EncounterActionKind::WINNER_PROCEED);
    CHECK(!aW.suppressStuckTimer && !aW.suppressEdgeBlock);

    // Unmanned vehicle: NEVER wait or yield (even interrupts an active yield).
    inYield.now = 103.1f;
    inYield.other.hasDriver = false;
    aY = EvaluateVehicleEncounter(stYield, inYield);
    CHECK(aY.kind == EncounterActionKind::NONE);
    CHECK(!aY.overrideControls);

    // Same-direction column (dev_gate.sh east 2): strict leader right-of-way even
    // when leader is slowly pivoting in a gate (speed = 10 HU/s).
    EncounterYieldState stLeader;
    EncounterYieldState stFollower;

    EncounterEvalInput inFollower;
    inFollower.now = 200.0f;
    inFollower.maxMove = 368.0f;
    inFollower.forwardSpeed = 120.0f;
    inFollower.self = botHeavyCombat;     // heavier follower still yields to lighter leader!
    inFollower.other = botJeepRetreatB;
    inFollower.hasPeer = true;
    inFollower.atPassageNow = true;
    inFollower.dist = 390.0f;             // < 440 passage threshold
    inFollower.fwdDot = 0.92f;
    inFollower.headingAlignDot = 0.94f;
    inFollower.otherSpeed = 10.0f;        // slowly pivoting in gate
    inFollower.otherReversing = false;
    inFollower.otherParkedOrHeld = false;

    EncounterEvalInput inLeader = inFollower;
    inLeader.self = botJeepRetreatB;
    inLeader.other = botHeavyCombat;
    inLeader.fwdDot = -0.92f;             // follower is behind leader

    const EncounterAction actFollower = EvaluateVehicleEncounter(stFollower, inFollower);
    const EncounterAction actLeader = EvaluateVehicleEncounter(stLeader, inLeader);
    CHECK(actLeader.kind == EncounterActionKind::LEADER_PROCEED);
    CHECK(!actLeader.overrideControls);
    CHECK(actFollower.kind == EncounterActionKind::FOLLOWER_QUEUE_YIELD);
    CHECK(actFollower.overrideControls);
    CHECK(actFollower.forwardMove < 0.0f); // braking from 120 HU/s
    CHECK(actFollower.suppressStuckTimer);

    // Reversing leader at < 240 HU -> follower backs up at -0.55 * maxMove.
    inFollower.dist = 200.0f;
    inFollower.otherReversing = true;
    inFollower.rearSafe = true;
    const EncounterAction actRevFollow = EvaluateVehicleEncounter(stFollower, inFollower);
    CHECK(actRevFollow.kind == EncounterActionKind::FOLLOWER_QUEUE_YIELD);
    CHECK(std::fabs(actRevFollow.forwardMove - (-0.55f * 368.0f)) < 1e-2f);
    CHECK(actRevFollow.suppressStuckTimer);

    // Parked/held vehicle ahead -> follower does NOT queue forever.
    inFollower.otherReversing = false;
    inFollower.otherParkedOrHeld = true;
    const EncounterAction actParked = EvaluateVehicleEncounter(stFollower, inFollower);
    CHECK(actParked.kind == EncounterActionKind::LEADER_PROCEED);
}

} // namespace

int main()
{
    TestWestGateQuarantineAndReroute();
    TestQuarantineInvalidationAndTTL();
    TestEncounterOrderAndYielding();

    if (g_failed == 0)
    {
        std::printf("PASS: bot_empires_vehicle_quarantine_test (all checks passed)\n");
        return 0;
    }
    std::printf("FAIL: bot_empires_vehicle_quarantine_test (%d failures)\n", g_failed);
    return 1;
}
