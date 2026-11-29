#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>
#include <vector>

namespace colaccel {

// Binary-exact GTA:SA TFaceGroup layout verified via arm64 (0x3a0088..0x3a0154) and
// arm32 (0x2dd7b8..0x2dd860) disassembly of CCollision::ProcessColModels:
//   - colData->m_modelSec points to an int32_t holding nFaceGroups.
//   - Immediately BEFORE m_modelSec in memory lie nFaceGroups contiguous 28-byte TFaceGroup
//     records; group[i] is at reinterpret_cast<const TFaceGroup*>(m_modelSec) - (i + 1).
//   - startFace and endFace are signed int16_t inclusive indices into colData->m_pTriangles[].
//   - CCollisionData::RemoveCollisionVolumes() (arm64 0x3a3e14 / arm32 0x2e11da) never frees
//     m_modelSec, so the buffer is safely owned externally and detached before CColModel::~CColModel.
struct TFaceGroup {
	float minX;
	float minY;
	float minZ;
	float maxX;
	float maxY;
	float maxZ;
	int16_t startFace;
	int16_t endFace;
};
static_assert(sizeof(TFaceGroup) == 28, "TFaceGroup must match GTA:SA 28-byte engine layout");

// Embedded flat binary BVH stored immediately AFTER *m_modelSec in buffers built by
// buildFaceGroupsAndBvh(). Native GTA:SA readers (ProcessColModels, SphereCastVsEntity,
// CastShadowEntityXY) only ever read *m_modelSec and negative TFaceGroup indices before it,
// while our raycast hooks authenticate BvhHeader and traverse BvhNode[] in O(log N).
constexpr uint32_t kBvhMagic     = 0x534D4256u; // 'SMBV'
constexpr uint32_t kBvhTagSaltLo = 0xA5C3F179u;
constexpr uint32_t kBvhTagSaltHi = 0x5A3C0E86u;

struct BvhHeader {
	uint32_t magic;
	uint32_t selfTagLo;
	uint32_t selfTagHi;
	uint32_t nodeCount;
};
static_assert(sizeof(BvhHeader) == 16, "BvhHeader must be 16 bytes");

struct BvhNode {
	float minX;
	float minY;
	float minZ;
	float maxX;
	float maxY;
	float maxZ;
	int32_t leftOrStart; // internal (triCount == 0): left child idx; leaf (triCount > 0): startFace
	int16_t rightChild;  // internal (triCount == 0): right child idx; leaf: -1
	int16_t triCount;    // > 0 for leaf, 0 for internal node
};
static_assert(sizeof(BvhNode) == 32, "BvhNode must be 32 bytes");

inline void computeBvhSelfTags(const int32_t* modelSec, uint32_t& outLo, uint32_t& outHi) noexcept
{
	const uint64_t addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(modelSec));
	outLo = static_cast<uint32_t>(addr & 0xFFFFFFFFu) ^ kBvhTagSaltLo;
	outHi = static_cast<uint32_t>(addr >> 32u) ^ kBvhTagSaltHi;
}

// Adaptive leaf size for GTA:SA's native linear TFaceGroup scanners (ProcessColModels,
// SphereCastVsEntity, CastShadowEntityXY): minimizes (nGroups + kHit * leafTris) on huge
// 0.3.DL terrain/building meshes while our raycast hooks descend all the way to 8-tri BVH leaves.
inline int32_t targetEngineLeafTris(int32_t numTris) noexcept
{
	if (numTris <= 512) return 16;
	if (numTris <= 2048) return 24;
	if (numTris <= 8192) return 32;
	return 48;
}

