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

// Keep an active capture-hold alive while a stage-1 nudge navigation walks the bot closer
// to the flag pole; otherwise the queued nudge schedule makes m_pSchedules->isEmpty() false
// on the very next tick, wiping holdUntil and triggering an infinite 0.0 s re-pick loop.
inline bool KeepCaptureHoldAlive(bool holdActive, bool scheduleEmpty,
	bool arrivedAtCapture, bool captureNudged)
{
	return holdActive && (scheduleEmpty || (arrivedAtCapture && captureNudged));
}

// TODO 5.16 (AP 6): Gate-aware escalating no-path avoid (emp_dmz_b1 closed func_movelinear gates).
// Doubles avoid cooldown on repeated instant no-path failures (60 -> 120 -> 240 -> 300 s),
// and expires immediately whenever RCBotNavMesh::BlockGeneration() changes (gate opened).
constexpr float kNoPathBaseAvoid = 60.0f;
constexpr float kNoPathMaxAvoid = 300.0f;
constexpr float kTeamGatedFlagSeconds = 240.0f;
constexpr int kTeamGatedFlagThreshold = 2;

// Re-route an active goal-roam walk when the Team Director assigns a different valid flank/push
// target (e.g. a bot spawned before squads split and picked a single center flag, then 2 s later
// the director split Squad A -> nearest ref A and Squad B -> nearest ref B).
// Guards prevent oscillation and quick-drop loops:
// - Never interrupt REPAIR or DEFEND goals.
// - Never pull a bot off a point it is already within kDirectorReassignKeepNearDist (600 HU) of.
// - Require >= kDirectorReassignMinAge (3.0 s) on the old goal (> kQuickDropWindow).
constexpr float kDirectorReassignMinAge = 3.0f;
constexpr float kDirectorReassignKeepNearDist = 600.0f;

inline bool ShouldReassignToDirectorGoal(bool isRepairOrDefend, int currentEntity,
	float secondsSincePick, float distToCurrentGoal, int directorEntity,
	bool directorEntityValidCandidate)
{
	if (isRepairOrDefend)
		return false;
	if (directorEntity <= 0 || directorEntity == currentEntity || !directorEntityValidCandidate)
		return false;
	if (secondsSincePick < kDirectorReassignMinAge)
		return false;
	if (distToCurrentGoal < kDirectorReassignKeepNearDist)
		return false;
	return true;
}
constexpr int kMaxTeamGatedFlags = 8;

inline float NoPathBackoffSeconds(int consecutiveNoPath)
{
	float sec = kNoPathBaseAvoid;
	for (int i = 1; i < consecutiveNoPath && sec < kNoPathMaxAvoid; ++i)
		sec *= 2.0f;
	return sec < kNoPathMaxAvoid ? sec : kNoPathMaxAvoid;
}

inline bool NoPathAvoidStillActive(float now, float until, bool resetOnBlockGen,
	unsigned savedBlockGen, unsigned curBlockGen)
{
	if (until <= now)
		return false;
	if (resetOnBlockGen && savedBlockGen != curBlockGen)
		return false;
	return true;
}

struct TeamGatedFlagSlot
{
	int entity = -1;
	int noPathCount = 0;
	unsigned blockGen = 0u;
	float expiresAt = 0.0f;
};

struct TeamGatedFlagMemory
{
	TeamGatedFlagSlot slots[kMaxTeamGatedFlags];

	void Reset()
	{
		for (TeamGatedFlagSlot& s : slots)
			s = TeamGatedFlagSlot();
	}

	bool RecordNoPath(int entity, unsigned blockGen, float now)
	{
		if (entity <= 0)
			return false;
		TeamGatedFlagSlot* target = nullptr;
		for (TeamGatedFlagSlot& s : slots)
		{
			if (s.entity == entity)
			{
				target = &s;
				break;
			}
		}
		if (target == nullptr)
		{
			for (TeamGatedFlagSlot& s : slots)
			{
				if (s.entity <= 0 || s.expiresAt <= now || s.blockGen != blockGen)
				{
					target = &s;
					break;
				}
			}
		}
		if (target == nullptr)
		{
			target = &slots[0];
			for (TeamGatedFlagSlot& s : slots)
				if (s.expiresAt < target->expiresAt)
					target = &s;
		}
		if (target->entity != entity || target->blockGen != blockGen || target->expiresAt <= now)
		{
			target->entity = entity;
			target->blockGen = blockGen;
			target->noPathCount = 1;
		}
		else if (target->noPathCount < 16)
		{
			++target->noPathCount;
		}
		target->expiresAt = now + kTeamGatedFlagSeconds;
		return target->noPathCount == kTeamGatedFlagThreshold;
	}

	bool IsBlocked(int entity, unsigned blockGen, float now) const
	{
		if (entity <= 0)
			return false;
		for (const TeamGatedFlagSlot& s : slots)
		{
			if (s.entity == entity && s.blockGen == blockGen && s.expiresAt > now &&
				s.noPathCount >= kTeamGatedFlagThreshold)
				return true;
		}
		return false;
	}
};

} // namespace EmpiresGoalRoam

#endif
