#include "bot_empires_ammo_resupply.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace EmpiresAmmoResupply;

static ProactiveEngineerGuardInput ReadyEngineer()
{
	ProactiveEngineerGuardInput g;
	g.alive = true;
	g.isEngineer = true;
	return g;
}

static void testHumanAmmoCallPicksNearestFreeEngineer()
{
	// Nearest eligible free engineer wins; busy, cooldown, out-of-leash, and out-of-range are skipped.
	const EngineerCallCandidate cands[] = {
		{ 10, 7400.0f, true,  false, false }, // out of 3600 HU infantry call range
		{ 11,  300.0f, true,  true,  false }, // on supply cooldown
		{ 12,  250.0f, false, false, false }, // busy (reviving / building)
		{ 13,  400.0f, true,  false, true  }, // engibot out of leash
		{ 14, 2400.0f, true,  false, false }, // eligible but farther
		{ 15,  620.0f, true,  false, false }, // nearest eligible!
		{ 16, 1100.0f, true,  false, false },
	};
	assert(SelectNearestEngineerForCall(cands, 7, kHumanInfantryCallRange) == 15);

	// Out-of-range only returns -1.
	const EngineerCallCandidate farOnly[] = {
		{ 37, 7387.0f, true, false, false },
		{ 47, 8255.0f, true, false, false },
	};
	assert(SelectNearestEngineerForCall(farOnly, 2, kHumanInfantryCallRange) == -1);

	// Tie-break deterministically by smaller userid.
	const EngineerCallCandidate tie[] = {
		{ 22, 800.0f, true, false, false },
		{ 19, 800.0f, true, false, false },
	};
	assert(SelectNearestEngineerForCall(tie, 2, kHumanInfantryCallRange) == 19);

	// Closer engineer takeover during walk (stage 1), forbidden once placing (stage >= 2).
	assert(ShouldCloserEngineerTakeOver(500.0f, 2200.0f, 1));
	assert(!ShouldCloserEngineerTakeOver(1900.0f, 2200.0f, 1)); // within margin
	assert(!ShouldCloserEngineerTakeOver(400.0f, 700.0f, 1));   // delta < 450 HU
	assert(!ShouldCloserEngineerTakeOver(200.0f, 2200.0f, 2));  // already selecting kit / placing
	assert(!ShouldCloserEngineerTakeOver(200.0f, 2200.0f, 3));
}

static void testAmmoNeedAssessmentAcrossClasses()
{
	// 1) Grenadier with low RPG rockets (3/12) triggers LOW_SPECIAL_HEAVY even with full pistol.
	{
		const WeaponAmmoSample samples[] = {
			{ kAmmoRockets, 3 },
			{ kAmmoPistol, 60 },
			{ kAmmoGrenade, 5 },
		};
		const AmmoNeedAssessment a = AssessTeammateAmmoNeed(kClassGrenadier, samples, 3);
		assert(a.needsAmmo);
		assert(a.reason == AmmoNeedReason::LOW_SPECIAL_HEAVY);
		assert(a.triggerAmmoType == kAmmoRockets);
		assert(a.triggerReserve == 3);
	}

	// 2) Fresh Grenadier (12/12 rockets) does NOT trigger.
	{
		const WeaponAmmoSample samples[] = {
			{ kAmmoRockets, 12 },
			{ kAmmoPistol, 60 },
		};
		assert(!AssessTeammateAmmoNeed(kClassGrenadier, samples, 2).needsAmmo);
	}

	// 3) Fresh Scout with sniper rifle (20/20 AMMO_RIFLE) must NOT falsely trigger!
	{
		const WeaponAmmoSample samples[] = {
			{ kAmmoRifle, 20 },
			{ kAmmoPistol, 48 },
			{ kAmmoStickyGrenade, 2 },
		};
		assert(!AssessTeammateAmmoNeed(kClassScout, samples, 3).needsAmmo);
	}

	// 4) Low Scout sniper (6/20 = 30% <= 35%) DOES trigger.
	{
		const WeaponAmmoSample samples[] = {
			{ kAmmoRifle, 6 },
			{ kAmmoPistol, 48 },
		};
		const AmmoNeedAssessment a = AssessTeammateAmmoNeed(kClassScout, samples, 2);
		assert(a.needsAmmo);
		assert(a.reason == AmmoNeedReason::LOW_PRIMARY_RESERVE);
	}

	// 5) Rifleman with 45/150 AR (30%) triggers; 150/150 AR with 0 stickies does NOT waste a crate.
	{
		const WeaponAmmoSample lowRifle[] = { { kAmmoRifle, 45 }, { kAmmoPistol, 48 } };
		assert(AssessTeammateAmmoNeed(kClassRifleman, lowRifle, 2).needsAmmo);

		const WeaponAmmoSample fullRifleNoSticky[] = { { kAmmoRifle, 150 }, { kAmmoStickyGrenade, 0 } };
		assert(!AssessTeammateAmmoNeed(kClassRifleman, fullRifleNoSticky, 2).needsAmmo);

		const WeaponAmmoSample midRifleNoSticky[] = { { kAmmoRifle, 80 }, { kAmmoStickyGrenade, 0 } };
		const AmmoNeedAssessment combo = AssessTeammateAmmoNeed(kClassRifleman, midRifleNoSticky, 2);
		assert(combo.needsAmmo);
		assert(combo.reason == AmmoNeedReason::LOW_UTILITY_AND_PRIMARY);
	}

	// 6) Engineer kit resources (AMMO_ENGINEER_RESOURCES = 11) are NEVER refilled by crates and must be ignored.
	{
		const WeaponAmmoSample kitEmptySmgFull[] = {
			{ kAmmoEngineerResources, 0 },
			{ kAmmoSmg, 105 },
			{ kAmmoMelee, 0 },
		};
		assert(!AssessTeammateAmmoNeed(kClassEngineer, kitEmptySmgFull, 3).needsAmmo);
	}
}

