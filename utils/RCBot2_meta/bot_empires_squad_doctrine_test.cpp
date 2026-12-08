// Offline unit tests for bot_empires_squad_doctrine.h (Etappe C3-a).
#include "bot_empires_squad_doctrine.h"
#include "bot_empires_ammo_resupply.h"
#include "bot_empires_vehicle_loadout.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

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

bool Near(float a, float b, float eps = 1e-4f)
{
	return std::fabs(a - b) <= eps;
}

void TestDisabledNeutralBaseline()
{
	using namespace EmpiresSquadDoctrine;

	SquadMemberDesc squad[4] = {
		{ 10, kClassRifleman, HashSeed("[AI] M. Weber", 10), true },
		{ 11, kClassRifleman, HashSeed("[AI] K. Schulz", 11), false },
		{ 12, kClassGrenadier, HashSeed("[AI] A. Petrov", 12), false },
		{ 13, kClassEngineer, HashSeed("[AI] L. Meyer", 13), false }
	};
	const InfantryDoctrineProfile inf = EvaluateInfantryDoctrine(
		false, 1, 10, kClassRifleman, squad[0].seed, squad, 4);
	Expect(inf.role == InfantryRole::NEUTRAL, "disabled infantry role is NEUTRAL");
	Expect(Near(inf.bandScale, 1.0f), "disabled infantry bandScale == 1.0");
	Expect(Near(inf.aheadAdvanceMult, 1.50f), "disabled aheadAdvanceMult == 1.50");
	Expect(Near(inf.baseAdvanceFarMult, 0.80f), "disabled baseAdvanceFarMult == 0.80");
	Expect(Near(inf.hurtCoverHpThreshold, 0.35f), "disabled hurtCoverHpThreshold == 0.35");
	Expect(Near(inf.hurtWindowScale, 1.0f), "disabled hurtWindowScale == 1.0");
	Expect(Near(inf.reloadCoverDelayCloseDist, 0.0f), "disabled reloadCoverDelayCloseDist == 0.0");
	Expect(Near(inf.earlyReloadCoverHpThreshold, 0.0f), "disabled earlyReloadCoverHpThreshold == 0.0");
	Expect(Near(inf.coverWaitMaxSeconds, 3.5f), "disabled coverWaitMaxSeconds == 3.5");
	Expect(Near(inf.depthOffsetHu, 0.0f), "disabled depthOffsetHu == 0.0");
	Expect(Near(inf.lateralOffsetHu, 0.0f), "disabled lateralOffsetHu == 0.0");
	Expect(inf.preferredSideSign == 0, "disabled preferredSideSign == 0");
	Expect(Near(ClampCombinedBandScale(0.90f, inf.bandScale), 0.90f),
		"disabled ClampCombinedBandScale preserves personality scale exactly");

	EngineerCandidateDesc engs[2] = {
		{ 20, 1, true, true, HashSeed("EngA", 20) },
		{ 21, 2, true, false, HashSeed("EngB", 21) }
	};
	const EngineerDoctrineProfile eng = EvaluateEngineerDoctrine(
		false, 20, engs, 2, 2, false, false);
	Expect(eng.role == EngineerRole::NEUTRAL, "disabled engineer role is NEUTRAL");
	Expect(Near(eng.buildDistanceAdjustHu, 0.0f), "disabled engineer buildDistanceAdjustHu == 0");
	Expect(Near(eng.reviveRangeBonusHu, 0.0f), "disabled engineer reviveRangeBonusHu == 0");
	Expect(Near(eng.healRangeBonusHu, 0.0f), "disabled engineer healRangeBonusHu == 0");
	Expect(Near(eng.proactiveAmmoSquadBonus, 0.0f), "disabled engineer proactiveAmmoSquadBonus == 0");

	const VehicleDoctrineProfile veh = EvaluateVehicleDoctrine(false, 5, HashSeed("TankA", 30));
	Expect(veh.role == VehicleRole::NEUTRAL, "disabled vehicle role is NEUTRAL");
	Expect(Near(veh.standoffRangeScale, 1.0f), "disabled vehicle standoffRangeScale == 1.0");
	Expect(veh.preferredFlankSign == 0, "disabled vehicle preferredFlankSign == 0");
	Expect(!veh.preferFlankAngles, "disabled vehicle preferFlankAngles == false");
	Expect(Near(veh.retreatHullDelta, 0.0f), "disabled vehicle retreatHullDelta == 0.0");
	Expect(Near(veh.retreatArmorDelta, 0.0f), "disabled vehicle retreatArmorDelta == 0.0");
}

