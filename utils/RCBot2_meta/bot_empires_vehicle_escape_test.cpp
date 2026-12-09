// Offline unit tests for bot_empires_vehicle_escape.h (TODO 48 Stage 4: bounded local curved escape & backtracking).
#include "bot_empires_vehicle_escape.h"

#include <cmath>
#include <cstdio>

namespace
{
using namespace EmpiresVehicleEscape;

int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

void TestOpenTrailBacktracking()
{
	EscapeTrail trail;
	// Too slow or unsafe heading does not record.
	trail.RecordIfMoved(0.0f, 0.0f, 0.0f, 50.0f, true);
	trail.RecordIfMoved(0.0f, 0.0f, 0.0f, 250.0f, false);
	Expect(trail.count == 0, "ESC-1 slow or unsafe positions are ignored");

	// Healthy highway trail spaced >= 220 HU.
	trail.RecordIfMoved(0.0f, 0.0f, 0.0f, 250.0f, true);
	trail.RecordIfMoved(100.0f, 0.0f, 0.0f, 250.0f, true); // too close (<220)
	Expect(trail.count == 1, "ESC-2 close sample skipped");
	trail.RecordIfMoved(300.0f, 0.0f, 0.0f, 250.0f, true);
	trail.RecordIfMoved(600.0f, 0.0f, 0.0f, 250.0f, true);
	Expect(trail.count == 3, "ESC-3 spaced samples recorded");

	// Now stuck in a pocket at (720, 80): newest breadcrumb within 180..950 HU is (300, 0) [dist 427],
	// skipping (600, 0) because dist is only 144 HU (< 180 HU).
	float btX = 0.0f, btY = 0.0f;
	Expect(trail.PickBacktrackPoint(720.0f, 80.0f, btX, btY), "ESC-4 finds valid backtrack breadcrumb");
	Expect(std::fabs(btX - 300.0f) < 1.0f && std::fabs(btY) < 1.0f,
		"ESC-5 skips too-close breadcrumb and selects open road at (300, 0)");
}

void TestSelectBestEscapePlan()
{
	EscapeLegSpec cands[3];
	// Candidate 0: blocked forward pocket (< 110 HU) -> rejected.
	cands[0].forwardDir = 1.0f;
	cands[0].turnRateSign = 0.0f;
	cands[0].clearHU = 60.0f;
	cands[0].endX = 60.0f;
	cands[0].endY = 0.0f;
	cands[0].endHeadingDeg = 0.0f;

	// Candidate 1: short reverse away from backtrack with no follow-through.
	cands[1].forwardDir = -1.0f;
	cands[1].turnRateSign = -1.0f;
	cands[1].clearHU = 150.0f;
	cands[1].endX = -120.0f;
	cands[1].endY = 90.0f;
	cands[1].endHeadingDeg = -30.0f;

	// Candidate 2: reverse-left toward backtracked open road (-300, -100) + clear 2nd-step follow-through.
	cands[2].forwardDir = -1.0f;
	cands[2].turnRateSign = 1.0f;
	cands[2].clearHU = 240.0f;
	cands[2].endX = -200.0f;
	cands[2].endY = -90.0f;
	cands[2].endHeadingDeg = 35.0f;
	cands[2].hasFollowLeg = true;
	cands[2].followForwardClearHU = 220.0f;
	cands[2].followTurnSign = 1.0f;

	const EscapePlanChoice choice = SelectBestEscapePlan(0.0f, 0.0f, 45.0f, true, -300.0f, -100.0f, cands, 3);
	Expect(choice.valid && choice.bestIndex == 2,
		"ESC-6 selects 2-step curved escape heading toward backtracked open road");

	// All blocked -> invalid.
	cands[1].clearHU = 40.0f;
	cands[2].clearHU = 50.0f;
	const EscapePlanChoice none = SelectBestEscapePlan(0.0f, 0.0f, 45.0f, false, 0.0f, 0.0f, cands, 3);
	Expect(!none.valid, "ESC-7 returns invalid when all curved escape legs are blocked");
}

void TestTwoStepEscapeExecutionAndGuards()
{
	EscapeState st;
	EscapeLegSpec chosen;
	chosen.forwardDir = -1.0f;
	chosen.turnRateSign = 1.0f;
	chosen.clearHU = 240.0f;
	chosen.hasFollowLeg = true;
	chosen.followForwardClearHU = 220.0f;
	chosen.followTurnSign = 1.0f;

	StartEscape(st, chosen, 100.0f, 0.0f, 0.0f);
	Expect(st.active && st.stepIndex == 0, "ESC-8 starts on step 0 (reverse curved leg)");

	EscapeStepInput in;
	in.now = 100.5f;
	in.posX = -80.0f;
	in.posY = -20.0f;
	in.forwardSpeed = -120.0f;
	in.maxMove = 368.0f;
	in.allowed = true;
	in.activeDirSafe = true;
	in.activeArcClearHU = 180.0f;
	EscapeStepResult r = StepEscape(st, in);
	Expect(r.keepActive && !r.switchedToFollow && r.forwardMove < 0.0f && r.sideMove > 0.0f,
		"ESC-9 step 0 reverses with nose-left countersteer");

	// After backing 200 HU, transitions smoothly to step 1 (forward follow-through).
	in.now = 101.2f;
	in.posX = -195.0f;
	in.posY = -45.0f;
	in.forwardSpeed = -10.0f;
	r = StepEscape(st, in);
	Expect(r.keepActive && r.switchedToFollow && st.stepIndex == 1 && r.forwardMove > 0.0f && r.sideMove < 0.0f,
		"ESC-10 transitions to step 1 forward follow-through after gaining >= 190 HU");

	// Complete step 1 after advancing 200 HU forward.
	in.now = 102.3f;
	in.posX = -10.0f;
	in.posY = 55.0f;
	in.forwardSpeed = 140.0f;
	r = StepEscape(st, in);
	Expect(!r.keepActive && r.endReason == EscapeEndReason::COMPLETED && !st.active && st.cooldownUntil > 102.3f,
		"ESC-11 completes 2-step escape cleanly with cooldown");

	// Stall detection guard: < 22 HU move for 0.9 s -> STALLED.
	StartEscape(st, chosen, 120.0f, 0.0f, 0.0f);
	in.now = 120.9f;
	in.posX = 5.0f;
	in.posY = 0.0f;
	in.forwardSpeed = 0.0f;
	r = StepEscape(st, in);
	Expect(!r.keepActive && r.endReason == EscapeEndReason::STALLED,
		"ESC-12 stalls cleanly after 0.85 s without >= 22 HU progress");
}
} // namespace

int main()
{
	TestOpenTrailBacktracking();
	TestSelectBestEscapePlan();
	TestTwoStepEscapeExecutionAndGuards();
	if (g_failures != 0)
		return 1;
	std::printf("vehicle escape tests passed\n");
	return 0;
}