// Pure engine-independent builder shared by production ArtworkStore/ColFaceGroupBuilder and
// host-side native C++ unit tests. Reorders trisInOut[0..numTris) into spatial clusters and
// returns a single owned heap buffer containing [TFaceGroup...] [nGroups] [BvhHeader] [BvhNode...].
template <typename Vec3, typename Tri>
inline uint8_t* buildFaceGroupsAndBvh(const Vec3* verts, Tri* trisInOut, int32_t numTris, int32_t*& outModelSec)
{
	outModelSec = nullptr;
	if (!verts || !trisInOut || numTris <= 16 || numTris > 32767) {
		return nullptr;
	}

	struct TriEntry {
		Tri tri;
		float cx, cy, cz;
		float minX, minY, minZ;
		float maxX, maxY, maxZ;
	};

	std::vector<TriEntry> work;
	work.resize(static_cast<size_t>(numTris));

	for (int32_t i = 0; i < numTris; ++i) {
		const Tri& t = trisInOut[i];
		const int32_t vA = static_cast<int32_t>(t.vA);
		const int32_t vB = static_cast<int32_t>(t.vB);
		const int32_t vC = static_cast<int32_t>(t.vC);
		if (vA < 0 || vB < 0 || vC < 0 ||
		    vA > 65535 || vB > 65535 || vC > 65535) {
			return nullptr;
		}
		const Vec3& a = verts[vA];
		const Vec3& b = verts[vB];
		const Vec3& c = verts[vC];
		if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z) ||
		    !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z) ||
		    !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
			return nullptr;
		}
		TriEntry& e = work[static_cast<size_t>(i)];
		e.tri = t;
		e.minX = std::min({a.x, b.x, c.x});
		e.minY = std::min({a.y, b.y, c.y});
		e.minZ = std::min({a.z, b.z, c.z});
		e.maxX = std::max({a.x, b.x, c.x});
		e.maxY = std::max({a.y, b.y, c.y});
		e.maxZ = std::max({a.z, b.z, c.z});
		e.cx = (e.minX + e.maxX) * 0.5f;
		e.cy = (e.minY + e.maxY) * 0.5f;
		e.cz = (e.minZ + e.maxZ) * 0.5f;
	}

	constexpr int32_t kBvhLeafTris = 8;
	constexpr int32_t kMaxBvhDepth = 12; // <= 4096 leaves, <= 8191 total nodes (fits int16_t)
	constexpr float kBoxPad = 1.0e-3f;

	struct SpanRange {
		int32_t begin = 0;
		int32_t end = 0;
	};

	std::vector<BvhNode> bvhNodes;
	std::vector<SpanRange> nodeSpans;
	const size_t estLeaves = static_cast<size_t>((numTris + kBvhLeafTris - 1) / kBvhLeafTris);
	bvhNodes.reserve(estLeaves * 2u);
	nodeSpans.reserve(estLeaves * 2u);

	auto buildBvh = [&](auto& self, int32_t begin, int32_t end, int32_t depth) -> int32_t {
		const int32_t count = end - begin;
		if (count <= 0) {
			return -1;
		}

		const int32_t myIdx = static_cast<int32_t>(bvhNodes.size());
		bvhNodes.push_back(BvhNode{});
		nodeSpans.push_back(SpanRange{begin, end});

		float cMinX = work[begin].cx, cMaxX = cMinX;
		float cMinY = work[begin].cy, cMaxY = cMinY;
		float cMinZ = work[begin].cz, cMaxZ = cMinZ;
		for (int32_t i = begin + 1; i < end; ++i) {
			const TriEntry& e = work[i];
			if (e.cx < cMinX) cMinX = e.cx; else if (e.cx > cMaxX) cMaxX = e.cx;
			if (e.cy < cMinY) cMinY = e.cy; else if (e.cy > cMaxY) cMaxY = e.cy;
			if (e.cz < cMinZ) cMinZ = e.cz; else if (e.cz > cMaxZ) cMaxZ = e.cz;
		}

		const float extX = cMaxX - cMinX;
		const float extY = cMaxY - cMinY;
		const float extZ = cMaxZ - cMinZ;
		int axis = 0;
		float maxExt = extX;
		if (extY > maxExt) { axis = 1; maxExt = extY; }
		if (extZ > maxExt) { axis = 2; maxExt = extZ; }

		if (count <= kBvhLeafTris || depth >= kMaxBvhDepth || maxExt < 1.0e-4f) {
			float bMinX = work[begin].minX, bMaxX = work[begin].maxX;
			float bMinY = work[begin].minY, bMaxY = work[begin].maxY;
			float bMinZ = work[begin].minZ, bMaxZ = work[begin].maxZ;
			for (int32_t i = begin + 1; i < end; ++i) {
				const TriEntry& e = work[i];
				if (e.minX < bMinX) bMinX = e.minX;
				if (e.minY < bMinY) bMinY = e.minY;
				if (e.minZ < bMinZ) bMinZ = e.minZ;
				if (e.maxX > bMaxX) bMaxX = e.maxX;
				if (e.maxY > bMaxY) bMaxY = e.maxY;
				if (e.maxZ > bMaxZ) bMaxZ = e.maxZ;
			}
			BvhNode& leaf = bvhNodes[static_cast<size_t>(myIdx)];
			leaf.minX = bMinX - kBoxPad;
			leaf.minY = bMinY - kBoxPad;
			leaf.minZ = bMinZ - kBoxPad;
			leaf.maxX = bMaxX + kBoxPad;
			leaf.maxY = bMaxY + kBoxPad;
			leaf.maxZ = bMaxZ + kBoxPad;
			leaf.leftOrStart = begin;
			leaf.rightChild = -1;
			leaf.triCount = static_cast<int16_t>(count);
			return myIdx;
		}

		const int32_t mid = begin + count / 2;
		if (axis == 0) {
			std::nth_element(work.begin() + begin, work.begin() + mid, work.begin() + end,
				[](const TriEntry& a, const TriEntry& b) { return a.cx < b.cx; });
		} else if (axis == 1) {
			std::nth_element(work.begin() + begin, work.begin() + mid, work.begin() + end,
				[](const TriEntry& a, const TriEntry& b) { return a.cy < b.cy; });
		} else {
			std::nth_element(work.begin() + begin, work.begin() + mid, work.begin() + end,
				[](const TriEntry& a, const TriEntry& b) { return a.cz < b.cz; });
		}

		const int32_t leftIdx = self(self, begin, mid, depth + 1);
		const int32_t rightIdx = self(self, mid, end, depth + 1);

		const BvhNode& L = bvhNodes[static_cast<size_t>(leftIdx)];
		const BvhNode& R = bvhNodes[static_cast<size_t>(rightIdx)];
		BvhNode& inner = bvhNodes[static_cast<size_t>(myIdx)];
		inner.minX = std::min(L.minX, R.minX);
		inner.minY = std::min(L.minY, R.minY);
		inner.minZ = std::min(L.minZ, R.minZ);
		inner.maxX = std::max(L.maxX, R.maxX);
		inner.maxY = std::max(L.maxY, R.maxY);
		inner.maxZ = std::max(L.maxZ, R.maxZ);
		inner.leftOrStart = leftIdx;
		inner.rightChild = static_cast<int16_t>(rightIdx);
		inner.triCount = 0;
		return myIdx;
	};

	buildBvh(buildBvh, 0, numTris, 0);
	if (bvhNodes.empty() || bvhNodes.size() > 16384u) {
		return nullptr;
	}

	const int32_t engineLeafTris = targetEngineLeafTris(numTris);
	std::vector<TFaceGroup> groups;
	groups.reserve(static_cast<size_t>((numTris + engineLeafTris - 1) / engineLeafTris));

	auto collectGroups = [&](auto& self, int32_t nodeIdx) -> void {
		const BvhNode& n = bvhNodes[static_cast<size_t>(nodeIdx)];
		const SpanRange& sp = nodeSpans[static_cast<size_t>(nodeIdx)];
		const int32_t spanCount = sp.end - sp.begin;
		if (n.triCount > 0 || spanCount <= engineLeafTris) {
			TFaceGroup fg{};
			fg.minX = n.minX;
			fg.minY = n.minY;
			fg.minZ = n.minZ;
			fg.maxX = n.maxX;
			fg.maxY = n.maxY;
			fg.maxZ = n.maxZ;
			fg.startFace = static_cast<int16_t>(sp.begin);
			fg.endFace = static_cast<int16_t>(sp.end - 1);
			groups.push_back(fg);
			return;
		}
		self(self, n.leftOrStart);
		self(self, static_cast<int32_t>(n.rightChild));
	};

	collectGroups(collectGroups, 0);
	if (groups.empty() || groups.size() > 4096u) {
		return nullptr;
	}

	const size_t nGroups = groups.size();
	const size_t nNodes = bvhNodes.size();
	const size_t fgBytes = nGroups * sizeof(TFaceGroup);
	const size_t bufBytes = fgBytes + sizeof(int32_t) + sizeof(BvhHeader) + nNodes * sizeof(BvhNode);
	auto* buf = new (std::nothrow) uint8_t[bufBytes];
	if (!buf) {
		return nullptr;
	}

	for (int32_t i = 0; i < numTris; ++i) {
		trisInOut[i] = work[static_cast<size_t>(i)].tri;
	}

	// Store reversed before m_modelSec so groupsEnd[-(g + 1)] == groups[g] in ascending face order.
	auto* fgDst = reinterpret_cast<TFaceGroup*>(buf);
	for (size_t i = 0; i < nGroups; ++i) {
		fgDst[nGroups - 1u - i] = groups[i];
	}

	auto* countPtr = reinterpret_cast<int32_t*>(buf + fgBytes);
	*countPtr = static_cast<int32_t>(nGroups);

	auto* hdr = reinterpret_cast<BvhHeader*>(countPtr + 1);
	hdr->magic = kBvhMagic;
	computeBvhSelfTags(countPtr, hdr->selfTagLo, hdr->selfTagHi);
	hdr->nodeCount = static_cast<uint32_t>(nNodes);

	std::memcpy(hdr + 1, bvhNodes.data(), nNodes * sizeof(BvhNode));

	outModelSec = countPtr;
	return buf;
}

