#include "bot_empires_squad_join.h"

#include <cassert>

using namespace RCBotEmpiresSquadJoin;

int main()
{
	Input input;
	input.unassignedBots = 2;
	input.currentUserId = input.lowestUnassignedUserId = 10;
	assert(Select(input).squadId == 1); // SQJOIN-01

	input.squads = { { 1, 4, false } };
	assert(Select(input).squadId == 1); // SQJOIN-02
	input.squads = { { 1, 5, false } };
	assert(Select(input).squadId == 2); // SQJOIN-03
	input.squads.push_back({ 2, 5, false });
	assert(Select(input).squadId == 3); // SQJOIN-04
	input.squads = { { 2, 5, false }, { 1, 3, false } };
	assert(Select(input).squadId == 1); // SQJOIN-05, deterministic order
	input.squads = { { 1, 5, false } };
	assert(Select(input).squadId != 1); // SQJOIN-06
	input.squads = { { 1, 5, false }, { 2, 4, false } };
	assert(Select(input).squadId == 2); // SQJOIN-07 refreshed state
	input.squads = { { 1, 5, false }, { 2, 5, false } };
	assert(Select(input).squadId == 3); // SQJOIN-08 isolated input snapshot
	input.squads = { { 4, 4, false }, { 2, 5, false } };
	assert(Select(input).squadId == 4); // SQJOIN-09 stable ordering
	input.ownSquad = 2;
	assert(Select(input).status == Status::ALREADY_ASSIGNED); // SQJOIN-10
	input.ownSquad = 0;
	input.attempts = kMaximumJoinAttempts;
	assert(Select(input).status == Status::NO_CANDIDATE); // SQJOIN-11
	assert(input.squads.size() == 2 && input.squads[0].id == 4); // SQJOIN-12

	Input wait;
	wait.unassignedBots = 1;
	assert(Select(wait).status == Status::WAIT_FOR_PEER);
	Input human;
	human.squads = { { 1, 5, true } };
	assert(Select(human).squadId == 2);

	// TODO 32 lane squads: 4 free bots -> squads of 2, so the third bot opens squad 2.
	assert(LaneSquadSize(4) == 2 && LaneSquadSize(5) == 3 && LaneSquadSize(6) == 2 && LaneSquadSize(10) == 4);
	assert(LaneSquadSize(15) == 5 && LaneSquadSize(2) == 2); // SQJOIN-13 sizes
	assert(LaneSquadSize(15, true) == 4 && LaneSquadSize(12, true) == 4 && LaneSquadSize(4, true) == 2); // human-present cap 4
	Input lane;
	lane.targetSize = LaneSquadSize(4);
	lane.squads = { { 1, 2, false } };
	assert(Select(lane).squadId == 2); // SQJOIN-14 full lane squad -> next squad
	lane.squads = { { 1, 2, false }, { 2, 1, false } };
	assert(Select(lane).squadId == 2); // SQJOIN-15 fills the second lane squad
	// Playtest 06.12.: with a human on the server, bots cap squads at 4 even if targetSize==5.
	Input humanServer;
	humanServer.humanPresent = true;
	humanServer.targetSize = 5;
	humanServer.squads = { { 1, 4, false } };
	assert(Select(humanServer).status == Status::JOIN && Select(humanServer).squadId == 2);
	humanServer.squads = { { 1, 4, false }, { 2, 3, false } };
	assert(Select(humanServer).status == Status::JOIN && Select(humanServer).squadId == 2);

	// Wave 2: pure bot squad prefers Engineer on lead; human squad never hands lead to a bot.
	assert(ShouldBotEngineerTakeLead(false, 3, 1));  // SQJOIN-16 engineer takes lead from rifleman
	assert(!ShouldBotEngineerTakeLead(false, 3, 3)); // already engineer
	assert(!ShouldBotEngineerTakeLead(false, 1, 2)); // rifleman does not displace grenadier
	assert(!ShouldBotEngineerTakeLead(true, 3, 1));  // human in squad -> never bot lead
	return 0;
}
