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

	if (g_failures == 0)
		std::printf("goal roam tests: PASS\n");
	return g_failures == 0 ? 0 : 1;
}