void TestSeedStabilityAndTagStripping()
{
	using namespace EmpiresSquadDoctrine;
	const std::uint32_t s1 = HashSeed("[AI] N. Valenti", 1);
	const std::uint32_t s2 = HashSeed("N. Valenti", 99);
	const std::uint32_t s3 = HashSeed("  [BOT] n. valenti", 42);
	Expect(s1 == s2 && s2 == s3, "HashSeed strips leading [TAG] and is case-insensitive");
	Expect(HashSeed(nullptr, 5) != HashSeed(nullptr, 6), "HashSeed differentiates fallback IDs when name is null");
}

void TestComplementaryInfantrySquads2To5()
{
	using namespace EmpiresSquadDoctrine;

	// Verify 2..5 member squads across homogeneous (all-Rifleman, all-Engineer) and mixed classes
	// ALWAYS produce both BREACHER and OVERWATCH roles (never 100% clones).
	const int classPatterns[4][5] = {
		{ kClassRifleman, kClassRifleman, kClassRifleman, kClassRifleman, kClassRifleman },
		{ kClassEngineer, kClassEngineer, kClassEngineer, kClassEngineer, kClassEngineer },
		{ kClassRifleman, kClassScout, kClassGrenadier, kClassEngineer, kClassRifleman },
		{ kClassScout, kClassGrenadier, kClassEngineer, kClassScout, kClassGrenadier }
	};
	const char* names[5] = { "[AI] A. Novak", "[AI] B. Klein", "[AI] C. Rossi", "[AI] D. Sato", "[AI] E. Ward" };

	for (int p = 0; p < 4; ++p)
	{
		for (int size = 2; size <= 5; ++size)
		{
			SquadMemberDesc roster[5];
			for (int i = 0; i < size; ++i)
			{
				roster[i].memberId = 100 + p * 10 + i;
				roster[i].classId = classPatterns[p][i];
				roster[i].seed = HashSeed(names[i], roster[i].memberId);
				roster[i].isLeader = (i == 0);
			}

			int breachers = 0;
			int overwatches = 0;
			int owLeft = 0;
			int owRight = 0;
			for (int i = 0; i < size; ++i)
			{
				const InfantryDoctrineProfile prof = EvaluateInfantryDoctrine(
					true, p + 1, roster[i].memberId, roster[i].classId, roster[i].seed, roster, size);
				Expect(prof.role == InfantryRole::BREACHER || prof.role == InfantryRole::OVERWATCH,
					"active squad member gets concrete role");
				if (prof.role == InfantryRole::BREACHER)
				{
					++breachers;
					Expect(Near(prof.bandScale, 0.85f), "BREACHER bandScale == 0.85");
					Expect(prof.aheadAdvanceMult < 1.50f, "BREACHER advances more decisively when ahead");
					Expect(prof.hurtCoverHpThreshold < 0.35f, "BREACHER enters survival cover later");
					Expect(prof.hurtWindowScale > 1.0f, "BREACHER hurtWindowScale > 1.0");
					Expect(prof.reloadCoverDelayCloseDist > 0.0f, "BREACHER delays close healthy reload hide");
					Expect(prof.coverWaitMaxSeconds < 3.5f, "BREACHER exits cover sooner");
				}
				else
				{
					++overwatches;
					if (prof.preferredSideSign < 0) ++owLeft;
					if (prof.preferredSideSign > 0) ++owRight;
					Expect(Near(prof.bandScale, 1.15f), "OVERWATCH bandScale == 1.15");
					Expect(prof.aheadAdvanceMult > 1.50f, "OVERWATCH holds sightline instead of rushing");
					Expect(prof.hurtCoverHpThreshold > 0.35f, "OVERWATCH seeks survival cover earlier");
					Expect(prof.hurtWindowScale < 1.0f, "OVERWATCH hurtWindowScale < 1.0");
					Expect(prof.earlyReloadCoverHpThreshold > 0.50f, "OVERWATCH seeks early reload cover when hurt");
					Expect(prof.depthOffsetHu >= 200.0f && prof.depthOffsetHu <= 300.0f,
						"OVERWATCH depthOffsetHu inside 200..300 HU");
					Expect(prof.lateralOffsetHu >= 200.0f && prof.lateralOffsetHu <= 300.0f,
						"OVERWATCH lateralOffsetHu inside 200..300 HU");
				}
				Expect(prof.preferredSideSign == -1 || prof.preferredSideSign == 1,
					"active infantry member has concrete left/right flank sign");
			}
			Expect(breachers >= 1 && overwatches >= 1,
				"every 2..5 squad has both BREACHER and OVERWATCH members (no 100% clones)");
			if (overwatches >= 2)
			{
				Expect(owLeft >= 1 && owRight >= 1 && std::abs(owLeft - owRight) <= 1,
					"multiple OVERWATCH members balance across left and right flanks instead of stacking");
			}

			// Verify order independence (reversed roster produces identical role per member).
			SquadMemberDesc reversed[5];
			for (int i = 0; i < size; ++i)
				reversed[i] = roster[size - 1 - i];
			for (int i = 0; i < size; ++i)
			{
				const InfantryDoctrineProfile a = EvaluateInfantryDoctrine(
					true, p + 1, roster[i].memberId, roster[i].classId, roster[i].seed, roster, size);
				const InfantryDoctrineProfile b = EvaluateInfantryDoctrine(
					true, p + 1, roster[i].memberId, roster[i].classId, roster[i].seed, reversed, size);
				Expect(a.role == b.role && a.preferredSideSign == b.preferredSideSign &&
					Near(a.depthOffsetHu, b.depthOffsetHu),
					"EvaluateInfantryDoctrine is invariant to input roster ordering");
			}
		}
	}

	// Verify squad follow offsets keep Breacher and Overwatch clearly separated (~200-300 HU).
	SquadMemberDesc pair[2] = {
		{ 1, kClassRifleman, HashSeed("Alpha", 1), true },
		{ 2, kClassEngineer, HashSeed("Bravo", 2), false }
	};
	const InfantryDoctrineProfile br = EvaluateInfantryDoctrine(true, 1, 1, kClassRifleman, pair[0].seed, pair, 2);
	const InfantryDoctrineProfile ow = EvaluateInfantryDoctrine(true, 1, 2, kClassEngineer, pair[1].seed, pair, 2);
	float bx = 0.0f, by = 0.0f, ox = 0.0f, oy = 0.0f;
	ComputeSquadFollowOffset(br, 1.0f, 0.0f, bx, by);
	ComputeSquadFollowOffset(ow, 1.0f, 0.0f, ox, oy);
	const float sep = std::sqrt((bx - ox) * (bx - ox) + (by - oy) * (by - oy));
	Expect(sep >= 200.0f, "Breacher and Overwatch squad-follow offsets separate by >= 200 HU");
	Expect(Near(ClampCombinedBandScale(0.90f, 0.85f), 0.765f), "combined scale stays inside safe floor");
	Expect(Near(ClampCombinedBandScale(0.80f, 0.85f), 0.75f), "combined scale clamps at 0.75 floor");
	Expect(Near(ClampCombinedBandScale(1.20f, 1.15f), 1.30f), "combined scale clamps at 1.30 ceiling");
}

