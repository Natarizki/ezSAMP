// Host-side unit tests for ColFaceGroupCore.h (embedded binary BVH + GTA:SA TFaceGroup
// layout + closest-hit horizon pruning + TestLineOfSight any-hit early exit).
// Shares the exact implementation used by ArtworkStore and WorldHooks.cpp.
#include "check.h"

#include "Game/Artwork/ColFaceGroupCore.h"

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace {

struct TestVec3 {
	float x, y, z;
};

struct TestTri {
	uint16_t vA, vB, vC;
	uint8_t mat;
};

// Möller–Trumbore ray-segment vs triangle (two-sided, t in [0, 1]) for ground-truth oracle.
bool intersectSegmentTriangle(const TestVec3& s, const TestVec3& e,
	const TestVec3& a, const TestVec3& b, const TestVec3& c, float& outT)
{
	const float dx = e.x - s.x;
	const float dy = e.y - s.y;
	const float dz = e.z - s.z;

	const float e1x = b.x - a.x, e1y = b.y - a.y, e1z = b.z - a.z;
	const float e2x = c.x - a.x, e2y = c.y - a.y, e2z = c.z - a.z;

	const float px = dy * e2z - dz * e2y;
	const float py = dz * e2x - dx * e2z;
	const float pz = dx * e2y - dy * e2x;

	const float det = e1x * px + e1y * py + e1z * pz;
	if (std::fabs(det) < 1.0e-8f) {
		return false;
	}
	const float invDet = 1.0f / det;

	const float tx = s.x - a.x, ty = s.y - a.y, tz = s.z - a.z;
	const float u = (tx * px + ty * py + tz * pz) * invDet;
	if (u < 0.0f || u > 1.0f) {
		return false;
	}

	const float qx = ty * e1z - tz * e1y;
	const float qy = tz * e1x - tx * e1z;
	const float qz = tx * e1y - ty * e1x;
	const float v = (dx * qx + dy * qy + dz * qz) * invDet;
	if (v < 0.0f || u + v > 1.0f) {
		return false;
	}

	const float t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
	if (t < 0.0f || t > 1.0f) {
		return false;
	}
	outT = t;
	return true;
}

void buildSyntheticTerrainAndTowers(int gridN, std::vector<TestVec3>& verts, std::vector<TestTri>& tris)
{
	verts.clear();
	tris.clear();
	const int vpr = gridN + 1;
	for (int y = 0; y <= gridN; ++y) {
		for (int x = 0; x <= gridN; ++x) {
			const float fx = (static_cast<float>(x) - gridN * 0.5f) * 2.5f;
			const float fy = (static_cast<float>(y) - gridN * 0.5f) * 2.5f;
			const float fz = std::sin(fx * 0.08f) * 4.0f + std::cos(fy * 0.07f) * 3.5f;
			verts.push_back({fx, fy, fz});
		}
	}
	for (int y = 0; y < gridN; ++y) {
		for (int x = 0; x < gridN; ++x) {
			const uint16_t i00 = static_cast<uint16_t>(y * vpr + x);
			const uint16_t i10 = static_cast<uint16_t>(y * vpr + x + 1);
			const uint16_t i01 = static_cast<uint16_t>((y + 1) * vpr + x);
			const uint16_t i11 = static_cast<uint16_t>((y + 1) * vpr + x + 1);
			tris.push_back({i00, i10, i11, static_cast<uint8_t>((x + y) & 3)});
			tris.push_back({i00, i11, i01, static_cast<uint8_t>((x + y) & 3)});
		}
	}

	// Add multi-story vertical walls so horizontal LOS rays hit multiple occluded layers.
	for (int w = -3; w <= 3; ++w) {
		const float wx = w * 18.0f;
		const uint16_t base = static_cast<uint16_t>(verts.size());
		verts.push_back({wx, -40.0f, -5.0f});
		verts.push_back({wx,  40.0f, -5.0f});
		verts.push_back({wx,  40.0f, 25.0f});
		verts.push_back({wx, -40.0f, 25.0f});
		tris.push_back({base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2), 1});
		tris.push_back({base, static_cast<uint16_t>(base + 2), static_cast<uint16_t>(base + 3), 1});
	}
}

