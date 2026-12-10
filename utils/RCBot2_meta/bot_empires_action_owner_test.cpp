// Offline unit tests for bot_empires_action_owner.h (scripts/run_action_owner_tests.sh).
#include "bot_empires_action_owner.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>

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

	// Stage 2 selects the engineer kit + engSelect 7: must NOT allow foot weapons (holster bug fix)
	// and must suppress IN_SPEED while stationary.
	StateSnapshot crateSelect;
	crateSelect.ammoCrateStage = 2;
	const EvaluationResult rcs = Evaluate(crateSelect);
	assert(!rcs.capabilities.allowsFootWeapons);
	assert(rcs.capabilities.requiresPrecisionPitch);
	assert((rcs.capabilities.blockedButtonsMask & EmpiresActionButtons::kSpeed) != 0u);

	StateSnapshot cratePlace;
	cratePlace.ammoCrateStage = 3;
	const EvaluationResult rcp = Evaluate(cratePlace);
	assert(!rcp.capabilities.allowsFootWeapons);
	assert(rcp.capabilities.requiresPrecisionPitch);
	assert((rcp.capabilities.blockedButtonsMask & EmpiresActionButtons::kSpeed) != 0u);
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
	s4.commanderMoveActive = true;
	s4.squadSpatialMoveActive = true;
	s4.skirmishPhase = 1;
	s4.coverScheduleActive = true;
	s4.ammoCrateStage = 1;
	ClearCompetingEngineerModes(s4, EmpiresActionOwner::AMMO_CRATE_PLACE);
	const EvaluationResult r4 = Evaluate(s4);
	assert(!r4.hasConflict);
	assert(r4.owner == EmpiresActionOwner::AMMO_CRATE_PLACE);
	assert(!s4.commanderMoveActive);
	assert(!s4.squadSpatialMoveActive);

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

	// AP1 / stress24 (20261206-202500 userid=24): standalone ENGINEER_REPAIR competing with
	// OBJECTIVE_ATTACK (armed seismic throw) is flagged as a conflict and resolved cleanly by
	// ClearCompetingEngineerModes(ENGINEER_REPAIR).
	StateSnapshot sRepObj;
	sRepObj.engineerRepairActionActive = true;
	sRepObj.buildingActionMode = 1;
	const EvaluationResult rRepObjBefore = Evaluate(sRepObj);
	assert(rRepObjBefore.hasConflict);
	assert(rRepObjBefore.owner == EmpiresActionOwner::ENGINEER_REPAIR);
	assert(rRepObjBefore.secondaryOwner == EmpiresActionOwner::OBJECTIVE_ATTACK);
	ClearCompetingEngineerModes(sRepObj, EmpiresActionOwner::ENGINEER_REPAIR);
	const EvaluationResult rRepObjAfter = Evaluate(sRepObj);
	assert(!rRepObjAfter.hasConflict);
	assert(rRepObjAfter.owner == EmpiresActionOwner::ENGINEER_REPAIR);
	assert(sRepObj.buildingActionMode == 0);
	assert(sRepObj.engineerRepairActionActive);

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

	// Etappe 3b: Strict human Move/Guard order competing with WRECK_DECONSTRUCT flags conflict until
	// targeted wreck/wall deconstruct abort clears it, leaving COMMANDER_MOVE sole owner without
	// clearing foot-combat overlays or requiring blanket releaseCompetingEmpiresEngineerModes() per tick.
	StateSnapshot sHumanDecon;
	sHumanDecon.commanderMoveActive = true;
	sHumanDecon.wreckClearAttacking = true;
	sHumanDecon.deconstructAttacking = true;
	sHumanDecon.infantryGrenadeActive = true;
	const EvaluationResult rDeconConflict = Evaluate(sHumanDecon);
	assert(rDeconConflict.hasConflict);
	assert(rDeconConflict.owner == EmpiresActionOwner::WRECK_DECONSTRUCT);
	assert(rDeconConflict.secondaryOwner == EmpiresActionOwner::COMMANDER_MOVE);
	// Targeted abortEmpiresWreckAndWallDeconstruct("human-order") clears only wreck/wall flags.
	sHumanDecon.wreckClearAttacking = false;
	sHumanDecon.deconstructAttacking = false;
	const EvaluationResult rDeconClean = Evaluate(sHumanDecon);
	assert(!rDeconClean.hasConflict);
	assert(rDeconClean.activeCount == 1);
	assert(rDeconClean.owner == EmpiresActionOwner::COMMANDER_MOVE);
	assert(rDeconClean.footCombatOverlayActive);

	// Human Attack-Target executing OBJECTIVE_ATTACK (handleEmpiresBuildingAttack) after march
	// completes keeps OBJECTIVE_ATTACK intact when targeted side-task aborts run per tick.
	StateSnapshot sHumanAttack;
	sHumanAttack.buildingActionMode = 1;
	const EvaluationResult rAttackOk = Evaluate(sHumanAttack);
	assert(!rAttackOk.hasConflict);
	assert(rAttackOk.owner == EmpiresActionOwner::OBJECTIVE_ATTACK);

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
	// Source VectorAngles [0, 360) pitch/yaw normalization, boundary clamps, and non-finite guards.
	const float kNan = (std::numeric_limits<float>::quiet_NaN)();
	const float kInf = (std::numeric_limits<float>::infinity)();
	assert(std::fabs(NormalizePitchDeg(355.3f) - (-4.7f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(345.0f) - (-15.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(271.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(270.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(269.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(0.0f) - 0.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(360.0f) - 0.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(-360.0f) - 0.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(720.0f) - 0.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(89.0f) - 89.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(90.0f) - 89.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(-89.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(-90.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(105.0f) - 89.0f) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(250.0f) - (-89.0f)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(kNan)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(kInf)) < 0.01f);
	assert(std::fabs(NormalizePitchDeg(-kInf)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(251.6f) - (-108.4f)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(185.2f) - (-174.8f)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(kNan)) < 0.01f);
	assert(std::fabs(NormalizeAngleSignedDeg(kInf)) < 0.01f);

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

static void testInfantryGrenadeAndRpgFootCombatOverlay()
{
	// Etappe 3b: Rifleman HE grenade lob (m_infantryGrenade) is a 66-Hz foot-combat overlay
	// in beforePlayerCommand() exactly like guided RPG (rpgGuideActive). It rides cleanly on
	// top of SKIRMISH_COMBAT, COVER, and COMMANDER_MOVE with 0 owner-conflicts, claims vertical
	// pitch authority (requiresPrecisionPitch), yields generic 33-Hz foot combat (!allowsFootWeapons),
	// and keeps IN_ATTACK legitimate through ApplyCapabilityButtons & EvaluateCmdClobber.
	{
		StateSnapshot sSkirm;
		sSkirm.skirmishPhase = 1;
		sSkirm.infantryGrenadeActive = true;
		const EvaluationResult rSkirm = Evaluate(sSkirm);
		assert(!rSkirm.hasConflict);
		assert(rSkirm.activeCount == 1);
		assert(rSkirm.owner == EmpiresActionOwner::SKIRMISH_COMBAT);
		assert(rSkirm.footCombatOverlayActive);
		assert(rSkirm.capabilities.ownsMovement);
		assert(rSkirm.capabilities.requiresPrecisionPitch);
		assert(!rSkirm.capabilities.allowsFootWeapons);
		assert((rSkirm.capabilities.allowedButtonsMask & kAttack) != 0u);
		assert((rSkirm.capabilities.blockedButtonsMask & kAttack) == 0u);

		// Clean 66-Hz lob passing through alterOutgoingUserCmd (with routine IN_SPEED drop): 0 clobber.
		CmdSnapshot before;
		before.buttons = kAttack | kSpeed;
		before.forwardmove = 240.0f;
		before.pitch = NormalizePitchDeg(345.0f);
		before.yaw = NormalizeAngleSignedDeg(210.0f);
		CmdSnapshot after = before;
		after.buttons = kAttack;
		assert(!EvaluateCmdClobber(rSkirm, sSkirm, before, after).detected);

		// Stripping IN_ATTACK during a cover-ducked HE throw (!enemyVisible) MUST surface as attack-stripped.
		CmdSnapshot strippedAfter = before;
		strippedAfter.buttons = 0u;
		const CmdClobberResult cStrip = EvaluateCmdClobber(rSkirm, sSkirm, before, strippedAfter);
		assert(cStrip.detected);
		assert(cStrip.attackStrippedWithEnemy);
		assert(std::strcmp(cStrip.reason, "attack-stripped") == 0);
	}

	{
		StateSnapshot sCov;
		sCov.coverScheduleActive = true;
		sCov.infantryGrenadeActive = true;
		const EvaluationResult rCov = Evaluate(sCov);
		assert(!rCov.hasConflict);
		assert(rCov.activeCount == 1);
		assert(rCov.owner == EmpiresActionOwner::COVER);
		assert(rCov.footCombatOverlayActive);
		assert(rCov.capabilities.requiresPrecisionPitch);
		assert(!rCov.capabilities.allowsFootWeapons);
		assert((rCov.capabilities.allowedButtonsMask & kAttack) != 0u);

		CmdSnapshot before;
		before.buttons = kAttack | kDuck;
		before.pitch = NormalizePitchDeg(330.0f);
		CmdSnapshot after = before;
		assert(!EvaluateCmdClobber(rCov, sCov, before, after).detected);
	}

	{
		// Riding on COMMANDER_MOVE (both orderMoveFire ON and OFF, plus ladder safety).
		StateSnapshot sMove;
		sMove.commanderMoveActive = true;
		sMove.orderMoveFireEnabled = true;
		sMove.onLadder = true;
		sMove.infantryGrenadeActive = true;
		const EvaluationResult rMoveOn = Evaluate(sMove);
		assert(!rMoveOn.hasConflict);
		assert(rMoveOn.activeCount == 1);
		assert(rMoveOn.owner == EmpiresActionOwner::COMMANDER_MOVE);
		assert(rMoveOn.footCombatOverlayActive);
		assert(rMoveOn.capabilities.requiresPrecisionPitch);
		assert(!rMoveOn.capabilities.allowsFootWeapons);
		assert((rMoveOn.capabilities.allowedButtonsMask & kAttack) != 0u);
		const unsigned btnOn = ApplyCapabilityButtons(kAttack | kJump | kSpeed,
			rMoveOn.capabilities, true, 320.0f, 0.0f);
		assert((btnOn & (kAttack | kJump | kForward)) == (kAttack | kJump | kForward));

		sMove.orderMoveFireEnabled = false;
		const EvaluationResult rMoveOff = Evaluate(sMove);
		assert(!rMoveOff.hasConflict);
		assert(rMoveOff.owner == EmpiresActionOwner::COMMANDER_MOVE);
		assert(rMoveOff.footCombatOverlayActive);
		assert((rMoveOff.capabilities.allowedButtonsMask & kAttack) != 0u);
		assert((rMoveOff.capabilities.blockedButtonsMask & kAttack) == 0u);
		CmdSnapshot moveBefore;
		moveBefore.buttons = kAttack | kForward | kSpeed;
		moveBefore.forwardmove = 320.0f;
		moveBefore.pitch = NormalizePitchDeg(340.0f);
		CmdSnapshot moveAfter = moveBefore;
		moveAfter.buttons = ApplyCapabilityButtons(moveBefore.buttons, rMoveOff.capabilities,
			true, moveBefore.forwardmove, 0.0f) & ~kSpeed;
		assert((moveAfter.buttons & (kAttack | kForward)) == (kAttack | kForward));
		assert(!EvaluateCmdClobber(rMoveOff, sMove, moveBefore, moveAfter).detected);
	}

	{
		// Standalone HE throw after skirmish ends mid-0.55s window: sole owner MORTAR_OR_GUIDED_RPG.
		StateSnapshot sSolo;
		sSolo.infantryGrenadeActive = true;
		const EvaluationResult rSolo = Evaluate(sSolo);
		assert(!rSolo.hasConflict);
		assert(rSolo.activeCount == 1);
		assert(rSolo.owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
		assert(rSolo.footCombatOverlayActive);
		assert(rSolo.capabilities.requiresPrecisionPitch);
		assert(!rSolo.capabilities.allowsFootWeapons);
		assert((rSolo.capabilities.allowedButtonsMask & kAttack) != 0u);

		// Competing exclusive mode without preemption MUST still flag a conflict and resolve cleanly.
		StateSnapshot sVeh;
		sVeh.vehicleOwnsBot = true;
		sVeh.vehicleWalking = true;
		sVeh.infantryGrenadeActive = true;
		const EvaluationResult rVehConflict = Evaluate(sVeh);
		assert(rVehConflict.hasConflict);
		assert(rVehConflict.activeCount == 2);
		assert(rVehConflict.owner == EmpiresActionOwner::VEHICLE);
		assert(rVehConflict.secondaryOwner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
		ClearCompetingEngineerModes(sVeh, EmpiresActionOwner::VEHICLE);
		const EvaluationResult rVehClean = Evaluate(sVeh);
		assert(!rVehClean.hasConflict);
		assert(!sVeh.infantryGrenadeActive);
		assert(!rVehClean.footCombatOverlayActive);
		assert(rVehClean.owner == EmpiresActionOwner::VEHICLE);

		// Pregame freeze suppresses overlay capabilities completely.
		StateSnapshot sFreeze;
		sFreeze.pregameFreeze = true;
		sFreeze.infantryGrenadeActive = true;
		const EvaluationResult rFreeze = Evaluate(sFreeze);
		assert(rFreeze.owner == EmpiresActionOwner::PREGAME_FREEZE);
		assert(!rFreeze.footCombatOverlayActive);
		assert(rFreeze.capabilities.allowedButtonsMask == 0u);
	}

	{
		// Parity check: rpgGuideActive receives the exact same overlay legitimacy on SKIRMISH / COVER / MOVE.
		StateSnapshot sRpg;
		sRpg.skirmishPhase = 2;
		sRpg.rpgGuideActive = true;
		const EvaluationResult rRpg = Evaluate(sRpg);
		assert(!rRpg.hasConflict);
		assert(rRpg.owner == EmpiresActionOwner::SKIRMISH_COMBAT);
		assert(rRpg.footCombatOverlayActive);
		assert(rRpg.capabilities.requiresPrecisionPitch);
		assert(!rRpg.capabilities.allowsFootWeapons);
		assert((rRpg.capabilities.allowedButtonsMask & kAttack) != 0u);
	}
}

static void testMedicSeekWaitAndSquadSpatialMoveOwners()
{
	// 1) MEDIC_SEEK_WAIT walking sub-stage (seekMedicActive, !seekMedicArrived):
	//    owns movement, keeps firearms ready for self-defense, allows sprint & ladder climbing.
	{
		StateSnapshot sSeekWalk;
		sSeekWalk.seekMedicActive = true;
		sSeekWalk.onLadder = true;
		const EvaluationResult rWalk = Evaluate(sSeekWalk);
		assert(!rWalk.hasConflict);
		assert(rWalk.activeCount == 1);
		assert(rWalk.owner == EmpiresActionOwner::MEDIC_SEEK_WAIT);
		assert(std::strcmp(OwnerName(rWalk.owner), "medic_seek_wait") == 0);
		assert(rWalk.capabilities.ownsMovement);
		assert(rWalk.capabilities.allowsFootWeapons);
		assert(!rWalk.capabilities.requiresPrecisionPitch);
		assert((rWalk.capabilities.allowedButtonsMask & kAttack) != 0u);
		assert((rWalk.capabilities.allowedButtonsMask & kSpeed) != 0u);
		assert((rWalk.capabilities.allowedButtonsMask & kLadderMove) == kLadderMove);

		// Stripping IN_ATTACK when an enemy pops out on the same frame MUST flag attack-stripped.
		CmdSnapshot before;
		before.buttons = kAttack | kForward;
		before.forwardmove = 320.0f;
		CmdSnapshot afterNoAttack = before;
		afterNoAttack.buttons = kForward;
		const CmdClobberResult cStrip = EvaluateCmdClobber(rWalk, sSeekWalk, before, afterNoAttack);
		assert(cStrip.detected);
		assert(cStrip.attackStrippedWithEnemy);
		assert(std::strcmp(cStrip.reason, "attack-stripped") == 0);
	}

	// 2) MEDIC_SEEK_WAIT stationary sub-stage & seek->wait handoff unification:
	//    seekMedicActive + healPatientWaiting intentionally coexist while an engineer heals an
	//    arrived patient (< 85% HP) with 0 conflict, firearms remain enabled, sprint is blocked.
	{
		StateSnapshot sWait;
		sWait.seekMedicActive = true;
		sWait.seekMedicArrived = true;
		sWait.healPatientWaiting = true;
		const EvaluationResult rWait = Evaluate(sWait);
		assert(!rWait.hasConflict);
		assert(rWait.activeCount == 1);
		assert(rWait.owner == EmpiresActionOwner::MEDIC_SEEK_WAIT);
		assert(rWait.capabilities.ownsMovement);
		assert(rWait.capabilities.allowsFootWeapons);
		assert(!rWait.capabilities.requiresPrecisionPitch);
		assert((rWait.capabilities.allowedButtonsMask & kAttack) != 0u);
		assert((rWait.capabilities.allowedButtonsMask & kSpeed) == 0u);
		assert((rWait.capabilities.blockedButtonsMask & kSpeed) != 0u);

		// Stationary hold prepared in modThink passes alterOutgoingUserCmd with 0 clobber.
		CmdSnapshot waitBefore;
		waitBefore.buttons = 0u;
		waitBefore.pitch = 5.0f;
		waitBefore.yaw = 120.0f;
		CmdSnapshot waitAfter = waitBefore;
		assert(!EvaluateCmdClobber(rWait, sWait, waitBefore, waitAfter).detected);

		// 66-Hz HE grenade / guided RPG overlay completing during MEDIC_SEEK_WAIT: 0 conflict.
		StateSnapshot sWaitOverlay = sWait;
		sWaitOverlay.infantryGrenadeActive = true;
		const EvaluationResult rWaitOv = Evaluate(sWaitOverlay);
		assert(!rWaitOv.hasConflict);
		assert(rWaitOv.activeCount == 1);
		assert(rWaitOv.owner == EmpiresActionOwner::MEDIC_SEEK_WAIT);
		assert(rWaitOv.footCombatOverlayActive);
		assert(rWaitOv.capabilities.requiresPrecisionPitch);
		assert(!rWaitOv.capabilities.allowsFootWeapons);
		assert((rWaitOv.capabilities.allowedButtonsMask & kAttack) != 0u);
	}

	// 3) BlocksMedicSeekWait & mutual exclusion against every higher-priority mode and enemy sight.
	{
		StateSnapshot idle;
		assert(!BlocksMedicSeekWait(idle));

		StateSnapshot alreadyMedic;
		alreadyMedic.seekMedicActive = true;
		alreadyMedic.healPatientWaiting = true;
		assert(!BlocksMedicSeekWait(alreadyMedic));

		StateSnapshot enemyVis;
		enemyVis.enemyVisible = true;
		assert(BlocksMedicSeekWait(enemyVis));

		StateSnapshot skirmishGrace;
		skirmishGrace.skirmishPhase = 1; // sight-grace with !enemyVisible still blocks medic wait!
		assert(BlocksMedicSeekWait(skirmishGrace));

		StateSnapshot coverSnap;
		coverSnap.coverScheduleActive = true;
		assert(BlocksMedicSeekWait(coverSnap));

		StateSnapshot moveSnap;
		moveSnap.commanderMoveActive = true;
		assert(BlocksMedicSeekWait(moveSnap));

		StateSnapshot squadSnap;
		squadSnap.squadSpatialMoveActive = true;
		assert(BlocksMedicSeekWait(squadSnap));

		StateSnapshot healSelf;
		healSelf.healActive = true;
		assert(BlocksMedicSeekWait(healSelf));

		StateSnapshot vehWalk;
		vehWalk.vehicleOwnsBot = true;
		vehWalk.vehicleWalking = true;
		assert(BlocksMedicSeekWait(vehWalk));

		StateSnapshot overlayInFlight;
		overlayInFlight.rpgGuideActive = true;
		assert(BlocksMedicSeekWait(overlayInFlight));

		// Preemption: COVER, COMMANDER_MOVE, BUILD_ASSIGNMENT, SQUAD_SPATIAL_MOVE, and death (NONE)
		// deterministically clear stale MEDIC_SEEK_WAIT without conflict.
		const EmpiresActionOwner preempters[] = {
			EmpiresActionOwner::COVER,
			EmpiresActionOwner::COMMANDER_MOVE,
			EmpiresActionOwner::SQUAD_SPATIAL_MOVE,
			EmpiresActionOwner::OBJECTIVE_ATTACK,
			EmpiresActionOwner::HEAL_REVIVE,
			EmpiresActionOwner::BUILD_ASSIGNMENT,
			EmpiresActionOwner::VEHICLE,
			EmpiresActionOwner::NONE
		};
		for (const EmpiresActionOwner p : preempters)
		{
			StateSnapshot s;
			s.healPatientWaiting = true;
			s.seekMedicActive = true;
			s.seekMedicArrived = true;
			ClearCompetingEngineerModes(s, p);
			assert(!s.healPatientWaiting);
			assert(!s.seekMedicActive);
			assert(!s.seekMedicArrived);
			assert(!Evaluate(s).hasConflict);
		}
	}

	// 4) SQUAD_SPATIAL_MOVE capabilities, 66-Hz overlays, BlocksSquadSpatialMove, and preemption.
	{
		StateSnapshot sSquad;
		sSquad.squadSpatialMoveActive = true;
		sSquad.enemyVisible = true;
		sSquad.combatEngaged = true;
		sSquad.onLadder = true;
		const EvaluationResult rSquad = Evaluate(sSquad);
		assert(!rSquad.hasConflict);
		assert(rSquad.activeCount == 1);
		assert(rSquad.owner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
		assert(std::strcmp(OwnerName(rSquad.owner), "squad_spatial_move") == 0);
		assert(rSquad.capabilities.ownsMovement);
		assert(rSquad.capabilities.allowsFootWeapons);
		assert(!rSquad.capabilities.requiresPrecisionPitch);
		assert((rSquad.capabilities.allowedButtonsMask & (kAttack | kSpeed | kLadderMove)) ==
			(kAttack | kSpeed | kLadderMove));

		// 66-Hz guided RPG & Rifleman HE grenade overlays ride cleanly on SQUAD_SPATIAL_MOVE.
		for (int which = 0; which < 2; ++which)
		{
			StateSnapshot sOv;
			sOv.squadSpatialMoveActive = true;
			if (which == 0)
				sOv.rpgGuideActive = true;
			else
				sOv.infantryGrenadeActive = true;
			const EvaluationResult rOv = Evaluate(sOv);
			assert(!rOv.hasConflict);
			assert(rOv.activeCount == 1);
			assert(rOv.owner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
			assert(rOv.footCombatOverlayActive);
			assert(rOv.capabilities.requiresPrecisionPitch);
			assert(!rOv.capabilities.allowsFootWeapons);
			assert((rOv.capabilities.allowedButtonsMask & kAttack) != 0u);
		}

		// Preemptable foot/side modes do NOT block SQUAD_SPATIAL_MOVE and are cleared cleanly on entry.
		StateSnapshot sFootBusy;
		sFootBusy.commanderMoveActive = true;
		sFootBusy.skirmishPhase = 2;
		sFootBusy.coverScheduleActive = true;
		sFootBusy.deployStage = 1;
		sFootBusy.turretRefineryActive = true;
		sFootBusy.healActive = true;
		sFootBusy.healPatientWaiting = true;
		sFootBusy.seekMedicActive = true;
		sFootBusy.buildingActionMode = 1;
		sFootBusy.infantryGrenadeActive = true;
		assert(!BlocksSquadSpatialMove(sFootBusy));
		ClearCompetingEngineerModes(sFootBusy, EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
		sFootBusy.squadSpatialMoveActive = true;
		const EvaluationResult rSquadTaken = Evaluate(sFootBusy);
		assert(!rSquadTaken.hasConflict);
		assert(rSquadTaken.activeCount == 1);
		assert(rSquadTaken.owner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE);

		// Un-preemptable higher-priority duties DO block SQUAD_SPATIAL_MOVE.
		StateSnapshot sVeh;
		sVeh.vehicleOwnsBot = true;
		assert(BlocksSquadSpatialMove(sVeh));

		StateSnapshot sCv;
		sCv.commanderEntryStage = 1;
		assert(BlocksSquadSpatialMove(sCv));

		StateSnapshot sLawliet;
		sLawliet.lawlietActive = true;
		assert(BlocksSquadSpatialMove(sLawliet));

		StateSnapshot sBarracks;
		sBarracks.barracksRepairActive = true;
		assert(BlocksSquadSpatialMove(sBarracks));

		StateSnapshot sBuild;
		sBuild.buildAssignStage = 2;
		assert(BlocksSquadSpatialMove(sBuild));

		StateSnapshot sMortar;
		sMortar.mortarActionActive = true;
		assert(BlocksSquadSpatialMove(sMortar));

		// Interrupting modes (COVER, BUILD_ASSIGNMENT, VEHICLE, COMMANDER_MOVE, death NONE)
		// cleanly clear squadSpatialMoveActive with 0 owner-conflicts.
		StateSnapshot sInterrupt;
		sInterrupt.squadSpatialMoveActive = true;
		sInterrupt.coverScheduleActive = true;
		const EvaluationResult rConflict = Evaluate(sInterrupt);
		assert(rConflict.hasConflict);
		assert(rConflict.owner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
		assert(rConflict.secondaryOwner == EmpiresActionOwner::COVER);
		ClearCompetingEngineerModes(sInterrupt, EmpiresActionOwner::COVER);
		sInterrupt.coverScheduleActive = true;
		const EvaluationResult rCovered = Evaluate(sInterrupt);
		assert(!rCovered.hasConflict);
		assert(rCovered.activeCount == 1);
		assert(rCovered.owner == EmpiresActionOwner::COVER);
	}

	// 5) Shared ComputePreemptionPlan & ApplyFootSprintButton consistency checks.
	{
		const PreemptionPlan pVehAssist = ComputePreemptionPlan(
			EmpiresActionOwner::VEHICLE, true, false);
		assert(pVehAssist.clearBuildAssignment);
		assert(!pVehAssist.clearEngineerRepairAction);
		assert(pVehAssist.clearSquadSpatialMove);
		assert(pVehAssist.clearMedicSeekWait);

		const PreemptionPlan pVehDrive = ComputePreemptionPlan(
			EmpiresActionOwner::VEHICLE, false, false);
		assert(pVehDrive.clearBuildAssignment);
		assert(pVehDrive.clearEngineerRepairAction);

		const PreemptionPlan pHandoff = ComputePreemptionPlan(
			EmpiresActionOwner::BUILD_ASSIGNMENT, false, true);
		assert(!pHandoff.clearTurretRefinery);
		assert(!pHandoff.clearBuildAssignment);

		StateSnapshot sMove;
		sMove.commanderMoveActive = true;
		const EmpiresActionCapabilities moveCaps = EffectiveCapabilities(
			EmpiresActionOwner::COMMANDER_MOVE, sMove);
		// Sprinting forward with no conflict asserts kSpeed; holdoff, fire, duck, or stationary strips it.
		assert((ApplyFootSprintButton(0u, moveCaps, false, true, false, false, 320.0f) & kSpeed) != 0u);
		assert((ApplyFootSprintButton(kSpeed, moveCaps, false, true, true, false, 320.0f) & kSpeed) == 0u);
		assert((ApplyFootSprintButton(kSpeed | kAttack, moveCaps, false, true, false, false, 320.0f) & kSpeed) == 0u);
		assert((ApplyFootSprintButton(kSpeed | kDuck, moveCaps, false, true, false, false, 320.0f) & kSpeed) == 0u);
		assert((ApplyFootSprintButton(kSpeed, moveCaps, false, true, false, false, 0.0f) & kSpeed) == 0u);

		StateSnapshot sWait;
		sWait.healPatientWaiting = true;
		const EmpiresActionCapabilities waitCaps = EffectiveCapabilities(
			EmpiresActionOwner::MEDIC_SEEK_WAIT, sWait);
		assert((ApplyFootSprintButton(kSpeed, waitCaps, false, true, false, false, 320.0f) & kSpeed) == 0u);
	}
}

static void testStationarySpecialWeaponsVsFootCombatOverlayAndCover()
{
	// Playtest 20261207 (Etappe A1): cleanly separate 66-Hz foot-combat overlays
	// (rpgGuideActive / infantryGrenadeActive) from stationary special-weapon state
	// machines (mortarActionActive / mineActionActive / turretRocketActive / scoutBinocularActive).
	{
		const PreemptionPlan pCover = ComputePreemptionPlan(EmpiresActionOwner::COVER, false, false);
		assert(pCover.clearStationarySpecialWeapons);
		assert(!pCover.clearFootCombatOverlays);
		assert(!pCover.clearCover);

		const PreemptionPlan pCmdMove = ComputePreemptionPlan(EmpiresActionOwner::COMMANDER_MOVE, false, false);
		assert(pCmdMove.clearStationarySpecialWeapons);
		assert(!pCmdMove.clearFootCombatOverlays);
		assert(pCmdMove.clearCover);
		assert(pCmdMove.clearUseBuild);

		// Stale non-engineer use-build preemption (150924: #3 walked 11873 HU on commander-sector,
		// then stale m_useBuild.target woke up and walked back across the map).
		{
			StateSnapshot sUse;
			sUse.useBuildActive = true;
			sUse.commanderMoveActive = true;
			ClearCompetingEngineerModes(sUse, EmpiresActionOwner::COMMANDER_MOVE);
			assert(!sUse.useBuildActive);
			assert(sUse.commanderMoveActive);
		}

		const PreemptionPlan pVeh = ComputePreemptionPlan(EmpiresActionOwner::VEHICLE, false, false);
		assert(pVeh.clearStationarySpecialWeapons);
		assert(pVeh.clearFootCombatOverlays);

		const PreemptionPlan pMortar = ComputePreemptionPlan(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, false, false);
		assert(!pMortar.clearStationarySpecialWeapons);
		assert(!pMortar.clearFootCombatOverlays);
		assert(pMortar.clearCover);
	}

	// 1) Stationary mortar + hurt/COVER: conflict before preemption, deterministically
	//    resolved by ClearCompetingEngineerModes(COVER) -> COVER sole owner, mortar aborted.
	{
		StateSnapshot s;
		s.mortarActionActive = true;
		s.coverScheduleActive = true;
		const EvaluationResult before = Evaluate(s);
		assert(before.hasConflict);
		assert(before.owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
		assert(before.secondaryOwner == EmpiresActionOwner::COVER);

		ClearCompetingEngineerModes(s, EmpiresActionOwner::COVER);
		assert(!s.mortarActionActive);
		assert(!HasStationarySpecialWeapon(s));
		assert(s.coverScheduleActive);
		const EvaluationResult after = Evaluate(s);
		assert(!after.hasConflict);
		assert(after.activeCount == 1);
		assert(after.owner == EmpiresActionOwner::COVER);
	}

	// 2) All stationary special weapons (mortar, mine, turretRocket, scoutBinocular)
	//    are deterministically preempted by COVER and COMMANDER_MOVE with 0 residual conflict.
	for (int kind = 0; kind < 4; ++kind)
	{
		for (int targetOwnerIdx = 0; targetOwnerIdx < 2; ++targetOwnerIdx)
		{
			const EmpiresActionOwner nextOwner = targetOwnerIdx == 0
				? EmpiresActionOwner::COVER
				: EmpiresActionOwner::COMMANDER_MOVE;
			StateSnapshot s;
			if (kind == 0) s.mortarActionActive = true;
			else if (kind == 1) s.mineActionActive = true;
			else if (kind == 2) s.turretRocketActive = true;
			else s.scoutBinocularActive = true;

			assert(HasStationarySpecialWeapon(s));
			assert(BlocksSquadSpatialMove(s));

			ClearCompetingEngineerModes(s, nextOwner);
			assert(!HasStationarySpecialWeapon(s));
			if (nextOwner == EmpiresActionOwner::COVER)
				s.coverScheduleActive = true;
			else
				s.commanderMoveActive = true;

			const EvaluationResult r = Evaluate(s);
			assert(!r.hasConflict);
			assert(r.activeCount == 1);
			assert(r.owner == nextOwner);
		}
	}

	// 3) 66-Hz RPG / HE grenade overlay + COVER: overlay survives COVER preemption and rides
	//    cleanly on top of COVER with 0 owner-conflict while any concurrent stationary weapon clears.
	for (int which = 0; which < 2; ++which)
	{
		StateSnapshot s;
		s.mortarActionActive = true;
		s.mineActionActive = true;
		if (which == 0)
			s.rpgGuideActive = true;
		else
			s.infantryGrenadeActive = true;

		ClearCompetingEngineerModes(s, EmpiresActionOwner::COVER);
		s.coverScheduleActive = true;
		assert(!HasStationarySpecialWeapon(s));
		assert(HasFootCombatOverlay(s));
		const EvaluationResult r = Evaluate(s);
		assert(!r.hasConflict);
		assert(r.activeCount == 1);
		assert(r.owner == EmpiresActionOwner::COVER);
		assert(r.footCombatOverlayActive);
		assert(r.capabilities.requiresPrecisionPitch);
		assert(!r.capabilities.allowsFootWeapons);
		assert((r.capabilities.allowedButtonsMask & kAttack) != 0u);
	}

	// 4) Reverse direction: stationary mortar/mine preempting COVER clears coverScheduleActive.
	{
		StateSnapshot s;
		s.coverScheduleActive = true;
		ClearCompetingEngineerModes(s, EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
		s.mortarActionActive = true;
		assert(!s.coverScheduleActive);
		const EvaluationResult r = Evaluate(s);
		assert(!r.hasConflict);
		assert(r.activeCount == 1);
		assert(r.owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);
	}
}

void testBuildCoverSprintAndShelteredRepairZeroConflictZeroClobber()
{
	// Etappe B1 (3/3): Under-fire cover relocation sprint inside BUILD_ASSIGNMENT ->
	// arrival & continued eng_kit repair in Barracks interior / Leeward shelter.
	// Must produce 0 owner-conflicts and 0 cmd-clobbers across both phases.

	// 1) Preempting stale COVER / SKIRMISH when starting cover sprint leaves single owner.
	{
		StateSnapshot s;
		s.enemyVisible = true;
		s.coverScheduleActive = true;
		s.skirmishPhase = 2;
		s.engineerRepairActionActive = true;

		ClearCompetingEngineerModes(s, EmpiresActionOwner::BUILD_ASSIGNMENT);
		s.engineerRepairActionActive = false; // exterior repair pulse stopped cleanly before sprint
		s.buildAssignStage = 1;
		s.buildAssignCoverSprint = true;
		s.combatEngaged = false;

		assert(!s.coverScheduleActive);
		assert(s.skirmishPhase == 0);
		const EvaluationResult eval = Evaluate(s);
		assert(!eval.hasConflict);
		assert(eval.activeCount == 1);
		assert(eval.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
		assert(!eval.capabilities.allowsFootWeapons);
		assert((eval.capabilities.allowedButtonsMask & kSpeed) != 0u);
		assert((eval.capabilities.blockedButtonsMask & kSpeed) == 0u);

		// Outgoing command sprinting forward with IN_SPEED produces 0 cmd-clobber.
		CmdSnapshot before;
		before.buttons = kForward | kSpeed;
		before.forwardmove = 368.0f;
		CmdSnapshot after = before;
		after.buttons = ApplyFootSprintButton(
			after.buttons, eval.capabilities, s.inVehicle, true, false, s.combatEngaged, after.forwardmove);
		assert((after.buttons & kSpeed) != 0u);
		const CmdClobberResult clobber = EvaluateCmdClobber(eval, s, before, after);
		assert(!clobber.detected);
	}

	// 2) Arrived at shelter: sprint ends cleanly, eng_kit repairs from cover (stage 2 + repair pulse)
	//    with 0 owner-conflict and 0 cmd-clobber.
	{
		StateSnapshot s;
		s.enemyVisible = false;
		s.buildAssignStage = 2;
		s.buildAssignCoverSprint = false;
		s.engineerRepairActionActive = true;

		const EvaluationResult eval = Evaluate(s);
		assert(!eval.hasConflict);
		assert(eval.activeCount == 1);
		assert(eval.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
		assert(!eval.capabilities.allowsFootWeapons);
		assert(eval.capabilities.requiresPrecisionPitch);
		assert((eval.capabilities.allowedButtonsMask & kSpeed) == 0u);
		assert((eval.capabilities.blockedButtonsMask & kSpeed) != 0u);
		assert((eval.capabilities.allowedButtonsMask & kAttack) != 0u);

		CmdSnapshot before;
		before.buttons = kAttack;
		before.forwardmove = 0.0f;
		CmdSnapshot after = before;
		after.buttons = ApplyFootSprintButton(
			after.buttons, eval.capabilities, s.inVehicle, false, false, false, after.forwardmove);
		assert((after.buttons & kSpeed) == 0u);
		assert((after.buttons & kAttack) != 0u);
		const CmdClobberResult clobber = EvaluateCmdClobber(eval, s, before, after);
		assert(!clobber.detected);
	}

	// 3) Safety: if COVER ever overlapped with active buildAssignCoverSprint, Evaluate() surfaces
	//    the conflict rather than masking it (proving our suppression in hurt() is real, not hidden).
	{
		StateSnapshot s;
		s.buildAssignStage = 1;
		s.buildAssignCoverSprint = true;
		s.coverScheduleActive = true;
		const EvaluationResult eval = Evaluate(s);
		assert(eval.hasConflict);
		assert(eval.activeCount == 2);
		assert(eval.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
	}

	// 4) Etappe C2: HEAL_REVIVE kit-deploy work holds engineer kit (!allowsFootWeapons) and suppresses sprint,
	//    while walking to the body keeps firearms enabled; preemption clears reviveKitWork cleanly.
	{
		StateSnapshot sWalk;
		sWalk.reviveActive = true;
		sWalk.reviveKitWork = false;
		const EvaluationResult evalWalk = Evaluate(sWalk);
		assert(!evalWalk.hasConflict);
		assert(evalWalk.owner == EmpiresActionOwner::HEAL_REVIVE);
		assert(evalWalk.capabilities.allowsFootWeapons);

		StateSnapshot sKit;
		sKit.reviveActive = true;
		sKit.reviveKitWork = true;
		const EvaluationResult evalKit = Evaluate(sKit);
		assert(!evalKit.hasConflict);
		assert(evalKit.owner == EmpiresActionOwner::HEAL_REVIVE);
		assert(!evalKit.capabilities.allowsFootWeapons);
		assert((evalKit.capabilities.allowedButtonsMask & kSpeed) == 0u);
		assert((evalKit.capabilities.blockedButtonsMask & kSpeed) != 0u);

		ClearCompetingEngineerModes(sKit, EmpiresActionOwner::VEHICLE);
		assert(!sKit.reviveActive && !sKit.reviveKitWork);
	}

	// 5) Refinery wall chain kit preservation: walking to point 0 holsters kit (preserveKitOnWalk=false),
	//    while stepping 120..180 HU between stored wall chain points (segment > 0, !firstPoint) keeps kit
	//    out (preserveKitOnWalk=true) so Holster() never wipes kit+0x5c4, while still keeping allowsFootWeapons
	//    enabled so combat/hurt immediately switches to a firearm.
	{
		StateSnapshot sApproach;
		sApproach.deployStage = 1;
		sApproach.deployWallChainActive = false;
		const EvaluationResult evalApproach = Evaluate(sApproach);
		assert(!evalApproach.hasConflict);
		assert(evalApproach.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);
		assert(evalApproach.capabilities.allowsFootWeapons);
		assert(!evalApproach.capabilities.preserveKitOnWalk);

		StateSnapshot sChain;
		sChain.deployStage = 1;
		sChain.deployWallChainActive = true;
		const EvaluationResult evalChain = Evaluate(sChain);
		assert(!evalChain.hasConflict);
		assert(evalChain.owner == EmpiresActionOwner::DEPLOYABLE_PLACE);
		assert(evalChain.capabilities.allowsFootWeapons);
		assert(evalChain.capabilities.preserveKitOnWalk);

		StateSnapshot sHeal;
		sHeal.healActive = true;
		const EvaluationResult evalHeal = Evaluate(sHeal);
		assert(evalHeal.owner == EmpiresActionOwner::HEAL_REVIVE);
		assert(evalHeal.capabilities.preserveKitOnWalk);

		StateSnapshot sBuildWalk;
		sBuildWalk.buildAssignStage = 1;
		const EvaluationResult evalBuildWalk = Evaluate(sBuildWalk);
		assert(evalBuildWalk.owner == EmpiresActionOwner::BUILD_ASSIGNMENT);
		assert(!evalBuildWalk.capabilities.preserveKitOnWalk);
	}

	// 6) TODO 69: COVER clears stale buildAssignCoverSprint (low-HP < 20 cover during paused stage-1 walk)
	//    and HEAL_REVIVE clears non-strict commanderMoveActive -> zero owner-conflict in both paths.
	{
		StateSnapshot sCov;
		sCov.buildAssignStage = 1;
		sCov.buildAssignCoverSprint = true;
		ClearCompetingEngineerModes(sCov, EmpiresActionOwner::COVER);
		sCov.coverScheduleActive = true;
		const EvaluationResult evalCov = Evaluate(sCov);
		assert(!sCov.buildAssignCoverSprint);
		assert(sCov.buildAssignStage == 1); // paused build walk preserved!
		assert(!evalCov.hasConflict);
		assert(evalCov.owner == EmpiresActionOwner::COVER);

		StateSnapshot sRev;
		sRev.commanderMoveActive = true;
		ClearCompetingEngineerModes(sRev, EmpiresActionOwner::HEAL_REVIVE);
		sRev.reviveActive = true;
		const EvaluationResult evalRev = Evaluate(sRev);
		assert(!sRev.commanderMoveActive);
		assert(!evalRev.hasConflict);
		assert(evalRev.owner == EmpiresActionOwner::HEAL_REVIVE);
	}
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
	testInfantryGrenadeAndRpgFootCombatOverlay();
	testMedicSeekWaitAndSquadSpatialMoveOwners();
	testStationarySpecialWeaponsVsFootCombatOverlayAndCover();
	testBuildCoverSprintAndShelteredRepairZeroConflictZeroClobber();
	std::puts("bot_empires_action_owner_test: PASS");
	return 0;
}
