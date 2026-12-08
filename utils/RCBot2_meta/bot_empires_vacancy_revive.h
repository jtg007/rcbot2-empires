#ifndef __RCBOT_EMPIRES_VACANCY_REVIVE_H__
#define __RCBOT_EMPIRES_VACANCY_REVIVE_H__

#include <cstdint>
#include <vector>

namespace RCBotEmpiresVacancyRevive
{
	// Verified Mass Revive cost table, indexed by eligible dead count.
	// Lookup clamps at 4+ targets. Mirrors the server table {4,6,8,10}.
	inline int ReviveCostForTargets(const int deadCount)
	{
		if (deadCount <= 1)
			return 4;
		if (deadCount == 2)
			return 6;
		if (deadCount == 3)
			return 8;
		return 10;
	}

	// One squad member as seen through public state. Liveness is data, not
	// a gate: the dead position-0 holder is the vacancy signal.
	struct VacancyMember
	{
		int userId = -1;
		int team = -1;
		int squad = -1;
		int position = -1;
		bool positionKnown = false;
		bool connected = false;
		bool alive = false;
		bool isEngineer = false;
		// Controlled means an RCBot we drive (as opposed to human or
		// uncontrolled). Only controlled members participate.
		bool controlled = false;
	};

	enum class VacancyEligibility : std::uint8_t
	{
		ELIGIBLE = 0,
		LIVING_LEADER,
		NO_POSITION_ZERO,
		LEADER_ONLY_DEAD,
		INSUFFICIENT_BALANCE,
		BALANCE_UNKNOWN,
		NO_ENGINEER,
		UNCONTROLLED_LEADER
	};

	struct VacancyEvaluation
	{
		VacancyEligibility eligibility =
			VacancyEligibility::LIVING_LEADER;
		int originalLeaderUserId = -1;
		int engineerUserId = -1;
		int engineerPosition = -1;
		// Expected post-promotion Revive targets: the displaced dead
		// leader (whose flag promotion clears) plus other eligible dead
		// members. The Engineer candidate is never a target.
		int expectedReviveCount = 0;
		int requiredCost = 0;
		int balanceBefore = -1;
	};

	// Evaluates one team's one squad snapshot. Never starts anything; the
	// caller owns vacancy-identity consumption and transaction lifetime.
	// Collection order is irrelevant: selection is deterministic.
	inline VacancyEvaluation EvaluateVacancyRevive(
		const std::vector<VacancyMember>& members, const int team,
		const int squad, const bool balanceKnown, const int balance)
	{
		VacancyEvaluation result;
		const VacancyMember* leader = nullptr;
		for (std::vector<VacancyMember>::const_iterator it =
			members.begin(); it != members.end(); ++it)
		{
			if (!it->connected || it->team != team ||
				it->squad != squad || !it->positionKnown ||
				it->position != 0)
				continue;
			// Any uncontrolled (human) position-0 leader always takes precedence so a bot
			// can never treat a human-led squad as bot-owned even on tie-breaks.
			if (leader == nullptr ||
				(!it->controlled && leader->controlled) ||
				(it->controlled == leader->controlled && it->userId < leader->userId))
				leader = &(*it);
		}
		if (leader == nullptr)
		{
			result.eligibility = VacancyEligibility::NO_POSITION_ZERO;
			return result;
		}
		if (leader->alive)
		{
			result.eligibility = VacancyEligibility::LIVING_LEADER;
			return result;
		}
		if (!leader->controlled)
		{
			result.eligibility =
				VacancyEligibility::UNCONTROLLED_LEADER;
			return result;
		}
		result.originalLeaderUserId = leader->userId;

		// Engineer candidate: living, controlled, connected, same squad,
		// known position, not position 0. Lowest position wins; userid
		// breaks ties. No utility scoring.
		const VacancyMember* engineer = nullptr;
		for (std::vector<VacancyMember>::const_iterator it =
			members.begin(); it != members.end(); ++it)
		{
			if (!it->connected || !it->controlled || !it->alive ||
				!it->isEngineer || it->team != team ||
				it->squad != squad || !it->positionKnown ||
				it->position == 0)
				continue;
			if (engineer == nullptr ||
				it->position < engineer->position ||
				(it->position == engineer->position &&
				it->userId < engineer->userId))
				engineer = &(*it);
		}
		if (engineer == nullptr)
		{
			result.eligibility = VacancyEligibility::NO_ENGINEER;
			return result;
		}
		result.engineerUserId = engineer->userId;
		result.engineerPosition = engineer->position;

		// Other eligible dead members: connected, same squad, dead,
		// neither the leader nor the Engineer candidate.
		int otherDead = 0;
		for (std::vector<VacancyMember>::const_iterator it =
			members.begin(); it != members.end(); ++it)
		{
			if (!it->connected || it->alive || it->team != team ||
				it->squad != squad)
				continue;
			if (it->userId == leader->userId ||
				it->userId == engineer->userId)
				continue;
			++otherDead;
		}
		if (otherDead < 1)
		{
			result.eligibility =
				VacancyEligibility::LEADER_ONLY_DEAD;
			return result;
		}
		result.expectedReviveCount = 1 + otherDead;
		result.requiredCost =
			ReviveCostForTargets(result.expectedReviveCount);
		if (!balanceKnown)
		{
			result.eligibility = VacancyEligibility::BALANCE_UNKNOWN;
			return result;
		}
		result.balanceBefore = balance;
		if (balance < result.requiredCost)
		{
			result.eligibility =
				VacancyEligibility::INSUFFICIENT_BALANCE;
			return result;
		}
		result.eligibility = VacancyEligibility::ELIGIBLE;
		return result;
	}