static void testProactiveGuardsAndSuppressions()
{
	const WeaponAmmoSample lowRpg[] = { { kAmmoRockets, 2 } };
	ProactiveReceiverCandidate receiver;
	receiver.receiverEntIndex = 5;
	receiver.receiverUserId = 105;
	receiver.isHuman = true;
	receiver.dist2D = 320.0f;
	receiver.absDz = 20.0f;
	receiver.x = 1000.0f;
	receiver.y = 2000.0f;
	receiver.z = 100.0f;
	receiver.need = AssessTeammateAmmoNeed(kClassGrenadier, lowRpg, 1);

	ReceiverClaimTable claims;
	const char* why = nullptr;

	// Clean idle engineer triggers proactively.
	ProactiveEngineerGuardInput eng = ReadyEngineer();
	assert(SelectBestProactiveReceiver(eng, &receiver, 1, claims, 201, 50.0f, &why) == 0);
	assert(std::strcmp(why, "ok") == 0);

	// a) Blocked by enemyInSight / SKIRMISH_COMBAT / buildAssignCoverSprint / COVER / higher duty.
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.enemyInSight = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "enemy-in-sight") == 0);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.skirmishPhase = 2;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "skirmish-combat") == 0);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.combatEngaged = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.buildAssignCoverSprint = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "cover-sprint") == 0);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.coverScheduleActive = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "cover") == 0);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.higherEngineerDutyActive = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "higher-duty") == 0);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.supplyOnCooldown = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
	}
	{
		ProactiveEngineerGuardInput g = ReadyEngineer();
		g.hasHumanCommanderOrder = true;
		assert(SelectBestProactiveReceiver(g, &receiver, 1, claims, 201, 50.0f, &why) == -1);
	}

	// b) Blocked when an active friendly emp_eng_crate or built friendly Armory is nearby.
	{
		ProactiveReceiverCandidate withCrate = receiver;
		withCrate.hasNearbyFriendlyCrate = true;
		assert(SelectBestProactiveReceiver(eng, &withCrate, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "existing-crate") == 0);
	}
	{
		ProactiveReceiverCandidate withArmory = receiver;
		withArmory.hasNearbyFriendlyArmory = true;
		assert(SelectBestProactiveReceiver(eng, &withArmory, 1, claims, 201, 50.0f, &why) == -1);
		assert(std::strcmp(why, "existing-armory") == 0);
	}

	// Out of horizontal or vertical range is skipped.
	{
		ProactiveReceiverCandidate tooFar = receiver;
		tooFar.dist2D = kProactiveDropRange + 25.0f;
		assert(SelectBestProactiveReceiver(eng, &tooFar, 1, claims, 201, 50.0f, &why) == -1);
	}
	{
		ProactiveReceiverCandidate wrongFloor = receiver;
		wrongFloor.absDz = kProactiveMaxHeightDiff + 30.0f;
		assert(SelectBestProactiveReceiver(eng, &wrongFloor, 1, claims, 201, 50.0f, &why) == -1);
	}
}

