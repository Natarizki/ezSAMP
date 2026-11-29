#include "HookDomains.h"
#include "../Hooks.h"
#include "../Camera.h"
#include "../Font.h"
#include "../Game.h"
#include "../ObjectUVAnim.h"
#include "../PerfDiag.h"
#include "../PlayerPed.h"
#include "../RGBA.h"
#include "../TouchCombat.h"
#include "../TouchWidgets.h"
#include "../ThreadOptimizer.h"
#include "../Util.h"
#include "../Engine/PatchRegistry.h"
#include "../Engine/Symbols.h"
#include "../../Addr.h"
#include "../../UI/UI.h"
#include "../../UI/TouchHud/TouchHud.h"
#include "../../UI/SAMPWidgets/Chat.h"
#include "../../UI/SAMPWidgets/Keyboard.h"
#include "../../Net/NetGame.h"
#include "../../Net/TextDrawPool.h"
#include "../../Net/VehiclePool.h"
#include "../../Java/Java.h"
#include "../../Java/EditObject.h"
#include "../../Client.h"
#include "../../Settings.h"
#include <Memory.h>
#include <SA.h>
#include <RakNet/RakClientInterface.h>
#include <spdlog/spdlog.h>
#include <sys/sysinfo.h>
#include <sys/system_properties.h>
#include <unistd.h>
#include <atomic>
#include <cctype>
#include <thread>

DECL_HOOK(void, CTimer_StartUserPause)
{
	if (pUI)
	{
		pUI->setVisible(false);
	}

	if (g_java && pNetGame)
	{
		g_java->setPauseState(true);
	}

	if (auto* userPause = eng::as<bool *>(eng::Sym::CTimer_m_UserPause))
	{
		*userPause = true;
	}
}

DECL_HOOK(void, CTimer_EndUserPause)
{
	if (pUI)
	{
		pUI->setVisible(true);
	}

	if (g_java && pNetGame)
	{
		g_java->setPauseState(false);
	}

	if (auto* userPause = eng::as<bool *>(eng::Sym::CTimer_m_UserPause))
	{
		*userPause = false;
	}
}

unsigned int *msCollected;
unsigned int curMS;

static std::atomic<bool> s_bPendingAdjustableHud{false};
static bool s_bWatchingAdjustableHudExit = false;
static std::atomic<bool> s_bAllowInitialWorldBoot{false};
static std::atomic<bool> s_bExitRequested{false};

void Hooks::openAdjustableHud()
{
	s_bPendingAdjustableHud.store(true);
}

void Hooks::allowInitialWorldBoot()
{
	s_bAllowInitialWorldBoot.store(true, std::memory_order_release);
}

// Unified graceful exit path (aligned with PC SA-MP GameHookDeferGameShutdown + /q):
// Prevents MainGameFunc from exiting its loop into DoGameRestart -> CGame::Shutdown ->
// CAudioEngine::Shutdown (OpenSLES/BASS HAL hang on emulators) -> OS_ApplicationEvent UAF.
void Hooks::requestGracefulExit(const char* reason)
{
	if (sa::RsGlobal) {
		sa::RsGlobal->quit = 0;
	}

	if (s_bExitRequested.exchange(true, std::memory_order_acq_rel)) {
		return;
	}

	spdlog::info("Requesting graceful game exit ({})", reason ? reason : "unknown");

	if (pNetGame && pNetGame->GetRakClient()) {
		pNetGame->GetRakClient()->Disconnect(100);
	}

	if (auto logger = spdlog::default_logger()) {
		logger->flush();
	}

	std::thread([]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		_exit(0);
	}).detach();

	if (g_java) {
		g_java->exitGame();
	}
	else {
		_exit(0);
	}
}

DECL_HOOK(void, MainMenuScreen_OnExit, void* _this)
{
	(void) _this;
	Hooks::requestGracefulExit("MainMenuScreen::OnExit");
}

DECL_HOOK(void, QuitApp)
{
	Hooks::requestGracefulExit("QuitApp");
}

DECL_HOOK(bool, DoGameRestart)
{
	// MainGameFunc calls DoGameRestart() both on initial world boot (m_bWantToRestart == 1,
	// RsGlobal->quit == 0 -> sets gGameState = 8 and returns true) and on exit
	// (RsGlobal->quit != 0 -> runs CGame::Shutdown + CAudioEngine::Shutdown and returns false).
	if (sa::RsGlobal && sa::RsGlobal->quit != 0) {
		Hooks::requestGracefulExit("DoGameRestart:quit");
		return false;
	}
	return DoGameRestart();
}

