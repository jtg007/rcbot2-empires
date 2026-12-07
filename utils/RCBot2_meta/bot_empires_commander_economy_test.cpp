// Unit tests for the automatic Commander build policy (bot_empires_commander_economy.h).
#include "bot_empires_commander_economy.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

using namespace EmpiresCommanderEconomy;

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

Inventory AllSites()
{
	Inventory inventory;
	for (bool& site : inventory.siteAvailable)
		site = true;
	return inventory;
}
}

int main()
{
	BuildType type = Radar;

	Inventory inventory = AllSites();
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Refinery, "ECON-1 starts with a refinery");
	Require(NextBuild(inventory, 5000.0f, type, Repair) == Decision::Build && type == Repair, "ECON-FIRST forced type first");
	{
		Inventory forced = AllSites();
		forced.count[Repair] = 1;
		Require(NextBuild(forced, 5000.0f, type, Repair) == Decision::Build && type == Refinery, "ECON-FIRST normal order once built");
	}

	inventory.count[Refinery] = 1;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Refinery, "ECON-2 second refinery before barracks");

	inventory.count[Refinery] = 2;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Barracks, "ECON-3 barracks after two refineries");

	inventory.count[Barracks] = 1;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Radar, "ECON-4a radar (research building) before the factory");

	inventory.count[Radar] = 1;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == VehicleFactory, "ECON-4 factory next");

	inventory.count[VehicleFactory] = 1;
	Require(NextBuild(inventory, 400.0f, type) == Decision::Build && type == Repair, "ECON-5 repair pad right after the factory (M5)");
	{
		// TODO 25: start of a real-economy match, no engineer at a resource point yet (no refinery site).
		Inventory start;
		start.count[Barracks] = 1; // the map's start barracks
		for (int t = 0; t < TypeCount; ++t)
			start.siteAvailable[t] = true;
		start.siteAvailable[Refinery] = false;
		BuildType pick = Refinery;
		Require(NextBuild(start, 450.0f, pick, -1, true, false) == Decision::Build && pick == Radar,
			"RFRES-1 legacy: radar takes the start money while refineries have no site");
		Require(NextBuild(start, 450.0f, pick, -1, true, true) == Decision::NoSite,
			"RFRES-2 reserve: 450 - 2x100 < 400, the radar waits for the refineries");
		Require(NextBuild(start, 650.0f, pick, -1, true, true) == Decision::NoSite,
			"RFRES-3 opening rule: radar never spends ahead while refinery 1/2 still wait for a site");
		start.count[Refinery] = 1;
		Require(NextBuild(start, 650.0f, pick, -1, true, true) == Decision::NoSite,
			"RFRES-4 one refinery: radar still waits until refinery 2 is placed");
		start.count[Refinery] = 2;
		Require(NextBuild(start, 450.0f, pick, -1, true, true) == Decision::Build && pick == Radar,
			"RFRES-5 two refineries: radar proceeds once ref 1 and 2 are placed");
		start.count[Refinery] = 0;
		start.siteAvailable[Refinery] = true;
		Require(NextBuild(start, 450.0f, pick, -1, true, true) == Decision::Build && pick == Refinery,
			"RFRES-6 refinery site available: refinery first");
	}
	{
		// TODO 25 / Wave 1 lane barracks: own CV at (0,0), enemy CV at (10000,0).
		Require(std::fabs(AxisFraction(0, 0, 10000, 0, 4500, 3000) - 0.45f) < 0.001f, "LANEB-1 fraction ignores the lateral offset");
		Require(LaneBarracksSpotOk(AxisFraction(0, 0, 10000, 0, 4500, -2500)), "LANEB-2 45 % is a lane barracks spot");
		Require(LaneBarracksSpotOk(AxisFraction(0, 0, 10000, 0, 5000, 1000)), "LANEB-2b 50 % is a lane barracks spot");
		Require(kLaneBarracksTargetFraction >= 0.45f && kLaneBarracksTargetFraction <= 0.50f, "LANEB-2c target is 45-50 %");
		Require(!LaneBarracksSpotOk(AxisFraction(0, 0, 10000, 0, 6000, 0)), "LANEB-3 past the middle is refused");
		Require(!LaneBarracksSpotOk(AxisFraction(0, 0, 10000, 0, 1500, 0)), "LANEB-4 next to the base is no forward barracks");
		Require(AxisFraction(0, 0, 0, 0, 5, 5) == 0.0f, "LANEB-5 unknown enemy base: fraction 0");
	}

	Require(NextBuild(inventory, 50.0f, type) == Decision::Saving && type == Repair, "ECON-6 saves instead of skipping");

	inventory.count[Repair] = 1;
	Require(NextBuild(inventory, 400.0f, type) == Decision::Build && type == Armory, "ECON-5b armory after the pad");
	inventory.count[Repair] = 0;

	// Blocked refinery must not stall the rest of the order.
	inventory = AllSites();
	inventory.siteAvailable[Refinery] = false;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Barracks, "ECON-7 no refinery site skips to barracks");

	// Expensive step is saved for, a cheaper later step does not jump the queue.
	inventory = AllSites();
	inventory.count[Refinery] = 2;
	inventory.count[Barracks] = 1;
	inventory.count[Radar] = 1;
	Require(NextBuild(inventory, 200.0f, type) == Decision::Saving && type == VehicleFactory, "ECON-8 saves for the factory");
	inventory.siteAvailable[VehicleFactory] = false; // research not done yet
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Armory, "ECON-8b no pad before a factory is placed");
	inventory.siteAvailable[VehicleFactory] = true;

	// Save for the second refinery instead of an armory while an engineer walks to a site (Canyon 120448).
	inventory = AllSites();
	inventory.count[Refinery] = 1;
	inventory.count[Barracks] = 1;
	inventory.count[Radar] = 1;
	inventory.siteAvailable[Refinery] = false;
	inventory.siteAvailable[VehicleFactory] = false;
	Require(NextBuild(inventory, 5000.0f, type, -1, true) == Decision::NoSite, "ECON-8c no armory while refinery 2 waits for a site");
	Require(NextBuild(inventory, 5000.0f, type, -1, false) == Decision::Build && type == Armory, "ECON-8d legacy builds the armory");
	inventory.count[Radar] = 0;
	Require(NextBuild(inventory, 5000.0f, type, -1, true) == Decision::Build && type == Radar, "ECON-8e radar still goes ahead");
	inventory.count[Refinery] = 2;
	inventory.count[Radar] = 1;
	Require(NextBuild(inventory, 5000.0f, type, -1, true) == Decision::Build && type == Armory, "ECON-8f armory once two refineries stand");

	// Nothing available at all.
	inventory = Inventory();
	Require(NextBuild(inventory, 5000.0f, type) == Decision::NoSite, "ECON-9 no site anywhere");

	// Base defense turrets after repair pad (TODO 5.23).
	inventory = AllSites();
	inventory.count[Refinery] = 3;
	inventory.count[Barracks] = 1;
	inventory.count[Radar] = 1;
	inventory.count[VehicleFactory] = 1;
	inventory.count[Armory] = 1;
	inventory.count[Repair] = 1;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == MgTurret, "ECON-9a base MG turret after repair");
	inventory.count[MgTurret] = 1;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == MlTurret, "ECON-9b base ML turret after MG turret");

	// Everything built in core order: Done below surplus threshold, surplus spending at >= 1500.
	inventory = AllSites();
	inventory.count[Refinery] = 4;
	inventory.count[Barracks] = 1;
	inventory.count[Radar] = 1;
	inventory.count[VehicleFactory] = 1;
	inventory.count[Armory] = 1;
	inventory.count[Repair] = 1;
	inventory.count[MgTurret] = 2;
	inventory.count[MlTurret] = 2;
	Require(NextBuild(inventory, 1000.0f, type) == Decision::Done, "ECON-10 order complete below surplus");
	Require(NextBuild(inventory, 1600.0f, type) == Decision::Build && type == Refinery, "ECON-10a surplus takes 5th refinery");
	inventory.count[Refinery] = 6;
	Require(NextBuild(inventory, 1600.0f, type) == Decision::Build && type == MgTurret, "ECON-10b surplus adds extra MG turret");
	inventory.count[MgTurret] = 4;
	inventory.count[MlTurret] = 4;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Done, "ECON-10c surplus cap complete");

	inventory.count[Barracks] = 0;
	Require(NextBuild(inventory, 5000.0f, type) == Decision::Build && type == Barracks, "rebuild lost barracks");
	Require(RefineryScore(2, 3433) > RefineryScore(1, 3163), "emp_arid richer site wins");
	Require(RefineryScore(1, 3163) > RefineryScore(1, 3433), "equal yields prefer shorter travel");
	Require(RefineryScore(1, 1000) > RefineryScore(2, 16000), "long escort can outweigh income");
	Require(RefineryScore(1, 3000, false) > RefineryScore(1, 2500, true), "ECON-17 own-side point before a slightly nearer contested one");
	Require(RefineryScore(3, 3000, true) > RefineryScore(1, 3000, false), "ECON-18 a much richer contested point still wins");

	Require(BackoffSeconds(1) == 5.0f && BackoffSeconds(2) == 10.0f && BackoffSeconds(3) == 20.0f, "ECON-11 backoff doubles");
	Require(BackoffSeconds(30) == 120.0f, "ECON-12 backoff capped");
	Require(UnderConstruction(150, 300, true, false), "ECON-14 placed building without m_bFullyBuilt is under construction");
	Require(!UnderConstruction(90, 300, true, true), "ECON-15 damaged finished building does not count as unfinished");
	Require(UnderConstruction(90, 300, false, false) && !UnderConstruction(300, 300, false, false), "ECON-16 health fallback");
	Require(MaxUnfinished(0) == 1 && MaxUnfinished(1) == 1 && MaxUnfinished(2) == 2 && MaxUnfinished(5) == 2, "ECON-13 unfinished limit");

	// Research progression (TODO 5.1).
	{
		bool done[kResearchItemCount] = {};
		Require(NextResearch(done, false, 0.0f) == kResearchStructural, "RES-1 starts with Structural Engineering");
		done[kResearchStructural] = true;
		Require(NextResearch(done, false, 0.0f) == kResearchVehicleFactory, "RES-2 unlocks Vehicle Factory next");
		done[kResearchVehicleFactory] = true;
		Require(NextResearch(done, false, 700.0f) == 0, "RES-3 no factory placed: keeps the factory price and the item free");
		Require(NextResearch(done, false, 740.0f) == kResearchMechanical, "RES-3b no factory yet, pool covers factory + Mechanical (500 + 240)");
		Require(NextResearch(done, true, 0.0f) == kResearchMechanical, "RES-4 placed factory (also unfinished) is paid: Mechanical starts first");
		done[kResearchMechanical] = true;
		Require(NextResearch(done, true, 0.0f) == kResearchApcSpawn, "RES-4b APC spawn follows Mechanical (parent requirement)");
		done[kResearchApcSpawn] = true;
		Require(NextResearch(done, true, 0.0f) == kResearchUpgradedChassis, "RES-4c upgraded chassis follows APC spawn");
		done[kResearchUpgradedChassis] = true;
		Require(NextResearch(done, true, 0.0f) == kResearchMediumTank, "RES-4d medium tank before turret lvl 2");
		done[kResearchMediumTank] = true;
		Require(NextResearch(done, true, 0.0f) == kResearchMgTurret2, "RES-4e turret lvl 2 after medium tank");
		Require(ResearchTotalCost(kResearchUpgradedChassis) == 900.0f && ResearchTotalCost(kResearchHeavyTank) == 1800.0f,
			"RES-6 item prices from research_items.txt");
		for (const int item : kResearchOrder)
			done[item] = true;
		Require(NextResearch(done, true, 0.0f) == 0, "RES-5 returns 0 when tech path is complete");
	}

	// Factory exit lane (crossroads 20261126-105230: NF pad 980 in front of the bay).
	{
		Require(FactoryExitLaneEnd(920.0f) == 2200.0f && FactoryExitLaneEnd(1700.0f) == 2300.0f,
			"LANE-1 exit lane reaches 2200 from the centre, at least 600 past the box");
		// Factory at origin facing +X, NF box maxs.x 920: lane (920,0)-(2200,0).
		const float ax = 920.0f, bx = FactoryExitLaneEnd(920.0f);
		// Pad (+-495 x +-850) centred 980 ahead, rotated 90: in the lane.
		Require(LaneHitsBox(980.0f, 344.0f, 90.0f, -495.0f, -850.0f, 495.0f, 850.0f, ax, 0.0f, bx, 0.0f, kFactoryExitLaneHalfWidth),
			"LANE-2 pad 980 ahead of the bay (344 aside) blocks the exit lane");
		// The old 600 lane ended at 1520: a pad at 2200 ahead was allowed, now it is not.
		Require(LaneHitsBox(2200.0f, 0.0f, 0.0f, -495.0f, -850.0f, 495.0f, 850.0f, ax, 0.0f, bx, 0.0f, kFactoryExitLaneHalfWidth) &&
			!LaneHitsBox(2200.0f, 0.0f, 0.0f, -495.0f, -850.0f, 495.0f, 850.0f, ax, 0.0f, 1520.0f, 0.0f, kPadLaneHalfWidth),
			"LANE-3 pad 2200 ahead blocks the long lane, not the old one");
		// Beside the lane: a refinery box 600 to the side stays free.
		Require(!LaneHitsBox(1500.0f, 600.0f, 0.0f, -207.0f, -247.0f, 162.0f, 220.0f, ax, 0.0f, bx, 0.0f, kFactoryExitLaneHalfWidth),
			"LANE-4 refinery 600 beside the lane is free");
		// Tank-wide margin: a box edge 150 off the lane axis blocks (half width 200), 250 off does not.
		Require(LaneHitsBox(1500.0f, 400.0f, 0.0f, -250.0f, -250.0f, 250.0f, 250.0f, ax, 0.0f, bx, 0.0f, kFactoryExitLaneHalfWidth) &&
			!LaneHitsBox(1500.0f, 500.0f, 0.0f, -250.0f, -250.0f, 250.0f, 250.0f, ax, 0.0f, bx, 0.0f, kFactoryExitLaneHalfWidth),
			"LANE-5 lane half width 200");
	}
	{
		auto near = [](float a, float b) { return std::fabs(a - b) < 1.0f; };
		// Axis-aligned squares 100 apart.
		const Box2D a{0.0f, 0.0f, 0.0f, -100.0f, -100.0f, 100.0f, 100.0f};
		Require(near(BoxGap(a, Box2D{300.0f, 0.0f, 0.0f, -100.0f, -100.0f, 100.0f, 100.0f}), 100.0f), "GAP-1 squares 100 apart");
		// Rotation counts: the same square turned 45 deg reaches 141 toward a (corner at 400-141).
		Require(near(BoxGap(a, Box2D{400.0f, 0.0f, 45.0f, -100.0f, -100.0f, 100.0f, 100.0f}), 158.6f),
			"GAP-2 turned square: corner 158.6 away");
		Require(near(BoxGap(a, Box2D{400.0f, 0.0f, 0.0f, -100.0f, -100.0f, 100.0f, 100.0f}), 200.0f),
			"GAP-3 unturned square 200 away");
		// Overlap and touch are 0.
		Require(BoxGap(a, Box2D{150.0f, 0.0f, 30.0f, -100.0f, -100.0f, 100.0f, 100.0f}) == 0.0f, "GAP-4 overlap is 0");
		// Asymmetric box (factory -414..920): turning it 180 deg moves its long end away.
		const Box2D vf0{1500.0f, 0.0f, 180.0f, -414.0f, -828.0f, 920.0f, 828.0f};
		const Box2D vf180{1500.0f, 0.0f, 0.0f, -414.0f, -828.0f, 920.0f, 828.0f};
		Require(near(BoxGap(a, vf0), 480.0f) && near(BoxGap(a, vf180), 986.0f), "GAP-5 asymmetric box uses its yaw");
	}

	// TODO 2: Refinery site waits for an own engineer within 1800 HU instead of dropping on a passing rifleman.
	{
		Require(ClassifyRefinerySite(true, 1500.0f, 9000.0f, 9000.0f, 2) == RefinerySiteStatus::Ready,
			"REF-1 base refinery inside CV reach is ready immediately");
		Require(ClassifyRefinerySite(true, 8000.0f, 6000.0f, 6000.0f, 2) == RefinerySiteStatus::OutOfReach,
			"REF-2 nobody within 3800 HU is out of reach");
		Require(ClassifyRefinerySite(true, 8000.0f, 150.0f, 150.0f, 2) == RefinerySiteStatus::BlockedByHull,
			"REF-3 player inside 250 HU hull clearance blocks placement");
		Require(ClassifyRefinerySite(true, 8000.0f, 600.0f, 7500.0f, 2) == RefinerySiteStatus::NeedsEngineer,
			"REF-4 passing rifleman at 600 HU without nearby engineer stays NeedsEngineer");
		Require(ClassifyRefinerySite(false, 8000.0f, 600.0f, 7500.0f, 2) == RefinerySiteStatus::Ready,
			"REF-5 legacy mode drops refinery on passing rifleman");
		Require(ClassifyRefinerySite(true, 8000.0f, 600.0f, 1200.0f, 2) == RefinerySiteStatus::Ready,
			"REF-6 escorted engineer arriving within 1800 HU makes site ready");
		Require(ClassifyRefinerySite(true, 8000.0f, 600.0f, 9999.0f, 0) == RefinerySiteStatus::Ready,
			"REF-7 zero field engineers falls back to Ready");
	}

	// TODO 22: Local CV retreat pad cap & anti-ping-pong scoring.
	{
		Require(!CvRetreatPadEligible(14000.0f, 15000.0f, 1500.0f), "CVRET-1 rejects 14,000 HU forward pad");
		Require(!CvRetreatPadEligible(300.0f, 2500.0f, 1500.0f), "CVRET-2 rejects pad already under CV (< 500 HU)");
		Require(!CvRetreatPadEligible(1500.0f, 1600.0f, 1500.0f), "CVRET-3 rejects pad barely farther from threat");
		Require(CvRetreatPadEligible(1500.0f, 2400.0f, 1500.0f), "CVRET-4 accepts local pad clearly safer than current spot");
		const float sDef = ScoreCvRetreatCandidate(2200.0f, true, false, 9000.0f, 0.0f);
		const float sOpen = ScoreCvRetreatCandidate(2200.0f, false, false, 9000.0f, 0.0f);
		Require(sDef > sOpen, "CVRET-5 sheltering behind friendly defense scores higher");
		const float sForward = ScoreCvRetreatCandidate(2200.0f, false, true, 3000.0f, 0.8f);
		const float sPingPong = ScoreCvRetreatCandidate(2400.0f, false, true, 500.0f, -0.9f);
		Require(sForward > sPingPong, "CVRET-6 reversing back toward last retreat origin is heavily penalized");
	}

	// TODO 20: Commander does not build comfort/forward buildings under vehicle attack in base.
	{
		Require(DecideBuildUnderFire(false, Armory, false, 1, 0, true, false, 500.0f) == UnderFireAction::Normal,
			"UF-1 normal build when base is safe");
		Require(DecideBuildUnderFire(true, Armory, false, 1, 0, true, false, 500.0f) == UnderFireAction::BuildMlTurret,
			"UF-2 replaces armory under vehicle attack with emergency ML turret");
		Require(DecideBuildUnderFire(true, Armory, false, 1, 1, true, true, 500.0f) == UnderFireAction::HoldFunds,
			"UF-3 holds funds when an ML turret already covers the threat");
		Require(DecideBuildUnderFire(true, Barracks, false, 0, 0, true, false, 500.0f) == UnderFireAction::Normal,
			"UF-4 still allows rebuilding the last barracks under fire");
		Require(DecideBuildUnderFire(true, Barracks, true, 1, 0, true, false, 500.0f) == UnderFireAction::BuildMlTurret,
			"UF-5 blocks forward second barracks under base attack");
		Require(DecideBuildUnderFire(true, Repair, false, 1, 4, true, false, 500.0f) == UnderFireAction::HoldFunds,
			"UF-6 holds funds when ML turret cap (4) reached");
	}

	// Wave 1: Pre-game / countdown gate.
	{
		Require(IsEmpiresMatchLiveState(false, 0, false, -1.0f, 10.0f), "PREG-1 missing params defaults live");
		Require(!IsEmpiresMatchLiveState(true, 0, false, -1.0f, 10.0f), "PREG-2 phase 0 pregame blocks");
		Require(!IsEmpiresMatchLiveState(true, 2, true, 65.0f, 30.0f), "PREG-3 vote phase countdown blocks");
		Require(IsEmpiresPreGameCountdownState(true, 2, true, 65.0f, 30.0f), "PREG-4 vote phase reports countdown");
		Require(!IsEmpiresMatchLiveState(true, 4, true, 65.0f, 60.0f), "PREG-5 active vote timer blocks");
		Require(IsEmpiresMatchLiveState(true, 4, true, -1.0f, 65.0f), "PREG-6 phase 4 game live");
		Require(!IsEmpiresPreGameCountdownState(true, 4, true, -1.0f, 65.0f), "PREG-7 phase 4 not pregame");
		Require(!IsEmpiresMatchLiveState(true, 7, false, -1.0f, 500.0f), "PREG-8 phase 7 end blocks");
		Require(!IsEmpiresPreGameCountdownState(true, 7, false, -1.0f, 500.0f), "PREG-9 phase 7 is not pregame");
	}

	// Wave 1: Rollout lag stagger across 22-31 bots over 3-4 seconds.
	{
		Require(RolloutStaggerDelay(1) == 0.0f, "STAG-1 first bot starts immediately");
		Require(RolloutStaggerDelay(2) > 0.0f && RolloutStaggerDelay(2) < 0.5f, "STAG-2 second bot small delay");
		float maxDelay = 0.0f;
		int distinct = 0;
		for (int i = 1; i <= 31; ++i)
		{
			const float d = RolloutStaggerDelay(i);
			if (d > maxDelay) maxDelay = d;
			if (i <= kRolloutStaggerBuckets) ++distinct;
		}
		Require(maxDelay >= 3.0f && maxDelay <= 4.0f, "STAG-3 spread stays within 3-4 s window");
		Require(distinct >= 12, "STAG-4 spreads 22-31 bots across many buckets");
	}

	// Wave 6-9: Research doctrines (Legacy, Bio+Chem, Elec+Rail, Phys+Plasma).
	{
		Require(ResolveResearchDoctrine(0, 123) == 0, "DOC-1 explicit legacy 0");
		Require(ResolveResearchDoctrine(2, 123) == 2, "DOC-2 explicit elec-rail 2");
		const int rnd = ResolveResearchDoctrine(-1, 777);
		Require(rnd >= 1 && rnd <= 3, "DOC-3 random doctrine picks 1..3");
		Require(std::strcmp(ResearchDoctrineName(1), "bio-chem") == 0, "DOC-4 name 1");
		Require(std::strcmp(ResearchDoctrineName(2), "elec-rail") == 0, "DOC-5 name 2");
		Require(std::strcmp(ResearchDoctrineName(3), "phys-plasma") == 0, "DOC-6 name 3");
		bool baseDone[kResearchItemCount] = {};
		baseDone[kResearchStructural] = true;
		baseDone[kResearchVehicleFactory] = true;
		const int firstBio = NextResearch(baseDone, true, 1000.0f, 1);
		const int firstElec = NextResearch(baseDone, true, 1000.0f, 2);
		const int firstPhys = NextResearch(baseDone, true, 1000.0f, 3);
		Require(firstBio == kResearchMechanical, "DOC-7 bio starts with Mech");
		Require(firstElec == kResearchMechanical, "DOC-8 elec starts with Mech");
		Require(firstPhys == kResearchMechanical, "DOC-9 phys starts with Mech");
		Require(ResearchTotalCost(kResearchBioDieselEngine) > 0.0f, "DOC-10 bio diesel has cost");
		Require(ResearchTotalCost(kResearchRailgun) > 0.0f, "DOC-11 railgun has cost");
		Require(ResearchTotalCost(kResearchPlasmaCannon) > 0.0f, "DOC-12 plasma cannon has cost");
	}
	// TODO 40: ShouldDeferBuildForUseHelpers never starves Barracks/VF of its first Engineer
	// below 80% HP and requires real active progress + conservative rate.
	{
		float rem = 0.0f;
		Require(!ShouldDeferBuildForUseHelpers(true, 0, 50, 250, 3, 60.0f, &rem),
			"TODO40-1 barracks with 0 engineers at 50/250 never defers even with 3 use-build helpers");
		Require(!ShouldDeferBuildForUseHelpers(true, 0, 180, 250, 3, 60.0f, &rem),
			"TODO40-2 barracks with 0 engineers at 72% never defers");
		Require(ShouldDeferBuildForUseHelpers(true, 0, 220, 250, 2, 60.0f, &rem),
			"TODO40-3 barracks at 88% with 2 active helpers defers a 60s engineer walk");
		Require(!ShouldDeferBuildForUseHelpers(false, 0, 100, 150, 0, 90.0f, &rem),
			"TODO40-4 zero active progressing helpers never defers");
		Require(!ShouldDeferBuildForUseHelpers(false, 0, 50, 150, 1, 50.0f, &rem),
			"TODO40-5 refinery 100 HP left with 1 helper (~62.5s) does not defer 50s walk");
		Require(ShouldDeferBuildForUseHelpers(false, 0, 120, 150, 2, 30.0f, &rem),
			"TODO40-6 refinery nearly done (30 HP left, ~12.5s) defers 30s engineer walk");
	}
	// TODO 41: Forward barracks corridor bypass scoring penalizes spots blocking narrow corridors.
	{
		const ForwardBarracksClearanceResult blocked = ScoreForwardBarracksClearance(220.0f, 240.0f, 100.0f);
		const ForwardBarracksClearanceResult openMid = ScoreForwardBarracksClearance(460.0f, 460.0f, 300.0f);
		const ForwardBarracksClearanceResult tuckedEdge = ScoreForwardBarracksClearance(120.0f, 480.0f, 350.0f);
		Require(blocked.blocksCorridor, "TODO41-1 <380 on both sides blocks vehicle corridor");
		Require(!openMid.blocksCorridor && !tuckedEdge.blocksCorridor, "TODO41-2 >=380 bypass passes");
		Require(openMid.score > blocked.score + 1000.0f, "TODO41-3 passable spot beats chokepoint blocker");
		Require(tuckedEdge.score > openMid.score, "TODO41-4 edge-tucked spot with >=420 bypass beats mid-road spot");
	}
	// Palmbay CV cliff protection: site-drive goal rejects cliff lips, steep ground, water, and narrow areas.
	{
		SiteDriveGoalCandidate flatPlateau;
		flatPlateau.onMesh = true;
		flatPlateau.reachable = true;
		flatPlateau.z = -2050.0f;
		flatPlateau.siteZ = -2063.0f;
		flatPlateau.groundNormalZ = 0.99f;
		flatPlateau.maxRingDrop = 20.0f;
		flatPlateau.minRingNormalZ = 0.96f;
		flatPlateau.standoffDist = 1200.0f;
		flatPlateau.dotTowardCv = 0.7f;
		Require(IsSiteDriveGoalSafe(flatPlateau) && ScoreSiteDriveGoalCandidate(flatPlateau) > 0.0f,
			"SITEDRIVE-1 flat plateau spot accepted");

		SiteDriveGoalCandidate cliffLip = flatPlateau;
		cliffLip.z = -2221.0f; // Palmbay NF CV (10686, 5633, -2221): 158 HU below siteZ
		Require(!IsSiteDriveGoalSafe(cliffLip), "SITEDRIVE-2 >120 HU drop below siteZ rejected");

		SiteDriveGoalCandidate ringDrop = flatPlateau;
		ringDrop.maxRingDrop = 140.0f;
		Require(!IsSiteDriveGoalSafe(ringDrop), "SITEDRIVE-3 cliff drop inside 320-HU ring rejected");

		SiteDriveGoalCandidate ringWater = flatPlateau;
		ringWater.ringHasWater = true;
		Require(!IsSiteDriveGoalSafe(ringWater), "SITEDRIVE-4 water inside 320-HU ring rejected");

		SiteDriveGoalCandidate steepSlope = flatPlateau;
		steepSlope.groundNormalZ = 0.82f;
		Require(!IsSiteDriveGoalSafe(steepSlope), "SITEDRIVE-5 steep ground rejected");

		SiteDriveGoalCandidate narrowCv = flatPlateau;
		narrowCv.areaNarrowForCv = true;
		Require(!IsSiteDriveGoalSafe(narrowCv), "SITEDRIVE-6 CV-narrow area rejected");

		SiteDriveGoalCandidate awaySpot = flatPlateau;
		awaySpot.dotTowardCv = -0.7f;
		Require(ScoreSiteDriveGoalCandidate(flatPlateau) > ScoreSiteDriveGoalCandidate(awaySpot),
			"SITEDRIVE-7 safe spot aligned toward CV beats opposite-side spot");

		// AP 4: Refinery waitEngineer holds even while team field engineers are dead/spawning.
		Require(ClassifyRefinerySite(true, 7366.0f, 1200.0f, 1.0e9f, 0, kNearVehicleRange, 250.0f,
			kRefineryEngineerReadyDist, true) == RefinerySiteStatus::NeedsEngineer,
			"REF-8 distant resource point waits when field engineers exist/expected even if 0 alive right now");
		Require(ClassifyRefinerySite(true, 7366.0f, 1200.0f, 1.0e9f, 0, kNearVehicleRange, 250.0f,
			kRefineryEngineerReadyDist, false) == RefinerySiteStatus::Ready,
			"REF-9 no-engineer roster still allows placement when expectFieldEngineers is false");
		Require(ClassifyRefinerySite(true, 2000.0f, 1200.0f, 1.0e9f, 0, kNearVehicleRange, 250.0f,
			kRefineryEngineerReadyDist, true) == RefinerySiteStatus::Ready,
			"REF-10 resource point inside CV reach stays Ready regardless of expectFieldEngineers");

		// AP 4: CV clearance gap protects both turrets and buildings from boxing in the CV.
		Require(RequiredCvBoxGap(true) >= 250.0f && RequiredCvBoxGap(false) >= 300.0f,
			"CVGAP-1 turret and building CV clearance gaps keep CV drive-out lane open");
	}

	std::cout << "PASS commander economy policy\n";
	return 0;
}
