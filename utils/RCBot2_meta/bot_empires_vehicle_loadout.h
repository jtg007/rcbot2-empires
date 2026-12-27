#ifndef RCBOT_EMPIRES_VEHICLE_LOADOUT_H
#define RCBOT_EMPIRES_VEHICLE_LOADOUT_H

#include "bot_empires_commander_economy.h"

// Research- and budget-aware vehicle loadout selection (TODO 5.2).
// Engine-free so it can be unit tested (bot_empires_vehicle_loadout_test.cpp).
// Part indices, weights, costs, and weapon_slot layouts come from Empires 2.39
// scripts/vehicle_*.txt (scripts_000.vpk).
namespace EmpiresVehicleLoadout
{
// Armor indices (scripts/vehicle_armor.txt).
constexpr int kArmorPlain = 0;        // cost 8/plate, wt 15/plate, hp 70, no research
constexpr int kArmorComposite = 1;    // cost 40/plate, wt 15/plate, hp 100, Composite_Armor (34)
constexpr int kArmorReactive = 2;     // cost 16/plate, wt 18/plate, hp 110, Reactive_Armor (44)
constexpr int kArmorDeflective = 3;   // cost 15/plate, wt 15/plate, hp 80, Deflective_Armor (12)
constexpr int kArmorRegenerative = 4; // cost 11/plate, wt 13/plate, hp 80, Regenerative_Armor (52)
constexpr int kArmorCapacitive = 8;   // cost 18/plate, wt 18/plate, hp 110, Capacitive_Armor (45)
constexpr int kArmorAblative = 9;     // cost 14/plate, wt 15/plate, hp 100, Ablative_Armor (25)

inline int PlateHealthForArmorType(int armorType)
{
	switch (armorType)
	{
	case kArmorComposite: return 100;
	case kArmorReactive: return 110;
	case kArmorDeflective: return 80;
	case kArmorRegenerative: return 80;
	case kArmorCapacitive: return 110;
	case kArmorAblative: return 100;
	default: return 70;
	}
}

inline void ArmorSpecs(int armorType, int& outCostPerPlate, int& outWeightPerPlate)
{
	switch (armorType)
	{
	case kArmorComposite: outCostPerPlate = 40; outWeightPerPlate = 15; return;
	case kArmorReactive: outCostPerPlate = 16; outWeightPerPlate = 18; return;
	case kArmorDeflective: outCostPerPlate = 15; outWeightPerPlate = 15; return;
	case kArmorRegenerative: outCostPerPlate = 11; outWeightPerPlate = 13; return;
	case kArmorCapacitive: outCostPerPlate = 18; outWeightPerPlate = 18; return;
	case kArmorAblative: outCostPerPlate = 14; outWeightPerPlate = 15; return;
	default: outCostPerPlate = 8; outWeightPerPlate = 15; return;
	}
}

// Weapon indices (scripts/vehicle_weapons.txt).
constexpr int kWeaponStdMg = 0;         // type 0, size 1, cost 30, wt 30, no research
constexpr int kWeaponBioMg = 1;         // type 0, size 2, cost 60, wt 40, Biological_Projectile (58)
constexpr int kWeapon50CalMg = 2;       // type 0, size 2, cost 70, wt 45, High_Caliber_Rounds (50)
constexpr int kWeaponDuMg = 4;          // type 0, size 2, cost 50, wt 40, Depleted_Uranium_Rounds (8)
constexpr int kWeaponChainGun = 6;      // type 0, size 1, cost 45, wt 40, no research
constexpr int kWeaponMedChainGun = 7;   // type 0, size 2, cost 60, wt 50, no research
constexpr int kWeaponPlasmaHmg = 9;     // type 0, size 3, cost 120, wt 60, Plasma_Tipped_Rounds (4)
constexpr int kWeaponHeMg = 10;         // type 0, size 2, cost 60, wt 40, Explosive_Tipped_Bullets (15)
constexpr int kWeaponStdCannon = 12;    // type 1, size 1, cost 50, wt 50, no research
constexpr int kWeaponRangedCannon = 13; // type 1, size 2, cost 80, wt 70, Extended_Range_Cannon (6)
constexpr int kWeaponHeCannon = 15;     // type 1, size 2, cost 90, wt 70, High_Explosive_Shells (18)
constexpr int kWeaponPlasmaCannon = 18; // type 1, size 3, cost 140, wt 90, Plasma_Cannon (3)
constexpr int kWeaponRailgun = 20;      // type 1, size 3, cost 150, wt 90, Railgun (42)
constexpr int kWeaponBioCannon = 22;    // type 1, size 3, cost 180, wt 100, Biological_Cannon (59)
constexpr int kWeaponStdMissile = 27;   // type 3, size 1, cost 40, wt 40, no research (dumb, 2300 u/s)
constexpr int kWeaponUpgradedMissile = 28; // type 3, size 2, cost 80, wt 60, Upgraded_Missile_Warhead (21)
constexpr int kWeaponSalvoMissile = 33; // type 3, size 2, cost 75, wt 55, Salvo_Missile_Launcher (22)
constexpr int kWeaponTowMissile = 36;   // type 3, size 3, cost 150, wt 80, TOW_Guided_Missiles (48)
constexpr int kWeaponHomingMissile = 37;// type 3, size 2, cost 95, wt 60, Homing_Missiles (47)
constexpr int kWeaponSalvoHoming = 39;  // type 3, size 3, cost 150, wt 80, Salvo_Homing_Missiles (49)
constexpr int kMissileCost = 40;
constexpr int kMissileWeight = 40;

// Engine indices (scripts/vehicle_engines.txt).
constexpr int kEngineImpJeep = 0;       // type 4, team IMP, cost 10, wt 10
constexpr int kEngineNfJeep = 1;        // type 4, team NF,  cost 10, wt 10
constexpr int kEngineApcStd = 7;        // type 9, cost 10, wt 15
constexpr int kEngineApcGas = 8;        // type 9, cost 60, wt 10, Gas_Turbine_Engine (35)
constexpr int kEngineApc3Phase = 9;     // type 9, cost 30, wt 15, 3_Phase_Electric_Motor (43)
constexpr int kEngineApcFission = 10;   // type 9, cost 20, wt 15, Fission_Reactor (10)
constexpr int kEngineApcBioDiesel = 11; // type 9, cost 20, wt 10, Bio_Diesel_Engine (53)
constexpr int kEngineLightStd = 13;     // type 5, cost 20, wt 30
constexpr int kEngineLightGas = 14;     // type 5, cost 75, wt 20, Gas_Turbine_Engine (35)
constexpr int kEngineLight3Phase = 15;  // type 5, cost 40, wt 30, 3_Phase_Electric_Motor (43)
constexpr int kEngineLightFission = 16; // type 5, cost 30, wt 30, Fission_Reactor (10)
constexpr int kEngineLightBioDiesel = 17;// type 5, cost 25, wt 20, Bio_Diesel_Engine (53)
constexpr int kEngineMedStd = 19;       // type 6, cost 30, wt 30
constexpr int kEngineMedGas = 20;       // type 6, cost 90, wt 20, Gas_Turbine_Engine (35)
constexpr int kEngineMed3Phase = 21;    // type 6, cost 50, wt 30, 3_Phase_Electric_Motor (43)
constexpr int kEngineMedFission = 22;   // type 6, cost 40, wt 30, Fission_Reactor (10)
constexpr int kEngineMedBioDiesel = 23; // type 6, cost 35, wt 20, Bio_Diesel_Engine (53)
constexpr int kEngineHeavyStd = 25;     // type 7, cost 40, wt 30
constexpr int kEngineHeavyGas = 26;     // type 7, cost 150, wt 20, Gas_Turbine_Engine (35)
constexpr int kEngineHeavy3Phase = 27;  // type 7, cost 80, wt 30, 3_Phase_Electric_Motor (43)
constexpr int kEngineHeavyFission = 28; // type 7, cost 60, wt 30, Fission_Reactor (10)
constexpr int kEngineHeavyBioDiesel = 29;// type 7, cost 50, wt 20, Bio_Diesel_Engine (53)

inline bool IsArtilleryChassis(int chassis)
{
	return chassis == 4 || chassis == 12;
}

inline int ChassisTier(int chassis)
{
	if (chassis == 0 || chassis == 8) return 0; // Jeep
	if (chassis == 1 || chassis == 9 || chassis == 2 || chassis == 10) return 1; // APC / Light / AFV
	if (chassis == 3 || chassis == 11) return 2; // Medium
	if (chassis == 5 || chassis == 13 || chassis == 4 || chassis == 12) return 3; // Heavy / Arty
	return 1;
}

inline int SlotSizeForChassis(int chassis)
{
	if (chassis == 5 || chassis == 13) return 3;
	if (chassis == 3 || chassis == 11) return 2;
	return 1;
}

inline void EngineSpecs(int engineId, int& outCost, int& outWeight)
{
	switch (engineId)
	{
	case kEngineApcStd: outCost = 10; outWeight = 15; return;
	case kEngineApcGas: outCost = 60; outWeight = 10; return;
	case kEngineApc3Phase: outCost = 30; outWeight = 15; return;
	case kEngineApcFission: outCost = 20; outWeight = 15; return;
	case kEngineApcBioDiesel: outCost = 20; outWeight = 10; return;
	case kEngineLightStd: outCost = 20; outWeight = 30; return;
	case kEngineLightGas: outCost = 75; outWeight = 20; return;
	case kEngineLight3Phase: outCost = 40; outWeight = 30; return;
	case kEngineLightFission: outCost = 30; outWeight = 30; return;
	case kEngineLightBioDiesel: outCost = 25; outWeight = 20; return;
	case kEngineMedStd: outCost = 30; outWeight = 30; return;
	case kEngineMedGas: outCost = 90; outWeight = 20; return;
	case kEngineMed3Phase: outCost = 50; outWeight = 30; return;
	case kEngineMedFission: outCost = 40; outWeight = 30; return;
	case kEngineMedBioDiesel: outCost = 35; outWeight = 20; return;
	case kEngineHeavyStd: outCost = 40; outWeight = 30; return;
	case kEngineHeavyGas: outCost = 150; outWeight = 20; return;
	case kEngineHeavy3Phase: outCost = 80; outWeight = 30; return;
	case kEngineHeavyFission: outCost = 60; outWeight = 30; return;
	case kEngineHeavyBioDiesel: outCost = 50; outWeight = 20; return;
	default: outCost = 20; outWeight = 30; return;
	}
}

inline void WeaponSpecs(int weaponId, int& outCost, int& outWeight)
{
	switch (weaponId)
	{
	case kWeaponStdMg: outCost = 30; outWeight = 30; return;
	case kWeaponBioMg: outCost = 60; outWeight = 40; return;
	case kWeapon50CalMg: outCost = 70; outWeight = 45; return;
	case kWeaponDuMg: outCost = 50; outWeight = 40; return;
	case kWeaponChainGun: outCost = 45; outWeight = 40; return;
	case kWeaponMedChainGun: outCost = 60; outWeight = 50; return;
	case kWeaponPlasmaHmg: outCost = 120; outWeight = 60; return;
	case kWeaponHeMg: outCost = 60; outWeight = 40; return;
	case kWeaponStdCannon: outCost = 50; outWeight = 50; return;
	case kWeaponRangedCannon: outCost = 80; outWeight = 70; return;
	case kWeaponHeCannon: outCost = 90; outWeight = 70; return;
	case kWeaponPlasmaCannon: outCost = 140; outWeight = 90; return;
	case kWeaponRailgun: outCost = 150; outWeight = 90; return;
	case kWeaponBioCannon: outCost = 180; outWeight = 100; return;
	case kWeaponStdMissile: outCost = 40; outWeight = 40; return;
	case kWeaponUpgradedMissile: outCost = 80; outWeight = 60; return;
	case kWeaponSalvoMissile: outCost = 75; outWeight = 55; return;
	case kWeaponTowMissile: outCost = 150; outWeight = 80; return;
	case kWeaponHomingMissile: outCost = 95; outWeight = 60; return;
	case kWeaponSalvoHoming: outCost = 150; outWeight = 80; return;
	default: outCost = 50; outWeight = 50; return;
	}
}

struct Loadout
{
	int chassis = 2;
	int cannonSlot = 0;       // -1 when none (jeep)
	int cannonWeapon = kWeaponStdCannon;
	int cannonSlot2 = -1;     // BE Heavy second large cannon slot (scripts/vehicle_imp_heavy_tank.txt slot 1)
	int cannonWeapon2 = -1;
	int mgSlot = 1;           // -1 when none (jeep)
	int mgWeapon = kWeaponStdMg;
	int missileSlot = -1;     // 3.10f: missile launcher slot, -1 when none
	int missileWeapon = -1;
	int missileSlot2 = -1;    // NF Heavy second large missile slot (scripts/vehicle_nf_heavy_tank.txt slot 3)
	int missileWeapon2 = -1;
	int armorType = kArmorPlain;
	int armorLevels[4] = {2, 2, 2, 2}; // front, rear, left, right
	int engine = kEngineLightStd;
	int estimatedCost = 0;
	int totalWeight = 0;
	int maxWeight = 260;