void testEngineLayoutAndAdaptiveLeafSizing()
{
	// Verify adaptive leaf sizing tiers for native linear scanners
	CHECK_EQ(colaccel::targetEngineLeafTris(100), 16);
	CHECK_EQ(colaccel::targetEngineLeafTris(1200), 24);
	CHECK_EQ(colaccel::targetEngineLeafTris(5000), 32);
	CHECK_EQ(colaccel::targetEngineLeafTris(12000), 48);

	// 96x96 grid * 2 + 14 wall tris = 18,446 triangles (>8192 tier -> 48-tri TFaceGroup leaves, 8-tri BVH leaves)
	std::vector<TestVec3> verts;
	std::vector<TestTri> tris;
	buildSyntheticTerrainAndTowers(96, verts, tris);
	const int32_t numTris = static_cast<int32_t>(tris.size());
	CHECK(numTris > 18000);

	int32_t* modelSec = nullptr;
	uint8_t* buf = colaccel::buildFaceGroupsAndBvh(verts.data(), tris.data(), numTris, modelSec);
	CHECK(buf != nullptr);
	CHECK(modelSec != nullptr);

	const int32_t nGroups = *modelSec;
	// With 48-tri adaptive leaves on ~18.4k tris, nGroups should be ~512 instead of >1150!
	CHECK(nGroups >= 256 && nGroups <= 700);

	// Verify contiguous, non-overlapping TFaceGroup coverage [0 .. numTris - 1] via engine negative indexing
	const auto* groupsEnd = reinterpret_cast<const colaccel::TFaceGroup*>(modelSec);
	int32_t expectedStart = 0;
	for (int32_t g = 0; g < nGroups; ++g) {
		const colaccel::TFaceGroup& fg = groupsEnd[-(g + 1)];
		CHECK_EQ(static_cast<int32_t>(fg.startFace), expectedStart);
		CHECK(fg.endFace >= fg.startFace);
		for (int32_t t = fg.startFace; t <= fg.endFace; ++t) {
			const TestTri& tri = tris[static_cast<size_t>(t)];
			for (uint16_t vi : {tri.vA, tri.vB, tri.vC}) {
				const TestVec3& v = verts[vi];
				CHECK(v.x >= fg.minX && v.x <= fg.maxX);
				CHECK(v.y >= fg.minY && v.y <= fg.maxY);
				CHECK(v.z >= fg.minZ && v.z <= fg.maxZ);
			}
		}
		expectedStart = static_cast<int32_t>(fg.endFace) + 1;
	}
	CHECK_EQ(expectedStart, numTris);

	// Verify embedded BVH authentication & single-alloc rejection
	uint32_t nodeCount = 0;
	CHECK(colaccel::getEmbeddedBvh(modelSec, /*allowEmbeddedBvh=*/false, nodeCount) == nullptr);
	const colaccel::BvhNode* bvh = colaccel::getEmbeddedBvh(modelSec, /*allowEmbeddedBvh=*/true, nodeCount);
	CHECK(bvh != nullptr);
	CHECK(nodeCount > static_cast<uint32_t>(nGroups));

	delete[] buf;
}

