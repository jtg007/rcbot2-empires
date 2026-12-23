// Offline unit tests for bot_empires_skirmish_logic.h (TODO 3.25).
#include "bot_empires_skirmish_logic.h"

#include <cmath>
#include <cstdio>
#include <limits>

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

bool Near(float a, float b, float eps = 0.01f)
{
	return std::fabs(a - b) <= eps;
}
} // namespace

void TestVehicleGrenade()
{
	using namespace EmpiresSkirmishLogic;
	VehicleGrenadeInput in;
	in.dist = 600.0f;
	Expect(VehicleGrenadeBlock(in) == nullptr, "rifleman walks up to a parked tank");
	in.gunOnBot = true;
	Expect(VehicleGrenadeBlock(in) != nullptr, "not into its gun alone");
	in.allyNear = true;
	Expect(VehicleGrenadeBlock(in) == nullptr, "with a teammate near he goes");
	in.vehicleSpeed = 300.0f;
	Expect(VehicleGrenadeBlock(in) != nullptr, "no chase of a moving tank");
	in.dist = 300.0f;
	Expect(VehicleGrenadeBlock(in) == nullptr, "passing inside throw range is an opportunity");
	in.healthFraction = 0.2f;
	Expect(VehicleGrenadeBlock(in) == nullptr, "even when hurt");
	in.enemyInfantryDist = 300.0f;
	Expect(VehicleGrenadeBlock(in) != nullptr, "a soldier next to him comes first");
	in = VehicleGrenadeInput();
	in.dist = 1000.0f;
	Expect(VehicleGrenadeBlock(in) != nullptr, "too far for a rifleman");
	in.scout = true;
	Expect(VehicleGrenadeBlock(in) == nullptr, "in reach of a scout");
	in.healthFraction = 0.4f;
	Expect(VehicleGrenadeBlock(in) != nullptr, "hurt scout stays away");
	in.healthFraction = 1.0f;
	in.othersOnTarget = 2;
	Expect(VehicleGrenadeBlock(in) != nullptr, "two teammates are enough");
	in.othersOnTarget = 0;
	in.alreadyStunned = true;
	Expect(VehicleGrenadeBlock(in) != nullptr, "no second stun on a stunned vehicle");

	// Enemy-abort alignment with VehicleGrenadeBlock (TODO 3.22).
	Expect(ShouldAbortBuildingActionForEnemy(false, false, 2000.0f),
		"non-vehicle building action still aborts on any visible enemy");
	Expect(!ShouldAbortBuildingActionForEnemy(true, false, 1500.0f),
		"closing on enemy vehicle does not abort for distant enemy soldier (> 1000 HU)");
	Expect(ShouldAbortBuildingActionForEnemy(true, false, 700.0f),
		"closing on enemy vehicle aborts for mid/close enemy soldier (< 1000 HU)");
	Expect(!ShouldAbortBuildingActionForEnemy(true, true, 650.0f),
		"actively throwing sticky/stun does not abort for enemy soldier beyond 400 HU");
	Expect(ShouldAbortBuildingActionForEnemy(true, true, 300.0f),
		"actively throwing sticky/stun still aborts for close enemy soldier (< 400 HU)");
}

