#include <cassert>
#include <cstdio>

#include "bot_empires_commander_vote.h"

namespace
{
using namespace EmpiresCommanderVote;

int CountCommands(const TeamVotePlan& plan, VoteCommand::Kind kind, int actorEnt = 0, int targetEnt = 0)
{
	int n = 0;
	for (int i = 0; i < plan.commandCount; ++i)
	{
		const VoteCommand& c = plan.commands[i];
		if (c.kind != kind)
			continue;
		if (actorEnt != 0 && c.actorEntIndex != actorEnt)
			continue;
		if (targetEnt != 0 && c.targetEntIndex != targetEnt)
			continue;
		++n;
	}
	return n;
}

PhaseState ActiveVotePhase(float now = 10.0f, float rem = 45.0f)
{
	PhaseState p;
	p.autoCommanderEnabled = true;
	p.voteFeatureEnabled = true;
	p.preferEngineer = true;
	p.phaseKnown = true;
	p.gamePhase = kGamePhaseVote;
	p.commanderExistsKnown = true;
	p.commanderExists = true;
	p.wantsCommandKnown = true;
	p.voteRemainingSec = rem;
	p.now = now;
	return p;
}

void TestNoHumanCandidateElectsSingleBotAndRateLimits()
{
	TeamVoteState state;
	PlayerInfo players[4] = {};
	// Human on team who has NOT opted in
	players[0] = { 1, 10, 1, true, false, false, false, false };
	// 3 bots: rifleman (uid 11), engineer (uid 12), engineer (uid 13)
	players[1] = { 2, 11, 1, false, false, false, false, false };
	players[2] = { 3, 12, 3, false, false, false, false, false };
	players[3] = { 4, 13, 3, false, false, false, false, false };

	// Tick 1: Engineer with lowest userid (ent=3, uid=12) opts in and all 3 bots vote for ent=3.
	TeamVotePlan p1 = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 4, state);
	assert(p1.voteActive);
	assert(!p1.humanHasPriority);
	assert(!p1.useWalkFallback);
	assert(p1.designatedBotEntIndex == 3);
	assert(CountCommands(p1, VoteCommand::Kind::OptIn) == 1);
	assert(CountCommands(p1, VoteCommand::Kind::OptIn, 3) == 1);
	assert(CountCommands(p1, VoteCommand::Kind::OptOut) == 0);
	assert(CountCommands(p1, VoteCommand::Kind::CastVote) == 3);
	assert(CountCommands(p1, VoteCommand::Kind::CastVote, 2, 3) == 1);
	assert(CountCommands(p1, VoteCommand::Kind::CastVote, 3, 3) == 1);
	assert(CountCommands(p1, VoteCommand::Kind::CastVote, 4, 3) == 1);
	// Human (ent=1) NEVER receives any bot command.
	assert(CountCommands(p1, VoteCommand::Kind::CastVote, 1) == 0);

	// Tick 2 (0.25 s later, before SendProp updates): rate-limited -> ZERO command spam!
	TeamVotePlan p2 = EvaluateTeamVote(ActiveVotePhase(10.25f), players, 4, state);
	assert(p2.voteActive);
	assert(p2.designatedBotEntIndex == 3);
	assert(p2.commandCount == 0);

	// Tick 3: SendProp now reports ent=3 wantsCommand=true -> still ZERO commands.
	players[2].wantsCommand = true;
	TeamVotePlan p3 = EvaluateTeamVote(ActiveVotePhase(15.0f), players, 4, state);
	assert(p3.designatedBotEntIndex == 3);
	assert(p3.commandCount == 0);

	// Tick 4: New bot (ent=5) joins later -> ONLY ent=5 casts a vote for ent=3; no duplicate OptIn.
	PlayerInfo players5[5] = { players[0], players[1], players[2], players[3], { 5, 14, 2, false, false, false, false, false } };
	TeamVotePlan p4 = EvaluateTeamVote(ActiveVotePhase(16.0f), players5, 5, state);
	assert(CountCommands(p4, VoteCommand::Kind::OptIn) == 0);
	assert(CountCommands(p4, VoteCommand::Kind::CastVote) == 1);
	assert(CountCommands(p4, VoteCommand::Kind::CastVote, 5, 3) == 1);
}

