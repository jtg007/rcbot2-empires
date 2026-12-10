#include "bot_empires_human_feel.h"
#include <cstdio>
#include <cstring>

using namespace EmpiresHumanFeel;

namespace
{
int g_failures = 0;

void Check(bool ok, const char* name)
{
	if (!ok)
	{
		std::printf("FAIL %s\n", name);
		++g_failures;
	}
}
} // namespace

int main()
{
	// 8.3a Human heal wait on foot.
	{
		HumanHealWaitState s;
		HumanHealWaitInput in;
		in.valid = true;
		in.health = 50;
		in.maxHealth = 100;
		in.humanPresent = true;
		in.humanUserId = 7;
		in.humanDist = 150.0f;
		in.humanHoldingKit = true;
		in.humanLookDot = 0.85f;
		Check(s.update(10.0f, in) == BuddyWaitEvent::STARTED && s.active, "heal wait starts when human aims kit");
		in.health = 70;
		Check(s.update(12.0f, in) == BuddyWaitEvent::NONE && s.active, "heal wait continues while hp rises");
		in.health = 96;
		Check(s.update(13.0f, in) == BuddyWaitEvent::ENDED_DONE && !s.active, "heal wait ends at >= 95% hp");

		// Timeout without healing.
		in.health = 40;
		in.humanHoldingKit = false;
		Check(s.update(20.0f, in) == BuddyWaitEvent::NONE && !s.active, "no kit and no hp rise: does not start");
		in.health = 55;
		Check(s.update(21.0f, in) == BuddyWaitEvent::STARTED && s.active, "starts on hp rise near human");
		Check(s.update(23.6f, in) == BuddyWaitEvent::ENDED_TIMEOUT && !s.active, "ends after 2.5 s idle");
		// Cooldown prevents instant re-trigger.
		in.health = 65;
		Check(s.update(25.0f, in) == BuddyWaitEvent::NONE && !s.active, "cooldown blocks immediate re-trigger");
	}

	// 8.3b Human vehicle repair hold.
	{
		HumanVehicleRepairHoldState s;
		HumanVehicleRepairInput in;
		in.valid = true;
		in.hullFrac = 0.70f;
		in.worstArmorFrac = 0.60f;
		in.totalHealth = 200.0f;
		in.humanPresent = true;
		in.humanUserId = 9;
		in.humanDist = 180.0f;
		in.humanHoldingKit = true;
		in.humanLookDot = 0.80f;
		Check(s.update(10.0f, in) == BuddyWaitEvent::STARTED && s.active, "vehicle repair hold starts");
		in.totalHealth = 240.0f;
		Check(s.update(12.0f, in) == BuddyWaitEvent::NONE && s.active, "holds while repaired");
		in.hullFrac = 1.0f;
		in.worstArmorFrac = 1.0f;
		Check(s.update(14.0f, in) == BuddyWaitEvent::ENDED_DONE && !s.active, "ends when full");
	}

	// 8.3c Human APC/vehicle pickup wait.
	{
		HumanPickupWaitState s;
		HumanPickupInput in;
		in.valid = true;
		in.humanPresent = true;
		in.humanUserId = 12;
		in.humanDist = 260.0f;
		in.humanApproachSpeed = 80.0f;
		in.humanLookDot = 0.75f;
		Check(s.update(10.0f, in) == BuddyWaitEvent::STARTED && s.active, "pickup wait starts for approaching human");
		in.humanBoarded = true;
		Check(s.update(12.0f, in) == BuddyWaitEvent::ENDED_DONE && !s.active, "pickup wait ends when human boards");

		// Timeout + per-human cooldown.
		in.humanBoarded = false;
		in.humanUserId = 14;
		Check(s.update(30.0f, in) == BuddyWaitEvent::STARTED && s.active, "pickup wait starts for second human");
		Check(s.update(35.1f, in) == BuddyWaitEvent::ENDED_TIMEOUT && !s.active, "pickup wait times out after 5 s");
		Check(s.update(40.0f, in) == BuddyWaitEvent::NONE && !s.active, "pickup cooldown holds for same human");
		Check(s.update(56.0f, in) == BuddyWaitEvent::STARTED && s.active, "pickup allowed after 20 s cooldown");
	}

	// 8.5 Deterministic personalities from name (ignoring [AI] tag).
	{
		const Personality p1 = PersonalityFromName("[AI] M. Berg");
		const Personality p2 = PersonalityFromName("M. Berg");
		const Personality p3 = PersonalityFromName("[BOT] m. berg");
		Check(p1 == p2 && p2 == p3, "personality ignores tag and case");
		bool seen[4] = {};
		const char* names[] = {
			"[AI] M. Berg", "[AI] J. Morales", "[AI] K. Lind", "[AI] R. Novak",
			"[AI] A. Weber", "[AI] T. Sato", "[AI] E. Rossi", "[AI] L. Vance",
			"[AI] D. Chen", "[AI] S. Patel", "[AI] N. Holm", "[AI] P. Silva"
		};
		for (const char* n : names)
			seen[static_cast<int>(PersonalityFromName(n))] = true;
		Check(seen[0] && seen[1] && seen[2] && seen[3], "all 4 personalities represented across sample names");

		const PersonalityWeights off = WeightsFor(Personality::BUILDER, false);
		Check(off.skirmishBandScale == 1.0f && off.hurtCoverScale == 1.0f, "disabled personalities return neutral weights");
		const PersonalityWeights b = WeightsFor(Personality::BUILDER, true);
		const PersonalityWeights f = WeightsFor(Personality::FRONTLINER, true);
		Check(b.hurtCoverScale < f.hurtCoverScale, "builder takes cover earlier than frontliner");
		Check(WeightsFor(Personality::HUNTER, true).vehicleBuyDelayScale < 1.0f, "hunter buys vehicles faster");
	}

	// 8.6 Tactical callout gate.
	{
		TacticalCalloutGate gate;
		Check(gate.tryConsume(100.0f, CalloutKind::HEAVY_ARMOR, 45.0f, 90.0f), "first callout passes");
		Check(!gate.tryConsume(120.0f, CalloutKind::HOT_ZONE, 45.0f, 90.0f), "team cooldown blocks other kind");
		Check(gate.tryConsume(146.0f, CalloutKind::HOT_ZONE, 45.0f, 90.0f), "other kind passes after team cooldown");
		Check(!gate.tryConsume(180.0f, CalloutKind::HEAVY_ARMOR, 45.0f, 90.0f), "kind cooldown still active");
		Check(gate.tryConsume(195.0f, CalloutKind::HEAVY_ARMOR, 45.0f, 90.0f), "same kind passes after 90 s");
	}

	// Group push gather wait.
	{
		GroupPushWaitState g;
		GroupPushInput in;
		in.valid = true;
		in.goalDist = 1500.0f;
		in.trailingBuddy = true;
		in.buddyUserId = 5;
		in.buddyDist = 600.0f;
		Check(g.update(10.0f, in) == BuddyWaitEvent::STARTED && g.active, "group push waits for trailing buddy");
		in.buddyDist = 240.0f;
		Check(g.update(12.0f, in) == BuddyWaitEvent::ENDED_DONE && !g.active, "group push resumes once buddy closes in");
		in.buddyDist = 700.0f;
		Check(g.update(20.0f, in) == BuddyWaitEvent::NONE && !g.active, "group push cooldown active");
		Check(g.update(40.0f, in) == BuddyWaitEvent::STARTED && g.active, "group push starts after cooldown");
		Check(g.update(44.6f, in) == BuddyWaitEvent::ENDED_TIMEOUT && !g.active, "group push times out at 4.5 s");
	}
	{
		GroupPushWaitState g;
		GroupPushInput in;
		in.valid = in.trailingBuddy = in.cohesion = true;
		in.goalDist = 5000.0f;
		in.buddyUserId = 5;
		in.buddyDist = 2000.0f;
		Check(g.update(10.0f, in) == BuddyWaitEvent::STARTED, "squad waits early on a long route");
		Check(g.update(15.0f, in) == BuddyWaitEvent::NONE && g.active, "squad waits past the legacy limit");
		Check(g.update(22.0f, in) == BuddyWaitEvent::ENDED_TIMEOUT, "squad wait stops after 12 s");
		Check(g.update(33.9f, in) == BuddyWaitEvent::NONE, "squad wait respects its cooldown");
		Check(g.update(34.0f, in) == BuddyWaitEvent::STARTED, "squad can wait again after 12 s");
		in.buddyDist = 500.0f;
		Check(g.update(36.0f, in) == BuddyWaitEvent::ENDED_DONE, "squad moves on once buddy closes in");
	}

	// Road mine placement eligibility.
	{
		Check(RoadMinePlacementAllowed(true, 3, 400.0f, 500.0f, true), "road mine allowed on clear front lane");
		Check(!RoadMinePlacementAllowed(true, 8, 400.0f, 500.0f, true), "blocked at 8 live mines");
		Check(!RoadMinePlacementAllowed(true, 2, 200.0f, 500.0f, true), "blocked too close to own mine");
		Check(!RoadMinePlacementAllowed(true, 2, 400.0f, 250.0f, true), "blocked too close to own building");
		Check(!RoadMinePlacementAllowed(true, 2, 400.0f, 500.0f, false), "blocked off front lane");
	}

	// Wave 4b: Weighted per-bot vehicle buy affinity, dynamic pool scaling & skip_infantry cooldown.
	{
		const float hunterMid = ComputeVehicleBuyChance(Personality::HUNTER, 1.0f, 1400.0f);
		const float frontMid = ComputeVehicleBuyChance(Personality::FRONTLINER, 1.0f, 1400.0f);
		const float flankMid = ComputeVehicleBuyChance(Personality::FLANKER, 1.0f, 1400.0f);
		Check(hunterMid > 0.79f && hunterMid < 0.81f, "hunter baseline tank affinity ~0.80");
		Check(frontMid > 0.49f && frontMid < 0.51f, "frontliner baseline tank affinity ~0.50");
		Check(flankMid > 0.24f && flankMid < 0.26f, "flanker baseline tank affinity ~0.25");

		const float frontTight = ComputeVehicleBuyChance(Personality::FRONTLINER, 1.0f, 600.0f);
		const float flankSurplus = ComputeVehicleBuyChance(Personality::FLANKER, 1.0f, 2600.0f);
		const float flankHoard = ComputeVehicleBuyChance(Personality::FLANKER, 1.0f, 3200.0f);
		Check(frontTight < frontMid, "tight team pool lowers combat tank buy chance");
		Check(flankSurplus > 0.70f && flankHoard >= 0.99f, "surplus > 2200 ramps buy chance toward 1.0");
		Check(ComputeVehicleBuyChance(Personality::HUNTER, 0.0f, 3500.0f) == 0.0f, "buy_weight=0 disables voluntary rolls");

		// Negative roll sets 45-60 s cooldown and suppresses 10-Hz re-rolling.
		const VehicleBuyRollResult miss = EvaluateVehicleBuyRoll(
			100.0f, 0.0f, Personality::FLANKER, 1.0f, 1000.0f, false, false, 1, 0.90f, 0.5f);
		Check(!miss.allowed && miss.rolledSkip &&
			miss.nextCooldownUntil >= 145.0f && miss.nextCooldownUntil <= 160.0f,
			"negative roll triggers skip_infantry with 45-60 s cooldown");
		const VehicleBuyRollResult throttled = EvaluateVehicleBuyRoll(
			100.1f, miss.nextCooldownUntil, Personality::FLANKER, 1.0f, 1000.0f, false, false, 1, 0.01f, 0.0f);
		Check(!throttled.allowed && throttled.onCooldown && !throttled.rolledSkip,
			"active cooldown prevents 10-Hz re-rolling even on low random roll");
		const VehicleBuyRollResult afterCd = EvaluateVehicleBuyRoll(
			miss.nextCooldownUntil + 0.1f, miss.nextCooldownUntil, Personality::HUNTER, 1.0f, 1400.0f, false, false, 1, 0.10f, 0.0f);
		Check(afterCd.allowed && !afterCd.onCooldown, "roll allowed again once cooldown expires");

		// Determinism & tactical bypasses: 1st Spawn-APC, explicit test forcing, and 0 team vehicles bought.
		const VehicleBuyRollResult apcBypass = EvaluateVehicleBuyRoll(
			105.0f, 200.0f, Personality::FLANKER, 0.0f, 600.0f, true, false, 3, 0.99f, 0.0f);
		Check(apcBypass.allowed && apcBypass.bypassed, "1st Spawn-APC bypasses buy-roll and cooldown");
		const VehicleBuyRollResult testBypass = EvaluateVehicleBuyRoll(
			105.0f, 200.0f, Personality::FLANKER, 0.0f, 600.0f, false, true, 3, 0.99f, 0.0f);
		Check(testBypass.allowed && testBypass.bypassed, "explicit test forcing bypasses buy-roll");
		const VehicleBuyRollResult zeroVehBypass = EvaluateVehicleBuyRoll(
			105.0f, 200.0f, Personality::FLANKER, 0.0f, 1200.0f, false, false, 0, 0.99f, 0.0f);
		Check(zeroVehBypass.allowed && zeroVehBypass.bypassed, "first match vehicle (0 bought) bypasses random skip");
	}

	// Wave 6: Hybrid human vehicle handover (5 s unarmed 2nd seat + instant chat command).
	{
		Check(IsUnarmedSecondSeatTankChassis(2) && IsUnarmedSecondSeatTankChassis(3) &&
			IsUnarmedSecondSeatTankChassis(5) && IsUnarmedSecondSeatTankChassis(11) &&
			IsUnarmedSecondSeatTankChassis(13), "unarmed 2nd-seat combat tanks detected");
		Check(!IsUnarmedSecondSeatTankChassis(1) && !IsUnarmedSecondSeatTankChassis(9) &&
			!IsUnarmedSecondSeatTankChassis(10), "APC and BE AFV are not unarmed 2nd-seat tanks");
		Check(!ShouldHandoverVehicleToHuman(true, false, 3, 4.5f, false),
			"4.5 s in NF Med passenger seat does not trigger 5 s handover yet");
		Check(ShouldHandoverVehicleToHuman(true, false, 3, 5.1f, false),
			"5.1 s in NF Med passenger seat triggers 5 s handover");
		Check(!ShouldHandoverVehicleToHuman(true, false, 1, 10.0f, false),
			"APC passenger seat never triggers 5 s auto-handover");
		Check(ShouldHandoverVehicleToHuman(true, false, 1, 0.2f, true),
			"chat handover works immediately in APC");
		Check(!ShouldHandoverVehicleToHuman(true, true, 3, 10.0f, true),
			"CV never hands over via tank handover helper");
		Check(IsVehicleHandoverChatCommand("drive") && IsVehicleHandoverChatCommand("get out") &&
			IsVehicleHandoverChatCommand("let me drive") && !IsVehicleHandoverChatCommand("hello"),
			"vehicle handover chat command matching");
	}

	// TODO 11: Human vehicle horn boarding (squad first, then team) & ride-along disembark.
	{
		Check(ChassisTotalSeats(0) == 4 && ChassisTotalSeats(8) == 2, "NF Jeep 4 seats, BE Jeep 2 seats");
		Check(ChassisTotalSeats(1) == 8 && ChassisTotalSeats(9) == 8, "APCs have 8 seats");
		Check(ChassisTotalSeats(10) == 4 && ChassisTotalSeats(2) == 2, "BE AFV 4 seats, NF Light 2 seats");
		Check(ChassisTotalSeats(4) == 1 && ChassisTotalSeats(12) == 1, "artillery has 1 seat (no passengers)");
		Check(ChassisTotalSeats(15) == 0 && ChassisTotalSeats(16) == 0, "CV excluded from horn boarding");

		const HornBoardCandidate cands[] = {
			{ 2, 20, false, 150.0f },  // closest teammate, different squad
			{ 3, 30, true,  900.0f },  // farther squadmate
			{ 4, 40, true,  400.0f },  // closer squadmate
			{ 5, 50, false, 300.0f },  // second teammate
			{ 6, 60, true,  1600.0f }, // squadmate out of range (> 1400)
		};
		int order[8] = {};
		const int n3 = SelectHornBoarders(cands, 5, 3, order, 8);
		Check(n3 == 3 && order[0] == 2 && order[1] == 1 && order[2] == 0,
			"horn boarding picks squadmates first (closest->farthest), then closest team bot, skips >1400 HU");
		const int n1 = SelectHornBoarders(cands, 5, 1, order, 8);
		Check(n1 == 1 && order[0] == 2, "1 free seat goes to closest squadmate over closer non-squad bot");
		Check(SelectHornBoarders(cands, 5, 0, order, 8) == 0, "0 free seats selects nobody");

		RideAlongDisembarkInput ride;
		ride.driverPresent = true;
		ride.seatedSeconds = 1.0f;
		ride.speed = 0.0f;
		ride.enemyNear = true;
		Check(RideAlongDisembarkReason(ride) == nullptr, "3 s boarding grace prevents instant re-exit");
		ride.vehicleDying = true;
		Check(std::strcmp(RideAlongDisembarkReason(ride), "dying") == 0, "dying vehicle bails immediately even in grace");
		ride.vehicleDying = false;
		ride.driverPresent = false;
		Check(std::strcmp(RideAlongDisembarkReason(ride), "no-driver") == 0, "exits immediately when driver leaves");
		ride.driverPresent = true;
		ride.seatedSeconds = 6.0f;
		ride.speed = 420.0f;
		ride.enemyNear = true;
		ride.nearHotspot = true;
		Check(RideAlongDisembarkReason(ride) == nullptr, "stays aboard while driver speeds past at 420 HU/s");
		ride.speed = 180.0f;
		Check(std::strcmp(RideAlongDisembarkReason(ride), "combat") == 0, "dismounts for close combat when slowed");
		ride.enemyNear = false;
		ride.speed = 100.0f;
		Check(std::strcmp(RideAlongDisembarkReason(ride), "hotspot") == 0, "dismounts at slowed hotspot/flag");
		ride.nearHotspot = false;
		ride.speed = 10.0f;
		ride.stationarySeconds = 9.0f;
		ride.distFromOwnCv = 800.0f;
		Check(RideAlongDisembarkReason(ride) == nullptr, "stays aboard while parked in own base waiting for crew");
		ride.distFromOwnCv = 4000.0f;
		Check(std::strcmp(RideAlongDisembarkReason(ride), "parked-front") == 0,
			"dismounts when parked >= 8 s at front away from base");

		// TODO 3.11 / 3.11a: Squad ride-along & brief pickup wait.
		SquadRideAlongInput sr;
		sr.enabled = true;
		sr.sameSquad = true;
		sr.chassis = 1; // NF APC (8 seats)
		sr.driverPresent = true;
		sr.freeSeats = 3;
		sr.dist2d = 400.0f;
		sr.vehicleSpeed = 120.0f;
		sr.hasGoal = true;
		sr.goalDist = 3500.0f;
		Check(ShouldBoardSquadVehicle(sr), "3.11 squadmate boards moving multi-seat APC with distant goal");
		SquadRideAlongInput srClose = sr;
		srClose.goalDist = 900.0f;
		Check(!ShouldBoardSquadVehicle(srClose), "3.11 does not board when already close to own objective");
		SquadRideAlongInput srSingle = sr;
		srSingle.chassis = 4; // NF Artillery (1 seat)
		Check(!ShouldBoardSquadVehicle(srSingle), "3.11 rejects single-seat artillery chassis");
		SquadRideAlongInput srBusy = sr;
		srBusy.botBusy = true;
		Check(!ShouldBoardSquadVehicle(srBusy), "3.11 skips busy engineer/order bot");
		SquadRideAlongInput srOther = sr;
		srOther.sameSquad = false;
		srOther.dist2d = 950.0f;
		Check(!ShouldBoardSquadVehicle(srOther), "3.11 non-squad bot does not proactively board normal vehicle");
		srOther.rainbowroadEarlyJeep = true;
		srOther.chassis = 0; // NF Jeep
		Check(ShouldBoardSquadVehicle(srOther), "3.11a Rainbowroad early jeep accepts teammate up to 1100 HU");

		SquadPickupWaitState sp;
		Check(sp.update(10.0f, true, true, true, 7, 450.0f) == BuddyWaitEvent::STARTED,
			"3.11a driver pauses when squadmate is approaching to board");
		Check(sp.update(13.0f, true, true, true, 7, 200.0f) == BuddyWaitEvent::NONE && sp.active,
			"3.11a keeps waiting while squadmate approaches within 5 s");
		Check(sp.update(15.5f, true, true, true, 7, 200.0f) == BuddyWaitEvent::ENDED_TIMEOUT && !sp.active,
			"3.11a times out after 5 s and sets cooldown");
		Check(sp.update(20.0f, true, true, true, 7, 200.0f) == BuddyWaitEvent::NONE && !sp.active,
			"3.11a cooldown prevents immediate re-pause");

		// TODO 75 (Wave 3B): Team-wide lane carpooling (dot >= 0.70, goal > 2000 HU, max 3 s pickup brake).
		bool dotOk = false;
		const float dotSame = ComputeDirectionDot2D(3000.0f, 0.0f, 400.0f, 0.0f, dotOk);
		Check(dotOk && dotSame > 0.999f, "TODO75-1 identical direction yields dot ~1.0");
		const float dotDiag = ComputeDirectionDot2D(3000.0f, 0.0f, 100.0f, 100.0f, dotOk);
		Check(dotOk && dotDiag >= 0.70f && dotDiag < 0.72f, "TODO75-2 45-deg heading passes dot >= 0.70 threshold");
		const float dotPerp = ComputeDirectionDot2D(3000.0f, 0.0f, 0.0f, 300.0f, dotOk);
		Check(dotOk && std::fabs(dotPerp) < 0.01f, "TODO75-3 perpendicular heading yields dot ~0");
		(void)ComputeDirectionDot2D(0.0f, 0.0f, 100.0f, 0.0f, dotOk);
		Check(!dotOk, "TODO75-4 degenerate zero direction marked invalid");

		LaneCarpoolInput lc;
		lc.enabled = true;
		lc.sameTeam = true;
		lc.chassis = 9; // BE APC (8 seats)
		lc.driverPresent = true;
		lc.freeSeats = 4;
		lc.dist2d = 520.0f;
		lc.vehicleSpeed = 380.0f;
		lc.hasGoal = true;
		lc.goalDist = 3400.0f;
		lc.hasVehicleDir = true;
		lc.directionDot = 0.78f;
		lc.vehicleGoalDist = 3000.0f;
		Check(ShouldBoardFriendlyLaneVehicle(lc),
			"TODO75-5 free teammate boards passing aligned friendly APC (dot=0.78, goal=3400)");

		LaneCarpoolInput lcBadDot = lc;
		lcBadDot.directionDot = 0.69f;
		Check(!ShouldBoardFriendlyLaneVehicle(lcBadDot),
			"TODO75-6 rejects passing vehicle with dot < 0.70");

		LaneCarpoolInput lcCloseGoal = lc;
		lcCloseGoal.goalDist = 2000.0f;
		Check(!ShouldBoardFriendlyLaneVehicle(lcCloseGoal),
			"TODO75-7 rejects boarding when own objective is <= 2000 HU");

		LaneCarpoolInput lcTooFar = lc;
		lcTooFar.dist2d = 750.0f;
		Check(!ShouldBoardFriendlyLaneVehicle(lcTooFar),
			"TODO75-8 rejects vehicle farther than 700 HU (unreachable in 3 s brake)");

		LaneCarpoolInput lcTooFast = lc;
		lcTooFast.vehicleSpeed = 720.0f;
		Check(!ShouldBoardFriendlyLaneVehicle(lcTooFast),
			"TODO75-9 rejects vehicle moving faster than 680 HU/s");

		LaneCarpoolInput lcState = lc;
		lcState.vehicleRetreating = true;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10a rejects retreating vehicle");
		lcState = lc;
		lcState.vehicleInCombat = true;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10b rejects vehicle actively in combat");
		lcState = lc;
		lcState.vehicleParkedFront = true;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10c rejects vehicle parked at front");
		lcState = lc;
		lcState.chassis = 12; // BE Artillery (1 seat)
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10d rejects single-seat artillery");
		lcState = lc;
		lcState.botBusy = true;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10e rejects busy bot");
		lcState = lc;
		lcState.enemyVisible = true;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10f rejects bot with visible enemy");
		lcState = lc;
		lcState.vehicleGoalDist = 800.0f;
		Check(!ShouldBoardFriendlyLaneVehicle(lcState), "TODO75-10g rejects vehicle with short local move < 1200 HU");

		// Max 3 s pickup brake for lane-carpooler via SquadPickupWaitState.
		SquadPickupWaitState cpWait;
		Check(cpWait.update(50.0f, true, true, true, 14, 480.0f,
			kLaneCarpoolPickupMaxWaitSeconds, kLaneCarpoolPickupCooldownSeconds) == BuddyWaitEvent::STARTED,
			"TODO75-11 driver starts brief pickup brake for approaching lane-carpooler");
		Check(cpWait.update(52.5f, true, true, true, 14, 180.0f,
			kLaneCarpoolPickupMaxWaitSeconds, kLaneCarpoolPickupCooldownSeconds) == BuddyWaitEvent::NONE && cpWait.active,
			"TODO75-12 driver stays braked at 2.5 s (< 3 s)");
		Check(cpWait.update(53.1f, true, true, true, 14, 150.0f,
			kLaneCarpoolPickupMaxWaitSeconds, kLaneCarpoolPickupCooldownSeconds) == BuddyWaitEvent::ENDED_TIMEOUT && !cpWait.active,
			"TODO75-13 lane-carpool pickup brake strictly caps at 3.0 s and sets cooldown");
		Check(cpWait.update(60.0f, true, true, true, 14, 150.0f,
			kLaneCarpoolPickupMaxWaitSeconds, kLaneCarpoolPickupCooldownSeconds) == BuddyWaitEvent::NONE && !cpWait.active,
			"TODO75-14 pickup cooldown blocks repeated immediate re-braking");

		// Near-goal & diverged disembark checks.
		Check(LaneCarpoolDisembarkReason(700.0f, 700.0f, 2.0f, 0.9f, 200.0f) == nullptr,
			"TODO75-15a respects 3 s boarding grace before disembarking");
		Check(std::strcmp(LaneCarpoolDisembarkReason(700.0f, 700.0f, 4.0f, 0.9f, 200.0f), "near-goal") == 0,
			"TODO75-15b disembarks cleanly upon reaching <= 850 HU of own objective");
		Check(std::strcmp(LaneCarpoolDisembarkReason(2100.0f, 1500.0f, 6.0f, 0.2f, 200.0f), "diverged") == 0,
			"TODO75-15c disembarks if vehicle diverges > 450 HU past closest approach");
		Check(std::strcmp(LaneCarpoolDisembarkReason(2500.0f, 2500.0f, 6.0f, -0.4f, 220.0f), "diverged") == 0,
			"TODO75-15d disembarks if vehicle turns away from objective (dot < 0)");
		Check(LaneCarpoolDisembarkReason(2200.0f, 2200.0f, 6.0f, 0.85f, 300.0f) == nullptr,
			"TODO75-15e stays seated while making aligned progress toward objective");
	}

	// TODO 14: Commander RTS camera position stepper.
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		ComputeCommanderCameraStep(0.0f, 0.0f, -80000.0f, true, 1200.0f, -5000.0f, -200.0f, 0.0f, false, 0.05f, x, y, z);
		Check(std::fabs(x - 1200.0f) < 1.0f && std::fabs(y - (-5000.0f)) < 1.0f && std::fabs(z - 450.0f) < 1.0f,
			"snaps immediately out of map origin / void to focus + 650 Z");
		ComputeCommanderCameraStep(1200.0f, -5000.0f, 450.0f, true, 2200.0f, -5000.0f, -200.0f, 0.0f, false, 0.05f, x, y, z);
		Check(x > 1250.0f && x < 1260.0f && std::fabs(z - 450.0f) < 1.0f,
			"smoothly pans 55 HU over 0.05 s toward nearby focus");
		ComputeCommanderCameraStep(1200.0f, -5000.0f, 450.0f, true, 1200.0f, -5000.0f, -200.0f, 200.0f, true, 0.05f, x, y, z);
		Check(std::fabs(z - 136.0f) < 1.0f, "clamps camera below ceiling brush with 64 HU margin");
		ComputeCommanderCameraStep(1200.0f, -5000.0f, 450.0f, true, 9000.0f, 3000.0f, 100.0f, 0.0f, false, 0.05f, x, y, z);
		Check(std::fabs(x - 9000.0f) < 1.0f && std::fabs(y - 3000.0f) < 1.0f && std::fabs(z - 750.0f) < 1.0f,
			"jumps directly when focus is > 4500 HU away (minimap click)");
	}

	// Etappe C2 (Teil-Commit 2): Sector prefix stripping, chat tick debouncing & epoch-guarded comm kick-votes.
	{
		// 1. Empires map-sector prefixes like (A4), (C3), (B12), (D-4), [A4] stripped cleanly.
		Check(NormalizeChatCommand("(A4) ammo") == "ammo", "C2-CHAT-1 strips (A4) prefix before ammo");
		Check(NormalizeChatCommand("\"(C3): !sl\"") == "!sl", "C2-CHAT-2 strips quoted (C3): prefix before !sl");
		Check(NormalizeChatCommand("(B12) - revive") == "revive", "C2-CHAT-3 strips (B12) - prefix");
		Check(NormalizeChatCommand("[D-4] Need Ammo") == "need ammo", "C2-CHAT-4 strips [D-4] prefix and lowercases");
		Check(NormalizeChatCommand("(A4)").empty(), "C2-CHAT-5 bare sector prefix normalizes empty");
		Check(NormalizeChatCommand("(hello) ammo") == "(hello) ammo", "C2-CHAT-6 non-sector parenthetical untouched");
		Check(NormalizeChatCommand("(123) ammo") == "(123) ammo", "C2-CHAT-7 digits-only parenthetical untouched");
		Check(NormalizeChatCommand("(A) ammo") == "(a) ammo", "C2-CHAT-8 letter-only parenthetical untouched");
		Check(IsVehicleHandoverChatCommand("(A4) drive") &&
			IsVehicleHandoverChatCommand("\"(C3) Let me drive\"") &&
			!IsVehicleHandoverChatCommand("(hello) drive"),
			"C2-CHAT-9 vehicle handover command accepts sector prefixes and rejects non-sector prefixes");

		// 2. Chat dispatch debouncer deduplicates same-tick / minimal-window forwarding duplicates.
		ChatDispatchDebouncer db;
		Check(db.shouldAccept(7, "squad:revive", 500, 10.00f), "C2-DEDUPE-1 first dispatch accepted");
		Check(!db.shouldAccept(7, "squad:revive", 500, 10.00f), "C2-DEDUPE-2 identical same-tick dispatch suppressed");
		Check(!db.shouldAccept(7, "squad:revive", 501, 10.05f), "C2-DEDUPE-3 forwarding dispatch inside minimal window suppressed");
		Check(db.shouldAccept(7, "ammo", 500, 10.00f), "C2-DEDUPE-4 different command by same sender on same tick accepted");
		Check(db.shouldAccept(8, "squad:revive", 500, 10.00f), "C2-DEDUPE-5 same command by different sender on same tick accepted");
		Check(db.shouldAccept(7, "squad:revive", 520, 10.25f), "C2-DEDUPE-6 same command accepted after debounce window");
		Check(db.shouldAccept(7, "squad:revive", 10, 1.00f), "C2-DEDUPE-7 map-change tick/time rollback accepted cleanly");
		db.reset();
		Check(db.shouldAccept(7, "squad:revive", 10, 1.00f), "C2-DEDUPE-8 reset clears debouncer history");

		// 3. Epoch-guarded Commander kick-vote tracker.
		CommanderKickVoteTracker kv;
		std::uint64_t bot1Token = 0;
		std::uint64_t bot2Token = 0;
		// No commander seated -> votes ignored.
		Check(!kv.recordHumanVote(101, 0, 2, 10.0f) && kv.count == 0,
			"C2-KICK-1 kick vote ignored when no commander is seated");
		// 1 of 3 humans votes against Commander 10 -> not yet majority.
		Check(!kv.recordHumanVote(101, 10, 3, 20.0f) && kv.count == 1 && kv.commanderUserId == 10,
			"C2-KICK-2 1/3 human vote recorded without triggering yet");
		// Same human voting twice does not double-count.
		Check(!kv.recordHumanVote(101, 10, 3, 21.0f) && kv.count == 1,
			"C2-KICK-3 duplicate vote from same human ignored");
		// 2nd human votes against Commander 10 -> 2/3 >= 50% triggers bot follow-vote!
		Check(kv.recordHumanVote(102, 10, 3, 22.0f) && kv.isHoldoffActive(22.0f),
			"C2-KICK-4 2/3 human votes triggers bot follow-vote wave");
		Check(kv.shouldBotFollowVote(bot1Token, 10, 23.0f),
			"C2-KICK-5 bot1 follows kick vote once for Commander 10");
		Check(!kv.shouldBotFollowVote(bot1Token, 10, 23.5f),
			"C2-KICK-6 bot1 does not double-vote in same wave");
		// Commander 10 leaves the CV -> seat epoch bumps, votes & in-flight bot follow cancel immediately!
		const std::uint64_t epochBeforeLeave = kv.seatEpoch;
		Check(!kv.shouldBotFollowVote(bot2Token, 0, 24.0f) &&
			kv.seatEpoch > epochBeforeLeave && kv.count == 0 && kv.commanderUserId == 0,
			"C2-KICK-7 leaving CV expires prior votes and cancels in-flight bot follow immediately");
		// Holdoff stays active briefly so auto-commander does not instantly jump back in.
		Check(kv.isHoldoffActive(24.0f), "C2-KICK-8 auto-commander holdoff persists briefly after vote-out");
		// New Commander 20 enters CV -> fresh seat epoch; 1/3 vote does NOT inherit old votes from Commander 10!
		Check(!kv.recordHumanVote(103, 20, 3, 26.0f) && kv.count == 1 && kv.commanderUserId == 20,
			"C2-KICK-9 new Commander 20 starts with clean vote slate (no carryover from Commander 10)");
		// 2nd fresh human vote against Commander 20 triggers cleanly even within old Commander 10's holdoff!
		Check(kv.recordHumanVote(101, 20, 3, 27.0f),
			"C2-KICK-10 fresh >=50% votes against new Commander 20 works in its new seat epoch");
		// Direct swap Commander 20 -> Commander 30 immediately cancels pending bot vote for Commander 20!
		Check(!kv.shouldBotFollowVote(bot2Token, 30, 28.0f) && kv.count == 0 && kv.commanderUserId == 30,
			"C2-KICK-11 direct commander swap 20->30 immediately cancels pending bot follow-votes");
		// Re-entering same Commander 30 after vacancy (30 -> 0 -> 30) starts a fresh seat epoch.
		Check(!kv.recordHumanVote(101, 30, 3, 30.0f) && kv.count == 1, "C2-KICK-12a vote recorded for Commander 30");
		Check(kv.syncCommander(0, 31.0f) && kv.count == 0, "C2-KICK-12b Commander 30 leaves CV");
		Check(kv.syncCommander(30, 32.0f) && kv.count == 0, "C2-KICK-12c Commander 30 re-enters in fresh seat epoch");
	}

	if (g_failures == 0)
		std::printf("human feel tests PASS\n");
	return g_failures == 0 ? 0 : 1;
}