inline const BvhNode* getEmbeddedBvh(const int32_t* modelSec, bool allowEmbeddedBvh, uint32_t& outNodeCount) noexcept
{
	outNodeCount = 0;
	if (!allowEmbeddedBvh || !modelSec) {
		return nullptr;
	}
	const auto* hdr = reinterpret_cast<const BvhHeader*>(modelSec + 1);
	if (hdr->magic != kBvhMagic) {
		return nullptr;
	}
	uint32_t expLo = 0, expHi = 0;
	computeBvhSelfTags(modelSec, expLo, expHi);
	if (hdr->selfTagLo != expLo || hdr->selfTagHi != expHi) {
		return nullptr;
	}
	if (hdr->nodeCount < 1u || hdr->nodeCount > 16384u) {
		return nullptr;
	}
	outNodeCount = hdr->nodeCount;
	return reinterpret_cast<const BvhNode*>(hdr + 1);
}

// Returns true if query AABB [qMin..qMax] overlaps at least one leaf node in the embedded
// binary BVH. Returns true conservatively when no embedded BVH is present on modelSec.
inline bool aabbOverlapsBvh(const int32_t* modelSec, bool allowEmbeddedBvh,
	float qMinX, float qMinY, float qMinZ,
	float qMaxX, float qMaxY, float qMaxZ) noexcept
{
	uint32_t nodeCount = 0;
	const BvhNode* nodes = getEmbeddedBvh(modelSec, allowEmbeddedBvh, nodeCount);
	if (!nodes) {
		return true;
	}

	auto overlapsNode = [&](const BvhNode& n) noexcept -> bool {
		return !(qMaxX < n.minX || qMinX > n.maxX ||
		         qMaxY < n.minY || qMinY > n.maxY ||
		         qMaxZ < n.minZ || qMinZ > n.maxZ);
	};

	if (!overlapsNode(nodes[0])) {
		return false;
	}
	if (nodes[0].triCount > 0) {
		return true;
	}

	int32_t stack[64];
	int sp = 0;
	stack[sp++] = 0;
	while (sp > 0) {
		const BvhNode& node = nodes[stack[--sp]];
		if (node.triCount > 0) {
			return true;
		}
		const int32_t left = node.leftOrStart;
		if (left >= 0 && static_cast<uint32_t>(left) < nodeCount && overlapsNode(nodes[left])) {
			if (nodes[left].triCount > 0) return true;
			if (sp >= 64) return true;
			stack[sp++] = left;
		}
		const int32_t right = static_cast<int32_t>(node.rightChild);
		if (right >= 0 && static_cast<uint32_t>(right) < nodeCount && overlapsNode(nodes[right])) {
			if (nodes[right].triCount > 0) return true;
			if (sp >= 64) return true;
			stack[sp++] = right;
		}
	}
	return false;
}

