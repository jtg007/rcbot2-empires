#ifndef RCBOT_EMPIRES_COMMANDER_ECONOMY_H
#define RCBOT_EMPIRES_COMMANDER_ECONOMY_H

// Build policy of the automatic Commander. Engine-free so it can be unit tested.
// Building type numbers follow CEmpBuildingParse::GetBuildingType in server_srv.so
// (reverse-engineering/notes/buildings.md).

#include <cmath>

namespace EmpiresCommanderEconomy
{
enum BuildType {
	Refinery = 0, Barracks = 1, Radar = 2, Armory = 3, Repair = 4, VehicleFactory = 5,
	MgTurret = 8, MlTurret = 9, TypeCount = 10
};

// Costs from scripts_000.vpk (buildings).
// Research item indexes (scripts/research_items.txt order, server_srv.so GetResearch 0x3a8440).
constexpr int kResearchItemCount = 128;
// Physics (1..12)
constexpr int kResearchPhysics = 1;
constexpr int kResearchSuperheatedPhysics = 2;
constexpr int kResearchPlasmaCannon = 3;
constexpr int kResearchPlasmaTippedRounds = 4;
constexpr int kResearchProjectilePhysics = 5;
constexpr int kResearchExtendedRangeCannon = 6;
constexpr int kResearchDepletedUraniumRounds = 8;
constexpr int kResearchNuclearFission = 9;
constexpr int kResearchFissionReactor = 10;
constexpr int kResearchDeflectiveArmor = 12;
// Chemistry (13..26)
constexpr int kResearchChemistry = 13;
constexpr int kResearchFlagrationCompounds = 14;
constexpr int kResearchExplosiveTippedBullets = 15;
constexpr int kResearchDetonationCompounds = 16;
constexpr int kResearchHighExplosiveShells = 18;
constexpr int kResearchWarheadCompounds = 20;
constexpr int kResearchUpgradedMissileWarhead = 21;
constexpr int kResearchSalvoMissileLauncher = 22;
constexpr int kResearchHeatTransferFluids = 23;
constexpr int kResearchAdvancedCoolantEngine = 24;
constexpr int kResearchAblativeArmor = 25;
// Mechanical (27..39)
constexpr int kResearchMechanical = 27;       // Mechanical_Engineering
constexpr int kResearchUpgradedChassis = 28;  // Upgraded_Chassis, needs 27
constexpr int kResearchMediumTank = 29;       // Medium_Tank_Chassis, needs 28
constexpr int kResearchAdvancedChassis = 31;  // Advanced_Chassis, needs 28
constexpr int kResearchHeavyTank = 32;        // Heavy_Tank_Chassis, needs 31
constexpr int kResearchAdvancedMachining = 33;// Advanced_Machining, needs 27
constexpr int kResearchCompositeArmor = 34;   // Composite_Armor, needs 33
constexpr int kResearchGasTurbineEngine = 35; // Gas_Turbine_Engine, needs 33
constexpr int kResearchApcSpawn = 39;         // APC_Spawn_Point, needs 38 (Start_Researched)
// Electrical (40..50)
constexpr int kResearchElectrical = 40;
constexpr int kResearchAdvancedMagnet = 41;
constexpr int kResearchRailgun = 42;
constexpr int kResearchThreePhaseMotor = 43;
constexpr int kResearchReactiveArmor = 44;
constexpr int kResearchCapacitiveArmor = 45;
constexpr int kResearchTrackingSystems = 46;
constexpr int kResearchHomingMissiles = 47;
constexpr int kResearchTowGuidedMissiles = 48;
constexpr int kResearchSalvoHomingMissiles = 49;
constexpr int kResearchHighCaliberRounds = 50;
// Biology (51..59)
constexpr int kResearchBiology = 51;
constexpr int kResearchRegenerativeArmor = 52;
constexpr int kResearchBioDieselEngine = 53;
constexpr int kResearchChemicalDispersion = 54;
constexpr int kResearchBiologicalWarhead = 55;
constexpr int kResearchProjectileCoating = 57;
constexpr int kResearchBiologicalProjectile = 58;
constexpr int kResearchBiologicalCannon = 59;
// Structural (60..65)
constexpr int kResearchStructural = 60;       // Structural_Engineering
constexpr int kResearchVehicleFactory = 61;   // Vehicle_Factory, needs 60
constexpr int kResearchMgTurret2 = 62;        // Upgraded_Machine_Gun_Turrets_Lvl_2, needs 60
constexpr int kResearchMgTurret3 = 63;        // Upgraded_Machine_Gun_Turrets_Lvl_3, needs 62
constexpr int kResearchMlTurret2 = 64;        // Upgraded_Missile_Launcher_Turrets_Lvl_2, needs 60
constexpr int kResearchMlTurret3 = 65;        // Upgraded_Missile_Launcher_Turrets_Lvl_3, needs 64

// Doctrine 0 (legacy): core VF unlock first, then APC spawn and Medium Tank, turrets, composite/gas, Heavy.
constexpr int kResearchOrder[] = {
	kResearchStructural,
	kResearchVehicleFactory,
	kResearchMechanical,
	kResearchApcSpawn,
	kResearchUpgradedChassis,
	kResearchMediumTank,
	kResearchMgTurret2,
	kResearchMlTurret2,
	kResearchAdvancedMachining,
	kResearchCompositeArmor,
	kResearchGasTurbineEngine,
	kResearchAdvancedChassis,
	kResearchHeavyTank,
	kResearchMgTurret3,
	kResearchMlTurret3,
};

// Wave 7 Doctrine 1: Bio + Chemistry ("Regen Brawler" — Regen Armor + Bio-Diesel + HE Cannon + UML + HE MG).
constexpr int kResearchOrderBioChem[] = {
	kResearchStructural,
	kResearchVehicleFactory,
	kResearchMechanical,
	kResearchApcSpawn,
	kResearchUpgradedChassis,
	kResearchMediumTank,
	kResearchBiology,
	kResearchRegenerativeArmor,
	kResearchBioDieselEngine,
	kResearchChemistry,
	kResearchDetonationCompounds,
	kResearchHighExplosiveShells,
	kResearchWarheadCompounds,
	kResearchUpgradedMissileWarhead,
	kResearchMgTurret2,
	kResearchMlTurret2,
	kResearchFlagrationCompounds,
	kResearchExplosiveTippedBullets,
	kResearchAdvancedChassis,
	kResearchHeavyTank,
	kResearchMgTurret3,
	kResearchMlTurret3,
};

// Wave 7 Doctrine 2: Electrical + Railgun/Homing ("Interceptor/Sniper" — Reactive + 3-Phase + Homing + Railgun + Salvo Homing).
constexpr int kResearchOrderElecRail[] = {
	kResearchStructural,
	kResearchVehicleFactory,
	kResearchMechanical,
	kResearchApcSpawn,
	kResearchUpgradedChassis,
	kResearchMediumTank,
	kResearchElectrical,
	kResearchReactiveArmor,
	kResearchTrackingSystems,
	kResearchHomingMissiles,
	kResearchAdvancedMagnet,
	kResearchThreePhaseMotor,
	kResearchHighCaliberRounds,
	kResearchMgTurret2,
	kResearchMlTurret2,
	kResearchAdvancedChassis,
	kResearchHeavyTank,
	kResearchRailgun,
	kResearchSalvoHomingMissiles,
	kResearchMgTurret3,
	kResearchMlTurret3,
};

// Wave 7 Doctrine 3: Physics + Composite/Plasma ("Apex Heavy" — Ranged Cannon + DU MG + Fission + Composite + Plasma).
constexpr int kResearchOrderPhysPlasma[] = {
	kResearchStructural,
	kResearchVehicleFactory,
	kResearchMechanical,
	kResearchApcSpawn,
	kResearchUpgradedChassis,
	kResearchMediumTank,
	kResearchPhysics,
	kResearchProjectilePhysics,
	kResearchExtendedRangeCannon,
	kResearchDepletedUraniumRounds,
	kResearchNuclearFission,
	kResearchFissionReactor,
	kResearchAdvancedMachining,
	kResearchCompositeArmor,
	kResearchGasTurbineEngine,
	kResearchMgTurret2,
	kResearchMlTurret2,
	kResearchAdvancedChassis,
	kResearchHeavyTank,
	kResearchSuperheatedPhysics,
	kResearchPlasmaCannon,
	kResearchPlasmaTippedRounds,
	kResearchMgTurret3,
	kResearchMlTurret3,
};

inline int ResolveResearchDoctrine(int cvarValue, unsigned int seed)
{
	if (cvarValue >= 0 && cvarValue <= 3)
		return cvarValue;
	return 1 + static_cast<int>(seed % 3U);
}

inline const char* ResearchDoctrineName(int doctrine)
{
	switch (doctrine)
	{
	case 1: return "bio-chem";
	case 2: return "elec-rail";
	case 3: return "phys-plasma";
	default: return "legacy";
	}
}

constexpr float kCost[TypeCount] = {100.0f, 300.0f, 400.0f, 100.0f, 150.0f, 500.0f, 0.0f, 0.0f, 75.0f, 75.0f};

// Whole price of one research item: Cost (per second) x Time, scripts/research_items.txt in
// scripts_000.vpk. emp_sv_research_multiplier shortens the time; the full price is the safe bound.
inline float ResearchTotalCost(int item)
{
	switch (item)
	{
	case kResearchPhysics: return 4.0f * 60.0f;
	case kResearchSuperheatedPhysics: return 2.0f * 60.0f;
	case kResearchPlasmaCannon: return 5.0f * 120.0f;
	case kResearchPlasmaTippedRounds: return 5.0f * 90.0f;
	case kResearchProjectilePhysics: return 2.0f * 60.0f;
	case kResearchExtendedRangeCannon: return 4.0f * 60.0f;
	case kResearchDepletedUraniumRounds: return 4.0f * 60.0f;
	case kResearchNuclearFission: return 2.0f * 60.0f;
	case kResearchFissionReactor: return 4.0f * 60.0f;
	case kResearchDeflectiveArmor: return 4.0f * 90.0f;
	case kResearchChemistry: return 4.0f * 60.0f;
	case kResearchFlagrationCompounds: return 2.0f * 30.0f;
	case kResearchExplosiveTippedBullets: return 4.0f * 60.0f;
	case kResearchDetonationCompounds: return 2.0f * 60.0f;
	case kResearchHighExplosiveShells: return 4.0f * 60.0f;
	case kResearchWarheadCompounds: return 2.0f * 60.0f;
	case kResearchUpgradedMissileWarhead: return 4.0f * 60.0f;
	case kResearchSalvoMissileLauncher: return 4.0f * 45.0f;
	case kResearchHeatTransferFluids: return 2.0f * 60.0f;
	case kResearchAdvancedCoolantEngine: return 4.0f * 60.0f;
	case kResearchAblativeArmor: return 4.0f * 60.0f;
	case kResearchMechanical: return 4.0f * 60.0f;
	case kResearchUpgradedChassis: return 3.0f * 300.0f;
	case kResearchMediumTank: return 5.0f * 120.0f;
	case kResearchAdvancedChassis: return 4.0f * 300.0f;
	case kResearchHeavyTank: return 6.0f * 300.0f;
	case kResearchAdvancedMachining: return 3.0f * 180.0f;
	case kResearchCompositeArmor: return 5.0f * 120.0f;
	case kResearchGasTurbineEngine: return 5.0f * 120.0f;
	case kResearchApcSpawn: return 4.0f * 120.0f;
	case kResearchElectrical: return 4.0f * 60.0f;
	case kResearchAdvancedMagnet: return 2.0f * 60.0f;
	case kResearchRailgun: return 5.0f * 120.0f;
	case kResearchThreePhaseMotor: return 4.0f * 60.0f;
	case kResearchReactiveArmor: return 4.0f * 90.0f;
	case kResearchCapacitiveArmor: return 4.0f * 90.0f;
	case kResearchTrackingSystems: return 2.0f * 60.0f;
	case kResearchHomingMissiles: return 4.0f * 60.0f;
	case kResearchTowGuidedMissiles: return 5.0f * 120.0f;
	case kResearchSalvoHomingMissiles: return 5.0f * 120.0f;
	case kResearchHighCaliberRounds: return 4.0f * 60.0f;
	case kResearchBiology: return 4.0f * 60.0f;
	case kResearchRegenerativeArmor: return 4.0f * 90.0f;
	case kResearchBioDieselEngine: return 4.0f * 60.0f;
	case kResearchChemicalDispersion: return 2.0f * 60.0f;
	case kResearchBiologicalWarhead: return 4.0f * 60.0f;
	case kResearchProjectileCoating: return 2.0f * 60.0f;
	case kResearchBiologicalProjectile: return 4.0f * 60.0f;
	case kResearchBiologicalCannon: return 5.0f * 120.0f;
	case kResearchStructural: return 4.0f * 60.0f;
	case kResearchVehicleFactory: return 4.0f * 60.0f;
	case kResearchMgTurret2: return 4.0f * 120.0f;
	case kResearchMgTurret3: return 4.0f * 150.0f;
	case kResearchMlTurret2: return 4.0f * 120.0f;
	case kResearchMlTurret3: return 4.0f * 150.0f;
	default: return 4.0f * 120.0f;
	}
}

// Next research item to start, or 0 if nothing should be started yet / tree complete.
// Post-VF items (TODO 9.7): once a Vehicle Factory is placed its price is paid, so research goes on;
// before that only while the pool covers the factory and the whole item (Palmbay 20261125-154912:
// 150-181 s idle research with 5000+ resources between the VF research and the finished factory).
inline int NextResearch(const bool done[kResearchItemCount], bool factoryPlaced, float resources, int doctrine = 0)
{
	if (!done[kResearchStructural])
		return kResearchStructural;
	if (!done[kResearchVehicleFactory])
		return kResearchVehicleFactory;
	const int* order = kResearchOrder;
	int count = static_cast<int>(sizeof(kResearchOrder) / sizeof(kResearchOrder[0]));
	if (doctrine == 1)
	{
		order = kResearchOrderBioChem;
		count = static_cast<int>(sizeof(kResearchOrderBioChem) / sizeof(kResearchOrderBioChem[0]));
	}
	else if (doctrine == 2)
	{
		order = kResearchOrderElecRail;
		count = static_cast<int>(sizeof(kResearchOrderElecRail) / sizeof(kResearchOrderElecRail[0]));
	}
	else if (doctrine == 3)
	{
		order = kResearchOrderPhysPlasma;
		count = static_cast<int>(sizeof(kResearchOrderPhysPlasma) / sizeof(kResearchOrderPhysPlasma[0]));
	}
	for (int i = 0; i < count; ++i)
	{
		const int item = order[i];
		if (item < 0 || item >= kResearchItemCount || done[item])
			continue;
		if (!factoryPlaced && resources < kCost[VehicleFactory] + ResearchTotalCost(item))
			return 0;
		return item;
	}
	return 0;
}

// Names for the answer in team chat.
inline const char* ResearchName(int item)
{
	switch (item)
	{
	case kResearchPhysics: return "Physics";
	case kResearchSuperheatedPhysics: return "Superheated Material Physics";
	case kResearchPlasmaCannon: return "Plasma Cannon";
	case kResearchPlasmaTippedRounds: return "Plasma Tipped Rounds";
	case kResearchProjectilePhysics: return "Projectile Physics";
	case kResearchExtendedRangeCannon: return "Extended Range Cannon";
	case kResearchDepletedUraniumRounds: return "Depleted Uranium Rounds";
	case kResearchNuclearFission: return "Nuclear Fission";
	case kResearchFissionReactor: return "Fission Reactor";
	case kResearchDeflectiveArmor: return "Deflective Armor";
	case kResearchChemistry: return "Chemistry";
	case kResearchFlagrationCompounds: return "Improved Flagration Compounds";
	case kResearchExplosiveTippedBullets: return "Explosive Tipped Bullets";
	case kResearchDetonationCompounds: return "Improved Detonation Compounds";
	case kResearchHighExplosiveShells: return "High Explosive Shells";
	case kResearchWarheadCompounds: return "Improved Warhead Compounds";
	case kResearchUpgradedMissileWarhead: return "Upgraded Missile Warhead";
	case kResearchSalvoMissileLauncher: return "Salvo Missile Launcher";
	case kResearchHeatTransferFluids: return "Improved Heat Transfer Fluids";
	case kResearchAdvancedCoolantEngine: return "Advanced Coolant Engine";
	case kResearchAblativeArmor: return "Ablative Armor";
	case kResearchStructural: return "Structural Engineering";
	case kResearchVehicleFactory: return "Vehicle Factory";
	case kResearchMechanical: return "Mechanical Engineering";
	case kResearchApcSpawn: return "APC Spawn Point";
	case kResearchUpgradedChassis: return "Upgraded Chassis";
	case kResearchMediumTank: return "Medium Tank";
	case kResearchMgTurret2: return "MG Turret level 2";
	case kResearchMgTurret3: return "MG Turret level 3";
	case kResearchMlTurret2: return "ML Turret level 2";
	case kResearchMlTurret3: return "ML Turret level 3";
	case kResearchAdvancedMachining: return "Advanced Machining";
	case kResearchCompositeArmor: return "Composite Armor";
	case kResearchGasTurbineEngine: return "Gas Turbine Engine";
	case kResearchAdvancedChassis: return "Advanced Chassis";
	case kResearchHeavyTank: return "Heavy Tank";
	case kResearchElectrical: return "Electrical Engineering";
	case kResearchAdvancedMagnet: return "Advanced Magnet Research";
	case kResearchRailgun: return "Railgun";
	case kResearchThreePhaseMotor: return "3 Phase Electric Motor";
	case kResearchReactiveArmor: return "Reactive Armor";
	case kResearchCapacitiveArmor: return "Capacitive Armor";
	case kResearchTrackingSystems: return "Tracking Systems";
	case kResearchHomingMissiles: return "Homing Missiles";
	case kResearchTowGuidedMissiles: return "TOW Guided Missiles";
	case kResearchSalvoHomingMissiles: return "Salvo Homing Missiles";
	case kResearchHighCaliberRounds: return "High Caliber Rounds";
	case kResearchBiology: return "Biology";
	case kResearchRegenerativeArmor: return "Regenerative Armor";
	case kResearchBioDieselEngine: return "Bio Diesel Engine";
	case kResearchChemicalDispersion: return "Chemical Dispersion";
	case kResearchBiologicalWarhead: return "Biological Warhead";
	case kResearchProjectileCoating: return "Projectile Coating";
	case kResearchBiologicalProjectile: return "Biological Projectile";
	case kResearchBiologicalCannon: return "Biological Cannon";
	default: return "something else";
	}
}

constexpr float kNearVehicleRange = 3800.0f; // CanBuildAt allows 4000, keep a margin

// Discount map income by travel distance. One build radius halves the score.
inline float RefineryScore(float income, float distance)
{
	return income / (1.0f + distance / kNearVehicleRange);
}

// A point nearer the enemy CV than the own one is contested (TODO 5.5): half the score, so an equal
// point on the own side goes first; a much richer contested point can still win.
inline float RefineryScore(float income, float distance, bool enemySide)
{
	return RefineryScore(income, distance) * (enemySide ? 0.5f : 1.0f);
}

// TODO 25 / Wave 1 / P1-b lane build-out: each squad lane (team director flanks A/B/C) gets its
// outer refinery first and then exactly one supporting forward barracks at ~35-55 % of the base-to-base
// advance axis (preferring proximity to that lane's own refinery), without starving home-base Radar/VF
// bootstrap (MATCH_FLOW.md R1-R5). AxisFraction: 0 at the own CV, 1 at the enemy CV.
constexpr float kLaneBarracksMinFraction = 0.35f;
constexpr float kLaneBarracksMaxFraction = 0.55f;
constexpr float kLaneBarracksTargetFraction = 0.475f;
constexpr float kLaneRefineryOuterFraction = 0.15f;
constexpr float kLaneRefineryOuterMinDist = 2200.0f;
constexpr float kLaneBarracksNearRefineryDist = 2400.0f;
constexpr float kVehicleRolloutMinRes = 250.0f; // MATCH_FLOW.md min_vehicle_res
inline float AxisFraction(float hx, float hy, float ex, float ey, float px, float py)
{
	const float ax = ex - hx, ay = ey - hy;
	const float len2 = ax * ax + ay * ay;
	if (len2 < 1.0f)
		return 0.0f;
	return ((px - hx) * ax + (py - hy) * ay) / len2;
}
inline bool LaneBarracksSpotOk(float fraction)
{
	return fraction >= kLaneBarracksMinFraction && fraction <= kLaneBarracksMaxFraction;
}
// An own refinery counts as securing an outer lane only when sufficiently advanced from home base
// (so a home start refinery lying laterally offset beside the CV never spoofs an outer lane).
inline bool IsOuterLaneRefinery(float axisFraction, float cvDistance)
{
	return axisFraction >= kLaneRefineryOuterFraction && cvDistance >= kLaneRefineryOuterMinDist;
}
// Max total forward barracks across active lanes: strictly 1 per active lane (2 on 2-lane maps,
// up to 3 on 3-lane maps).
inline int ForwardBarracksCapForLanes(int laneCount)
{
	if (laneCount < 2)
		return 0;
	return laneCount > 3 ? 3 : laneCount;
}
// Score a lane forward-barracks anchor spot: strongly prefer an assignable engineer, proximity to
// the lane's own secured outer refinery, and target ~47.5% axis fraction.
inline float ScoreLaneBarracksAnchor(float axisFraction, float distToLaneRefinery, bool isAssignableEngineer)
{
	float score = isAssignableEngineer ? 1000.0f : 0.0f;
	if (distToLaneRefinery >= 0.0f && distToLaneRefinery < kLaneBarracksNearRefineryDist)
		score += 400.0f * (1.0f - distToLaneRefinery / kLaneBarracksNearRefineryDist);
	score -= 300.0f * std::fabs(axisFraction - kLaneBarracksTargetFraction);
	return score;
}
// One forward barracks per lane: a lane counts as served by an own barracks on that lane at least this far
// out (fraction of the base axis), so the start barracks beside the CV does not count.
constexpr float kLaneBarracksServedFraction = 0.20f;

struct Step { BuildType type; int targetCount; };

// Economy first (income is the only source), then infantry support, vehicles, the repair pad right
// after the factory (TODO 9.5/M5: behind armory and third refinery it came 346-394 s after the factory),
// supply, and base defense turrets (TODO 5.23).
constexpr Step kBuildOrder[] = {
	{Refinery, 1}, {Refinery, 2}, {Barracks, 1}, {Radar, 1}, {VehicleFactory, 1},
	{Repair, 1}, {Armory, 1}, {Refinery, 3}, {MgTurret, 1}, {MlTurret, 1},
	{Refinery, 4}, {MgTurret, 2}, {MlTurret, 2},
};
constexpr int kBuildOrderSize = sizeof(kBuildOrder) / sizeof(kBuildOrder[0]);

// Surplus spending once the core base stands and resources exceed 1500 (coast 20261128-164103:
// BE hoarded 1180->3968 after kBuildOrder returned Done): take more refineries and fortify.
constexpr float kSurplusBuildResources = 1500.0f;
constexpr Step kSurplusBuildOrder[] = {
	{Refinery, 5}, {MgTurret, 3}, {MlTurret, 3},
	{Refinery, 6}, {MgTurret, 4}, {MlTurret, 4},
};

struct Inventory
{
	int count[TypeCount] = {};        // own buildings including unfinished ones
	bool siteAvailable[TypeCount] = {}; // a placement candidate exists right now
};

enum class Decision { Build, Saving, NoSite, Done };

// First step in order that is still short. A step without a site is skipped so a blocked
// refinery does not stall the rest. An unaffordable step is waited for (saving) instead of
// being replaced by a cheaper one, otherwise the expensive buildings never get built.
// firstType >= 0 (test cvar rcbot_empires_commander_first): build one of that
// type before the normal order.
// saveForRefinery: while one of the first two refineries has no site yet (no own unit within build range of
// a free resource point, an engineer is on the way), do not spend on armory or turrets; that money is the
// refinery once the engineer arrives (Canyon 20261129-120448: NF armory before its second refinery).
// reserveForRefinery (TODO 25, Canyon 16v16 20261129-184942: both commanders built the radar first, 423->27 and
// 455->58, because refinery 1/2 had no site yet and was skipped): while refinery 1 or 2 waits for a site, keep
// its price (100 each) back; any other step is built only from what is left above that reserve.
inline Decision NextBuild(const Inventory& inventory, float resources, BuildType& type, int firstType = -1,
	bool saveForRefinery = false, bool reserveForRefinery = false)
{
	if (firstType >= 0 && firstType < TypeCount && inventory.count[firstType] < 1 &&
		inventory.siteAvailable[firstType])
	{
		type = static_cast<BuildType>(firstType);
		return resources >= kCost[firstType] ? Decision::Build : Decision::Saving;
	}
	bool skippedForSite = false;
	bool refineryWaiting = false;
	for (const Step& step : kBuildOrder)
	{
		if (inventory.count[step.type] >= step.targetCount)
			continue;
		// The pad serves vehicles: not before a factory is placed (Palmbay 20261125-164159: the pad came
		// before the VF research, changed the base layout and the CV took another route to the far site).
		if (step.type == Repair && inventory.count[VehicleFactory] < 1)
			continue;
		if (!inventory.siteAvailable[step.type])
		{
			skippedForSite = true;
			if (step.type == Refinery && step.targetCount <= 2)
				refineryWaiting = true;
			continue;
		}
		if (saveForRefinery && refineryWaiting &&
			(step.type == Armory || step.type == MgTurret || step.type == MlTurret))
			return Decision::NoSite;
		if (reserveForRefinery && refineryWaiting && step.type != Refinery)
		{
			// Wave 1 opening rule: while Refinery 1 or 2 still has no placed site, never spend
			// opening funds on Radar (save for Ref 1/2 first).
			if (step.type == Radar)
				return Decision::NoSite;
			const int missing = (std::max)(0, 2 - inventory.count[Refinery]);
			if (resources - kCost[Refinery] * static_cast<float>(missing) < kCost[step.type])
				return Decision::NoSite;
		}
		type = step.type;
		return resources >= kCost[step.type] ? Decision::Build : Decision::Saving;
	}
	if (resources >= kSurplusBuildResources)
	{
		for (const Step& step : kSurplusBuildOrder)
		{
			if (inventory.count[step.type] >= step.targetCount)
				continue;
			if (!inventory.siteAvailable[step.type])
				continue;
			type = step.type;
			return Decision::Build;
		}
	}
	return skippedForSite ? Decision::NoSite : Decision::Done;
}

// Hold opening funds for Refinery 1/2 (do not spend ahead on Radar) only while a refinery site
// is already ready OR an escortable resource point has at least one field engineer on the team
// who can walk out and build it. When teamFieldEngineers == 0 and no refinery site is ready
// (emp_crossroads 20261209-145403: NF stalled 226 s with 0 Radar / 0 Research / 843 res),
// allow Radar & Research to proceed instead of deadlocking the opening economy.
inline bool ShouldReserveForOpeningRefinery(bool reserveCvar, float curtime,
	bool hasReadyRefinerySite, bool hasEscortSite, int teamFieldEngineers)
{
	if (!reserveCvar || curtime >= 300.0f)
		return false;
	if (hasReadyRefinerySite)
		return true;
	return hasEscortSite && teamFieldEngineers > 0;
}

// Per-lane coupled buildout contract (P1-b, updated per user 09.12.):
// Opening order on multi-lane maps:
//   1. Home Barracks (if missing) + Refineries 1/2 + outer lane refineries first,
//   2. One coupled Forward Barracks per refined active lane (35-55% axis) BEFORE Radar,
//   3. Home Radar -> Research -> unlocked VF -> Repair Pad -> first vehicle rollout (M2-M5 / R1-R5),
//      followed by any remaining lane Forward Barracks ahead of secondary Armory/Turret builds.
struct LaneBuildState
{
	bool active = false;
	bool hasOuterRefinery = false;
	bool hasReadyRefinerySite = false;
	bool hasEscortRefinerySite = false;
	bool hasForwardBarracks = false;
	bool hasForwardBarracksSpot = false;
	bool forwardBarracksSpotHasEngineer = false;
	bool forwardBarracksWalkInProgress = false;
	float bestRefineryScore = 0.0f;
	float bestBarracksRefDist = 1.0e9f;
};

struct PerLaneBuildInput
{
	Inventory inventory;
	float resources = 0.0f;
	bool researchUnlocked = false;
	int livingVehicles = 0;
	int activeLaneCount = 0;
	int totalForwardBarracks = 0;
	bool vfFirstProtection = true;
	LaneBuildState lanes[4]; // indices 1..3 = FLANK_A..FLANK_C
};

enum class PerLaneAction
{
	None = 0,
	BuildLaneRefinery,
	BuildLaneBarracks,
	SaveForLaneBarracks
};

struct PerLaneBuildDecision
{
	PerLaneAction action = PerLaneAction::None;
	int lane = 0;
};

inline PerLaneBuildDecision DecidePerLaneBuildout(const PerLaneBuildInput& in)
{
	PerLaneBuildDecision out;
	if (in.activeLaneCount < 2)
		return out;

	const bool needRefOpening = in.inventory.count[Refinery] < 2;
	const bool needHomeBarracks = in.inventory.count[Barracks] < 1;
	const bool preRadar = in.inventory.count[Radar] < 1;
	const bool needHomeVf = in.vfFirstProtection && !preRadar && in.researchUnlocked &&
		in.inventory.count[VehicleFactory] < 1 && in.inventory.siteAvailable[VehicleFactory];
	const bool needHomeRepair = in.inventory.count[VehicleFactory] >= 1 &&
		in.inventory.count[Repair] < 1 && in.inventory.siteAvailable[Repair];
	const bool protectFirstVehicle = in.inventory.count[VehicleFactory] >= 1 && in.livingVehicles == 0;

	if (needHomeBarracks)
		return out;

	// Step 1 of coupled pair: secure the first outer refinery on any active lane that still
	// lacks one BEFORE Radar / secondary builds (protecting unlocked post-Radar VF).
	int bestRefLane = 0;
	float bestRefScore = -1.0f;
	for (int lane = 1; lane <= 3; ++lane)
	{
		const LaneBuildState& ls = in.lanes[lane];
		if (!ls.active || ls.hasOuterRefinery || !ls.hasReadyRefinerySite)
			continue;
		if (ls.bestRefineryScore > bestRefScore)
		{
			bestRefScore = ls.bestRefineryScore;
			bestRefLane = lane;
		}
	}
	if (bestRefLane > 0 && in.inventory.siteAvailable[Refinery] && in.resources >= kCost[Refinery])
	{
		const bool vfSafe = !needHomeVf || needRefOpening ||
			in.resources >= kCost[VehicleFactory] + kCost[Refinery];
		if (vfSafe)
		{
			out.action = PerLaneAction::BuildLaneRefinery;
			out.lane = bestRefLane;
			return out;
		}
	}

	// Step 2 of coupled pair: once Ref 1/2 are placed and an active lane has its outer refinery
	// plus a forward-barracks spot, build that lane's Forward Barracks BEFORE Radar (user 09.12.).
	// Once Radar is placed, protect unlocked VF, post-VF Repair Pad, and first-vehicle rollout.
	if (needRefOpening || !in.inventory.siteAvailable[Barracks])
		return out;

	const int maxForward = ForwardBarracksCapForLanes(in.activeLaneCount);
	if (in.totalForwardBarracks >= maxForward)
		return out;

	if (needHomeVf || needHomeRepair)
		return out;

	// After Radar is placed but before VF exists: allow a forward barracks only with surplus
	// budget (+200) so ongoing VF research / VF placement is not starved.
	const bool preVf = in.inventory.count[VehicleFactory] < 1;
	if (!preRadar && preVf && (in.totalForwardBarracks >= 1 || in.resources < kCost[Barracks] + 200.0f))
		return out;

	int bestBarLane = 0;
	bool bestHasEng = false;
	float bestRefDist = 1.0e9f;
	for (int lane = 1; lane <= 3; ++lane)
	{
		const LaneBuildState& ls = in.lanes[lane];
		if (!ls.active || !ls.hasOuterRefinery || ls.hasForwardBarracks || !ls.hasForwardBarracksSpot)
			continue;
		if (bestBarLane == 0 ||
			(ls.forwardBarracksSpotHasEngineer && !bestHasEng) ||
			(ls.forwardBarracksSpotHasEngineer == bestHasEng && ls.bestBarracksRefDist < bestRefDist))
		{
			bestBarLane = lane;
			bestHasEng = ls.forwardBarracksSpotHasEngineer;
			bestRefDist = ls.bestBarracksRefDist;
		}
	}
	if (bestBarLane <= 0)
	{
		// Before Radar, while a free engineer is actively walking out to the 35-55% zone
		// for our first lane Forward Barracks (bounded by 60 s laneWalkUntil), hold Radar
		// so the Forward Barracks lands first without deadlocking if no spot can be reached.
		if (preRadar && in.totalForwardBarracks == 0)
		{
			for (int lane = 1; lane <= 3; ++lane)
			{
				const LaneBuildState& ls = in.lanes[lane];
				if (ls.active && ls.hasOuterRefinery && !ls.hasForwardBarracks && ls.forwardBarracksWalkInProgress)
				{
					out.action = PerLaneAction::SaveForLaneBarracks;
					out.lane = lane;
					return out;
				}
			}
		}
		return out;
	}

	if (in.resources >= kCost[Barracks])
	{
		// Right after VF finishes with 0 living vehicles: do not spend the very first tank's 250 res.
		if (protectFirstVehicle && in.resources < kCost[Barracks] + kVehicleRolloutMinRes)
			return out;
		out.action = PerLaneAction::BuildLaneBarracks;
		out.lane = bestBarLane;
		return out;
	}

	// Save for the lane forward barracks both before Radar (refs + forward barracks -> radar)
	// and post-VF once Repair Pad + first vehicle are live, so Armory/Turrets/Radar cannot siphon it.
	if (preRadar || (!preVf && !needHomeRepair && !protectFirstVehicle))
	{
		out.action = PerLaneAction::SaveForLaneBarracks;
		out.lane = bestBarLane;
	}
	return out;
}

// A building still under construction (TODO 5.5): m_bFullyBuilt when it can be read, else health.
// A finished but damaged building is repair work and must not hold up the next placement (with one or
// two engineers one scratched refinery stopped every rebuild, MaxUnfinished below).
inline bool UnderConstruction(int health, int maxHealth, bool builtKnown, bool built)
{
	return builtKnown ? !built : health < maxHealth;
}

// Retry delay after a rejected build of one type: 5 s, doubling, at most 120 s.
inline float BackoffSeconds(int failures)
{
	float seconds = 5.0f;
	for (int i = 1; i < failures && seconds < 120.0f; ++i)
		seconds *= 2.0f;
	return seconds > 120.0f ? 120.0f : seconds;
}

// How many unfinished buildings the Commander may have at once: one per living Engineer,
// at least one, at most two (resources stay free for repairs and the next step).
inline int MaxUnfinished(int livingEngineers)
{
	return livingEngineers < 1 ? 1 : (livingEngineers > 2 ? 2 : livingEngineers);
}

// Vehicle factory exit lane: from the factory box edge (local +X) to kFactoryExitLaneLength
// from its centre, at least 600 past the edge. The driver's exit search runs up to 2200
// (bot_empires_vehicle.cpp), crossroads 20261126-105230: a pad 980 in front of the NF bay.
constexpr float kFactoryExitLaneLength = 2200.0f;
constexpr float kFactoryExitLaneHalfWidth = 200.0f; // half a 284 wide tank plus margin
constexpr float kPadLaneHalfWidth = 100.0f;

inline float FactoryExitLaneEnd(float boxMaxX)
{
	return boxMaxX + 600.0f > kFactoryExitLaneLength ? boxMaxX + 600.0f : kFactoryExitLaneLength;
}

// True if the segment a-b (sampled every 50) runs through the box mins/maxs (local, rotated by
// yawDeg around at) grown by laneHalfWidth.
inline bool LaneHitsBox(float atX, float atY, float yawDeg, float minX, float minY, float maxX, float maxY,
	float ax, float ay, float bx, float by, float laneHalfWidth)
{
	const float r = yawDeg * 3.14159265f / 180.0f;
	const float c = std::cos(r), sn = std::sin(r);
	const float len = std::sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
	int steps = int(len / 50.0f);
	if (steps < 1)
		steps = 1;
	for (int k = 0; k <= steps; ++k)
	{
		const float t = float(k) / float(steps);
		const float dx = ax + (bx - ax) * t - atX, dy = ay + (by - ay) * t - atY;
		const float lx = dx * c + dy * sn, ly = -dx * sn + dy * c;
		if (lx > minX - laneHalfWidth && lx < maxX + laneHalfWidth && ly > minY - laneHalfWidth && ly < maxY + laneHalfWidth)
			return true;
	}
	return false;
}

// A building footprint on the ground: local box mins/maxs, rotated by yawDeg around (x, y).
struct Box2D
{
	float x, y, yawDeg, minX, minY, maxX, maxY;
};

inline void BoxCorners(const Box2D& b, float out[4][2])
{
	const float r = b.yawDeg * 3.14159265f / 180.0f;
	const float c = std::cos(r), sn = std::sin(r);
	const float lx[4] = {b.minX, b.maxX, b.maxX, b.minX};
	const float ly[4] = {b.minY, b.minY, b.maxY, b.maxY};
	for (int k = 0; k < 4; ++k)
	{
		out[k][0] = b.x + lx[k] * c - ly[k] * sn;
		out[k][1] = b.y + lx[k] * sn + ly[k] * c;
	}
}

inline float PointSegmentDistance(float px, float py, float ax, float ay, float bx, float by)
{
	const float dx = bx - ax, dy = by - ay;
	const float len2 = dx * dx + dy * dy;
	float t = len2 > 0.0f ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0f;
	t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
	const float ex = ax + dx * t - px, ey = ay + dy * t - py;
	return std::sqrt(ex * ex + ey * ey);
}

// Shortest ground distance between two rotated footprints; 0 when they touch or overlap.
inline float BoxGap(const Box2D& a, const Box2D& b)
{
	float ca[4][2], cb[4][2];
	BoxCorners(a, ca);
	BoxCorners(b, cb);
	// Separating axis test on the four edge normals: no separating axis means overlap.
	bool separated = false;
	const float (*boxes[2])[2] = {ca, cb};
	for (int s = 0; s < 2 && !separated; ++s)
		for (int e = 0; e < 2 && !separated; ++e)
		{
			const float nx = boxes[s][e + 1][1] - boxes[s][e][1], ny = boxes[s][e][0] - boxes[s][e + 1][0];
			float minA = 1.0e30f, maxA = -1.0e30f, minB = 1.0e30f, maxB = -1.0e30f;
			for (int k = 0; k < 4; ++k)
			{
				const float pa = ca[k][0] * nx + ca[k][1] * ny, pb = cb[k][0] * nx + cb[k][1] * ny;
				minA = pa < minA ? pa : minA;
				maxA = pa > maxA ? pa : maxA;
				minB = pb < minB ? pb : minB;
				maxB = pb > maxB ? pb : maxB;
			}
			separated = maxA < minB || maxB < minA;
		}
	if (!separated)
		return 0.0f;
	// Separated convex shapes: the closest pair lies on a corner of one and an edge of the other.
	float best = 1.0e30f;
	for (int k = 0; k < 4; ++k)
		for (int e = 0; e < 4; ++e)
		{
			const int f = (e + 1) % 4;
			const float d1 = PointSegmentDistance(ca[k][0], ca[k][1], cb[e][0], cb[e][1], cb[f][0], cb[f][1]);
			const float d2 = PointSegmentDistance(cb[k][0], cb[k][1], ca[e][0], ca[e][1], ca[f][0], ca[f][1]);
			best = d1 < best ? d1 : best;
			best = d2 < best ? d2 : best;
		}
	return best;
}

// TODO 2: The game allows emp_build on a resource point whenever any friendly unit is within
// kNearVehicleRange (3800 HU), so a passing rifleman/scout triggered placement while the nearest
// engineer stood 7500-11600 HU away (80-100 s unbuilt). With waitEngineer enabled, a distant
// resource point (outside CV reach) waits for an on-foot own engineer within engineerReadyDist
// (1800 HU) unless no field engineers exist; until then it stays in escortSites so the commander
// sends an engineer first and drops the refinery once he arrives.
enum class RefinerySiteStatus { OutOfReach, BlockedByHull, NeedsEngineer, Ready };

constexpr float kRefineryEngineerReadyDist = 1800.0f;

inline RefinerySiteStatus ClassifyRefinerySite(bool waitEngineer, float cvDistance,
	float nearestFriendDist, float nearestEngineerDist, int livingEngineers,
	float nearRange = kNearVehicleRange, float hullClearance = 250.0f,
	float engineerReadyDist = kRefineryEngineerReadyDist,
	bool expectFieldEngineers = false)
{
	const bool inReach = cvDistance < nearRange || nearestFriendDist < nearRange;
	if (!inReach)
		return RefinerySiteStatus::OutOfReach;
	if (nearestFriendDist < hullClearance)
		return RefinerySiteStatus::BlockedByHull;
	if (waitEngineer && cvDistance >= nearRange && (livingEngineers > 0 || expectFieldEngineers) &&
		nearestEngineerDist > engineerReadyDist)
		return RefinerySiteStatus::NeedsEngineer;
	return RefinerySiteStatus::Ready;
}

// A bot engineer on foot only marks a distant (>= 3800 HU) refinery site Ready when it is genuinely
// free to accept the core build immediately; otherwise an on-site engineer busy welding a forward
// barracks (m_buildAssign.stage > 0), deploying/reviving, or holding a non-preemptible job (e.g.
// vehicle repair claim or move anchor) causes ClassifyRefinerySite to drop a refinery that
// BetterCandidateNear then assigns to an idle engineer > 3000 HU away (refinery_near_engineer).
inline bool IsEngineerReadyForDistantRefinery(bool isBotEngineer, bool isEngibot, bool inVehicleOrOwnsVehicle,
	bool hasHumanCommanderOrder, int buildAssignStage, bool deployBusy, bool reviveActive,
	bool ammoCrateActive, bool turretPlacing, bool canAcceptCoreBuild = true)
{
	return isBotEngineer && !isEngibot && !inVehicleOrOwnsVehicle && !hasHumanCommanderOrder &&
		buildAssignStage == 0 && !deployBusy && !reviveActive && !ammoCrateActive && !turretPlacing &&
		canAcceptCoreBuild;
}

// AP 4: Minimum gap between own CV hull and newly placed base structures/turrets so the
// commander never boxes its own CV in (Palmbay BE 20261207-125129: ML turret placed 256 HU
// directly ahead of CV nose + armory across the south exit -> 3x cv-drive no-path).
constexpr float kCvTurretGapMin = 280.0f;
constexpr float kCvBuildingGapMin = 320.0f;
constexpr float kCvExitLaneHalfLength = 650.0f;
constexpr float kCvExitLaneHalfWidth = 170.0f;

inline float RequiredCvBoxGap(const bool isTurret)
{
	return isTurret ? kCvTurretGapMin : kCvBuildingGapMin;
}

// TODO 22: Keep CV survival retreats local instead of sending the CV 14,000 HU to a forward
// repair pad and back (playtest 160813).
constexpr float kCvRetreatMaxPadDist = 3000.0f;
constexpr float kCvRetreatAntiPingPongSeconds = 60.0f;

inline bool CvRetreatPadEligible(float cvToPadDist, float threatToPadDist,
	float nearestThreatDist, float maxPadDist = kCvRetreatMaxPadDist)
{
	if (cvToPadDist < 500.0f || cvToPadDist > maxPadDist)
		return false;
	if (nearestThreatDist < 1.0e8f && threatToPadDist < nearestThreatDist + 200.0f)
		return false;
	return true;
}

inline float ScoreCvRetreatCandidate(float threatAfter, bool behindFriendlyDefense,
	bool hasRecentRetreat, float distToLastRetreatFrom, float moveDotPrevDir)
{
	float score = threatAfter;
	if (behindFriendlyDefense)
		score += 450.0f;
	if (hasRecentRetreat)
	{
		if (moveDotPrevDir < -0.35f)
			score -= 900.0f;
		if (distToLastRetreatFrom < 1200.0f)
			score -= 600.0f;
	}
	return score;
}

// TODO 20: Under known enemy vehicle attack in the base, hold comfort/forward builds and
// place an anti-tank ML turret near the threat instead (still allow rebuilding last barracks).
enum class UnderFireAction { Normal, BuildMlTurret, HoldFunds };

inline UnderFireAction DecideBuildUnderFire(bool baseUnderVehicleAttack, BuildType plannedType,
	bool isForwardExtra, int barracksCount, int mlTurretCount, bool mlSiteAvailable,
	bool hasMlNearThreat, float resources)
{
	if (!baseUnderVehicleAttack)
		return UnderFireAction::Normal;
	if (plannedType == Barracks && !isForwardExtra && barracksCount < 1)
		return UnderFireAction::Normal;
	if (plannedType == MlTurret)
		return UnderFireAction::Normal;
	if (!hasMlNearThreat && mlSiteAvailable && mlTurretCount < 4 && resources >= kCost[MlTurret])
		return UnderFireAction::BuildMlTurret;
	return UnderFireAction::HoldFunds;
}

// Match-live / pre-game countdown gate (CEmpParams::SetGamePhase, server_srv.so 0x644240):
// 0/1 = pregame (waiting for players), 2 = GAME_PHASE_VOTE (commander vote / wait phase),
// 3 = GAME_PHASE_TACTICS, 4 = GAME_PHASE_GAME, 5 = GAME_PHASE_INFANTRY_SUDDEN_DEATH,
// 6 = GAME_PHASE_CV_SUDDEN_DEATH, 7 = GAME_PHASE_END.
inline bool IsEmpiresMatchLiveState(bool paramsKnown, int gamePhase,
	bool voteEndKnown, float voteEndTime, float curTime)
{
	if (!paramsKnown)
		return true;
	if (gamePhase < 4 || gamePhase >= 7)
		return false;
	if (voteEndKnown && voteEndTime > 0.0f && curTime < voteEndTime)
		return false;
	return true;
}

inline bool IsEmpiresPreGameCountdownState(bool paramsKnown, int gamePhase,
	bool voteEndKnown, float voteEndTime, float curTime)
{
	if (!paramsKnown)
		return false;
	if (gamePhase >= 7)
		return false;
	if (gamePhase < 4)
		return true;
	return voteEndKnown && voteEndTime > 0.0f && curTime < voteEndTime;
}

// Rollout lag stagger (Wave 1): spread the very first route planning after round start
// across ~3.6 s by bot client index so 22-31 bots do not spike A* pathfinding in one frame.
constexpr float kRolloutStaggerWindowSeconds = 3.6f;
constexpr int kRolloutStaggerBuckets = 18; // 0.20 s spacing -> [0.0, 3.4] s

inline float RolloutStaggerDelay(int clientIndex)
{
	if (clientIndex <= 0)
		return 0.0f;
	const int bucket = (clientIndex - 1) % kRolloutStaggerBuckets;
	return (kRolloutStaggerWindowSeconds / static_cast<float>(kRolloutStaggerBuckets)) *
		static_cast<float>(bucket);
}

// TODO 40: Conservative effective build rate for non-engineer +use helpers (diminishing returns
// from stamina drain and crowding; never assumes ideal 2.0 HP/s * N).
inline float UseBuildEffectiveRate(int activeProgressingHelpers)
{
	if (activeProgressingHelpers <= 0)
		return 0.0f;
	const int extra = activeProgressingHelpers > 3 ? 2 : (activeProgressingHelpers - 1);
	return 1.6f + 0.8f * static_cast<float>(extra);
}

// TODO 40: Decide whether commander-econ may defer dispatching an Engineer because +use helpers
// are already finishing the building on site. Core spawn/production structures (Barracks / VF)
// always dispatch at least one real Engineer unless already >= 80 % built, and helpers only count
// when actually in reach and making recent HP progress.
inline bool ShouldDeferBuildForUseHelpers(bool isBarracksOrFactory, int assignedEngineers,
	int health, int maxHealth, int activeProgressingHelpers, float walkSeconds, float* outRemainingSeconds = nullptr)
{
	if (activeProgressingHelpers <= 0 || maxHealth <= 0 || health >= maxHealth)
		return false;
	if (isBarracksOrFactory && assignedEngineers <= 0 && health * 5 < maxHealth * 4)
		return false;
	const float rate = UseBuildEffectiveRate(activeProgressingHelpers);
	if (rate <= 0.0f)
		return false;
	const float remaining = static_cast<float>((std::max)(0, maxHealth - health)) / rate;
	if (outRemainingSeconds != nullptr)
		*outRemainingSeconds = remaining;
	return walkSeconds > remaining * 1.25f;
}

// TODO 41: Forward barracks corridor bypass scoring. A candidate spot that leaves < 380 HU
// clearance on BOTH sides perpendicular to the front corridor blocks Heavy Tanks (~284 HU)
// and is heavily penalized; spots tucked cleanly along one edge with >= 420 HU bypass on the
// open side receive a bonus.
constexpr float kForwardBarracksMinBypass = 380.0f;
constexpr float kForwardBarracksIdealBypass = 420.0f;

struct ForwardBarracksClearanceResult
{
	bool blocksCorridor = false;
	float bestSide = 0.0f;
	float minSide = 0.0f;
	float score = 0.0f;
};

inline ForwardBarracksClearanceResult ScoreForwardBarracksClearance(
	float clearLeft, float clearRight, float distToAnchor)
{
	ForwardBarracksClearanceResult res;
	const float l = clearLeft < 0.0f ? 0.0f : clearLeft;
	const float r = clearRight < 0.0f ? 0.0f : clearRight;
	res.bestSide = l > r ? l : r;
	res.minSide = l < r ? l : r;
	res.blocksCorridor = res.bestSide < kForwardBarracksMinBypass;
	if (!res.blocksCorridor)
	{
		const float edgeTuckBonus = (res.bestSide >= kForwardBarracksIdealBypass && res.minSide <= 220.0f) ? 220.0f : 0.0f;
		res.score = res.bestSide + edgeTuckBonus - distToAnchor * 0.12f;
	}
	else
	{
		res.score = -2000.0f + res.bestSide * 3.0f - distToAnchor * 0.10f;
	}
	return res;
}

// Remote factory site-drive CV staging spot safety & scoring.
// Prevents projecting the CV drive goal onto steep cliff lips or ocean edges
// (e.g. Palmbay NF CV driven to (10686, 5633, -2221) on a >45 deg drop above the sea).
struct SiteDriveGoalCandidate
{
	bool onMesh = false;
	bool reachable = false;
	bool inWater = false;
	bool areaNarrowForCv = false;
	float z = 0.0f;
	float siteZ = 0.0f;
	float groundNormalZ = 1.0f;
	float maxRingDrop = 0.0f;
	float minRingNormalZ = 1.0f;
	bool ringHasWater = false;
	float standoffDist = 0.0f;
	float dotTowardCv = 0.0f; // [-1, +1], +1 = straight toward CV
};

inline bool IsSiteDriveGoalSafe(const SiteDriveGoalCandidate& in)
{
	if (!in.onMesh || !in.reachable || in.inWater || in.areaNarrowForCv)
		return false;
	if (in.groundNormalZ < 0.90f) // steeper than ~25.8 deg
		return false;
	const float dz = in.z >= in.siteZ ? (in.z - in.siteZ) : (in.siteZ - in.z);
	if (dz > 120.0f)
		return false;
	if (in.ringHasWater || in.maxRingDrop > 96.0f || in.minRingNormalZ < 0.85f)
		return false;
	return true;
}

inline float ScoreSiteDriveGoalCandidate(const SiteDriveGoalCandidate& in)
{
	if (!IsSiteDriveGoalSafe(in))
		return -1.0e9f;
	// Prefer a wide, flat plateau spot ~1000-1600 HU from the factory site in the CV's direction
	// so the CV stays clear of the build footprint without parking on a cliff lip.
	const float idealDist = 1200.0f;
	const float distErr = in.standoffDist >= idealDist ?
		(in.standoffDist - idealDist) : (idealDist - in.standoffDist);
	return 1000.0f + in.dotTowardCv * 300.0f - distErr * 0.25f - in.maxRingDrop * 2.0f +
		(in.minRingNormalZ - 0.85f) * 400.0f;
}

// Etappe B1 (1/3): Honest NO_SPOT rejection diagnosis for commander placement.
// Ensures reason=no-clear-exit is emitted ONLY when at least one candidate actually
// reached the directed exit check and failed (exitSkipped > 0), preserving the true
// primary rejection reason (search-empty, factory-reserve, drive-lane, building-gap).
enum class NoSpotReason
{
	None = 0,
	SearchEmpty,
	NoClearExit,
	FactoryReserve,
	DriveLane,
	BuildingGap,
};

struct NoSpotRejectionInput
{
	bool directedBuilding = false;
	bool laneFree = false;
	bool haveFirst = false;
	bool haveExitValid = false;
	bool fallbackInReserve = false;
	bool fallbackBlocksLane = false;
	int reserveSkipped = 0;
	int gapSkipped = 0;
	int laneSkipped = 0;
	int exitSkipped = 0;
};

inline const char* NoSpotReasonName(NoSpotReason reason)
{
	switch (reason)
	{
	case NoSpotReason::SearchEmpty: return "search-empty";
	case NoSpotReason::NoClearExit: return "no-clear-exit";
	case NoSpotReason::FactoryReserve: return "factory-reserve";
	case NoSpotReason::DriveLane: return "drive-lane";
	case NoSpotReason::BuildingGap: return "building-gap";
	default: return "none";
	}
}

inline NoSpotReason ClassifyNoSpotRejection(const NoSpotRejectionInput& in)
{
	if (in.laneFree)
		return NoSpotReason::None;
	if (!in.haveFirst)
		return NoSpotReason::SearchEmpty;
	if (in.directedBuilding && !in.haveExitValid && in.exitSkipped > 0)
		return NoSpotReason::NoClearExit;
	if (in.fallbackInReserve)
		return NoSpotReason::FactoryReserve;
	if (in.fallbackBlocksLane)
		return NoSpotReason::DriveLane;
	if (in.directedBuilding && !in.haveExitValid)
	{
		if (in.laneSkipped > 0)
			return NoSpotReason::DriveLane;
		if (in.gapSkipped > 0)
			return NoSpotReason::BuildingGap;
		if (in.reserveSkipped > 0)
			return NoSpotReason::FactoryReserve;
	}
	return NoSpotReason::None;
}

// Commander Engineer self-build gate for optional base refinery MG turrets (TODO 52):
// - Never leave the CV when any other living field engineer exists on the team (a busy field
//   engineer may already be walking to build that exact turret).
// - Never leave the CV while own buildings are unfinished or Barracks is missing.
// - For a truly solo commander (0 field engineers): when vehicles are enabled, wait until
//   core base buildings exist (Radar, plus VehicleFactory if research is already unlocked);
//   when vehicles are disabled (e.g. infantry-only / dev_turret.sh), allow turret self-build
//   once research is unlocked or Radar stands.
inline bool CanCommanderSelfBuildRefineryTurret(bool selfBuildEnabled, bool turretsEnabled,
	int unfinishedOwnBuildings, int livingFieldEngineers, bool researchUnlocked,
	bool vehiclesEnabled, int barracksCount, int radarCount, int vehicleFactoryCount)
{
	if (!selfBuildEnabled || !turretsEnabled)
		return false;
	if (unfinishedOwnBuildings > 0)
		return false;
	if (livingFieldEngineers > 0)
		return false;
	if (barracksCount < 1)
		return false;
	if (!vehiclesEnabled)
		return researchUnlocked || radarCount >= 1;
	if (radarCount < 1)
		return false;
	if (researchUnlocked && vehicleFactoryCount < 1)
		return false;
	return true;
}

// TODO 53: Faster Forward-Barracks buildout — pure coordination helpers.
// 1. Auto-commander publishes a short per-team heartbeat while any active refined lane still
//    needs its coupled Forward Barracks, so field Engineers hold 84 s 3-part refinery walls until
//    the Forward Barracks is placed (dev_deploy.sh without auto-commander is unaffected).
struct ForwardBarracksPrioritySignal
{
	float untilTime[4] = {};
};

inline ForwardBarracksPrioritySignal& ForwardBarracksSignalState()
{
	static ForwardBarracksPrioritySignal s;
	return s;
}

inline void SetTeamNeedsForwardBarracks(int team, float untilTime)
{
	if (team >= 0 && team < 4)
		ForwardBarracksSignalState().untilTime[team] = untilTime;
}

inline bool TeamNeedsForwardBarracks(int team, float now)
{
	if (team < 0 || team >= 4)
		return false;
	const float until = ForwardBarracksSignalState().untilTime[team];
	if (until <= 0.0f || now < 0.0f || until - now > 30.0f)
		return false;
	return now < until;
}

inline bool ShouldHoldRefineryWallForForwardBarracks(bool teamNeedsForwardBarracks,
	bool isEngibot, bool isAntiVehicleWall)
{
	return teamNeedsForwardBarracks && !isEngibot && !isAntiVehicleWall;
}

// 2. Allow a second nearby free Engineer (<= 2200 HU) to co-build an unfinished Barracks below 80% HP.
constexpr float kBarracksCoBuilderMaxDist = 2200.0f;
inline bool ShouldAllowCoBuilderForBarracks(bool isBarracksUnderConstruction,
	int health, int maxHealth, float distToBuilding)
{
	if (!isBarracksUnderConstruction || maxHealth <= 0 || health * 5 >= maxHealth * 4)
		return false;
	return distToBuilding >= 0.0f && distToBuilding <= kBarracksCoBuilderMaxDist;
}

// 3. Squad infantry within 900 HU (no visible enemy) help +use-build an unfinished Barracks or VF
//    even when an Engineer is already welding it, cutting Forward-Barracks build time roughly in half.
constexpr float kUseBuildPriorityAssistRange = 900.0f;
inline bool ShouldUseBuildAssistDespiteEngineer(bool isBarracksOrFactory,
	int activeHelpers, int maxHelpers, float distToBuilding)
{
	if (!isBarracksOrFactory || activeHelpers >= maxHelpers)
		return false;
	return distToBuilding >= 0.0f && distToBuilding <= kUseBuildPriorityAssistRange;
}

// TODO 64: When rings 0-4 around the CV only found a severely squeezed repair-pad fallback
// (gapMargin < -100 HU, e.g. BE pad #291 on emp_coast wedged between cliff & radar at gap=-400),
// keep extending the search to rings 5+ around finished VF/Barracks before settling for a cramped spot.
constexpr float kRepairPadTightGapExtendThreshold = -100.0f;
inline bool ShouldExtendPadSearchPastTightGap(bool isRepairPad, bool haveLaneFree,
	bool haveFallback, bool haveGapFallback, float gapFallbackGap)
{
	if (!isRepairPad || haveLaneFree || haveFallback)
		return false;
	return haveGapFallback && gapFallbackGap < kRepairPadTightGapExtendThreshold;
}

// TODO 73 (Wave 2): Reliable lane-escort engineer rotation & target coalescing.
// Prevents repeatedly interrupting the same busy/reviving/fighting engineer (31x in emp_coast)
// and coalesces escort dispatches when an engineer is already near or heading to the same site.
constexpr float kLaneEscortInterruptCooldownBase = 25.0f;
constexpr float kLaneEscortInterruptCooldownMax = 90.0f;
constexpr float kLaneEscortSiteInterruptWindow = 120.0f;
constexpr int kLaneEscortSiteInterruptThreshold = 3;
constexpr float kLaneEscortSiteCooldownSeconds = 45.0f;
constexpr float kLaneEscortCoalesceEngineerDist = 2200.0f;
constexpr float kLaneEscortCoalesceGoalDist = 900.0f;

inline bool IsEngineerAvailableForEscort(bool deployBusy, bool reviveActive, bool healActive,
	bool ammoCrateActive, bool hurtCoverActive, bool skirmishActive, bool vehicleOwnsBot)
{
	return !deployBusy && !reviveActive && !healActive && !ammoCrateActive &&
		!hurtCoverActive && !skirmishActive && !vehicleOwnsBot;
}

inline bool ShouldCoalesceLaneEscort(float existingEngDistToSite, bool existingEngWalkingNearSite)
{
	if (existingEngWalkingNearSite)
		return true;
	return existingEngDistToSite >= 0.0f && existingEngDistToSite <= kLaneEscortCoalesceEngineerDist;
}

struct LaneEscortRotation
{
	struct EngineerSlot
	{
		int userId = -1;
		int resIndex = -1;
		int interrupts = 0;
		float cooldownUntil = 0.0f;
	};
	struct SiteSlot
	{
		int resIndex = -1;
		int interrupts = 0;
		float windowStart = 0.0f;
		float cooldownUntil = 0.0f;
	};