DECL_HOOK(void, MainMenuScreen_OnStartGame, void* _this)
{
	if (!Client::offlineMode()) {
		spdlog::info("Blocked singleplayer Start Game menu in online session");
		return;
	}
	MainMenuScreen_OnStartGame(_this);
}

DECL_HOOK(void, Menu_NewGame)
{
	if (!Client::offlineMode() && !s_bAllowInitialWorldBoot.exchange(false, std::memory_order_acq_rel)) {
		spdlog::info("Blocked singleplayer Menu_NewGame in online session");
		return;
	}
	Menu_NewGame();
}

DECL_HOOK(void, StartGameScreen_OnLoadGame, void* _this)
{
	if (!Client::offlineMode()) {
		return;
	}
	StartGameScreen_OnLoadGame(_this);
}

DECL_HOOK(void, StartGameScreen_OnDeleteGame, void* _this)
{
	if (!Client::offlineMode()) {
		return;
	}
	StartGameScreen_OnDeleteGame(_this);
}

// GTA:SA v2.10 runs the frontend/menu on a separate frame path
// (DoGameState -> RsEventHandler -> AppEventHandler -> FrontendIdle) that
// never reaches Idle()/Render2dStuff(). Client::process() therefore has to
// be driven from here as well or StartGame() can never fire and the client
// sits in the menu forever behind the Java loading overlay.
static bool s_clientProcessedThisFrame = false;
extern volatile pid_t g_gameThreadTid;

DECL_HOOK(void, FrontendIdle)
{
	static bool fired = false;
	if (!fired) {
		fired = true;
		g_gameThreadTid = gettid();
		spdlog::info("hook fired: FrontendIdle tid={}", (int) g_gameThreadTid);
	}
	FrontendIdle();

	if (sa::RsGlobal && sa::RsGlobal->quit != 0) {
		Hooks::requestGracefulExit("FrontendIdle:RsGlobal.quit");
		return;
	}

	if (s_bWatchingAdjustableHudExit) {
		auto* pAdjInst = eng::as<uintptr_t*>(eng::Sym::CAdjustableHUD_m_pInstance);
		if (pAdjInst && *pAdjInst == 0) {
			s_bWatchingAdjustableHudExit = false;
			eng::fn::Menu_SwitchOffToGame();
			DisableAllStockTouchControls();
		}
	}

	Client::process(false);
}

