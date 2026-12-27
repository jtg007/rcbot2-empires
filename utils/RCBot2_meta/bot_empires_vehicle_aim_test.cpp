// Offline unit tests for bot_empires_vehicle_aim.h (TODO 3.21 / 3.21a / 3.10f)
// and bot_empires_vehicle_push_contract.h (Etappe A3).
#include "bot_empires_vehicle_aim.h"
#include "bot_empires_vehicle_push_contract.h"

#include <cmath>
#include <cstdio>
#include <cstring>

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

bool Near(float a, float b, float eps = 0.05f)
{
	return std::fabs(a - b) <= eps;
}
} // namespace

int main()
{
	using namespace EmpiresVehicleAim;

	// 1. Angle normalization & wrap-around yaw error.
	Expect(Near(YawErrorDeg(179.0f, -179.0f), 2.0f), "wrap-around yaw error across +-180");
	Expect(Near(YawErrorDeg(-170.0f, 175.0f), 15.0f), "wrap-around yaw error 15 deg");
	Expect(HasRotatableTurret(true, -180.0f, 180.0f), "360 turret is rotatable");
	Expect(!HasRotatableTurret(true, 0.0f, 0.0f), "fixed weapon (min==max) is not rotatable");
	Expect(!HasRotatableTurret(false, -180.0f, 180.0f), "null turret is not rotatable");

	// 2. TurretAlignedToFire: MG (8 deg), cannon (12 deg), settle time, fallback timeout, turret-free.
	{
		TurretAlignInput in;
		in.turretYawDeg = 90.0f;
		in.wantYawDeg = 96.0f; // 6 deg off
		in.infantryTarget = true;
		in.aimedForSeconds = 0.2f;
		Expect(!TurretAlignedToFire(in).canFire, "blocked during initial 0.4 s settle");

		in.aimedForSeconds = 0.5f;
		const TurretAlignResult rMgOk = TurretAlignedToFire(in);
		Expect(rMgOk.canFire && !rMgOk.fallbackEscalated, "MG fires at 6 deg error after 0.5 s");

		in.wantYawDeg = 100.0f; // 10 deg off: too wide for MG, OK for cannon
		Expect(!TurretAlignedToFire(in).canFire, "MG holds fire at 10 deg yaw error");

		in.infantryTarget = false;
		Expect(TurretAlignedToFire(in).canFire, "cannon fires at 10 deg yaw error (<= 12 deg)");

		in.wantYawDeg = 120.0f; // 30 deg off
		Expect(!TurretAlignedToFire(in).canFire, "cannon holds fire at 30 deg yaw error");

		in.aimedForSeconds = 2.5f;
		const TurretAlignResult rEsc = TurretAlignedToFire(in);
		Expect(rEsc.canFire && rEsc.fallbackEscalated, "2.5 s timeout releases fire with escalation");

		// No rotatable turret -> legacy 1.2 s timer.
		in.hasRotatableTurret = false;
		in.aimedForSeconds = 1.0f;
		Expect(!TurretAlignedToFire(in).canFire, "non-rotatable turret waits for legacy 1.2 s");
		in.aimedForSeconds = 1.3f;
		const TurretAlignResult rLegacy = TurretAlignedToFire(in);
		Expect(rLegacy.canFire && !rLegacy.fallbackEscalated, "non-rotatable turret fires after 1.2 s without escalation");
	}

	// 2b. Distance-scaled MG alignment tolerance, chest aim height, front-to-rear pitch blend, and MG parallax.
	{
		Expect(Near(MgAlignToleranceDeg(0.0f), 8.0f), "zero range keeps default 8 deg MG tolerance");
		Expect(Near(MgAlignToleranceDeg(300.0f), 8.0f), "close range clamps at 8 deg MG tolerance");
		Expect(MgAlignToleranceDeg(600.0f) > 5.5f && MgAlignToleranceDeg(600.0f) < 5.9f, "600 HU MG tolerance ~5.7 deg");
		Expect(Near(MgAlignToleranceDeg(860.0f), 4.0f, 0.05f), "860 HU MG tolerance ~4.0 deg");
		Expect(Near(MgAlignToleranceDeg(1100.0f), 4.0f), "1100 HU MG tolerance clamps at 4.0 deg");

		TurretAlignInput in;
		in.turretYawDeg = 90.0f;
		in.wantYawDeg = 96.0f; // 6 deg off: OK close (300 HU), too wide at 850 HU
		in.infantryTarget = true;
		in.aimedForSeconds = 0.5f;
		in.targetRange = 300.0f;
		Expect(TurretAlignedToFire(in).canFire, "MG fires at 6 deg error when close (300 HU)");
		in.targetRange = 850.0f;
		Expect(!TurretAlignedToFire(in).canFire, "MG holds fire at 6 deg error at 850 HU");
		in.wantYawDeg = 93.0f; // 3 deg off: aligned at 850 HU (no false weave stall)
		Expect(TurretAlignedToFire(in).canFire, "MG fires at 3 deg error at 850 HU");

		Expect(Near(InfantryAimHeight(72.0f), 48.96f, 0.1f), "standing soldier chest height ~49 HU");
		Expect(Near(InfantryAimHeight(36.0f), 22.32f, 0.1f), "crouching soldier chest height ~22 HU");
		Expect(Near(InfantryAimHeight(16.0f), 8.0f, 0.1f), "prone soldier aim height ~8 HU");

		// TODO 24: repair pad aims at platform instead of empty air under crane arm.
		Expect(Near(BuildingAimZ("emp_building_repairstation", 30.0f, 28.0f, 334.0f), 58.0f, 0.1f),
			"repair pad aims at platform (~origin+28) instead of box midpoint (182)");
		Expect(Near(BuildingAimZ("emp_building_repairstation", 30.0f, 28.0f, 60.0f), 45.0f, 0.1f),
			"short repair pad clamps to halfway between origin and roof");
		Expect(Near(BuildingAimZ("emp_building_refinery", -190.0f, -326.0f, 32.0f), -79.0f, 0.1f),
			"map refinery with deep below-ground bounds keeps halfway-to-roof aim");
		Expect(Near(BuildingAimZ("emp_building_barracks", 0.0f, 0.0f, 180.0f), 90.0f, 0.1f),
			"standard building aims halfway between origin and roof");

		float minP = 0.0f, maxP = 0.0f;
		BlendedPitchLimits(90.0f, -30.0f, 10.0f, -30.0f, 3.0f, minP, maxP);
		Expect(Near(minP, -30.0f) && Near(maxP, 10.0f), "front localYaw=90 uses full front pitch limit");
		BlendedPitchLimits(-90.0f, -30.0f, 10.0f, -30.0f, 3.0f, minP, maxP);
		Expect(Near(minP, -30.0f) && Near(maxP, 3.0f), "rear localYaw=-90 uses rear pitch limit");
		BlendedPitchLimits(180.0f, -30.0f, 10.0f, -30.0f, 3.0f, minP, maxP);
		Expect(Near(minP, -30.0f) && Near(maxP, 6.5f), "side localYaw=180 blends halfway between front and rear");

		// MG parallax aim shift: matches measured NF Heavy X-ray (dist=768, behind=508 -> +11.95 HU right).
		float rShift = 0.0f, uShift = 0.0f;
		Expect(HasMgParallaxOffset(5, false) && !HasMgParallaxOffset(2, false) && !HasMgParallaxOffset(13, false),
			"parallax offset active for NF Heavy, inactive for coaxial NF Light / BE Heavy");
		MgParallaxAimShift(5, false, 768.0f, 508.0f, rShift, uShift);
		Expect(Near(rShift, 11.95f, 0.2f) && Near(uShift, -0.96f, 0.2f),
			"NF Heavy flat-ground parallax shifts aim +12 HU right");
		MgParallaxAimShift(5, false, 800.0f, -1.0f, rShift, uShift);
		Expect(Near(rShift, 31.2f, 0.1f) && Near(uShift, -2.5f, 0.1f),
			"NF Heavy skyline (no hit behind) shifts by full -mgOffset");
		MgParallaxAimShift(5, false, 800.0f, 0.0f, rShift, uShift);
		Expect(Near(rShift, 0.0f) && Near(uShift, 0.0f),
			"wall directly behind target requires zero parallax shift");
		MgParallaxAimShift(11, false, 800.0f, 400.0f, rShift, uShift);
		Expect(rShift < -8.0f && rShift > -10.0f && Near(uShift, 0.0f),
			"BE Medium (+30 HU right MG) shifts aim left");
		MgParallaxAimShift(3, false, 800.0f, 400.0f, rShift, uShift);
		Expect(uShift < -5.0f && uShift > -8.0f,
			"NF Medium (+20 HU roof MG) shifts aim down");
		MgParallaxAimShift(5, true, 800.0f, 400.0f, rShift, uShift);
		Expect(Near(rShift, 0.0f), "NF Heavy dual-cannon centered MG has zero lateral parallax shift");
	}

	// 3. ChooseBallistics: MG hitscan, cannon 3300+drop, missile-only 2300 flat.
	{
		const BallisticsResult bInf = ChooseBallistics(900.0f, true, true, true);
		Expect(bInf.mode == BALLISTICS_HITSCAN && Near(bInf.flightTime, 0.0f) && Near(bInf.gravityDropZ, 0.0f),
			"infantry MG is hitscan with zero lead and zero drop");

		const BallisticsResult bCan = ChooseBallistics(3300.0f, false, true, true);
		Expect(bCan.mode == BALLISTICS_CANNON && Near(bCan.flightTime, 1.0f) && Near(bCan.gravityDropZ, 150.0f),
			"cannon at 3300 HU has t=1.0 s and drop=150 HU");

		const BallisticsResult bMis = ChooseBallistics(2300.0f, false, false, true);
		Expect(bMis.mode == BALLISTICS_MISSILE && Near(bMis.flightTime, 1.0f) && Near(bMis.gravityDropZ, 0.0f),
			"missile-only at 2300 HU has t=1.0 s and zero gravity drop");

		const float pos[3] = { 100.0f, 200.0f, 50.0f };
		const float vel[3] = { 150.0f, -50.0f, 0.0f };
		float aim[3] = {};
		ComputeLeadAimPoint(pos, vel, bInf, aim);
		Expect(Near(aim[0], 100.0f) && Near(aim[1], 200.0f) && Near(aim[2], 50.0f),
			"hitscan lead keeps exact target position");
		ComputeLeadAimPoint(pos, vel, bCan, aim);
		Expect(Near(aim[0], 250.0f) && Near(aim[1], 150.0f) && Near(aim[2], 200.0f),
			"cannon lead applies velocity + gravity compensation");
	}

	// 4. 1-tick fire-group switch guard.
	{
		// Already in desired group -> no switch, fire allowed.
		const FireGroupDecision same = DecideFireGroupSwitch(true, 1, 2, true, true, 10.0f, 0.0f);
		Expect(!same.sendSwitch && !same.suppressFireThisTick && same.wantGroup == 1,
			"infantry in group 2 fires immediately");

		// Group 1 -> Group 2 on infantry: sends switch AND suppresses fire this tick.
		const FireGroupDecision sw = DecideFireGroupSwitch(true, 0, 2, true, true, 10.0f, 0.0f);
		Expect(sw.sendSwitch && sw.suppressFireThisTick && sw.wantGroup == 1,
			"switch tick sends emp_change_vehicweap and suppresses stale-group fire");

		// Next tick (0.1 s later) while server has not yet updated m_iGroup: keep suppressing fire.
		const FireGroupDecision grace = DecideFireGroupSwitch(true, 0, 2, true, true, 10.1f, 10.0f);
		Expect(!grace.sendSwitch && grace.suppressFireThisTick,
			"grace window holds fire until group change is read back");

		// After grace window (0.5 s later) if group still did not change: do not deadlock.
		const FireGroupDecision timeout = DecideFireGroupSwitch(true, 0, 2, true, true, 10.5f, 10.0f);
		Expect(!timeout.sendSwitch && !timeout.suppressFireThisTick,
			"after grace window, fire is released instead of deadlocking");

		// Single-group or missiles off -> no switch, no suppression.
		const FireGroupDecision single = DecideFireGroupSwitch(true, 0, 1, true, true, 10.0f, 0.0f);
		Expect(!single.sendSwitch && !single.suppressFireThisTick, "single-group vehicle never switches");
	}

	// 5. Cross-group weapon & ammo summarization.
	{
		constexpr int kAttack = 1;
		constexpr int kAttack2 = 2048;
		std::int32_t weapons[8] = { 12, 0, 27, 255, 255, 255, 255, 255 }; // cannon, MG, missile
		std::int32_t ammo[8]    = {  0, 60,  4,   0,   0,   0,   0,   0 }; // cannon empty, missile loaded
		std::int32_t clips[8]   = {  0,  4,  3,   0,   0,   0,   0,   0 };
		std::uint8_t modes[8]   = {  0,  1,  0,   0,   0,   0,   0,   0 }; // MG=a1, cannon+missile=a2
		std::uint8_t groups[48] = {};
		// Group 0 (UI 1): cannon + MG + missile. Group 1 (UI 2): cannon + MG.
		groups[0 * 6 + 0] = 1; groups[0 * 6 + 1] = 1;
		groups[1 * 6 + 0] = 1; groups[1 * 6 + 1] = 1;
		groups[2 * 6 + 0] = 1;

		// Active group 1 (UI group 2, infantry): cannon is empty, missile is ONLY in group 0!
		const TurretWeaponSummary s2 = SummarizeTurretWeapons(weapons, ammo, clips, modes, groups, 1, kAttack, kAttack2);
		Expect(s2.valid && s2.weaponGroupCount == 2, "two groups detected");
		Expect(s2.mgPure == kAttack && s2.mgMixed == 0, "pure MG on IN_ATTACK in group 2");
		Expect(!s2.activeCannonLoaded && !s2.activeMissileLoaded, "neither cannon nor missile loaded in group 2");
		Expect(s2.cannonPresent && !s2.cannonLeft && s2.cannonTotal == 0, "cannon counted empty");
		Expect(s2.missilePresent && s2.missileLeft && s2.missileTotal == 7,
			"group-1 missiles still visible in cross-group totals while active group is 2");
		Expect(s2.heavyPresent && s2.heavyLeft && !ShouldRetreatForLoadoutOrAmmo(s2),
			"does NOT falsely trigger ammo retreat in group 2 while group 1 has missiles");

		// Active group 0 (UI group 1, armour): missile is loaded -> armour mask active, ballistics picks missile.
		const TurretWeaponSummary s1 = SummarizeTurretWeapons(weapons, ammo, clips, modes, groups, 0, kAttack, kAttack2);
		Expect(s1.armour == kAttack2 && !s1.activeCannonLoaded && s1.activeMissileLoaded,
			"group 1 sees loaded missile on IN_ATTACK2");
		const BallisticsResult bm = ChooseBallistics(1150.0f, false, s1.activeCannonLoaded, s1.activeMissileLoaded);
		Expect(bm.mode == BALLISTICS_MISSILE, "empty cannon + loaded missile selects flat missile ballistics");

		// Now empty missiles too -> ammo retreat triggers.
		ammo[2] = 0; clips[2] = 0;
		const TurretWeaponSummary sEmpty = SummarizeTurretWeapons(weapons, ammo, clips, modes, groups, 1, kAttack, kAttack2);
		Expect(sEmpty.heavyPresent && !sEmpty.heavyLeft && ShouldRetreatForLoadoutOrAmmo(sEmpty),
			"both cannon and missiles empty triggers ammo retreat");

		// Mixed button (MG + cannon both on mode 1) triggers loadout refit even with ammo left.
		ammo[0] = 40;
		modes[0] = 1;
		const TurretWeaponSummary sMixed = SummarizeTurretWeapons(weapons, ammo, clips, modes, groups, 0, kAttack, kAttack2);
		Expect(sMixed.mgMixed == kAttack && sMixed.mgPure == 0 && ShouldRetreatForLoadoutOrAmmo(sMixed),
			"shared MG+cannon button detected as mgMixed and triggers refit");

		// TODO 23: CanDamageArmour distinguishes empty tanks & MG-only APCs from armed tanks.
		Expect(CanDamageArmour(false, 0, false), "unknown weapons fall back to CanDamageArmour=true");
		Expect(CanDamageArmour(true, s1.armour, s1.heavyLeft), "loaded missile group can damage armour");
		Expect(CanDamageArmour(true, s2.armour, s2.heavyLeft), "infantry group with group-1 missiles still can damage armour");
		Expect(!CanDamageArmour(true, sEmpty.armour, sEmpty.heavyLeft),
			"tank with empty cannon and empty missiles cannot damage armour");

		std::int32_t apcWeapons[8] = { 7, 255, 255, 255, 255, 255, 255, 255 }; // standard MG only
		std::int32_t apcAmmo[8]    = { 124, 0, 0, 0, 0, 0, 0, 0 };
		std::int32_t apcClips[8]   = { 5, 0, 0, 0, 0, 0, 0, 0 };
		std::uint8_t apcModes[8]   = { 1, 0, 0, 0, 0, 0, 0, 0 };
		std::uint8_t apcGroups[48] = {};
		apcGroups[0] = 1;
		const TurretWeaponSummary sApcMg = SummarizeTurretWeapons(apcWeapons, apcAmmo, apcClips, apcModes, apcGroups, 0, kAttack, kAttack2);
		Expect(sApcMg.valid && sApcMg.activeMgLeft && !CanDamageArmour(true, sApcMg.armour, sApcMg.heavyLeft),
			"MG-only APC cannot damage armour (keeps MG for infantry only)");

		// Armour-piercing MG (ID 8) can still damage armour via activeArmourMask.
		apcWeapons[0] = 8;
		const TurretWeaponSummary sApcAp = SummarizeTurretWeapons(apcWeapons, apcAmmo, apcClips, apcModes, apcGroups, 0, kAttack, kAttack2);
		Expect(sApcAp.valid && CanDamageArmour(true, sApcAp.armour, sApcAp.heavyLeft),
			"AP-MG APC can damage armour");
	}

	// Wave 3 (Task 5): Human-like vehicle aim error & building/turret no-damage guard.
	{
		VehicleAimErrorInput in;
		in.errorScale = 1.0f;
		in.stationaryBuilding = false;
		in.infantryTarget = true;
		in.range = 800.0f;
		in.timeOnTarget = 0.0f;
		in.ownSpeed = 200.0f;
		in.targetSpeed = 220.0f;
		in.aimSkill = 0.75f;
		in.bellYaw = 0.5f;
		in.bellPitch = 0.5f;

		const VehicleAimErrorOffset fresh = ComputeVehicleAimError(in);
		Expect(fresh.rightOffset > 5.0f && fresh.upOffset > 1.0f,
			"fresh target switch with movement produces noticeable human aim error");

		// Settling on target reduces error.
		VehicleAimErrorInput settledIn = in;
		settledIn.timeOnTarget = 1.5f;
		settledIn.ownSpeed = 0.0f;
		settledIn.targetSpeed = 0.0f;
		const VehicleAimErrorOffset settled = ComputeVehicleAimError(settledIn);
		Expect(settled.rightOffset > 0.0f && settled.rightOffset < fresh.rightOffset,
			"stationary settled tracking shrinks aim error below fresh moving shot");

		// Stationary buildings are completely exempt (preserves K4 building destruction).
		VehicleAimErrorInput bldIn = in;
		bldIn.stationaryBuilding = true;
		bldIn.infantryTarget = false;
		const VehicleAimErrorOffset bldErr = ComputeVehicleAimError(bldIn);
		Expect(bldErr.rightOffset == 0.0f && bldErr.upOffset == 0.0f,
			"stationary buildings get zero aim error");

		// CVar scale = 0 restores exact legacy aim.
		VehicleAimErrorInput offIn = in;
		offIn.errorScale = 0.0f;
		const VehicleAimErrorOffset offErr = ComputeVehicleAimError(offIn);
		Expect(offErr.rightOffset == 0.0f && offErr.upOffset == 0.0f,
			"errorScale=0 produces exact aim");

		// Building/turret no-damage guard (fence/railing blocker).
		Expect(EvaluateStructureNoDamage(3.0f, 200, 200, false, 0) == 0,
			"no-damage guard waits until 4 s before stage 1");
		Expect(EvaluateStructureNoDamage(4.2f, 200, 200, false, 0) == 1,
			"no-damage guard escalates to stage 1 (reposition) at >= 4 s");
		Expect(EvaluateStructureNoDamage(8.2f, 200, 200, false, 1) == 2,
			"no-damage guard escalates to stage 2 (skip target) at >= 8 s");
		Expect(EvaluateStructureNoDamage(6.0f, 200, 150, false, 0) == 0,
			"real HP loss suppresses no-damage escalation");
		Expect(EvaluateStructureNoDamage(9.0f, 200, 200, true, 1) == 0,
			"active enemy repair suppresses no-damage escalation");

		// Wave 7: Weapon-specific ballistics lookup.
		float railSpeed = 0.0f, railGrav = 1.0f;
		CannonBallisticsForWeapon(20, railSpeed, railGrav);
		Expect(railSpeed >= 3600.0f && railGrav <= 0.1f, "railgun has high speed & flat arc");
		float plasmaSpeed = 0.0f, plasmaGrav = 1.0f;
		CannonBallisticsForWeapon(18, plasmaSpeed, plasmaGrav);
		Expect(plasmaSpeed >= 3000.0f && plasmaSpeed < 3600.0f, "plasma cannon ballistics valid");
		Expect(MissileSpeedForWeapon(36) >= 1000.0f, "homing missile speed lookup valid");
		const BallisticsResult chosenRail = ChooseBallistics(2000.0f, false, true, false, 20, 27);
		const BallisticsResult chosenStd = ChooseBallistics(2000.0f, false, true, false, 12, 27);
		Expect(chosenRail.flightTime < chosenStd.flightTime && chosenRail.gravityDropZ < chosenStd.gravityDropZ,
			"ChooseBallistics uses cannonWeaponId for faster flatter railgun arc");
	}
	{
		// TODO 43: Anti-infantry MG classification, cannon fallback when tank only has AP MG,
		// and infantry target-finish hysteresis.
		Expect(IsAntiInfantryMgId(0) && IsAntiInfantryMgId(2) && IsAntiInfantryMgId(6) && IsAntiInfantryMgId(7),
			"Std MG / .50 Cal / Chain Gun / Med Chain Gun are anti-infantry MGs");
		Expect(!IsAntiInfantryMgId(9) && !IsAntiInfantryMgId(4) && !IsAntiInfantryMgId(1) && !IsAntiInfantryMgId(10),
			"Plasma HMG / DU MG / Bio MG / HE MG are NOT anti-infantry MGs");

		std::int32_t wPlasma[8] = { 18, 9, -1, -1, -1, -1, -1, -1 }; // Plasma Cannon + Plasma HMG
		std::int32_t aPlasma[8] = { 1, 100, 0, 0, 0, 0, 0, 0 };
		std::int32_t cPlasma[8] = { 30, 500, 0, 0, 0, 0, 0, 0 };
		std::uint8_t mPlasma[8] = { 0, 1, 0, 0, 0, 0, 0, 0 }; // cannon=ATTACK2, mg=ATTACK
		std::uint8_t gPlasma[48] = {};
		gPlasma[0 * 6 + 0] = 1;
		gPlasma[1 * 6 + 0] = 1;
		const TurretWeaponSummary sp = SummarizeTurretWeapons(wPlasma, aPlasma, cPlasma, mPlasma, gPlasma, 0, 1, 2);
		Expect(sp.valid && sp.mgPure == 1 && sp.antiInfMgPure == 0 && !sp.anyAntiInfMgLeft && sp.heavyInf == 2,
			"Plasma HMG tank reports antiInfMgPure=0 and heavyInf=ATTACK2");
		const char* why = nullptr;
		const int btnFar = SelectInfantryWeaponButton(true, sp.antiInfMgPure, sp.mgPure, sp.mgMixed,
			sp.activeMgLeft, sp.anyAntiInfMgLeft, sp.heavyInf, 700.0f, 1200.0f, 1, why);
		Expect(btnFar == 2 && std::strcmp(why, "cannon-inf") == 0,
			"Plasma-HMG-only tank uses cannon splash against infantry at 700 HU");
		const int btnClose = SelectInfantryWeaponButton(true, sp.antiInfMgPure, sp.mgPure, sp.mgMixed,
			sp.activeMgLeft, sp.anyAntiInfMgLeft, sp.heavyInf, 150.0f, 1200.0f, 1, why);
		Expect(btnClose == 1 && std::strcmp(why, "mg-ap-fallback") == 0,
			"Plasma-HMG-only tank avoids self-splash cannon < 220 HU and falls back to MG");

		// Target-finish hysteresis: wounded current target beats a slightly closer fresh target.
		const float curWounded = ScoreInfantryTargetForVehicle(650.0f, true, 5, 100);
		const float otherFresh = ScoreInfantryTargetForVehicle(420.0f, false, 100, 100);
		Expect(curWounded < otherFresh,
			"wounded current infantry target (5 HP at 650 HU) beats fresh soldier at 420 HU");

		// Playtest 06.12. (162152): APC enemy-base clamp prevents staging inside enemy main base.
		float cx = 0.0f, cy = 0.0f;
		const bool clampedMain = ClampApcEnemyAnchor2D(0.0f, -12000.0f, 0.0f, 12000.0f,
			832.0f, 13024.0f, false, cx, cy);
		Expect(clampedMain && cy <= 500.0f && cy >= -500.0f,
			"Crossroads BE main-base barracks anchor clamps back to midfield");
		const bool clampedMid = ClampApcEnemyAnchor2D(0.0f, -12000.0f, 0.0f, 12000.0f,
			2306.0f, 2388.0f, false, cx, cy);
		Expect(!clampedMid, "midfield enemy building anchor is kept untouched");
		const bool clampedSiege = ClampApcEnemyAnchor2D(0.0f, -12000.0f, 0.0f, 12000.0f,
			832.0f, 13024.0f, true, cx, cy);
		Expect(!clampedSiege, "friendly siege near enemy CV allows close APC anchor");
		Expect(ApcSpotTooCloseToEnemyBase2D(0.0f, -12000.0f, 0.0f, 12000.0f, 694.0f, 10528.0f, false),
			"spot inside BE main base (694, 10528) is rejected without siege");
		Expect(!ApcSpotTooCloseToEnemyBase2D(0.0f, -12000.0f, 0.0f, 12000.0f, 1746.0f, -49.0f, false),
			"midfield spot (1746, -49) is allowed");

		// AP 5 (TODO 8.4): APC cover-park footprint clearance scales to APC size (not 440x440 debug box).
		Expect(Near(ApcParkClearanceHalf(172.0f), 98.0f, 0.5f),
			"AP5-1 APC width 172 -> half clearance 98 HU");
		Expect(Near(ApcParkClearanceHalf(100.0f), 80.0f, 0.5f),
			"AP5-2 minimum APC clearance half clamps to 80 HU");
		Expect(Near(ApcParkClearanceHalf(320.0f), 140.0f, 0.5f),
			"AP5-3 maximum APC clearance half clamps to 140 HU");

		// TODO 8.4 / 5.14a: Spawn-APC cover-park refresh & clamp log debounce.
		Expect(!ShouldRefreshApcCoverPark(true, false, 120.0f, 100.0f),
			"APC with valid non-exposed cover spot does not re-search every 5 s");
		Expect(ShouldRefreshApcCoverPark(true, true, 101.0f, 105.0f),
			"APC refreshes immediately when anchor moves");
		Expect(!ShouldRefreshApcCoverPark(false, false, 102.0f, 105.0f),
			"APC without spot waits for nextParkSearch cooldown");
		Expect(ShouldRefreshApcCoverPark(false, false, 105.0f, 105.0f),
			"APC without spot retries once nextParkSearch is reached");

		Expect(ShouldLogApcAnchorClamp(false, 0.0f, 0.0f, 1071.0f, 2085.0f, 10.0f, -100.0f),
			"first clamped anchor always logs");
		Expect(!ShouldLogApcAnchorClamp(true, 1071.0f, 2085.0f, 1071.0f, 2085.0f, 15.0f, 10.0f),
			"identical clamped anchor does not spam within 30 s");
		Expect(ShouldLogApcAnchorClamp(true, 1071.0f, 2085.0f, 1200.0f, 2085.0f, 15.0f, 10.0f),
			"moved clamped anchor > 50 HU logs immediately");
		Expect(ShouldLogApcAnchorClamp(true, 1071.0f, 2085.0f, 1071.0f, 2085.0f, 41.0f, 10.0f),
			"clamped anchor logs again after 30 s heartbeat");
		Expect(Near(kApcCoverRadii[3], 2400.0f, 0.1f) && Near(kApcStagingAngles[0], 25.0f, 0.1f),
			"APC cover search reaches 2400 HU ring and staging prefers off-road flank angles");
	}

	// Etappe A3 (1/2): Shared multi-point building sight & 3D aimpoint contract (Befund 2).
	{
		// Exact 3D segment-vs-AABB slab intersection simulating prop_static rock/cliff occluders.
		auto segmentHitsAabb = [](const AimPoint3D& a, const AimPoint3D& b,
			const AimPoint3D& bmin, const AimPoint3D& bmax) -> bool {
			const float aCoord[3] = { a.x, a.y, a.z };
			const float bCoord[3] = { b.x, b.y, b.z };
			const float mn[3] = { bmin.x, bmin.y, bmin.z };
			const float mx[3] = { bmax.x, bmax.y, bmax.z };
			float tMin = 0.0f;
			float tMax = 1.0f;
			for (int axis = 0; axis < 3; ++axis)
			{
				const float d = bCoord[axis] - aCoord[axis];
				if (std::fabs(d) < 1e-6f)
				{
					if (aCoord[axis] < mn[axis] || aCoord[axis] > mx[axis])
						return false;
				}
				else
				{
					float t1 = (mn[axis] - aCoord[axis]) / d;
					float t2 = (mx[axis] - aCoord[axis]) / d;
					if (t1 > t2)
						std::swap(t1, t2);
					tMin = (std::max)(tMin, t1);
					tMax = (std::min)(tMax, t2);
					if (tMin > tMax)
						return false;
				}
			}
			return tMax >= 0.0f && tMin <= 1.0f;
		};

		Expect(IsMultiPointBuildingClass("emp_building_imp_barracks") &&
			IsMultiPointBuildingClass("emp_building_barracks") &&
			IsMultiPointBuildingClass("emp_building_vehiclefactory"),
			"A3-1 real building classes use multi-point OBB sight contract");
		Expect(!IsMultiPointBuildingClass("emp_building_vehicle_physbox") &&
			!IsMultiPointBuildingClass("emp_building_vehiclefactory_panel") &&
			!IsMultiPointBuildingClass("emp_vehicle"),
			"A3-1 physbox, panel, and vehicle classes excluded from building multi-point OBB");

		// BE Barracks #703 footprint ([-560..+560] x [-378..+378] x [0..272]) on emp_crossroads.
		BuildingAimObb rax;
		rax.className = "emp_building_imp_barracks";
		rax.originX = 2775.0f;
		rax.originY = -2110.0f;
		rax.originZ = -220.0f;
		rax.yawDeg = 0.0f;
		rax.obbMinX = -560.0f; rax.obbMaxX = 560.0f;
		rax.obbMinY = -378.0f; rax.obbMaxY = 378.0f;
		rax.obbMinZ = 0.0f;    rax.obbMaxZ = 272.0f;
		rax.primaryCenter = { 2775.0f, -2110.0f, BuildingAimZ(rax.className, -220.0f, -220.0f, 52.0f) }; // z=-84
		rax.hasPrimaryCenter = true;
		rax.worldMinZ = -220.0f;
		rax.worldMaxZ = 52.0f;
		rax.hasWorldBounds = true;

		const AimPoint3D cannonEye = { 2775.0f, -3110.0f, -80.0f }; // NF Heavy cannon height (~+140 HU)

		// 1. Open line of sight -> Candidate 0 (EntityCenter) is always preferred.
		AimPoint3D aimOut{};
		int sectorOut = -1;
		const bool openOk = SelectVisibleBuildingAimPoint(rax,
			[](const AimPoint3D&) { return true; }, aimOut, &sectorOut);
		Expect(openOk && sectorOut == BUILDING_AIM_CENTER &&
			Near(aimOut.x, rax.primaryCenter.x) && Near(aimOut.y, rax.primaryCenter.y) &&
			Near(aimOut.z, rax.primaryCenter.z),
			"A3-2 open building prefers exact EntityCenter");

		// 2. Low rock / prop_static blocks EntityCenter (z=-84), upper hull (z=-4) is free.
		const AimPoint3D lowRockMin = { 2200.0f, -2700.0f, -220.0f };
		const AimPoint3D lowRockMax = { 3350.0f, -2520.0f, -55.0f };
		Expect(segmentHitsAabb(cannonEye, rax.primaryCenter, lowRockMin, lowRockMax),
			"A3-3 setup sanity: low rock actually blocks EntityCenter");
		const bool upperOk = SelectVisibleBuildingAimPoint(rax,
			[&](const AimPoint3D& pt) { return !segmentHitsAabb(cannonEye, pt, lowRockMin, lowRockMax); },
			aimOut, &sectorOut);
		Expect(upperOk && sectorOut == BUILDING_AIM_UPPER_CENTER,
			"A3-3 occluded EntityCenter with free upper hull acquires BUILDING_AIM_UPPER_CENTER");
		Expect(!segmentHitsAabb(cannonEye, aimOut, lowRockMin, lowRockMax) &&
			aimOut.z > rax.primaryCenter.z + 20.0f && aimOut.z <= rax.worldMaxZ - 16.0f,
			"A3-3 returned aim point clears the rock and stays inset below roof edge");

		// 3. Tall prop_static pillar (200 HU wide halfway -> ~488 HU shadow on barracks) blocks both
		//    EntityCenter and upper center, while the lateral halves remain exposed.
		const AimPoint3D pillarMin = { 2675.0f, -2700.0f, -220.0f };
		const AimPoint3D pillarMax = { 2875.0f, -2520.0f, 300.0f };
		Expect(segmentHitsAabb(cannonEye, rax.primaryCenter, pillarMin, pillarMax),
			"A3-4 setup sanity: tall pillar blocks EntityCenter");
		const bool sideOk = SelectVisibleBuildingAimPoint(rax,
			[&](const AimPoint3D& pt) { return !segmentHitsAabb(cannonEye, pt, pillarMin, pillarMax); },
			aimOut, &sectorOut);
		Expect(sideOk && (sectorOut == BUILDING_AIM_MID_POS_X || sectorOut == BUILDING_AIM_MID_NEG_X),
			"A3-4 tall center pillar falls back to visible inward-inset side OBB sector");
		const float localAimX = aimOut.x - rax.originX;
		const float localAimY = aimOut.y - rax.originY;
		Expect(!segmentHitsAabb(cannonEye, aimOut, pillarMin, pillarMax) &&
			std::fabs(localAimX) >= 40.0f && std::fabs(localAimX) <= (rax.obbMaxX - 48.0f) &&
			std::fabs(localAimY) <= (rax.obbMaxY - 48.0f),
			"A3-4 side aim point clears pillar and stays >= 48 HU inside building OBB wall");

		// 4. Completely occluded building behind wide/tall prop_static wall -> rejected for BOTH
		//    inSight and push-hold placement (same contract).
		const AimPoint3D cliffMin = { 1800.0f, -2700.0f, -260.0f };
		const AimPoint3D cliffMax = { 3800.0f, -2520.0f, 350.0f };
		auto sightWithCliff = [&](const AimPoint3D& pt) {
			return !segmentHitsAabb(cannonEye, pt, cliffMin, cliffMax);
		};
		const bool inSightBehindCliff = SelectVisibleBuildingAimPoint(rax, sightWithCliff, aimOut, &sectorOut);
		const bool pushHoldBehindCliff = SelectVisibleBuildingAimPoint(rax, sightWithCliff, aimOut, &sectorOut);
		Expect(!inSightBehindCliff && !pushHoldBehindCliff,
			"A3-5 building fully occluded by prop_static is rejected by both inSight and push-hold");

		// 5. Rotated 45-deg building OBB: every generated candidate lies strictly inside the rotated OBB
		//    with inward safety margin (>= 48 HU from X/Y walls, >= 16 HU below roof).
		BuildingAimObb rotRax = rax;
		rotRax.yawDeg = 45.0f;
		rotRax.hasPrimaryCenter = false;
		BuildingAimCandidate rotCands[kMaxBuildingAimCandidates];
		const int rotCount = BuildBuildingAimCandidates(rotRax, rotCands, kMaxBuildingAimCandidates);
		Expect(rotCount == 10, "A3-6 full barracks OBB generates all 10 deterministic candidates");
		const float cs = std::cos(45.0f * (3.14159265f / 180.0f));
		const float sn = std::sin(45.0f * (3.14159265f / 180.0f));
		bool allInsideRotated = true;
		for (int i = 0; i < rotCount; ++i)
		{
			const float dx = rotCands[i].point.x - rotRax.originX;
			const float dy = rotCands[i].point.y - rotRax.originY;
			const float lx = dx * cs + dy * sn;
			const float ly = -dx * sn + dy * cs;
			const float lz = rotCands[i].point.z - rotRax.originZ;
			if (lx < rotRax.obbMinX + 48.0f || lx > rotRax.obbMaxX - 48.0f ||
				ly < rotRax.obbMinY + 48.0f || ly > rotRax.obbMaxY - 48.0f ||
				lz < 0.0f || lz > rotRax.obbMaxZ - 16.0f)
				allInsideRotated = false;
		}
		Expect(allInsideRotated, "A3-6 every rotated OBB candidate stays strictly inset inside building hull");

		// 6. Repair pad stays on flat platform Z (never aims in empty air above crane arm), and
		//    map refinery with deep below-ground bounds stays strictly above originZ and below roof.
		BuildingAimObb pad;
		pad.className = "emp_building_repairstation";
		pad.originZ = 30.0f;
		pad.obbMinX = -495.0f; pad.obbMaxX = 495.0f;
		pad.obbMinY = -850.0f; pad.obbMaxY = 850.0f;
		pad.obbMinZ = -2.0f;   pad.obbMaxZ = 304.0f;
		BuildingAimCandidate padCands[kMaxBuildingAimCandidates];
		const int padCount = BuildBuildingAimCandidates(pad, padCands, kMaxBuildingAimCandidates);
		bool padAllLow = padCount == 5; // center + 4 horizontal platform sectors, no crane-arm sky points
		for (int i = 0; i < padCount; ++i)
			if (!Near(padCands[i].point.z, 58.0f, 0.5f))
				padAllLow = false;
		Expect(padAllLow, "A3-7 repair pad generates flat platform candidates without aiming at crane-arm air");

		BuildingAimObb mapRef;
		mapRef.className = "emp_building_refinery";
		mapRef.originZ = -190.0f;
		mapRef.obbMinX = -220.0f; mapRef.obbMaxX = 220.0f;
		mapRef.obbMinY = -220.0f; mapRef.obbMaxY = 220.0f;
		mapRef.obbMinZ = -136.0f; mapRef.obbMaxZ = 222.0f;
		mapRef.worldMinZ = -326.0f; mapRef.worldMaxZ = 32.0f;
		mapRef.hasWorldBounds = true;
		BuildingAimCandidate refCands[kMaxBuildingAimCandidates];
		const int refCount = BuildBuildingAimCandidates(mapRef, refCands, kMaxBuildingAimCandidates);
		bool refAllValidZ = refCount == 10;
		for (int i = 0; i < refCount; ++i)
			if (refCands[i].point.z < mapRef.originZ || refCands[i].point.z > mapRef.worldMaxZ - 16.0f)
				refAllValidZ = false;
		Expect(refAllValidZ, "A3-8 below-ground map refinery keeps all aim candidates above ground and below roof");
	}

	// Etappe A3 (2/2): Unified push-hold arrival, handbrake & no-LoS escalation contract
	// + 3-tank crowded push-spread anti-pingpong tests (Crossroads BE-Barracks #703 regression).
	{
		using namespace EmpiresVehiclePushContract;

		// 1. Unified arrival radius contract: goalKind == 3 with verified pushHold matches goalKind == 2 (250 HU).
		Expect(Near(StrategicGoalArriveRadius(2, false), kStandArriveRadius),
			"A3-P2-1 front support arrive radius is 250 HU");
		Expect(Near(StrategicGoalArriveRadius(3, true), kStandArriveRadius),
			"A3-P2-1 pushHold arrive radius is 250 HU (not 600 HU)");
		Expect(Near(StrategicGoalArriveRadius(3, false), kDefaultGoalArriveRadius),
			"A3-P2-1 push without hold slot keeps 600 HU building standoff");
		Expect(Near(StrategicGoalArriveRadius(4, false), kDefaultGoalArriveRadius),
			"A3-P2-1 CV goal keeps 600 HU arrive radius");

		// 2. Crossroads BE-Barracks #703 regression: 391 HU and 492 HU before (2775, -3110) must NOT
		//    pull holdBrake while target == -1; and at EVERY distance in [0..900], holdBrake => escalation!
		auto evalPush = [](bool pushHoldKnown, float dist, bool hasTarget, bool hasLoS, bool holdBrakeOn) {
			PushHoldStateInput in;
			in.goalKind = 3;
			in.goalValid = true;
			in.pushHoldKnown = pushHoldKnown;
			in.holdBrakeEnabled = holdBrakeOn;
			in.escalateEnabled = true;
			in.hasTarget = hasTarget;
			in.hasPushTargetLoS = hasLoS;
			in.distToHoldGoal = dist;
			return EvaluatePushHoldState(in);
		};

		const PushHoldStateResult at391 = evalPush(true, 391.0f, false, false, true);
		const PushHoldStateResult at492 = evalPush(true, 492.0f, false, false, true);
		Expect(!at391.holdBrake && !at492.holdBrake,
			"A3-P2-2 Crossroads #703: tank at 391-492 HU before pushHold does NOT pull handbrake behind cover");

		const PushHoldStateResult at240 = evalPush(true, 240.0f, false, false, true);
		Expect(at240.holdBrake && at240.countNoLoSEscalation,
			"A3-P2-2 arrived at pushHold (<250 HU) with noLoS engages holdBrake AND advances escalation");

		bool deadCorridorFound = false;
		for (int known = 0; known <= 1; ++known)
		{
			for (int d = 0; d <= 900; ++d)
			{
				const PushHoldStateResult r = evalPush(known != 0, static_cast<float>(d), false, false, true);
				if (r.holdBrake && !r.countNoLoSEscalation)
					deadCorridorFound = true;
			}
		}
		Expect(!deadCorridorFound,
			"A3-P2-3 zero dead corridor across 0..900 HU: whenever holdBrake engages at goalKind==3 with noLoS, escalation counts");

		// Early stop with clear LoS / active target must NOT trigger no-LoS escalation.
		const PushHoldStateResult shootingAt200 = evalPush(true, 200.0f, true, true, true);
		Expect(!shootingAt200.holdBrake && !shootingAt200.countNoLoSEscalation,
			"A3-P2-4 live target with clear LoS does not trigger push-hold no-LoS escalation");

		// Even if holdBrake cvar is disabled, arriving inside pushHold radius with noLoS still escalates.
		const PushHoldStateResult noBrakeAt200 = evalPush(true, 200.0f, false, false, false);
		Expect(!noBrakeAt200.holdBrake && noBrakeAt200.countNoLoSEscalation,
			"A3-P2-5 arrival inside pushHold radius with holdBrake cvar off still counts no-LoS escalation");

		// Escalated search plan rotates closer and shifts sight sector deterministically.
		const PushHoldSearchPlan plan0 = BuildPushHoldSearchPlan(5, 0);
		const PushHoldSearchPlan plan1 = BuildPushHoldSearchPlan(5, 1);
		Expect(plan1.ranges[0] < plan0.ranges[0] && plan1.minBuildingDist < plan0.minBuildingDist &&
			plan1.startAngleIndex != plan0.startAngleIndex,
			"A3-P2-6 stage-1 escalation rotates search plan closer and shifts angular sight sector");

		// 3. Strict total order on PushSlotClaim (antisymmetry & transitivity).
		{
			PushSlotClaim primaryHolding{ 2, 103, 0, 0, 0, 10.0f, 5.0f, true, false };
			PushSlotClaim primaryApproach{ 2, 101, 0, 0, 0, 10.0f, 1.0f, false, false };
			PushSlotClaim crowdedFollower{ 2, 100, 0, 0, 0, 10.0f, 0.5f, true, true };
			Expect(ClaimHasPriorityOver(primaryHolding, primaryApproach) &&
				!ClaimHasPriorityOver(primaryApproach, primaryHolding),
				"A3-P2-7 holding primary slot owner outranks approaching vehicle");
			Expect(ClaimHasPriorityOver(primaryApproach, crowdedFollower) &&
				!ClaimHasPriorityOver(crowdedFollower, primaryApproach),
				"A3-P2-7 primary slot owner always outranks crowded fallback follower");
			Expect(ClaimHasPriorityOver(primaryHolding, crowdedFollower),
				"A3-P2-7 priority order is transitive across 3 claims");
		}

		// 4. 3-Tank Siege Test A: 3 open angular lanes, simultaneous arrival -> zero ping-pong!
		{
			struct SimTank
			{
				int vehicle = 0;
				int slot = 0;
				float x = 0.0f, y = 0.0f;
				PushHoldEscalationState state;
				int yields = 0;
			};
			const float slots[3][2] = {
				{ 2775.0f, -3110.0f }, // S0 (0 deg)
				{ 3350.0f, -2930.0f }, // S1 (+35 deg, > 500 HU from S0)
				{ 2200.0f, -2930.0f }  // S2 (-35 deg, > 500 HU from S0 & S1)
			};
			PushSlotRegistry reg;
			SimTank tanks[3];
			for (int i = 0; i < 3; ++i)
			{
				tanks[i].vehicle = 101 + i;
				tanks[i].slot = 0; // simultaneous initial collision on S0
				tanks[i].x = slots[0][0];
				tanks[i].y = slots[0][1];
				tanks[i].state.RecordSpreadOrFallback(10.0f, false, true, false);
				reg.Claim(2, tanks[i].vehicle, tanks[i].x, tanks[i].y, 0.0f, 10.0f, false, false, &tanks[i].state.claimedAt);
			}
			// Tick every 0.5 s for 20 s.
			for (int step = 1; step <= 40; ++step)
			{
				const float now = 10.0f + step * 0.5f;
				for (int i = 0; i < 3; ++i)
				{
					SimTank& tk = tanks[i];
					const bool outranked = reg.HasHigherPriorityConflict(2, tk.vehicle, tk.x, tk.y,
						false, tk.state.crowdedFallback, tk.state.claimedAt, now);
					if (ShouldYieldForPushSpread(outranked, now, tk.state.spreadCooldownUntil))
					{
						++tk.yields;
						reg.Release(tk.vehicle);
						int picked = -1;
						for (int s = 0; s < 3; ++s)
						{
							if (!reg.IsTakenForNewCandidate(2, tk.vehicle, slots[s][0], slots[s][1], now))
							{
								picked = s;
								break;
							}
						}
						if (picked >= 0)
						{
							tk.slot = picked;
							tk.x = slots[picked][0];
							tk.y = slots[picked][1];
							tk.state.RecordSpreadOrFallback(now, false, true, true);
						}
					}
					reg.Claim(2, tk.vehicle, tk.x, tk.y, 0.0f, now, false, tk.state.crowdedFallback, &tk.state.claimedAt);
				}
			}
			Expect(tanks[0].slot == 0 && tanks[0].yields == 0,
				"A3-P2-8 3-tank open siege: tie-break winner keeps S0 with 0 yields");
			Expect(tanks[1].slot != tanks[0].slot && tanks[2].slot != tanks[0].slot &&
				tanks[1].slot != tanks[2].slot && tanks[1].yields == 1 && tanks[2].yields == 1,
				"A3-P2-8 3-tank open siege: neighbors spread once to distinct slots with zero ping-pong over 20 s");
		}

		// 5. 3-Tank Siege Test B (Crossroads narrow corridor): ONLY 1 initial slot (2775, -3110) exists
		//    -> Tank 2 & Tank 3 land in fallback=crowded, NO LoS on Barracks #703.
		//    Verify: zero eviction of Tank 1, no 0.5 s ping-pong, escalation timer NOT reset by crowded
		//    re-checks, and ALL 3 tanks reach Stage 1 (~8-9 s) and Stage 2 give-up-building (~16-18 s).
		{
			struct SiegeTank
			{
				int vehicle = 0;
				float holdX = 2775.0f;
				float holdY = -3110.0f;
				float distToHold = 0.0f;
				float speed = 0.0f;
				int fails = 0;
				int stage1AtStep = -1;
				int stage2AtStep = -1;
				int spreadEvents = 0;
				PushHoldEscalationState state;
			};
			PushSlotRegistry reg;
			SiegeTank tanks[3];
			tanks[0].vehicle = 101; tanks[0].distToHold = 180.0f; tanks[0].speed = 0.0f;  // Primary on S0
			tanks[1].vehicle = 102; tanks[1].distToHold = 380.0f; tanks[1].speed = 10.0f; // Queued behind Tank 1
			tanks[2].vehicle = 103; tanks[2].distToHold = 520.0f; tanks[2].speed = 12.0f; // Queued behind Tank 2

			// Initial assignment at t = 10.0 s: Tank 0 claims S0 primary, Tank 1 & 2 get fallback=crowded.
			tanks[0].state.RecordSpreadOrFallback(10.0f, false, true, false);
			reg.Claim(2, tanks[0].vehicle, tanks[0].holdX, tanks[0].holdY, 0.0f, 10.0f, true, false,
				&tanks[0].state.claimedAt);
			for (int i = 1; i < 3; ++i)
			{
				Expect(reg.IsTakenForNewCandidate(2, tanks[i].vehicle, tanks[i].holdX, tanks[i].holdY, 10.0f),
					"A3-P2-9 setup: S0 is claimed by Tank 1 so followers enter fallback=crowded");
				tanks[i].state.RecordSpreadOrFallback(10.0f, true, true, false);
				reg.Claim(2, tanks[i].vehicle, tanks[i].holdX, tanks[i].holdY, 0.0f, 10.0f, false, true,
					&tanks[i].state.claimedAt);
			}

			bool timerResetOnCrowdedRetry = false;
			for (int step = 0; step <= 44; ++step) // t = 10.0 .. 32.0 s in 0.5 s ticks
			{
				const float now = 10.0f + step * 0.5f;
				for (int i = 0; i < 3; ++i)
				{
					SiegeTank& tk = tanks[i];
					if (tk.stage2AtStep >= 0)
						continue; // already gave up building

					// If tank is primary holder and not yet inside arrive radius, it drives in cleanly.
					if (!tk.state.crowdedFallback && tk.distToHold > 180.0f)
					{
						tk.distToHold = (std::max)(180.0f, tk.distToHold - 120.0f);
						tk.speed = tk.distToHold > 180.0f ? 240.0f : 0.0f;
					}

					// Push-spread evaluation (runs every 0.5 s target pick).
					const bool holding = tk.distToHold < kStandArriveRadius;
					if (!tk.state.crowdedFallback)
					{
						const bool outranked = reg.HasHigherPriorityConflict(2, tk.vehicle, tk.holdX, tk.holdY,
							holding, tk.state.crowdedFallback, tk.state.claimedAt, now);
						if (ShouldYieldForPushSpread(outranked, now, tk.state.spreadCooldownUntil))
						{
							++tk.spreadEvents;
							reg.Release(tk.vehicle);
							tk.state.RecordSpreadOrFallback(now, true, false, true);
						}
					}
					else if (ShouldRetryCrowdedFallback(tk.state.crowdedFallback, now, tk.state.spreadCooldownUntil))
					{
						const float beforeRetry = tk.state.noLoSSeconds;
						++tk.spreadEvents;
						const bool stillTaken = reg.IsTakenForNewCandidate(2, tk.vehicle, tk.holdX, tk.holdY, now);
						tk.state.RecordSpreadOrFallback(now, stillTaken, false, true);
						if (tk.state.noLoSSeconds < beforeRetry)
							timerResetOnCrowdedRetry = true;
					}
					reg.Claim(2, tk.vehicle, tk.holdX, tk.holdY, 0.0f, now, holding, tk.state.crowdedFallback,
						&tk.state.claimedAt);

					// Unified hold & escalation evaluation (runs in CombatFire).
					PushHoldStateInput ein;
					ein.goalKind = 3;
					ein.goalValid = true;
					ein.pushHoldKnown = true;
					ein.holdBrakeEnabled = true;
					ein.escalateEnabled = true;
					ein.hasTarget = false;
					ein.hasPushTargetLoS = false;
					ein.crowdedFallback = tk.state.crowdedFallback;
					ein.speed = tk.speed;
					ein.distToHoldGoal = tk.distToHold;
					const PushHoldStateResult eres = EvaluatePushHoldState(ein);
					const int stage = tk.state.AdvanceNoLoS(now, eres.countNoLoSEscalation, tk.fails);
					if (stage == 1)
					{
						if (tk.stage1AtStep < 0)
							tk.stage1AtStep = step;
						// Escalated slot moves to a distinct closer/rotated sector (> 500 HU away).
						reg.Release(tk.vehicle);
						tk.holdX = 2775.0f + (i + 1) * 600.0f;
						tk.holdY = -2750.0f;
						tk.distToHold = 180.0f;
						tk.speed = 0.0f;
						tk.state.RecordSpreadOrFallback(now, false, true, false);
					}
					else if (stage == 2)
					{
						tk.stage2AtStep = step;
						reg.Release(tk.vehicle);
					}
				}
			}

			Expect(tanks[0].spreadEvents == 0,
				"A3-P2-9 3-tank crowded siege: primary holder Tank 1 is NEVER evicted by crowded followers");
			Expect(tanks[1].spreadEvents <= 3 && tanks[2].spreadEvents <= 3,
				"A3-P2-9 3-tank crowded siege: hysteresis prevents 0.5 s fallback=crowded ping-pong");
			Expect(!timerResetOnCrowdedRetry,
				"A3-P2-9 3-tank crowded siege: crowded re-spread NEVER resets noLoSSeconds progress");
			Expect(tanks[0].stage1AtStep > 0 && tanks[0].stage1AtStep <= 20 &&
				tanks[1].stage1AtStep > 0 && tanks[1].stage1AtStep <= 20 &&
				tanks[2].stage1AtStep > 0 && tanks[2].stage1AtStep <= 20,
				"A3-P2-9 3-tank crowded siege: ALL 3 tanks guarantee Stage 1 escalation (~8-10 s)");
			Expect(tanks[0].stage2AtStep > tanks[0].stage1AtStep && tanks[0].stage2AtStep <= 38 &&
				tanks[1].stage2AtStep > tanks[1].stage1AtStep && tanks[1].stage2AtStep <= 38 &&
				tanks[2].stage2AtStep > tanks[2].stage1AtStep && tanks[2].stage2AtStep <= 38,
				"A3-P2-9 3-tank crowded siege: ALL 3 tanks guarantee Stage 2 give-up-building (~16-19 s)");
		}

		// 6. Leader release/death promotion: once Tank 1 leaves S0, Tank 2 promotes to primary cleanly
		//    and Tank 3 does not evict Tank 2.
		{
			PushSlotRegistry reg;
			float c1 = -1.0f, c2 = -1.0f;
			reg.Claim(2, 101, 2775.0f, -3110.0f, 0.0f, 10.0f, true, false, &c1);
			reg.Release(101);
			Expect(!reg.IsTakenForNewCandidate(2, 102, 2775.0f, -3110.0f, 10.5f),
				"A3-P2-10 releasing dead leader frees S0 immediately");
			reg.Claim(2, 102, 2775.0f, -3110.0f, 0.0f, 10.5f, false, false, &c2);
			Expect(reg.IsTakenForNewCandidate(2, 103, 2775.0f, -3110.0f, 10.5f) &&
				!reg.HasHigherPriorityConflict(2, 102, 2775.0f, -3110.0f, false, false, c2, 10.5f),
				"A3-P2-10 promoted Tank 2 owns S0 without ping-pong with Tank 3");
		}
	}

	// TODO 58 & TODO 59: Cross-group infantry targeting, immediate runover without anti-inf MG,
	// and ignoring unmanned enemy vehicles unless blocking or human-ordered.
	{
		// Missile tank starts in Group 1 (activeMgLeft=false), MG sits in Group 2 (anyAntiInfMgLeft=true).
		Expect(CanTargetInfantryFromVehicle(true, false, true, true, true, true, false, false, false),
			"TODO58-1 missile tank in Group 1 still acquires infantry because MG exists in Group 2");
		// Tank with only cannon (no MG at all) still acquires infantry for cannon splash / runover.
		Expect(CanTargetInfantryFromVehicle(true, false, false, false, true, true, false, false, false),
			"TODO58-2 cannon-only tank still acquires infantry for cannon-inf splash");
		// Empty unarmed tank with runOverEnabled still acquires infantry to ram, except CV.
		Expect(CanTargetInfantryFromVehicle(true, false, false, false, false, false, false, true, false),
			"TODO58-3 unarmed combat vehicle with runOverEnabled acquires infantry to ram");
		Expect(!CanTargetInfantryFromVehicle(true, false, false, false, false, false, false, true, true),
			"TODO58-4 unarmed CV does not hunt infantry for runover");

		// Immediate runover triggers without waiting 2 s when no anti-inf MG is available.
		Expect(ShouldRunOverInfantryNow(false, false, true, false, true, 180.0f),
			"TODO58-5 no anti-inf MG inside cannon self-splash dead-zone (<260 HU) triggers immediate runover");
		Expect(!ShouldRunOverInfantryNow(false, false, true, false, true, 500.0f),
			"TODO58-6 no anti-inf MG with cannon at 500 HU shoots cannon splash first");
		Expect(ShouldRunOverInfantryNow(false, false, true, false, false, 500.0f),
			"TODO58-7 no anti-inf MG and no cannon left at 500 HU triggers immediate runover");
		Expect(!ShouldRunOverInfantryNow(false, false, true, true, true, 180.0f),
			"TODO58-8 tank with working anti-inf MG does not prematurely ram before noDamage/belowGun");

		// TODO 59: Ignore unmanned enemy vehicles (including unmanned APCs) unless blocking or ordered.
		Expect(ShouldTargetUnmannedEnemyVehicle(true, false, false, false, false, false),
			"TODO59-1 enemy CV is always targeted even if unmanned");
		Expect(ShouldTargetUnmannedEnemyVehicle(false, true, false, false, false, false),
			"TODO59-2 manned enemy vehicle is always targeted");
		Expect(!ShouldTargetUnmannedEnemyVehicle(false, false, false, false, false, false),
			"TODO59-3 unmanned enemy vehicle/APC in open field is ignored");
		Expect(ShouldTargetUnmannedEnemyVehicle(false, false, true, false, false, false),
			"TODO59-4 unmanned enemy vehicle explicitly ordered by human commander is targeted");
		Expect(ShouldTargetUnmannedEnemyVehicle(false, false, false, true, false, false),
			"TODO59-5 unmanned enemy vehicle blocking own progress is targeted");
		Expect(ShouldTargetUnmannedEnemyVehicle(false, false, false, false, true, false),
			"TODO59-6 unmanned enemy vehicle blocking base/VF/pad entrance is targeted");
		Expect(ShouldTargetUnmannedEnemyVehicle(false, false, false, false, false, true),
			"TODO59-7 unmanned enemy vehicle blocking active route is targeted");
	}

	// TODO 68 & TODO 69: Armed vehicle infantry scan limits (1650 HU, dz 450 HU) and
	// reloading-missile classification (no false no-armour-weapon while heavyLeft=true).
	{
		float maxRange = 0.0f, maxDz = 0.0f;
		VehicleInfantryScanLimits(true, false, maxRange, maxDz);
		Expect(Near(maxRange, 1650.0f) && Near(maxDz, 450.0f),
			"TODO68-1 MG-armed tank scans visible infantry to 1650 HU and dz 450 HU ahead of refineries");
		VehicleInfantryScanLimits(false, true, maxRange, maxDz);
		Expect(Near(maxRange, 1650.0f) && Near(maxDz, 450.0f),
			"TODO68-2 cannon-only tank also scans visible infantry to 1650 HU and dz 450 HU");
		VehicleInfantryScanLimits(false, false, maxRange, maxDz);
		Expect(Near(maxRange, 900.0f) && Near(maxDz, 160.0f),
			"TODO68-3 unarmed runover-only vehicle keeps 900 HU and 160 HU vertical cap");

		const char* why = nullptr;
		Expect(SelectArmourWeaponButton(1, true, 712.0f, why) == 1 && std::strcmp(why, "armour") == 0,
			"TODO69-1 loaded armour weapon fires and reports armour");
		Expect(SelectArmourWeaponButton(0, true, 712.0f, why) == 0 && std::strcmp(why, "reloading") == 0,
			"TODO69-2 empty clip with reserve missile (0/1 -> heavyLeft=true) reports reloading, not no-armour-weapon");
		Expect(SelectArmourWeaponButton(0, false, 712.0f, why) == 0 && std::strcmp(why, "no-armour-weapon") == 0,
			"TODO69-3 truly out-of-ammo tank reports no-armour-weapon");
		Expect(SelectArmourWeaponButton(1, true, 4500.0f, why) == 0 && std::strcmp(why, "too-far") == 0,
			"TODO69-4 beyond 4200 HU reports too-far");
	}

	// Long-range duels: shoot back at whoever hits us from afar, engage far targets from the route.
	{
		Expect(WasHitRecently(10.0f, 9.0f) && !WasHitRecently(10.0f, 8.0f) && !WasHitRecently(10.0f, -1.0f),
			"far-1 a hit counts as recent for 1.5 s, no hit never does");
		Expect(ShooterScore(6000.0f, 7.0f) >= 0.0f && ShooterScore(6000.0f, 25.0f) < 0.0f &&
			ShooterScore(8200.0f, 0.0f) < 0.0f, "far-2 only a gun pointing at us from within 8000 HU is the shooter");
		Expect(ShooterScore(6500.0f, 1.0f) < ShooterScore(4000.0f, 8.0f),
			"far-3 the gun aligned best wins over the nearer vehicle looking past us");
		ReturnFireState rf;
		Expect(!rf.Active(-1, 0.0f) && !rf.Active(40, 0.0f), "far-4 nobody shoots at a fresh vehicle");
		rf.NoteShooter(40, 20.0f);
		Expect(rf.Active(40, 27.5f) && !rf.Active(41, 21.0f) && !rf.Active(40, 28.5f),
			"far-5 return fire lasts 8 s and only at the shooter");
		Expect(Near(ArmourFireLimit(false, false), 4200.0f) && Near(ArmourFireLimit(false, true), 4200.0f) &&
			ArmourFireLimit(true, false) > kLongShotRange && ArmourFireLimit(true, true) > kReturnFireRange,
			"far-6 fire limit follows the kind of engagement, close fights keep 4200 HU");
		Expect(LongShotWorthwhile(1.7f, 0.0f, false) && LongShotWorthwhile(1.7f, 200.0f, false) &&
			!LongShotWorthwhile(1.7f, 400.0f, false) && LongShotWorthwhile(1.7f, 400.0f, true),
			"far-7 no shells at a fast far target, unless it shoots at us");
		const char* farWhy = nullptr;
		Expect(SelectArmourWeaponButton(1, true, 6500.0f, farWhy, ArmourFireLimit(true, true)) == 1 &&
			SelectArmourWeaponButton(1, true, 6500.0f, farWhy, ArmourFireLimit(true, false)) == 0,
			"far-8 6500 HU is answered but not opened");
		TurretAlignInput al;
		al.longShot = true;
		al.targetRange = 5000.0f;
		al.turretYawDeg = 10.0f;
		al.wantYawDeg = 0.0f;
		al.aimedForSeconds = 5.0f;
		Expect(!TurretAlignedToFire(al).canFire, "far-9 no blind fallback shot at long range");
		al.turretYawDeg = 1.0f;
		Expect(TurretAlignedToFire(al).canFire, "far-10 aligned turret fires at long range");
		al.longShot = false;
		al.turretYawDeg = 10.0f;
		Expect(TurretAlignedToFire(al).canFire, "far-11 close fights keep the 12 deg window");
		Expect(ShouldCloseInOnShooter(true, false, false) && !ShouldCloseInOnShooter(true, true, false) &&
			!ShouldCloseInOnShooter(true, false, true) && !ShouldCloseInOnShooter(false, false, false),
			"far-12 only a tank under fire without a job drives at the shooter");
	}

	// TODO 74 (Wave 3A): Tank target-priority & strategic push answer to upgraded enemy MG/ML turrets.
	{
		const float refScore = BuildingTargetScoreOffset("emp_building_refinery", 1, false, false, false);
		const float lv1Mg = BuildingTargetScoreOffset("emp_building_mgturret", 1, false, false, false);
		const float lv2Mg = BuildingTargetScoreOffset("emp_building_nf_mgturret", 2, false, false, false);
		const float lv3Mg = BuildingTargetScoreOffset("emp_building_imp_mgturret", 3, false, false, false);
		const float lv3MgThreat = BuildingTargetScoreOffset("emp_building_imp_mgturret", 3, false, false, true);
		const float lv3Ml = BuildingTargetScoreOffset("emp_building_mlturret", 3, false, false, false);
		const float ordered = BuildingTargetScoreOffset("emp_building_refinery", 1, true, false, false);
		Expect(ordered < lv3MgThreat && lv3MgThreat < lv3Mg && lv3Mg < lv2Mg && lv2Mg < lv1Mg && lv1Mg < refScore,
			"TODO74-V1 tanks prioritize ordered targets > team-threat Lv3 MG > Lv3 MG > Lv2 MG > Lv1 MG > refinery");
		Expect(lv3Ml < lv2Mg, "TODO74-V2 Lv3 ML turret has high anti-tank threat priority");

		float bonus = 0.0f;
		Expect(ShouldTankPushEnemyMgTurret(3, 5000.0f, true, false, true, bonus) && bonus >= 1400.0f,
			"TODO74-V3 armed combat tank pushes active team-threat Lv3 MG turret up to 5500 HU");
		Expect(ShouldTankPushEnemyMgTurret(2, 4200.0f, false, false, true, bonus) && bonus >= 600.0f,
			"TODO74-V4 armed combat tank pushes known Lv2 MG turret up to 4500 HU");
		Expect(!ShouldTankPushEnemyMgTurret(3, 3000.0f, true, true, true, bonus),
			"TODO74-V5 Spawn-APC does not abandon cover-park to push enemy turrets");
		Expect(!ShouldTankPushEnemyMgTurret(3, 3000.0f, true, false, false, bonus),
			"TODO74-V6 vehicle without armour ammo does not push enemy turrets");
		Expect(!ShouldTankPushEnemyMgTurret(1, 2000.0f, false, false, true, bonus) &&
			ShouldTankPushEnemyMgTurret(1, 2500.0f, true, false, true, bonus),
			"TODO74-V7 Lv1 MG turret pushed only when actively threatening team within 3200 HU");
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("vehicle aim tests PASS\n");
	return 0;
}