	// Deterministic driver election: exactly the lowest userid among
	// living connected controlled members of the squad drives. Every
	// observer computes the same driver without communication.
	inline bool IsVacancyReviveDriver(const int ownUserId,
		const int lowestLivingControlledMemberUserId)
	{
		return ownUserId > 0 && ownUserId ==
			lowestLivingControlledMemberUserId;
	}

	// Leader-vacancy identity: one intervention per distinct leader
	// death epoch, NOT per squad-goal generation. The epoch is the dead
	// original leader's own CBot recovery life generation
	// (CBot::getRecoveryLifeGeneration, bumped in spawnInit): it is
	// constant while the leader stays dead, advances exactly when the
	// leader returns to life, and never moves for RCBot-side elected
	// leader changes or squad-goal state changes. That is why two
	// genuinely separate deaths stay independent even when the
	// squad-goal generation never moves (notably the steady -1 of
	// goal-less squads), while repeated evaluation of one standing
	// death stays consumed. Epoch 0 means the leader never spawned,
	// hence no vacancy epoch exists.
	struct VacancyIdentity
	{
		int team = -1;
		int squad = -1;
		int originalLeaderUserId = -1;
		unsigned long long leaderLifeEpoch = 0;
	};

	inline bool ValidVacancyIdentity(const VacancyIdentity& identity)
	{
		return identity.team > 0 && identity.squad > 0 &&
			identity.originalLeaderUserId > 0 &&
			identity.leaderLifeEpoch != 0;
	}

	inline bool SameVacancyIdentity(const VacancyIdentity& a,
		const VacancyIdentity& b)
	{
		return a.team == b.team && a.squad == b.squad &&
			a.originalLeaderUserId == b.originalLeaderUserId &&
			a.leaderLifeEpoch == b.leaderLifeEpoch;
	}

	// Bounded consumed-vacancy set. Pure logic, no globals: the live
	// driver owns one instance. Oldest entries fall out once full;
	// capacity only bounds memory, never the identity contract.
	class VacancyConsumedIdentities
	{
	public:
		static const int kCapacity = 8;

		bool IsConsumed(const VacancyIdentity& identity) const
		{
			if (!ValidVacancyIdentity(identity))
				return false;
			for (int i = 0; i < m_used; ++i)
			{
				if (SameVacancyIdentity(m_slots[i], identity))
					return true;
			}
			return false;
		}

		void Consume(const VacancyIdentity& identity)
		{
			if (!ValidVacancyIdentity(identity) ||
				IsConsumed(identity))
				return;
			m_slots[m_next] = identity;
			m_next = (m_next + 1) % kCapacity;
			if (m_used < kCapacity)
				++m_used;
		}

		int Size() const
		{
			return m_used;
		}

	private:
		VacancyIdentity m_slots[kCapacity];
		int m_next = 0;
		int m_used = 0;
	};

	enum class VacancyPhase : std::uint8_t
	{
		IDLE = 0,
		PROMOTING,
		REVIVING,
		RESTORING,
		COMPLETE,
		ABORTED
	};