void TestHumanAppliesUpfrontGivesZeroBotCandidates()
{
	TeamVoteState state;
	PlayerInfo players[3] = {};
	players[0] = { 1, 10, 3, true, false, true, false, false }; // human opted in!
	players[1] = { 2, 11, 3, false, false, false, false, false };
	players[2] = { 3, 12, 1, false, false, false, false, false };

	TeamVotePlan plan = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 3, state);
	assert(plan.voteActive);
	assert(plan.humanHasPriority);
	assert(plan.designatedBotEntIndex == 0);
	assert(plan.commandCount == 0);
	assert(CountCommands(plan, VoteCommand::Kind::OptIn) == 0);
	assert(CountCommands(plan, VoteCommand::Kind::CastVote) == 0);
}

void TestHumanAppliesLaterForcesImmediateBotOptOut()
{
	TeamVoteState state;
	PlayerInfo players[3] = {};
	players[0] = { 1, 10, 1, true, false, false, false, false };
	players[1] = { 2, 11, 3, false, false, false, false, false };
	players[2] = { 3, 12, 1, false, false, false, false, false };

	// Initially no human wants command -> bot ent=2 opts in & gets 2 bot votes.
	TeamVotePlan p1 = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 3, state);
	assert(p1.designatedBotEntIndex == 2);
	assert(CountCommands(p1, VoteCommand::Kind::OptIn, 2) == 1);
	assert(CountCommands(p1, VoteCommand::Kind::CastVote) == 2);

	players[1].wantsCommand = true;
	// Now human applies later (0.25 s later)!
	players[0].wantsCommand = true;
	TeamVotePlan p2 = EvaluateTeamVote(ActiveVotePhase(10.25f), players, 3, state);
	assert(p2.voteActive);
	assert(p2.humanHasPriority);
	assert(p2.designatedBotEntIndex == 0);
	// Bot ent=2 MUST immediately emit OptOut (emp_commander_vote_drop_out),
	// and ZERO OptIn or CastVote commands are emitted!
	assert(CountCommands(p2, VoteCommand::Kind::OptOut, 2) == 1);
	assert(CountCommands(p2, VoteCommand::Kind::OptIn) == 0);
	assert(CountCommands(p2, VoteCommand::Kind::CastVote) == 0);

	// After game processes drop_out, bot wantsCommand becomes false -> zero commands.
	players[1].wantsCommand = false;
	TeamVotePlan p3 = EvaluateTeamVote(ActiveVotePhase(10.50f), players, 3, state);
	assert(p3.humanHasPriority);
	assert(p3.commandCount == 0);

	// If human later drops out again while voting is still open -> bot cleanly re-enters & re-votes.
	players[0].wantsCommand = false;
	TeamVotePlan p4 = EvaluateTeamVote(ActiveVotePhase(12.0f), players, 3, state);
	assert(!p4.humanHasPriority);
	assert(p4.designatedBotEntIndex == 2);
	assert(CountCommands(p4, VoteCommand::Kind::OptIn, 2) == 1);
	assert(CountCommands(p4, VoteCommand::Kind::CastVote) == 2);
}

void TestHumanAlreadyInCvOrUnreadableWantsCommandFailsSafe()
{
	TeamVoteState state;
	PlayerInfo players[2] = {};
	players[0] = { 1, 10, 1, true, false, false, false, true }; // in CV
	players[1] = { 2, 11, 3, false, false, false, false, false };

	TeamVotePlan p1 = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 2, state);
	assert(p1.humanHasPriority);
	assert(p1.designatedBotEntIndex == 0);
	assert(p1.commandCount == 0);

	// Unreadable m_bWantsCommand with human on team -> fail safe (human priority).
	players[0].inCommandVehicle = false;
	PhaseState unreadable = ActiveVotePhase(11.0f);
	unreadable.wantsCommandKnown = false;
	TeamVotePlan p2 = EvaluateTeamVote(unreadable, players, 2, state);
	assert(p2.humanHasPriority);
	assert(p2.designatedBotEntIndex == 0);
	assert(p2.commandCount == 0);
}

