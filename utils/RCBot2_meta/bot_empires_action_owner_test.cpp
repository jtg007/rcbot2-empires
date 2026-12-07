// Offline unit tests for bot_empires_action_owner.h (scripts/run_action_owner_tests.sh).
#include "bot_empires_action_owner.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace EmpiresActionArbitration;
using namespace EmpiresActionButtons;

static void testIdleAndBasicPriority()
{
	StateSnapshot idle;
	const EvaluationResult r0 = Evaluate(idle);
	assert(r0.owner == EmpiresActionOwner::NONE);
	assert(!r0.hasConflict);
	assert(r0.activeCount == 0);
	assert(!r0.capabilities.ownsMovement);
	assert(r0.capabilities.allowsFootWeapons);
	assert(!r0.capabilities.requiresPrecisionPitch);

	// Dead bot reports NONE without conflicts even if stale flags remain set.
	StateSnapshot dead;
	dead.alive = false;
	dead.vehicleOwnsBot = true;
	dead.commanderMoveActive = true;
	const EvaluationResult rd = Evaluate(dead);
	assert(rd.owner == EmpiresActionOwner::NONE);
	assert(!rd.hasConflict);

	// Pregame freeze is an external gate and takes highest precedence without AI conflict.
	StateSnapshot freeze;
	freeze.pregameFreeze = true;
	freeze.commanderMoveActive = true;
	const EvaluationResult rf = Evaluate(freeze);
	assert(rf.owner == EmpiresActionOwner::PREGAME_FREEZE);
	assert(!rf.hasConflict);
	assert(rf.capabilities.allowedButtonsMask == 0u);
	assert(rf.capabilities.blockedButtonsMask == kAllTracked);
}

static void testCommanderMoveEnemyFireAndLadder()
{
	StateSnapshot s;
	s.commanderMoveActive = true;
	s.orderMoveFireEnabled = true;
	s.enemyVisible = true;
	s.combatEngaged = true;
	s.onLadder = true;

	const EvaluationResult r = Evaluate(s);
	assert(r.owner == EmpiresActionOwner::COMMANDER_MOVE);
	assert(!r.hasConflict); // foot combat firing on the move is NOT a multi-owner conflict
	assert(r.capabilities.ownsMovement);
	assert(r.capabilities.allowsFootWeapons);
	assert(!r.capabilities.requiresPrecisionPitch);
	assert((r.capabilities.allowedButtonsMask & kAttack) != 0u);
	assert((r.capabilities.allowedButtonsMask & kLadderMove) == kLadderMove);
	assert((r.capabilities.blockedButtonsMask & kLadderMove) == 0u);

	// Clobber check: stripping IN_FORWARD on a ladder MUST trigger ladder-btn-stripped.
	CmdSnapshot before;
	before.buttons = kForward | kAttack;
	before.forwardmove = 320.0f;
	CmdSnapshot after = before;
	after.buttons = kAttack; // IN_FORWARD stripped!
	const CmdClobberResult cLadder = EvaluateCmdClobber(r, s, before, after);
	assert(cLadder.detected);
	assert(cLadder.ladderStripped);
	assert(std::strcmp(cLadder.reason, "ladder-btn-stripped") == 0);

	// Clobber check: stripping IN_ATTACK with visible enemy while marching MUST trigger attack-stripped.
	CmdSnapshot afterNoFire = before;
	afterNoFire.buttons = kForward; // IN_ATTACK stripped!
	const CmdClobberResult cFire = EvaluateCmdClobber(r, s, before, afterNoFire);
	assert(cFire.detected);
	assert(cFire.attackStrippedWithEnemy);
	assert(std::strcmp(cFire.reason, "attack-stripped") == 0);

	// When orderMoveFire is OFF, capabilities disallow foot weapons, but stripping IN_ATTACK
	// when foot combat actually pressed it against a visible enemy still surfaces as attack-stripped.
	s.orderMoveFireEnabled = false;
	const EvaluationResult rNoFire = Evaluate(s);
	assert(!rNoFire.capabilities.allowsFootWeapons);
	assert((rNoFire.capabilities.allowedButtonsMask & kAttack) == 0u);
	assert((rNoFire.capabilities.allowedButtonsMask & kLadderMove) == kLadderMove);
	const CmdClobberResult cFire2 = EvaluateCmdClobber(rNoFire, s, before, afterNoFire);
	assert(cFire2.detected);
	assert(cFire2.attackStrippedWithEnemy);
}

