// Offline unit tests for bot_empires_priority.h (TODO 9.2 priority tiers).
#include "bot_empires_priority.h"

#include <cstdio>

namespace
{
int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}
} // namespace

int main()
{
	using namespace EmpiresPriority;
	// Building tiers.
	Expect(BuildingTier("emp_building_radar", false, false) == TIER_CORE, "radar is core");
	Expect(BuildingTier("emp_building_refinery", false, false) == TIER_CORE, "refinery is core");
	Expect(BuildingTier("emp_building_vehiclefactory", false, false) == TIER_CORE, "factory is core");
	Expect(BuildingTier("emp_building_barracks", true, false) == TIER_CORE, "first barracks is core");
	Expect(BuildingTier("emp_building_barracks", false, false) == TIER_FRONT, "second barracks is forward");
	Expect(BuildingTier("emp_building_repairstation", false, false) == TIER_FRONT, "repair pad is front");
	Expect(BuildingTier("emp_building_armory", false, false) == TIER_FRONT, "armory is front");
	Expect(BuildingTier("emp_building_radar", false, true) == TIER_FRONT, "damaged core repair is front");
	Expect(BuildingTier("emp_building_mgturret", false, false) == TIER_COMFORT, "MG turret is comfort");
	Expect(BuildingTier("emp_building_mlturret", false, false) == TIER_COMFORT, "ML turret is comfort");
	Expect(BuildingTier("emp_eng_map_brush", false, false) == TIER_MAP, "map ramp is map play");
	Expect(BuildingTier("emp_building_nf_wall_eng", false, false) == TIER_COMFORT, "engineer deployable is comfort");
	Expect(BuildingTier(nullptr, false, false) == TIER_MAP, "unknown is map play");

	// Preemption: higher tier interrupts lower, never equal or higher, never a non-interruptible job.
	const Job idle;
	const Job wall{TIER_COMFORT, true};
	const Job turretPlacing{TIER_COMFORT, false};
	const Job forward{TIER_FRONT, true};
	const Job radar{TIER_CORE, true};
	Expect(Preempts(TIER_COMFORT, idle), "idle takes anything");
	Expect(Preempts(TIER_CORE, wall), "radar preempts a wall (run 133129: NF radar 922 s unaccepted)");
	Expect(Preempts(TIER_FRONT, wall), "repair pad preempts a wall (run 133129: BE pad given up)");
	Expect(Preempts(TIER_CORE, forward), "core preempts forward barracks");
	Expect(!Preempts(TIER_FRONT, radar), "pad does not preempt the radar");
	Expect(!Preempts(TIER_CORE, radar), "equal tier does not preempt");
	Expect(!Preempts(TIER_CORE, turretPlacing), "a running placement finishes");
	Expect(!Preempts(TIER_COMFORT, wall), "a turret does not preempt a wall");

	// Candidate order: idle first, then lowest-priority job, then distance.
	Expect(BetterCandidate(idle, 5000.0f, wall, 100.0f), "idle engineer before a busy one");
	Expect(BetterCandidate(wall, 5000.0f, forward, 100.0f), "wall builder before forward-barracks builder");
	Expect(BetterCandidate(wall, 100.0f, wall, 200.0f), "same tier: nearer first");
	Expect(!BetterCandidate(wall, 300.0f, wall, 200.0f), "same tier: farther later");

	// Near-first order (Canyon 120448: refinery to an idle engineer 9584 HU away, wall builder beside it).
	Expect(BetterCandidateNear(wall, 500.0f, idle, 9584.0f, 2500.0f), "wall builder beside the building before a far idle one");
	Expect(BetterCandidateNear(idle, 2000.0f, wall, 500.0f, 2500.0f), "idle engineer wins when only a little farther");
	Expect(BetterCandidateNear(wall, 500.0f, forward, 400.0f, 2500.0f), "lower job still preferred at similar distance");
	Expect(BetterCandidateNear(idle, 5000.0f, wall, 100.0f, 0.0f), "slack 0 keeps the old order");
	Expect(!BetterCandidateNear(idle, 1000.0f, idle, 1000.0f, 2500.0f), "equal candidates: irreflexive");

	// Escalation: tier 1/2 never given up.
	Expect(NeverGiveUp(TIER_CORE) && NeverGiveUp(TIER_FRONT), "core and front are retried");
	Expect(!NeverGiveUp(TIER_COMFORT) && !NeverGiveUp(TIER_MAP), "lower tiers may be given up");

	// Wave 2: strict human commander order priority & discipline.
	Expect(IsStrictHumanOrder(true, kOrderMove, false), "human move is strict");
	Expect(IsStrictHumanOrder(true, kOrderAttackLocation, false), "human attack location is strict");
	Expect(IsStrictHumanOrder(true, kOrderAttackTarget, false), "human attack target is strict");
	Expect(IsStrictHumanOrder(true, kOrderGuard, false), "human guard is strict");
	Expect(!IsStrictHumanOrder(true, kOrderCancel, false), "cancel (0) is not an active order");
	Expect(!IsStrictHumanOrder(true, kOrderAttackLocation, true), "bot commander's own sector order is not human-strict");
	Expect(!IsStrictHumanOrder(false, kOrderMove, false), "cvar off disables strict human order");
	Expect(HumanOrderSuppressesSideTasks(true) && !HumanOrderSuppressesSideTasks(false),
		"strict human order suppresses side detours");
	Expect(!HumanOrderAllowsDeconstruct(true, kOrderMove),
		"Etappe 3b: human move aborts autonomous wreck/wall deconstruction");
	Expect(!HumanOrderAllowsDeconstruct(true, kOrderGuard),
		"Etappe 3b: human guard aborts autonomous wreck/wall deconstruction");
	Expect(HumanOrderAllowsDeconstruct(true, kOrderAttackTarget),
		"Etappe 3b: human attack-target keeps ordered wall/structure/carcass deconstruction");
	Expect(HumanOrderAllowsDeconstruct(true, kOrderAttackLocation),
		"Etappe 3b: human attack-location keeps ordered wall-breach deconstruction");
	Expect(HumanOrderAllowsDeconstruct(false, kOrderMove),
		"Etappe 3b: non-strict order does not force-abort deconstruction");
	Expect(!HumanOrderAllowsSkirmishPause(true, kOrderMove, false),
		"human move marches without pausing for ranged skirmish");
	Expect(HumanOrderAllowsSkirmishPause(true, kOrderMove, true),
		"inside move anchor local skirmish is allowed");
	Expect(!HumanOrderAllowsSkirmishPause(true, kOrderGuard, false),
		"human guard marches into leash before skirmishing");
	Expect(HumanOrderAllowsSkirmishPause(true, kOrderGuard, true),
		"inside guard leash local skirmish is allowed");
	Expect(!HumanOrderAllowsRpgVehicleInterrupt(true, kOrderMove, 0, 55),
		"grenadier_rpg_vehicle_priority does not interrupt human move");
	Expect(!HumanOrderAllowsRpgVehicleInterrupt(true, kOrderAttackTarget, 42, 55),
		"grenadier_rpg_vehicle_priority does not break off ordered target 42 for vehicle 55");
	Expect(HumanOrderAllowsRpgVehicleInterrupt(true, kOrderAttackTarget, 55, 55),
		"attack-target on vehicle 55 allows RPG on vehicle 55");
	Expect(HumanOrderAllowsRpgVehicleInterrupt(false, kOrderMove, 0, 55),
		"non-strict order still allows RPG vehicle interrupt");
	Expect(!ShouldGuardLeashBlockChase(true, 200.0f, 450.0f), "within 500 HU guard leash: engage");
	Expect(ShouldGuardLeashBlockChase(true, 200.0f, 620.0f), "enemy beyond 500 HU guard leash: do not chase");
	Expect(ShouldGuardLeashBlockChase(true, 550.0f, 300.0f), "bot outside 500 HU guard leash: return first");
	Expect(!ShouldGuardLeashBlockChase(false, 800.0f, 900.0f), "no guard order: chase allowed");
	Expect(!CanClassBreakStructure(0, false) && !CanClassBreakStructure(1, false),
		"scouts and riflemen never shoot bullets at buildings/walls");
	Expect(CanClassBreakStructure(2, false) && CanClassBreakStructure(3, false) && CanClassBreakStructure(1, true),
		"grenadiers, engineers and vehicles break structures");

	// Wave 4: Squadleader orders & target-type differentiated Guard/Follow leash.
	Expect(IsStrictHumanOrder(true, kOrderAttackLocation, true, false, true),
		"squadleader order (+0x152d=1) stays strict even if location matched bot commander's old sector");
	Expect(IsStrictHumanOrder(true, kOrderGuard, false, false, true),
		"squadleader guard-on-self is strict");
	Expect(!IsStrictHumanOrder(true, kOrderCancel, false, false, true),
		"squadleader cancel (0) is not an active strict order");
	const GuardLeashProfile bldProfile = LeashProfileForGuardTarget(GuardTargetKind::BUILDING_OR_LOCATION);
	const GuardLeashProfile infProfile = LeashProfileForGuardTarget(GuardTargetKind::HUMAN_INFANTRY);
	const GuardLeashProfile vehProfile = LeashProfileForGuardTarget(GuardTargetKind::VEHICLE);
	Expect(bldProfile.followTriggerDist == 500.0f && bldProfile.combatLeashRadius == 500.0f,
		"building/location guard keeps 500 HU leash");
	Expect(infProfile.followTriggerDist >= 230.0f && infProfile.followTriggerDist <= 250.0f &&
		infProfile.combatLeashRadius < 300.0f,
		"human infantry guard/follow triggers tight re-close at 230-250 HU");
	Expect(vehProfile.followTriggerDist >= 350.0f && vehProfile.followTriggerDist <= 420.0f &&
		vehProfile.combatLeashRadius >= 350.0f && vehProfile.combatLeashRadius <= 420.0f,
		"vehicle guard/follow keeps 350-420 HU anti-run-over margin");
	for (int slot = 1; slot <= 4; ++slot)
	{
		float back = 0.0f, side = 0.0f;
		ComputeGuardFollowOffset(GuardTargetKind::HUMAN_INFANTRY, slot, back, side);
		const float rInf = std::hypot(back, side);
		Expect(back >= 100.0f && rInf >= 140.0f && rInf <= 210.0f,
			"human infantry formation offset sits 140-210 HU behind/flanking without blocking");
		ComputeGuardFollowOffset(GuardTargetKind::VEHICLE, slot, back, side);
		const float rVeh = std::hypot(back, side);
		Expect(back >= 200.0f && rVeh >= 350.0f && rVeh <= 420.0f,
			"vehicle formation offset sits 350-420 HU behind/flanking against run-over");
	}

	// Wave 4: Infantry sprint decision (hysteresis, Scout-Stun forced, human catch-up, combat release).
	{
		InfantrySprintInput s;
		s.enabled = true;
		s.movingForward = true;
		s.stamina = 70.0f;
		s.goalDist = 2000.0f;
		s.minWalkDist = 1200.0f;
		Expect(DecideInfantrySprint(s), "long walk with 70 stamina starts sprint");
		s.stamina = 50.0f;
		Expect(!DecideInfantrySprint(s), "below 60 stamina does not start normal sprint");
		s.currentlySprinting = true;
		Expect(DecideInfantrySprint(s), "already sprinting continues at 50 stamina");
		s.stamina = 25.0f;
		Expect(!DecideInfantrySprint(s), "normal sprint stops at 25 stamina reserve");

		// Enemy in view or combat action drops sprint immediately.
		s.stamina = 90.0f;
		s.enemyInView = true;
		Expect(!DecideInfantrySprint(s), "enemy in view stops sprint immediately");
		s.enemyInView = false;
		s.combatBlocking = true;
		Expect(!DecideInfantrySprint(s), "firing/reloading/ducking stops sprint immediately");
		s.combatBlocking = false;
		s.movingForward = false;
		Expect(!DecideInfantrySprint(s), "not moving forward stops sprint");

		// Forced sprint (Scout-Stun closing on vehicle) works even with recentEnemy & low stamina > 8.
		s.movingForward = true;
		s.forced = true;
		s.recentEnemy = true;
		s.goalDist = 300.0f;
		s.currentlySprinting = false;
		s.stamina = 20.0f;
		Expect(DecideInfantrySprint(s), "forced Scout-Stun sprint starts at 20 stamina");
		s.currentlySprinting = true;
		s.stamina = 9.0f;
		Expect(DecideInfantrySprint(s), "forced sprint continues above 8 stamina (> 7.5 binary floor)");
		s.stamina = 7.5f;
		Expect(!DecideInfantrySprint(s), "forced sprint stops before binary 7.5 empty floor");

		// Human squadleader / guard catch-up sprints from > 450 HU even below 1200 HU minWalkDist.
		s.forced = false;
		s.recentEnemy = false;
		s.catchingUpToHuman = true;
		s.currentlySprinting = false;
		s.stamina = 75.0f;
		s.goalDist = 520.0f;
		Expect(DecideInfantrySprint(s), "human catch-up sprints above 450 HU");
		s.goalDist = 300.0f;
		Expect(!DecideInfantrySprint(s), "within 450 HU of human does not waste stamina sprinting");

		// Etappe B1 (3/3): Under-fire building cover relocation sprints even with enemyInView & short distance.
		s.catchingUpToHuman = false;
		s.coverRelocationSprint = true;
		s.enemyInView = true;
		s.recentEnemy = true;
		s.combatBlocking = false;
		s.movingForward = true;
		s.currentlySprinting = false;
		s.goalDist = 240.0f;
		s.stamina = 22.0f;
		Expect(DecideInfantrySprint(s), "cover relocation sprint runs even with enemyInView");
		s.combatBlocking = true;
		Expect(!DecideInfantrySprint(s), "cover relocation sprint still yields if firing/ducking");
		s.combatBlocking = false;
		s.movingForward = false;
		Expect(!DecideInfantrySprint(s), "cover relocation sprint stops cleanly on arrival");
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("priority tests PASS\n");
	return 0;
}
