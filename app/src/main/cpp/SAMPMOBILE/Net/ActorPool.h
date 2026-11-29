#pragma once

#include <Core/Vector.h>
#include "NetTypes.h"
#include "../Game/Actor.h"

#pragma pack(push, 1)
typedef struct _NEW_ACTOR {
	PLAYERID ActorID;
	int iSkin;
	int iCustomSkin;
	sa::CVector vecPos;
	float fAngle;
	float fHealth;
	bool bInvulnerable;
} NEW_ACTOR;
#pragma pack(pop)

class CActorPool {
public:
	CActorPool();
	~CActorPool();

	void New(NEW_ACTOR* pNewActor);
	void Delete(PLAYERID ActorID);

	CActor* GetAt(PLAYERID ActorID)
	{
		if (ActorID < MAX_ACTORS && m_bActorSlotState[ActorID]) {
			if (m_pActors[ActorID]) {
				return m_pActors[ActorID];
			}
		}

		return nullptr;
	}

	PLAYERID FindIDFromGtaPtr(sa::CPed* pPed)
	{
		if (!pPed || m_iLargestActorId < 0) return INVALID_PLAYER_ID;
		const int limit = m_iLargestActorId;
		for (int i = 0; i <= limit && i < MAX_ACTORS; i++) {
			if (m_bActorSlotState[i] && m_pGtaPed[i] == pPed) {
				return static_cast<PLAYERID>(i);
			}
		}

		return INVALID_PLAYER_ID;
	}

	int GetLargestActorId() const { return m_iLargestActorId; }

private:
	void UpdateLargestActorId();

	int m_iLargestActorId = -1;
	CActor* m_pActors[MAX_ACTORS];
	bool m_bActorSlotState[MAX_ACTORS];
	sa::CPed* m_pGtaPed[MAX_ACTORS];
};