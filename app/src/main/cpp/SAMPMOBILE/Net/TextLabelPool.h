#pragma once

#include <cstdint>
#include <Core/Vector.h>
#include "NetTypes.h"

class ImGuiRenderer;

#pragma pack(push, 1)
typedef struct _TEXT_LABEL {
	char text[2048 + 1];
	uint32_t dwColor;
	sa::CVector vecPos;
	float fDistance;
	uint8_t bTestLOS;
	PLAYERID playerId;
	VEHICLEID vehicleId;
	sa::CVector vecOffsetCoords;
} TEXT_LABEL;
#pragma pack(pop)

class CTextLabelPool {
public:
	CTextLabelPool();
	~CTextLabelPool();

	bool GetSlotState(uint16_t wLabelId)
	{
		if (wLabelId < MAX_TEXT_LABELS && m_bSlotUsed[wLabelId]) {
			return true;
		}

		return false;
	}

	void NewLabel(uint16_t wLabelId, TEXT_LABEL* label);
	void ClearLabel(uint16_t wLabelId);

	void Render(ImGuiRenderer* renderer);

private:
	void Draw(ImGuiRenderer* renderer, float screenX, float screenY, const char* text, uint32_t dwColor);

private:
	TEXT_LABEL m_TextLabels[MAX_TEXT_LABELS];
	bool m_bSlotUsed[MAX_TEXT_LABELS];
	uint32_t m_dwLastLosTick[MAX_TEXT_LABELS];
	bool m_bLastLosVisible[MAX_TEXT_LABELS];
	int m_iLargestLabelId = -1;
};