int main()
{
	TestVehicleGrenade();
	using namespace EmpiresSkirmishLogic;

	// 1. Shotgun closes in aggressively.
	{
		SkirmishBandInput in;
		in.weaponMaxRange = 700.0f;
		in.classId = kClassScout;
		const SkirmishBandResult r = ComputeSkirmishBand(in);
		Expect(Near(r.nearDist, 110.0f) && Near(r.farDist, 380.0f), "shotgun band 110..380");
		Expect(Near(r.crouchChance, 0.10f), "shotgun low crouch chance");
		Expect(!r.rocketStandoff, "shotgun not rocket standoff");
	}

	// 2. SMG / pistol holds mid-close range.
	{
		SkirmishBandInput in;
		in.weaponMaxRange = 1600.0f;
		in.classId = kClassEngineer;
		const SkirmishBandResult r = ComputeSkirmishBand(in);
		Expect(Near(r.nearDist, 180.0f) && Near(r.farDist, 650.0f), "SMG band 180..650");
		Expect(Near(r.crouchChance, 0.20f), "SMG crouch chance 0.20");
	}

	// 3. Rifle / 50cal / HMG keeps mid-range discipline.
	{
		SkirmishBandInput in;
		in.weaponMaxRange = 2800.0f;
		in.classId = kClassRifleman;
		const SkirmishBandResult r = ComputeSkirmishBand(in);
		Expect(Near(r.nearDist, 300.0f) && Near(r.farDist, 1050.0f), "rifle/HMG band 300..1050");
		Expect(Near(r.crouchChance, 0.30f), "rifle/HMG crouch chance 0.30");
	}

	// 4. Scout Sniper keeps standoff range (both via WEAP_FL_SCOPE and minRange >= 350).
	{
		SkirmishBandInput in;
		in.weaponMaxRange = 4500.0f;
		in.weaponMinRange = 350.0f;
		in.weaponScoped = true;
		in.classId = kClassScout;
		const SkirmishBandResult r = ComputeSkirmishBand(in);
		Expect(Near(r.nearDist, 550.0f) && Near(r.farDist, 1600.0f), "sniper band 550..1600");
		Expect(Near(r.crouchChance, 0.35f), "sniper crouch chance 0.35");

		// Even without explicit scope flag, minRange >= 350 selects sniper band.
		in.weaponScoped = false;
		const SkirmishBandResult r2 = ComputeSkirmishBand(in);
		Expect(Near(r2.nearDist, 550.0f) && Near(r2.farDist, 1600.0f), "minRange>=350 selects sniper band");
	}

	// 5. Grenadier RPG vs vehicle keeps 550..1300 standoff; vs infantry caps far at 880 and near >= 400.
	{
		SkirmishBandInput in;
		in.weaponMaxRange = 3200.0f;
		in.weaponMinRange = 300.0f;
		in.classId = kClassGrenadier;
		in.enemyInVehicle = true;
		in.grenadierRpgEnabled = true;
		in.hasRocket = true;
		const SkirmishBandResult rv = ComputeSkirmishBand(in);
		Expect(rv.rocketStandoff && Near(rv.nearDist, 550.0f) && Near(rv.farDist, 1300.0f),
			"grenadier RPG vs vehicle 550..1300");

		in.enemyInVehicle = false;
		const SkirmishBandResult ri = ComputeSkirmishBand(in);
		Expect(!ri.rocketStandoff && Near(ri.nearDist, 400.0f) && Near(ri.farDist, 880.0f),
			"grenadier RPG vs soldier 400..880");

		// Grenadier out of rockets falls back to pistol/sidearm near distance, still caps far <= 880.
		in.hasRocket = false;
		in.weaponMaxRange = 1400.0f;
		in.weaponMinRange = 0.0f;
		const SkirmishBandResult rp = ComputeSkirmishBand(in);
		Expect(Near(rp.nearDist, 180.0f) && Near(rp.farDist, 650.0f),
			"grenadier sidearm without rockets uses SMG/pistol band");

		// TODO 65: Grenadier fighting infantry with sidearm/shot-pistol even while carrying RPG
		// keeps sidearm nearDist (does not backpedal to 400 HU).
		in.hasRocket = true;
		in.weaponMaxRange = 900.0f;
		const SkirmishBandResult rsp = ComputeSkirmishBand(in);
		Expect(Near(rsp.nearDist, 110.0f) && Near(rsp.farDist, 380.0f),
			"TODO65-1 grenadier shot-pistol vs infantry keeps 110..380 close band");
		in.weaponMaxRange = 1850.0f;
		const SkirmishBandResult rp2 = ComputeSkirmishBand(in);
		Expect(Near(rp2.nearDist, 180.0f) && Near(rp2.farDist, 650.0f),
			"TODO65-2 grenadier pistol vs infantry keeps 180..650 band");

		// TODO 65: Guided RPG flight duration scales up to 6 s for vehicles and 4 s for buildings.
		Expect(Near(ComputeRpgGuideDurationSec(500.0f, true), 1.5f),
			"TODO65-3 close vehicle RPG holds at least 1.5 s");
		Expect(ComputeRpgGuideDurationSec(3200.0f, true) > 3.2f && ComputeRpgGuideDurationSec(3200.0f, true) < 3.6f,
			"TODO65-4 3200 HU vehicle RPG guides ~3.4 s instead of old 2.5 s cutoff");
		Expect(Near(ComputeRpgGuideDurationSec(9000.0f, true), 6.0f),
			"TODO65-5 long vehicle RPG caps at 6.0 s");
		Expect(Near(ComputeRpgGuideDurationSec(8000.0f, false), 4.0f),
			"TODO65-6 static building RPG caps at 4.0 s");

		// TODO 65: Grenadier mortar wait never withholds weapon when mortar is on cooldown/blocked.
		Expect(ShouldGrenadierWaitForMortar(1500.0f, 700.0f, 4, 2, true, true),
			"TODO65-7 waits for mortar when usable & ready soon with surplus rockets");
		Expect(!ShouldGrenadierWaitForMortar(1500.0f, 700.0f, 4, 2, true, false),
			"TODO65-8 does not return null weapon while mortar is on cooldown/blocked");
		Expect(!ShouldGrenadierWaitForMortar(1500.0f, 700.0f, 2, 2, true, true),
			"TODO65-9 does not defer when at rocket reserve");

		// TODO 66 & 67: Sticky draw distance and idle grenade holster checks.
		Expect(ShouldDrawVehicleGrenadeAtDistance(300.0f) && !ShouldDrawVehicleGrenadeAtDistance(600.0f),
			"TODO67-1 sticky/stun drawn only within 340 HU, not at 600 HU approach");
		Expect(IsIdleGrenadeToHolster("weapon_emp_nf_seismic_grenade", false, false, false),
			"TODO66-1 idle seismic grenade holsters back to primary weapon");
		Expect(IsIdleGrenadeToHolster("weapon_emp_nf_sticky_Stun_grenade", false, false, false),
			"TODO66-2 idle NF mixed-case sticky stun grenade holsters");
		Expect(!IsIdleGrenadeToHolster("weapon_emp_nf_seismic_grenade", true, false, false),
			"TODO66-3 active seismic throw does not prematurely holster");
		Expect(!IsIdleGrenadeToHolster("weapon_emp_nf_seismic_grenade", false, true, false),
			"TODO66-4 inter-throw seismic hold does not holster");
		Expect(!IsIdleGrenadeToHolster("weapon_emp_nf_smg1", false, false, false),
			"TODO66-5 normal firearm is never holstered");
	}

	// 6. Unknown / zero weaponMaxRange falls back cleanly to SMG-class band (1200 HU).
	{
		SkirmishBandInput in;
		const SkirmishBandResult r = ComputeSkirmishBand(in);
		Expect(Near(r.nearDist, 180.0f) && Near(r.farDist, 650.0f), "zero maxRange fallback 180..650");
	}

	// 7. Leave-distance hysteresis (+250 HU floor above band) and cap.
	Expect(Near(ComputeLeaveDist(1050.0f, false, false, false), 1050.0f), "entry leaveDist == farDist");
	Expect(Near(ComputeLeaveDist(1050.0f, true, false, false), 1312.5f), "active hysteresis 1.25x >= +250");
	Expect(Near(ComputeLeaveDist(650.0f, true, false, false), 900.0f), "SMG active hysteresis +250 HU");
	Expect(Near(ComputeLeaveDist(380.0f, true, false, false), 630.0f), "shotgun active hysteresis +250 HU");
	Expect(Near(ComputeLeaveDist(1600.0f, true, false, false), 2000.0f), "sniper active leaveDist capped at 2000");
	Expect(Near(ComputeLeaveDist(1800.0f, true, false, false), 2000.0f), "over-cap leaveDist clamped to 2000");
	Expect(Near(ComputeLeaveDist(650.0f, false, true, false), 1200.0f), "scoutFlank floor 1200");
	Expect(Near(ComputeLeaveDist(650.0f, false, false, true), 1600.0f), "engineerRear floor 1600");

	// 8. Crouch cadence.
	Expect(ShouldCrouchPause(true, false, 200.0f, 0, 0.1f, 0.99f), "stage1Blocked always crouches");
	Expect(!ShouldCrouchPause(false, true, 450.0f, 1, 0.35f, 0.01f), "never crouch-pause below 500 HU");
	Expect(!ShouldCrouchPause(false, true, 600.0f, 1, 0.35f, 0.48f), "500..700 HU caps crouch chance at 0.45");
	Expect(ShouldCrouchPause(false, true, 600.0f, 1, 0.35f, 0.30f), "500..700 HU pauses below 0.35 (under 0.45 cap)");
	Expect(ShouldCrouchPause(false, true, 900.0f, 1, 0.35f, 0.30f), ">700 HU uses full sniper crouch chance 0.35");
	Expect(!ShouldCrouchPause(false, false, 900.0f, 1, 0.35f, 0.05f), "non-strafe mode does not crouch-pause");
	Expect(!ShouldCrouchPause(false, true, 900.0f, 2, 0.35f, 0.05f), "only phase 1 transitions into crouch-pause");

	// 9. Hurt-cover action selection (no legacy CGotoHideSpotSched when navmesh is loaded).
	Expect(DecideHurtCoverAction(true, true, false, true, false) == HURT_COVER_NONE,
		"below damage threshold -> no cover");
	Expect(DecideHurtCoverAction(true, true, true, true, true) == HURT_COVER_NONE,
		"active skirmish with fight_cover owns cover");
	Expect(DecideHurtCoverAction(true, true, false, true, true) == HURT_COVER_USE_NAVMESH,
		"outside skirmish with navmesh -> navmesh hurt-cover");
	Expect(DecideHurtCoverAction(true, true, true, false, true) == HURT_COVER_USE_NAVMESH,
		"skirmish with fight_cover=0 still uses navmesh hurt-cover");
	Expect(DecideHurtCoverAction(false, true, false, true, true) == HURT_COVER_USE_LEGACY_WAYPOINT,
		"cvar off -> legacy fallback");
	Expect(DecideHurtCoverAction(true, false, false, true, true) == HURT_COVER_USE_LEGACY_WAYPOINT,
		"no navmesh loaded -> legacy fallback");

	// 10. Hurt-cover timeout and priority preemption.
	Expect(!ShouldEndHurtCover(2.0f, false, 0.0f, 2.5f, false), "cover continues while moving under cap");
	Expect(!ShouldEndHurtCover(3.0f, true, 1.5f, 2.5f, false), "cover waits until waitDuration elapses");
	Expect(ShouldEndHurtCover(4.0f, true, 2.5f, 2.5f, false), "cover ends after route + wait");
	Expect(ShouldEndHurtCover(6.0f, false, 0.0f, 3.0f, false), "cover hard-capped at 6 s");
	Expect(ShouldEndHurtCover(0.5f, false, 0.0f, 3.0f, true), "higher-priority job ends cover immediately");

	// 11. Cover fire-permission (no cover=holding-fire against visible enemy unless reloading).
	Expect(!ShouldHoldFireInCover(false, true, false, true), "no cover -> never hold fire");
	Expect(ShouldHoldFireInCover(true, false, true, false), "legacy cvar off -> holds fire");
	Expect(!ShouldHoldFireInCover(true, true, true, false), "navmesh cover + visible enemy + loaded -> keep shooting");
	Expect(ShouldHoldFireInCover(true, true, true, true), "navmesh cover + reloading -> hold fire");
	Expect(ShouldHoldFireInCover(true, true, false, false), "navmesh cover + enemy not visible -> hold fire");

	// 3.25b: Empires hurt trigger, 35 % of max health within 2 s, then 9 s cooldown.
	{
		HurtWindow w;
		Expect(!AddHurtDamage(w, 10.0f, 20.0f, 100.0f), "20 HP: no cover yet");
		Expect(AddHurtDamage(w, 11.5f, 20.0f, 100.0f), "40 HP within 2 s: cover");
		Expect(!AddHurtDamage(w, 12.0f, 60.0f, 100.0f), "cooldown: heavy fire right after does not re-trigger");
		Expect(!AddHurtDamage(w, 20.0f, 10.0f, 100.0f), "still in cooldown at 20 s");
		Expect(AddHurtDamage(w, 21.0f, 40.0f, 100.0f), "after the cooldown 40 HP triggers again");
		HurtWindow slow;
		Expect(!AddHurtDamage(slow, 0.0f, 20.0f, 100.0f) && !AddHurtDamage(slow, 2.5f, 20.0f, 100.0f),
			"20 + 20 HP spread over 2.5 s does not trigger (window restarts)");
		HurtWindow none;
		Expect(!AddHurtDamage(none, 0.0f, 50.0f, 0.0f), "unknown max health never triggers");
	}

	// 3.25b: health polling replaces the missing player_hurt event.
	{
		PolledHurtInput in;
		in.lastHealth = 100;
		in.health = 80;
		in.enemySeenAgo = 0.2f;
		PolledHurtDecision d = DecidePolledHurt(in);
		Expect(d.fire && d.damage == 20 && d.passAttacker && d.allowCover && d.interruptEngineer,
			"20 HP with a visible enemy: hurt with attacker, cover allowed, engineer may stop");
		in.enemySeenAgo = 5.0f;
		d = DecidePolledHurt(in);
		Expect(d.fire && !d.passAttacker && d.interruptEngineer, "enemy seen 5 s ago: no attacker, 20 % still interrupts");
		in.health = 90;
		d = DecidePolledHurt(in);
		Expect(d.fire && d.setHurtLook && !d.passAttacker && d.interruptEngineer,
			"Wave 2: unseen 10 HP hit triggers hurt_look and releases unprotected engineer lock");
		in.enemySeenAgo = -1.0f;
		in.health = 99;
		d = DecidePolledHurt(in);
		Expect(d.fire && d.damage == 1 && d.setHurtLook && d.interruptEngineer,
			"Wave 2: 1 HP real damage tick immediately sets hurt_look and interrupts unprotected work");
		in.health = 100;
		Expect(!DecidePolledHurt(in).fire, "0 HP drop: filtered");
		in.health = 70;
		in.worldDamage = true;
		Expect(!DecidePolledHurt(in).fire, "world damage (fall): filtered");
		in.worldDamage = false;
		in.lastHealth = 0;
		Expect(!DecidePolledHurt(in).fire, "no reading from this life: nothing");
		in.lastHealth = 100;
		in.inVehicle = true;
		Expect(!DecidePolledHurt(in).fire, "in a vehicle: nothing");
		in.inVehicle = false;
		in.alive = false;
		Expect(!DecidePolledHurt(in).fire, "dead: nothing");
		in.alive = true;
		in.enabled = false;
		Expect(!DecidePolledHurt(in).fire, "cvar off: nothing");
		in.enabled = true;
		in.health = 120;
		Expect(!DecidePolledHurt(in).fire, "healed: nothing");
		in.health = 50;
		in.buildAssigned = true;
		in.enemySeenAgo = 0.0f;
		d = DecidePolledHurt(in);
		Expect(d.fire && d.setHurtLook && d.passAttacker && !d.allowCover && !d.interruptEngineer,
			"build assignment: hurt_look fires, cover suppressed by build assign");

		Expect(ShouldForceLongRangeHurtCover(true, 3500.0f, 3000.0f),
			"Wave 2: shooter beyond enemy_max_dist triggers immediate cover");
		Expect(!ShouldForceLongRangeHurtCover(true, 2500.0f, 3000.0f),
			"Wave 2: shooter inside enemy_max_dist uses normal 35% hurt cover window");
		Expect(!ShouldForceLongRangeHurtCover(false, 4000.0f, 3000.0f),
			"Wave 2: unknown damage origin does not force long-range cover");
		Expect(!ShouldForceLongRangeHurtCover(true, 4000.0f, 0.0f),
			"Wave 2: enemy_max_dist=0 disables long-range cover override");

		Expect(!BuildAssignBlocksHurtCover(0, false, 100.0f), "no build assign -> cover allowed");
		Expect(BuildAssignBlocksHurtCover(2, false, 2000.0f), "stage 2 building -> suppresses cover");
		Expect(BuildAssignBlocksHurtCover(1, true, 2000.0f), "active repair -> suppresses cover");
		Expect(BuildAssignBlocksHurtCover(1, false, 300.0f), "stage 1 close to site -> suppresses cover");
		Expect(!BuildAssignBlocksHurtCover(1, false, 1800.0f), "stage 1 long open walk -> cover allowed");
	}

	// TODO 18: cohesive skirmish order-pause, flank-hit far-target switch, initial contact cover & stall cap.
	{
		OrderPauseInput in;
		in.orderActive = true;
		in.enemyVisible = true;
		in.enemyDist = 550.0f;
		in.leaveDist = 1050.0f;
		in.classId = kClassRifleman;
		Expect(ShouldSkirmishPauseOrder(in), "rifleman on move order pauses for visible enemy in band");
		in.enemyDist = 1400.0f;
		Expect(!ShouldSkirmishPauseOrder(in), "enemy outside band does not pause order");
		in.enemyDist = 900.0f;
		in.classId = kClassEngineer;
		Expect(!ShouldSkirmishPauseOrder(in), "engineer does not pause for unhurt enemy >= 800 HU");
		in.recentlyHurt = true;
		Expect(ShouldSkirmishPauseOrder(in), "hurt engineer pauses order to fight back");
		in.recentlyHurt = false;
		in.enemyDist = 600.0f;
		Expect(ShouldSkirmishPauseOrder(in), "engineer pauses order for close enemy < 800 HU");
		in.busyAction = true;
		Expect(!ShouldSkirmishPauseOrder(in), "busy action (vehicle/build/revive) never pauses order");
		in.busyAction = false;
		in.enemyInVehicle = true;
		Expect(!ShouldSkirmishPauseOrder(in), "non-RPG bot does not skirmish-pause for vehicle");
		in.rocketStandoff = true;
		in.classId = kClassGrenadier;
		Expect(ShouldSkirmishPauseOrder(in), "grenadier RPG standoff pauses order for vehicle");
		in.humanOrderStrict = true;
		Expect(!ShouldSkirmishPauseOrder(in), "Wave 2: strict human order never pauses for skirmish");
		in.humanOrderStrict = false;

		// Flank-hit switch (Petrov #21: target at 2991 HU, shot from 612 HU).
		Expect(ShouldHurtSwitchFarTarget(true, true, true, 2991.0f, true, 612.0f),
			"shot from 612 HU breaks lock on far target at 2991 HU");
		Expect(!ShouldHurtSwitchFarTarget(true, true, true, 700.0f, true, 500.0f),
			"close fight (< 1100 HU) does not break lock for marginally closer hit");
		Expect(!ShouldHurtSwitchFarTarget(true, true, true, 1400.0f, true, 1200.0f),
			"hit not significantly closer (< 450 margin) keeps current target");
		Expect(ShouldHurtSwitchFarTarget(true, false, false, 0.0f, true, 900.0f),
			"no current enemy always turns toward damage origin");
		Expect(!ShouldHurtSwitchFarTarget(false, true, true, 2991.0f, true, 612.0f),
			"cvar off keeps legacy behaviour");

		// Initial contact cover (12 s cooldown) & no-progress cap.
		Expect(ShouldTryInitialContactCover(true, 0, 0, 600.0f, 300.0f, false),
			"first skirmish decision tries cover at mid range");
		Expect(!ShouldTryInitialContactCover(true, 0, 0, 600.0f, 300.0f, false, true),
			"Wave 2: contact cover respects 12 s cooldown");
		Expect(!ShouldTryInitialContactCover(true, 1, 0, 600.0f, 300.0f, false),
			"initial contact cover only on first step");
		Expect(!ShouldTryInitialContactCover(true, 0, 0, 200.0f, 180.0f, false),
			"close quarters skips initial contact cover");
		Expect(!ShouldEscalateSkirmishNoProgress(21.9f), "under 22 s -> no progress escalation yet");
		Expect(ShouldEscalateSkirmishNoProgress(22.0f), "22 s without progress -> escalate");
	}
	{
		Expect(ShouldEndSkirmishFar(false, true, 0.0f), "legacy: far ends at once");
		Expect(ShouldEndSkirmishFar(true, false, 0.0f), "not active: nothing to keep");
		Expect(!ShouldEndSkirmishFar(true, true, 2.4f), "Wave 2 continuity: < 2.5 s beyond leave keeps the fight");
		Expect(ShouldEndSkirmishFar(true, true, 2.5f), "Wave 2 continuity: 2.5 s beyond leave distance ends it");
		Expect(ShouldSwitchSkirmishTarget(true, true, false), "continuity: new enemy switches target");
		Expect(!ShouldSwitchSkirmishTarget(false, true, false), "legacy: new enemy restarts");
		Expect(!ShouldSwitchSkirmishTarget(true, true, true), "same enemy: no switch");
		Expect(!ShouldSwitchSkirmishTarget(true, false, false), "first contact starts a fight");
	}

	// Wave 2: rcbot_empires_skirmish_min_dist raises close-range floor except shotguns.
	{
		SkirmishBandInput rifle;
		rifle.weaponMaxRange = 2800.0f;
		rifle.classId = kClassRifleman;
		rifle.minDistOverride = 450.0f;
		const SkirmishBandResult rr = ComputeSkirmishBand(rifle);
		Expect(Near(rr.nearDist, 450.0f) && rr.farDist >= 600.0f,
			"Wave 2: minDistOverride raises rifle nearDist to 450");

		SkirmishBandInput smg;
		smg.weaponMaxRange = 1600.0f;
		smg.classId = kClassEngineer;
		smg.minDistOverride = 350.0f;
		const SkirmishBandResult rs = ComputeSkirmishBand(smg);
		Expect(Near(rs.nearDist, 350.0f) && rs.farDist >= 500.0f,
			"Wave 2: minDistOverride raises SMG nearDist to 350");

		SkirmishBandInput shotgun;
		shotgun.weaponMaxRange = 700.0f;
		shotgun.classId = kClassScout;
		shotgun.minDistOverride = 450.0f;
		const SkirmishBandResult rsh = ComputeSkirmishBand(shotgun);
		Expect(Near(rsh.nearDist, 110.0f) && Near(rsh.farDist, 380.0f),
			"Wave 2: shotgun is exempt from minDistOverride");

		// Wave 8: Rifleman / LMG crouch-fire helper.
		Expect(ShouldRifleCrouchFire(true, kClassRifleman, true, 300.0f, false, false),
			"LMG crouches at >= 220 HU even while strafing");
		Expect(!ShouldRifleCrouchFire(true, kClassRifleman, true, 150.0f, true, false),
			"LMG does not crouch at point-blank < 220 HU");
		Expect(ShouldRifleCrouchFire(true, kClassRifleman, false, 500.0f, true, false),
			"Assault rifle crouches at >= 420 HU when stationary");
		Expect(!ShouldRifleCrouchFire(true, kClassRifleman, false, 300.0f, true, false),
			"Assault rifle does not force crouch below 420 HU");
		Expect(!ShouldRifleCrouchFire(true, kClassEngineer, false, 600.0f, true, false),
			"Non-rifleman SMG does not trigger rifle crouch-fire");
		Expect(!ShouldRifleCrouchFire(true, kClassRifleman, true, 500.0f, true, true),
			"Retreating/reloading suppresses crouch-fire");
	}

	// User feedback 04.12.: engineer kit holstering, deconstruct combat abort, unseen hurt cover,
	// and barracks-repair breakout under fire.
	{
		Expect(ShouldHolsterEngineerKit(true, true, true, false, false, false),
			"walking engineer holsters kit back to firearm");
		Expect(!ShouldHolsterEngineerKit(true, true, true, true, false, false),
			"actively building engineer keeps kit when safe");
		Expect(ShouldHolsterEngineerKit(true, true, true, true, true, false),
			"engineer drops kit on visible enemy");
		Expect(ShouldHolsterEngineerKit(true, true, true, true, false, true),
			"engineer drops kit under fire");
		Expect(!ShouldHolsterEngineerKit(false, true, true, false, true, true),
			"cvar off disables kit holstering");

		Expect(WallDeconstructAbortReason(false, 2000.0f, true, 0) != nullptr,
			"deconstruct aborts under fire");
		Expect(WallDeconstructAbortReason(true, 900.0f, false, 0) != nullptr,
			"deconstruct aborts when enemy visible within 1400 HU");
		Expect(WallDeconstructAbortReason(false, 2000.0f, false, 2) != nullptr,
			"deconstruct skips structure defended by >= 2 enemies");
		Expect(WallDeconstructAbortReason(false, 2000.0f, false, 1) == nullptr,
			"safe deconstruct allowed");

		HurtWindow w;
		Expect(!AddHurtDamageEx(w, 10.0f, 20.0f, 100.0f, false),
			"seen shooter still requires 35% HP for cover");
		HurtWindow wUnseen;
		Expect(AddHurtDamageEx(wUnseen, 10.0f, 20.0f, 100.0f, true),
			"unseen shooter with valid origin triggers cover at >= 18% HP");
		Expect(!AddHurtDamageEx(wUnseen, 12.0f, 25.0f, 100.0f, true),
			"unseen shooter cover still respects 9 s cooldown");

		Expect(ShouldBreakBarracksRepairUnderFire(45, false, 1000.0f),
			"barracks repair breaks out below 50 HP");
		Expect(ShouldBreakBarracksRepairUnderFire(85, true, 300.0f),
			"barracks repair breaks out on close-range fire (< 450 HU)");
		Expect(!ShouldBreakBarracksRepairUnderFire(85, true, 1200.0f),
			"healthy barracks repair holds against distant grazing hit");
		Expect(ShouldAbortBarracksRepairForCloseEnemy(true, 180.0f),
			"barracks repair aborts for visible enemy inside barracks");
		Expect(ShouldAbortBarracksRepairForCloseEnemy(true, 650.0f),
			"barracks repair aborts at doorway threshold (650 HU)");
		Expect(!ShouldAbortBarracksRepairForCloseEnemy(true, 900.0f),
			"barracks repair holds against distant visible enemy (> 650 HU)");
		Expect(!ShouldAbortBarracksRepairForCloseEnemy(false, 180.0f),
			"barracks repair does not abort for unseen enemy");

		// TODO 26 & 3.25 (AP 6): Continuous skirmish sight grace & anti-infantry HE grenade gating.
		Expect(SkirmishSightGrace(true, false) == 2.5f && SkirmishSightGrace(false, true) == 2.5f &&
			SkirmishSightGrace(false, false) == 1.0f,
			"AP6-1 skirmish sight grace stays 2.5 s when continuity or paused-order is active");

		InfantryGrenadeInput g;
		g.hasHeGrenade = true;
		g.ammo = 2;
		g.dist = 550.0f;
		g.healthFraction = 0.85f;
		g.clusteredEnemies = 2;
		Expect(ShouldThrowInfantryGrenade(g), "AP6-2 throws HE grenade at 2+ clustered enemies in range");
		g.allyTooClose = true;
		Expect(!ShouldThrowInfantryGrenade(g), "AP6-3 blocks HE grenade when ally is within splash radius");
		g.allyTooClose = false;
		g.clusteredEnemies = 1;
		g.enemyDuckedInCover = false;
		Expect(!ShouldThrowInfantryGrenade(g), "AP6-4 does not waste HE grenade on single open-ground enemy");
		g.enemyDuckedInCover = true;
		Expect(ShouldThrowInfantryGrenade(g), "AP6-5 throws HE grenade at enemy who ducked behind cover");
		g.dist = 250.0f;
		Expect(!ShouldThrowInfantryGrenade(g), "AP6-6 blocks HE grenade too close (< 340 HU)");
		g.dist = 550.0f;
		g.healthFraction = 0.20f;
		Expect(!ShouldThrowInfantryGrenade(g), "AP6-7 skips grenade swap when critically low HP");

		// Etappe 3b: HE grenade lob pitch normalizes Source VectorAngles (270..360) upward
		// pitches via NormalizePitchDeg() instead of clamping 345 deg down to +45 deg.
		const float kNan = (std::numeric_limits<float>::quiet_NaN)();
		const float kInf = (std::numeric_limits<float>::infinity)();
		Expect(Near(ClampInfantryGrenadePitchDeg(345.0f), -15.0f),
			"Etappe3b-1 upward VectorAngles 345 deg normalizes to -15 deg lob");
		Expect(Near(ClampInfantryGrenadePitchDeg(355.3f), -4.7f),
			"Etappe3b-2 shallow upward 355.3 deg normalizes to -4.7 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(300.0f), -60.0f),
			"Etappe3b-3 high upward 300 deg normalizes to -60 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(290.0f), -70.0f),
			"Etappe3b-4 exact upward clamp boundary 290 deg -> -70 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(280.0f), -70.0f),
			"Etappe3b-5 steep upward 280 deg clamps to -70 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(270.0f), -70.0f),
			"Etappe3b-6 straight up 270 deg clamps to -70 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(0.0f), 0.0f),
			"Etappe3b-7 level 0 deg stays 0 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(360.0f), 0.0f),
			"Etappe3b-8 wraparound 360 deg normalizes to 0 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(-375.0f), -15.0f),
			"Etappe3b-9 negative wraparound -375 deg normalizes to -15 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(30.0f), 30.0f),
			"Etappe3b-10 downward 30 deg stays 30 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(45.0f), 45.0f),
			"Etappe3b-11 exact downward clamp boundary 45 deg stays 45 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(65.0f), 45.0f),
			"Etappe3b-12 steep downward 65 deg clamps to +45 deg");
		Expect(Near(ClampInfantryGrenadePitchDeg(kNan), 0.0f) &&
			Near(ClampInfantryGrenadePitchDeg(kInf), 0.0f) &&
			Near(ClampInfantryGrenadePitchDeg(-kInf), 0.0f),
			"Etappe3b-13 non-finite pitch guards cleanly to 0 deg");

		// TODO 61: Real Empires HMG/.50cal crouch classification, fire-first contact cover,
		// and aggressive corner pursuit vs defensive sight grace.
		Expect(IsHeavyAutoOrPrecisionRifle("weapon_emp_nf_hmg") &&
			IsHeavyAutoOrPrecisionRifle("weapon_emp_imp_hmg") &&
			IsHeavyAutoOrPrecisionRifle("weapon_emp_nf_50cal") &&
			!IsHeavyAutoOrPrecisionRifle("weapon_emp_nf_rifle") &&
			!IsHeavyAutoOrPrecisionRifle("weapon_emp_nf_smg1") &&
			!IsHeavyAutoOrPrecisionRifle(nullptr),
			"TODO61-SK1 real HMG and NF .50cal classnames activate heavy-auto crouch accuracy");
		Expect(!ShouldTryContactCoverAfterOpening(true, 0, 0, 600.0f, 300.0f, false, false, false, false),
			"TODO61-SK2 unpressured fresh contact opens fire first before ducking into cover");
		Expect(ShouldTryContactCoverAfterOpening(true, 1, 0, 600.0f, 300.0f, false, false, false, false),
			"TODO61-SK3 after opening exchange (steps==1) contact cover activates cleanly");
		Expect(ShouldTryContactCoverAfterOpening(true, 0, 0, 600.0f, 300.0f, false, false, true, false) &&
			ShouldTryContactCoverAfterOpening(true, 0, 0, 600.0f, 300.0f, false, false, false, true),
			"TODO61-SK4 hurt or outnumbered bot still takes immediate step-0 contact cover");
		Expect(Near(SkirmishSightGraceEx(true, false, 0.90f, false, false), kSkirmishAggressivePushSightGrace),
			"TODO61-SK5 healthy unpressured bot pushes corners quickly after 0.70 s sight loss");
		Expect(Near(SkirmishSightGraceEx(true, false, 0.45f, false, false), kSkirmishDefensiveSightGrace) &&
			Near(SkirmishSightGraceEx(true, false, 0.95f, true, false), kSkirmishDefensiveSightGrace) &&
			Near(SkirmishSightGraceEx(true, false, 0.95f, false, true), kSkirmishDefensiveSightGrace),
			"TODO61-SK6 hurt, outnumbered, or reloading bot keeps 1.60 s defensive sight grace");
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("skirmish logic tests PASS\n");
	return 0;
}