	bool isJeep() const { return chassis == 0 || chassis == 8; }
	bool isApc() const { return chassis == 1 || chassis == 9; }
};

struct ChassisProfile
{
	int chassis;
	int chassisCost;
	int maxWeight;
	int cannonSlot;
	int cannonSlot2; // second type-1 cannon slot (BE Heavy slot 1), else -1
	int mgSlot;
	int mgWeapon;
	int mgCost;
	int mgWeight;
	int armorLevels[4];
	int stdEngine;
	int stdEngineCost;
	int gasEngine;
	int gasEngineCost;
	int missileSlot;  // first type-3 weapon_slot (scripts/vehicle_*.txt)
	int missileSlot2; // second type-3 missile slot (NF Heavy slot 3), else -1
};

inline ChassisProfile ProfileForChassis(bool nf, int chassis)
{
	// NF: 2 Light, 3 Med, 5 Heavy. BE: 10 AFV, 11 Med, 13 Heavy.
	// Slot types from scripts/vehicle_*.txt (VPK verified):
	//   NF Light (2):  slot 0 cannon (s1), slot 1 MG (s1), slot 2 missile (s1)
	//   BE AFV   (10): slot 0 MG (s1),     slot 1 cannon (s1), slot 2 missile (s1)
	//   NF Med   (3):  slot 0 cannon (s2), slot 1 MG (s2), slot 2 missile (s2)
	//   BE Med   (11): slot 0 cannon (s2), slot 1 MG (s2), slot 2 missile (s2)
	//   NF Heavy (5):  slot 0 cannon (s3), slot 1 MG (s3), slot 2 missile (s3), slot 3 missile (s3)
	//   BE Heavy (13): slot 0 cannon (s3), slot 1 cannon (s3), slot 2 MG (s3), slot 3 missile (s3)
	if (chassis == 5)
		return {5, 820, 580, 0, -1, 1, kWeaponMedChainGun, 60, 50, {6, 4, 5, 5}, kEngineHeavyStd, 40, kEngineHeavyGas, 150, 2, 3};
	if (chassis == 13)
		return {13, 850, 550, 0, 1, 2, kWeaponMedChainGun, 60, 50, {6, 4, 5, 5}, kEngineHeavyStd, 40, kEngineHeavyGas, 150, 3, -1};
	if (chassis == 3)
		return {3, 170, 435, 0, -1, 1, kWeaponMedChainGun, 60, 50, {4, 3, 3, 3}, kEngineMedStd, 30, kEngineMedGas, 90, 2, -1};
	if (chassis == 11)
		return {11, 220, 380, 0, -1, 1, kWeaponMedChainGun, 60, 50, {4, 3, 3, 3}, kEngineMedStd, 30, kEngineMedGas, 90, 2, -1};
	if (chassis == 10 || (!nf && chassis != 2))
		return {10, 60, 320, 1, -1, 0, kWeaponStdMg, 30, 30, {2, 2, 2, 2}, kEngineLightStd, 20, kEngineLightGas, 75, 2, -1};
	return {2, 110, 260, 0, -1, 1, kWeaponStdMg, 30, 30, {2, 2, 2, 2}, kEngineLightStd, 20, kEngineLightGas, 75, 2, -1};
}

inline Loadout MakeJeepLoadout(bool nf)
{
	Loadout out;
	out.chassis = nf ? 0 : 8;
	out.cannonSlot = -1;
	out.cannonWeapon = -1;
	out.mgSlot = -1;
	out.mgWeapon = -1;
	out.armorType = kArmorPlain;
	out.armorLevels[0] = out.armorLevels[1] = out.armorLevels[2] = out.armorLevels[3] = 0;
	out.engine = nf ? kEngineNfJeep : kEngineImpJeep;
	out.estimatedCost = (nf ? 50 : 40) + 10;
	out.totalWeight = 10;
	out.maxWeight = 28;
	return out;
}

inline Loadout MakeApcLoadout(bool nf)
{
	// NF APC (1): cost 200, maxWeight 265; BE APC (9): cost 240, maxWeight 265.
	// Slot 0 = T0/S3 (MG), engine 7 = APC Standard.
	Loadout out;
	out.chassis = nf ? 1 : 9;
	out.cannonSlot = -1;
	out.cannonWeapon = -1;
	out.mgSlot = 0;
	out.mgWeapon = kWeaponMedChainGun;
	out.armorType = kArmorPlain;
	out.armorLevels[0] = out.armorLevels[1] = out.armorLevels[2] = out.armorLevels[3] = 2;
	out.engine = kEngineApcStd;
	out.estimatedCost = (nf ? 200 : 240) + 60 + 20 + 8 * 8;
	out.totalWeight = 50 + 30 + 8 * 15;
	out.maxWeight = 265;
	return out;
}

// Trim armor plates symmetrically (rear first, then sides, then front down to min plates)
// until totalWeight <= maxWeight so every loadout obeys exact VPK chassis weight limits.
inline void TrimLoadoutArmorToWeight(Loadout& out, int plateCost, int plateWt)
{
	if (plateWt <= 0 || out.totalWeight <= out.maxWeight)
		return;
	// Prefer trimming rear down toward 2, then left/right in pairs, then rear->1, then front->2, then front->1.
	const int phases[4][4] = {
		{ 1, 2, 3, -1 }, // rear + sides (keep left/right balanced)
		{ 1, 0, 2, 3 },  // allow front to drop slightly once rear/sides are trimmed
		{ 2, 3, 1, 0 },
		{ 0, 1, 2, 3 }
	};
	const int minPlates[4][4] = {
		{ 6, 2, 2, 2 },
		{ 4, 2, 2, 2 },
		{ 2, 1, 1, 1 },
		{ 1, 1, 1, 1 }
	};
	for (int phase = 0; phase < 4 && out.totalWeight > out.maxWeight; ++phase)
	{
		for (int pass = 0; pass < 6 && out.totalWeight > out.maxWeight; ++pass)
		{
			bool trimmed = false;
			for (int k = 0; k < 4 && out.totalWeight > out.maxWeight; ++k)
			{
				const int side = phases[phase][k];
				if (side < 0 || side > 3)
					continue;
				if (out.armorLevels[side] > minPlates[phase][side])
				{
					--out.armorLevels[side];
					out.totalWeight -= plateWt;
					out.estimatedCost -= plateCost;
					trimmed = true;
				}
			}
			if (!trimmed)
				break;
		}
	}
}

// withMissile (3.10f) adds the Standard Missile Launcher. Heavy tanks mount their second heavy
// weapon slot too (BE Heavy: 2nd cannon in slot 1; NF Heavy: 2nd missile in slot 3 when armed).
inline Loadout BuildTankLoadout(const ChassisProfile& p, bool useGasEngine, bool useCompositeArmor,
	bool withMissile = false)
{
	Loadout out;
	out.chassis = p.chassis;
	out.cannonSlot = p.cannonSlot;
	out.cannonWeapon = kWeaponStdCannon;
	out.mgSlot = p.mgSlot;
	out.mgWeapon = p.mgWeapon;
	out.armorType = useCompositeArmor ? kArmorComposite : kArmorPlain;
	int plates = 0;
	for (int i = 0; i < 4; ++i)
	{
		out.armorLevels[i] = p.armorLevels[i];
		plates += p.armorLevels[i];
	}
	out.engine = useGasEngine ? p.gasEngine : p.stdEngine;
	const int engineCost = useGasEngine ? p.gasEngineCost : p.stdEngineCost;
	const int engineWeight = useGasEngine ? 20 : 30;
	const int armorPlateCost = useCompositeArmor ? 40 : 8;
	out.estimatedCost = p.chassisCost + 50 + p.mgCost + engineCost + plates * armorPlateCost;
	out.totalWeight = 50 + p.mgWeight + engineWeight + plates * 15;
	out.maxWeight = p.maxWeight;
	if (p.cannonSlot2 >= 0)
	{
		Loadout dual = out;
		dual.cannonSlot2 = p.cannonSlot2;
		dual.cannonWeapon2 = kWeaponStdCannon;
		dual.estimatedCost += 50;
		dual.totalWeight += 50;
		TrimLoadoutArmorToWeight(dual, armorPlateCost, 15);
		if (dual.totalWeight <= dual.maxWeight)
			out = dual;
	}
	if (withMissile && p.missileSlot >= 0)
	{
		Loadout armed = out;
		armed.missileSlot = p.missileSlot;
		armed.missileWeapon = kWeaponStdMissile;
		armed.estimatedCost += kMissileCost;
		armed.totalWeight += kMissileWeight;
		if (p.missileSlot2 >= 0)
		{
			armed.missileSlot2 = p.missileSlot2;
			armed.missileWeapon2 = kWeaponStdMissile;
			armed.estimatedCost += kMissileCost;
			armed.totalWeight += kMissileWeight;
		}
		while (armed.totalWeight > armed.maxWeight && armed.armorLevels[1] > 1)
		{
			--armed.armorLevels[1];
			armed.totalWeight -= 15;
			armed.estimatedCost -= armorPlateCost;
		}
		TrimLoadoutArmorToWeight(armed, armorPlateCost, 15);
		if (armed.totalWeight <= armed.maxWeight)
			return armed;
	}
	return out;
}

// Wave 7 + Playtest 06.12.: Build a tank loadout with explicit weapon/engine/armor selections,
// dual Heavy Tank weapons (BE Heavy 2x Cannon, NF Heavy 2x Missile), and strict weight-trimming
// so totalWeight never exceeds maxWeight.
inline Loadout BuildCustomTankLoadout(const ChassisProfile& p, int cannonWeapon, int mgWeapon,
	int missileWeapon, int engineId, int armorType, bool includeSecondSlot = true)
{
	Loadout out;
	out.chassis = p.chassis;
	out.cannonSlot = p.cannonSlot;
	out.cannonWeapon = cannonWeapon;
	out.cannonSlot2 = (includeSecondSlot && p.cannonSlot2 >= 0) ? p.cannonSlot2 : -1;
	out.cannonWeapon2 = out.cannonSlot2 >= 0 ? cannonWeapon : -1;
	out.mgSlot = p.mgSlot;
	out.mgWeapon = mgWeapon;
	out.missileSlot = (missileWeapon >= 0 && p.missileSlot >= 0) ? p.missileSlot : -1;
	out.missileWeapon = out.missileSlot >= 0 ? missileWeapon : -1;
	out.missileSlot2 = (includeSecondSlot && out.missileSlot >= 0 && p.missileSlot2 >= 0) ? p.missileSlot2 : -1;
	out.missileWeapon2 = out.missileSlot2 >= 0 ? missileWeapon : -1;
	out.armorType = armorType;
	out.engine = engineId;
	out.maxWeight = p.maxWeight;
	int plates = 0;
	for (int i = 0; i < 4; ++i)
	{
		out.armorLevels[i] = p.armorLevels[i];
		plates += p.armorLevels[i];
	}
	int cannonCost = 0, cannonWt = 0, mgCost = 0, mgWt = 0, misCost = 0, misWt = 0;
	int engCost = 0, engWt = 0, plateCost = 0, plateWt = 0;
	WeaponSpecs(out.cannonWeapon, cannonCost, cannonWt);
	WeaponSpecs(out.mgWeapon, mgCost, mgWt);
	if (out.missileSlot >= 0)
		WeaponSpecs(out.missileWeapon, misCost, misWt);
	EngineSpecs(out.engine, engCost, engWt);
	ArmorSpecs(out.armorType, plateCost, plateWt);
	const int cannonCount = out.cannonSlot2 >= 0 ? 2 : 1;
	const int missileCount = out.missileSlot >= 0 ? (out.missileSlot2 >= 0 ? 2 : 1) : 0;
	out.estimatedCost = p.chassisCost + cannonCount * cannonCost + mgCost +
		missileCount * misCost + engCost + plates * plateCost;
	out.totalWeight = cannonCount * cannonWt + mgWt + missileCount * misWt + engWt + plates * plateWt;

	// Legacy NF light tank with Std Missile drops rear plate first.
	while (out.totalWeight > out.maxWeight && out.armorLevels[1] > 1 && out.armorLevels[0] <= 2)
	{
		--out.armorLevels[1];
		out.totalWeight -= plateWt;
		out.estimatedCost -= plateCost;
	}
	TrimLoadoutArmorToWeight(out, plateCost, plateWt);

	// Fallback if even minimum armor cannot fit: drop 2nd heavy slot first, then missile pod.
	if (out.totalWeight > out.maxWeight && includeSecondSlot &&
		(out.cannonSlot2 >= 0 || out.missileSlot2 >= 0))
		return BuildCustomTankLoadout(p, cannonWeapon, mgWeapon, missileWeapon, engineId, armorType, false);
	if (out.totalWeight > out.maxWeight && out.missileSlot >= 0)
		return BuildCustomTankLoadout(p, cannonWeapon, mgWeapon, -1, engineId, armorType, includeSecondSlot);
	return out;
}

// Playtest 06.12.: Clean 2+2 vehicle fire-group layout:
//   - With missiles:
//       Group 1 (g0=1, Anti-Tank): Cannon(s) on Primary (mode=0) + Missile(s) on Secondary (mode=1)
//       Group 2 (g1=1, Allround):  Cannon(s) on Primary (mode=0) + MG on Secondary (mode=1)
//   - Without missiles (tank):
//       Group 1 (g0=1): Cannon(s) on Primary (mode=0) + MG on Secondary (mode=1)
//   - APC (MG only):
//       Group 1 (g0=1): MG on Primary (mode=0)
//   - debugMixed (dev_mixed.sh): puts MG onto Primary (mode=0) with Cannon to test mixed-button refit.
struct WeaponCommandSpec
{
	int slot = -1;
	int weapon = -1;
	int g0 = 0;
	int g1 = 0;
	int mode = 0;        // emp_vehicle_weapon mode: 0 = Primary (Left-Click), 1 = Secondary (Right-Click)
	bool cannonStep = false;
};

struct WeaponCommandList
{
	WeaponCommandSpec items[4];
	int count = 0;
};

inline WeaponCommandList BuildLoadoutWeaponCommands(const Loadout& l, bool debugMixed = false)
{
	WeaponCommandList list;
	if (l.isJeep())
		return list;
	auto push = [&](int slot, int weapon, int g0, int g1, int mode, bool cannonStep) {
		if (slot < 0 || weapon < 0 || list.count >= 4)
			return;
		list.items[list.count++] = { slot, weapon, g0, g1, mode, cannonStep };
	};
	const bool hasMissile = l.missileSlot >= 0 && l.missileWeapon >= 0;
	const bool hasCannon = l.cannonSlot >= 0 && l.cannonWeapon >= 0;
	if (hasCannon)
	{
		const int g1 = hasMissile ? 1 : 0;
		push(l.cannonSlot, l.cannonWeapon, 1, g1, 0, true);
		if (l.cannonSlot2 >= 0 && l.cannonWeapon2 >= 0)
			push(l.cannonSlot2, l.cannonWeapon2, 1, g1, 0, true);
	}
	if (l.mgSlot >= 0 && l.mgWeapon >= 0)
	{
		if (!hasCannon)
			push(l.mgSlot, l.mgWeapon, 1, 0, 0, false); // APC: MG on Primary
		else if (debugMixed)
			push(l.mgSlot, l.mgWeapon, 1, hasMissile ? 1 : 0, 0, false); // intentional collision with Cannon
		else if (hasMissile)
			push(l.mgSlot, l.mgWeapon, 0, 1, 1, false); // Group 2 Secondary only (2+2 layout)
		else
			push(l.mgSlot, l.mgWeapon, 1, 0, 1, false); // Tank without missiles: Group 1 Secondary
	}
	if (hasMissile)
	{
		push(l.missileSlot, l.missileWeapon, 1, 0, 1, false); // Group 1 Secondary (Anti-Tank)
		if (l.missileSlot2 >= 0 && l.missileWeapon2 >= 0)
			push(l.missileSlot2, l.missileWeapon2, 1, 0, 1, false);
	}
	return list;
}

// Playtest 06.12.: Do not force an APC as the team's very first vehicle at match start. Wait until
// combat tanks are already fielded (or later in the match after at least one vehicle has been bought),
// and block simultaneous double-APC purchases while another teammate is already buying one.
inline bool ShouldPrioritizeFirstApc(bool hasAliveApc, bool hasPendingApcBuyer,
	bool apcSpawnResearched, int aliveCombatTanks, int teamVehiclesBought,
	float matchElapsedSec)
{
	if (hasAliveApc || hasPendingApcBuyer || !apcSpawnResearched)
		return false;
	if (aliveCombatTanks >= 2)
		return true;
	if (aliveCombatTanks >= 1 && (teamVehiclesBought >= 2 || matchElapsedSec >= 240.0f))
		return true;
	if (teamVehiclesBought >= 1 && matchElapsedSec >= 300.0f)
		return true;
	return false;
}

inline int SelectBestEngineForChassis(int chassis,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount])
{
	const bool isApc = chassis == 1 || chassis == 9;
	const bool isLight = chassis == 2 || chassis == 10;
	const bool isMed = chassis == 3 || chassis == 11;
	const int stdEng = isApc ? kEngineApcStd : (isLight ? kEngineLightStd : (isMed ? kEngineMedStd : kEngineHeavyStd));
	if (researchDone == nullptr)
		return stdEng;
	// Prefer Gas Turbine (when legacy/phys), Fission (cooling), Bio-Diesel (high stall + light), 3-Phase (speed/torque).
	if (researchDone[EmpiresCommanderEconomy::kResearchGasTurbineEngine])
		return isApc ? kEngineApcGas : (isLight ? kEngineLightGas : (isMed ? kEngineMedGas : kEngineHeavyGas));
	if (researchDone[EmpiresCommanderEconomy::kResearchBioDieselEngine])
		return isApc ? kEngineApcBioDiesel : (isLight ? kEngineLightBioDiesel : (isMed ? kEngineMedBioDiesel : kEngineHeavyBioDiesel));
	if (researchDone[EmpiresCommanderEconomy::kResearchFissionReactor])
		return isApc ? kEngineApcFission : (isLight ? kEngineLightFission : (isMed ? kEngineMedFission : kEngineHeavyFission));
	if (researchDone[EmpiresCommanderEconomy::kResearchThreePhaseMotor])
		return isApc ? kEngineApc3Phase : (isLight ? kEngineLight3Phase : (isMed ? kEngineMed3Phase : kEngineHeavy3Phase));
	return stdEng;
}

