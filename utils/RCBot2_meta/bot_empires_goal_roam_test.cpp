#include "bot_empires_goal_roam.h"

#include <cstdio>

using namespace EmpiresGoalRoam;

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

constexpr int kNF = 2;
constexpr int kBE = 3;
constexpr int kNeutral = 1;

// Replays palmbay 145417: think every 0.1 s; when idle and the pick time has come the bot picks the
// sector-hold goal; the next goal tick drops it when the defend rule says point-lost. Returns picks.
int SimulateSectorHold(bool fixPick, bool guard, int flagOwner, float seconds)
{
	int picks = 0;
	int quickDrops = 0;
	bool active = false;
	float pickedAt = 0.0f;
	float nextPick = 0.0f;
	for (float now = 0.0f; now < seconds; now += 0.1f)
	{
		if (active)
		{
			if (DefendPointLost(true, flagOwner, kNF))
			{
				active = false;
				nextPick = guard ? now + QuickDropDelay(now - pickedAt, quickDrops) : now;
			}
			continue;
		}
		if (now < nextPick)
			continue;
		if (fixPick && !SectorHoldEntityUsable(true, true, flagOwner, kNF))
		{
			nextPick = now + 5.0f; // goal-roam none: kNavGoalNoneRetry
			continue;
		}
		active = true;
		pickedAt = now;
		++picks;
	}
	return picks;
}
} // namespace

