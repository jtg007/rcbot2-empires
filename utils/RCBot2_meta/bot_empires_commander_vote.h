#pragma once

// SDK-free pre-round Commander Voting contract for Empires (Etappe F1, Commit 2).
//
// Verified against Empires server_srv.so:
//   - Active vote phase: DT_EmpParams::m_iGamePhase == 2 (GAME_PHASE_VOTE),
//     DT_EmpParams::m_bCommanderExists == 1 (CV map, not plain wait phase),
//     and m_flCommanderVoteEnd > curtime.
//   - Candidate status: DT_PlayerResource::m_bWantsCommand[entIndex] (4-byte int
//     array on emp_player_manager, portable across Linux & Windows).
//   - Game-DLL ConCommands (dispatched via helpers->ClientCommand for bots):
//       * emp_commander_vote_add_in             -> sets WantsCommand = 1
//       * emp_commander_vote_drop_out           -> clears WantsCommand = 0 AND
//         calls CEmpParams::RemoveCommanderVotes(entIndex), resetting all team
//         votes pointing to that player back to -1.
//       * emp_commander_vote <ent_index>        -> 1-based player entity index;
//         overwrites voter's choice on the same team.
//   - Vote winner gets CEmpPlayer+0x1448 = 1 in EndCommanderVote(), and
//     CEmpPlayer::Spawn() automatically seats them straight into CV seat 1
//     (m_bCommander = 1, m_bInCommanderInterface = 1).
//
// Sacred Rule (100% Human Priority):
//   If ANY human on the team wants command, is already commander / inside CV,
//   or holds human priority (or m_bWantsCommand cannot be read while a human
//   is on the team), ZERO bots opt in, any previously opted-in bot drops out
//   immediately, and bots NEVER vote against a human applicant.

namespace EmpiresCommanderVote
{
constexpr int kGamePhaseVote = 2;
constexpr int kClassEngineer = 3;
constexpr int kMaxTeamPlayers = 64;
constexpr float kOptInRetryCooldownSec = 1.5f;
constexpr float kOptOutRetryCooldownSec = 0.5f;
constexpr float kVoteCastCooldownSec = 2.0f;
constexpr float kMinVoteRemainingForNonPreferredSec = 2.0f;

struct PlayerInfo
{
	int entIndex = 0;         // 1-based player entity index (1..maxClients)
	int userId = 0;           // deterministic tie-breaker (lowest preferred)
	int classId = -1;         // 0=Scout, 1=Rifle, 2=Grenadier, 3=Engineer, -1=unknown
	bool isHuman = false;
	bool isEngibot = false;
	bool wantsCommand = false; // DT_PlayerResource::m_bWantsCommand[entIndex] != 0
	bool isCommander = false;  // CEmpPlayer::m_bCommander
	bool inCommandVehicle = false;
};

struct PhaseState
{
	bool autoCommanderEnabled = false; // rcbot_empires_auto_commander
	bool voteFeatureEnabled = true;    // rcbot_empires_commander_vote
	bool preferEngineer = true;        // rcbot_empires_commander_engineer
	bool phaseKnown = false;
	int gamePhase = 0;                 // 2 == GAME_PHASE_VOTE
	bool commanderExistsKnown = false;
	bool commanderExists = false;      // DT_EmpParams::m_bCommanderExists
	bool wantsCommandKnown = true;     // false if DT_PlayerResource::m_bWantsCommand unreadable
	float voteRemainingSec = 0.0f;
	bool humanHoldoffActive = false;   // e.g. comm-vote-out holdoff
	float now = 0.0f;                  // gpGlobals->curtime
};

struct BotVoteRecord
{
	int entIndex = 0;
	int userId = 0;
	int votedForEntIndex = 0;
	float lastVoteAt = -100.0f;
};

struct TeamVoteState
{
	int designatedEntIndex = 0;
	int designatedUserId = 0;
	bool localOptedIn = false;
	float lastOptInAt = -100.0f;
	float lastOptOutAt = -100.0f;
	int lastOptOutEntIndex = 0;
	int botVoteCount = 0;
	BotVoteRecord botVotes[kMaxTeamPlayers];