inline int SelectBestArmor(const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount])
{
	if (researchDone == nullptr)
		return kArmorPlain;
	if (researchDone[EmpiresCommanderEconomy::kResearchCompositeArmor])
		return kArmorComposite;
	if (researchDone[EmpiresCommanderEconomy::kResearchReactiveArmor])
		return kArmorReactive;
	if (researchDone[EmpiresCommanderEconomy::kResearchRegenerativeArmor])
		return kArmorRegenerative;
	if (researchDone[EmpiresCommanderEconomy::kResearchCapacitiveArmor])
		return kArmorCapacitive;
	if (researchDone[EmpiresCommanderEconomy::kResearchAblativeArmor])
		return kArmorAblative;
	if (researchDone[EmpiresCommanderEconomy::kResearchDeflectiveArmor])
		return kArmorDeflective;
	return kArmorPlain;
}

inline int SelectBestCannonForChassis(int chassis,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount])
{
	if (researchDone == nullptr)
		return kWeaponStdCannon;
	const int slotSize = SlotSizeForChassis(chassis);
	if (slotSize >= 3)
	{
		if (researchDone[EmpiresCommanderEconomy::kResearchRailgun])
			return kWeaponRailgun;
		if (researchDone[EmpiresCommanderEconomy::kResearchPlasmaCannon])
			return kWeaponPlasmaCannon;
		if (researchDone[EmpiresCommanderEconomy::kResearchBiologicalCannon])
			return kWeaponBioCannon;
	}
	if (slotSize >= 2)
	{
		if (researchDone[EmpiresCommanderEconomy::kResearchHighExplosiveShells])
			return kWeaponHeCannon;
		if (researchDone[EmpiresCommanderEconomy::kResearchExtendedRangeCannon])
			return kWeaponRangedCannon;
	}
	return kWeaponStdCannon;
}

