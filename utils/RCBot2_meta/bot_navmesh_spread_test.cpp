// Offline unit tests for bot_navmesh_spread.h (Playtest 10.12. infantry march spread).
#include "bot_navmesh_spread.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace RCBotNavSpread;

namespace
{
int g_failures = 0;

void Check(bool ok, const char* what)
{
	if (!ok)
	{
		std::printf("FAIL %s\n", what);
		++g_failures;
	}
}
} // namespace

int main()
{
	// 1. Consecutive bots get distinct well-spaced lane preferences across [-1, +1].
	const float p1 = InfantryLanePreference(1);
	const float p2 = InfantryLanePreference(2);
	const float p3 = InfantryLanePreference(3);
	const float p4 = InfantryLanePreference(4);
	const float p5 = InfantryLanePreference(5);
	Check(p1 == 0.0f && p2 < -0.5f && p3 > 0.5f && p4 < 0.0f && p5 > 0.0f,
		"SPREAD-1 first 5 bots fan out center / far-left / far-right / mid-left / mid-right");
	Check(InfantryLanePreference(0) == 0.0f && InfantryLanePreference(-3) == 0.0f,
		"SPREAD-2 non-positive botId produces zero bias");

	// 2. Short routes (< 500 HU) disable corridor spread so local steps/cover moves stay exact.
	const InfantrySpreadContext shortCtx = BuildInfantrySpreadContext(0.0f, 0.0f, 350.0f, 0.0f, 2);
	Check(!shortCtx.active, "SPREAD-3 short route (< 500 HU) leaves corridor spread inactive");

	// 3. Long corridor (like emp_rainbowroad along +X): bot 2 prefers negative Y, bot 3 positive Y.
	const InfantrySpreadContext leftBot = BuildInfantrySpreadContext(0.0f, 0.0f, 10000.0f, 0.0f, 2);
	const InfantrySpreadContext rightBot = BuildInfantrySpreadContext(0.0f, 0.0f, 10000.0f, 0.0f, 3);
	Check(leftBot.active && rightBot.active, "SPREAD-4 long corridor activates spread");
	Check(ComputeInfantryCorridorSpreadPenalty(leftBot, 100.0f, 0.0f, 200.0f) == 0.0f,
		"SPREAD-5 start fade margin (< 250 HU) pays zero penalty");
	Check(ComputeInfantryCorridorSpreadPenalty(leftBot, 9850.0f, 0.0f, 200.0f) == 0.0f,
		"SPREAD-6 goal fade margin (< 250 HU) pays zero penalty");

	const float leftOnLeft = ComputeInfantryCorridorSpreadPenalty(leftBot, 5000.0f, -250.0f, 200.0f);
	const float leftOnCenter = ComputeInfantryCorridorSpreadPenalty(leftBot, 5000.0f, 0.0f, 200.0f);
	const float rightOnRight = ComputeInfantryCorridorSpreadPenalty(rightBot, 5000.0f, +250.0f, 200.0f);
	const float rightOnCenter = ComputeInfantryCorridorSpreadPenalty(rightBot, 5000.0f, 0.0f, 200.0f);
	Check(leftOnLeft < leftOnCenter && rightOnRight < rightOnCenter,
		"SPREAD-7 bots prefer parallel navmesh columns matching their lateral lane");
	// Penalty is capped <= 14% of segment distance so bots never detour around walls.
	const float extremePen = ComputeInfantryCorridorSpreadPenalty(leftBot, 5000.0f, +5000.0f, 200.0f);
	Check(extremePen <= 200.0f * kCrossTrackMaxFracOfSeg + 0.01f,
		"SPREAD-8 extreme lateral distance penalty stays capped at <= 14% of segment");

	// 4. Wide portal spread collapses to 0 on narrow doorways and preserves >= 48 HU edge clearance.
	Check(ComputeWidePortalSpreadOffset(0.95f, 40.0f) == 0.0f,
		"SPREAD-9 narrow doorway (halfWidth 40) gets zero portal offset");
	Check(ComputeWidePortalSpreadOffset(0.95f, 71.0f) == 0.0f,
		"SPREAD-10 portal below 72 HU half-width gets zero offset");
	const float wideOff = ComputeWidePortalSpreadOffset(0.95f, 240.0f);
	Check(wideOff > 100.0f && wideOff <= 240.0f - kWidePortalEdgeMarginHU,
		"SPREAD-11 wide portal spreads strongly while keeping >= 48 HU edge margin");
	const float medOff = ComputeWidePortalSpreadOffset(-0.95f, 90.0f);
	Check(medOff < -20.0f && std::fabs(medOff) <= 90.0f - kWidePortalEdgeMarginHU + 0.01f,
		"SPREAD-12 medium portal (halfWidth 90) clamps safely to 42 HU (48 HU from edge)");

	if (g_failures != 0)
	{
		std::printf("bot_navmesh_spread_test: %d FAILURE(S)\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("bot_navmesh_spread_test: ALL PASS\n");
	return EXIT_SUCCESS;
}
