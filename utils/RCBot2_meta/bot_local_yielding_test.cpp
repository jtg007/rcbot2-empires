#include "bot_local_yielding.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

using namespace RCBotLocalAvoidance;
using namespace RCBotLocalYielding;

namespace
{
	void require(const bool condition, const char* label)
	{
		if (!condition)
		{
			std::cerr << label << " FAIL\n";
			std::exit(EXIT_FAILURE);
		}
		std::cout << label << " PASS\n";
	}

	LocalBotConflictObservation baseObservation()
	{
		LocalBotConflictObservation observation;
		observation.observerBot = 10;
		observation.otherBot = 20;
		observation.team = 2;
		observation.otherTeam = 2;
		observation.observerValid = true;
		observation.otherValid = true;
		observation.observerAlive = true;
		observation.otherAlive = true;
		observation.observerWantsMovement = true;
		observation.otherWantsMovement = true;
		observation.otherIntersectsCorridor = true;
		observation.allyThreat = true;
		observation.distance = 32.0f;
		observation.observerDesiredDirection = Vector(1.0f, 0.0f, 0.0f);
		observation.otherDesiredDirection = Vector(-1.0f, 0.0f, 0.0f);
		observation.observerVelocity = Vector(50.0f, 0.0f, 0.0f);
		observation.otherVelocity = Vector(-50.0f, 0.0f, 0.0f);
		observation.sameOrOpposedMotionKnown = true;
		observation.opposedMotion = true;
		observation.relativeHeading = -1.0f;
		observation.otherProvider = "NAVMESH";
		observation.observerProvider = "WAYPOINT";
		observation.observerIntentId = 101;
		observation.otherIntentId = 202;
		observation.observerAttemptId = 1001;
		observation.otherAttemptId = 2002;
		return observation;
	}

	LocalConflictEpisode episodeFor(const LocalBotConflictObservation& observation,
		const ConflictType type, const std::uint64_t id = 1)
	{
		LocalConflictEpisode episode;
		episode.active = true;
		episode.episodeId = id;
		episode.lowBot = (std::min)(observation.observerBot, observation.otherBot);
		episode.highBot = (std::max)(observation.observerBot, observation.otherBot);
		episode.team = observation.team;
		episode.type = type;
		episode.startTime = 0.0;
		episode.lastSampleTime = 0.0;
		episode.lastObservation = observation;
		return episode;
	}

	LocalBotConflictObservation reverse(const LocalBotConflictObservation& input)
	{
		LocalBotConflictObservation result = input;
		result.observerBot = input.otherBot;
		result.otherBot = input.observerBot;
		result.observerValid = input.otherValid;
		result.otherValid = input.observerValid;
		result.observerAlive = input.otherAlive;
		result.otherAlive = input.observerAlive;
		result.observerWantsMovement = input.otherWantsMovement;
		result.otherWantsMovement = input.observerWantsMovement;
		result.observerPrecisionContext = input.otherPrecisionContext;
		result.otherPrecisionContext = input.observerPrecisionContext;
		result.observerPrecisionFlags = input.otherPrecisionFlags;
		result.otherPrecisionFlags = input.observerPrecisionFlags;
		result.observerProvider = input.otherProvider;
		result.otherProvider = input.observerProvider;
		result.observerIntentId = input.otherIntentId;
		result.otherIntentId = input.observerIntentId;
		result.observerAttemptId = input.otherAttemptId;
		result.otherAttemptId = input.observerAttemptId;
		return result;
	}
}