DECL_HOOK(void, Render2dStuff)
{
	static bool fired = false;
	if (!fired) {
		fired = true;
		spdlog::info("hook fired: Render2dStuff tid={}", (int) gettid());
	}

	// Clean 3D Game-Only Screenshot: capture right before 2D GTA HUD, touch
	// widgets, and SA-MP ImGui Chat/UI are drawn over the 3D scene.
	if (ConsumePendingScreenshot(1)) {
		CaptureCurrentFramebufferToPng(1);
	}

	Render2dStuff();

	s_clientProcessedThisFrame = true;
	Client::process(true);

	// Periodic sweep: ensure stock GTA touch controls remain disabled after gamemode restarts / AML hooks
	{
		static int wdFrames = 0;
		if (++wdFrames >= 60) {
			wdFrames = 0;
			if ((pNetGame || Client::offlineMode()) && pGame && GamePool_FindPlayerPed() && !Game::IsGamePaused()) {
				DisableAllStockTouchControls();
			}
		}
	}

	if (Settings::displayfps() && msCollected)
	{
		msCollected[curMS++ % 0x28] = eng::fn::OS_TimeMS();

		const unsigned int spanMs = msCollected[(curMS - 1) % 0x28] - msCollected[curMS % 0x28];
		const float fps = (spanMs > 0) ? (39000.0f / static_cast<float>(spanMs)) : 0.0f;

		// Sample process VmRSS and system physical RAM at 1 Hz (zero mallinfo2 inaccuracies)
		static uint32_t s_lastMemSampleMs = 0;
		static long long s_gameRssMB = 0;
		static double s_sysUsedGB = 0.0;
		static double s_sysTotalGB = 0.0;
		static char s_sysLabel[48] = "";

		if (s_sysLabel[0] == '\0') {
			char rel[PROP_VALUE_MAX] = {};
			__system_property_get("ro.build.version.release", rel);
			char cleanRel[16] = {};
			size_t outIdx = 0;
			for (size_t i = 0; rel[i] != '\0' && outIdx + 1 < sizeof(cleanRel); ++i) {
				const unsigned char ch = static_cast<unsigned char>(rel[i]);
				if (std::isalnum(ch) || ch == '.') {
					cleanRel[outIdx++] = static_cast<char>(std::toupper(ch));
				}
			}
			cleanRel[outIdx] = '\0';
			snprintf(s_sysLabel, sizeof(s_sysLabel), "SYS: ANDROID %s %s",
					cleanRel[0] ? cleanRel : "OS",
					VER_x32 ? "ARM32" : "ARM64");
		}

		const uint32_t nowMs = GetTickCount();
		if (s_lastMemSampleMs == 0 || (nowMs - s_lastMemSampleMs) >= 1000u) {
			s_lastMemSampleMs = nowMs;

			// 1. True resident RAM of this :game process via /proc/self/statm
			long long rssBytes = 0;
			if (FILE* statm = fopen("/proc/self/statm", "r")) {
				unsigned long long sizePages = 0, rssPages = 0;
				if (fscanf(statm, "%llu %llu", &sizePages, &rssPages) == 2) {
					const long pageSz = sysconf(_SC_PAGESIZE);
					if (pageSz > 0) {
						rssBytes = static_cast<long long>(rssPages) * static_cast<long long>(pageSz);
					}
				}
				fclose(statm);
			}
			s_gameRssMB = rssBytes / (1024LL * 1024LL);

			// 2. System physical RAM used / total via /proc/meminfo
			long long memTotalKb = 0;
			long long memAvailKb = -1;
			if (FILE* meminfo = fopen("/proc/meminfo", "r")) {
				char line[128];
				while (fgets(line, sizeof(line), meminfo)) {
					if (strncmp(line, "MemTotal:", 9) == 0) {
						memTotalKb = strtoll(line + 9, nullptr, 10);
					} else if (strncmp(line, "MemAvailable:", 13) == 0) {
						memAvailKb = strtoll(line + 13, nullptr, 10);
					}
					if (memTotalKb > 0 && memAvailKb >= 0) break;
				}
				fclose(meminfo);
			}
			if (memTotalKb > 0) {
				s_sysTotalGB = static_cast<double>(memTotalKb) / (1024.0 * 1024.0);
				if (memAvailKb >= 0 && memAvailKb <= memTotalKb) {
					s_sysUsedGB = static_cast<double>(memTotalKb - memAvailKb) / (1024.0 * 1024.0);
				}
			}
		}

		RGBA bgColor = {0, 0, 0, 0};
		RGBA dropColor = {0, 0, 0, 200};
		RGBA textColor = {255, 255, 255, 255};
		const float xPos = (static_cast<float>(sa::RsGlobal->screenWidth) / 640.0f) * 5.0f;
		const float yScale = static_cast<float>(sa::RsGlobal->screenHeight) / 448.0f;

		auto printStatRow = [&](float yVirt, const char* text) {
			CFont::SetBackground(0, 0);
			CFont::SetBackgroundColor(&bgColor);
			CFont::SetScale(1.08f * 0.52f, 1.08f);
			CFont::SetOrientation(1);
			CFont::SetJustify(0);
			CFont::SetWrapX(640.0f);
			CFont::SetProportional(1);
			CFont::SetFontStyle(1);
			CFont::SetEdge(0);
			CFont::SetDropColor(&dropColor);
			CFont::SetDropShadowPosition(1);
			CFont::SetColor(&textColor);
			CFont::PrintString(xPos, yScale * yVirt, text);
		};

		char szFps[48];
		snprintf(szFps, sizeof(szFps), "FPS: %.1f", fps);
		printStatRow(198.0f, szFps);

		char szMem[64];
		if (s_sysTotalGB > 0.1) {
			snprintf(szMem, sizeof(szMem), "MEM: %lldMB (RAM %.1f/%.1fG)",
					s_gameRssMB, s_sysUsedGB, s_sysTotalGB);
		} else {
			snprintf(szMem, sizeof(szMem), "MEM: %lld MB", s_gameRssMB);
		}
		printStatRow(209.0f, szMem);

		printStatRow(220.0f, s_sysLabel);
		CFont::SetDropShadowPosition(0);
	}
}

static RwCamera* (*Idle_RwCameraEndUpdate_orig)(RwCamera* camera) = nullptr;
static RwCamera* Idle_RwCameraEndUpdate_hook(RwCamera* camera)
{
	if (pUI)
	{
		bool bCaptureWithHud = ConsumePendingScreenshot(0);
		if (bCaptureWithHud) {
			TouchHud::setScreenshotHidden(true);
		}

		pUI->render();

		if (bCaptureWithHud) {
			CaptureCurrentFramebufferToPng(0);
			TouchHud::setScreenshotHidden(false);
		}
	}

	return Idle_RwCameraEndUpdate_orig ? Idle_RwCameraEndUpdate_orig(camera) : RwCameraEndUpdate(camera);
}