void TestEngineerSingleAndBootstrapGuarantee()
{
	using namespace EmpiresSquadDoctrine;

	// 1. Single free engineer -> ALWAYS NEUTRAL, 0 build penalty, 0 delay.
	EngineerCandidateDesc solo[1] = {
		{ 50, 1, true, true, HashSeed("SoloEng", 50) }
	};
	const EngineerDoctrineProfile soloProf = EvaluateEngineerDoctrine(
		true, 50, solo, 1, 1, false, false);
	Expect(soloProf.role == EngineerRole::NEUTRAL, "single free engineer stays NEUTRAL");
	Expect(Near(soloProf.buildDistanceAdjustHu, 0.0f), "single free engineer has 0 build distance penalty");
	Expect(Near(AdjustedBuildDistance(1200.0f, soloProf.buildDistanceAdjustHu), 1200.0f),
		"single free engineer raw build distance preserved");

	// 2. Two free engineers -> 1 SQUAD_MEDIC_PIONEER (near squadmates) + 1 LANE_BUILDER_PIONEER.
	EngineerCandidateDesc pair[2] = {
		{ 60, 1, true, true, HashSeed("SquadEng", 60) },
		{ 61, 1, true, false, HashSeed("LaneEng", 61) }
	};
	const EngineerDoctrineProfile p60 = EvaluateEngineerDoctrine(true, 60, pair, 2, 2, false, false);
	const EngineerDoctrineProfile p61 = EvaluateEngineerDoctrine(true, 61, pair, 2, 2, false, false);
	Expect(p60.role == EngineerRole::SQUAD_MEDIC_PIONEER,
		"squad-near engineer becomes SQUAD_MEDIC_PIONEER when >= 2 free engineers exist");
	Expect(p61.role == EngineerRole::LANE_BUILDER_PIONEER,
		"second free engineer becomes LANE_BUILDER_PIONEER");
	Expect(p60.buildDistanceAdjustHu > 0.0f && p61.buildDistanceAdjustHu < 0.0f,
		"non-bootstrap multi-candidate build prefers LANE_BUILDER_PIONEER over SQUAD_MEDIC_PIONEER");
	Expect(p60.reviveRangeBonusHu > 0.0f && p60.reviveSquadScoreBonusHu < 0.0f &&
		p60.healRangeBonusHu > 0.0f && p60.healSquadScoreBonus < 0.0f &&
		p60.proactiveAmmoSquadBonus > 0.0f && p60.proactiveAmmoSquadBonus < 200.0f,
		"SQUAD_MEDIC_PIONEER gets bounded squad support bonuses strictly below human priority");

	// Hard guarantee A: Home-Bootstrap (MATCH_FLOW R1-R5) suppresses ALL build penalties!
	Expect(IsHomeBootstrapActive(false, 1, true, true), "missing barracks -> bootstrap active");
	Expect(IsHomeBootstrapActive(true, 0, true, true), "missing refinery -> bootstrap active");
	Expect(IsHomeBootstrapActive(true, 1, false, true), "missing radar -> bootstrap active");
	Expect(IsHomeBootstrapActive(true, 1, true, false), "missing VF -> bootstrap active");
	Expect(!IsHomeBootstrapActive(true, 1, true, true), "all core home buildings built -> bootstrap done");

	const EngineerDoctrineProfile p60Boot = EvaluateEngineerDoctrine(true, 60, pair, 2, 2, true, false);
	const EngineerDoctrineProfile p61Boot = EvaluateEngineerDoctrine(true, 61, pair, 2, 2, true, false);
	Expect(Near(p60Boot.buildDistanceAdjustHu, 0.0f) && Near(p61Boot.buildDistanceAdjustHu, 0.0f),
		"Home-Bootstrap enforces 0 build distance adjustment on all engineers");

	// Hard guarantee B: Explicit human request / wished building / human order -> 0 penalty!
	const EngineerDoctrineProfile p60Human = EvaluateEngineerDoctrine(true, 60, pair, 2, 2, false, true);
	Expect(Near(p60Human.buildDistanceAdjustHu, 0.0f),
		"human build request/order enforces 0 build penalty even on SQUAD_MEDIC_PIONEER");

	// Hard guarantee C: Only 1 eligible candidate for this build -> 0 penalty!
	const EngineerDoctrineProfile p60OnlyCand = EvaluateEngineerDoctrine(true, 60, pair, 2, 1, false, false);
	Expect(Near(p60OnlyCand.buildDistanceAdjustHu, 0.0f),
		"sole build candidate receives 0 penalty");

	// Soft weighting never blocks a much closer SQUAD_MEDIC_PIONEER from taking a nearby build.
	const float closeSquadEng = AdjustedBuildDistance(200.0f, p60.buildDistanceAdjustHu);
	const float farLaneEng = AdjustedBuildDistance(3000.0f, p61.buildDistanceAdjustHu);
	Expect(closeSquadEng < farLaneEng,
		"much closer SQUAD_MEDIC_PIONEER still takes nearby build over distant LANE_BUILDER_PIONEER");

	// Soft weighting lets LANE_BUILDER_PIONEER take routine builds at comparable distance.
	const float eqSquadEng = AdjustedBuildDistance(1000.0f, p60.buildDistanceAdjustHu);
	const float eqLaneEng = AdjustedBuildDistance(1400.0f, p61.buildDistanceAdjustHu);
	Expect(eqLaneEng < eqSquadEng,
		"LANE_BUILDER_PIONEER takes routine build at comparable distance so SQUAD_MEDIC_PIONEER stays with squad");

	// Team with 4 free engineers across 2 squads -> at most 2 SQUAD_MEDIC_PIONEER (1 per squad), >= 2 LANE_BUILDER.
	EngineerCandidateDesc four[4] = {
		{ 70, 1, true, true, HashSeed("E1", 70) },
		{ 71, 1, true, true, HashSeed("E2", 71) },
		{ 72, 2, true, true, HashSeed("E3", 72) },
		{ 73, 2, true, true, HashSeed("E4", 73) }
	};
	int squadPioneers = 0, laneBuilders = 0;
	int sq1Pioneers = 0, sq2Pioneers = 0;
	for (int i = 0; i < 4; ++i)
	{
		const EngineerRole r = EvaluateEngineerRole(true, four[i].memberId, four, 4);
		if (r == EngineerRole::SQUAD_MEDIC_PIONEER)
		{
			++squadPioneers;
			if (four[i].squadId == 1) ++sq1Pioneers;
			if (four[i].squadId == 2) ++sq2Pioneers;
		}
		else if (r == EngineerRole::LANE_BUILDER_PIONEER)
		{
			++laneBuilders;
		}
	}
	Expect(squadPioneers == 2 && laneBuilders == 2 && sq1Pioneers == 1 && sq2Pioneers == 1,
		"4 free engineers in 2 squads split cleanly: 1 squad pioneer per squad, 2 lane builders");

	// Verify proactive ammo scoring keeps human receivers strictly above same-squad bot receivers.
	EmpiresAmmoResupply::ProactiveEngineerGuardInput guard;
	guard.alive = true;
	guard.isEngineer = true;
	EmpiresAmmoResupply::ReceiverClaimTable claims;
	EmpiresAmmoResupply::ProactiveReceiverCandidate cands[2];
	cands[0].receiverEntIndex = 2;
	cands[0].receiverUserId = 200;
	cands[0].isHuman = false;
	cands[0].dist2D = 120.0f;
	cands[0].need.needsAmmo = true;
	cands[0].need.urgency = 60;
	cands[0].squadDoctrineBonus = p60.proactiveAmmoSquadBonus;

	cands[1].receiverEntIndex = 3;
	cands[1].receiverUserId = 201;
	cands[1].isHuman = true;
	cands[1].dist2D = 200.0f;
	cands[1].need.needsAmmo = true;
	cands[1].need.urgency = 60;
	cands[1].squadDoctrineBonus = 0.0f;
	const int bestAmmoIdx = EmpiresAmmoResupply::SelectBestProactiveReceiver(guard, cands, 2, claims, 60, 10.0f);
	Expect(bestAmmoIdx == 1, "human teammate still beats same-squad bot for proactive ammo drop");

	// Between two equal bot teammates, same-squad bot wins via SQUAD_MEDIC_PIONEER bonus.
	cands[1].isHuman = false;
	cands[1].dist2D = 120.0f;
	const int bestBotAmmoIdx = EmpiresAmmoResupply::SelectBestProactiveReceiver(guard, cands, 2, claims, 60, 10.0f);
	Expect(bestBotAmmoIdx == 0, "same-squad bot beats non-squad bot at equal distance for SQUAD_MEDIC_PIONEER");
}