	// Bounded Revive verification window in driver passes. Revive applies
	// server-side synchronously, so a handful of passes is ample; expiry
	// concludes failure without any wall-clock.
	static const int kVacancyReviveVerifyPasses = 10;

	// Native per-player client-command flood gate, verified in
	// server_srv.so: ClientCommand entry drops any command while
	// curtime < [player+0x1534], and every processed command re-arms
	// [player+0x1534] = curtime + 2.0 (rodata float at 0x950348).
	// The Revive activation therefore closes the Engineer's gate, and a
	// restore issued by the Engineer inside the window is silently
	// eaten. The driver honors the verified 2.0s constant plus margin
	// before requesting restore. This bounds an async native round
	// trip; attempt uniqueness stays state-based.
	static const float kVacancyCommandFloodSettleSeconds = 3.0f;

	// True when a restore may be submitted now. reviveSettledTime is the
	// time Revive spend was OBSERVED (so execution provably happened at
	// or before it); negative means no Revive was issued, hence no gate.
	inline bool RestoreGateOpen(const float now,
		const float reviveSettledTime)
	{
		if (reviveSettledTime < 0.0f)
			return true;
		return now - reviveSettledTime >=
			kVacancyCommandFloodSettleSeconds;
	}

	// Pure phase-step helpers keep the live machine honest and testable.
	// Promotion outcome comes from the actuation primitive's readback.
	inline VacancyPhase PhaseAfterPromotion(const bool confirmed)
	{
		return confirmed ? VacancyPhase::REVIVING :
			VacancyPhase::ABORTED;
	}

	// Spend gate evaluated immediately before activation with ACTUAL
	// current numbers, never the pre-promotion expectation.
	inline bool ShouldSpendRevive(const bool engineerAlive,
		const bool engineerAtZero, const int actualDeadTargets,
		const bool balanceKnown, const int balance)
	{
		if (!engineerAlive || !engineerAtZero)
			return false;
		if (actualDeadTargets < 2)
			return false;
		if (!balanceKnown)
			return false;
		return balance >= ReviveCostForTargets(actualDeadTargets);
	}

	// After the single Revive attempt: restore the original leader only
	// when they are alive; never hand leadership to a corpse while a
	// living leader exists.
	inline bool ShouldRestoreLeader(const bool originalAlive)
	{
		return originalAlive;
	}

	// Unambiguous log kind tags separating Squad-Leader Mass-Revive (emp_menu_command 48 1)
	// from Engineer-Tool Revive (emp_revive).
	inline const char* SquadReviveLogTag() { return "squad-revive"; }
	inline const char* EngineerToolReviveLogTag() { return "engineer-tool"; }

	// Strict Engineer-Tool revive reach: real kit/melee distance (85-90 HU 3D),
	// valid vertical offset, and clear line of sight.
	constexpr float kEngineerToolReviveMaxDist3D = 88.0f;
	constexpr float kEngineerToolReviveMaxHeightDiff = 56.0f;
	constexpr float kEngineerToolReviveRetrySeconds = 1.5f;

	inline bool IsWithinEngineerToolReviveReach(const float dist3D,
		const float absHeightDiff, const bool hasLineOfSight)
	{
		return dist3D >= 0.0f && dist3D <= kEngineerToolReviveMaxDist3D &&
			absHeightDiff >= 0.0f && absHeightDiff <= kEngineerToolReviveMaxHeightDiff &&
			hasLineOfSight;
	}

	// Etappe C2: Engineer-Tool deploy/primary-attack readiness gate.
	// Prevents firing emp_revive before weapon deploy finishes (m_flNextPrimaryAttack
	// / m_flNextAttack), avoiding wasted triggers into empty air and 1.5 s lockouts.
	enum class EngineerToolReviveState : std::uint8_t
	{
		SELECT_KIT = 0,
		LOW_CLIP,
		WAIT_DEPLOY_READY,
		WAIT_RETRY_COOLDOWN,
		READY_TO_FIRE
	};

	struct EngineerToolReviveReadyInput
	{
		bool kitEquipped = false;
		int clip = -1;
		int minClip = 50;
		float now = 0.0f;
		bool nextPrimaryKnown = false;
		float nextPrimaryAttack = 0.0f;
		bool playerNextAttackKnown = false;
		float playerNextAttack = 0.0f;
		float lastSentAt = 0.0f;
	};