DECL_HOOK(uint32_t, Idle, void *param, bool firstFrame)
{
	static bool fired = false;
	if (!fired) {
		fired = true;
		g_gameThreadTid = gettid();
		spdlog::info("hook fired: Idle tid={}", (int) g_gameThreadTid);
	}
	SanitizeAllAlphaLinkLists();
	s_clientProcessedThisFrame = false;
	uint32_t result = Idle(param, firstFrame);
	if (sa::RsGlobal && sa::RsGlobal->quit != 0) {
		Hooks::requestGracefulExit("Idle:RsGlobal.quit");
		return result;
	}
	if (!s_clientProcessedThisFrame) {
		Client::process(false);
	}

#if SAMP_ENABLE_PERF_DIAG
	if (pNetGame) {
		CObjectPool *pObjPool = pNetGame->GetObjectPool();
		const int largestObjId = pObjPool ? pObjPool->GetLargestObjectId() : -1;
		const uint64_t now = perfdiag::nowNs();
		auto &c = perfdiag::g_counters;
		if (c.lastFrameNs != 0) {
			const uint64_t dt = now - c.lastFrameNs;
			if (dt < 2000000000ULL && dt > c.frameMaxNs) {
				c.frameMaxNs = dt;
			}
		}
		c.lastFrameNs = now;
		if (c.windowStartNs == 0) {
			c.reset(now);
		}
		++c.frames;
		const uint64_t elapsedNs = now - c.windowStartNs;
		if (elapsedNs >= 5000000000ULL) {
			if (largestObjId >= 0 && c.frames > 0) {
				const int activeObjs = pObjPool->m_iObjectCount;
				const double secs = static_cast<double>(elapsedNs) / 1.0e9;
				const double invFrames = 1.0 / static_cast<double>(c.frames);
				const double invFramesMs = invFrames / 1.0e6;
				spdlog::info(
					"[PerfDiag] fps={:.1f} frame(avg={:.2f}ms max={:.1f}ms) "
					"cpu(game={:.2f}ms world={:.2f}ms objPool={:.2f}ms inBoundsRender={:.2f}ms oobRender={:.2f}ms) "
					"draws(objsPool={} objRender/f={:.0f} oobDraw/f={:.0f}+{:.0f} atomic/f={:.0f}) "
					"rays/f(vert={:.0f} los={:.0f} testLos={:.0f} bvh={:.0f} fg={:.0f} unaccelHi={:.0f}) "
					"colModels/f(calls={:.0f} boxRej={:.0f} bvhRej={:.0f} native={:.0f})",
					static_cast<double>(c.frames) / secs,
					(static_cast<double>(elapsedNs) / 1.0e6) * invFrames,
					static_cast<double>(c.frameMaxNs) / 1.0e6,
					static_cast<double>(c.gameProcessNs) * invFramesMs,
					static_cast<double>(c.worldProcessNs) * invFramesMs,
					static_cast<double>(c.objPoolProcessNs) * invFramesMs,
					static_cast<double>(c.inBoundsRenderNs) * invFramesMs,
					static_cast<double>(c.oobRenderNs) * invFramesMs,
					activeObjs,
					static_cast<double>(c.objRenderCalls) * invFrames,
					static_cast<double>(c.oobOpaqueDraws) * invFrames,
					static_cast<double>(c.oobTransDraws) * invFrames,
					static_cast<double>(c.atomicCallbacks) * invFrames,
					static_cast<double>(c.rayVertCalls) * invFrames,
					static_cast<double>(c.rayLosCalls) * invFrames,
					static_cast<double>(c.rayTestLosCalls) * invFrames,
					static_cast<double>(c.rayBvhAccel) * invFrames,
					static_cast<double>(c.rayFgAccel) * invFrames,
					static_cast<double>(c.rayUnaccelHighPoly) * invFrames,
					static_cast<double>(c.colModelsCalls) * invFrames,
					static_cast<double>(c.colModelsBoxRej) * invFrames,
					static_cast<double>(c.colModelsBvhRej) * invFrames,
					static_cast<double>(c.colModelsNative) * invFrames);
			}
			c.reset(now);
		}
	}
#endif

	return result;
}

ThreadOptimizer g_threadOpt;
DECL_HOOK(void, AND_RunThread, void *a1)
{
	if (g_gameThreadTid == -1) {
		g_gameThreadTid = gettid();
	}
	g_threadOpt.pushThread(gettid());
	AND_RunThread(a1);
}