void testBvhAndFallbackEquivalenceAgainstBruteForce()
{
	std::vector<TestVec3> verts;
	std::vector<TestTri> tris;
	buildSyntheticTerrainAndTowers(48, verts, tris); // 4,622 triangles
	const int32_t numTris = static_cast<int32_t>(tris.size());

	int32_t* modelSec = nullptr;
	uint8_t* buf = colaccel::buildFaceGroupsAndBvh(verts.data(), tris.data(), numTris, modelSec);
	CHECK(buf != nullptr);

	std::mt19937 rng(0x5A3D03D1u);
	std::uniform_real_distribution<float> xyDist(-80.0f, 80.0f);
	std::uniform_real_distribution<float> zDist(-25.0f, 40.0f);

	uint64_t totalBruteTests = 0;
	uint64_t totalBvhTests = 0;
	uint64_t totalAnyHitTests = 0;
	int hitsCount = 0;

	// Test 1,000 diverse rays: random oblique, axis-parallel vertical, horizontal multi-wall, and interior-origin
	for (int r = 0; r < 1000; ++r) {
		TestVec3 s{}, e{};
		if (r < 200) {
			// Pure vertical downward ray (axis-parallel X & Y!)
			const float x = xyDist(rng);
			const float y = xyDist(rng);
			s = {x, y, 35.0f};
			e = {x, y, -20.0f};
		} else if (r < 400) {
			// Horizontal multi-wall ray along X (axis-parallel Y & Z!)
			const float y = xyDist(rng) * 0.4f;
			const float z = (r % 2 == 0) ? 8.0f : 32.0f;
			s = {-75.0f, y, z};
			e = { 75.0f, y, z};
		} else {
			s = {xyDist(rng), xyDist(rng), zDist(rng)};
			e = {xyDist(rng), xyDist(rng), zDist(rng)};
		}

		// 1. Ground-truth brute-force scan
		float bruteBest = 1.0f;
		int32_t bruteTri = -1;
		for (int32_t t = 0; t < numTris; ++t) {
			++totalBruteTests;
			const TestTri& tri = tris[static_cast<size_t>(t)];
			float hitT = 1.0f;
			if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT) && hitT < bruteBest) {
				bruteBest = hitT;
				bruteTri = t;
			}
		}
		const bool bruteAny = (bruteTri >= 0);
		if (bruteAny) ++hitsCount;

		const colaccel::RaySlab ray = colaccel::RaySlab::fromSegment(s, e);

		// 2. Embedded BVH closest-hit traversal (ProcessVerticalLine / ProcessLineOfSight)
		float bvhBest = 1.0f;
		int32_t bvhTri = -1;
		const bool usedBvh = colaccel::traverseClosestHit(
			modelSec, /*allowEmbeddedBvh=*/true, ray, numTris, bvhBest,
			[&](int32_t start, int32_t end) {
				for (int32_t t = start; t <= end; ++t) {
					++totalBvhTests;
					const TestTri& tri = tris[static_cast<size_t>(t)];
					float hitT = 1.0f;
					if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT) && hitT < bvhBest) {
						bvhBest = hitT;
						bvhTri = t;
					}
				}
			});
		CHECK(usedBvh);
		CHECK_EQ(bvhTri >= 0, bruteAny);
		if (bruteAny) {
			CHECK(std::fabs(bvhBest - bruteBest) <= 1.0e-6f);
		}

		// 3. Vanilla TFaceGroup fallback closest-hit traversal (allowEmbeddedBvh = false)
		float fgBest = 1.0f;
		int32_t fgTri = -1;
		const bool usedBvhFallback = colaccel::traverseClosestHit(
			modelSec, /*allowEmbeddedBvh=*/false, ray, numTris, fgBest,
			[&](int32_t start, int32_t end) {
				for (int32_t t = start; t <= end; ++t) {
					const TestTri& tri = tris[static_cast<size_t>(t)];
					float hitT = 1.0f;
					if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT) && hitT < fgBest) {
						fgBest = hitT;
						fgTri = t;
					}
				}
			});
		CHECK(!usedBvhFallback);
		CHECK_EQ(fgTri >= 0, bruteAny);
		if (bruteAny) {
			CHECK(std::fabs(fgBest - bruteBest) <= 1.0e-6f);
		}

		// 4. Embedded BVH boolean any-hit traversal (CCollision::TestLineOfSight)
		bool anyUsedBvh = false;
		const bool bvhAny = colaccel::traverseAnyHit(
			modelSec, /*allowEmbeddedBvh=*/true, ray, numTris, anyUsedBvh,
			[&](int32_t start, int32_t end) -> bool {
				for (int32_t t = start; t <= end; ++t) {
					++totalAnyHitTests;
					const TestTri& tri = tris[static_cast<size_t>(t)];
					float hitT = 1.0f;
					if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT)) {
						return true;
					}
				}
				return false;
			});
		CHECK(anyUsedBvh);
		CHECK_EQ(bvhAny, bruteAny);

		// 5. Vanilla TFaceGroup fallback boolean any-hit traversal
		bool fgAnyUsedBvh = true;
		const bool fgAny = colaccel::traverseAnyHit(
			modelSec, /*allowEmbeddedBvh=*/false, ray, numTris, fgAnyUsedBvh,
			[&](int32_t start, int32_t end) -> bool {
				for (int32_t t = start; t <= end; ++t) {
					const TestTri& tri = tris[static_cast<size_t>(t)];
					float hitT = 1.0f;
					if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT)) {
						return true;
					}
				}
				return false;
			});
		CHECK(!fgAnyUsedBvh);
		CHECK_EQ(fgAny, bruteAny);
	}

	CHECK(hitsCount > 300);
	// BVH must cut triangle intersection evaluations by >50x on a 4,622-tri mesh!
	CHECK(totalBvhTests * 50u < totalBruteTests);
	CHECK(totalAnyHitTests <= totalBvhTests);

	delete[] buf;
}