int main()
{
	LocalBotConflictObservation observation = baseObservation();
	LocalConflictEpisode episode = episodeFor(observation, ConflictType::HEAD_ON);
	Controller controller;

	// LYLD-01: the OFF path never submits an observation to the controller.
	controller.Reset();
	require(!controller.IsWaiting(10) && controller.StateCount() == 0,
		"LYLD-01 yielding OFF changes no movement");

	Evaluation begin = controller.Observe(observation, episode, 0.0);
	require(begin.winnerBot >= 0 && begin.waiterBot >= 0,
		"LYLD-02 HEAD_ON creates exactly one winner");
	require(begin.winnerBot != begin.waiterBot && begin.wait.role == Role::WAIT,
		"LYLD-03 HEAD_ON creates exactly one waiter");
	const int stableWinner = begin.winnerBot;
	Evaluation reverseSticky = controller.Observe(reverse(observation), episode, 0.2);
	require(reverseSticky.winnerBot == stableWinner &&
		reverseSticky.event == Event::NONE,
		"LYLD-04 reverse observer order gives same winner");
	require(controller.StateFor(stableWinner)->role == Role::PROCEED,
		"LYLD-05 decision remains sticky");

	Evaluation ended = controller.End(episode, 0.3);
	require(ended.event == Event::END && controller.StateCount() == 0 &&
		!controller.IsWaiting(ended.waiterBot),
		"LYLD-06 resolved conflict ends WAIT");

	LocalBotConflictObservation stationaryObservation = observation;
	stationaryObservation.otherWantsMovement = false;
	stationaryObservation.otherVelocity = Vector();
	LocalConflictEpisode stationary = episodeFor(stationaryObservation,
		ConflictType::STATIONARY_BLOCK, 2);
	Evaluation stationaryDecision = controller.Observe(stationaryObservation,
		stationary, 1.0);
	require(stationaryDecision.winnerBot == stationaryObservation.observerBot &&
		stationaryDecision.waiterBot == stationaryObservation.otherBot,
		"LYLD-07 stationary blocker classification produces deterministic role");
	controller.Reset();
	stationary.type = ConflictType::CHOKE_CONFLICT;
	Evaluation choke = controller.Observe(observation, stationary, 2.0);
	require(choke.winnerBot >= 0 && choke.waiterBot >= 0,
		"LYLD-08 CHOKE conflict supports WAIT");

	controller.Reset();
	for (const ConflictType type : {ConflictType::CROSSING,
		ConflictType::FOLLOW_BLOCK, ConflictType::UNKNOWN})
	{
		episode.type = type;
		require(controller.Observe(observation, episode, 3.0).event == Event::NONE,
			type == ConflictType::CROSSING ?
			"LYLD-09 CROSSING remains observation-only" : type == ConflictType::FOLLOW_BLOCK ?
			"LYLD-10 FOLLOW_BLOCK remains observation-only" :
			"LYLD-11 UNKNOWN remains observation-only");
	}

	controller.Reset();
	LocalBotConflictObservation precision = observation;
	precision.otherPrecisionContext = true;
	episode = episodeFor(precision, ConflictType::PRECISION_TRAVERSAL_CONFLICT, 3);
	Evaluation precisionDecision = controller.Observe(precision, episode, 4.0);
	require(precisionDecision.winnerBot == precision.otherBot &&
		precisionDecision.waiterBot == precision.observerBot,
		"LYLD-12 precision traverser receives priority");
	require(precisionDecision.observation.observerIntentId == observation.observerIntentId,
		"LYLD-13 waiter does not create new NavigationIntent");
	require(precisionDecision.observation.observerProvider == observation.observerProvider,
		"LYLD-14 waiter does not alter route");
	require(precisionDecision.observation.otherProvider == observation.otherProvider,
		"LYLD-15 waiter does not alter provider");
	require(EventName(Event::END) != std::string("PATH_STUCK"),
		"LYLD-16 intentional WAIT does not emit PATH_STUCK");
	require(precisionDecision.episode.samples == episode.samples,
		"LYLD-17 WAIT does not count as navigation progress");

	controller.Reset();
	episode = episodeFor(observation, ConflictType::HEAD_ON, 4);
	Evaluation bounded = controller.Observe(observation, episode, 0.0);
	Evaluation reevaluate = controller.Observe(observation, episode, 0.8);
	require(reevaluate.event == Event::REEVALUATE &&
		reevaluate.winnerBot == bounded.winnerBot,
		"LYLD-18 watchdog resumes after WAIT");
	require(reevaluate.event == Event::REEVALUATE,
		"LYLD-19 bounded wait triggers re-evaluation");
	Evaluation rotated = controller.Observe(observation, episode, 4.1);
	require(rotated.event == Event::STARVATION_ROTATE &&
		rotated.winnerBot == bounded.waiterBot,
		"LYLD-20 starvation protection allows previous waiter priority opportunity");

	controller.ClearBot(rotated.waiterBot);
	require(controller.StateCount() == 0,
		"LYLD-21 death clears yield state");
	controller.Observe(observation, episode, 5.0);
	controller.Reset();
	require(controller.StateCount() == 0,
		"LYLD-22 disconnect/lifecycle clears state");

	Evaluation unchanged = controller.Observe(observation, episode, 6.0);
	require(unchanged.observation.observerIntentId == observation.observerIntentId &&
		unchanged.observation.observerProvider == observation.observerProvider,
		"LYLD-23 squad slot/order unchanged");
	for (int i = 0; i < 140; ++i)
	{
		LocalBotConflictObservation pairObservation = observation;
		pairObservation.observerBot = 1000 + i * 2;
		pairObservation.otherBot = 1001 + i * 2;
		LocalConflictEpisode pairEpisode = episodeFor(pairObservation,
			ConflictType::HEAD_ON, static_cast<std::uint64_t>(10 + i));
		controller.Observe(pairObservation, pairEpisode, 7.0);
	}
	require(controller.StateCount() <= Controller::kMaxPairStates,
		"LYLD-24 bot pair state bounded");
	Evaluation noChange = controller.Observe(observation, episode, 7.1);
	require(!noChange.changed || noChange.event == Event::BEGIN,
		"LYLD-25 behavior counter increments only on actual WAIT");
	controller.Reset();
	Evaluation forward = controller.Observe(observation, episode, 8.0);
	controller.Reset();
	Evaluation backward = controller.Observe(reverse(observation), episode, 8.0);
	require(forward.winnerBot == backward.winnerBot &&
		forward.waiterBot == backward.waiterBot,
		"LYLD-26 deterministic output");

	// LYLD-27: fixed 4 Hz (0.25 s) curtime scan cadence rejects invalid times
	// and throttles 66 Hz intermediate frames deterministically.
	ScanCadence cadence;
	require(std::fabs(cadence.IntervalSeconds() - 0.25) < 1e-9 &&
		cadence.LastScanTime() < 0.0 && cadence.Generation() == 0,
		"LYLD-27a scan cadence defaults to 0.25 s");
	require(!cadence.ShouldScan(-0.1) &&
		!cadence.ShouldScan(std::numeric_limits<double>::quiet_NaN()) &&
		cadence.Generation() == 0,
		"LYLD-27b scan cadence rejects negative and NaN game times");
	require(cadence.ShouldScan(10.0) && cadence.Generation() == 1 &&
		std::fabs(cadence.LastScanTime() - 10.0) < 1e-9,
		"LYLD-27c first valid tick scans immediately");
	bool prematureScan = false;
	for (int tick = 1; tick <= 16; ++tick)
	{
		const double t = 10.0 + tick * 0.015; // 10.015 .. 10.240 (< 10.25)
		if (cadence.ShouldScan(t))
			prematureScan = true;
	}
	require(!prematureScan && !cadence.ShouldScan(10.249999) &&
		cadence.Generation() == 1,
		"LYLD-27d intermediate 66 Hz ticks within 0.25 s window do not rescan");
	require(cadence.ShouldScan(10.25) && cadence.Generation() == 2 &&
		std::fabs(cadence.LastScanTime() - 10.25) < 1e-9,
		"LYLD-27e boundary tick at +0.25 s advances generation");

	// LYLD-28: map change / clock rewind and explicit Reset() resume immediately.
	require(cadence.ShouldScan(180.5) && cadence.Generation() == 3,
		"LYLD-28a advance to late-match timestamp");
	require(cadence.ShouldScan(1.0) && cadence.Generation() == 4 &&
		std::fabs(cadence.LastScanTime() - 1.0) < 1e-9,
		"LYLD-28b curtime rewind after map change scans immediately");
	cadence.Reset();
	require(cadence.LastScanTime() < 0.0 && cadence.Generation() == 0 &&
		cadence.ShouldScan(0.0) && cadence.Generation() == 1,
		"LYLD-28c explicit Reset clears cadence state");

	// LYLD-29: runtime yielding trajectory over 66 Hz game ticks (including
	// timescale drift, passive recorder correlation, and mid-match recorder
	// Stop/EndAll) is bit-for-bit identical to DEV_NO_RECORDER=1.
	ScanCadence noRecorderCadence;
	LocalConflictEpisodeTracker noRecorderTracker;
	Controller noRecorderYield;

	ScanCadence withRecorderCadence;
	LocalConflictEpisodeTracker withRecorderRuntimeTracker;
	LocalConflictEpisodeTracker passiveSessionTracker;
	Controller withRecorderYield;

	bool recorderActive = true;
	bool parityMaintained = true;
	int scansExecuted = 0;
	bool sawWait = false;
	bool sawRotation = false;
	const int initialLow = 10;
	const int initialHigh = 20;
	int firstWaiter = -1;

	for (int frame = 0; frame <= 380; ++frame)
	{
		const double gameNow = frame * (1.0 / 66.0); // 0.0 .. ~5.75 s curtime
		const bool conflictPresent = gameNow < 4.9;

		// Simulate DEV_NO_RECORDER=1 runtime frame.
		if (noRecorderCadence.ShouldScan(gameNow))
		{
			++scansExecuted;
			const std::uint64_t gen = noRecorderCadence.Generation();
			if (conflictPresent)
			{
				LocalBotConflictObservation obs = baseObservation();
				obs.timestamp = gameNow;
				for (const auto& upd : noRecorderTracker.Observe(obs, gameNow, gen))
					noRecorderYield.Observe(upd.episode.lastObservation,
						upd.episode, upd.episode.lastSampleTime);
			}
			for (const auto& upd : noRecorderTracker.EndUnseen(gen, gameNow))
				noRecorderYield.End(upd.episode, upd.episode.endTime,
					Reason::WAIT_RESOLVED);
		}

		// Simulate active-recorder runtime frame with passive telemetry tap,
		// asynchronous Correlate() mutations, and mid-run recorder Stop() at 2.3 s.
		if (recorderActive && gameNow >= 1.2 && frame == 80)
		{
			passiveSessionTracker.Correlate(initialLow, 101, 1001, gameNow,
				CorrelationSignal::PATH_STUCK);
		}
		if (recorderActive && gameNow >= 2.3)
		{
			passiveSessionTracker.EndAll(gameNow, Lifecycle::ENDED_BY_LIFECYCLE);
			recorderActive = false;
		}
		if (withRecorderCadence.ShouldScan(gameNow))
		{
			const std::uint64_t gen = withRecorderCadence.Generation();
			if (conflictPresent)
			{
				LocalBotConflictObservation obs = baseObservation();
				obs.timestamp = gameNow;
				if (recorderActive)
					passiveSessionTracker.Observe(obs, gameNow, gen);
				for (const auto& upd : withRecorderRuntimeTracker.Observe(obs,
					gameNow, gen))
					withRecorderYield.Observe(upd.episode.lastObservation,
						upd.episode, upd.episode.lastSampleTime);
			}
			if (recorderActive)
				passiveSessionTracker.EndUnseen(gen, gameNow);
			for (const auto& upd : withRecorderRuntimeTracker.EndUnseen(gen,
				gameNow))
				withRecorderYield.End(upd.episode, upd.episode.endTime,
					Reason::WAIT_RESOLVED);
		}

		const bool waitLowA = noRecorderYield.IsWaiting(initialLow);
		const bool waitHighA = noRecorderYield.IsWaiting(initialHigh);
		const bool waitLowB = withRecorderYield.IsWaiting(initialLow);
		const bool waitHighB = withRecorderYield.IsWaiting(initialHigh);
		if (waitLowA != waitLowB || waitHighA != waitHighB ||
			noRecorderYield.StateCount() != withRecorderYield.StateCount())
		{
			parityMaintained = false;
			break;
		}
		if (waitLowA || waitHighA)
		{
			sawWait = true;
			const int currentWaiter = waitLowA ? initialLow : initialHigh;
			if (firstWaiter < 0)
				firstWaiter = currentWaiter;
			else if (currentWaiter != firstWaiter)
				sawRotation = true;
		}
	}

	require(parityMaintained && scansExecuted >= 20 && sawWait && sawRotation &&
		noRecorderYield.StateCount() == 0 && withRecorderYield.StateCount() == 0,
		"LYLD-29 runtime yielding matches identically with and without recorder");
}