inline int SelectBestMissileForChassis(int chassis,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount])
{
	if (researchDone == nullptr)
		return kWeaponStdMissile;
	const int slotSize = SlotSizeForChassis(chassis);
	if (slotSize >= 3)
	{
		if (researchDone[EmpiresCommanderEconomy::kResearchSalvoHomingMissiles])
			return kWeaponSalvoHoming;
		if (researchDone[EmpiresCommanderEconomy::kResearchTowGuidedMissiles])
			return kWeaponTowMissile;
	}
	if (slotSize >= 2)
	{
		if (researchDone[EmpiresCommanderEconomy::kResearchHomingMissiles])
			return kWeaponHomingMissile;
		if (researchDone[EmpiresCommanderEconomy::kResearchUpgradedMissileWarhead])
			return kWeaponUpgradedMissile;
		if (researchDone[EmpiresCommanderEconomy::kResearchSalvoMissileLauncher])
			return kWeaponSalvoMissile;
	}
	return kWeaponStdMissile;
}

inline int SelectBestMgForChassis(const ChassisProfile& p,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount])
{
	if (researchDone == nullptr)
		return p.mgWeapon;
	// TODO 43 (scripts/vehicle_weapons.txt verified): combat tanks already carry cannon + missiles
	// against armor, so the secondary MG slot MUST stay an anti-infantry Bullet MG:
	//   - .50 Cal MG (id 2, size 2, High Caliber Rounds): 20 dmg / 0.06s = 333 DPS, 0.01 spread, 5500 range
	//   - Med Chain Gun (id 7, size 2, p.mgWeapon on Medium/Heavy): 17 dmg / 0.045s = 378 DPS, 2000 range
	//   - Std MG (id 0, size 1, p.mgWeapon on Light/AFV): 17 dmg / 0.1s = 170 DPS, 0.015 spread, 3000 range
	// Anti-armor MGs (Plasma HMG 5 dmg/50 DPS, DU MG 4 dmg/44 DPS, Bio MG 4 dmg/33 DPS, HE MG 3 dmg/22 DPS
	// with 43% infantry resist) barely scratch infantry and must not replace the anti-infantry MG slot.
	const int slotSize = SlotSizeForChassis(p.chassis);
	if (slotSize >= 2 && researchDone[EmpiresCommanderEconomy::kResearchHighCaliberRounds])
		return kWeapon50CalMg;
	return p.mgWeapon;
}

