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
constexpr int kArmorPlain = 0;     // cost 8/plate, wt 15/plate, no research
constexpr int kArmorComposite = 1; // cost 40/plate, wt 15/plate, Composite_Armor (34)

// Weapon indices (scripts/vehicle_weapons.txt).
constexpr int kWeaponStdMg = 0;        // type 0, size 1, cost 30, wt 30, no research
constexpr int kWeaponMedChainGun = 7;  // type 0, size 2, cost 60, wt 50, no research
constexpr int kWeaponStdCannon = 12;   // type 1, size 1, cost 50, wt 50, no research
constexpr int kWeaponStdMissile = 27;  // type 3, size 1, cost 40, wt 40, no research (dumb, 2300 u/s)
constexpr int kMissileCost = 40;
constexpr int kMissileWeight = 40;

// Engine indices (scripts/vehicle_engines.txt).
constexpr int kEngineImpJeep = 0;     // type 4, team IMP, cost 10, wt 10
constexpr int kEngineNfJeep = 1;      // type 4, team NF,  cost 10, wt 10
constexpr int kEngineApcStd = 7;      // type 3, APC Standard, cost 20, wt 30
constexpr int kEngineLightStd = 13;   // type 5, cost 20, wt 30
constexpr int kEngineLightGas = 14;   // type 5, cost 75, wt 20, Gas_Turbine_Engine (35)
constexpr int kEngineMedStd = 19;     // type 6, cost 30, wt 30
constexpr int kEngineMedGas = 20;     // type 6, cost 90, wt 20, Gas_Turbine_Engine (35)
constexpr int kEngineHeavyStd = 25;   // type 7, cost 40, wt 30
constexpr int kEngineHeavyGas = 26;   // type 7, cost 150, wt 20, Gas_Turbine_Engine (35)

struct Loadout
{
	int chassis = 2;
	int cannonSlot = 0;       // -1 when none (jeep)
	int cannonWeapon = kWeaponStdCannon;
	int mgSlot = 1;           // -1 when none (jeep)
	int mgWeapon = kWeaponStdMg;
	int missileSlot = -1;     // 3.10f: missile launcher slot, -1 when none
	int missileWeapon = -1;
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
	int mgSlot;
	int mgWeapon;
	int mgCost;
	int mgWeight;
	int armorLevels[4];
	int stdEngine;
	int stdEngineCost;
	int gasEngine;
	int gasEngineCost;
	int missileSlot; // first type-3 weapon_slot (scripts/vehicle_*.txt)
};

inline ChassisProfile ProfileForChassis(bool nf, int chassis)
{
	// NF: 2 Light, 3 Med, 5 Heavy. BE: 10 AFV, 11 Med, 13 Heavy.
	// Slot types from scripts/vehicle_*.txt:
	//   NF Light (2):  slot 0 cannon (s1), slot 1 MG (s1)
	//   BE AFV   (10): slot 0 MG (s1),     slot 1 cannon (s1)
	//   NF Med   (3):  slot 0 cannon (s2), slot 1 MG (s2)
	//   BE Med   (11): slot 0 cannon (s2), slot 1 MG (s2)
	//   NF Heavy (5):  slot 0 cannon (s3), slot 1 MG (s3)
	//   BE Heavy (13): slot 0 cannon (s3), slot 1 cannon (s3), slot 2 MG (s3)
	// Missile launcher (type 3): slot 2 on all of them, slot 3 on the BE Heavy.
	if (chassis == 5)
		return {5, 820, 580, 0, 1, kWeaponMedChainGun, 60, 50, {6, 4, 5, 5}, kEngineHeavyStd, 40, kEngineHeavyGas, 150, 2};
	if (chassis == 13)
		return {13, 850, 550, 0, 2, kWeaponMedChainGun, 60, 50, {6, 4, 5, 5}, kEngineHeavyStd, 40, kEngineHeavyGas, 150, 3};
	if (chassis == 3)
		return {3, 170, 435, 0, 1, kWeaponMedChainGun, 60, 50, {4, 3, 3, 3}, kEngineMedStd, 30, kEngineMedGas, 90, 2};
	if (chassis == 11)
		return {11, 220, 380, 0, 1, kWeaponMedChainGun, 60, 50, {4, 3, 3, 3}, kEngineMedStd, 30, kEngineMedGas, 90, 2};
	if (chassis == 10 || (!nf && chassis != 2))
		return {10, 60, 320, 1, 0, kWeaponStdMg, 30, 30, {2, 2, 2, 2}, kEngineLightStd, 20, kEngineLightGas, 75, 2};
	return {2, 110, 260, 0, 1, kWeaponStdMg, 30, 30, {2, 2, 2, 2}, kEngineLightStd, 20, kEngineLightGas, 75, 2};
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

// withMissile (3.10f) adds the Standard Missile Launcher. When that exceeds the chassis weight
// (NF light tank: 270 > 260 with plain engine), rear plates are dropped down to one; if it still
// does not fit, the missile is left out.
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
	if (withMissile && p.missileSlot >= 0)
	{
		Loadout armed = out;
		armed.missileSlot = p.missileSlot;
		armed.missileWeapon = kWeaponStdMissile;
		armed.estimatedCost += kMissileCost;
		armed.totalWeight += kMissileWeight;
		while (armed.totalWeight > armed.maxWeight && armed.armorLevels[1] > 1)
		{
			--armed.armorLevels[1];
			armed.totalWeight -= 15;
			armed.estimatedCost -= armorPlateCost;
		}
		if (armed.totalWeight <= armed.maxWeight)
			return armed;
	}
	return out;
}

