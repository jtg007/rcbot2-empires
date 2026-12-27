// Unit tests for research- and budget-aware vehicle loadout selection (bot_empires_vehicle_loadout.h).
#include "bot_empires_vehicle_loadout.h"

#include <cstdlib>
#include <iostream>

using namespace EmpiresCommanderEconomy;
using namespace EmpiresVehicleLoadout;

namespace
{
void Require(bool condition, const char* message)
{
	if (!condition)
	{
		std::cerr << "FAIL: " << message << "\n";
		std::exit(1);
	}
}
}

int main()
{
	bool none[kResearchItemCount] = {};

	// 1. Unresearched baseline matches legacy hardcoded purchases exactly.
	{
		const Loadout nfLight = ChoosePurchaseLoadout(true, false, none, -1.0f);
		Require(nfLight.chassis == 2 && nfLight.cannonSlot == 0 && nfLight.cannonWeapon == 12 &&
			nfLight.mgSlot == 1 && nfLight.mgWeapon == 0 && nfLight.armorType == 0 &&
			nfLight.armorLevels[0] == 2 && nfLight.engine == 13 && nfLight.estimatedCost == 274 &&
			nfLight.totalWeight <= nfLight.maxWeight, "VL-1 NF unresearched light tank baseline");

		const Loadout beAfv = ChoosePurchaseLoadout(false, false, none, -1.0f);
		Require(beAfv.chassis == 10 && beAfv.cannonSlot == 1 && beAfv.cannonWeapon == 12 &&
			beAfv.mgSlot == 0 && beAfv.mgWeapon == 0 && beAfv.armorType == 0 &&
			beAfv.armorLevels[0] == 2 && beAfv.engine == 13 && beAfv.estimatedCost == 224 &&
			beAfv.totalWeight <= beAfv.maxWeight, "VL-2 BE unresearched AFV baseline");

		const Loadout nfJeep = ChoosePurchaseLoadout(true, true, none, -1.0f);
		const Loadout beJeep = ChoosePurchaseLoadout(false, true, none, -1.0f);
		Require(nfJeep.chassis == 0 && nfJeep.engine == 1 && nfJeep.cannonSlot == -1 && nfJeep.isJeep(),
			"VL-3 NF jeep baseline");
		Require(beJeep.chassis == 8 && beJeep.engine == 0 && beJeep.cannonSlot == -1 && beJeep.isJeep(),
			"VL-4 BE jeep baseline");
	}

	// 2. Medium Tank researched -> picks medium chassis with slot 0 cannon, slot 1 Med Chain Gun.
	{
		bool med[kResearchItemCount] = {};
		med[kResearchMediumTank] = true;
		const Loadout nfMed = ChoosePurchaseLoadout(true, false, med, 600.0f);
		Require(nfMed.chassis == 3 && nfMed.cannonSlot == 0 && nfMed.mgSlot == 1 &&
			nfMed.mgWeapon == kWeaponMedChainGun && nfMed.engine == kEngineMedStd &&
			nfMed.armorLevels[0] == 4 && nfMed.totalWeight <= nfMed.maxWeight,
			"VL-5 NF medium tank");

		const Loadout beMed = ChoosePurchaseLoadout(false, false, med, 600.0f);
		Require(beMed.chassis == 11 && beMed.cannonSlot == 0 && beMed.mgSlot == 1 &&
			beMed.mgWeapon == kWeaponMedChainGun && beMed.engine == kEngineMedStd &&
			beMed.totalWeight <= beMed.maxWeight,
			"VL-6 BE medium tank");

		// Low budget falls back to light tank.
		const Loadout fallback = ChoosePurchaseLoadout(true, false, med, 300.0f);
		Require(fallback.chassis == 2, "VL-7 tight budget falls back from medium to light");
	}

	// 3. Heavy Tank + Composite + Gas Turbine -> full endgame build; BE Heavy uses slot 2 for MG.
	{
		bool full[kResearchItemCount] = {};
		full[kResearchMediumTank] = true;
		full[kResearchHeavyTank] = true;
		full[kResearchCompositeArmor] = true;
		full[kResearchGasTurbineEngine] = true;

		const Loadout nfHeavy = ChoosePurchaseLoadout(true, false, full, 2500.0f);
		Require(nfHeavy.chassis == 5 && nfHeavy.cannonSlot == 0 && nfHeavy.mgSlot == 1 &&
			nfHeavy.armorType == kArmorComposite && nfHeavy.engine == kEngineHeavyGas &&
			nfHeavy.totalWeight <= nfHeavy.maxWeight,
			"VL-8 NF heavy full tech");

		const Loadout beHeavy = ChoosePurchaseLoadout(false, false, full, 2500.0f);
		Require(beHeavy.chassis == 13 && beHeavy.cannonSlot == 0 && beHeavy.mgSlot == 2 &&
			beHeavy.armorType == kArmorComposite && beHeavy.engine == kEngineHeavyGas &&
			beHeavy.totalWeight <= beHeavy.maxWeight,
			"VL-9 BE heavy full tech (MG in slot 2)");

		// Mid budget with full tech: buys Medium + Gas Turbine + Composite instead of unaffordable Heavy.
		const Loadout mid = ChoosePurchaseLoadout(true, false, full, 950.0f);
		Require(mid.chassis == 3 && mid.engine == kEngineMedGas && mid.armorType == kArmorComposite,
			"VL-10 mid budget buys upgraded medium instead of unaffordable heavy");
	}

	// 4. Pad refit preserves chassis and respects allowUpgrades & budget.
	{
		bool tech[kResearchItemCount] = {};
		tech[kResearchCompositeArmor] = true;
		tech[kResearchGasTurbineEngine] = true;

		const Loadout freeRefit = ChooseRefitLoadout(false, 10, tech, false, 1000.0f);
		Require(freeRefit.chassis == 10 && freeRefit.armorType == kArmorPlain && freeRefit.engine == kEngineLightStd,
			"VL-11 ammo/free refit keeps plain+std");

		const Loadout upRefit = ChooseRefitLoadout(false, 10, tech, true, 500.0f);
		Require(upRefit.chassis == 10 && upRefit.armorType == kArmorComposite && upRefit.engine == kEngineLightGas,
			"VL-12 upgraded refit applies composite+gas on existing chassis");

		// Medium and Heavy chassis are refittable and preserve their chassis & slot layout.
		Require(IsRefittableTankChassis(2) && IsRefittableTankChassis(3) && IsRefittableTankChassis(5) &&
			IsRefittableTankChassis(10) && IsRefittableTankChassis(11) && IsRefittableTankChassis(13) &&
			!IsRefittableTankChassis(0) && !IsRefittableTankChassis(1) &&
			!IsRefittableTankChassis(8) && !IsRefittableTankChassis(9),
			"VL-13 IsRefittableTankChassis covers all 6 tank chassis only");

		const Loadout nfMedRefit = ChooseRefitLoadout(true, 3, tech, false, 1000.0f);
		Require(nfMedRefit.chassis == 3 && nfMedRefit.cannonSlot == 0 && nfMedRefit.mgSlot == 1 &&
			nfMedRefit.armorType == kArmorPlain && nfMedRefit.engine == kEngineMedStd &&
			nfMedRefit.totalWeight <= nfMedRefit.maxWeight,
			"VL-14 NF medium ammo refit");

		const Loadout beHeavyRefit = ChooseRefitLoadout(false, 13, tech, true, 1500.0f);
		Require(beHeavyRefit.chassis == 13 && beHeavyRefit.cannonSlot == 0 && beHeavyRefit.mgSlot == 2 &&
			beHeavyRefit.armorType == kArmorComposite && beHeavyRefit.engine == kEngineHeavyGas &&
			beHeavyRefit.totalWeight <= beHeavyRefit.maxWeight,
			"VL-15 BE heavy upgraded refit");
	}

	// 4a. Ammo trips keep better plates; the armor maximum follows the plates.
	Require(!RefitAllowsUpgrades(true, 70) && RefitAllowsUpgrades(true, 100) && RefitAllowsUpgrades(false, 70),
		"VL-15a ammo trip: free base loadout for plain plates, composite kept");
	Require(ArmorMaxAfterPlateChange(600, 100, 70, 6) == 420 && ArmorMaxAfterPlateChange(600, 100, 70, -1) == 420,
		"VL-15b composite to plain: 420 is full");
	Require(ArmorMaxAfterPlateChange(280, 70, 100, 4) == 400 && ArmorMaxAfterPlateChange(280, 70, 70, 5) == 280 &&
		ArmorMaxAfterPlateChange(280, 0, 70, 5) == 280, "VL-15c plain to composite, unchanged, first read");

	// 4b. 3.10f missile launcher: slot 2 (BE heavy slot 3), weight kept, budget respected.
	{
		const Loadout nfLight = ChoosePurchaseLoadout(true, false, none, -1.0f, false, true);
		Require(nfLight.missileSlot == 2 && nfLight.missileWeapon == kWeaponStdMissile &&
			nfLight.armorLevels[1] == 1 && nfLight.totalWeight == 255 && nfLight.estimatedCost == 274 + 40 - 8,
			"VL-16 NF light tank drops one rear plate to carry the missile");
		const Loadout beAfv = ChoosePurchaseLoadout(false, false, none, -1.0f, false, true);
		Require(beAfv.missileSlot == 2 && beAfv.armorLevels[1] == 2 && beAfv.estimatedCost == 264 &&
			beAfv.totalWeight <= beAfv.maxWeight, "VL-17 BE AFV missile in slot 2, full armour");
		const Loadout poor = ChoosePurchaseLoadout(false, false, none, 240.0f, false, true);
		Require(poor.chassis == 10 && poor.missileSlot == -1, "VL-18 no missile when the budget is short");
		const Loadout off = ChoosePurchaseLoadout(true, false, none, -1.0f);
		Require(off.missileSlot == -1 && off.armorLevels[1] == 2, "VL-19 missile off by default");
		bool full[kResearchItemCount] = {};
		full[kResearchHeavyTank] = full[kResearchGasTurbineEngine] = true;
		const Loadout beHeavy = ChoosePurchaseLoadout(false, false, full, 2500.0f, false, true);
		Require(beHeavy.chassis == 13 && beHeavy.missileSlot == 3 && beHeavy.totalWeight <= beHeavy.maxWeight,
			"VL-20 BE heavy missile in slot 3");
		const Loadout nfGas = ChoosePurchaseLoadout(true, false, full, 400.0f, false, true);
		Require(nfGas.chassis == 2 && nfGas.missileSlot == 2 && nfGas.engine == kEngineLightGas &&
			nfGas.armorLevels[1] == 2 && nfGas.totalWeight == 260, "VL-21 NF light gas engine keeps full armour");
		const Loadout refit = ChooseRefitLoadout(true, 2, none, false, 1000.0f, true);
		Require(refit.missileSlot == 2 && refit.armorLevels[1] == 1, "VL-22 refit keeps the missile loadout");
		const Loadout apc = ChoosePurchaseLoadout(true, false, none, -1.0f, true, true);
		Require(apc.isApc() && apc.missileSlot == -1, "VL-23 APC never gets a missile");
	}

	// 5. Exhaustive weight invariant across all tech & team combinations.
	for (int team = 0; team < 2; ++team)
	{
		for (int mask = 0; mask < 16; ++mask)
		{
			bool tech[kResearchItemCount] = {};
			tech[kResearchMediumTank] = (mask & 1) != 0;
			tech[kResearchHeavyTank] = (mask & 2) != 0;
			tech[kResearchCompositeArmor] = (mask & 4) != 0;
			tech[kResearchGasTurbineEngine] = (mask & 8) != 0;
			for (float budget : {-1.0f, 250.0f, 500.0f, 1000.0f, 2500.0f})
			{
				const Loadout l = ChoosePurchaseLoadout(team == 0, false, tech, budget);
				Require(l.totalWeight <= l.maxWeight, "VL-INV weight within chassis max");
				const Loadout m = ChoosePurchaseLoadout(team == 0, false, tech, budget, false, true);
				Require(m.totalWeight <= m.maxWeight && (budget < 0.0f || m.estimatedCost <= budget ||
					m.estimatedCost == l.estimatedCost), "VL-INV missile weight and budget");
				Require(m.missileSlot < 0 || (m.missileSlot != m.cannonSlot && m.missileSlot != m.mgSlot),
					"VL-INV missile slot distinct");
				Require(l.cannonSlot >= 0 && l.mgSlot >= 0 && l.cannonSlot != l.mgSlot,
					"VL-INV distinct valid weapon slots");
			}
		}
	}

	// 6. Wave 3: Tier save, Command Vehicle auto-repair hysteresis, and earlier retreat threshold.
	{
		bool medTech[kResearchItemCount] = {};
		medTech[kResearchMediumTank] = true;
		// NF Medium base cost = 414; at 300 res (shortfall 114), save instead of buying Light.
		const TierSaveDecision saveMed = EvaluateTierSave(true, medTech, 300.0f, false, true);
		Require(saveMed.defer && saveMed.targetChassis == 3 && saveMed.shortfall > 0,
			"VL-W3-1 defer Light when Medium researched and moderately close");
		// Base alert overrides tier saving so team responds immediately.
		const TierSaveDecision alertNoSave = EvaluateTierSave(true, medTech, 300.0f, true, true);
		Require(!alertNoSave.defer, "VL-W3-2 base alert disables tier saving");
		// CVar off disables tier saving.
		const TierSaveDecision cvarOff = EvaluateTierSave(true, medTech, 300.0f, false, false);
		Require(!cvarOff.defer, "VL-W3-3 save_tier=0 disables tier saving");
		// Already affords Medium -> do not defer.
		const TierSaveDecision medAffordable = EvaluateTierSave(true, medTech, 450.0f, false, true);
		Require(!medAffordable.defer, "VL-W3-4 affordable Medium does not defer");

		// Heavy researched (NF Heavy base = 1130): at 850 res (>= 65%), defer for Heavy; at 500 res, buy Medium.
		bool heavyTech[kResearchItemCount] = {};
		heavyTech[kResearchMediumTank] = true;
		heavyTech[kResearchHeavyTank] = true;
		const TierSaveDecision saveHeavy = EvaluateTierSave(true, heavyTech, 850.0f, false, true);
		Require(saveHeavy.defer && saveHeavy.targetChassis == 5, "VL-W3-5 defer for Heavy when close");
		const TierSaveDecision buyMedNow = EvaluateTierSave(true, heavyTech, 500.0f, false, true);
		Require(!buyMedNow.defer, "VL-W3-6 buy Medium immediately when Heavy is far away");

		// Command Vehicle auto-repair threshold & hysteresis (Task 2).
		Require(!ShouldRepairCommandVehicle(0.80f, 0.80f, false, false, true, 0.50f),
			"VL-W3-7 CV at 80% hull/armor does not trigger unsolicited repair");
		Require(ShouldRepairCommandVehicle(0.45f, 0.80f, false, false, true, 0.50f),
			"VL-W3-8 CV below 50% hull starts unsolicited repair");
		Require(ShouldRepairCommandVehicle(0.90f, 0.20f, false, false, true, 0.50f),
			"VL-W3-9 CV with armor side below 25% starts unsolicited repair");
		Require(ShouldRepairCommandVehicle(0.85f, 0.85f, true, false, true, 0.50f),
			"VL-W3-10 active CV repair continues via hysteresis up to 90%");
		Require(!ShouldRepairCommandVehicle(0.92f, 0.92f, true, false, true, 0.50f),
			"VL-W3-11 active CV repair stops at 90% when other base work is pending");
		Require(ShouldRepairCommandVehicle(0.92f, 0.92f, true, false, false, 0.50f),
			"VL-W3-12 active CV repair tops off to 100% when completely idle");
		Require(ShouldRepairCommandVehicle(0.95f, 0.95f, false, true, true, 0.50f),
			"VL-W3-13 explicit Guard order on CV always repairs immediately to 100%");
		Require(!ShouldRepairCommandVehicle(1.0f, 1.0f, false, true, false, 0.50f),
			"VL-W3-14 full CV needs no repair");

		// Earlier repair-pad retreat threshold + distance buffer (Task 3).
		const VehicleRetreatEval healthy = EvaluateVehicleRetreat(0.80f, 0.78f, true, 0.60f, 0.90f, 1500.0f, false);
		Require(!healthy.shouldRetreat, "VL-W3-15 healthy tank does not retreat");
		const VehicleRetreatEval lowTotal = EvaluateVehicleRetreat(0.65f, 0.50f, true, 0.40f, 0.60f, 1500.0f, false);
		Require(lowTotal.shouldRetreat && lowTotal.lowTotalOrHull,
			"VL-W3-16 tank retreats at 50% total HP");
		const VehicleRetreatEval sideBreach = EvaluateVehicleRetreat(0.95f, 0.75f, true, 0.22f, 0.90f, 1500.0f, false);
		Require(sideBreach.shouldRetreat && sideBreach.sideBreached,
			"VL-W3-17 tank retreats as soon as a shot armor side falls below 25%");
		const VehicleRetreatEval farPad = EvaluateVehicleRetreat(0.56f, 0.56f, true, 0.50f, 0.70f, 10000.0f, false);
		Require(farPad.shouldRetreat && farPad.effectiveHullThreshold > 0.56f,
			"VL-W3-18 distant repair pad adds retreat buffer");
		const VehicleRetreatEval nearPadSameHp = EvaluateVehicleRetreat(0.56f, 0.56f, true, 0.50f, 0.70f, 1000.0f, false);
		Require(!nearPadSameHp.shouldRetreat,
			"VL-W3-19 near repair pad keeps 52% threshold so 56% stays in fight");
	}

	// 7. Wave 4b: Tiered resource thresholds (No Tank vs Light/AFV vs Medium/Heavy), human commander
	//    buffers, base-alert bypass, and zero deadlock with Wave 3 EvaluateTierSave.
	{
		bool fullTech[kResearchItemCount] = {};
		fullTech[kResearchMediumTank] = true;
		fullTech[kResearchHeavyTank] = true;
		fullTech[kResearchApcSpawn] = true;

		// 1x economy: pool 420 (< 550) blocks combat tanks, but allows 1st Spawn-APC.
		const VehicleResourceTierDecision lowNoApc = EvaluateVehicleResourceTiers(
			420.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, false);
		Require(!lowNoApc.allowCombatTank && !lowNoApc.allowHeavyOrMedium && !lowNoApc.apcOnlyException,
			"VL-W4B-1 1x economy below 550 blocks combat tanks");
		const VehicleResourceTierDecision lowNeedApc = EvaluateVehicleResourceTiers(
			420.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, true);
		Require(!lowNeedApc.allowCombatTank && lowNeedApc.apcOnlyException,
			"VL-W4B-2 1x economy below 550 still allows 1st Spawn-APC");

		// First vehicle of the team: its own price is enough, every later one waits for the floor.
		const VehicleResourceTierDecision first = EvaluateVehicleResourceTiers(
			353.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, false, true);
		Require(first.allowCombatTank && !first.allowHeavyOrMedium, "first vehicle at 353: Light/AFV only");
		Require(ChoosePurchaseLoadout(true, false, fullTech, 353.0f, false, false, first.allowHeavyOrMedium).chassis == 2 &&
			ChoosePurchaseLoadout(false, false, fullTech, 353.0f, false, false, first.allowHeavyOrMedium).chassis == 10,
			"first vehicle at 353 is a Light Tank or an AFV");
		Require(!EvaluateVehicleResourceTiers(300.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, false, true).allowCombatTank,
			"first vehicle still needs its price");
		Require(!EvaluateVehicleResourceTiers(353.0f, 0.0f, 250.0f, 200.0f, 550.0f, 1350.0f, false, false, false, true).allowCombatTank,
			"first vehicle keeps the commander reserve");
		Require(!EvaluateVehicleResourceTiers(600.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, true, false, false, true).allowCombatTank,
			"human commander keeps the full floor");

		// Protected team reserve respected even when pool >= min_res.
		const VehicleResourceTierDecision reserveCut = EvaluateVehicleResourceTiers(
			600.0f, 0.0f, 250.0f, 450.0f, 550.0f, 1350.0f, false, false, false);
		Require(!reserveCut.allowCombatTank,
			"VL-W4B-3 purchase dipping into commander reserve blocked");

		// Mid economy (850 res): Light/AFV allowed, Medium/Heavy locked!
		const VehicleResourceTierDecision midTier = EvaluateVehicleResourceTiers(
			850.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, false);
		Require(midTier.allowCombatTank && !midTier.allowHeavyOrMedium,
			"VL-W4B-4 850 res allows Light/AFV and locks Medium/Heavy");
		const Loadout nfLightOnly = ChoosePurchaseLoadout(true, false, fullTech, 850.0f, false, false, midTier.allowHeavyOrMedium);
		const Loadout beAfvOnly = ChoosePurchaseLoadout(false, false, fullTech, 850.0f, false, false, midTier.allowHeavyOrMedium);
		Require(nfLightOnly.chassis == 2 && beAfvOnly.chassis == 10,
			"VL-W4B-5 ChoosePurchaseLoadout stays on Light/AFV when heavy tier locked");

		// NO DEADLOCK with Wave 3 EvaluateTierSave when heavy/med are locked by heavy_min_res!
		const TierSaveDecision noDeadlockMed = EvaluateTierSave(
			true, fullTech, 350.0f, false, true, false, false, midTier.allowHeavyOrMedium);
		Require(!noDeadlockMed.defer,
			"VL-W4B-6 EvaluateTierSave does NOT deadlock when heavy_min_res locks Medium/Heavy");
		const TierSaveDecision noDeadlockHeavy = EvaluateTierSave(
			true, fullTech, 850.0f, false, true, false, false, midTier.allowHeavyOrMedium);
		Require(!noDeadlockHeavy.defer,
			"VL-W4B-7 EvaluateTierSave immediately releases Light/AFV at 850 res while heavy locked");

		// Base alert bypasses comfort threshold (b) so defense tanks can pull Medium/Heavy.
		const VehicleResourceTierDecision alertTier = EvaluateVehicleResourceTiers(
			900.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, true, false);
		Require(alertTier.allowCombatTank && alertTier.allowHeavyOrMedium && alertTier.baseAlertBypass,
			"VL-W4B-8 base-alert bypasses heavy_min_res comfort threshold");

		// Rich 2000+ economy unlocks Medium/Heavy cleanly.
		const VehicleResourceTierDecision richTier = EvaluateVehicleResourceTiers(
			2100.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, false, false, false);
		Require(richTier.allowCombatTank && richTier.allowHeavyOrMedium,
			"VL-W4B-9 2100 res unlocks Medium/Heavy");
		const Loadout nfHeavy = ChoosePurchaseLoadout(true, false, fullTech, 2100.0f, false, false, richTier.allowHeavyOrMedium);
		Require(nfHeavy.chassis == 5, "VL-W4B-10 2100 res buys NF Heavy when researched");

		// Human commander seated in CV adds automatic +350 / +550 build-money buffers (900 / 1900).
		const VehicleResourceTierDecision humanCmdLow = EvaluateVehicleResourceTiers(
			850.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, true, false, false);
		Require(humanCmdLow.effectiveMinRes == 900.0f && humanCmdLow.effectiveHeavyMinRes == 1900.0f &&
			!humanCmdLow.allowCombatTank,
			"VL-W4B-11 human commander raises thresholds to 900/1900 and blocks combat tanks at 850");
		const VehicleResourceTierDecision humanCmdMid = EvaluateVehicleResourceTiers(
			1500.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, true, false, false);
		Require(humanCmdMid.allowCombatTank && !humanCmdMid.allowHeavyOrMedium,
			"VL-W4B-12 human commander allows Light/AFV at 1500 while locking Medium/Heavy until 1900");
		const VehicleResourceTierDecision humanCmdRich = EvaluateVehicleResourceTiers(
			2000.0f, 0.0f, 250.0f, 0.0f, 550.0f, 1350.0f, true, false, false);
		Require(humanCmdRich.allowCombatTank && humanCmdRich.allowHeavyOrMedium,
			"VL-W4B-13 human commander unlocks Medium/Heavy at >= 1900");

		// Admin custom heavy_min_res = 2000 (without human commander).
		const VehicleResourceTierDecision admin2000 = EvaluateVehicleResourceTiers(
			1950.0f, 0.0f, 250.0f, 0.0f, 550.0f, 2000.0f, false, false, false);
		Require(admin2000.allowCombatTank && !admin2000.allowHeavyOrMedium,
			"VL-W4B-14 admin heavy_min_res=2000 locks Medium/Heavy at 1950");
	}

	// Wave 6-8: Artillery exclusion, armor plate HP, custom weapon loadouts, tier/privilege caps.
	{
		Require(IsArtilleryChassis(4) && IsArtilleryChassis(12), "VL-W6-1 artillery chassis detected");
		Require(!IsArtilleryChassis(3) && !IsArtilleryChassis(13), "VL-W6-2 combat tanks are not artillery");
		Require(PlateHealthForArmorType(kArmorPlain) == 70, "VL-W6-3 plain armor plate HP");
		Require(PlateHealthForArmorType(kArmorComposite) == 100, "VL-W6-4 composite armor plate HP");
		Require(PlateHealthForArmorType(kArmorReactive) == 110, "VL-W6-5 reactive armor plate HP");
		Require(PlateHealthForArmorType(kArmorRegenerative) == 80, "VL-W6-6 regenerative armor plate HP");
		Require(PlateHealthForArmorType(kArmorAblative) == 100, "VL-W6-6b ablative armor plate HP");
		Require(ChassisTier(2) == 1 && ChassisTier(3) == 2 && ChassisTier(5) == 3, "VL-W6-7 NF chassis tiers");
		Require(ChassisTier(10) == 1 && ChassisTier(11) == 2 && ChassisTier(13) == 3, "VL-W6-8 BE chassis tiers");

		bool allTech[EmpiresCommanderEconomy::kResearchItemCount] = {};
		for (int i = 0; i < EmpiresCommanderEconomy::kResearchItemCount; ++i) allTech[i] = true;
		const Loadout customHeavy = ChoosePurchaseLoadout(false, false, allTech, 2500.0f, false, false, true, 3, 0U);
		Require(customHeavy.chassis == 13 && customHeavy.cannonWeapon >= 0, "VL-W6-9 custom BE heavy loadout built");
		Require(customHeavy.armorType != kArmorPlain, "VL-W6-10 custom loadout uses researched armor");

		// Tier cap & privilege fallback mask.
		const Loadout capped = ChoosePurchaseLoadout(true, false, allTech, 2000.0f, false, false, true, 1, 0U);
		Require(ChassisTier(capped.chassis) <= 1, "VL-W6-11 maxChassisTier=1 caps to Light/AFV");
		const unsigned int blockHeavy = (1U << 5);
		const Loadout unblocked = ChoosePurchaseLoadout(true, false, allTech, 2000.0f, false, false, true, 3, blockHeavy);
		Require(unblocked.chassis != 5 && !IsArtilleryChassis(unblocked.chassis),
			"VL-W6-12 blocked chassis mask falls back cleanly without picking artillery");

		// User feedback 04.12.: 10 s repair-pad post-damage cooldown (CEmpTank::DoRepairs 0x69a760).
		Require(!PadDamageCooldownActive(50.0f, -1.0f), "VL-PAD-1 no prior damage -> not in cooldown");
		Require(PadDamageCooldownActive(50.0f, 50.0f), "VL-PAD-2 just hit -> cooldown active");
		Require(PadDamageCooldownActive(60.4f, 50.0f), "VL-PAD-3 10.4 s after hit -> cooldown active");
		Require(!PadDamageCooldownActive(60.6f, 50.0f), "VL-PAD-4 10.6 s after hit -> cooldown ended");

		// Etappe 4: Pad-final refit hold prevents 600-HU repair aura from ending retreat with refit_sent=0.
		Require(ShouldHoldRepairForPadRefit(false, false, false, false, true, 0, 2.0f),
			"VL-PAD-5 final pad approach holds repaired until refit sends");
		Require(!ShouldHoldRepairForPadRefit(true, false, false, false, true, 0, 2.0f),
			"VL-PAD-6 already refitted releases immediately");
		Require(!ShouldHoldRepairForPadRefit(false, true, false, false, true, 0, 2.0f),
			"VL-PAD-7 preserveCustomLoadout does not hold for refit");
		Require(!ShouldHoldRepairForPadRefit(false, false, false, false, true, 2, 2.0f),
			"VL-PAD-8 repeated pad stalls release repaired instead of hanging");
		Require(!ShouldHoldRepairForPadRefit(false, false, false, false, true, 0, 25.0f),
			"VL-PAD-9 >20s without health rise releases repaired (blocked pad bound)");
		Require(!ShouldHoldRepairForPadRefit(false, false, false, false, false, 0, 1.0f),
			"VL-PAD-10 non-pad repair (engineer at CV) does not hold for refit");
		Require(ShouldHoldRepairForPadRefit(false, false, true, false, false, 2, 30.0f),
			"VL-PAD-11 explicit loadoutRefit still holds");
		Require(ShouldHoldRepairForPadRefit(false, false, false, true, false, 2, 30.0f),
			"VL-PAD-12 mid-flight activeRefit still holds");

		// Repair-side rotation must skip already-full sides so blocked side 2 never ping-pongs back to full side 0.
		const bool dmg0Full[4] = { false, true, true, true };
		Require(PickNextRepairSide(2, dmg0Full, false) == 3,
			"VL-REP-1 blocked side 2 skips full side 0 and picks damaged side 3");
		const bool dmgOnly2[4] = { false, false, true, false };
		Require(PickNextRepairSide(2, dmgOnly2, false) == 2,
			"VL-REP-2 single remaining damaged side stays on 2 instead of jumping to full side 0");
		Require(PickNextRepairSide(2, dmgOnly2, true) == 0,
			"VL-REP-3 hull damaged allows rotating to side 0");
	}
	// TODO 43: Combat tanks keep anti-infantry Bullet MGs (.50 Cal / Med Chain Gun / Std MG),
	// never swapping into anti-armor Plasma HMG / DU MG / Bio MG / HE MG.
	{
		bool apMgTech[EmpiresCommanderEconomy::kResearchItemCount] = {};
		apMgTech[EmpiresCommanderEconomy::kResearchHeavyTank] = true;
		apMgTech[EmpiresCommanderEconomy::kResearchMediumTank] = true;
		apMgTech[EmpiresCommanderEconomy::kResearchPlasmaTippedRounds] = true;
		apMgTech[EmpiresCommanderEconomy::kResearchDepletedUraniumRounds] = true;
		apMgTech[EmpiresCommanderEconomy::kResearchExplosiveTippedBullets] = true;
		apMgTech[EmpiresCommanderEconomy::kResearchBiologicalProjectile] = true;
		const Loadout heavyNo50 = ChoosePurchaseLoadout(false, false, apMgTech, 2500.0f, false, false, true, 3, 0U);
		Require(heavyNo50.chassis == 13 && heavyNo50.mgWeapon == kWeaponMedChainGun,
			"VL-43-1 BE Heavy keeps Med Chain Gun instead of Plasma HMG / DU MG / HE MG");

		apMgTech[EmpiresCommanderEconomy::kResearchHighCaliberRounds] = true;
		const Loadout heavyWith50 = ChoosePurchaseLoadout(false, false, apMgTech, 2500.0f, false, false, true, 3, 0U);
		Require(heavyWith50.chassis == 13 && heavyWith50.mgWeapon == kWeapon50CalMg,
			"VL-43-2 BE Heavy upgrades to .50 Cal MG when High Caliber Rounds researched");

		const Loadout medWith50 = ChoosePurchaseLoadout(true, false, apMgTech, 800.0f, false, false, true, 2, 0U);
		Require(medWith50.chassis == 3 && medWith50.mgWeapon == kWeapon50CalMg,
			"VL-43-3 NF Medium upgrades to .50 Cal MG over DU MG");
	}

	// Playtest 06.12.: BE Heavy gets 2x big cannons, NF Heavy gets 2x big missiles, strict weight fit,
	// clean 2+2 fire groups (Group 1 Anti-Tank: Cannon Primary + Missile Secondary; Group 2 Allround:
	// Cannon Primary + MG Secondary), and delayed first APC.
	{
		bool allTech[EmpiresCommanderEconomy::kResearchItemCount] = {};
		for (int i = 0; i < EmpiresCommanderEconomy::kResearchItemCount; ++i)
			allTech[i] = true;

		const Loadout beHeavy = ChoosePurchaseLoadout(false, false, allTech, 5000.0f, false, true, true, 3, 0U);
		Require(beHeavy.chassis == 13 &&
			beHeavy.cannonSlot == 0 && beHeavy.cannonWeapon == kWeaponRailgun &&
			beHeavy.cannonSlot2 == 1 && beHeavy.cannonWeapon2 == kWeaponRailgun &&
			beHeavy.mgSlot == 2 && beHeavy.mgWeapon == kWeapon50CalMg &&
			beHeavy.missileSlot == 3 && beHeavy.missileWeapon == kWeaponSalvoHoming &&
			beHeavy.missileSlot2 == -1 &&
			beHeavy.totalWeight <= beHeavy.maxWeight && beHeavy.maxWeight == 550,
			"VL-P06-1 BE Heavy mounts 2x Railgun + .50 Cal MG + Salvo Homing within 550 max weight");

		const Loadout nfHeavy = ChoosePurchaseLoadout(true, false, allTech, 5000.0f, false, true, true, 3, 0U);
		Require(nfHeavy.chassis == 5 &&
			nfHeavy.cannonSlot == 0 && nfHeavy.cannonWeapon == kWeaponRailgun &&
			nfHeavy.cannonSlot2 == -1 &&
			nfHeavy.mgSlot == 1 && nfHeavy.mgWeapon == kWeapon50CalMg &&
			nfHeavy.missileSlot == 2 && nfHeavy.missileWeapon == kWeaponSalvoHoming &&
			nfHeavy.missileSlot2 == 3 && nfHeavy.missileWeapon2 == kWeaponSalvoHoming &&
			nfHeavy.totalWeight <= nfHeavy.maxWeight && nfHeavy.maxWeight == 580,
			"VL-P06-2 NF Heavy mounts Railgun + .50 Cal MG + 2x Salvo Homing within 580 max weight");

		// Heavy weight invariant under heavy Reactive armor (18 wt/plate) and Standard engine (30 wt).
		bool heavyReactive[EmpiresCommanderEconomy::kResearchItemCount] = {};
		heavyReactive[kResearchHeavyTank] = true;
		heavyReactive[kResearchRailgun] = true;
		heavyReactive[kResearchSalvoHomingMissiles] = true;
		heavyReactive[kResearchReactiveArmor] = true;
		const Loadout beHeavyReact = ChoosePurchaseLoadout(false, false, heavyReactive, 5000.0f, false, true, true, 3, 0U);
		Require(beHeavyReact.chassis == 13 && beHeavyReact.cannonSlot2 == 1 &&
			beHeavyReact.totalWeight <= beHeavyReact.maxWeight,
			"VL-P06-3 BE Heavy dual Railgun + Reactive armor trims plates cleanly <= 550");

		// 2+2 weapon group commands: Group 1 = Cannon(s) Primary + Missile(s) Secondary (no MG);
		// Group 2 = Cannon(s) Primary + MG Secondary (no Missile).
		const WeaponCommandList beCmds = BuildLoadoutWeaponCommands(beHeavy, false);
		Require(beCmds.count == 4, "VL-P06-4 BE Heavy sends 4 weapon commands");
		int g1Primary = 0, g1Secondary = 0, g2Primary = 0, g2Secondary = 0;
		for (int i = 0; i < beCmds.count; ++i)
		{
			const WeaponCommandSpec& w = beCmds.items[i];
			if (w.g0) { if (w.mode == 0) ++g1Primary; else ++g1Secondary; }
			if (w.g1) { if (w.mode == 0) ++g2Primary; else ++g2Secondary; }
			if (w.slot == beHeavy.mgSlot)
				Require(w.g0 == 0 && w.g1 == 1 && w.mode == 1, "VL-P06-5 MG only in Group 2 Secondary");
			if (w.slot == beHeavy.missileSlot)
				Require(w.g0 == 1 && w.g1 == 0 && w.mode == 1, "VL-P06-6 Missile only in Group 1 Secondary");
		}
		Require(g1Primary == 2 && g1Secondary == 1 && g2Primary == 2 && g2Secondary == 1,
			"VL-P06-7 BE Heavy Group 1 = 2x Cannon Prim + 1x Missile Sec, Group 2 = 2x Cannon Prim + 1x MG Sec");

		const WeaponCommandList nfCmds = BuildLoadoutWeaponCommands(nfHeavy, false);
		Require(nfCmds.count == 4, "VL-P06-8 NF Heavy sends 4 weapon commands");
		int nfG1Sec = 0, nfG2Sec = 0;
		for (int i = 0; i < nfCmds.count; ++i)
		{
			const WeaponCommandSpec& w = nfCmds.items[i];
			if (w.g0 && w.mode == 1) ++nfG1Sec;
			if (w.g1 && w.mode == 1) ++nfG2Sec;
		}
		Require(nfG1Sec == 2 && nfG2Sec == 1,
			"VL-P06-9 NF Heavy Group 1 has 2x Missile Sec, Group 2 has 1x MG Sec");

		// debugMixed (dev_mixed.sh) collides MG on Primary (mode=0) with Cannon.
		const WeaponCommandList mixCmds = BuildLoadoutWeaponCommands(beHeavy, true);
		bool mgMixedPrimary = false;
		for (int i = 0; i < mixCmds.count; ++i)
			if (mixCmds.items[i].slot == beHeavy.mgSlot && mixCmds.items[i].mode == 0 && mixCmds.items[i].g0 == 1)
				mgMixedPrimary = true;
		Require(mgMixedPrimary, "VL-P06-10 debugMixed places MG on Primary in Group 1");

		// Delayed first APC policy: no APC at match start before combat tanks, and no simultaneous double-APC buy.
		Require(!ShouldPrioritizeFirstApc(false, false, true, 0, 0, 30.0f),
			"VL-P06-11 match start (0 tanks) does NOT prioritize APC");
		Require(!ShouldPrioritizeFirstApc(false, false, true, 1, 1, 60.0f),
			"VL-P06-12 early match (only 1 tank) still buys combat tank before APC");
		Require(ShouldPrioritizeFirstApc(false, false, true, 2, 2, 90.0f),
			"VL-P06-13 with 2 alive combat tanks, team prioritizes 1st APC");
		Require(!ShouldPrioritizeFirstApc(false, true, true, 2, 2, 90.0f),
			"VL-P06-14 pending APC buyer prevents simultaneous double-APC buy");
		Require(ShouldPrioritizeFirstApc(false, false, true, 1, 1, 310.0f),
			"VL-P06-15 later match (>= 5 min, 1+ vehicle bought) allows APC");
	}

	std::cout << "PASS vehicle loadout policy\n";
	return 0;
}
