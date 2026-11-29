#pragma once

#include <cstdint>
#include <time.h>

// Set to 1 (or pass -DSAMP_ENABLE_PERF_DIAG=1) when profiling frame/raycast/OOB render budgets.
// Defaults to 0 so normal builds pay zero clock_gettime syscalls, zero CWorld_Process hook overhead,
// and emit zero 5-second [PerfDiag] logcat lines.
#ifndef SAMP_ENABLE_PERF_DIAG
#define SAMP_ENABLE_PERF_DIAG 0
#endif

namespace perfdiag {

inline uint64_t nowNs() noexcept
{
#if SAMP_ENABLE_PERF_DIAG
	struct timespec ts{};
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
#else
	return 0ULL;
#endif
}

struct Counters {
	uint64_t windowStartNs = 0;
	uint64_t lastFrameNs = 0;

	uint32_t frames = 0;
	uint64_t frameMaxNs = 0;

	uint64_t gameProcessNs = 0;
	uint64_t worldProcessNs = 0;
	uint64_t objPoolProcessNs = 0;
	uint64_t inBoundsRenderNs = 0;
	uint64_t oobRenderNs = 0;

	uint64_t objRenderCalls = 0;
	uint64_t oobOpaqueDraws = 0;
	uint64_t oobTransDraws = 0;
	uint64_t atomicCallbacks = 0;

	uint64_t rayVertCalls = 0;
	uint64_t rayLosCalls = 0;
	uint64_t rayTestLosCalls = 0;
	uint64_t rayBvhAccel = 0;
	uint64_t rayFgAccel = 0;
	uint64_t rayUnaccelHighPoly = 0;

	uint64_t colModelsCalls = 0;
	uint64_t colModelsBoxRej = 0;
	uint64_t colModelsBvhRej = 0;
	uint64_t colModelsNative = 0;

	void reset(uint64_t now) noexcept
	{
		windowStartNs = now;
		frames = 0;
		frameMaxNs = 0;
		gameProcessNs = 0;
		worldProcessNs = 0;
		objPoolProcessNs = 0;
		inBoundsRenderNs = 0;
		oobRenderNs = 0;
		objRenderCalls = 0;
		oobOpaqueDraws = 0;
		oobTransDraws = 0;
		atomicCallbacks = 0;
		rayVertCalls = 0;
		rayLosCalls = 0;
		rayTestLosCalls = 0;
		rayBvhAccel = 0;
		rayFgAccel = 0;
		rayUnaccelHighPoly = 0;
		colModelsCalls = 0;
		colModelsBoxRej = 0;
		colModelsBvhRej = 0;
		colModelsNative = 0;
	}
};

inline Counters g_counters{};

} // namespace perfdiag