static void testDeployableAndKitPrecisionPitch()
{
	// Walking to deploy spot (stage 1): can shoot back, no precision pitch needed yet.
	StateSnapshot walk;
	walk.deployStage = 1;
	const EvaluationResult rw = Evaluate(walk);
	assert(rw.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);
	assert(!rw.hasConflict);
	assert(rw.capabilities.allowsFootWeapons);
	assert(!rw.capabilities.requiresPrecisionPitch);

	// Placing wall/camera on ground (stage >= 2): precision pitch required (disables freezePitch),
	// normal foot weapons suppressed so handleWeapons doesn't release kit IN_ATTACK.
	StateSnapshot place;
	place.deployStage = 2;
	const EvaluationResult rp = Evaluate(place);
	assert(rp.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);
	assert(!rp.hasConflict);
	assert(!rp.capabilities.allowsFootWeapons);
	assert(rp.capabilities.requiresPrecisionPitch);
	assert((rp.capabilities.allowedButtonsMask & kAttack) != 0u);

	// Same transition for BUILD_ASSIGNMENT (walk stage 1 vs weld stage 2) and AMMO_CRATE_PLACE.
	StateSnapshot bWalk;
	bWalk.buildAssignStage = 1;
	assert(Evaluate(bWalk).capabilities.allowsFootWeapons);
	assert(!Evaluate(bWalk).capabilities.requiresPrecisionPitch);

	StateSnapshot bWork;
	bWork.buildAssignStage = 2;
	bWork.engineerRepairActionActive = true; // intentional child welding pulse -> NO conflict!
	const EvaluationResult rbw = Evaluate(bWork);
	assert(rbw.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(!rbw.hasConflict);
	assert(!rbw.capabilities.allowsFootWeapons);
	assert(rbw.capabilities.requiresPrecisionPitch);

	StateSnapshot crateWalk;
	crateWalk.ammoCrateStage = 1;
	assert(Evaluate(crateWalk).capabilities.allowsFootWeapons);
	assert(!Evaluate(crateWalk).capabilities.requiresPrecisionPitch);

	StateSnapshot cratePlace;
	cratePlace.ammoCrateStage = 3;
	const EvaluationResult rcp = Evaluate(cratePlace);
	assert(!rcp.capabilities.allowsFootWeapons);
	assert(rcp.capabilities.requiresPrecisionPitch);
}

static void testParentChildSubsumptionNoFalseConflicts()
{
	// 1) Barracks repair driving engineer repair action -> single owner BARRACKS_REPAIR.
	StateSnapshot br;
	br.barracksRepairActive = true;
	br.engineerRepairActionActive = true;
	const EvaluationResult rbr = Evaluate(br);
	assert(rbr.owner == EmpiresActionOwner::BARRACKS_REPAIR);
	assert(!rbr.hasConflict);
	assert(rbr.capabilities.requiresPrecisionPitch);

	// 2) Turret refinery driving engineer build + repair action -> single owner TURRET_REFINERY.
	StateSnapshot tr;
	tr.turretRefineryActive = true;
	tr.engineerBuildActionActive = true;
	tr.engineerRepairActionActive = true;
	const EvaluationResult rtr = Evaluate(tr);
	assert(rtr.owner == EmpiresActionOwner::TURRET_REFINERY);
	assert(!rtr.hasConflict);

	// 3) Commander seated (stage 4) driving CV (m_vehicle.commanderCV) -> unified VEHICLE owner.
	StateSnapshot cvDrive;
	cvDrive.commanderEntryStage = 4;
	cvDrive.vehicleOwnsBot = true;
	cvDrive.vehicleCommanderCV = true;
	cvDrive.inVehicle = true;
	const EvaluationResult rcv = Evaluate(cvDrive);
	assert(rcv.owner == EmpiresActionOwner::VEHICLE);
	assert(!rcv.hasConflict);

	// 4) Vehicle repair assist driving engineer repair action -> single owner VEHICLE.
	StateSnapshot vRep;
	vRep.vehicleOwnsBot = true;
	vRep.vehicleRepairAssist = true;
	vRep.engineerRepairActionActive = true;
	const EvaluationResult rvr = Evaluate(vRep);
	assert(rvr.owner == EmpiresActionOwner::VEHICLE);
	assert(!rvr.hasConflict);
	assert(rvr.capabilities.requiresPrecisionPitch);
}

static void testMultiOwnerConflictsAndDeterministicWinner()
{
	// Conflict 1: BUILD_ASSIGNMENT + DEPLOYABLE_PLACE -> BUILD_ASSIGNMENT wins, conflict=true.
	StateSnapshot c1;
	c1.buildAssignStage = 2;
	c1.deployStage = 2;
	const EvaluationResult r1 = Evaluate(c1);
	assert(r1.hasConflict);
	assert(r1.activeCount == 2);
	assert(r1.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(r1.secondaryOwner == EmpiresActionOwner::DEPLOYABLE_PLACE);
	char buf[128] = {};
	FormatOwnerMask(r1.activeMask, buf, sizeof(buf));
	assert(std::strcmp(buf, "build_assignment+deployable_place") == 0);

	// Conflict 2: COMMANDER_MOVE + SKIRMISH_COMBAT (skirmish forgot to pause order!).
	StateSnapshot c2;
	c2.commanderMoveActive = true;
	c2.skirmishPhase = 1;
	const EvaluationResult r2 = Evaluate(c2);
	assert(r2.hasConflict);
	assert(r2.owner == EmpiresActionOwner::COMMANDER_MOVE);
	assert(r2.secondaryOwner == EmpiresActionOwner::SKIRMISH_COMBAT);

	// Conflict 3: VEHICLE (driving, NOT repair assist) + stale ENGINEER_REPAIR + COVER.
	StateSnapshot c3;
	c3.vehicleOwnsBot = true;
	c3.inVehicle = true;
	c3.engineerRepairActionActive = true;
	c3.coverScheduleActive = true;
	const EvaluationResult r3 = Evaluate(c3);
	assert(r3.hasConflict);
	assert(r3.activeCount == 3);
	assert(r3.owner == EmpiresActionOwner::VEHICLE);
	assert(r3.secondaryOwner == EmpiresActionOwner::ENGINEER_REPAIR);
}

static void testCmdClobberDetectionAndRateLimiting()
{
	// Seated vehicle: normal throttle/view rewrite is NOT flagged, but leaked foot IN_ATTACK IS flagged.
	StateSnapshot veh;
	veh.vehicleOwnsBot = true;
	veh.inVehicle = true;
	veh.enemyVisible = true;
	const EvaluationResult rv = Evaluate(veh);

	CmdSnapshot vBefore;
	vBefore.forwardmove = 0.0f;
	vBefore.yaw = 10.0f;
	CmdSnapshot vAfter;
	vAfter.forwardmove = 400.0f;
	vAfter.yaw = 95.0f;
	assert(!EvaluateCmdClobber(rv, veh, vBefore, vAfter).detected);

	vBefore.buttons = kAttack;
	vAfter.buttons = 0u;
	const CmdClobberResult vLeak = EvaluateCmdClobber(rv, veh, vBefore, vAfter);
	assert(vLeak.detected);
	assert(vLeak.attackStrippedWithEnemy);
	assert(std::strcmp(vLeak.reason, "seated-foot-btn-leak") == 0);

	// Foot action: movement zeroed and view overridden in alterOutgoingUserCmd.
	StateSnapshot mortar;
	mortar.mortarActionActive = true;
	const EvaluationResult rm = Evaluate(mortar);
	CmdSnapshot mBefore;
	mBefore.forwardmove = 250.0f;
	mBefore.pitch = 0.0f;
	mBefore.yaw = 0.0f;
	CmdSnapshot mAfter;
	mAfter.forwardmove = 0.0f;
	mAfter.pitch = -45.0f;
	mAfter.yaw = 0.0f;
	const CmdClobberResult cm = EvaluateCmdClobber(rm, mortar, mBefore, mAfter);
	assert(cm.detected);
	assert(cm.moveZeroed);
	assert(cm.viewOverridden);
	assert(std::strcmp(cm.reason, "move-zeroed") == 0);

	// Off-ladder COMMANDER_MOVE stripping IN_FORWARD + routine IN_SPEED release is NOT a clobber.
	StateSnapshot march;
	march.commanderMoveActive = true;
	march.onLadder = false;
	const EvaluationResult rmarch = Evaluate(march);
	CmdSnapshot marchBefore;
	marchBefore.forwardmove = 320.0f;
	marchBefore.buttons = kForward | kSpeed;
	CmdSnapshot marchAfter = marchBefore;
	marchAfter.buttons = 0u;
	assert(!EvaluateCmdClobber(rmarch, march, marchBefore, marchAfter).detected);

	// Rate-limiting: first event emits, identical within repeat window suppresses, changed after min interval emits.
	ShadowDiagState st;
	unsigned suppressed = 99u;
	assert(ShouldEmitConflictDiag(st, 10.0f, 0x12u, suppressed));
	assert(suppressed == 0u);
	assert(!ShouldEmitConflictDiag(st, 10.5f, 0x12u, suppressed));
	assert(!ShouldEmitConflictDiag(st, 14.9f, 0x12u, suppressed));
	assert(ShouldEmitConflictDiag(st, 15.0f, 0x12u, suppressed));
	assert(suppressed == 2u);
	assert(ShouldEmitConflictDiag(st, 16.0f, 0x34u, suppressed)); // changed mask after 1.0s min interval
	assert(suppressed == 0u);
}

static void testEngineerPreemptionAndTurretHandoff()
{
	// Case 1 (Etappe 1 p49929): walking deployable preempted when refinery turret starts.
	StateSnapshot s1;
	s1.deployStage = 1;
	s1.turretRefineryActive = true;
	assert(Evaluate(s1).hasConflict);
	ClearCompetingEngineerModes(s1, EmpiresActionOwner::TURRET_REFINERY);
	const EvaluationResult r1 = Evaluate(s1);
	assert(!r1.hasConflict);
	assert(r1.owner == EmpiresActionOwner::TURRET_REFINERY);
	assert(s1.deployStage == 0);
	// Walking to refinery allows foot weapons and does not lock close pitch yet.
	assert(r1.capabilities.allowsFootWeapons);
	assert(!r1.capabilities.requiresPrecisionPitch);
	// Once turret placement/upgrade arms on site, precision pitch turns on and foot weapons yield.
	s1.turretRefineryPlacingOrUpgrading = true;
	const EvaluationResult r1Place = Evaluate(s1);
	assert(!r1Place.hasConflict);
	assert(!r1Place.capabilities.allowsFootWeapons);
	assert(r1Place.capabilities.requiresPrecisionPitch);

	// Case 2 (Etappe 1 p49925): stale deployable preempted when build_assignment takes over (incl. after respawn).
	StateSnapshot s2;
	s2.deployStage = 2;
	s2.buildAssignStage = 1;
	assert(Evaluate(s2).hasConflict);
	ClearCompetingEngineerModes(s2, EmpiresActionOwner::BUILD_ASSIGNMENT);
	const EvaluationResult r2 = Evaluate(s2);
	assert(!r2.hasConflict);
	assert(r2.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(s2.deployStage == 0);

	// Case 3 (Etappe 1 p49928/p49929): turret_refinery hands placed turret to build_assignment and clears its own fields.
	StateSnapshot s3;
	s3.turretRefineryActive = true;
	s3.turretRefineryPlacingOrUpgrading = true;
	s3.buildAssignStage = 1;
	assert(Evaluate(s3).hasConflict);
	// Defined handoff: turret_refinery immediately clears its active fields once build_assignment accepts.
	s3.turretRefineryActive = false;
	s3.turretRefineryPlacingOrUpgrading = false;
	const EvaluationResult r3 = Evaluate(s3);
	assert(!r3.hasConflict);
	assert(r3.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(r3.capabilities.allowsFootWeapons);
	s3.buildAssignStage = 2;
	s3.engineerRepairActionActive = true;
	const EvaluationResult r3Work = Evaluate(s3);
	assert(!r3Work.hasConflict);
	assert(r3Work.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(!r3Work.capabilities.allowsFootWeapons);
	assert(r3Work.capabilities.requiresPrecisionPitch);

	// Completeness: ammo_crate, heal_revive, wreck_deconstruct, barracks_repair, and death reset.
	StateSnapshot s4;
	s4.deployStage = 1;
	s4.turretRefineryActive = true;
	s4.healActive = true;
	s4.wreckClearAttacking = true;
	s4.ammoCrateStage = 1;
	ClearCompetingEngineerModes(s4, EmpiresActionOwner::AMMO_CRATE_PLACE);
	const EvaluationResult r4 = Evaluate(s4);
	assert(!r4.hasConflict);
	assert(r4.owner == EmpiresActionOwner::AMMO_CRATE_PLACE);

	// Etappe 4 match-audit cases: HEAL_REVIVE clears skirmish; MORTAR_OR_GUIDED_RPG clears skirmish + cover.
	StateSnapshot sRevive;
	sRevive.reviveActive = true;
	sRevive.skirmishPhase = 1;
	assert(Evaluate(sRevive).hasConflict);
	ClearCompetingEngineerModes(sRevive, EmpiresActionOwner::HEAL_REVIVE);
	const EvaluationResult rRevive = Evaluate(sRevive);
	assert(!rRevive.hasConflict);
	assert(rRevive.owner == EmpiresActionOwner::HEAL_REVIVE);

	StateSnapshot sMortar;
	sMortar.mortarActionActive = true;
	sMortar.skirmishPhase = 2;
	sMortar.coverScheduleActive = true;
	assert(Evaluate(sMortar).hasConflict);
	ClearCompetingEngineerModes(sMortar, EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
	const EvaluationResult rMortar = Evaluate(sMortar);
	assert(!rMortar.hasConflict);
	assert(rMortar.owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);

	s4.barracksRepairActive = true;
	ClearCompetingEngineerModes(s4, EmpiresActionOwner::BARRACKS_REPAIR);
	const EvaluationResult r5 = Evaluate(s4);
	assert(!r5.hasConflict);
	assert(r5.owner == EmpiresActionOwner::BARRACKS_REPAIR);
	assert(r5.capabilities.requiresPrecisionPitch);

	// Death clears transient side modes while allowing resumed build_assignment to remain sole owner.
	StateSnapshot sDead;
	sDead.deployStage = 2;
	sDead.turretRefineryActive = true;
	sDead.reviveActive = true;
	sDead.barracksRepairActive = true;
	sDead.skirmishPhase = 2;
	sDead.buildAssignStage = 1;
	ClearCompetingEngineerModes(sDead, EmpiresActionOwner::NONE);
	const EvaluationResult rRespawn = Evaluate(sDead);
	assert(!rRespawn.hasConflict);
	assert(rRespawn.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);

	// Vehicle takeover cleanly preempts any running foot skirmish/cover state.
	StateSnapshot sVehSkirm;
	sVehSkirm.vehicleOwnsBot = true;
	sVehSkirm.vehicleWalking = true;
	sVehSkirm.skirmishPhase = 1;
	sVehSkirm.coverScheduleActive = true;
	assert(Evaluate(sVehSkirm).hasConflict);
	ClearCompetingEngineerModes(sVehSkirm, EmpiresActionOwner::VEHICLE);
	const EvaluationResult rVehSkirm = Evaluate(sVehSkirm);
	assert(!rVehSkirm.hasConflict);
	assert(rVehSkirm.owner == EmpiresActionOwner::VEHICLE);

	// Etappe 4: DEPLOYABLE_PLACE clears active skirmish cleanly (no deployable_place+skirmish_combat seam).
	StateSnapshot sDepSkirm;
	sDepSkirm.skirmishPhase = 2;
	ClearCompetingEngineerModes(sDepSkirm, EmpiresActionOwner::DEPLOYABLE_PLACE);
	sDepSkirm.deployStage = 1;
	const EvaluationResult rDepSkirm = Evaluate(sDepSkirm);
	assert(!rDepSkirm.hasConflict);
	assert(rDepSkirm.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);

	// Etappe 4: Long-walk hurt cover pauses build_assignment stage 1 cleanly (sole owner = COVER),
	// whereas on-site build_assignment stage 2 + cover MUST still flag a conflict, and starting a new
	// BUILD_ASSIGNMENT clears any prior cover state.
	StateSnapshot sBuildWalkCover;
	sBuildWalkCover.buildAssignStage = 1;
	sBuildWalkCover.coverScheduleActive = true;
	const EvaluationResult rWalkCov = Evaluate(sBuildWalkCover);
	assert(!rWalkCov.hasConflict);
	assert(rWalkCov.owner == EmpiresActionOwner::COVER);

	StateSnapshot sBuildSiteCover;
	sBuildSiteCover.buildAssignStage = 2;
	sBuildSiteCover.coverScheduleActive = true;
	const EvaluationResult rSiteCov = Evaluate(sBuildSiteCover);
	assert(rSiteCov.hasConflict);
	assert(rSiteCov.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(rSiteCov.secondaryOwner == EmpiresActionOwner::COVER);

	StateSnapshot sNewBuild = sBuildWalkCover;
	ClearCompetingEngineerModes(sNewBuild, EmpiresActionOwner::BUILD_ASSIGNMENT);
	assert(!sNewBuild.coverScheduleActive);

	// Etappe 4: Explicit human/test COMMANDER_MOVE preempting active HEAL_REVIVE clears heal cleanly.
	StateSnapshot sHealOrder;
	sHealOrder.healActive = true;
	sHealOrder.reviveActive = true;
	ClearCompetingEngineerModes(sHealOrder, EmpiresActionOwner::COMMANDER_MOVE);
	sHealOrder.commanderMoveActive = true;
	const EvaluationResult rHealOrder = Evaluate(sHealOrder);
	assert(!rHealOrder.hasConflict);
	assert(rHealOrder.owner == EmpiresActionOwner::COMMANDER_MOVE);

	// 28-bot audit (144503): rpgGuideActive riding on top of COMMANDER_MOVE / COVER / SKIRMISH
	// is a weapon overlay, NOT a multi-owner conflict; stationary turretRocketActive still conflicts.
	StateSnapshot sRpgMove;
	sRpgMove.commanderMoveActive = true;
	sRpgMove.rpgGuideActive = true;
	const EvaluationResult rRpgMove = Evaluate(sRpgMove);
	assert(!rRpgMove.hasConflict);
	assert(rRpgMove.owner == EmpiresActionOwner::COMMANDER_MOVE);

	sRpgMove.turretRocketActive = true;
	assert(Evaluate(sRpgMove).hasConflict);

	// 28-bot audit (144503): HEAL_REVIVE clears stale COVER; DEPLOYABLE_PLACE clears OBJECTIVE_ATTACK;
	// COVER clears TURRET_REFINERY / DEPLOYABLE_PLACE / OBJECTIVE_ATTACK / MORTAR_OR_GUIDED_RPG;
	// OBJECTIVE_ATTACK clears SKIRMISH_COMBAT.
	StateSnapshot sRevCov;
	sRevCov.coverScheduleActive = true;
	ClearCompetingEngineerModes(sRevCov, EmpiresActionOwner::HEAL_REVIVE);
	sRevCov.reviveActive = true;
	assert(!Evaluate(sRevCov).hasConflict);
	assert(Evaluate(sRevCov).owner == EmpiresActionOwner::HEAL_REVIVE);

	StateSnapshot sDepObj;
	sDepObj.buildingActionMode = 1;
	ClearCompetingEngineerModes(sDepObj, EmpiresActionOwner::DEPLOYABLE_PLACE);
	sDepObj.deployStage = 1;
	assert(!Evaluate(sDepObj).hasConflict);
	assert(Evaluate(sDepObj).owner == EmpiresActionOwner::DEPLOYABLE_PLACE);

	StateSnapshot sCovPreempt;
	sCovPreempt.turretRefineryActive = true;
	sCovPreempt.deployStage = 1;
	sCovPreempt.buildingActionMode = 2;
	sCovPreempt.rpgGuideActive = true;
	sCovPreempt.turretRocketActive = true;
	ClearCompetingEngineerModes(sCovPreempt, EmpiresActionOwner::COVER);
	sCovPreempt.coverScheduleActive = true;
	assert(!Evaluate(sCovPreempt).hasConflict);
	assert(Evaluate(sCovPreempt).owner == EmpiresActionOwner::COVER);

	StateSnapshot sObjSkirm;
	sObjSkirm.skirmishPhase = 1;
	ClearCompetingEngineerModes(sObjSkirm, EmpiresActionOwner::OBJECTIVE_ATTACK);
	sObjSkirm.buildingActionMode = 1;
	assert(!Evaluate(sObjSkirm).hasConflict);
	assert(Evaluate(sObjSkirm).owner == EmpiresActionOwner::OBJECTIVE_ATTACK);

	// Playtest 06.12. (162152): deployable build-up owns its child engineerRepairActionActive pulse;
	// VEHICLE and BARRACKS_REPAIR preempt active BUILD_ASSIGNMENT cleanly.
	StateSnapshot sDepWeld;
	sDepWeld.deployStage = 2;
	sDepWeld.engineerRepairActionActive = true;
	const EvaluationResult rDepWeld = Evaluate(sDepWeld);
	assert(!rDepWeld.hasConflict);
	assert(rDepWeld.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);

	StateSnapshot sVehBuild;
	sVehBuild.buildAssignStage = 1;
	ClearCompetingEngineerModes(sVehBuild, EmpiresActionOwner::VEHICLE);
	sVehBuild.vehicleOwnsBot = true;
	assert(!Evaluate(sVehBuild).hasConflict);
	assert(Evaluate(sVehBuild).owner == EmpiresActionOwner::VEHICLE);

	StateSnapshot sBarBuild;
	sBarBuild.buildAssignStage = 2;
	ClearCompetingEngineerModes(sBarBuild, EmpiresActionOwner::BARRACKS_REPAIR);
	sBarBuild.barracksRepairActive = true;
	assert(!Evaluate(sBarBuild).hasConflict);
	assert(Evaluate(sBarBuild).owner == EmpiresActionOwner::BARRACKS_REPAIR);
}

static void testAngleNormalizationStationaryHandoverAndButtonMask()
{
	// Source VectorAngles [0, 360) pitch/yaw normalization and NaN guard.
	assert(std::fabs(NormalizePitchDeg(355.3f) - (-4.7f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(360.0f) - 0.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(105.0f) - 89.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(250.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(0.0f / 0.0f)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(251.6f) - (-108.4f)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(185.2f) - (-174.8f)) < 0.01f);

	// commander_cv_entry stage 2 (use): clean stationary handover produces 0 clobber, and
	// ApplyCapabilityButtons strips leaked IN_SPEED/IN_ATTACK while keeping IN_USE|IN_DUCK.
	StateSnapshot cv;
	cv.commanderEntryStage = 2;
	const EvaluationResult rcv = Evaluate(cv);
	assert(rcv.owner == EmpiresActionOwner::COMMANDER_CV_ENTRY);
	assert((rcv.capabilities.allowedButtonsMask & kSpeed) == 0u);
	assert((rcv.capabilities.allowedButtonsMask & kUse) != 0u);
	const unsigned cvMasked = ApplyCapabilityButtons(kUse | kSpeed | kAttack | kForward,
		rcv.capabilities, false, 0.0f, 0.0f);
	assert(cvMasked == kUse);

	CmdSnapshot cvBefore;
	cvBefore.buttons = kUse;
	cvBefore.pitch = NormalizePitchDeg(355.3f);
	cvBefore.yaw = NormalizeAngleSignedDeg(251.6f);
	CmdSnapshot cvAfter = cvBefore;
	assert(!EvaluateCmdClobber(rcv, cv, cvBefore, cvAfter).detected);

	// Vehicle GOTO_FACTORY (walking) allows foot weapons; BUYING (stationary) disallows them
	// and produces 0 clobber when foot movement was halted and view normalized at the source.
	StateSnapshot vehWalk;
	vehWalk.vehicleOwnsBot = true;
	vehWalk.vehicleWalking = true;
	const EvaluationResult rvw = Evaluate(vehWalk);
	assert(rvw.owner == EmpiresActionOwner::VEHICLE);
	assert(rvw.capabilities.allowsFootWeapons);
	assert(!rvw.capabilities.requiresPrecisionPitch);

	StateSnapshot vehBuy;
	vehBuy.vehicleOwnsBot = true;
	vehBuy.vehicleWalking = false;
	const EvaluationResult rvb = Evaluate(vehBuy);
	assert(rvb.owner == EmpiresActionOwner::VEHICLE);
	assert(!rvb.capabilities.allowsFootWeapons);
	CmdSnapshot buyBefore;
	buyBefore.pitch = 0.0f;
	buyBefore.yaw = NormalizeAngleSignedDeg(220.0f);
	CmdSnapshot buyAfter = buyBefore;
	assert(!EvaluateCmdClobber(rvb, vehBuy, buyBefore, buyAfter).detected);

	// COMMANDER_MOVE ApplyCapabilityButtons: move-fire ON preserves attack/reload; OFF strips them;
	// onLadder rebuilds climb buttons from forwardmove/sidemove.
	StateSnapshot cm;
	cm.commanderMoveActive = true;
	cm.orderMoveFireEnabled = true;
	cm.onLadder = true;
	const EvaluationResult rcmOn = Evaluate(cm);
	const unsigned cmOnBtn = ApplyCapabilityButtons(kAttack | kReload | kJump | kWalk,
		rcmOn.capabilities, true, 320.0f, 0.0f);
	assert((cmOnBtn & (kAttack | kReload | kJump | kForward)) == (kAttack | kReload | kJump | kForward));
	assert((cmOnBtn & kWalk) == 0u);

	cm.orderMoveFireEnabled = false;
	const EvaluationResult rcmOff = Evaluate(cm);
	const unsigned cmOffBtn = ApplyCapabilityButtons(kAttack | kReload | kJump,
		rcmOff.capabilities, true, 320.0f, 0.0f);
	assert((cmOffBtn & (kAttack | kReload)) == 0u);
	assert((cmOffBtn & (kJump | kForward)) == (kJump | kForward));

	// Mine action (MORTAR_OR_GUIDED_RPG) using ApplyCapabilityButtons preserves IN_DUCK/IN_ATTACK
	// instead of stripping allowed buttons (stress24 20261206-192826 road-mine + group-push duck).
	StateSnapshot mineSnap;
	mineSnap.mineActionActive = true;
	const EvaluationResult rMine = Evaluate(mineSnap);
	assert(rMine.owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
	const unsigned mineAfterBtn = ApplyCapabilityButtons(kAttack | kDuck | kSpeed | kJump,
		rMine.capabilities, false, 0.0f, 0.0f);
	assert(mineAfterBtn == (kAttack | kDuck));
	CmdSnapshot mineBefore;
	mineBefore.buttons = kDuck;
	CmdSnapshot mineAfter = mineBefore;
	mineAfter.buttons = ApplyCapabilityButtons(mineBefore.buttons, rMine.capabilities, false, 0.0f, 0.0f);
	assert(!EvaluateCmdClobber(rMine, mineSnap, mineBefore, mineAfter).detected);
}

int main()
{
	testIdleAndBasicPriority();
	testCommanderMoveEnemyFireAndLadder();
	testDeployableAndKitPrecisionPitch();
	testParentChildSubsumptionNoFalseConflicts();
	testMultiOwnerConflictsAndDeterministicWinner();
	testCmdClobberDetectionAndRateLimiting();
	testEngineerPreemptionAndTurretHandoff();
	testAngleNormalizationStationaryHandoverAndButtonMask();
	std::puts("bot_empires_action_owner_test: PASS");
	return 0;
}