void TestVoteInactiveOrNoCvFallsBackToExistingPath()
{
	TeamVoteState state;
	PlayerInfo players[2] = {};
	players[0] = { 2, 11, 3, false, false, false, false, false };
	players[1] = { 3, 12, 1, false, false, false, false, false };

	// Case 1: Map without CV (m_bCommanderExists == 0, wait phase only).
	PhaseState noCv = ActiveVotePhase(10.0f);
	noCv.commanderExists = false;
	TeamVotePlan p1 = EvaluateTeamVote(noCv, players, 2, state);
	assert(!p1.voteActive);
	assert(p1.useWalkFallback);
	assert(p1.commandCount == 0);

	// Case 2: Match already live (GAME_PHASE_GAME == 4).
	PhaseState live = ActiveVotePhase(65.0f, 0.0f);
	live.gamePhase = 4;
	TeamVotePlan p2 = EvaluateTeamVote(live, players, 2, state);
	assert(!p2.voteActive);
	assert(p2.useWalkFallback);
	assert(p2.commandCount == 0);

	// Case 3: Vote timer expired (voteRemainingSec == 0).
	PhaseState expired = ActiveVotePhase(60.0f, 0.0f);
	TeamVotePlan p3 = EvaluateTeamVote(expired, players, 2, state);
	assert(!p3.voteActive);
	assert(p3.useWalkFallback);
	assert(p3.commandCount == 0);

	// Case 4: rcbot_empires_auto_commander turned off mid-vote -> bot drops out cleanly.
	TeamVotePlan pStart = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 2, state);
	assert(CountCommands(pStart, VoteCommand::Kind::OptIn, 2) == 1);
	players[0].wantsCommand = true;
	PhaseState disabled = ActiveVotePhase(11.0f);
	disabled.autoCommanderEnabled = false;
	TeamVotePlan pOff = EvaluateTeamVote(disabled, players, 2, state);
	assert(!pOff.voteActive);
	assert(pOff.useWalkFallback);
	assert(CountCommands(pOff, VoteCommand::Kind::OptOut, 2) == 1);
	// Case 5: Stub 1 s vote timer (rem <= 2 s) with no Engineer connected yet & preferEngineer=1 ->
	// do not lock a Rifleman into CV; fall back cleanly to walk-in selection.
	TeamVoteState stubState;
	PlayerInfo riflesOnly[2] = {
		{ 2, 11, 1, false, false, false, false, false },
		{ 3, 12, 1, false, false, false, false, false },
	};
	TeamVotePlan pStub = EvaluateTeamVote(ActiveVotePhase(1.0f, 0.9f), riflesOnly, 2, stubState);
	assert(pStub.useWalkFallback);
	assert(pStub.designatedBotEntIndex == 0);
	assert(pStub.commandCount == 0);
	// On a real vote timer (rem=15 s), Riflemen still opt in cleanly if no Engineer exists.
	TeamVotePlan pReal = EvaluateTeamVote(ActiveVotePhase(1.0f, 15.0f), riflesOnly, 2, stubState);
	assert(!pReal.useWalkFallback);
	assert(pReal.designatedBotEntIndex == 2);
	assert(CountCommands(pReal, VoteCommand::Kind::OptIn, 2) == 1);
}

void TestEngibotExcludedAndElectedAdoptionPredicate()
{
	TeamVoteState state;
	PlayerInfo players[2] = {};
	players[0] = { 2, 10, 3, false, true, false, false, false };  // EngiBot (must never run)
	players[1] = { 3, 11, 1, false, false, false, false, false }; // Normal bot

	TeamVotePlan p = EvaluateTeamVote(ActiveVotePhase(10.0f), players, 2, state);
	assert(p.designatedBotEntIndex == 3);
	assert(CountCommands(p, VoteCommand::Kind::OptIn, 3) == 1);
	assert(CountCommands(p, VoteCommand::Kind::CastVote, 2) == 0);
	assert(CountCommands(p, VoteCommand::Kind::CastVote, 3, 3) == 1);

	// Elected spawn adoption predicate:
	assert(ShouldAdoptElectedCommanderSeat(true, true, true, 0, 0));
	assert(!ShouldAdoptElectedCommanderSeat(false, true, true, 0, 0));
	assert(!ShouldAdoptElectedCommanderSeat(true, false, true, 0, 0));
	assert(!ShouldAdoptElectedCommanderSeat(true, true, false, 0, 0));
	assert(!ShouldAdoptElectedCommanderSeat(true, true, true, 4, 0));
	assert(!ShouldAdoptElectedCommanderSeat(true, true, true, 0, 1));
}
} // namespace

int main()
{
	TestNoHumanCandidateElectsSingleBotAndRateLimits();
	TestHumanAppliesUpfrontGivesZeroBotCandidates();
	TestHumanAppliesLaterForcesImmediateBotOptOut();
	TestHumanAlreadyInCvOrUnreadableWantsCommandFailsSafe();
	TestVoteInactiveOrNoCvFallsBackToExistingPath();
	TestEngibotExcludedAndElectedAdoptionPredicate();
	std::printf("bot_empires_commander_vote_test: ALL PASS\n");
	return 0;
}