inline Loadout ApplyTechUpgrades(const ChassisProfile& p,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount],
	float availableBudget, bool wantMissile, bool budgetIsDelta = false)
{
	const bool unlimited = availableBudget < 0.0f;
	const Loadout base = BuildTankLoadout(p, false, false, false);
	const int baseCost = budgetIsDelta ? base.estimatedCost : 0;
	auto affordable = [&](const Loadout& cand) -> bool {
		return cand.totalWeight <= cand.maxWeight &&
			(unlimited || static_cast<float>(cand.estimatedCost - baseCost) <= availableBudget);
	};

	int cannon = kWeaponStdCannon;
	int mg = p.mgWeapon;
	int missile = -1;
	int engine = p.stdEngine;
	int armor = kArmorPlain;

	// 1. Missile launcher (standard first, then tech upgrade).
	if (wantMissile && p.missileSlot >= 0)
	{
		const Loadout candStd = BuildCustomTankLoadout(p, cannon, mg, kWeaponStdMissile, engine, armor);
		if (candStd.missileSlot >= 0 && affordable(candStd))
			missile = kWeaponStdMissile;
		const int bestMis = SelectBestMissileForChassis(p.chassis, researchDone);
		if (bestMis != kWeaponStdMissile)
		{
			const Loadout candMis = BuildCustomTankLoadout(p, cannon, mg, bestMis, engine, armor);
			if (candMis.missileSlot >= 0 && affordable(candMis))
				missile = bestMis;
		}
	}
	// 2. Upgraded cannon (highest combat impact per resource).
	const int bestCannon = SelectBestCannonForChassis(p.chassis, researchDone);
	if (bestCannon != cannon)
	{
		const Loadout cand = BuildCustomTankLoadout(p, bestCannon, mg, missile, engine, armor);
		if (affordable(cand))
			cannon = bestCannon;
	}
	// 3. Upgraded MG (DU / HE / .50cal / Plasma).
	const int bestMg = SelectBestMgForChassis(p, researchDone);
	if (bestMg != mg)
	{
		const Loadout cand = BuildCustomTankLoadout(p, cannon, bestMg, missile, engine, armor);
		if (affordable(cand))
			mg = bestMg;
	}
	// 4. Researched engine (cooling / torque / speed).
	const int bestEng = SelectBestEngineForChassis(p.chassis, researchDone);
	if (bestEng != engine)
	{
		const Loadout cand = BuildCustomTankLoadout(p, cannon, mg, missile, bestEng, armor);
		if (affordable(cand))
			engine = bestEng;
	}
	// 5. Researched armor (Composite / Reactive / Regenerative / etc.).
	const int bestArm = SelectBestArmor(researchDone);
	if (bestArm != armor)
	{
		const Loadout cand = BuildCustomTankLoadout(p, cannon, mg, missile, engine, bestArm);
		if (affordable(cand))
			armor = bestArm;
	}
	return BuildCustomTankLoadout(p, cannon, mg, missile, engine, armor);
}

