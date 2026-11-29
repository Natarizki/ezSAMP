#pragma once

#include "ColFaceGroupCore.h"

#include <SA.h>
#include <Model/Col/ColModel.h>
#include <Model/Col/CollisionData.h>
#include <Model/Col/ColTriangle.h>
#include <Core/Vector.h>

namespace colaccel {

// Builds both engine-compatible TFaceGroup leaves (before m_modelSec) and a hierarchical binary
// BVH (after m_modelSec) in a single heap allocation on a multiple-alloc CColModel.
inline uint8_t* buildFaceGroupsForColModel(sa::CColModel* col)
{
	if (!col || !col->m_pColData || col->m_bIsSingleColDataAlloc) {
		return nullptr;
	}
	sa::CCollisionData* data = col->m_pColData;
	const int32_t numTris = static_cast<int32_t>(data->m_nNumTriangles);
	if (numTris <= 16 || numTris > 32767) {
		return nullptr;
	}
	// Note: CCollisionData::CCollisionData() and CColModel::MakeMultipleAlloc() in Android GTA:SA v2.10
	// memset only 0x30 (arm32) / 0x50 (arm64) bytes of the 0x34 / 0x58-byte struct, leaving m_modelSec
	// uninitialized heap garbage when bHasFaceGroups == 0. Never gate on m_modelSec != nullptr.
	if (!data->m_pVertices || !data->m_pTriangles || data->m_pTrianglePlanes != nullptr ||
	    data->bHasFaceGroups != 0) {
		return nullptr;
	}

	int32_t* countPtr = nullptr;
	uint8_t* buf = buildFaceGroupsAndBvh(data->m_pVertices, data->m_pTriangles, numTris, countPtr);
	if (!buf || !countPtr) {
		return nullptr;
	}

	data->m_modelSec = countPtr;
	data->bHasFaceGroups = 1;
	return buf;
}

inline void detachAndFreeFaceGroups(sa::CColModel* col, uint8_t*& buf) noexcept
{
	if (col && col->m_pColData && buf) {
		col->m_pColData->bHasFaceGroups = 0;
		col->m_pColData->m_modelSec = nullptr;
	}
	delete[] buf;
	buf = nullptr;
}

} // namespace colaccel