// Precomputed inverse-direction slab state for testing one ray segment against many AABBs
// without repeating 3 floating-point divisions per box.
struct RaySlab {
	float sx, sy, sz;
	float invX, invY, invZ;
	bool parX, parY, parZ;

	static RaySlab fromCoords(float startX, float startY, float startZ,
		float endX, float endY, float endZ) noexcept
	{
		const float dx = endX - startX;
		const float dy = endY - startY;
		const float dz = endZ - startZ;
		RaySlab r{};
		r.sx = startX;
		r.sy = startY;
		r.sz = startZ;
		r.parX = std::fabs(dx) < 1.0e-8f;
		r.parY = std::fabs(dy) < 1.0e-8f;
		r.parZ = std::fabs(dz) < 1.0e-8f;
		r.invX = r.parX ? 0.0f : (1.0f / dx);
		r.invY = r.parY ? 0.0f : (1.0f / dy);
		r.invZ = r.parZ ? 0.0f : (1.0f / dz);
		return r;
	}

	template <typename Vec3>
	static RaySlab fromSegment(const Vec3& start, const Vec3& end) noexcept
	{
		return fromCoords(start.x, start.y, start.z, end.x, end.y, end.z);
	}
};

inline bool intersectAabbSlab(const RaySlab& r,
	float minX, float minY, float minZ,
	float maxX, float maxY, float maxZ,
	float maxT, float& outTMin) noexcept
{
	float tmin = 0.0f;
	float tmax = maxT;
	if (tmax < 0.0f) {
		return false;
	}

	if (r.parX) {
		if (r.sx < minX || r.sx > maxX) return false;
	} else {
		float t1 = (minX - r.sx) * r.invX;
		float t2 = (maxX - r.sx) * r.invX;
		if (t1 > t2) std::swap(t1, t2);
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return false;
	}

	if (r.parY) {
		if (r.sy < minY || r.sy > maxY) return false;
	} else {
		float t1 = (minY - r.sy) * r.invY;
		float t2 = (maxY - r.sy) * r.invY;
		if (t1 > t2) std::swap(t1, t2);
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return false;
	}

	if (r.parZ) {
		if (r.sz < minZ || r.sz > maxZ) return false;
	} else {
		float t1 = (minZ - r.sz) * r.invZ;
		float t2 = (maxZ - r.sz) * r.invZ;
		if (t1 > t2) std::swap(t1, t2);
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return false;
	}

	outTMin = tmin;
	return true;
}