// Choose the best affordable chassis and parts for a new purchase.
// researchDone may be nullptr (treated as no research unlocked).
// availableBudget < 0 means unlimited (e.g. debug buy or unknown team pool).
// wantMissile (3.10f) adds the missile launcher when the base build with it is affordable,
// before engine and armour upgrades.
// maxChassisTier (Wave 6): 0=Jeep, 1=Light/AFV/APC, 2=Medium, 3=Heavy.
// blockedChassisMask (Wave 6): bit (1 << chassis) set when server plugin rejected that chassis.
inline Loadout ChoosePurchaseLoadout(bool nf, bool wantJeep,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount], float availableBudget,
	bool wantApc = false, bool wantMissile = false, bool allowHeavyTier = true,
	int maxChassisTier = 3, unsigned int blockedChassisMask = 0U)
{
	auto chassisOk = [&](int ch) -> bool {
		return ChassisTier(ch) <= maxChassisTier &&
			(ch < 0 || ch >= 32 || (blockedChassisMask & (1U << ch)) == 0U);
	};
	if (wantJeep || maxChassisTier <= 0)
		return MakeJeepLoadout(nf);
	if (wantApc)
	{
		const int apcCh = nf ? 1 : 9;
		if (chassisOk(apcCh))
		{
			Loadout apc = MakeApcLoadout(nf);
			const bool unlimited = availableBudget < 0.0f;
			if (unlimited || static_cast<float>(apc.estimatedCost) <= availableBudget)
			{
				if (researchDone != nullptr && (unlimited || availableBudget >= 550.0f))
				{
					const int bestEng = SelectBestEngineForChassis(apcCh, researchDone);
					int eCost = 0, eWt = 0, stdCost = 0, stdWt = 0;
					EngineSpecs(bestEng, eCost, eWt);
					EngineSpecs(kEngineApcStd, stdCost, stdWt);
					if (bestEng != kEngineApcStd && apc.totalWeight - stdWt + eWt <= apc.maxWeight &&
						(unlimited || static_cast<float>(apc.estimatedCost - stdCost + eCost) <= availableBudget))
					{
						apc.engine = bestEng;
						apc.estimatedCost = apc.estimatedCost - stdCost + eCost;
						apc.totalWeight = apc.totalWeight - stdWt + eWt;
					}
					const int bestArm = SelectBestArmor(researchDone);
					if (bestArm != kArmorPlain)
					{
						int pCost = 0, pWt = 0;
						ArmorSpecs(bestArm, pCost, pWt);
						const int newCost = apc.estimatedCost + 8 * (pCost - 8);
						const int newWt = apc.totalWeight + 8 * (pWt - 15);
						if (newWt <= apc.maxWeight && (unlimited || static_cast<float>(newCost) <= availableBudget))
						{
							apc.armorType = bestArm;
							apc.estimatedCost = newCost;
							apc.totalWeight = newWt;
						}
					}
				}
				return apc;
			}
		}
	}

	const bool hasMed = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchMediumTank];
	const bool hasHeavy = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchHeavyTank];
	const bool unlimited = availableBudget < 0.0f;

	// Pick the highest researched, allowed, unblocked chassis whose base build fits the budget.
	const int lightCh = nf ? 2 : 10;
	const int medCh = nf ? 3 : 11;
	const int heavyCh = nf ? 5 : 13;
	ChassisProfile chosen = ProfileForChassis(nf, lightCh);
	bool chosenValid = chassisOk(lightCh);
	if (allowHeavyTier && hasHeavy && chassisOk(heavyCh))
	{
		const ChassisProfile heavy = ProfileForChassis(nf, heavyCh);
		const Loadout baseHeavy = BuildTankLoadout(heavy, false, false);
		if (unlimited || static_cast<float>(baseHeavy.estimatedCost) <= availableBudget)
		{
			chosen = heavy;
			chosenValid = true;
		}
	}
	if (allowHeavyTier && chosen.chassis != heavyCh && hasMed && chassisOk(medCh))
	{
		const ChassisProfile med = ProfileForChassis(nf, medCh);
		const Loadout baseMed = BuildTankLoadout(med, false, false);
		if (unlimited || static_cast<float>(baseMed.estimatedCost) <= availableBudget)
		{
			chosen = med;
			chosenValid = true;
		}
	}
	if (!chosenValid)
		return MakeJeepLoadout(nf);

	return ApplyTechUpgrades(chosen, researchDone, availableBudget, wantMissile, false);
}

inline bool IsRefittableTankChassis(int chassis)
{
	return chassis == 2 || chassis == 3 || chassis == 5 ||
		chassis == 10 || chassis == 11 || chassis == 13;
}

// m_iMaxArmorHealth is the strength of one armor level: 70 plain, 100 composite, 110 reactive, 80 regen.
constexpr int kPlainPlateHealth = 70;

// An ammo trip stays on the free base loadout, but a vehicle with better plates keeps them: the base loadout
// took the composite armor off (heavy 600/400/500/500 -> 420/280/350/350, 20261204-150000).
inline bool RefitAllowsUpgrades(bool ammoTrip, int plateHealth)
{
	return !ammoTrip || plateHealth > kPlainPlateHealth;
}

// Highest armor a side can have once a refit changed the plate strength. The old maximum made a full side count as
// 70 %, so the tank stood on the pad until retreat-timeout. levels < 0: unknown, keep the number of levels.
inline int ArmorMaxAfterPlateChange(int seenMax, int oldPlate, int newPlate, int levels)
{
	if (oldPlate <= 0 || newPlate <= 0 || oldPlate == newPlate)
		return seenMax;
	return levels >= 0 ? levels * newPlate : (seenMax * newPlate + oldPlate / 2) / oldPlate;
}