static void testCentralClaimAndCooldownPreventsDuplicateDrops()
{
	const WeaponAmmoSample lowRpg[] = { { kAmmoRockets, 1 } };
	ProactiveReceiverCandidate p1;
	p1.receiverEntIndex = 5;
	p1.receiverUserId = 105;
	p1.isHuman = true;
	p1.dist2D = 250.0f;
	p1.x = 1000.0f;
	p1.y = 2000.0f;
	p1.z = 100.0f;
	p1.need = AssessTeammateAmmoNeed(kClassGrenadier, lowRpg, 1);

	// Second low-ammo teammate standing right next to p1 (within 380 HU spot dedup radius).
	ProactiveReceiverCandidate p2 = p1;
	p2.receiverEntIndex = 6;
	p2.receiverUserId = 106;
	p2.isHuman = false;
	p2.x = 1150.0f;
	p2.y = 2050.0f;

	ReceiverClaimTable claims;
	ProactiveEngineerGuardInput eng = ReadyEngineer();
	const char* why = nullptr;

	// Engineer 201 claims p1.
	assert(claims.TryClaim(p1.receiverUserId, p1.x, p1.y, p1.z, 201, 100.0f));

	// Second engineer (202) cannot claim p1 OR nearby p2 while 201 holds the active claim!
	assert(!claims.TryClaim(p1.receiverUserId, p1.x, p1.y, p1.z, 202, 101.0f));
	assert(!claims.TryClaim(p2.receiverUserId, p2.x, p2.y, p2.z, 202, 101.0f));
	assert(SelectBestProactiveReceiver(eng, &p1, 1, claims, 202, 101.0f, &why) == -1);
	assert(std::strcmp(why, "claimed-or-cooldown") == 0);
	assert(SelectBestProactiveReceiver(eng, &p2, 1, claims, 202, 101.0f, &why) == -1);

	// If 201 aborts without placing, releasing the claim allows 202 to take over cleanly.
	claims.ReleaseClaim(p1.receiverUserId, 201);
	assert(SelectBestProactiveReceiver(eng, &p1, 1, claims, 202, 102.0f, &why) == 0);
	assert(claims.TryClaim(p1.receiverUserId, p1.x, p1.y, p1.z, 202, 102.0f));

	// Once 202 places the crate, post-drop cooldown blocks BOTH engineers on p1 and nearby p2.
	claims.MarkPlaced(p1.receiverUserId, p1.x, p1.y, p1.z, 202, 104.0f);
	assert(SelectBestProactiveReceiver(eng, &p1, 1, claims, 201, 120.0f, &why) == -1);
	assert(SelectBestProactiveReceiver(eng, &p2, 1, claims, 201, 120.0f, &why) == -1);

	// After cooldown expires (104 + 35 = 139), proactive drop is allowed again.
	assert(SelectBestProactiveReceiver(eng, &p1, 1, claims, 201, 140.0f, &why) == 0);
}

static void testProactivePriorityAndAbortRules()
{
	// Human teammate with low ammo beats equally close bot teammate.
	const WeaponAmmoSample lowRifle[] = { { kAmmoRifle, 30 } };
	ProactiveReceiverCandidate both[2];
	both[0].receiverEntIndex = 6;
	both[0].receiverUserId = 206;
	both[0].isHuman = false;
	both[0].dist2D = 200.0f;
	both[0].need = AssessTeammateAmmoNeed(kClassRifleman, lowRifle, 1);

	both[1].receiverEntIndex = 7;
	both[1].receiverUserId = 207;
	both[1].isHuman = true;
	both[1].dist2D = 380.0f;
	both[1].need = AssessTeammateAmmoNeed(kClassRifleman, lowRifle, 1);

	ReceiverClaimTable claims;
	assert(SelectBestProactiveReceiver(ReadyEngineer(), both, 2, claims, 301, 10.0f) == 1);

	// Active proactive drop aborts cleanly when enemy appears, cover triggers, crate/armory spawns, or target moves away.
	const char* why = nullptr;
	assert(!ShouldAbortActiveProactiveDrop(false, false, false, 300.0f, false, false, 1, &why));
	assert(ShouldAbortActiveProactiveDrop(true, false, false, 300.0f, false, false, 1, &why));
	assert(std::strcmp(why, "proactive-enemy") == 0);
	assert(ShouldAbortActiveProactiveDrop(false, false, true, 300.0f, false, false, 3, &why));
	assert(std::strcmp(why, "proactive-cover") == 0);
	assert(ShouldAbortActiveProactiveDrop(false, false, false, 300.0f, true, false, 1, &why));
	assert(std::strcmp(why, "proactive-crate-exists") == 0);
	assert(ShouldAbortActiveProactiveDrop(false, false, false, 300.0f, false, true, 1, &why));
	assert(std::strcmp(why, "proactive-armory-exists") == 0);
	assert(ShouldAbortActiveProactiveDrop(false, false, false, 800.0f, false, false, 1, &why));
	assert(std::strcmp(why, "proactive-far") == 0);
}

int main()
{
	testHumanAmmoCallPicksNearestFreeEngineer();
	testAmmoNeedAssessmentAcrossClasses();
	testProactiveGuardsAndSuppressions();
	testCentralClaimAndCooldownPreventsDuplicateDrops();
	testProactivePriorityAndAbortRules();
	std::printf("bot_empires_ammo_resupply_test: all assertions passed\n");
	return 0;
}