	void Reset()
	{
		designatedEntIndex = 0;
		designatedUserId = 0;
		localOptedIn = false;
		lastOptInAt = -100.0f;
		lastOptOutAt = -100.0f;
		lastOptOutEntIndex = 0;
		botVoteCount = 0;
	}
};

struct VoteCommand
{
	enum class Kind : int
	{
		None = 0,
		OptIn,    // emp_commander_vote_add_in
		OptOut,   // emp_commander_vote_drop_out
		CastVote  // emp_commander_vote <targetEntIndex>
	};

	Kind kind = Kind::None;
	int actorEntIndex = 0;
	int targetEntIndex = 0;
};

struct TeamVotePlan
{
	bool voteActive = false;
	bool humanHasPriority = false;
	bool useWalkFallback = false;
	int designatedBotEntIndex = 0;
	int commandCount = 0;
	VoteCommand commands[kMaxTeamPlayers * 2 + 4];

	void AddCommand(VoteCommand::Kind kind, int actorEntIndex, int targetEntIndex = 0)
	{
		constexpr int kCap = kMaxTeamPlayers * 2 + 4;
		if (commandCount >= kCap || actorEntIndex <= 0)
			return;
		VoteCommand& cmd = commands[commandCount++];
		cmd.kind = kind;
		cmd.actorEntIndex = actorEntIndex;
		cmd.targetEntIndex = targetEntIndex;
	}
};

inline bool IsActiveCommanderVotePhase(const PhaseState& phase)
{
	return phase.phaseKnown &&
		phase.gamePhase == kGamePhaseVote &&
		phase.commanderExistsKnown &&
		phase.commanderExists &&
		phase.voteRemainingSec > 0.0f;
}

inline bool CooldownReady(float now, float lastAt, float cooldownSec)
{
	return lastAt < -50.0f || now < lastAt || (now - lastAt) >= cooldownSec;
}

inline int FindPlayerIndexByEnt(const PlayerInfo* players, int playerCount, int entIndex)
{
	if (players == nullptr || entIndex <= 0)
		return -1;
	for (int i = 0; i < playerCount; ++i)
	{
		if (players[i].entIndex == entIndex)
			return i;
	}
	return -1;
}

inline bool IsEligibleBotCandidate(const PlayerInfo& p)
{
	return !p.isHuman && !p.isEngibot && p.entIndex > 0;
}

inline bool MatchesClassPreference(const PlayerInfo& p, bool preferEngineer)
{
	if (preferEngineer)
		return p.classId == kClassEngineer;
	return p.classId >= 0 && p.classId != kClassEngineer;
}

inline bool CandidateBetterThan(const PlayerInfo& a, const PlayerInfo& b, bool preferEngineer)
{
	const bool aPref = MatchesClassPreference(a, preferEngineer);
	const bool bPref = MatchesClassPreference(b, preferEngineer);
	if (aPref != bPref)
		return aPref;
	if (a.userId != b.userId)
		return a.userId < b.userId;
	return a.entIndex < b.entIndex;
}

// Deterministic designated bot candidate selection (mirrors commanderSeatCandidate):
// prefers Engineer (lowest userid) when preferEngineer is true, else non-Engineer,
// falling back to any eligible team bot. Keeps the current designated bot sticky
// unless it disconnected/switched or a class-preferred bot joined while it lacked
// that class preference.
inline int PickDesignatedBotCandidate(
	const PlayerInfo* players,
	int playerCount,
	bool preferEngineer,
	const TeamVoteState& state)
{
	if (players == nullptr || playerCount <= 0)
		return -1;

	int bestIdx = -1;
	for (int i = 0; i < playerCount; ++i)
	{
		if (!IsEligibleBotCandidate(players[i]))
			continue;
		if (bestIdx < 0 || CandidateBetterThan(players[i], players[bestIdx], preferEngineer))
			bestIdx = i;
	}
	if (bestIdx < 0)
		return -1;

	if (state.designatedEntIndex > 0)
	{
		const int stickyIdx = FindPlayerIndexByEnt(players, playerCount, state.designatedEntIndex);
		if (stickyIdx >= 0 &&
			IsEligibleBotCandidate(players[stickyIdx]) &&
			players[stickyIdx].userId == state.designatedUserId)
		{
			const bool stickyPref = MatchesClassPreference(players[stickyIdx], preferEngineer);
			const bool bestPref = MatchesClassPreference(players[bestIdx], preferEngineer);
			if (stickyPref || !bestPref)
				return stickyIdx;
		}
	}
	return bestIdx;
}

inline BotVoteRecord* FindOrAddBotVoteRecord(TeamVoteState& state, int entIndex, int userId)
{
	for (int i = 0; i < state.botVoteCount; ++i)
	{
		if (state.botVotes[i].entIndex == entIndex)
		{
			if (state.botVotes[i].userId != userId)
			{
				state.botVotes[i].userId = userId;
				state.botVotes[i].votedForEntIndex = 0;
				state.botVotes[i].lastVoteAt = -100.0f;
			}
			return &state.botVotes[i];
		}
	}
	if (state.botVoteCount >= kMaxTeamPlayers)
		return nullptr;
	BotVoteRecord& rec = state.botVotes[state.botVoteCount++];
	rec = BotVoteRecord();
	rec.entIndex = entIndex;
	rec.userId = userId;
	return &rec;
}

inline void EmitBotOptOuts(
	const PlayerInfo* players,
	int playerCount,
	float now,
	TeamVoteState& state,
	TeamVotePlan& plan)
{
	if (players == nullptr || playerCount <= 0)
		return;

	for (int i = 0; i < playerCount; ++i)
	{
		const PlayerInfo& p = players[i];
		if (!IsEligibleBotCandidate(p))
			continue;
		const bool trackedOptedIn = state.localOptedIn &&
			p.entIndex == state.designatedEntIndex &&
			p.userId == state.designatedUserId;
		if (!p.wantsCommand && !trackedOptedIn)
			continue;

		// Immediate opt-out on first transition from opted-in; short retry cooldown
		// only if the game's SendProp still reads wantsCommand == 1 on subsequent ticks.
		const bool firstDrop = trackedOptedIn || state.lastOptOutEntIndex != p.entIndex;
		if (firstDrop || CooldownReady(now, state.lastOptOutAt, kOptOutRetryCooldownSec))
		{
			plan.AddCommand(VoteCommand::Kind::OptOut, p.entIndex);
			state.lastOptOutAt = now;
			state.lastOptOutEntIndex = p.entIndex;
		}
	}
}

inline TeamVotePlan EvaluateTeamVote(
	const PhaseState& phase,
	const PlayerInfo* players,
	int playerCount,
	TeamVoteState& state)
{
	TeamVotePlan plan;
	const bool activePhase = IsActiveCommanderVotePhase(phase);

	if (!activePhase)
	{
		plan.voteActive = false;
		plan.useWalkFallback = true;
		state.Reset();
		return plan;
	}

	if (!phase.autoCommanderEnabled || !phase.voteFeatureEnabled)
	{
		plan.voteActive = false;
		plan.useWalkFallback = true;
		// If auto-commander or vote feature was turned off mid-vote, drop any bot candidacy.
		EmitBotOptOuts(players, playerCount, phase.now, state, plan);
		state.designatedEntIndex = 0;
		state.designatedUserId = 0;
		state.localOptedIn = false;
		state.botVoteCount = 0;
		return plan;
	}

	plan.voteActive = true;

	// Sacred Rule: 100% Human Priority.
	bool humanPresent = false;
	bool humanPriority = phase.humanHoldoffActive;
	if (players != nullptr)
	{
		for (int i = 0; i < playerCount; ++i)
		{
			const PlayerInfo& p = players[i];
			if (!p.isHuman)
				continue;
			humanPresent = true;
			if (p.wantsCommand || p.isCommander || p.inCommandVehicle)
			{
				humanPriority = true;
				break;
			}
		}
	}
	// Fail-safe: if a human is on the team and m_bWantsCommand could not be read,
	// never opt a bot in blindly.
	if (humanPresent && !phase.wantsCommandKnown)
		humanPriority = true;

	if (humanPriority)
	{
		plan.humanHasPriority = true;
		plan.designatedBotEntIndex = 0;
		EmitBotOptOuts(players, playerCount, phase.now, state, plan);
		state.designatedEntIndex = 0;
		state.designatedUserId = 0;
		state.localOptedIn = false;
		state.botVoteCount = 0;
		return plan;
	}

	// No human applicant on this team: designate exactly ONE bot candidate and
	// have team bots vote deterministically for that candidate.
	const int chosenIdx = PickDesignatedBotCandidate(players, playerCount, phase.preferEngineer, state);
	if (chosenIdx < 0)
	{
		state.designatedEntIndex = 0;
		state.designatedUserId = 0;
		state.localOptedIn = false;
		state.botVoteCount = 0;
		return plan;
	}

	const PlayerInfo& chosen = players[chosenIdx];
	// On servers with voting effectively disabled (e.g. emp_sv_vote_commander_time 1),
	// do not rush a non-preferred class into the CV with <= 2 s left before an Engineer
	// has even connected; fall back cleanly to the normal walk-in seat selection.
	if (phase.preferEngineer &&
		!MatchesClassPreference(chosen, true) &&
		!state.localOptedIn &&
		phase.voteRemainingSec <= kMinVoteRemainingForNonPreferredSec)
	{
		plan.useWalkFallback = true;
		return plan;
	}
	plan.designatedBotEntIndex = chosen.entIndex;

	// If another bot is opted in (or we switched candidate), opt those others out first.
	const bool switchedCandidate = (state.designatedEntIndex > 0 &&
		(state.designatedEntIndex != chosen.entIndex || state.designatedUserId != chosen.userId));
	for (int i = 0; i < playerCount; ++i)
	{
		const PlayerInfo& p = players[i];
		if (!IsEligibleBotCandidate(p) || p.entIndex == chosen.entIndex)
			continue;
		const bool wasPrevious = switchedCandidate && state.localOptedIn &&
			p.entIndex == state.designatedEntIndex && p.userId == state.designatedUserId;
		if (p.wantsCommand || wasPrevious)
		{
			if (wasPrevious || state.lastOptOutEntIndex != p.entIndex ||
				CooldownReady(phase.now, state.lastOptOutAt, kOptOutRetryCooldownSec))
			{
				plan.AddCommand(VoteCommand::Kind::OptOut, p.entIndex);
				state.lastOptOutAt = phase.now;
				state.lastOptOutEntIndex = p.entIndex;
			}
		}
	}

	if (switchedCandidate)
	{
		state.localOptedIn = false;
		state.lastOptInAt = -100.0f;
		state.botVoteCount = 0;
	}

	// Opt in the designated bot (rate-limited until DT_PlayerResource reflects wantsCommand=1).
	state.designatedEntIndex = chosen.entIndex;
	state.designatedUserId = chosen.userId;
	if (!chosen.wantsCommand)
	{
		if (!state.localOptedIn || CooldownReady(phase.now, state.lastOptInAt, kOptInRetryCooldownSec))
		{
			plan.AddCommand(VoteCommand::Kind::OptIn, chosen.entIndex);
			state.localOptedIn = true;
			state.lastOptInAt = phase.now;
		}
	}
	else
	{
		state.localOptedIn = true;
	}

	// Deterministically cast each team bot's vote for the designated candidate once
	// (re-casting only if the designated candidate changes, never spamming every tick).
	for (int i = 0; i < playerCount; ++i)
	{
		const PlayerInfo& voter = players[i];
		if (!IsEligibleBotCandidate(voter))
			continue;
		BotVoteRecord* rec = FindOrAddBotVoteRecord(state, voter.entIndex, voter.userId);
		if (rec == nullptr)
			continue;
		if (rec->votedForEntIndex == chosen.entIndex)
			continue;
		if (!CooldownReady(phase.now, rec->lastVoteAt, kVoteCastCooldownSec))
			continue;
		plan.AddCommand(VoteCommand::Kind::CastVote, voter.entIndex, chosen.entIndex);
		rec->votedForEntIndex = chosen.entIndex;
		rec->lastVoteAt = phase.now;
	}

	return plan;
}

// Pure predicate for adopting an elected bot commander who spawned directly into the CV
// (CEmpPlayer::Spawn -> m_bCommander == 1 while m_commanderEntry.stage == 0).
inline bool ShouldAdoptElectedCommanderSeat(
	bool alive,
	bool isCommanderFlag,
	bool teamCvFound,
	int commanderEntryStage,
	int commanderBuildStage)
{
	return alive && isCommanderFlag && teamCvFound &&
		commanderEntryStage == 0 && commanderBuildStage == 0;
}

} // namespace EmpiresCommanderVote
