#ifndef __RCBOT_EMPIRES_FRAME_HISTOGRAM_H__
#define __RCBOT_EMPIRES_FRAME_HISTOGRAM_H__

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace EmpiresTelemetry
{
struct FrameHistogramSummary
{
	std::uint64_t count = 0;
	double avgUs = 0.0;
	std::uint32_t medianUs = 0;
	std::uint32_t p95Us = 0;
	std::uint32_t p99Us = 0;
	std::uint64_t maxUs = 0;
	std::uint32_t over5ms = 0;
	std::uint32_t over15ms = 0;
};

// Allocation-free microsecond frame-time histogram.
// - Exact 1 us buckets for [0, 16384) us (covers normal frames with 0 error).
// - Inline exact outlier buffer for up to 256 spikes >= 16384 us (exact percentiles
//   for typical matches with rare spikes).
// - Fixed coarse buckets above 16384 us so even pathological >256-spike matches
//   never allocate heap memory and remain O(1) per tick.
class FrameTimeHistogram
{
public:
	static constexpr std::uint32_t kExactLimit = 16384u;
	static constexpr std::size_t kMaxExactOutliers = 256u;

	static constexpr std::uint32_t kTier1Start = kExactLimit; // 16,384 us
	static constexpr std::uint32_t kTier1Width = 64u;
	static constexpr std::size_t kTier1Count = 768u;          // [16,384 .. 65,536) us

	static constexpr std::uint32_t kTier2Start = kTier1Start + kTier1Width * static_cast<std::uint32_t>(kTier1Count); // 65,536 us
	static constexpr std::uint32_t kTier2Width = 1024u;
	static constexpr std::size_t kTier2Count = 960u;          // [65,536 .. 1,048,576) us

	static constexpr std::uint32_t kOverflowStart = kTier2Start + kTier2Width * static_cast<std::uint32_t>(kTier2Count); // 1,048,576 us

	void Reset()
	{
		m_exactBuckets.fill(0u);
		m_exactOutliers.fill(0u);
		m_tier1Buckets.fill(0u);
		m_tier2Buckets.fill(0u);
		m_overflowCount = 0u;
		m_exactCount = 0u;
		m_exactOutlierCount = 0u;
		m_outlierOverflowed = false;
		m_count = 0u;
		m_sumUs = 0u;
		m_maxUs = 0u;
		m_over5ms = 0u;
		m_over15ms = 0u;
	}

	void Record(const long long totalUs)
	{
		const std::uint64_t safeUs = totalUs > 0 ? static_cast<std::uint64_t>(totalUs) : 0u;
		const std::uint32_t clamped = static_cast<std::uint32_t>(
			(std::min)(safeUs, static_cast<std::uint64_t>((std::numeric_limits<std::uint32_t>::max)())));

		++m_count;
		m_sumUs += safeUs;
		if (safeUs > m_maxUs)
			m_maxUs = safeUs;
		if (safeUs >= 15000u)
			++m_over15ms;
		if (safeUs >= 5000u)
			++m_over5ms;

		if (clamped < kExactLimit)
		{
			++m_exactBuckets[clamped];
			++m_exactCount;
			return;
		}

		if (!m_outlierOverflowed)
		{
			if (m_exactOutlierCount < kMaxExactOutliers)
			{
				m_exactOutliers[m_exactOutlierCount++] = clamped;
			}
			else
			{
				m_outlierOverflowed = true;
			}
		}

		if (clamped < kTier2Start)
		{
			const std::size_t idx = static_cast<std::size_t>((clamped - kTier1Start) / kTier1Width);
			++m_tier1Buckets[idx];
		}
		else if (clamped < kOverflowStart)
		{
			const std::size_t idx = static_cast<std::size_t>((clamped - kTier2Start) / kTier2Width);
			++m_tier2Buckets[idx];
		}
		else
		{
			++m_overflowCount;
		}
	}

	bool Empty() const { return m_count == 0u; }
	std::uint64_t Count() const { return m_count; }
	std::uint64_t SumUs() const { return m_sumUs; }
	std::uint64_t MaxUs() const { return m_maxUs; }
	std::uint32_t Over5ms() const { return m_over5ms; }
	std::uint32_t Over15ms() const { return m_over15ms; }
	bool OutlierBufferOverflowed() const { return m_outlierOverflowed; }

	std::uint32_t Percentile(const double p) const
	{
		if (m_count == 0u)
			return 0u;
		const std::uint64_t targetIdx = PercentileIndex(m_count, p);
		return ValueAtRank(targetIdx);
	}

	FrameHistogramSummary Summarize() const
	{
		FrameHistogramSummary s;
		if (m_count == 0u)
			return s;

		s.count = m_count;
		s.avgUs = static_cast<double>(m_sumUs) / static_cast<double>(m_count);
		s.maxUs = m_maxUs;
		s.over5ms = m_over5ms;
		s.over15ms = m_over15ms;

		const std::uint64_t r50 = PercentileIndex(m_count, 0.50);
		const std::uint64_t r95 = PercentileIndex(m_count, 0.95);
		const std::uint64_t r99 = PercentileIndex(m_count, 0.99);

		// Single pass over exact buckets resolves every rank < m_exactCount.
		bool have50 = false;
		bool have95 = false;
		bool have99 = false;
		if (r50 < m_exactCount || r95 < m_exactCount || r99 < m_exactCount)
		{
			std::uint64_t seen = 0u;
			for (std::uint32_t us = 0u; us < kExactLimit; ++us)
			{
				const std::uint32_t c = m_exactBuckets[us];
				if (c == 0u)
					continue;
				seen += c;
				if (!have50 && r50 < seen)
				{
					s.medianUs = us;
					have50 = true;
				}
				if (!have95 && r95 < seen)
				{
					s.p95Us = us;
					have95 = true;
				}
				if (!have99 && r99 < seen)
				{
					s.p99Us = us;
					have99 = true;
					break;
				}
			}
		}

		if (have50 && have95 && have99)
			return s;

		// Any remaining ranks lie in the >= kExactLimit outlier tail.
		if (!m_outlierOverflowed)
		{
			std::array<std::uint32_t, kMaxExactOutliers> sortedOutliers{};
			for (std::size_t i = 0; i < m_exactOutlierCount; ++i)
				sortedOutliers[i] = m_exactOutliers[i];
			std::sort(sortedOutliers.begin(), sortedOutliers.begin() + m_exactOutlierCount);
			auto pickExactTail = [&](const std::uint64_t rank) -> std::uint32_t
			{
				const std::size_t off = static_cast<std::size_t>(
					(std::min)(rank - m_exactCount, static_cast<std::uint64_t>(m_exactOutlierCount - 1u)));
				return sortedOutliers[off];
			};
			if (!have50) s.medianUs = pickExactTail(r50);
			if (!have95) s.p95Us = pickExactTail(r95);
			if (!have99) s.p99Us = pickExactTail(r99);
			return s;
		}

		if (!have50) s.medianUs = CoarseTailAtOffset(r50 - m_exactCount);
		if (!have95) s.p95Us = CoarseTailAtOffset(r95 - m_exactCount);
		if (!have99) s.p99Us = CoarseTailAtOffset(r99 - m_exactCount);
		return s;
	}

private:
	static std::uint64_t PercentileIndex(const std::uint64_t count, const double p)
	{
		if (count <= 1u)
			return 0u;
		const double clamped = (std::min)(static_cast<double>(count - 1u),
			(std::max)(0.0, p * static_cast<double>(count - 1u)));
		return static_cast<std::uint64_t>(clamped);
	}

	std::uint32_t ValueAtRank(const std::uint64_t rank) const
	{
		if (rank < m_exactCount)
		{
			std::uint64_t seen = 0u;
			for (std::uint32_t us = 0u; us < kExactLimit; ++us)
			{
				const std::uint32_t c = m_exactBuckets[us];
				if (c == 0u)
					continue;
				seen += c;
				if (rank < seen)
					return us;
			}
		}

		const std::uint64_t tailOffset = rank >= m_exactCount ? (rank - m_exactCount) : 0u;
		if (!m_outlierOverflowed && m_exactOutlierCount > 0u)
		{
			std::array<std::uint32_t, kMaxExactOutliers> sortedOutliers{};
			for (std::size_t i = 0; i < m_exactOutlierCount; ++i)
				sortedOutliers[i] = m_exactOutliers[i];
			std::sort(sortedOutliers.begin(), sortedOutliers.begin() + m_exactOutlierCount);
			const std::size_t off = static_cast<std::size_t>(
				(std::min)(tailOffset, static_cast<std::uint64_t>(m_exactOutlierCount - 1u)));
			return sortedOutliers[off];
		}

		return CoarseTailAtOffset(tailOffset);
	}

	std::uint32_t CoarseTailAtOffset(const std::uint64_t tailOffset) const
	{
		const std::uint32_t clampedMax = static_cast<std::uint32_t>(
			(std::min)(m_maxUs, static_cast<std::uint64_t>((std::numeric_limits<std::uint32_t>::max)())));
		std::uint64_t seen = 0u;
		for (std::size_t i = 0; i < kTier1Count; ++i)
		{
			const std::uint32_t c = m_tier1Buckets[i];
			if (c == 0u)
				continue;
			seen += c;
			if (tailOffset < seen)
			{
				const std::uint32_t lo = kTier1Start + static_cast<std::uint32_t>(i) * kTier1Width;
				return (std::min)(lo + (kTier1Width / 2u), clampedMax);
			}
		}
		for (std::size_t i = 0; i < kTier2Count; ++i)
		{
			const std::uint32_t c = m_tier2Buckets[i];
			if (c == 0u)
				continue;
			seen += c;
			if (tailOffset < seen)
			{
				const std::uint32_t lo = kTier2Start + static_cast<std::uint32_t>(i) * kTier2Width;
				return (std::min)(lo + (kTier2Width / 2u), clampedMax);
			}
		}
		return clampedMax;
	}

	std::array<std::uint32_t, kExactLimit> m_exactBuckets{};
	std::array<std::uint32_t, kMaxExactOutliers> m_exactOutliers{};
	std::array<std::uint32_t, kTier1Count> m_tier1Buckets{};
	std::array<std::uint32_t, kTier2Count> m_tier2Buckets{};
	std::uint32_t m_overflowCount = 0u;
	std::uint64_t m_exactCount = 0u;
	std::size_t m_exactOutlierCount = 0u;
	bool m_outlierOverflowed = false;
	std::uint64_t m_count = 0u;
	std::uint64_t m_sumUs = 0u;
	std::uint64_t m_maxUs = 0u;
	std::uint32_t m_over5ms = 0u;
	std::uint32_t m_over15ms = 0u;
};

// Pure throttling predicates for observeBot() to avoid redundant readState() calls
// while the poll interval has not elapsed or an already-dead/inactive bot has not
// changed state and is not due for a periodic snapshot.
inline bool IsObserveBotPollDue(const bool hasRecord, const double now,
	const double lastPoll, const double pollIntervalSec)
{
	if (!hasRecord || lastPoll < 0.0 || now < lastPoll)
		return true;
	return (now - lastPoll) >= pollIntervalSec;
}

inline bool ShouldSkipInactiveBotReadState(const bool observed,
	const bool lastAlive, const bool nowAlive,
	const bool identityOrTeamClassChanged,
	const double now, const double lastSnapshot,
	const double snapshotIntervalSec)
{
	if (!observed || lastAlive || nowAlive || identityOrTeamClassChanged)
		return false;
	if (lastSnapshot < 0.0 || now < lastSnapshot)
		return false;
	return (now - lastSnapshot) < snapshotIntervalSec;
}

} // namespace EmpiresTelemetry

#endif // __RCBOT_EMPIRES_FRAME_HISTOGRAM_H__