int main()
{
	Expect(DefendPointLost(true, kBE, kNF), "enemy flag is lost");
	Expect(DefendPointLost(true, kNeutral, kNF), "neutral flag is lost");
	Expect(!DefendPointLost(true, kNF, kNF), "own flag is kept");
	Expect(!DefendPointLost(false, kBE, kNF), "unknown owner is kept");

	Expect(!SectorHoldEntityUsable(true, true, kBE, kNF), "sector hold: no enemy flag");
	Expect(!SectorHoldEntityUsable(true, true, kNeutral, kNF), "sector hold: no neutral flag");
	Expect(SectorHoldEntityUsable(true, true, kNF, kNF), "sector hold: own flag ok");
	Expect(SectorHoldEntityUsable(false, true, kBE, kNF), "sector hold: resource/building entity ok");

	int streak = 0;
	Expect(QuickDropDelay(0.1f, streak) == 2.0f && streak == 1, "first quick drop waits 2 s");
	Expect(QuickDropDelay(0.1f, streak) == 4.0f, "second quick drop waits 4 s");
	Expect(QuickDropDelay(0.1f, streak) == 8.0f, "third quick drop waits 8 s");
	Expect(QuickDropDelay(0.1f, streak) == 10.0f, "capped at 10 s");
	Expect(QuickDropDelay(0.1f, streak) == 10.0f, "stays capped");
	Expect(QuickDropDelay(20.0f, streak) == 0.0f && streak == 0, "a goal that ran resets the streak");
	Expect(QuickDropDelay(1.5f, streak) == 0.0f, "drop after the window: no wait");

	// The loop as in the match: 180 s with the enemy holding the flag.
	const int legacy = SimulateSectorHold(false, false, kBE, 180.0f);
	const int pickOnly = SimulateSectorHold(true, false, kBE, 180.0f);
	const int guardOnly = SimulateSectorHold(false, true, kBE, 180.0f);
	const int both = SimulateSectorHold(true, true, kBE, 180.0f);
	std::printf("sector-hold picks in 180 s: legacy=%d pick-fix=%d guard=%d both=%d\n", legacy, pickOnly, guardOnly, both);
	Expect(legacy > 500, "legacy rule reproduces the loop");
	Expect(pickOnly == 0, "pick fix: the enemy flag is never picked");
	Expect(guardOnly <= 20, "guard alone: other drop reasons cannot loop every think");
	Expect(both == 0, "both: no picks");
	Expect(SimulateSectorHold(true, true, kNF, 180.0f) == 1, "own flag: one pick, kept");

	// Capture hold progress watchdog: nudge closer after 5 s with no progress, end after +6 s.
	{
		CaptureHoldTracker tr;
		tr.Start(10.0f, 0);
		Expect(TickCaptureHoldProgress(tr, 14.0f, true, 0, 125.0f) == CAPTURE_HOLD_WAIT,
			"capture hold waits before 5 s");
		Expect(TickCaptureHoldProgress(tr, 15.1f, true, 0, 125.0f) == CAPTURE_HOLD_NUDGE_CLOSER,
			"capture hold nudges closer at 5 s when far from pole");
		Expect(TickCaptureHoldProgress(tr, 18.0f, true, 0, 20.0f) == CAPTURE_HOLD_WAIT,
			"capture hold waits after nudge");
		Expect(TickCaptureHoldProgress(tr, 21.2f, true, 0, 20.0f) == CAPTURE_HOLD_END_STALLED,
			"capture hold ends after +6 s still stalled");

		CaptureHoldTracker moving;
		moving.Start(10.0f, 0);
		Expect(TickCaptureHoldProgress(moving, 14.0f, true, 25, 100.0f) == CAPTURE_HOLD_WAIT,
			"progress resets stall timer");
		Expect(TickCaptureHoldProgress(moving, 18.5f, true, 25, 100.0f) == CAPTURE_HOLD_WAIT,
			"no nudge within 5 s of last progress");
		Expect(TickCaptureHoldProgress(moving, 22.0f, false, -1, 100.0f) == CAPTURE_HOLD_WAIT,
			"unknown progress never ends hold early");

		CaptureHoldTracker closeStuck;
		closeStuck.Start(10.0f, 50);
		Expect(TickCaptureHoldProgress(closeStuck, 15.5f, true, 50, 20.0f) == CAPTURE_HOLD_WAIT,
			"already close to pole: no pointless nudge");
		Expect(TickCaptureHoldProgress(closeStuck, 21.1f, true, 50, 20.0f) == CAPTURE_HOLD_END_STALLED,
			"already close and stalled 11 s: end hold");

		// Regression (emp_coast 20261209-133436 #5): stage-1 nudge queues a walk schedule;
		// the hold MUST stay alive while nudging instead of dropping and re-picking infinitely.
		Expect(KeepCaptureHoldAlive(true, true, true, false),
			"capture hold active when schedule is empty");
		Expect(!KeepCaptureHoldAlive(true, false, true, false),
			"non-nudged hold yields when another schedule is active");
		Expect(KeepCaptureHoldAlive(true, false, true, true),
			"nudged capture hold stays alive while nudge walk schedule runs");
		Expect(!KeepCaptureHoldAlive(false, false, true, true),
			"expired capture hold ends even if nudged");
		Expect(!KeepCaptureHoldAlive(true, false, false, true),
			"non-capture hold does not stay alive with active schedule");
	}

	// TODO 5.16 (AP 6): Gate-aware escalating no-path backoff & team gated-flag suppression.
	{
		Expect(NoPathBackoffSeconds(1) == 60.0f, "1st no-path avoid = 60 s");
		Expect(NoPathBackoffSeconds(2) == 120.0f, "2nd no-path avoid = 120 s");
		Expect(NoPathBackoffSeconds(3) == 240.0f, "3rd no-path avoid = 240 s");
		Expect(NoPathBackoffSeconds(4) == 300.0f, "4th no-path avoid caps at 300 s");
		Expect(NoPathAvoidStillActive(100.0f, 200.0f, true, 7u, 7u),
			"no-path avoid stays active while blockGen unchanged");
		Expect(!NoPathAvoidStillActive(100.0f, 200.0f, true, 7u, 8u),
			"no-path avoid clears immediately when blockGen changes (DMZ gate opened)");
		Expect(NoPathAvoidStillActive(100.0f, 200.0f, false, 7u, 8u),
			"non-no-path avoid ignores blockGen change");

		TeamGatedFlagMemory gf;
		Expect(!gf.RecordNoPath(241, 5u, 10.0f) && !gf.IsBlocked(241, 5u, 10.0f),
			"single no-path does not block flag team-wide yet");
		Expect(gf.RecordNoPath(241, 5u, 12.0f) && gf.IsBlocked(241, 5u, 15.0f),
			"2nd no-path at same blockGen marks flag gated team-wide");
		Expect(!gf.IsBlocked(241, 6u, 15.0f),
			"opening a gate (blockGen 5->6) unblocks team gated flag immediately");
		Expect(!gf.IsBlocked(241, 5u, 260.0f),
			"gated flag expires after 240 s");
	}

	// Opening squad split: re-route roam goal when Team Director assigns a different valid flank target.
	{
		Expect(ShouldReassignToDirectorGoal(false, 169, 3.5f, 8000.0f, 193, true),
			"reassigns after >= 3 s when director gives a different valid flank target");
		Expect(!ShouldReassignToDirectorGoal(false, 169, 1.5f, 8000.0f, 193, true),
			"does not reassign within < 3 s (prevents quick-drop / oscillation)");
		Expect(!ShouldReassignToDirectorGoal(false, 169, 5.0f, 450.0f, 193, true),
			"does not pull bot off a goal it is already within 600 HU of");
		Expect(!ShouldReassignToDirectorGoal(true, 169, 5.0f, 8000.0f, 193, true),
			"never interrupts REPAIR or DEFEND goal");
		Expect(!ShouldReassignToDirectorGoal(false, 193, 5.0f, 8000.0f, 193, true),
			"does not reassign when already heading to director entity");
		Expect(!ShouldReassignToDirectorGoal(false, 169, 5.0f, 8000.0f, 193, false),
			"does not reassign when director entity is invalid/avoided");
	}

	// TODO 71 (Wave 2): Bunker-flag discipline (scout-hide disabled < 400 HU, flag capturer < 500 HU
	// protected from distant refinery alerts unless BASE_SIEGE).
	{
		Expect(ShouldAllowScoutHide(true, false, false),
			"TODO71-1 scout-hide allowed in cover far from uncaptured flag");
		Expect(!ShouldAllowScoutHide(true, false, true),
			"TODO71-2 scout-hide disabled within < 400 HU of uncaptured enemy/neutral flag");
		Expect(!ShouldAllowScoutHide(true, true, false),
			"TODO71-3 scout-hide disabled with close enemy in sight");
		Expect(ShouldProtectFlagCapturerFromAlert(true, false, true, 5200.0f),
			"TODO71-4 bot at/in enemy flag (< 500 HU) ignores distant refinery alert (> 1500 HU)");
		Expect(!ShouldProtectFlagCapturerFromAlert(true, true, true, 5200.0f),
			"TODO71-5 BASE_SIEGE still overrides flag capturer protection");
		Expect(!ShouldProtectFlagCapturerFromAlert(true, false, true, 1200.0f),
			"TODO71-6 nearby refinery alert (<= 1500 HU) is not suppressed");
		Expect(!ShouldProtectFlagCapturerFromAlert(true, false, false, 5200.0f),
			"TODO71-7 non-refinery core alert is not suppressed");
	}

	// TODO 72 (Wave 2): Goal-hold resume memory after brief tactical interruptions (hurt-cover/revive/heal).
	{
		Expect(IsTransientGoalDropReason("hurt-cover") && IsTransientGoalDropReason("revive") &&
			IsTransientGoalDropReason("heal") && IsTransientGoalDropReason("skirmish"),
			"TODO72-1 transient tactical drop reasons trigger goal resume memory");
		Expect(!IsTransientGoalDropReason("died") && !IsTransientGoalDropReason("captured-by-team") &&
			!IsTransientGoalDropReason("entity-gone"),
			"TODO72-2 terminal drop reasons do not save stale resume memory");
		Expect(ShouldResumeInterruptedGoal(169, 1, 110.0f, 120.0f, true, false),
			"TODO72-3 resumes valid saved objective within 20 s memory window");
		Expect(!ShouldResumeInterruptedGoal(169, 1, 125.0f, 120.0f, true, false),
			"TODO72-4 expired resume memory is ignored");
		Expect(!ShouldResumeInterruptedGoal(169, 1, 110.0f, 120.0f, false, false),
			"TODO72-5 invalid/captured saved objective is not resumed");
		Expect(!ShouldResumeInterruptedGoal(169, 1, 110.0f, 120.0f, true, true),
			"TODO72-6 urgent defense/repair override takes priority over saved resume goal");
	}

	// Playtest 10.12.: 1-flag defend-share cap + lane-scoped engineer roam repair.
	{
		// On a 1-flag map (owned=1, total=1), passive defend share is capped to <= 30% of unassigned bots.
		int passiveDefenders = 0;
		for (int rank = 0; rank < 10; ++rank)
		{
			if (ShouldBotDefendOwnedFlag(false, false, false, true, 5000.0f, 1, 1, rank, 10))
				++passiveDefenders;
		}
		Expect(passiveDefenders <= 3 && passiveDefenders >= 2,
			"PT1012-1 1-flag map caps passive flag defenders to <= 30% instead of 100%");
		Expect(!ShouldBotDefendOwnedFlag(false, false, true, false, 5000.0f, 1, 1, 0, 10),
			"PT1012-2 bot with other active TeamDirector goal never gets hijacked by passive flag defend");
		Expect(!ShouldBotDefendOwnedFlag(false, true, false, true, 9000.0f, 1, 1, 0, 10),
			"PT1012-3 field engineer > 2000 HU away does not walk cross-map for passive flag defend");
		Expect(ShouldBotDefendOwnedFlag(true, false, true, true, 6000.0f, 1, 1, 5, 10),
			"PT1012-4 active capture alarm still alerts same-flank defenders");
		Expect(!ShouldBotDefendOwnedFlag(true, false, true, false, 9000.0f, 1, 1, 5, 10),
			"PT1012-5 active capture alarm does not pull opposite-flank squad from 9000 HU");

		// Engineer roam repair keeps lane engineers on their own sector/flank.
		Expect(ShouldEngineerRoamRepairBuilding(true, 1, 1, 8000.0f, false, 9000.0f, 5000.0f),
			"PT1012-6 lane engineer repairs buildings on its own flank");
		Expect(!ShouldEngineerRoamRepairBuilding(true, 1, 2, 13700.0f, false, 14000.0f, 6000.0f),
			"PT1012-7 lane engineer skips 13,700 HU opposite-flank turret repair");
		Expect(ShouldEngineerRoamRepairBuilding(true, 1, 2, 2800.0f, false, 8000.0f, 7000.0f),
			"PT1012-8 lane engineer still repairs close nearby buildings <= 4000 HU");
		Expect(ShouldEngineerRoamRepairBuilding(false, 0, 2, 13700.0f, false, 14000.0f, 6000.0f),
			"PT1012-9 unassigned engineer keeps full map repair coverage");
	}

	// Palmbay blocker 2A: sector-hold fallback respects no-path avoid table.
	{
		Expect(ShouldEmitSectorHoldFallback(true, false),
			"PB-2A-1 usable non-avoided sector-hold entity emits DEFEND fallback");
		Expect(!ShouldEmitSectorHoldFallback(true, true),
			"PB-2A-2 avoided sector-hold entity is suppressed to prevent 56x no-path loop");
		Expect(!ShouldEmitSectorHoldFallback(false, false),
			"PB-2A-3 unusable sector-hold entity does not emit fallback");
	}

	if (g_failures == 0)
		std::printf("goal roam tests: PASS\n");
	return g_failures == 0 ? 0 : 1;
}