DECL_HOOK(void, CGame_Process)
{
	static bool fired = false;
	if (!fired) {
		fired = true;
		spdlog::info("hook fired: CGame::Process tid={}", (int) gettid());
	}
	const uint64_t tGameProc0 = perfdiag::nowNs();
	BeginUVAnimFrame();
	CGame_Process();

	Settings::applyDynamicCameraAndFreeCam();

	const bool hudHiddenByGame = (pGame && pGame->IsHudHidden());
	if (auto* pDrawHud = eng::as<bool*>(eng::Sym::CHud_m_Wants_To_Draw_Hud)) {
		*pDrawHud = Settings::showGtaHud() && !hudHiddenByGame;
	}
	if (auto* pHideRadar = eng::as<bool*>(eng::Sym::CHud_bScriptDontDisplayRadar)) {
		*pHideRadar = (!Settings::showRadar() || !Settings::showGtaHud() || hudHiddenByGame);
	}

	if (pNetGame && pGame && pGame->FindPlayerPed()) {
		if (Settings::openHudEditOnStart()) {
			static int s_hudEditStartDelay = 0;
			if (++s_hudEditStartDelay >= 45) {
				s_hudEditStartDelay = 0;
				Settings::setOpenHudEditOnStart(false);
				s_bPendingAdjustableHud.store(true);
			}
		}
		if (s_bPendingAdjustableHud.exchange(false)) {
			TouchHud::openEditor();
		}
	}

	if (pNetGame)
	{
		CTextDrawPool *pTextDrawPool = pNetGame->GetTextDrawPool();
		if (pTextDrawPool)
		{
			pTextDrawPool->SnapshotProcess();
		}

		CObjectPool *pObjectPool = pNetGame->GetObjectPool();
		if (pObjectPool)
		{
			pObjectPool->Process();
			pObjectPool->ProcessMaterialText();
		}

		CVehiclePool *pVehiclePool = pNetGame->GetVehiclePool();
		if (pVehiclePool)
		{
			pVehiclePool->ProcessLicensePlates();
		}

		// JNI edit callbacks queue ops from the Java UI thread — apply them
		// here on the game thread where GTA/ScriptCommand access is safe
		EditObject::processPending();

		if (pGame && pGame->GetCamera())
		{
			pGame->GetCamera()->SetToOwner();
		}
	}
	perfdiag::g_counters.gameProcessNs += (perfdiag::nowNs() - tGameProc0);
}

void InstallLifecycleHooks()
{
	msCollected = eng::as<unsigned int *>(eng::Sym::msCollected);
	if (auto* pCurMS = eng::as<unsigned int *>(eng::Sym::curMS))
	{
		curMS = *pCurMS;
	}

	REG_HOOK(Boot, CTimer_StartUserPause, CTimer_StartUserPause, "Pause state tracking");
	REG_HOOK(Boot, CTimer_EndUserPause, CTimer_EndUserPause, "Resume state tracking");
	REG_HOOK(Boot, ANDRunThread, AND_RunThread, "Capture GameMain thread id");
	REG_HOOK(Boot, FrontendIdle, FrontendIdle, "Auto-start game & adjustable HUD exit");
	REG_HOOK(Boot, MainMenuScreen_OnExit, MainMenuScreen_OnExit, "Graceful process exit on pause-menu Quit Game");
	REG_HOOK(Boot, QuitApp, QuitApp, "Graceful process exit on QuitApp");
	REG_HOOK(Boot, DoGameRestart, DoGameRestart, "Prevent engine shutdown UAF/deadlock on exit or restart");
	REG_HOOK(Boot, MainMenuScreen_OnStartGame, MainMenuScreen_OnStartGame, "Block singleplayer Start Game menu in online session");
	REG_HOOK(Boot, Menu_NewGame, Menu_NewGame, "Block singleplayer New Game restart in online session");
	REG_HOOK(Boot, StartGameScreen_OnLoadGame, StartGameScreen_OnLoadGame, "Block singleplayer Load Game in online session");
	REG_HOOK(Boot, StartGameScreen_OnDeleteGame, StartGameScreen_OnDeleteGame, "Block singleplayer Delete Save in online session");
	REG_HOOK(Boot, Render2dStuff, Render2dStuff, "ImGui HUD & SA-MP 2D overlay render");
	REG_HOOK(Boot, Idle, Idle, "Main render frame & skipped-frame net pump");
	REG_HOOK_BL(Boot, addr::RwCameraEndUpdate_patch, "Idle.RwCameraEndUpdate", Idle_RwCameraEndUpdate_hook, &Idle_RwCameraEndUpdate_orig, "Render ImGui UI & HUD screenshot before RwCameraEndUpdate");
	REG_HOOK(Boot, CGame_Process, CGame_Process, "Per-frame SA-MP client loop");
}