	inline EngineerToolReviveState EvaluateEngineerToolReviveReadiness(
		const EngineerToolReviveReadyInput& in)
	{
		if (!in.kitEquipped)
			return EngineerToolReviveState::SELECT_KIT;
		if (in.clip < in.minClip)
			return EngineerToolReviveState::LOW_CLIP;
		if (in.nextPrimaryKnown && in.now < in.nextPrimaryAttack)
			return EngineerToolReviveState::WAIT_DEPLOY_READY;
		if (in.playerNextAttackKnown && in.now < in.playerNextAttack)
			return EngineerToolReviveState::WAIT_DEPLOY_READY;
		if (in.lastSentAt > 0.0f && in.now >= in.lastSentAt &&
			in.now < in.lastSentAt + kEngineerToolReviveRetrySeconds)
			return EngineerToolReviveState::WAIT_RETRY_COOLDOWN;
		return EngineerToolReviveState::READY_TO_FIRE;
	}

	// Etappe C2: Fallen play-team squad members / leaders stay readable even when
	// Empires briefly places them into dead/observer camera mode during respawn wait.
	// True spectators (team 0/1) and HLTV remain excluded.
	inline bool IsEmpiresPlayTeam(const int team)
	{
		return team == 2 || team == 3;
	}

	inline bool IsReadableSquadMember(const bool connected, const bool isHltv,
		const int playerTeam, const int expectedTeam,
		const int playerSquad, const int expectedSquad,
		const bool isObserver)
	{
		(void)isObserver;
		if (!connected || isHltv)
			return false;
		if (!IsEmpiresPlayTeam(expectedTeam) || playerTeam != expectedTeam)
			return false;
		if (expectedSquad > 0)
			return playerSquad == expectedSquad;
		return playerSquad > 0;
	}

	inline bool IsSquadMemberAlive(const bool connected, const bool isObserver,
		const bool isDead, const int health, const bool lifeStateDead)
	{
		return connected && !isObserver && !isDead && health > 0 && !lifeStateDead;
	}

	// Etappe C2: Never allow a bot to request or take over squad leadership while
	// another human player is currently the active squad leader of that squad.
	// Only an explicitly requesting dead human SL may temporarily hand off lead for
	// their own squad-chat revive (restored afterward).
	inline bool CanBotTakeOverSquadLeadership(const bool leaderExists,
		const bool leaderIsHuman, const bool leaderAlive,
		const int leaderUserId, const int requesterUserId,
		const bool explicitRequesterSelfRevive)
	{
		if (!leaderExists)
			return false;
		if (!leaderIsHuman)
			return true;
		if (leaderAlive || !explicitRequesterSelfRevive)
			return false;
		return leaderUserId > 0 && requesterUserId > 0 && leaderUserId == requesterUserId;
	}

	// Human team-chat "revive" request evaluator (user feedback 04.12.):
	// Counts ALL dead squad members (including bots), uses the exact 4/6/8/10
	// cost table, drops once the requester respawns, replies with exact points/dead
	// count when short, and supports temporary promotion of a living Engineer-Bot
	// only when the leader is a bot or the dead human requester himself (never
	// stealing lead from another or living human squad leader).
	enum class ChatReviveAction : std::uint8_t
	{
		DROP_INVALID = 0,
		DROP_ALIVE,
		WAIT_NO_ENGINEER,
		WAIT_POINTS,
		PROMOTE_ENGINEER,
		FIRE_NOW,
		BLOCKED_HUMAN_LEADER
	};

	struct ChatReviveInput
	{
		bool requesterConnected = false;
		bool requesterSameSquad = false;
		bool requesterAlive = false;
		int deadSquadCount = 0;
		bool pointsKnown = false;
		int squadPoints = 0;
		bool hasLivingEngineer = false;
		bool engineerIsLeader = false;
		bool leaderExists = false;
		bool leaderIsHuman = false;
		bool leaderAlive = false;
		int requesterUserId = -1;
		int leaderUserId = -1;
	};

	struct ChatReviveDecision
	{
		ChatReviveAction action = ChatReviveAction::DROP_INVALID;
		int requiredCost = 4;
		int deadCount = 0;
	};