	static constexpr int kMaxEngineerSlots = 12;
	static constexpr int kMaxSiteSlots = 8;
	EngineerSlot engSlots[kMaxEngineerSlots];
	SiteSlot siteSlots[kMaxSiteSlots];

	void Reset()
	{
		for (EngineerSlot& s : engSlots)
			s = EngineerSlot();
		for (SiteSlot& s : siteSlots)
			s = SiteSlot();
	}

	static float ComputeEngineerCooldown(int consecutiveInterrupts)
	{
		float sec = kLaneEscortInterruptCooldownBase;
		if (consecutiveInterrupts == 2)
			sec = 45.0f;
		else if (consecutiveInterrupts == 3)
			sec = 75.0f;
		else if (consecutiveInterrupts >= 4)
			sec = kLaneEscortInterruptCooldownMax;
		return sec < kLaneEscortInterruptCooldownMax ? sec : kLaneEscortInterruptCooldownMax;
	}

	// Records that `engineerUserId` stopped walking toward `resIndex` before the site became Ready.
	// Returns true when `resIndex` hits the site-wide cooldown threshold so the commander rotates
	// to another reachable resource point on that lane instead of hammering a contested site.
	bool RecordInterrupt(int engineerUserId, int resIndex, float now)
	{
		if (engineerUserId <= 0 || resIndex < 0)
			return false;
		EngineerSlot* es = nullptr;
		for (EngineerSlot& s : engSlots)
			if (s.userId == engineerUserId && s.resIndex == resIndex)
			{
				es = &s;
				break;
			}
		if (es == nullptr)
		{
			for (EngineerSlot& s : engSlots)
				if (s.userId <= 0 || s.cooldownUntil <= now)
				{
					es = &s;
					break;
				}
		}
		if (es == nullptr)
		{
			es = &engSlots[0];
			for (EngineerSlot& s : engSlots)
				if (s.cooldownUntil < es->cooldownUntil)
					es = &s;
		}
		if (es->userId == engineerUserId && es->resIndex == resIndex &&
			now - es->cooldownUntil <= kLaneEscortSiteInterruptWindow)
		{
			if (es->interrupts < 16)
				++es->interrupts;
		}
		else
		{
			es->userId = engineerUserId;
			es->resIndex = resIndex;
			es->interrupts = 1;
		}
		es->cooldownUntil = now + ComputeEngineerCooldown(es->interrupts);

		SiteSlot* ss = nullptr;
		for (SiteSlot& s : siteSlots)
			if (s.resIndex == resIndex)
			{
				ss = &s;
				break;
			}
		if (ss == nullptr)
		{
			for (SiteSlot& s : siteSlots)
				if (s.resIndex < 0 || (s.cooldownUntil <= now && now - s.windowStart > kLaneEscortSiteInterruptWindow))
				{
					ss = &s;
					break;
				}
		}
		if (ss == nullptr)
		{
			ss = &siteSlots[0];
			for (SiteSlot& s : siteSlots)
				if (s.windowStart < ss->windowStart)
					ss = &s;
		}
		if (ss->resIndex != resIndex || now - ss->windowStart > kLaneEscortSiteInterruptWindow)
		{
			ss->resIndex = resIndex;
			ss->windowStart = now;
			ss->interrupts = 1;
			ss->cooldownUntil = 0.0f;
		}
		else
		{
			if (ss->interrupts < 16)
				++ss->interrupts;
		}
		if (ss->interrupts >= kLaneEscortSiteInterruptThreshold)
		{
			ss->cooldownUntil = now + kLaneEscortSiteCooldownSeconds;
			ss->interrupts = 0;
			ss->windowStart = now;
			return true;
		}
		return false;
	}

