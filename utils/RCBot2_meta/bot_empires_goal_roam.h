// goal-roam pick/drop rules shared by pick and goal tick (SDK-free, unit test:
// scripts/run_goal_roam_tests.sh).
//
// Palmbay 20261128-145417: the sector-hold fallback built a DEFEND goal on the director goal entity
// (flag 131), which the enemy owned. The goal tick dropped it at once (point-lost) and the next think
// picked it again: NF scout #4 made ~650 navmesh plans a minute for 3 minutes, server lag p99 871 ms.
// Same pattern as the older entity-gone loop (palmbay 20261121-154453, 18249 picks).
#ifndef BOT_EMPIRES_GOAL_ROAM_H
#define BOT_EMPIRES_GOAL_ROAM_H

namespace EmpiresGoalRoam
{

// The goal tick drops a DEFEND goal on a flag with this rule; the pick must not offer such a flag.
inline bool DefendPointLost(bool ownerKnown, int owner, int team)
{
	return ownerKnown && owner != team;
}

// Sector-hold fallback: the director goal entity may be any goal (an enemy flag to push, a resource).
// As a DEFEND goal a flag counts only while the tick would keep it.
inline bool SectorHoldEntityUsable(bool isCapPoint, bool ownerKnown, int owner, int team)
{
	return !isCapPoint || !DefendPointLost(ownerKnown, owner, team);
}

// A goal dropped right after its pick (the target was never valid) waits before the next pick,
// doubling while it repeats, so any drop reason the pick does not foresee cannot loop every think.
constexpr float kQuickDropWindow = 1.0f;  // drop within this many seconds of the pick
constexpr float kQuickDropBaseDelay = 2.0f;
constexpr float kQuickDropMaxDelay = 10.0f;

// quickDrops: consecutive quick drops before this one (updated). Returns the wait before the next
// pick, 0 for a goal that ran longer (resets the streak).
inline float QuickDropDelay(float secondsSincePick, int& quickDrops)
{
	if (secondsSincePick > kQuickDropWindow)
	{
		quickDrops = 0;
		return 0.0f;
	}
	float delay = kQuickDropBaseDelay;
	for (int i = 0; i < quickDrops && delay < kQuickDropMaxDelay; ++i)
		delay *= 2.0f;
	if (quickDrops < 16)
		++quickDrops;
	return delay < kQuickDropMaxDelay ? delay : kQuickDropMaxDelay;
}

// Capture hold progress escalation (coast 20261128-230321: BE #11 stood 2x30 s at dist 125-148
// outside the flag trigger without capturing). After kCaptureHoldNudgeSec with no progress and
// > kCaptureHoldCloseDist from the anchor, step directly onto the flag; after kCaptureHoldGiveUpSec
// more with still no progress, end the hold early instead of standing idle for 30 s.
constexpr float kCaptureHoldNudgeSec = 5.0f;
constexpr float kCaptureHoldGiveUpSec = 6.0f;
constexpr float kCaptureHoldCloseDist = 40.0f;

enum CaptureHoldAction
{
	CAPTURE_HOLD_WAIT = 0,
	CAPTURE_HOLD_NUDGE_CLOSER,
	CAPTURE_HOLD_END_STALLED
};

struct CaptureHoldTracker
{
	float lastProgressAt = 0.0f;
	int lastProgress = -1;
	bool nudged = false;

	void Start(float now, int progress)
	{
		lastProgressAt = now;
		lastProgress = progress;
		nudged = false;
	}
};

inline CaptureHoldAction TickCaptureHoldProgress(CaptureHoldTracker& tr, float now,
	bool progressKnown, int progress, float dist2D)
{
	if (!progressKnown)
		return CAPTURE_HOLD_WAIT;
	if (tr.lastProgress < 0)
	{
		tr.lastProgress = progress;
		tr.lastProgressAt = now;
		return CAPTURE_HOLD_WAIT;
	}
	if (progress != tr.lastProgress)
	{
		tr.lastProgress = progress;
		tr.lastProgressAt = now;
		return CAPTURE_HOLD_WAIT;
	}
	const float stalled = now - tr.lastProgressAt;
	if (!tr.nudged)
	{
		if (stalled >= kCaptureHoldNudgeSec && dist2D > kCaptureHoldCloseDist)
		{
			tr.nudged = true;
			tr.lastProgressAt = now;
			return CAPTURE_HOLD_NUDGE_CLOSER;
		}
		if (stalled >= kCaptureHoldNudgeSec + kCaptureHoldGiveUpSec)
			return CAPTURE_HOLD_END_STALLED;
		return CAPTURE_HOLD_WAIT;
	}
	if (stalled >= kCaptureHoldGiveUpSec)
		return CAPTURE_HOLD_END_STALLED;
	return CAPTURE_HOLD_WAIT;
}

} // namespace EmpiresGoalRoam

#endif