// Choose the best affordable chassis and parts for a new purchase.
// researchDone may be nullptr (treated as no research unlocked).
// availableBudget < 0 means unlimited (e.g. debug buy or unknown team pool).
// wantMissile (3.10f) adds the missile launcher when the base build with it is affordable,
// before engine and armour upgrades.
inline Loadout ChoosePurchaseLoadout(bool nf, bool wantJeep,
	const bool researchDone[EmpiresCommanderEconomy::kResearchItemCount], float availableBudget,
	bool wantApc = false, bool wantMissile = false, bool allowHeavyTier = true)
{
	if (wantJeep)
		return MakeJeepLoadout(nf);
	if (wantApc)
	{
		const Loadout apc = MakeApcLoadout(nf);
		if (availableBudget < 0.0f || static_cast<float>(apc.estimatedCost) <= availableBudget)
			return apc;
	}

	const bool hasMed = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchMediumTank];
	const bool hasHeavy = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchHeavyTank];
	const bool hasComp = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchCompositeArmor];
	const bool hasGas = researchDone != nullptr && researchDone[EmpiresCommanderEconomy::kResearchGasTurbineEngine];
	const bool unlimited = availableBudget < 0.0f;

	// Pick the highest researched chassis whose base build fits the budget.
	// Wave 4b: When allowHeavyTier is false (pool below rcbot_empires_vehicle_heavy_min_res),
	// stay on Light Tank / AFV instead of pulling expensive Medium/Heavy chassis.
	ChassisProfile chosen = ProfileForChassis(nf, nf ? 2 : 10);
	if (allowHeavyTier && hasHeavy)
	{
		const ChassisProfile heavy = ProfileForChassis(nf, nf ? 5 : 13);
		const Loadout baseHeavy = BuildTankLoadout(heavy, false, false);
		if (unlimited || static_cast<float>(baseHeavy.estimatedCost) <= availableBudget)
			chosen = heavy;
	}
	if (allowHeavyTier && chosen.chassis != (nf ? 5 : 13) && hasMed)
	{
		const ChassisProfile med = ProfileForChassis(nf, nf ? 3 : 11);
		const Loadout baseMed = BuildTankLoadout(med, false, false);
		if (unlimited || static_cast<float>(baseMed.estimatedCost) <= availableBudget)
			chosen = med;
	}

	// Layer the missile launcher, then researched engine and armor upgrades when affordable.
	Loadout current = BuildTankLoadout(chosen, false, false);
	bool missile = false;
	if (wantMissile)
	{
		const Loadout withMissile = BuildTankLoadout(chosen, false, false, true);
		if (withMissile.missileSlot >= 0 &&
			(unlimited || static_cast<float>(withMissile.estimatedCost) <= availableBudget))
		{
			missile = true;
			current = withMissile;
		}
	}
	bool useGas = false;
	if (hasGas)
	{
		const Loadout withGas = BuildTankLoadout(chosen, true, false, missile);
		if (unlimited || static_cast<float>(withGas.estimatedCost) <= availableBudget)
		{
			useGas = true;
			current = withGas;
		}
	}
	if (hasComp)
	{
		const Loadout withComp = BuildTankLoadout(chosen, useGas, true, missile);
		if (unlimited || static_cast<float>(withComp.estimatedCost) <= availableBudget)
			current = withComp;
	}
	return current;
}