	inline const char* StripSquadChatSectorPrefix(const char* p)
	{
		if (p == nullptr)
			return "";
		while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'')
			++p;
		for (int pass = 0; pass < 2; ++pass)
		{
			const char open = *p;
			const char close = open == '(' ? ')' : (open == '[' ? ']' : '\0');
			if (close == '\0')
				break;
			const char* q = p + 1;
			while (*q == ' ' || *q == '\t')
				++q;
			int letters = 0;
			while (letters < 2 && ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')))
			{
				++q;
				++letters;
			}
			if (letters == 0)
				break;
			if (*q == '-' || *q == ' ')
				++q;
			int digits = 0;
			while (digits < 2 && (*q >= '0' && *q <= '9'))
			{
				++q;
				++digits;
			}
			if (digits == 0)
				break;
			while (*q == ' ' || *q == '\t')
				++q;
			if (*q != close)
				break;
			++q;
			while (*q == ' ' || *q == '\t')
				++q;
			if ((*q == ':' || *q == '-') &&
				(q[1] == ' ' || q[1] == '\t' || q[1] == '\0' || q[1] == '"' || q[1] == '\''))
			{
				++q;
				while (*q == ' ' || *q == '\t')
					++q;
			}
			p = q;
		}
		return p;
	}

	// Parses chat input and detects SquadControl Plus squad chat:
	// either the `say_squad` command directly, or `say_team` with a leading `;` prefix,
	// tolerating leading Empires map sector prefixes like `(A4)` or `(C3)` either before
	// or after `;`.
	inline bool ParseSquadChatReviveTrigger(const bool fromSaySquadCmd, const bool teamOnly,
		const char* rawText, bool& outIsSquadChat, bool& outIsReviveCmd)
	{
		outIsSquadChat = false;
		outIsReviveCmd = false;
		if (rawText == nullptr)
			return false;
		const char* p = StripSquadChatSectorPrefix(rawText);
		if (fromSaySquadCmd)
		{
			outIsSquadChat = true;
		}
		else if (teamOnly && *p == ';')
		{
			outIsSquadChat = true;
			++p;
			p = StripSquadChatSectorPrefix(p);
		}
		char buf[32] = {};
		int n = 0;
		while (*p != '\0' && n < 31)
		{
			char ch = *p++;
			if (ch >= 'A' && ch <= 'Z')
				ch = static_cast<char>(ch - 'A' + 'a');
			buf[n++] = ch;
		}
		while (n > 0 && (buf[n - 1] == ' ' || buf[n - 1] == '\t' || buf[n - 1] == '\r' ||
			buf[n - 1] == '\n' || buf[n - 1] == '"' || buf[n - 1] == '\''))
		{
			buf[--n] = '\0';
		}
		if (n == 0)
			return false;
		auto eq = [&](const char* lit) {
			int i = 0;
			while (lit[i] != '\0' && i < n)
			{
				if (buf[i] != lit[i])
					return false;
				++i;
			}
			return lit[i] == '\0' && i == n;
		};
		if (outIsSquadChat && (eq("revive") || eq("!revive") || eq("/revive") || eq("rev")))
			outIsReviveCmd = true;
		return true;
	}

	inline ChatReviveDecision EvaluateChatRevive(const ChatReviveInput& in)
	{
		ChatReviveDecision out;
		if (!in.requesterConnected || !in.requesterSameSquad)
		{
			out.action = ChatReviveAction::DROP_INVALID;
			return out;
		}
		if (in.requesterAlive)
		{
			out.action = ChatReviveAction::DROP_ALIVE;
			return out;
		}
		const int dead = in.deadSquadCount > 0 ? in.deadSquadCount : 1;
		out.deadCount = dead;
		out.requiredCost = ReviveCostForTargets(dead);
		if (!in.hasLivingEngineer)
		{
			out.action = ChatReviveAction::WAIT_NO_ENGINEER;
			return out;
		}
		if (!in.pointsKnown || in.squadPoints < out.requiredCost)
		{
			out.action = ChatReviveAction::WAIT_POINTS;
			return out;
		}
		if (in.engineerIsLeader)
		{
			out.action = ChatReviveAction::FIRE_NOW;
			return out;
		}
		if (!in.leaderExists)
		{
			out.action = ChatReviveAction::WAIT_NO_ENGINEER;
			return out;
		}
		if (!CanBotTakeOverSquadLeadership(in.leaderExists, in.leaderIsHuman,
			in.leaderAlive, in.leaderUserId, in.requesterUserId, true))
		{
			out.action = ChatReviveAction::BLOCKED_HUMAN_LEADER;
			return out;
		}
		out.action = ChatReviveAction::PROMOTE_ENGINEER;
		return out;
	}
}

#endif // __RCBOT_EMPIRES_VACANCY_REVIVE_H__