// Etappe 4: Keep a repair-pad retreat open briefly once hull/armor reach full inside the
// pad's 600-HU healing aura while the tank is finishing its final roll onto the center to refit
// (restores ammo + tech upgrades). Bounded by stalls (< 2) and time since health stopped rising
// (<= 20 s) so a blocked pad still releases cleanly.
inline bool ShouldHoldRepairForPadRefit(bool refitDone, bool preserveCustomLoadout,
	bool loadoutRefit, bool activeRefit, bool onFinishedPadApproach, int padStalls,
	float secondsSinceHealthRise)
{
	if (refitDone)
		return false;
	if (loadoutRefit || activeRefit)
		return true;
	return !preserveCustomLoadout && onFinishedPadApproach &&
		padStalls < 2 && secondsSinceHealthRise <= 20.0f;
}

// Choose a refit loadout for an existing vehicle on a repair pad (chassis cannot change).
// When allowUpgrades is false (e.g. ammo-only trip or tight funds), stays on plain/standard
// so the refit costs 0 difference against a base vehicle. withMissile keeps (or adds) the missile
// launcher; the caller decides (3.10f: keep it when the vehicle already carries one).
inline Loadout ChooseRefitLoadout(bool nf, int currentChassis,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount], bool allowUpgrades, float availableBudget,
	bool withMissile = false)
{
	if (currentChassis == 0 || currentChassis == 8)
		return MakeJeepLoadout(currentChassis == 0);
	if (currentChassis == 1 || currentChassis == 9)
		return MakeApcLoadout(currentChassis == 1);

	const ChassisProfile p = ProfileForChassis(nf, currentChassis);
	const Loadout base = BuildTankLoadout(p, false, false, withMissile);
	if (!allowUpgrades || researchDone == nullptr)
		return base;

	return ApplyTechUpgrades(p, researchDone, availableBudget, withMissile, true);
}

inline const char* ChassisTypeName(int chassis)
{
	switch (chassis)
	{
	case 0: return "nf_jeep";
	case 1: return "nf_apc";
	case 2: return "nf_light";
	case 3: return "nf_medium";
	case 4: return "nf_artillery";
	case 5: return "nf_heavy";
	case 8: return "be_jeep";
	case 9: return "be_apc";
	case 10: return "be_afv";
	case 11: return "be_medium";
	case 12: return "be_artillery";
	case 13: return "be_heavy";
	case 15: return "nf_cv";
	case 16: return "be_cv";
	default: return "unknown";
	}
}

// Wave 3 (Task 4): When Medium or Heavy tank is researched and the team is moderately close
// to affording it, defer buying a lower-tier Light/AFV briefly so the team fields stronger armor.
// Disabled during base alert, for explicit Jeep/APC buys, or when saveTierEnabled is false.
struct TierSaveDecision
{
	bool defer = false;
	int targetChassis = -1;
	int targetCost = 0;
	int shortfall = 0;
};

// Wave 4b: Tiered resource thresholds (No Tank vs. Light/AFV vs. Medium/Heavy).
// Adds an automatic build-money buffer when a human is seated in the own CV as Commander:
// - min_res default 550 (+350 = 900 with human commander): blocks all combat tanks below this
//   floor (or if purchase would dip into protected team reserve); 1st Spawn-APC stays allowed.
// - heavy_min_res default 1350 (+550 = 1900 with human commander): locks Medium/Heavy/Artillery
//   below this threshold while allowing Light/AFV; bypassed during acute base defense (base-alert).
constexpr float kHumanCommanderMinResBuffer = 350.0f;
constexpr float kHumanCommanderHeavyMinResBuffer = 550.0f;
// The very first vehicle of a team needs only its own price (Light 306, AFV 264). The 550 floor is
// against tank spam; on Crossroads (run 20261216-165113) research kept the pool at 317-486 and the
// first tank rolled out 235-290 s after the factory was finished.
constexpr float kFirstVehicleMinRes = 330.0f;

struct VehicleResourceTierDecision
{
	bool allowCombatTank = true;    // threshold (a): Light/AFV or better allowed
	bool allowHeavyOrMedium = true; // threshold (b): Medium/Heavy/Artillery allowed
	bool apcOnlyException = false;  // true when below min_res and 1st Spawn-APC is still allowed
	bool baseAlertBypass = false;   // true when acute base defense bypassed comfort threshold (b)
	float effectiveMinRes = 550.0f;
	float effectiveHeavyMinRes = 1350.0f;
};

inline VehicleResourceTierDecision EvaluateVehicleResourceTiers(
	float teamPool, float wages, float vehicleCost, float teamReserve,
	float minResCvar, float heavyMinResCvar,
	bool humanCommander, bool baseAlertActive, bool needFirstApc, bool needFirstVehicle = false)
{
	VehicleResourceTierDecision out;
	const float clampedMin = minResCvar > 0.0f ? minResCvar : 0.0f;
	const float clampedHeavy = heavyMinResCvar > 0.0f ? heavyMinResCvar : 0.0f;
	out.effectiveMinRes = clampedMin + (humanCommander && clampedMin > 0.0f ? kHumanCommanderMinResBuffer : 0.0f);
	out.effectiveHeavyMinRes = clampedHeavy + (humanCommander && clampedHeavy > 0.0f ? kHumanCommanderHeavyMinResBuffer : 0.0f);

	if (teamPool < 0.0f)
		return out; // unknown pool: let the game decide

	const float safeWages = wages > 0.0f ? wages : 0.0f;
	// A human commander keeps the full floor: the money is theirs to plan.
	if (needFirstVehicle && !humanCommander && out.effectiveMinRes > kFirstVehicleMinRes)
		out.effectiveMinRes = kFirstVehicleMinRes;
	const float safeCost = vehicleCost > 0.0f ? vehicleCost : 0.0f;
	const float safeReserve = teamReserve > 0.0f ? teamReserve : 0.0f;
	const float poolDrain = safeCost > safeWages ? (safeCost - safeWages) : 0.0f;
	const bool keepsReserve = (poolDrain <= 0.0f) || ((teamPool - poolDrain) >= safeReserve);

	if (teamPool < out.effectiveMinRes || !keepsReserve)
	{
		out.allowCombatTank = false;
		out.allowHeavyOrMedium = false;
		out.apcOnlyException = needFirstApc && keepsReserve;
		return out;
	}

	if (teamPool < out.effectiveHeavyMinRes)
	{
		if (baseAlertActive)
		{
			out.allowHeavyOrMedium = true;
			out.baseAlertBypass = true;
		}
		else
		{
			out.allowHeavyOrMedium = false;
		}
	}
	return out;
}