	bool IsEngineerOnCooldown(int engineerUserId, int resIndex, float now) const
	{
		if (engineerUserId <= 0 || resIndex < 0)
			return false;
		for (const EngineerSlot& s : engSlots)
		{
			if (s.userId == engineerUserId && s.resIndex == resIndex && s.cooldownUntil > now)
				return true;
		}
		return false;
	}

	bool IsSiteOnCooldown(int resIndex, float now) const
	{
		if (resIndex < 0)
			return false;
		for (const SiteSlot& s : siteSlots)
		{
			if (s.resIndex == resIndex && s.cooldownUntil > now)
				return true;
		}
		return false;
	}

	void ClearSite(int resIndex)
	{
		if (resIndex < 0)
			return;
		for (EngineerSlot& s : engSlots)
			if (s.resIndex == resIndex)
				s = EngineerSlot();
		for (SiteSlot& s : siteSlots)
			if (s.resIndex == resIndex)
				s = SiteSlot();
	}
};

// Blocker 1A (Palmbay 20261216-154547): Sticky commander seat re-entry & proximity guard.
// When the bot commander exits the CV to self-build a nearby radar/barracks and finishes right
// beside the CV (dist=406 HU), a lower-userid engineer 9,800 HU across the map must NOT steal
// the seat and leave the team commanderless / research-stalled for 80+ s while inflating idle_share.
constexpr float kStickyCommanderMaxDistHu = 2500.0f;
constexpr float kNearCommanderMaxDistHu = 1500.0f;
constexpr float kFarCommanderMinDistHu = 2500.0f;
constexpr float kNearCommanderAdvantageHu = 2000.0f;

struct CommanderSeatCandidateInfo
{
	int index = -1;
	int userId = 0;
	bool isEngineer = false;
	float distToCv = 0.0f;
};

inline int SelectCommanderSeatCandidate(
	const CommanderSeatCandidateInfo* candidates,
	int count,
	bool preferEngineer,
	int lastCommanderUserId,
	bool hasCvOrigin)
{
	if (candidates == nullptr || count <= 0)
		return -1;

	auto matchesPref = [preferEngineer](const CommanderSeatCandidateInfo& c) {
		return preferEngineer ? c.isEngineer : !c.isEngineer;
	};

	bool anyPref = false;
	for (int i = 0; i < count; ++i)
	{
		if (matchesPref(candidates[i]))
		{
			anyPref = true;
			break;
		}
	}

	// Pick default baseline matching legacy order: lowest userid for preferred engineer,
	// first slot for non-engineer fallback.
	int best = -1;
	for (int i = 0; i < count; ++i)
	{
		if (anyPref && !matchesPref(candidates[i]))
			continue;
		if (best < 0)
		{
			best = i;
			continue;
		}
		if (preferEngineer && anyPref)
		{
			if (candidates[i].userId < candidates[best].userId)
				best = i;
		}
	}
	if (best < 0)
		return -1;

	// 1. Sticky returning commander: keep the commander who just stepped out to self-build if
	// still eligible in the preferred pool and within kStickyCommanderMaxDistHu (or closer than baseline).
	if (lastCommanderUserId > 0)
	{
		for (int i = 0; i < count; ++i)
		{
			if (candidates[i].userId != lastCommanderUserId)
				continue;
			if (anyPref && !matchesPref(candidates[i]))
				break;
			if (!hasCvOrigin || candidates[i].distToCv <= kStickyCommanderMaxDistHu ||
				candidates[i].distToCv <= candidates[best].distToCv)
				return candidates[i].index;
			break;
		}
	}

	// 2. Proximity guard when CV origin is known: if baseline is far away (> 2500 HU) while an
	// eligible candidate in the same pool is right beside the CV (<= 1500 HU and >= 2000 HU closer),
	// take the nearby candidate instead of pulling someone across the map. At round start everyone
	// spawns together (<= 1500 HU), preserving deterministic lowest-userid tie-break.
	if (hasCvOrigin && candidates[best].distToCv > kFarCommanderMinDistHu)
	{
		int nearest = best;
		for (int i = 0; i < count; ++i)
		{
			if (anyPref && !matchesPref(candidates[i]))
				continue;
			if (candidates[i].distToCv <= kNearCommanderMaxDistHu &&
				candidates[best].distToCv - candidates[i].distToCv >= kNearCommanderAdvantageHu)
			{
				if (nearest == best || candidates[i].distToCv < candidates[nearest].distToCv ||
					(candidates[i].distToCv == candidates[nearest].distToCv &&
					 candidates[i].userId < candidates[nearest].userId))
					nearest = i;
			}
		}
		best = nearest;
	}

	return candidates[best].index;
}

// Blocker 1B (Palmbay 20261216-154547): When the CV drives to a remote factory clearing facing
// the site, its own AP 4 exit corridor can intersect all valid VehicleFactory spots even though
// no existing VF/RepairPad exit lane is blocked. Keep own-CV exit corridor strictly enforced for
// all non-VF buildings (turrets/armory/radar/barracks/pad) and preferred first for VF, but allow
// VF to fall back to a clear-exit spot that clears all existing building lanes instead of NO_SPOT.
inline bool AllowOwnCvLaneFallbackForFactory(int buildingType, bool blocksExistingBuildingLane,
	bool hasClearExit)
{
	return buildingType == VehicleFactory && !blocksExistingBuildingLane && hasClearExit;
}

// Blocker 1C (Palmbay 20261216-154547): Do not abandon the CV to self-build a barracks/turret/
// armory/pad when a Vehicle Factory is unlocked, affordable, not site-blocked, and we still have
// an open unfinished building slot — place the VF first (1 tick later), then exit to build.
inline bool ShouldDeferCommanderSelfBuildForPendingFactory(int targetBuildingType,
	bool factoryUnlocked, bool vehiclesEnabled, int factoryCount, int unfinishedCount,
	int maxUnfinished, float resources, float factoryCost, bool factorySiteBlocked)
{
	if (!factoryUnlocked || !vehiclesEnabled || factoryCount > 0 || factorySiteBlocked)
		return false;
	if (targetBuildingType == VehicleFactory || targetBuildingType == Refinery ||
		targetBuildingType == Radar)
		return false;
	return unfinishedCount < maxUnfinished && resources >= factoryCost;
}

// When the commander briefly defers self-building a nearby structure (< helperRange from CV)
// solely to place an unlocked VF first, do not dispatch a distant field engineer (> helperRange,
// e.g. 15,795 HU across Palmbay) who would lock the builder slot for 90+ s while walking.
inline bool ShouldSkipFarEngineerAssignWhenDeferringForVf(bool selfBuildDeferredForVf,
	float buildingDistFromCv, float nearestCandidateDist, float helperRange)
{
	return selfBuildDeferredForVf && buildingDistFromCv < helperRange &&
		nearestCandidateDist > helperRange;
}

// Blocker 1C: Only precede a remote Vehicle Factory with a Forward Barracks when the team has
// room for two unfinished buildings AND enough resources for BOTH Barracks + VF, so placing the
// barracks never drains VF funds and delays the factory by another full resource cycle.
inline bool ShouldSwapFactoryForForwardBarracks(int maxUnfinished, float resources,
	float barracksCost, float factoryCost, float nearestBarracksDist, float thresholdDist)
{
	return maxUnfinished >= 2 && nearestBarracksDist > thresholdDist &&
		resources >= barracksCost + factoryCost;
}

// Blocker 3B (Palmbay 20261216-154547): Repair pad fallback centers beyond CV build range
// (~4000 HU, e.g. north-plateau barracks 7200 HU from valley CV) always fail mask 0x8.
constexpr float kMaxPadFallbackCvRangeHu = 3800.0f;

inline bool ShouldIncludePadFallbackCenter(float distFromCv,
	float maxCvRange = kMaxPadFallbackCvRangeHu)
{
	return distFromCv <= maxCvRange;
}
}

#endif
