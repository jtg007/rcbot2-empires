// Unit tests for the automatic Commander build policy (bot_empires_commander_economy.h)
// and shared directed building exit contract (bot_empires_building_exit.h).
#include "bot_empires_commander_economy.h"
#include "bot_empires_building_exit.h"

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
		// ShouldReserveForOpeningRefinery (emp_crossroads 20261209-145403 NF 226 s deadlock):
		// hold Radar only when a refinery site is ready OR at least one field engineer exists to escort.
		Require(ShouldReserveForOpeningRefinery(true, 60.0f, false, true, 1),
			"RFRES-7 field engineer present with escort site: hold opening funds for Ref 1/2");
		Require(!ShouldReserveForOpeningRefinery(true, 60.0f, false, true, 0),
			"RFRES-8 zero field engineers and no ready ref site: do not deadlock Radar/Research");
		Require(ShouldReserveForOpeningRefinery(true, 60.0f, true, false, 0),
			"RFRES-9 ready refinery site still builds Refinery before Radar even with 0 field engineers");
		Require(!ShouldReserveForOpeningRefinery(true, 305.0f, true, true, 2),
			"RFRES-10 opening reserve expires after 300 s");
		Require(!ShouldReserveForOpeningRefinery(false, 60.0f, true, true, 2),
			"RFRES-11 cvar disabled turns off opening reserve");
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

	// Etappe A2 (Teil-Commit 1): Shared Building Exit Contract & Map-Independent FrontYaw.
	{
		using namespace EmpiresBuildingExit;

		struct SynthBox
		{
			float minX, minY, minZ;
			float maxX, maxY, maxZ;
			bool isWorld;
			bool isClientPlayer;
			const char* className;
			bool isSolid;
			bool isTriggerOrNotSolid;
			bool isBuiltMapObj;
		};

		auto sweepAgainstBoxes = [](float x0, float y0, float z0, float x1, float y1, float z1,
			float boxHalf, float hullBotZ, float hullTopZ, bool forVehicle,
			const SynthBox* boxes, std::size_t count) -> HullSweepResult
		{
			HullSweepResult best;
			for (std::size_t bi = 0; bi < count; ++bi)
			{
				const SynthBox& b = boxes[bi];
				if (!ShouldHitExitObstacle(b.isWorld, b.isClientPlayer, b.className,
					b.isSolid, b.isTriggerOrNotSolid, forVehicle, b.isBuiltMapObj))
					continue;
				// Slab intersection of point ray (x0,y0,z0)->(x1,y1,z1) against Minkowski-expanded box.
				const float lo[3] = { b.minX - boxHalf, b.minY - boxHalf, b.minZ - hullTopZ };
				const float hi[3] = { b.maxX + boxHalf, b.maxY + boxHalf, b.maxZ - hullBotZ };
				const float p0[3] = { x0, y0, z0 };
				const float dp[3] = { x1 - x0, y1 - y0, z1 - z0 };
				if (p0[0] >= lo[0] && p0[0] <= hi[0] && p0[1] >= lo[1] && p0[1] <= hi[1] &&
					p0[2] >= lo[2] && p0[2] <= hi[2])
				{
					best.startSolid = true;
					best.fraction = 0.0f;
					best.blockerClass = b.className;
					return best;
				}
				float tMin = 0.0f, tMax = 1.0f;
				bool hit = true;
				for (int axis = 0; axis < 3; ++axis)
				{
					if (std::fabs(dp[axis]) < 1e-5f)
					{
						if (p0[axis] < lo[axis] || p0[axis] > hi[axis])
						{
							hit = false;
							break;
						}
						continue;
					}
					float t0 = (lo[axis] - p0[axis]) / dp[axis];
					float t1 = (hi[axis] - p0[axis]) / dp[axis];
					if (t0 > t1) std::swap(t0, t1);
					tMin = (std::max)(tMin, t0);
					tMax = (std::min)(tMax, t1);
					if (tMin > tMax)
					{
						hit = false;
						break;
					}
				}
				if (hit && tMin < best.fraction)
				{
					best.fraction = tMin;
					best.blockerClass = b.className;
				}
			}
			return best;
		};

		auto flatGround = [](float /*px*/, float /*py*/, float refZ, float /*waterH*/) -> GroundSampleResult
		{
			GroundSampleResult gp;
			gp.hit = true;
			gp.groundZ = refZ;
			gp.normalZ = 1.0f;
			return gp;
		};

		// 1. Crossroads BE-VF #584 regression:
		//    pos=(3062.5, 12318.8, -226.4), yaw=0 faces prop_static rock at x=3907..4043 (~845..981 HU ahead).
		{
			const BuildingExitSpec beVf = SpecForDirectedBuilding(VehicleFactory, 3);
			Require(beVf.valid && beVf.forVehicle && beVf.exitCount == 1 && beVf.exits[0].runoutDist >= 1200.0f,
				"EXIT-VF-SPEC BE VF spec covers ramp + vehicle clearance");
			const BuildingExitSpec nfVf = SpecForDirectedBuilding(VehicleFactory, 2);
			Require(nfVf.valid && nfVf.forVehicle && nfVf.exits[0].runoutDist >= 1050.0f,
				"EXIT-VF-SPEC NF VF spec covers ramp + vehicle clearance");

			const SynthBox rock[] = {
				{ 3907.0f, 12220.0f, -230.0f, 4043.0f, 12420.0f, -110.0f, true, false, "prop_static", true, false, true }
			};
			auto sweepRock = [&](float x0, float y0, float z0, float x1, float y1, float z1,
				float boxHalf, float hb, float ht) {
				return sweepAgainstBoxes(x0, y0, z0, x1, y1, z1, boxHalf, hb, ht, true, rock, 1);
			};

			const ExitDirectionEval yaw0 = EvaluateExitDirection(
				beVf, beVf.exits[0], 3062.5f, 12318.8f, -226.4f, 0.0f, flatGround, sweepRock);
			Require(!yaw0.clear && yaw0.reason == ExitRejectReason::ObstacleBlocked &&
				yaw0.clearDistance < 900.0f && yaw0.blockerClass != nullptr &&
				std::strcmp(yaw0.blockerClass, "prop_static") == 0,
				"EXIT-CR-1 Crossroads prop_static rock at 845..981 HU rejects yaw=0");

			const ExitYawSelection sel = SelectBestExitYaw(
				beVf, 3062.5f, 12318.8f, -226.4f, 0.0f, flatGround, sweepRock);
			Require(sel.hasClearYaw && std::fabs(sel.chosenYawDeg) > 1.0f,
				"EXIT-CR-2 blocked yaw=0 rotates automatically to a clear yaw");

			// All 8 yaws blocked by rocks -> site MUST be rejected (no silent no-clear-lane).
			auto allRocksSweep = [](float, float, float, float, float, float, float, float, float) {
				HullSweepResult r;
				r.fraction = 0.4f;
				r.blockerClass = "prop_static";
				return r;
			};
			const ExitYawSelection allBlocked = SelectBestExitYaw(
				beVf, 3062.5f, 12318.8f, -226.4f, 0.0f, flatGround, allRocksSweep);
			Require(!allBlocked.hasClearYaw && allBlocked.rejectReason == ExitRejectReason::ObstacleBlocked,
				"EXIT-CR-3 all yaws blocked rejects candidate site instead of silent no-clear-lane");

			// Void / abyss drop in every direction -> site MUST be rejected.
			auto abyssGround = [](float px, float py, float refZ, float) -> GroundSampleResult {
				GroundSampleResult gp;
				const float dx = px - 3062.5f, dy = py - 12318.8f;
				if (dx * dx + dy * dy > 500.0f * 500.0f)
				{
					gp.hit = false;
					return gp;
				}
				gp.hit = true;
				gp.groundZ = refZ;
				gp.normalZ = 1.0f;
				return gp;
			};
			auto clearSweep = [](float, float, float, float, float, float, float, float, float) {
				return HullSweepResult{};
			};
			const ExitYawSelection allVoid = SelectBestExitYaw(
				beVf, 3062.5f, 12318.8f, -226.4f, 0.0f, abyssGround, clearSweep);
			Require(!allVoid.hasClearYaw && allVoid.rejectReason == ExitRejectReason::NoGroundOrVoid,
				"EXIT-CR-4 abyss/void in all exit directions rejects candidate site");

			// Water in every direction -> site MUST be rejected.
			auto waterGround = [](float px, float py, float refZ, float) -> GroundSampleResult {
				GroundSampleResult gp;
				gp.hit = true;
				gp.groundZ = refZ;
				gp.normalZ = 1.0f;
				const float dx = px - 3062.5f, dy = py - 12318.8f;
				gp.inWater = (dx * dx + dy * dy > 500.0f * 500.0f);
				return gp;
			};
			const ExitYawSelection allWater = SelectBestExitYaw(
				beVf, 3062.5f, 12318.8f, -226.4f, 0.0f, waterGround, clearSweep);
			Require(!allWater.hasClearYaw && allWater.rejectReason == ExitRejectReason::WaterBlocked,
				"EXIT-CR-5 water in all exit directions rejects candidate site");
		}

		// 2. Passing infantry soldier & small debris do NOT reject a good build site; solid obstacles DO.
		{
			const BuildingExitSpec nfVf = SpecForDirectedBuilding(VehicleFactory, 2);
			const SynthBox transientItems[] = {
				// Infantry bot walking directly across the VF exit lane at +550 HU
				{ 534.0f, -16.0f, 0.0f, 566.0f, 16.0f, 72.0f, false, true, "player", true, false, true },
				// Engineer ammo crate in the lane
				{ 700.0f, -20.0f, 0.0f, 740.0f, 20.0f, 40.0f, false, false, "emp_eng_crate", true, false, true },
				// Physics debris prop in the lane
				{ 800.0f, -20.0f, 0.0f, 840.0f, 20.0f, 40.0f, false, false, "prop_physics_multiplayer", true, false, true }
			};
			auto sweepTransient = [&](float x0, float y0, float z0, float x1, float y1, float z1,
				float boxHalf, float hb, float ht) {
				return sweepAgainstBoxes(x0, y0, z0, x1, y1, z1, boxHalf, hb, ht, true, transientItems, 3);
			};
			const ExitYawSelection sel = SelectBestExitYaw(nfVf, 0.0f, 0.0f, 0.0f, 0.0f, flatGround, sweepTransient);
			Require(sel.hasClearYaw && std::fabs(sel.chosenYawDeg) < 0.1f,
				"EXIT-INF-1 passing infantry player, emp_eng_crate, and prop_physics_multiplayer do NOT reject site");

			Require(!ShouldHitExitObstacle(false, true, "player", true, false, true),
				"EXIT-INF-2 client player ignored for vehicle exit");
			Require(!ShouldHitExitObstacle(false, true, "player", true, false, false),
				"EXIT-INF-3 client player ignored for infantry exit");
			Require(ShouldHitExitObstacle(true, false, "worldspawn", true, false, true),
				"EXIT-INF-4 worldspawn/prop_static blocks exit");
			Require(ShouldHitExitObstacle(false, false, "prop_dynamic", true, false, true),
				"EXIT-INF-5 prop_dynamic blocks exit");
			Require(ShouldHitExitObstacle(false, false, "emp_building_radar", true, false, true),
				"EXIT-INF-6 neighboring building blocks exit");
			Require(ShouldHitExitObstacle(false, false, "emp_eng_walls", true, false, true),
				"EXIT-INF-7 solid engineer wall blocks exit");
			Require(ShouldHitExitObstacle(false, false, "func_vehicleclip", true, false, true) &&
				!ShouldHitExitObstacle(false, false, "func_vehicleclip", true, false, false),
				"EXIT-INF-8 func_vehicleclip blocks vehicles but not infantry barracks");
		}

		// 3. Map-independent FrontYaw fallback (no rainbowroad special case).
		{
			float yaw = 0.0f;
			const char* src = nullptr;
			// Crossroads BE VF (3062.5, 12318.8) -> NF CV (0, -12300) without VehicleFieldLeg:
			Require(ResolveFrontYawFallback(3062.5f, 12318.8f, false, 0.0f, nullptr,
				true, 0.0f, -12300.0f, true, 0.0f, 0.0f, yaw, src),
				"FRONTYAW-1 non-rainbowroad fallback without VehicleFieldLeg succeeds");
			Require(src != nullptr && std::strcmp(src, "enemy-cv") == 0 && yaw < -80.0f && yaw > -110.0f,
				"FRONTYAW-2 points south toward enemy CV (~-97 deg) instead of blind 0 deg");

			// No enemy CV known -> falls back to map center (0, 0).
			Require(ResolveFrontYawFallback(3062.5f, 12318.8f, false, 0.0f, nullptr,
				false, 0.0f, 0.0f, true, 0.0f, 0.0f, yaw, src),
				"FRONTYAW-3 map-center fallback succeeds without enemy CV");
			Require(src != nullptr && std::strcmp(src, "map-center") == 0 && yaw < -95.0f && yaw > -115.0f,
				"FRONTYAW-4 map-center fallback points toward origin instead of blind 0 deg");

			// Nav field direction wins when available.
			Require(ResolveFrontYawFallback(3062.5f, 12318.8f, true, -135.0f, "field",
				true, 0.0f, -12300.0f, true, 0.0f, 0.0f, yaw, src),
				"FRONTYAW-5 nav field succeeds when present");
			Require(src != nullptr && std::strcmp(src, "field") == 0 && std::fabs(yaw + 135.0f) < 0.1f,
				"FRONTYAW-6 nav field takes precedence over enemy-cv");
		}

		// 4. Barracks (+/-X NF, +/-X/+/-Y BE) and Repair Pad (+/-Y drive-through) contracts.
		{
			const BuildingExitSpec nfRax = SpecForDirectedBuilding(Barracks, 2);
			const BuildingExitSpec beRax = SpecForDirectedBuilding(Barracks, 3);
			const BuildingExitSpec bePad = SpecForDirectedBuilding(Repair, 3);
			Require(nfRax.valid && nfRax.exitCount == 2 && beRax.valid && beRax.exitCount == 4,
				"EXIT-RAX-1 NF barracks has 2 (+/-X) doors and BE barracks has 4 (+/-X, +/-Y) doors");
			Require(bePad.valid && bePad.exitCount == 2 && std::fabs(bePad.preferredBuildingYawOffsetDeg + 90.0f) < 0.1f,
				"EXIT-PAD-1 repair pad drive-through aligns local +/-Y with frontYaw via -90 deg offset");

			// Continuous E/W canyon walls at x=+/-420 block yaw=0 and +/-45 -> rotates to yaw=90 (both doors along N/S).
			const SynthBox eastWestWalls[] = {
				{ 420.0f, -650.0f, 0.0f, 480.0f, 650.0f, 120.0f, false, false, "emp_eng_walls", true, false, true },
				{ -480.0f, -650.0f, 0.0f, -420.0f, 650.0f, 120.0f, false, false, "emp_eng_walls", true, false, true }
			};
			auto sweepEw = [&](float x0, float y0, float z0, float x1, float y1, float z1,
				float boxHalf, float hb, float ht) {
				return sweepAgainstBoxes(x0, y0, z0, x1, y1, z1, boxHalf, hb, ht, false, eastWestWalls, 2);
			};
			const ExitYawSelection raxSel = SelectBestExitYaw(nfRax, 0.0f, 0.0f, 0.0f, 0.0f, flatGround, sweepEw);
			Require(raxSel.hasClearYaw && raxSel.allExitsClear && std::fabs(std::fabs(raxSel.chosenYawDeg) - 90.0f) < 0.1f,
				"EXIT-RAX-2 NF barracks rotates away from E/W walls to open both doors along N/S");

			// Repair pad: wall at +600 HU along +X clips pad footprint (< 900 HU) when frontYaw=0 -> rotates off 0.
			const SynthBox padWall[] = {
				{ 600.0f, -200.0f, 0.0f, 680.0f, 200.0f, 120.0f, false, false, "prop_dynamic", true, false, true }
			};
			auto sweepPad = [&](float x0, float y0, float z0, float x1, float y1, float z1,
				float boxHalf, float hb, float ht) {
				return sweepAgainstBoxes(x0, y0, z0, x1, y1, z1, boxHalf, hb, ht, true, padWall, 1);
			};
			const ExitYawSelection padSel = SelectBestExitYaw(bePad, 0.0f, 0.0f, 0.0f, 0.0f, flatGround, sweepPad);
			Require(padSel.hasClearYaw && padSel.allExitsClear && std::fabs(padSel.chosenTurnDeg) > 1.0f,
				"EXIT-PAD-2 repair pad rotates away from obstacle clipping its drive-through ramp");
		}
	}

	// Etappe B1 (Teil-Commit 1): Honest NO_SPOT rejection diagnosis.
	{
		// 1. Empty spatial search -> SearchEmpty, NEVER NoClearExit when exitSkipped == 0.
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = false;
			in.haveExitValid = false;
			in.exitSkipped = 0;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::SearchEmpty,
				"NOSPOT-1 empty search reports SearchEmpty instead of no-clear-exit with exit_skipped=0");
		}
		// 2. Repair pad candidates rejected by rough building-gap + drive-lane before exit check (A/B regression).
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = true;
			in.haveExitValid = false;
			in.fallbackBlocksLane = true;
			in.gapSkipped = 6;
			in.laneSkipped = 6;
			in.exitSkipped = 0;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::DriveLane,
				"NOSPOT-2 drive-lane + gap rejection with exit_skipped=0 preserves DriveLane");
		}
		// 3. Pure building-gap rejection before exit check (exit_skipped == 0, no lane block).
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = true;
			in.haveExitValid = false;
			in.gapSkipped = 4;
			in.laneSkipped = 0;
			in.exitSkipped = 0;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::BuildingGap,
				"NOSPOT-3 pure building-gap rejection with exit_skipped=0 preserves BuildingGap");
		}
		// 4. Factory-reserve rejection before exit check (exit_skipped == 0).
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = true;
			in.haveExitValid = false;
			in.fallbackInReserve = true;
			in.reserveSkipped = 5;
			in.exitSkipped = 0;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::FactoryReserve,
				"NOSPOT-4 factory-reserve rejection with exit_skipped=0 preserves FactoryReserve");
		}
		// 5. Genuine no-clear-exit ONLY when exitSkipped > 0 and zero candidates had a valid exit.
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = true;
			in.haveExitValid = false;
			in.gapSkipped = 2;
			in.exitSkipped = 3;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::NoClearExit,
				"NOSPOT-5 genuine no-clear-exit reported when exitSkipped > 0 and !haveExitValid");
		}
		// 6. If at least one candidate had a clear exit, never report NoClearExit even if others failed exit check.
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.haveFirst = true;
			in.haveExitValid = true;
			in.fallbackBlocksLane = true;
			in.laneSkipped = 1;
			in.exitSkipped = 4;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::DriveLane,
				"NOSPOT-6 valid exit blocked by drive lane reports DriveLane, not NoClearExit");
		}
		// 7. When a lane-free spot was chosen, ClassifyNoSpotRejection returns None.
		{
			NoSpotRejectionInput in;
			in.directedBuilding = true;
			in.laneFree = true;
			in.haveFirst = true;
			in.haveExitValid = true;
			in.exitSkipped = 2;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::None,
				"NOSPOT-7 accepted lane-free spot yields NoSpotReason::None");
		}
		// 8. Non-directed building never emits NoClearExit.
		{
			NoSpotRejectionInput in;
			in.directedBuilding = false;
			in.haveFirst = true;
			in.haveExitValid = false;
			in.fallbackBlocksLane = true;
			in.exitSkipped = 0;
			Require(ClassifyNoSpotRejection(in) == NoSpotReason::DriveLane,
				"NOSPOT-8 non-directed building preserves DriveLane");
		}
	}

	// Etappe P1-b: Per-lane coupled buildout (1. outer lane refinery -> 2. max 1 nearby forward
	// barracks per lane) with strict Home-Base Bootstrap protection (MATCH_FLOW M1-M5 / R1-R5).
	{
		// Start refinery sitting laterally beside the CV (frac 0.01, dist 1500) must NOT spoof an outer lane.
		Require(!IsOuterLaneRefinery(0.01f, 1500.0f), "PLB-1 home start refinery does not count as outer lane refinery");
		Require(IsOuterLaneRefinery(0.44f, 8000.0f), "PLB-2 outer lane refinery counts once >= 15% and >= 2200 HU");
		Require(ForwardBarracksCapForLanes(2) == 2 && ForwardBarracksCapForLanes(3) == 3 && ForwardBarracksCapForLanes(1) == 0,
			"PLB-3 forward barracks cap is strictly 1 per active lane (2 on 2-lane, 3 on 3-lane)");

		// Anchor scoring strongly prefers assignable engineers and proximity to the lane's own outer refinery.
		const float sEngNearRef = ScoreLaneBarracksAnchor(0.47f, 400.0f, true);
		const float sEngFarRef = ScoreLaneBarracksAnchor(0.47f, 3500.0f, true);
		const float sRifleNearRef = ScoreLaneBarracksAnchor(0.47f, 400.0f, false);
		Require(sEngNearRef > sEngFarRef && sEngNearRef > sRifleNearRef,
			"PLB-4 lane forward barracks anchor prefers assignable engineer near own lane refinery");

		// Opening order (user 09.12.): Refs + Forward Barracks BEFORE Radar!
		PerLaneBuildInput in;
		in.inventory = AllSites();
		in.inventory.count[Refinery] = 2;
		in.inventory.count[Barracks] = 1;
		in.inventory.count[Radar] = 0;
		in.inventory.count[VehicleFactory] = 0;
		in.researchUnlocked = false;
		in.resources = 350.0f;
		in.activeLaneCount = 2;
		in.lanes[1].active = true;
		in.lanes[1].hasOuterRefinery = true;
		in.lanes[1].hasForwardBarracksSpot = true;
		in.lanes[1].forwardBarracksSpotHasEngineer = true;
		in.lanes[1].bestBarracksRefDist = 500.0f;
		in.lanes[2].active = true;
		in.lanes[2].hasOuterRefinery = false;
		in.lanes[2].hasReadyRefinerySite = false;
		const PerLaneBuildDecision dPreRadarBar = DecidePerLaneBuildout(in);
		Require(dPreRadarBar.action == PerLaneAction::BuildLaneBarracks && dPreRadarBar.lane == 1,
			"PLB-5 refined lane builds Forward Barracks BEFORE Radar once Ref 1/2 are placed (even at 350 res)");
		// Under 300 res before Radar with a ready forward barracks spot -> saves for Forward Barracks ahead of Radar!
		in.resources = 220.0f;
		const PerLaneBuildDecision dPreRadarSave = DecidePerLaneBuildout(in);
		Require(dPreRadarSave.action == PerLaneAction::SaveForLaneBarracks && dPreRadarSave.lane == 1,
			"PLB-5b pre-Radar saves for ready lane Forward Barracks ahead of Radar");
		// Even on emp_sv_research_complete 1 (researchUnlocked=true before Radar): Forward Barracks still precedes Radar!
		in.researchUnlocked = true;
		in.resources = 5000.0f;
		const PerLaneBuildDecision dPreRadarFast = DecidePerLaneBuildout(in);
		Require(dPreRadarFast.action == PerLaneAction::BuildLaneBarracks && dPreRadarFast.lane == 1,
			"PLB-5c fast-econ pre-Radar still places ready Forward Barracks ahead of Radar");
		// Unrefined active Lane B with ready refinery site beats Forward Barracks even before Radar (Refs first!).
		in.lanes[2].hasReadyRefinerySite = true;
		in.lanes[2].bestRefineryScore = 0.8f;
		in.resources = 150.0f;
		const PerLaneBuildDecision dPreRadarRef = DecidePerLaneBuildout(in);
		Require(dPreRadarRef.action == PerLaneAction::BuildLaneRefinery && dPreRadarRef.lane == 2,
			"PLB-5d outer lane Refinery takes priority before Forward Barracks and Radar");
		in.lanes[2].hasReadyRefinerySite = false;
		// While an engineer is walking out to the 35-55% spot for the first pre-Radar Forward Barracks,
		// hold Radar briefly (SaveForLaneBarracks); once the bounded walk expires, fall through to Radar.
		in.resources = 500.0f;
		in.lanes[1].hasForwardBarracksSpot = false;
		in.lanes[1].forwardBarracksWalkInProgress = true;
		const PerLaneBuildDecision dPreRadarWalk = DecidePerLaneBuildout(in);
		Require(dPreRadarWalk.action == PerLaneAction::SaveForLaneBarracks && dPreRadarWalk.lane == 1,
			"PLB-5e pre-Radar holds Radar while engineer walks to first Forward Barracks spot");
		in.lanes[1].forwardBarracksWalkInProgress = false;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-5f once bounded walk expires without a spot, falls through cleanly to Radar (no deadlock)");
		in.lanes[1].hasForwardBarracksSpot = true;

		// Once Radar is placed and VF is unlocked -> Home VF MUST be placed first regardless of budget (MATCH_FLOW M2)!
		in.inventory.count[Radar] = 1;
		in.researchUnlocked = true;
		in.resources = 550.0f;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-6 tight post-Radar/research budget protects Home VF bootstrap (MATCH_FLOW M2)");
		in.resources = 5000.0f;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-6b high post-Radar/research budget still protects Home VF placement ahead of lane forward barracks");

		// Post-VF without Repair Pad -> Home Repair Pad MUST be placed first regardless of budget (MATCH_FLOW M5)!
		in.inventory.count[VehicleFactory] = 1;
		in.inventory.count[Repair] = 0;
		in.resources = 5000.0f;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-6c high post-VF budget still protects Home Repair Pad placement ahead of lane forward barracks");
		in.inventory.count[VehicleFactory] = 0;
		in.inventory.count[Repair] = 0;

		// Unrefined active Lane B has a ready refinery site and ample funds (650 >= VF 500 + Ref 100) -> Lane B Refinery first!
		in.resources = 650.0f;
		in.lanes[2].hasReadyRefinerySite = true;
		in.lanes[2].bestRefineryScore = 0.8f;
		const PerLaneBuildDecision dRef = DecidePerLaneBuildout(in);
		Require(dRef.action == PerLaneAction::BuildLaneRefinery && dRef.lane == 2,
			"PLB-7 unrefined active Lane B prioritizes its outer refinery ahead of secondary builds");

		// Post-VF with 0 living vehicles and tight 400 res (< 300 + 250) -> protect first vehicle rollout (M4/R3)!
		in.inventory.count[VehicleFactory] = 1;
		in.inventory.count[Repair] = 1;
		in.lanes[2].hasOuterRefinery = true;
		in.lanes[2].hasReadyRefinerySite = false;
		in.lanes[2].hasForwardBarracksSpot = true;
		in.lanes[2].forwardBarracksSpotHasEngineer = true;
		in.lanes[2].bestBarracksRefDist = 900.0f;
		in.livingVehicles = 0;
		in.resources = 400.0f;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-8 post-VF with 0 living vehicles protects 250 first-tank rollout (MATCH_FLOW M4/R3)");

		// Once a vehicle is alive (or ample funds >= 550) and Lane A has its refinery -> coupled Forward Barracks on Lane A!
		in.livingVehicles = 1;
		in.resources = 350.0f;
		const PerLaneBuildDecision dBarA = DecidePerLaneBuildout(in);
		Require(dBarA.action == PerLaneAction::BuildLaneBarracks && dBarA.lane == 1,
			"PLB-9 refined Lane A immediately gets its coupled forward barracks (closer to refinery than B)");

		// Once Lane A already has its 1 forward barracks, Lane A is never duplicated -> Lane B gets its 1 forward barracks!
		in.lanes[1].hasForwardBarracks = true;
		in.totalForwardBarracks = 1;
		const PerLaneBuildDecision dBarB = DecidePerLaneBuildout(in);
		Require(dBarB.action == PerLaneAction::BuildLaneBarracks && dBarB.lane == 2,
			"PLB-10 after Lane A has 1 forward barracks, Lane B gets its coupled forward barracks");

		// Once both lanes have 1 forward barracks each -> returns None (no 2nd forward barracks on same lane!).
		in.lanes[2].hasForwardBarracks = true;
		in.totalForwardBarracks = 2;
		Require(DecidePerLaneBuildout(in).action == PerLaneAction::None,
			"PLB-11 max 1 forward barracks per lane enforced; falls through to NextBuild once pairs complete");

		// When home bootstrap (Radar+VF+Repair) + vehicle are live and resources = 200 (< 300),
		// save for the missing lane forward barracks instead of spending on Armory/Turrets!
		in.lanes[2].hasForwardBarracks = false;
		in.totalForwardBarracks = 1;
		in.resources = 200.0f;
		const PerLaneBuildDecision dSave = DecidePerLaneBuildout(in);
		Require(dSave.action == PerLaneAction::SaveForLaneBarracks && dSave.lane == 2,
			"PLB-12 post-bootstrap saves for missing lane forward barracks ahead of secondary Armory/Turrets");

		// Pre-VF surplus allows at most 1 forward barracks, leaving the 2nd for post-VF (M5).
		PerLaneBuildInput preVf = in;
		preVf.inventory.count[VehicleFactory] = 0;
		preVf.inventory.count[Repair] = 0;
		preVf.researchUnlocked = false;
		preVf.resources = 900.0f;
		preVf.lanes[1].hasForwardBarracks = false;
		preVf.lanes[2].hasForwardBarracks = false;
		preVf.totalForwardBarracks = 0;
		Require(DecidePerLaneBuildout(preVf).action == PerLaneAction::BuildLaneBarracks,
			"PLB-13 pre-VF with ample surplus during research allows 1st lane forward barracks");
		preVf.lanes[1].hasForwardBarracks = true;
		preVf.totalForwardBarracks = 1;
		Require(DecidePerLaneBuildout(preVf).action == PerLaneAction::None,
			"PLB-14 pre-VF caps at 1 forward barracks so VF budget and post-VF M5 slot stay intact");

		// Distant refinery readiness excludes engineers actively welding another building (m_buildAssign.stage > 0).
		Require(IsEngineerReadyForDistantRefinery(true, false, false, false, 0, false, false, false, false),
			"PLB-15a free on-foot bot engineer marks distant refinery site Ready");
		Require(!IsEngineerReadyForDistantRefinery(true, false, false, false, 2, false, false, false, false),
			"PLB-15b engineer busy welding forward barracks does not mark distant refinery site Ready");
		Require(!IsEngineerReadyForDistantRefinery(true, false, false, false, 0, true, false, false, false),
			"PLB-15c deploying engineer does not mark distant refinery site Ready");
		Require(!IsEngineerReadyForDistantRefinery(true, true, false, false, 0, false, false, false, false),
			"PLB-15d base EngiBot does not mark distant refinery site Ready");
		Require(!IsEngineerReadyForDistantRefinery(true, false, false, false, 0, false, false, false, false, false),
			"PLB-15e engineer whose current job cannot be preempted by TIER_CORE (e.g. vehicle repair/move anchor) does not mark distant refinery Ready");
	}

	// TODO 52: Commander self-build for optional base refinery MG turret never abandons the CV
	// before core buildings (Barracks, Radar, unlocked VF) exist or while any field engineer lives.
	{
		Require(!CanCommanderSelfBuildRefineryTurret(true, true, 0, 1, true, true, 1, 1, 1),
			"TODO52-1 living field engineer exists -> commander stays in CV");
		Require(!CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, true, true, 1, 0, 0),
			"TODO52-2 researchUnlocked=1 (fast econ, vehicles on) without Radar/VF -> commander stays in CV");
		Require(!CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, true, true, 1, 1, 0),
			"TODO52-3 researchUnlocked=1 (vehicles on) with Radar but no VF yet -> commander stays in CV");
		Require(!CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, false, true, 0, 1, 0),
			"TODO52-4 missing Barracks -> commander stays in CV");
		Require(CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, false, true, 1, 1, 0),
			"TODO52-5 solo commander with Barracks + Radar before VF unlock may build turret");
		Require(CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, true, true, 1, 1, 1),
			"TODO52-6 solo commander after Barracks + Radar + VF may build turret");
		Require(CanCommanderSelfBuildRefineryTurret(true, true, 0, 0, true, false, 1, 0, 0),
			"TODO52-7 solo commander with vehicles disabled (infantry-only) may build turret");
		Require(!CanCommanderSelfBuildRefineryTurret(true, true, 1, 0, true, true, 1, 1, 1),
			"TODO52-8 unfinished own building pending -> no turret detour");
	}

	// TODO 53: Faster Forward-Barracks buildout (refinery wall hold, 2nd Engineer co-builder,
	// and nearby squad +use-build assist alongside active Engineer).
	{
		SetTeamNeedsForwardBarracks(2, 106.0f);
		Require(TeamNeedsForwardBarracks(2, 102.0f) && !TeamNeedsForwardBarracks(2, 107.0f) &&
			!TeamNeedsForwardBarracks(3, 102.0f),
			"TODO53-1 per-team forward barracks priority heartbeat active only within TTL");
		Require(ShouldHoldRefineryWallForForwardBarracks(true, false, false) &&
			!ShouldHoldRefineryWallForForwardBarracks(true, true, false) &&
			!ShouldHoldRefineryWallForForwardBarracks(true, false, true) &&
			!ShouldHoldRefineryWallForForwardBarracks(false, false, false),
			"TODO53-2 holds field-engineer refinery walls while preserving EngiBots and AV walls");
		Require(ShouldAllowCoBuilderForBarracks(true, 100, 250, 1800.0f) &&
			!ShouldAllowCoBuilderForBarracks(true, 210, 250, 1200.0f) &&
			!ShouldAllowCoBuilderForBarracks(true, 100, 250, 2600.0f) &&
			!ShouldAllowCoBuilderForBarracks(false, 100, 250, 500.0f),
			"TODO53-3 allows 2nd free Engineer within 2200 HU while Barracks is < 80% HP");
		Require(ShouldUseBuildAssistDespiteEngineer(true, 1, 3, 600.0f) &&
			!ShouldUseBuildAssistDespiteEngineer(true, 3, 3, 600.0f) &&
			!ShouldUseBuildAssistDespiteEngineer(true, 0, 3, 1200.0f) &&
			!ShouldUseBuildAssistDespiteEngineer(false, 0, 3, 300.0f),
			"TODO53-4 nearby squad infantry (<=900 HU) +use-assist unfinished Barracks/VF alongside Engineer");
		SetTeamNeedsForwardBarracks(2, 0.0f);
	}

	// TODO 64: Extend Repair Pad search to rings 5+ (around VF/Barracks) when rings 0-4 only found a
	// tightly wedged gap fallback (gapFallbackGap < -100 HU).
	{
		Require(ShouldExtendPadSearchPastTightGap(true, false, false, true, -400.0f),
			"TODO64-1 tight pad gap fallback (-400 HU) extends search past rings 0-4");
		Require(!ShouldExtendPadSearchPastTightGap(true, false, false, true, -60.0f),
			"TODO64-2 mild pad gap fallback (-60 HU) does not force unnecessary extension");
		Require(!ShouldExtendPadSearchPastTightGap(true, false, true, true, -400.0f),
			"TODO64-3 roomy pad fallback already found -> no extension");
		Require(!ShouldExtendPadSearchPastTightGap(true, true, false, true, -400.0f),
			"TODO64-4 ideal laneFree pad already found -> no extension");
		Require(!ShouldExtendPadSearchPastTightGap(false, false, false, true, -400.0f),
			"TODO64-5 non-pad building unaffected");
	}

	// TODO 73 (Wave 2): Lane-escort engineer availability, target coalescing, and interrupt rotation.
	{
		Require(IsEngineerAvailableForEscort(false, false, false, false, false, false, false),
			"TODO73-1 idle on-foot field engineer is available for lane-escort");
		Require(!IsEngineerAvailableForEscort(false, true, false, false, false, false, false) &&
			!IsEngineerAvailableForEscort(false, false, true, false, false, false, false) &&
			!IsEngineerAvailableForEscort(false, false, false, true, false, false, false) &&
			!IsEngineerAvailableForEscort(false, false, false, false, true, false, false) &&
			!IsEngineerAvailableForEscort(false, false, false, false, false, true, false) &&
			!IsEngineerAvailableForEscort(false, false, false, false, false, false, true),
			"TODO73-2 reviving/healing/ammo-crate/hurt-cover/skirmish/vehicle engineers are skipped by lane-escort");
		Require(ShouldCoalesceLaneEscort(-1.0f, true) &&
			ShouldCoalesceLaneEscort(1800.0f, false) &&
			!ShouldCoalesceLaneEscort(3200.0f, false),
			"TODO73-3 coalesces when an engineer is already walking to site or within 2200 HU");

		LaneEscortRotation rot;
		Require(!rot.RecordInterrupt(10, 3, 100.0f),
			"TODO73-4 first interrupt cools down engineer #10 on res 3 without blocking the whole site");
		Require(rot.IsEngineerOnCooldown(10, 3, 110.0f) && !rot.IsEngineerOnCooldown(10, 3, 126.0f),
			"TODO73-5 engineer #10 rotation cooldown lasts 25 s on 1st interrupt");
		Require(!rot.IsEngineerOnCooldown(6, 3, 110.0f) && !rot.IsSiteOnCooldown(3, 110.0f),
			"TODO73-6 other free engineer #6 rotates onto res 3 immediately while #10 cools down");
		Require(!rot.RecordInterrupt(6, 3, 115.0f),
			"TODO73-7 second interrupt on res 3 cools down #6 (still < 3 threshold)");
		Require(rot.RecordInterrupt(8, 3, 120.0f),
			"TODO73-8 third interrupt on contested res 3 within 120 s triggers 45 s site-wide cooldown");
		Require(rot.IsSiteOnCooldown(3, 140.0f) && !rot.IsSiteOnCooldown(3, 166.0f),
			"TODO73-9 site cooldown holds contested res 3 for 45 s so lane tries next resource point");
		rot.RecordInterrupt(10, 3, 130.0f); // 2nd interrupt for #10 escalates to 45 s
		Require(rot.IsEngineerOnCooldown(10, 3, 170.0f) && !rot.IsEngineerOnCooldown(10, 3, 176.0f),
			"TODO73-10 repeated interrupt on same engineer escalates cooldown to 45 s");
		rot.ClearSite(3);
		Require(!rot.IsSiteOnCooldown(3, 140.0f) && !rot.IsEngineerOnCooldown(10, 3, 140.0f),
			"TODO73-11 ClearSite resets both site and engineer cooldowns once refinery is placed");
	}

	// Palmbay blockers (1A sticky commander seat, 1B own-CV lane fallback for VF,
	// 1C defer self-build for pending VF & forward-barracks funds guard, 3B pad-fallback range).
	{
		// 1A: Returning commander #9 right next to CV (406 HU) beats lower-userid engineer #3 (9824 HU).
		CommanderSeatCandidateInfo cands[3];
		cands[0] = {0, 3, true, 9824.0f};
		cands[1] = {1, 9, true, 406.0f};
		cands[2] = {2, 5, false, 300.0f};
		Require(SelectCommanderSeatCandidate(cands, 3, true, 9, true) == 1,
			"PB-1A-1 sticky returning commander #9 at 406 HU re-enters CV instead of pulling #3 from 9824 HU");
		// Without sticky history, proximity guard still prefers nearby engineer #9 (406 HU) over far #3 (9824 HU).
		Require(SelectCommanderSeatCandidate(cands, 3, true, 0, true) == 1,
			"PB-1A-2 proximity guard picks nearby engineer at 406 HU over distant lowest-userid engineer at 9824 HU");
		// At match start (everyone at spawn <= 1500 HU), deterministic lowest-userid tie-break is preserved.
		CommanderSeatCandidateInfo startCands[2];
		startCands[0] = {0, 3, true, 900.0f};
		startCands[1] = {1, 9, true, 600.0f};
		Require(SelectCommanderSeatCandidate(startCands, 2, true, 0, true) == 0,
			"PB-1A-3 round start keeps deterministic lowest-userid engineer when all spawn near CV");
		// Sticky commander who walked far away (> 2500 HU) while another engineer is closer yields cleanly.
		CommanderSeatCandidateInfo farSticky[2];
		farSticky[0] = {0, 3, true, 800.0f};
		farSticky[1] = {1, 9, true, 4500.0f};
		Require(SelectCommanderSeatCandidate(farSticky, 2, true, 9, true) == 0,
			"PB-1A-4 sticky commander far away (>2500 HU) yields to closer eligible engineer");

		// 1B: Own CV exit lane fallback applies ONLY to VehicleFactory with clear exit & zero existing building lane hits.
		Require(AllowOwnCvLaneFallbackForFactory(VehicleFactory, false, true),
			"PB-1B-1 VehicleFactory with clear exit and no existing building lane hit allows own-CV lane fallback");
		Require(!AllowOwnCvLaneFallbackForFactory(VehicleFactory, true, true),
			"PB-1B-2 VehicleFactory NEVER violates an existing VF/RepairPad building lane");
		Require(!AllowOwnCvLaneFallbackForFactory(VehicleFactory, false, false),
			"PB-1B-3 VehicleFactory without clear exit never uses own-CV lane fallback");
		Require(!AllowOwnCvLaneFallbackForFactory(Barracks, false, true) &&
			!AllowOwnCvLaneFallbackForFactory(MgTurret, false, true) &&
			!AllowOwnCvLaneFallbackForFactory(Repair, false, true),
			"PB-1B-4 non-VF buildings keep strict AP 4 own-CV exit corridor protection");

		// 1C: Defer commander self-build of barracks/turret when unlocked affordable VF can be placed now.
		Require(ShouldDeferCommanderSelfBuildForPendingFactory(Barracks, true, true, 0, 1, 2, 2400.0f, 500.0f, false),
			"PB-1C-1 defers commander exit for barracks while unlocked affordable VF has a free unfinished slot");
		Require(ShouldDeferCommanderSelfBuildForPendingFactory(MlTurret, true, true, 0, 1, 2, 1200.0f, 500.0f, false),
			"PB-1C-2 defers commander exit for ML turret while unlocked affordable VF can be placed first");
		Require(!ShouldDeferCommanderSelfBuildForPendingFactory(VehicleFactory, true, true, 0, 1, 2, 2400.0f, 500.0f, false) &&
			!ShouldDeferCommanderSelfBuildForPendingFactory(Refinery, true, true, 0, 1, 2, 2400.0f, 500.0f, false) &&
			!ShouldDeferCommanderSelfBuildForPendingFactory(Radar, true, true, 0, 1, 2, 2400.0f, 500.0f, false),
			"PB-1C-3 never defers commander self-build for VF, Refinery, or Radar");
		Require(!ShouldDeferCommanderSelfBuildForPendingFactory(Barracks, true, true, 0, 1, 1, 2400.0f, 500.0f, false) &&
			!ShouldDeferCommanderSelfBuildForPendingFactory(Barracks, true, true, 0, 1, 2, 300.0f, 500.0f, false) &&
			!ShouldDeferCommanderSelfBuildForPendingFactory(Barracks, true, true, 0, 1, 2, 2400.0f, 500.0f, true) &&
			!ShouldDeferCommanderSelfBuildForPendingFactory(Barracks, false, true, 0, 1, 2, 2400.0f, 500.0f, false),
			"PB-1C-4 allows self-build when no open slot, insufficient res, VF site blocked, or VF locked");
		Require(ShouldSkipFarEngineerAssignWhenDeferringForVf(true, 557.0f, 15795.0f, 2500.0f),
			"PB-1C-4b skips cross-map engineer dispatch (15,795 HU) while commander pauses 1 tick for VF");
		Require(!ShouldSkipFarEngineerAssignWhenDeferringForVf(true, 557.0f, 1200.0f, 2500.0f) &&
			!ShouldSkipFarEngineerAssignWhenDeferringForVf(true, 4500.0f, 15795.0f, 2500.0f) &&
			!ShouldSkipFarEngineerAssignWhenDeferringForVf(false, 557.0f, 15795.0f, 2500.0f),
			"PB-1C-4c still assigns nearby field engineers (<=2500 HU) or buildings far from CV");

		// 1C: Forward-barracks swap before remote VF requires funds for BOTH barracks + VF.
		Require(ShouldSwapFactoryForForwardBarracks(2, 950.0f, 400.0f, 500.0f, 6000.0f, 4000.0f),
			"PB-1C-5 swaps VF for forward barracks when room for 2 unfinished & res covers both");
		Require(!ShouldSwapFactoryForForwardBarracks(2, 650.0f, 400.0f, 500.0f, 6000.0f, 4000.0f) &&
			!ShouldSwapFactoryForForwardBarracks(1, 2000.0f, 400.0f, 500.0f, 6000.0f, 4000.0f) &&
			!ShouldSwapFactoryForForwardBarracks(2, 2000.0f, 400.0f, 500.0f, 2000.0f, 4000.0f),
			"PB-1C-6 does not drain VF funds or swap with 1 unfinished slot or nearby barracks");

		// 3B: Pad fallback skips buildings outside CV build range (<= 3800 HU).
		Require(ShouldIncludePadFallbackCenter(1400.0f) && ShouldIncludePadFallbackCenter(3800.0f) &&
			!ShouldIncludePadFallbackCenter(7200.0f),
			"PB-3B-1 pad fallback filters out distant plateau buildings outside 3800 HU CV range");
	}

	std::cout << "PASS commander economy policy\n";
	return 0;
}