void TestVehicleStaggeringAndSafetyBounds()
{
	using namespace EmpiresSquadDoctrine;

	// Non-combat chassis (Jeep, APC, CV) MUST remain strictly NEUTRAL.
	const int nonCombatChassis[] = { 0, 1, 6, 7, 8, 9, 14, 15 };
	for (int c : nonCombatChassis)
	{
		const VehicleDoctrineProfile p = EvaluateVehicleDoctrine(true, c, HashSeed("Driver", c + 10));
		Expect(p.role == VehicleRole::NEUTRAL && Near(p.standoffRangeScale, 1.0f) &&
			p.preferredFlankSign == 0 && Near(p.retreatHullDelta, 0.0f) && Near(p.retreatArmorDelta, 0.0f),
			"non-combat chassis (Jeep/APC/CV) stays strictly NEUTRAL");
	}

	// Medium & Heavy across multiple seeds produce mixed Vanguard/Standoff, left/right flanks,
	// and staggered standoff/retreat values strictly inside hard bounds.
	const int heavyMedChassis[] = { 3, 5, 11, 13 };
	for (int c : heavyMedChassis)
	{
		int vanguards = 0, standoffs = 0, lefts = 0, rights = 0;
		std::set<int> distinctRetreatBuckets;
		std::set<int> distinctRangeBuckets;
		for (int i = 1; i <= 24; ++i)
		{
			const std::uint32_t seed = MixSeed(static_cast<std::uint32_t>(i * 7919), 0x42u);
			const VehicleDoctrineProfile p = EvaluateVehicleDoctrine(true, c, seed);
			Expect(p.standoffRangeScale >= kMinStandoffRangeScale && p.standoffRangeScale <= kMaxStandoffRangeScale,
				"combat tank standoffRangeScale inside [0.85, 1.15]");
			Expect(p.retreatHullDelta >= kMinRetreatHullDelta && p.retreatHullDelta <= kMaxRetreatHullDelta,
				"combat tank retreatHullDelta inside [-0.06, +0.06]");
			Expect(p.retreatArmorDelta >= kMinRetreatArmorDelta && p.retreatArmorDelta <= kMaxRetreatArmorDelta,
				"combat tank retreatArmorDelta inside [-0.04, +0.04]");
			if (p.role == VehicleRole::VANGUARD_BRAWLER)
			{
				++vanguards;
				Expect(p.standoffRangeScale < 1.0f, "VANGUARD_BRAWLER closes slightly closer (< 1.0)");
				Expect(p.retreatHullDelta <= 0.0f, "VANGUARD_BRAWLER holds line slightly longer");
			}
			else if (p.role == VehicleRole::STANDOFF_GUNNER)
			{
				++standoffs;
				Expect(p.standoffRangeScale > 1.0f, "STANDOFF_GUNNER holds slightly farther (> 1.0)");
				Expect(p.retreatHullDelta >= 0.0f, "STANDOFF_GUNNER disengages slightly earlier");
			}
			if (p.preferredFlankSign < 0) ++lefts;
			if (p.preferredFlankSign > 0) ++rights;
			distinctRetreatBuckets.insert(static_cast<int>(std::round(p.retreatHullDelta * 1000.0f)));
			distinctRangeBuckets.insert(static_cast<int>(std::round(p.standoffRangeScale * 1000.0f)));
		}
		Expect(vanguards >= 4 && standoffs >= 4, "Medium/Heavy mix both VANGUARD_BRAWLER and STANDOFF_GUNNER");
		Expect(lefts >= 4 && rights >= 4, "Medium/Heavy mix both left and right push-spread flank preferences");
		Expect(distinctRetreatBuckets.size() >= 6, "combat tank retreat thresholds are genuinely staggered");
		Expect(distinctRangeBuckets.size() >= 6, "combat tank standoff ranges are genuinely staggered");
	}

	// Light/AFV prefers Flank/Standoff; Artillery is always Standoff + Flank.
	int lightStandoffs = 0;
	for (int i = 1; i <= 24; ++i)
	{
		const std::uint32_t seed = MixSeed(static_cast<std::uint32_t>(i * 104729), 0x99u);
		const VehicleDoctrineProfile lt = EvaluateVehicleDoctrine(true, 2, seed);
		Expect(lt.preferFlankAngles, "Light tank prefers flank angles");
		if (lt.role == VehicleRole::STANDOFF_GUNNER)
			++lightStandoffs;
		const VehicleDoctrineProfile arty = EvaluateVehicleDoctrine(true, 4, seed);
		Expect(arty.role == VehicleRole::STANDOFF_GUNNER && arty.preferFlankAngles &&
			arty.standoffRangeScale >= 1.11f && arty.standoffRangeScale <= 1.15f,
			"Artillery always chooses STANDOFF_GUNNER with flank angles in safe upper band");
	}
	Expect(lightStandoffs >= 14, "Light/AFV majority chooses STANDOFF_GUNNER");

	// FillPushSpreadAngles preserves all 7 angles for Vanguard, Standoff, and Neutral.
	const VehicleDoctrineProfile neutralVeh = EvaluateVehicleDoctrine(false, 5, 1u);
	VehicleDoctrineProfile vanguardVeh = EvaluateVehicleDoctrine(true, 5, 1u);
	VehicleDoctrineProfile standoffVeh = EvaluateVehicleDoctrine(true, 4, 2u);
	for (std::uint32_t s = 1; s < 50 && vanguardVeh.role != VehicleRole::VANGUARD_BRAWLER; ++s)
		vanguardVeh = EvaluateVehicleDoctrine(true, 5, s);
	Expect(vanguardVeh.role == VehicleRole::VANGUARD_BRAWLER, "found Vanguard Heavy test seed");

	const VehicleDoctrineProfile samples[3] = { neutralVeh, vanguardVeh, standoffVeh };
	for (const VehicleDoctrineProfile& s : samples)
	{
		float ang[7] = {};
		FillPushSpreadAngles(s, 3, ang);
		std::set<int> seen;
		for (int k = 0; k < 7; ++k)
			seen.insert(static_cast<int>(std::round(ang[k])));
		Expect(seen.size() == 7 && seen.count(0) && seen.count(35) && seen.count(-35) &&
			seen.count(70) && seen.count(-70) && seen.count(105) && seen.count(-105),
			"FillPushSpreadAngles keeps complete set of all 7 search angles");
	}
	float stAng[7] = {}, vgAng[7] = {};
	FillPushSpreadAngles(standoffVeh, 0, stAng);
	FillPushSpreadAngles(vanguardVeh, 0, vgAng);
	Expect(std::fabs(stAng[0]) == 35.0f, "STANDOFF_GUNNER searches flank angle first in push-spread");
	Expect(Near(vgAng[0], 0.0f), "VANGUARD_BRAWLER searches center angle first in push-spread");

	// Retreat threshold staggering in EvaluateVehicleRetreat:
	// At hull=0.51 / total=0.51 (no breached side), Standoff (+0.05 -> 0.57) retreats while
	// Vanguard (-0.05 -> 0.47) stays in the fight (not all 4 tanks turning in the same tick!).
	const auto stRet = EmpiresVehicleLoadout::EvaluateVehicleRetreat(
		0.51f, 0.51f, true, 0.60f, 0.80f, 1000.0f, false, 0.60f, 0.05f, 0.03f);
	const auto vgRet = EmpiresVehicleLoadout::EvaluateVehicleRetreat(
		0.51f, 0.51f, true, 0.60f, 0.80f, 1000.0f, false, 0.60f, -0.05f, -0.03f);
	Expect(stRet.shouldRetreat && !vgRet.shouldRetreat,
		"staggered retreat thresholds prevent simultaneous 4-tank turn-around at identical HP");

	// Hard protection for dev_pad.sh (hull=0.5, armor=0.1/0.2/0.25/0.25 -> total ~0.25, worst=0.10):
	// Even the boldest Vanguard (-0.06 / -0.04) ALWAYS retreats cleanly to the repair pad.
	const auto padRet = EmpiresVehicleLoadout::EvaluateVehicleRetreat(
		0.50f, 0.25f, true, 0.10f, 0.25f, 1200.0f, false, 0.60f, kMinRetreatHullDelta, kMinRetreatArmorDelta);
	Expect(padRet.shouldRetreat, "dev_pad.sh damage always triggers retreat even for boldest Vanguard");

	// Hard protection for Spawn-APC: deltas are ignored completely.
	const auto apcBase = EmpiresVehicleLoadout::EvaluateVehicleRetreat(
		0.58f, 0.58f, true, 0.50f, 0.80f, 1000.0f, true, 0.60f, 0.0f, 0.0f);
	const auto apcDelta = EmpiresVehicleLoadout::EvaluateVehicleRetreat(
		0.58f, 0.58f, true, 0.50f, 0.80f, 1000.0f, true, 0.60f, -0.06f, -0.04f);
	Expect(Near(apcBase.effectiveHullThreshold, apcDelta.effectiveHullThreshold) &&
		Near(apcBase.effectiveArmorThreshold, apcDelta.effectiveArmorThreshold),
		"Spawn-APC retreat thresholds ignore combat-tank doctrine deltas");
}
} // namespace

int main()
{
	TestDisabledNeutralBaseline();
	TestSeedStabilityAndTagStripping();
	TestComplementaryInfantrySquads2To5();
	TestEngineerSingleAndBootstrapGuarantee();
	TestVehicleStaggeringAndSafetyBounds();

	if (g_failures != 0)
	{
		std::fprintf(stderr, "bot_empires_squad_doctrine_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_squad_doctrine_test: all tests passed\n");
	return 0;
}