void testLazyInPlaceTriangleReorderPreservesRayResults()
{
	// Simulates lazy EnsureLazyColFaceGroups on a groupless COL1 / COL2/3 mesh (e.g. SAMP.col 18693
	// or gta3.img 13684): rays before buildFaceGroupsAndBvh vs rays after in-place triangle reorder
	// must produce identical hit distances across both BVH and TFaceGroup traversals.
	std::vector<TestVec3> verts;
	std::vector<TestTri> origTris;
	buildSyntheticTerrainAndTowers(24, verts, origTris); // 1,166 triangles
	const int32_t numTris = static_cast<int32_t>(origTris.size());

	std::vector<TestTri> lazyTris = origTris;
	int32_t* modelSec = nullptr;
	uint8_t* buf = colaccel::buildFaceGroupsAndBvh(verts.data(), lazyTris.data(), numTris, modelSec);
	CHECK(buf != nullptr);
	CHECK(modelSec != nullptr);

	std::mt19937 rng(0xC01ACCE1u);
	std::uniform_real_distribution<float> xyDist(-35.0f, 35.0f);
	std::uniform_real_distribution<float> zDist(-15.0f, 30.0f);

	for (int r = 0; r < 250; ++r) {
		const TestVec3 s{xyDist(rng), xyDist(rng), zDist(rng)};
		const TestVec3 e{xyDist(rng), xyDist(rng), zDist(rng)};

		float preBest = 1.0f;
		bool preHit = false;
		for (int32_t t = 0; t < numTris; ++t) {
			const TestTri& tri = origTris[static_cast<size_t>(t)];
			float hitT = 1.0f;
			if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT) && hitT < preBest) {
				preBest = hitT;
				preHit = true;
			}
		}

		const colaccel::RaySlab ray = colaccel::RaySlab::fromSegment(s, e);
		float postBest = 1.0f;
		bool postHit = false;
		const bool usedBvh = colaccel::traverseClosestHit(
			modelSec, /*allowEmbeddedBvh=*/true, ray, numTris, postBest,
			[&](int32_t start, int32_t end) {
				for (int32_t t = start; t <= end; ++t) {
					const TestTri& tri = lazyTris[static_cast<size_t>(t)];
					float hitT = 1.0f;
					if (intersectSegmentTriangle(s, e, verts[tri.vA], verts[tri.vB], verts[tri.vC], hitT) && hitT < postBest) {
						postBest = hitT;
						postHit = true;
					}
				}
			});
		CHECK(usedBvh);
		CHECK_EQ(postHit, preHit);
		if (preHit) {
			CHECK(std::fabs(postBest - preBest) <= 1.0e-6f);
		}
	}

	delete[] buf;
}

void testCompactAndSmallMeshes()
{
	// 1. 20-triangle mesh (17..32 tier) builds valid BVH + TFaceGroups
	std::vector<TestVec3> verts;
	std::vector<TestTri> tris;
	buildSyntheticTerrainAndTowers(3, verts, tris); // 3x3*2 + 14 = 32 -> trim to 20
	tris.resize(20);
	int32_t* modelSec = nullptr;
	uint8_t* buf = colaccel::buildFaceGroupsAndBvh(verts.data(), tris.data(), 20, modelSec);
	CHECK(buf != nullptr);
	CHECK(modelSec != nullptr);
	uint32_t nodeCount = 0;
	CHECK(colaccel::getEmbeddedBvh(modelSec, true, nodeCount) != nullptr);
	CHECK(nodeCount >= 3u);
	delete[] buf;

	// 2. Degenerate coincident-centroid mesh (single BVH leaf / single TFaceGroup) still succeeds
	std::vector<TestVec3> fanVerts = {
		{-2.0f, -2.0f, 0.0f}, { 2.0f, -2.0f, 0.0f},
		{ 2.0f,  2.0f, 0.0f}, {-2.0f,  2.0f, 0.0f}
	};
	std::vector<TestTri> fanTris;
	for (int i = 0; i < 20; ++i) {
		fanTris.push_back({0, 1, 2, 0});
	}
	int32_t* fanSec = nullptr;
	uint8_t* fanBuf = colaccel::buildFaceGroupsAndBvh(fanVerts.data(), fanTris.data(), 20, fanSec);
	CHECK(fanBuf != nullptr);
	CHECK(fanSec != nullptr);
	CHECK_EQ(*fanSec, 1);
	uint32_t fanNodes = 0;
	CHECK(colaccel::getEmbeddedBvh(fanSec, true, fanNodes) != nullptr);
	CHECK_EQ(fanNodes, 1u);
	delete[] fanBuf;
}