template <typename Vec3>
inline bool segmentIntersectsFaceGroup(const Vec3& s, const Vec3& d,
	const TFaceGroup& fg) noexcept
{
	const RaySlab ray = RaySlab::fromCoords(s.x, s.y, s.z, s.x + d.x, s.y + d.y, s.z + d.z);
	float tMin = 0.0f;
	return intersectAabbSlab(ray, fg.minX, fg.minY, fg.minZ, fg.maxX, fg.maxY, fg.maxZ, 1.0f, tMin);
}

inline float clampRayHorizon(float bestDist) noexcept
{
	if (!std::isfinite(bestDist) || bestDist >= 1.0f) {
		return 1.0f;
	}
	if (bestDist <= 0.0f) {
		return 1.0e-5f;
	}
	return std::min(1.0f, bestDist + 1.0e-5f);
}

// Closest-hit traversal (ProcessVerticalLine / ProcessLineOfSight):
// Uses embedded binary BVH in near-child-first order with dynamic ioBestDist horizon tightening
// when present, falling back to vanilla TFaceGroup leaves for stock .col models.
// Returns true if embedded BVH was used, false if vanilla TFaceGroup scan was used.
template <typename LeafVisitor>
inline bool traverseClosestHit(const int32_t* modelSec, bool allowEmbeddedBvh,
	const RaySlab& ray, int32_t numTris, float& ioBestDist, LeafVisitor&& visitLeaf)
{
	uint32_t nodeCount = 0;
	if (const BvhNode* nodes = getEmbeddedBvh(modelSec, allowEmbeddedBvh, nodeCount)) {
		struct StackEntry {
			int32_t idx;
			float tMin;
		};
		StackEntry stack[64];
		int sp = 0;

		float rootTMin = 0.0f;
		if (!intersectAabbSlab(ray,
				nodes[0].minX, nodes[0].minY, nodes[0].minZ,
				nodes[0].maxX, nodes[0].maxY, nodes[0].maxZ,
				clampRayHorizon(ioBestDist), rootTMin)) {
			return true;
		}
		stack[sp++] = {0, rootTMin};

		while (sp > 0) {
			const StackEntry cur = stack[--sp];
			const float horizon = clampRayHorizon(ioBestDist);
			if (cur.tMin > horizon) {
				continue;
			}
			const BvhNode& node = nodes[cur.idx];
			if (node.triCount > 0) {
				int32_t start = node.leftOrStart;
				int32_t end = start + static_cast<int32_t>(node.triCount) - 1;
				if (start < 0) start = 0;
				if (end >= numTris) end = numTris - 1;
				if (start <= end) {
					visitLeaf(start, end);
				}
				continue;
			}

			const int32_t left = node.leftOrStart;
			const int32_t right = static_cast<int32_t>(node.rightChild);
			float tMinL = 0.0f, tMinR = 0.0f;
			const bool hitL = (left >= 0 && static_cast<uint32_t>(left) < nodeCount) &&
				intersectAabbSlab(ray,
					nodes[left].minX, nodes[left].minY, nodes[left].minZ,
					nodes[left].maxX, nodes[left].maxY, nodes[left].maxZ,
					horizon, tMinL);
			const bool hitR = (right >= 0 && static_cast<uint32_t>(right) < nodeCount) &&
				intersectAabbSlab(ray,
					nodes[right].minX, nodes[right].minY, nodes[right].minZ,
					nodes[right].maxX, nodes[right].maxY, nodes[right].maxZ,
					horizon, tMinR);

			if (hitL && hitR) {
				if (tMinL <= tMinR) {
					if (sp + 2 <= 64) {
						stack[sp++] = {right, tMinR};
						stack[sp++] = {left, tMinL};
					}
				} else {
					if (sp + 2 <= 64) {
						stack[sp++] = {left, tMinL};
						stack[sp++] = {right, tMinR};
					}
				}
			} else if (hitL) {
				if (sp < 64) stack[sp++] = {left, tMinL};
			} else if (hitR) {
				if (sp < 64) stack[sp++] = {right, tMinR};
			}
		}
		return true;
	}

	const int32_t nGroups = *modelSec;
	const auto* groupsEnd = reinterpret_cast<const TFaceGroup*>(modelSec);
	for (int32_t g = 0; g < nGroups; ++g) {
		const TFaceGroup& fg = groupsEnd[-(g + 1)];
		float tMin = 0.0f;
		if (!intersectAabbSlab(ray, fg.minX, fg.minY, fg.minZ, fg.maxX, fg.maxY, fg.maxZ,
				clampRayHorizon(ioBestDist), tMin)) {
			continue;
		}
		int32_t start = static_cast<int32_t>(fg.startFace);
		int32_t end = static_cast<int32_t>(fg.endFace);
		if (start < 0) start = 0;
		if (end >= numTris) end = numTris - 1;
		if (start <= end) {
			visitLeaf(start, end);
		}
	}
	return false;
}

