#include "ActorPool.h"
#include "../Client.h"
#include "../Game/Game.h"
#include "../Game/Util.h"
#include "NetGame.h"
#include "../UI/UI.h"
#include "../UI/SAMPWidgets/Chat.h"
#include <spdlog/spdlog.h>


CActorPool::CActorPool()
{
	for (PLAYERID ActorID = 0; ActorID < MAX_ACTORS; ActorID++) {
		m_pActors[ActorID] = nullptr;
		m_bActorSlotState[ActorID] = false;
		m_pGtaPed[ActorID] = nullptr;
	}
	m_iLargestActorId = -1;
}

void CActorPool::UpdateLargestActorId()
{
	int largest = -1;
	for (int i = MAX_ACTORS - 1; i >= 0; --i) {
		if (m_bActorSlotState[i] && m_pActors[i]) {
			largest = i;
			break;
		}
	}
	m_iLargestActorId = largest;
}

CActorPool::~CActorPool()
{
	for (PLAYERID ActorID = 0; ActorID < MAX_ACTORS; ActorID++) {
		Delete(ActorID);
	}
}

void CActorPool::New(NEW_ACTOR* pNewActor)
{
	if (pNewActor->ActorID >= MAX_ACTORS) return;

	if (m_pActors[pNewActor->ActorID]) {
		if (pUI) pUI->chat()->addDebugMessage("Warning: actor %u was not deleted", pNewActor->ActorID);
		Delete(pNewActor->ActorID);
	}

	auto pActor = new CActor(pNewActor->iSkin,
			pNewActor->vecPos.x,
			pNewActor->vecPos.y,
			pNewActor->vecPos.z,
			pNewActor->fAngle,
			pNewActor->iCustomSkin);

	if (!pActor || !pActor->m_actor) {
		delete pActor;
		return;
	}

	m_pActors[pNewActor->ActorID] = pActor;
	m_pGtaPed[pNewActor->ActorID] = pActor->m_actor;
	m_bActorSlotState[pNewActor->ActorID] = true;
	if (static_cast<int>(pNewActor->ActorID) > m_iLargestActorId) {
		m_iLargestActorId = static_cast<int>(pNewActor->ActorID);
	}
	pActor->SetHealth(pNewActor->fHealth);

	if (pNewActor->bInvulnerable) {
		pActor->SetInvulnerable(true);
	}
	else {
		pActor->SetInvulnerable(false);
	}
}

void CActorPool::Delete(PLAYERID ActorID)
{
	CActor* pActor = GetAt(ActorID);
	if (pActor) {
		m_bActorSlotState[ActorID] = false;
		delete m_pActors[ActorID];
		m_pActors[ActorID] = nullptr;
		m_pGtaPed[ActorID] = nullptr;
		if (static_cast<int>(ActorID) == m_iLargestActorId) {
			UpdateLargestActorId();
		}
	}
}