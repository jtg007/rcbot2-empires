// Offline unit tests for bot_empires_vehicle_aim.h (TODO 3.21 / 3.21a / 3.10f).
#include "bot_empires_vehicle_aim.h"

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
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("vehicle aim tests PASS\n");
	return 0;
}
