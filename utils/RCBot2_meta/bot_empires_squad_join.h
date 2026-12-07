#ifndef __RCBOT_EMPIRES_SQUAD_JOIN_H__
#define __RCBOT_EMPIRES_SQUAD_JOIN_H__

#include <algorithm>
#include <vector>

namespace RCBotEmpiresSquadJoin
{
	// Empires release notes specify a five-player limit per squad. Membership
	// observations come from m_iSquad; no maximum squad ID is exposed by the
	// current game/SDK interface.
	static const int kEmpiresSquadCapacity = 5;
	static const int kHumanPresentSquadCapacity = 4; // leave 1 slot free when any human is on the server
	static const int kMaximumJoinAttempts = 3;

	struct SquadObservation
	{
		int id = 0;
		int members = 0;
		bool humanOwned = false;
	};

	enum class Status
	{
		JOIN,
		ALREADY_ASSIGNED,
		WAIT_FOR_PEER,
		NO_CANDIDATE
	};

	struct Input
	{
		int ownSquad = 0;
		int attempts = 0;
		int unassignedBots = 0;
		int lowestUnassignedUserId = 0;
		int currentUserId = 0;
		int targetSize = kEmpiresSquadCapacity; // TODO 32: fill a bot squad only up to this size
		bool humanPresent = false; // playtest 06.12.: cap bot squads at 4 when a human is on the server
		std::vector<SquadObservation> squads;
	};

	// TODO 32 (user 29.11.: why are the bots not in squads?): bots filled one squad up to 5, so a team with 4-5
	// free bots had a single squad and no lanes. One squad per lane instead: 4-5 free bots -> 2 squads, from
	// 6 -> 3, each at most 5 (or 4 when a human is on the server) and at least 2.
	inline int LaneSquadSize(int freeBots, bool humanPresent = false)
	{
		const int cap = humanPresent ? kHumanPresentSquadCapacity : kEmpiresSquadCapacity;
		const int squads = freeBots >= 6 ? 3 : (freeBots >= 4 ? 2 : 1);
		int size = (freeBots + squads - 1) / squads;
		if (size < 2)
			size = 2;
		if (size > cap)
			size = cap;
		return size;
	}

	struct Result
	{
		Status status = Status::NO_CANDIDATE;
		int squadId = 0;
	};

	inline Result Select(const Input& input)
	{
		if (input.ownSquad > 0)
			return { Status::ALREADY_ASSIGNED, 0 };
		if (input.attempts >= kMaximumJoinAttempts)
			return { Status::NO_CANDIDATE, 0 };

		std::vector<SquadObservation> squads = input.squads;
		std::sort(squads.begin(), squads.end(),
			[](const SquadObservation& a, const SquadObservation& b)
			{
				return a.id < b.id;
			});

		const int cap = input.humanPresent ? kHumanPresentSquadCapacity : kEmpiresSquadCapacity;
		const int maxFill = (std::min)(input.targetSize, cap);
		int highestSquadId = 0;
		for (const SquadObservation& squad : squads)
		{
			if (squad.id <= 0)
				continue;
			highestSquadId = (std::max)(highestSquadId, squad.id);
			if (!squad.humanOwned && squad.members < maxFill)
				return { Status::JOIN, squad.id };
		}

		if (highestSquadId == 0)
		{
			if (input.unassignedBots < 2 || input.currentUserId <= 0 ||
				input.currentUserId != input.lowestUnassignedUserId)
			{
				return { Status::WAIT_FOR_PEER, 0 };
			}
			return { Status::JOIN, 1 };
		}

		// Empires only permits the next squad after the previous one exists.
		// The next sequential ID is derived from live team membership, without
		// imposing an undocumented maximum ID.
		return { Status::JOIN, highestSquadId + 1 };
	}

	// Wave 2: in a pure bot squad, an Engineer (classId == 3) takes squad lead (pos 0)
	// so Heal Aura and Squad Revive stay active on the leader; if a human is present,
	// the human always outranks all bots.
	inline bool ShouldBotEngineerTakeLead(bool squadHasHuman, int candidateClassId, int currentLeaderClassId)
	{
		if (squadHasHuman)
			return false;
		return candidateClassId == 3 && currentLeaderClassId != 3;
	}
}

#endif