inline bool IsRefittableTankChassis(int chassis)
{
	return chassis == 2 || chassis == 3 || chassis == 5 ||
		chassis == 10 || chassis == 11 || chassis == 13;
}

// m_iMaxArmorHealth is the strength of one armor level: 70 plain, 100 composite.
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

	const bool hasComp = researchDone[EmpiresCommanderEconomy::kResearchCompositeArmor];
	const bool hasGas = researchDone[EmpiresCommanderEconomy::kResearchGasTurbineEngine];
	const bool unlimited = availableBudget < 0.0f;

	bool useGas = false;
	bool useComp = false;
	if (hasGas)
	{
		const Loadout withGas = BuildTankLoadout(p, true, false, withMissile);
		const int delta = withGas.estimatedCost - base.estimatedCost;
		if (unlimited || static_cast<float>(delta) <= availableBudget)
			useGas = true;
	}
	if (hasComp)
	{
		const Loadout withComp = BuildTankLoadout(p, useGas, true, withMissile);
		const int delta = withComp.estimatedCost - base.estimatedCost;
		if (unlimited || static_cast<float>(delta) <= availableBudget)
			useComp = true;
	}
	return BuildTankLoadout(p, useGas, useComp, withMissile);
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
	bool humanCommander, bool baseAlertActive, bool needFirstApc)
{
	VehicleResourceTierDecision out;
	const float clampedMin = minResCvar > 0.0f ? minResCvar : 0.0f;
	const float clampedHeavy = heavyMinResCvar > 0.0f ? heavyMinResCvar : 0.0f;
	out.effectiveMinRes = clampedMin + (humanCommander && clampedMin > 0.0f ? kHumanCommanderMinResBuffer : 0.0f);
	out.effectiveHeavyMinRes = clampedHeavy + (humanCommander && clampedHeavy > 0.0f ? kHumanCommanderHeavyMinResBuffer : 0.0f);

	if (teamPool < 0.0f)
		return out; // unknown pool: let the game decide

	const float safeWages = wages > 0.0f ? wages : 0.0f;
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
	float nearestPadDist, bool isSpawnApc, float spawnApcHullThreshold = 0.60f)
{
	VehicleRetreatEval out;
	float distBuffer = 0.0f;
	if (nearestPadDist > 2000.0f)
	{
		const float t = (nearestPadDist - 2000.0f) / 10000.0f;
		distBuffer = (t > 1.0f ? 1.0f : t) * 0.08f;
	}
	const float baseHull = isSpawnApc ? spawnApcHullThreshold : 0.52f;
	out.effectiveHullThreshold = baseHull + distBuffer;
	if (out.effectiveHullThreshold > 0.72f)
		out.effectiveHullThreshold = 0.72f;
	out.effectiveArmorThreshold = 0.25f + distBuffer * 0.5f;
	if (out.effectiveArmorThreshold > 0.35f)
		out.effectiveArmorThreshold = 0.35f;

	out.lowTotalOrHull = hullFrac < out.effectiveHullThreshold || totalFrac < out.effectiveHullThreshold;
	out.sideBreached = hasKnownArmorSide &&
		(worstArmorFrac < out.effectiveArmorThreshold || bestArmorFrac < 0.30f);
	out.shouldRetreat = out.lowTotalOrHull || out.sideBreached;
	return out;
}
} // namespace EmpiresVehicleLoadout

#endif