void testAabbOverlapsBvhZeroFalseNegatives()
{
	std::vector<TestVec3> verts;
	std::vector<TestTri> tris;
	buildSyntheticTerrainAndTowers(48, verts, tris);
	const int32_t numTris = static_cast<int32_t>(tris.size());

	int32_t* modelSec = nullptr;
	uint8_t* buf = colaccel::buildFaceGroupsAndBvh(verts.data(), tris.data(), numTris, modelSec);
	CHECK(buf != nullptr);

	// Conservative fallback when embedded BVH is disallowed
	CHECK(colaccel::aabbOverlapsBvh(modelSec, false, -1000.0f, -1000.0f, -1000.0f, -999.0f, -999.0f, -999.0f));

	// Actors bobbing at ocean Z = -25 beneath elevated town mesh (minZ >= -7.5) are pruned in O(log N)
	CHECK(!colaccel::aabbOverlapsBvh(modelSec, true, -1.1f, -1.1f, -26.1f, 1.1f, 1.1f, -23.9f));

	std::mt19937 rng(0xB74CA5E5u);
	std::uniform_real_distribution<float> xyDist(-70.0f, 70.0f);
	std::uniform_real_distribution<float> zDist(-25.0f, 35.0f);
	std::uniform_real_distribution<float> rDist(0.4f, 3.0f);

	int prunedCount = 0;
	int overlapCount = 0;
	for (int q = 0; q < 1000; ++q) {
		const float cx = xyDist(rng);
		const float cy = xyDist(rng);
		const float cz = zDist(rng);
		const float r = rDist(rng);
		const float qMinX = cx - r, qMaxX = cx + r;
		const float qMinY = cy - r, qMaxY = cy + r;
		const float qMinZ = cz - r, qMaxZ = cz + r;

		bool anyTriBoxOverlap = false;
		for (int32_t t = 0; t < numTris; ++t) {
			const TestTri& tri = tris[static_cast<size_t>(t)];
			const TestVec3& a = verts[tri.vA];
			const TestVec3& b = verts[tri.vB];
			const TestVec3& c = verts[tri.vC];
			const float tMinX = std::min({a.x, b.x, c.x});
			const float tMaxX = std::max({a.x, b.x, c.x});
			const float tMinY = std::min({a.y, b.y, c.y});
			const float tMaxY = std::max({a.y, b.y, c.y});
			const float tMinZ = std::min({a.z, b.z, c.z});
			const float tMaxZ = std::max({a.z, b.z, c.z});
			if (!(qMaxX < tMinX || qMinX > tMaxX ||
			      qMaxY < tMinY || qMinY > tMaxY ||
			      qMaxZ < tMinZ || qMinZ > tMaxZ)) {
				anyTriBoxOverlap = true;
				break;
			}
		}

		const bool bvhOverlap = colaccel::aabbOverlapsBvh(
			modelSec, true, qMinX, qMinY, qMinZ, qMaxX, qMaxY, qMaxZ);
		// Zero false negatives allowed: if any triangle AABB touches query box, BVH must report true!
		if (anyTriBoxOverlap) {
			CHECK(bvhOverlap);
			++overlapCount;
		} else if (!bvhOverlap) {
			++prunedCount;
		}
	}
	CHECK(overlapCount > 100);
	CHECK(prunedCount > 300);

	delete[] buf;
}

} // namespace

int main()
{
	testEngineLayoutAndAdaptiveLeafSizing();
	testBvhAndFallbackEquivalenceAgainstBruteForce();
	testLazyInPlaceTriangleReorderPreservesRayResults();
	testCompactAndSmallMeshes();
	testAabbOverlapsBvhZeroFalseNegatives();
	return check::finish();
}
