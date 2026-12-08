#include "bot_empires_frame_histogram.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

namespace
{
int g_failures = 0;

void Expect(const bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

std::uint32_t RefPercentile(const std::vector<std::uint32_t>& sorted, const double p)
{
	if (sorted.empty())
		return 0u;
	const std::size_t idx = static_cast<std::size_t>(
		(std::min)(static_cast<double>(sorted.size() - 1u),
			(std::max)(0.0, p * static_cast<double>(sorted.size() - 1u))));
	return sorted[idx];
}

void TestEmptyAndSingleSample()
{
	EmpiresTelemetry::FrameTimeHistogram h;
	Expect(h.Empty(), "new histogram starts empty");
	const auto emptySum = h.Summarize();
	Expect(emptySum.count == 0u && emptySum.medianUs == 0u && emptySum.p95Us == 0u &&
		emptySum.p99Us == 0u && emptySum.maxUs == 0u && emptySum.over5ms == 0u && emptySum.over15ms == 0u,
		"empty histogram summary is all zeros");

	h.Record(420);
	Expect(!h.Empty() && h.Count() == 1u, "single sample recorded");
	const auto s = h.Summarize();
	Expect(s.medianUs == 420u && s.p95Us == 420u && s.p99Us == 420u && s.maxUs == 420u,
		"single sample percentiles and max match exact value");
	Expect(std::fabs(s.avgUs - 420.0) < 1e-6, "single sample average matches");
	Expect(s.over5ms == 0u && s.over15ms == 0u, "single 420 us sample has zero threshold hits");

	h.Reset();
	Expect(h.Empty() && h.Count() == 0u && h.MaxUs() == 0u, "reset clears histogram cleanly");
}

void TestExactNormalRangeParityWithSort()
{
	EmpiresTelemetry::FrameTimeHistogram h;
	std::vector<std::uint32_t> ref;
	ref.reserve(10000);

	std::uint64_t sum = 0u;
	std::uint32_t over5 = 0u;
	std::uint32_t over15 = 0u;
	std::uint32_t rng = 1234567u;
	for (int i = 0; i < 10000; ++i)
	{
		rng = rng * 1664525u + 1013904223u;
		std::uint32_t us = 0u;
		if (i % 200 == 0)
			us = 15000u + (rng % 1384u); // 15,000 .. 16,383 us (still exact bucket range)
		else if (i % 25 == 0)
			us = 5000u + (rng % 4000u);
		else
			us = 120u + (rng % 1800u);

		h.Record(static_cast<long long>(us));
		ref.push_back(us);
		sum += us;
		if (us >= 5000u) ++over5;
		if (us >= 15000u) ++over15;
	}

	std::sort(ref.begin(), ref.end());
	const auto s = h.Summarize();
	Expect(s.count == ref.size(), "normal range count exact");
	Expect(std::fabs(s.avgUs - static_cast<double>(sum) / static_cast<double>(ref.size())) < 1e-6,
		"normal range avg exact");
	Expect(s.medianUs == RefPercentile(ref, 0.50), "normal range median exact match with std::sort");
	Expect(s.p95Us == RefPercentile(ref, 0.95), "normal range p95 exact match with std::sort");
	Expect(s.p99Us == RefPercentile(ref, 0.99), "normal range p99 exact match with std::sort");
	Expect(s.maxUs == ref.back(), "normal range max exact");
	Expect(s.over5ms == over5 && s.over15ms == over15, "normal range threshold counters exact");
	Expect(!h.OutlierBufferOverflowed(), "normal range does not overflow outlier buffer");
}

void TestSparseOutliersExactParityWithSort()
{
	EmpiresTelemetry::FrameTimeHistogram h;
	std::vector<std::uint32_t> ref;
	ref.reserve(2000);

	for (int i = 0; i < 1940; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(300 + (i % 900));
		h.Record(us);
		ref.push_back(us);
	}
	// Add 60 outlier spikes (>= 16,384 us) so p99 falls inside the outlier buffer!
	for (int i = 0; i < 60; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(17000 + i * 1750);
		h.Record(us);
		ref.push_back(us);
	}

	std::sort(ref.begin(), ref.end());
	const auto s = h.Summarize();
	Expect(!h.OutlierBufferOverflowed(), "60 outliers stay within inline exact buffer");
	Expect(s.medianUs == RefPercentile(ref, 0.50), "sparse outlier median exact");
	Expect(s.p95Us == RefPercentile(ref, 0.95), "sparse outlier p95 exact");
	Expect(s.p99Us == RefPercentile(ref, 0.99), "sparse outlier p99 exact match with std::sort");
	Expect(h.Percentile(0.99) == RefPercentile(ref, 0.99), "Percentile(0.99) matches Summarize()");
	Expect(s.maxUs == ref.back(), "sparse outlier max exact");
	Expect(s.over15ms == 60u && s.over5ms == 60u, "sparse outlier threshold counters exact");
}

void TestHeavyOutlierOverflowCoarseFallback()
{
	EmpiresTelemetry::FrameTimeHistogram h;
	std::vector<std::uint32_t> ref;

	for (int i = 0; i < 1000; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(500 + (i % 1000));
		h.Record(us);
		ref.push_back(us);
	}
	// Add 400 outliers across Tier1, Tier2, and Overflow (>= 1,048,576 us) to exceed 256 inline capacity.
	for (int i = 0; i < 200; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(18000 + i * 200);
		h.Record(us);
		ref.push_back(us);
	}
	for (int i = 0; i < 190; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(70000 + i * 4000);
		h.Record(us);
		ref.push_back(us);
	}
	for (int i = 0; i < 10; ++i)
	{
		const std::uint32_t us = static_cast<std::uint32_t>(1200000 + i * 50000);
		h.Record(us);
		ref.push_back(us);
	}

	std::sort(ref.begin(), ref.end());
	const auto s = h.Summarize();
	Expect(h.OutlierBufferOverflowed(), "400 outliers trigger allocation-free coarse fallback");
	Expect(s.count == ref.size(), "overflow fallback count exact");
	Expect(s.maxUs == ref.back(), "overflow fallback max exact");
	Expect(s.over15ms == 400u && s.over5ms == 400u, "overflow fallback threshold counters exact");
	Expect(s.medianUs == RefPercentile(ref, 0.50), "median still in exact range and 100% exact");
	Expect(s.medianUs <= s.p95Us && s.p95Us <= s.p99Us && s.p99Us <= s.maxUs,
		"coarse fallback percentiles remain monotonic and <= max");

	const std::uint32_t refP95 = RefPercentile(ref, 0.95);
	const std::uint32_t refP99 = RefPercentile(ref, 0.99);
	const std::uint32_t diffP95 = s.p95Us > refP95 ? (s.p95Us - refP95) : (refP95 - s.p95Us);
	Expect(diffP95 <= EmpiresTelemetry::FrameTimeHistogram::kTier2Width,
		"coarse fallback p95 within one bucket width of exact sort");
	const std::uint32_t diffP99 = s.p99Us > refP99 ? (s.p99Us - refP99) : (refP99 - s.p99Us);
	Expect(diffP99 <= EmpiresTelemetry::FrameTimeHistogram::kTier2Width,
		"coarse fallback p99 within one bucket width of exact sort");
}

void TestNegativeAndClamping()
{
	EmpiresTelemetry::FrameTimeHistogram h;
	h.Record(-50);
	h.Record(0);
	h.Record(5000);
	h.Record(15000);
	const auto s = h.Summarize();
	Expect(s.count == 4u && s.over5ms == 2u && s.over15ms == 1u && s.maxUs == 15000u,
		"negative values clamp to 0 and exact thresholds (>=5000, >=15000) match");
}

void TestObserveBotThrottlingPredicates()
{
	using namespace EmpiresTelemetry;

	// Poll interval throttling
	Expect(IsObserveBotPollDue(false, 10.0, -1.0, 0.25), "first observation without record is always due");
	Expect(!IsObserveBotPollDue(true, 10.10, 10.0, 0.25), "poll inside 0.25s window is throttled");
	Expect(IsObserveBotPollDue(true, 10.25, 10.0, 0.25), "poll at 0.25s boundary is due");
	Expect(IsObserveBotPollDue(true, 0.1, 10.0, 0.25), "clock wrap resets poll gate safely");

	// Inactive/dead bot readState throttling
	Expect(ShouldSkipInactiveBotReadState(true, false, false, false, 20.5, 20.0, 1.5),
		"already-observed dead bot unchanged inside snapshot window skips readState");
	Expect(!ShouldSkipInactiveBotReadState(false, false, false, false, 20.5, 20.0, 1.5),
		"unobserved bot never skips initial readState");
	Expect(!ShouldSkipInactiveBotReadState(true, false, true, false, 20.5, 20.0, 1.5),
		"dead-to-alive respawn transition immediately runs readState");
	Expect(!ShouldSkipInactiveBotReadState(true, true, false, false, 20.5, 20.0, 1.5),
		"alive-to-dead death transition immediately runs readState");
	Expect(!ShouldSkipInactiveBotReadState(true, false, false, true, 20.5, 20.0, 1.5),
		"team/class/userid change while dead runs readState");
	Expect(!ShouldSkipInactiveBotReadState(true, false, false, false, 21.5, 20.0, 1.5),
		"periodic snapshot due forces readState even while dead");
}
} // namespace

int main()
{
	TestEmptyAndSingleSample();
	TestExactNormalRangeParityWithSort();
	TestSparseOutliersExactParityWithSort();
	TestHeavyOutlierOverflowCoarseFallback();
	TestNegativeAndClamping();
	TestObserveBotThrottlingPredicates();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "bot_empires_frame_histogram_test: %d FAILED\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_frame_histogram_test: PASS\n");
	return 0;
}