inline TierSaveDecision EvaluateTierSave(bool nf,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount],
	float availableBudget, bool baseAlertActive, bool saveTierEnabled,
	bool wantJeep = false, bool wantApc = false, bool allowHeavyTier = true)
{
	TierSaveDecision out;
	// Wave 4b: No deadlock with rcbot_empires_vehicle_heavy_min_res — when Medium/Heavy are
	// locked by the heavy threshold (allowHeavyTier == false), immediately release Light/AFV.
	if (!saveTierEnabled || baseAlertActive || wantJeep || wantApc || !allowHeavyTier ||
		researchDone == nullptr || availableBudget < 0.0f)
		return out;

	const bool hasMed = researchDone[EmpiresCommanderEconomy::kResearchMediumTank];
	const bool hasHeavy = researchDone[EmpiresCommanderEconomy::kResearchHeavyTank];
	if (!hasMed && !hasHeavy)
		return out;

	// If Heavy is researched, defer when we are within 35% of affording a base Heavy tank.
	if (hasHeavy)
	{
		const ChassisProfile heavy = ProfileForChassis(nf, nf ? 5 : 13);
		const Loadout baseHeavy = BuildTankLoadout(heavy, false, false);
		const float heavyCost = static_cast<float>(baseHeavy.estimatedCost);
		if (availableBudget >= heavyCost)
			return out; // already affordable
		if (availableBudget >= heavyCost * 0.65f)
		{
			out.defer = true;
			out.targetChassis = heavy.chassis;
			out.targetCost = baseHeavy.estimatedCost;
			out.shortfall = static_cast<int>(heavyCost - availableBudget + 0.5f);
			return out;
		}
	}

	// If Medium is researched and not yet affordable, defer when we are within 50% of a base Medium
	// (avoids burning ~230-350 res on a Light/AFV right before Medium at 414/464).
	if (hasMed)
	{
		const ChassisProfile med = ProfileForChassis(nf, nf ? 3 : 11);
		const Loadout baseMed = BuildTankLoadout(med, false, false);
		const float medCost = static_cast<float>(baseMed.estimatedCost);
		if (availableBudget < medCost && availableBudget >= medCost * 0.50f)
		{
			out.defer = true;
			out.targetChassis = med.chassis;
			out.targetCost = baseMed.estimatedCost;
			out.shortfall = static_cast<int>(medCost - availableBudget + 0.5f);
			return out;
		}
	}

	return out;
}

// Wave 3 (Task 2): Command Vehicle auto-repair gating with hysteresis.
// - Explicit Commander Guard order on the CV always repairs immediately to 100%.
// - Unsolicited auto-repair starts only when CV hull < threshold (default 0.50) OR any armor
//   side < 0.25. Once started (alreadyRepairing = true), it repairs with hysteresis up to 0.90,
//   or all the way to 1.00 when there is no other pending building or combat-tank work nearby.
inline bool ShouldRepairCommandVehicle(float hullFrac, float worstArmorFrac,
	bool alreadyRepairing, bool explicitGuardOrder, bool otherWorkPending,
	float hullThreshold = 0.50f)
{
	const float clampedThresh = hullThreshold < 0.05f ? 0.05f : (hullThreshold > 0.99f ? 0.99f : hullThreshold);
	const bool anyDamage = hullFrac < 0.995f || worstArmorFrac < 0.995f;
	if (!anyDamage)
		return false;
	if (explicitGuardOrder)
		return true;
	if (!alreadyRepairing)
		return hullFrac < clampedThresh || worstArmorFrac < 0.25f;
	if (!otherWorkPending)
		return true; // completely idle base: top off to 100%
	return hullFrac < 0.90f || worstArmorFrac < 0.90f;
}

// Wave 3 (Task 3): Earlier repair-pad retreat threshold with distance buffer.
// Starts retreating at ~52% total/hull HP (plus up to +8% buffer for distant pads) OR as soon as
// any shot armor side drops below 25% (plus up to +4% buffer for distant pads).
struct VehicleRetreatEval
{
	bool shouldRetreat = false;
	float effectiveHullThreshold = 0.52f;
	float effectiveArmorThreshold = 0.25f;
	bool lowTotalOrHull = false;
	bool sideBreached = false;
};

inline VehicleRetreatEval EvaluateVehicleRetreat(float hullFrac, float totalFrac,
	bool hasKnownArmorSide, float worstArmorFrac, float bestArmorFrac,
	float nearestPadDist, bool isSpawnApc, float spawnApcHullThreshold = 0.60f,
	float hullThresholdDelta = 0.0f, float armorThresholdDelta = 0.0f)
{
	VehicleRetreatEval out;
	float distBuffer = 0.0f;
	if (nearestPadDist > 2000.0f)
	{
		const float t = (nearestPadDist - 2000.0f) / 10000.0f;
		distBuffer = (t > 1.0f ? 1.0f : t) * 0.08f;
	}
	const float clampedHullDelta = isSpawnApc ? 0.0f :
		(hullThresholdDelta < -0.06f ? -0.06f : (hullThresholdDelta > 0.06f ? 0.06f : hullThresholdDelta));
	const float clampedArmorDelta = isSpawnApc ? 0.0f :
		(armorThresholdDelta < -0.04f ? -0.04f : (armorThresholdDelta > 0.04f ? 0.04f : armorThresholdDelta));
	const float baseHull = isSpawnApc ? spawnApcHullThreshold : (0.52f + clampedHullDelta);
	out.effectiveHullThreshold = baseHull + distBuffer;
	if (out.effectiveHullThreshold > 0.72f)
		out.effectiveHullThreshold = 0.72f;
	if (!isSpawnApc && out.effectiveHullThreshold < 0.42f)
		out.effectiveHullThreshold = 0.42f;
	out.effectiveArmorThreshold = 0.25f + clampedArmorDelta + distBuffer * 0.5f;
	if (out.effectiveArmorThreshold > 0.35f)
		out.effectiveArmorThreshold = 0.35f;
	if (!isSpawnApc && out.effectiveArmorThreshold < 0.18f)
		out.effectiveArmorThreshold = 0.18f;

	out.lowTotalOrHull = hullFrac < out.effectiveHullThreshold || totalFrac < out.effectiveHullThreshold;
	out.sideBreached = hasKnownArmorSide &&
		(worstArmorFrac < out.effectiveArmorThreshold || bestArmorFrac < 0.30f);
	out.shouldRetreat = out.lowTotalOrHull || out.sideBreached;
	return out;
}

// User feedback 04.12. (binary CEmpTank::DoRepairs 0x69a760, CEmpTank::UpdateLastDamageTime 0x691390):
// Empires blocks ALL repair-pad hull/armor repairs for 10.0 s after non-biological vehicle damage.
// Add 0.5 s safety margin so bots waiting on a pad after taking hits never trigger false timeouts.
constexpr float kRepairPadDamageCooldown = 10.5f;

inline bool PadDamageCooldownActive(float now, float lastDamageAt)
{
	return lastDamageAt > 0.0f && now >= lastDamageAt && (now - lastDamageAt) < kRepairPadDamageCooldown;
}

// Picks the next side to weld when rotating off a blocked or stalled side in REPAIR_ASSIST.
// Follows clockwise order (0 front -> 3 right -> 1 rear -> 2 left) and skips sides whose armor
// is already full when hull is full, preventing infinite 0->2(side-full)->0(blocked) ping-pong.
inline int PickNextRepairSide(int currentSide, const bool sideDamaged[4], bool hullDamaged)
{
	static const int kNextSide[4] = { 3, 2, 0, 1 };
	int cur = (currentSide >= 0 && currentSide < 4) ? currentSide : 0;
	for (int step = 0; step < 3; ++step)
	{
		cur = kNextSide[cur];
		if (sideDamaged[cur])
			return cur;
	}
	if (hullDamaged)
		return kNextSide[(currentSide >= 0 && currentSide < 4) ? currentSide : 0];
	// All other sides are already full: stay on currentSide if still damaged, else clockwise fallback.
	if (currentSide >= 0 && currentSide < 4 && sideDamaged[currentSide])
		return currentSide;
	return kNextSide[(currentSide >= 0 && currentSide < 4) ? currentSide : 0];
}
} // namespace EmpiresVehicleLoadout

#endif