// Boolean any-hit traversal (CCollision::TestLineOfSight):
// Terminates immediately and returns true on the very first triangle hit.
template <typename LeafPredicate>
inline bool traverseAnyHit(const int32_t* modelSec, bool allowEmbeddedBvh,
	const RaySlab& ray, int32_t numTris, bool& outUsedBvh, LeafPredicate&& testLeaf)
{
	uint32_t nodeCount = 0;
	if (const BvhNode* nodes = getEmbeddedBvh(modelSec, allowEmbeddedBvh, nodeCount)) {
		outUsedBvh = true;
		int32_t stack[64];
		int sp = 0;

		float rootTMin = 0.0f;
		if (!intersectAabbSlab(ray,
				nodes[0].minX, nodes[0].minY, nodes[0].minZ,
				nodes[0].maxX, nodes[0].maxY, nodes[0].maxZ,
				1.0f, rootTMin)) {
			return false;
		}
		stack[sp++] = 0;

		while (sp > 0) {
			const int32_t idx = stack[--sp];
			const BvhNode& node = nodes[idx];
			if (node.triCount > 0) {
				int32_t start = node.leftOrStart;
				int32_t end = start + static_cast<int32_t>(node.triCount) - 1;
				if (start < 0) start = 0;
				if (end >= numTris) end = numTris - 1;
				if (start <= end && testLeaf(start, end)) {
					return true;
				}
				continue;
			}

			const int32_t left = node.leftOrStart;
			const int32_t right = static_cast<int32_t>(node.rightChild);
			float tMinL = 0.0f, tMinR = 0.0f;
			const bool hitL = (left >= 0 && static_cast<uint32_t>(left) < nodeCount) &&
				intersectAabbSlab(ray,
					nodes[left].minX, nodes[left].minY, nodes[left].minZ,
					nodes[left].maxX, nodes[left].maxY, nodes[left].maxZ,
					1.0f, tMinL);
			const bool hitR = (right >= 0 && static_cast<uint32_t>(right) < nodeCount) &&
				intersectAabbSlab(ray,
					nodes[right].minX, nodes[right].minY, nodes[right].minZ,
					nodes[right].maxX, nodes[right].maxY, nodes[right].maxZ,
					1.0f, tMinR);

			if (hitL && hitR) {
				if (tMinL <= tMinR) {
					if (sp + 2 <= 64) {
						stack[sp++] = right;
						stack[sp++] = left;
					}
				} else {
					if (sp + 2 <= 64) {
						stack[sp++] = left;
						stack[sp++] = right;
					}
				}
			} else if (hitL) {
				if (sp < 64) stack[sp++] = left;
			} else if (hitR) {
				if (sp < 64) stack[sp++] = right;
			}
		}
		return false;
	}

	outUsedBvh = false;
	const int32_t nGroups = *modelSec;
	const auto* groupsEnd = reinterpret_cast<const TFaceGroup*>(modelSec);
	for (int32_t g = 0; g < nGroups; ++g) {
		const TFaceGroup& fg = groupsEnd[-(g + 1)];
		float tMin = 0.0f;
		if (!intersectAabbSlab(ray, fg.minX, fg.minY, fg.minZ, fg.maxX, fg.maxY, fg.maxZ,
				1.0f, tMin)) {
			continue;
		}
		int32_t start = static_cast<int32_t>(fg.startFace);
		int32_t end = static_cast<int32_t>(fg.endFace);
		if (start < 0) start = 0;
		if (end >= numTris) end = numTris - 1;
		if (start <= end && testLeaf(start, end)) {
			return true;
		}
	}
	return false;
}

} // namespace colaccel
