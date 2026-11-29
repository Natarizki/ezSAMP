#include "UI/TouchHud/TouchHudCore.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace touch_hud;

namespace {

int g_failures = 0;

#define EXPECT(cond) \
	do { \
		if (!(cond)) { \
			std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			++g_failures; \
		} \
	} while (0)

ContextCapabilities makeOnFootCaps()
{
	ContextCapabilities c{};
	c.context = HudContext::OnFoot;
	c.hasFirearm = true;
	c.nearVehicle = true;
	c.canPassengerEnter = true;
	return c;
}

ContextCapabilities makeDriverCaps()
{
	ContextCapabilities c{};
	c.context = HudContext::InVehicleDriver;
	return c;
}

void testMultiFingerConcurrencyAndDragToAim()
{
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	auto L = makePresetLayout(PresetId::PubgCompetitive);
	hud.setLayout(L);
	hud.setCapabilities(makeOnFootCaps(), 1000);

	// Finger 0: Floating joystick on left half, drag forward-right
	hud.onTouch(TouchAction::Down, 0, 260.0f, 780.0f, 1000);
	hud.onTouch(TouchAction::Move, 0, 340.0f, 700.0f, 1010);

	// Finger 1: Hold Right Fire AND drag right to aim while shooting!
	const auto fireC = hud.controlCircle(ControlId::FireRight);
	hud.onTouch(TouchAction::Down, 1, fireC.cx, fireC.cy, 1010);
	hud.onTouch(TouchAction::Move, 1, fireC.cx + 35.0f, fireC.cy - 12.0f, 1020);

	// Finger 2: Simultaneously tap Crouch!
	const auto crouchC = hud.controlCircle(ControlId::Crouch);
	hud.onTouch(TouchAction::Down, 2, crouchC.cx, crouchC.cy, 1020);

	// Finger 3: Simultaneously hold Left Fixed Fire (4-finger claw!)
	const auto leftFireC = hud.controlCircle(ControlId::FireLeft);
	hud.onTouch(TouchAction::Down, 3, leftFireC.cx, leftFireC.cy, 1020);

	const auto out = hud.stepFrame(1025);
	EXPECT(out.stickTouched);
	EXPECT(out.moveLR > 30);
	EXPECT(out.moveUD < -30);
	EXPECT(out.fireHeld);
	EXPECT(out.fireJustPressed);
	EXPECT(out.crouchHeld);
	EXPECT(out.crouchJustPressed);
	EXPECT(out.isKeyActive(SampKey::Fire));
	EXPECT(out.isKeyActive(SampKey::Crouch));
	// Drag-to-aim on Right Fire produced exact camera delta!
	EXPECT(out.lookActive);
	EXPECT(std::fabs(out.lookDeltaX - 35.0f) < 0.01f);
	EXPECT(std::fabs(out.lookDeltaY - (-12.0f)) < 0.01f);

	// Release Right Fire (finger 1), Left Fire (finger 3) still holds Fire!
	hud.onTouch(TouchAction::Up, 1, fireC.cx + 35.0f, fireC.cy - 12.0f, 1030);
	const auto out2 = hud.stepFrame(1035);
	EXPECT(out2.fireHeld);
	EXPECT(out2.isKeyActive(SampKey::Fire));
	// Camera delta drained after previous frame
	EXPECT(std::fabs(out2.lookDeltaX) < 0.01f);
}

void testMinPulseLatchSurvivesFastTap()
{
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(makePresetLayout(PresetId::RoleplayHeavy));
	hud.setCapabilities(makeOnFootCaps(), 2000);

	std::array<RpStripLayoutItem, static_cast<size_t>(RpStripItem::Count)> items{};
	hud.computeRpStripItems(items);
	const auto& yRect = items[static_cast<size_t>(RpStripItem::KeyY)].rect;

	// Ultra-fast 8ms tap on Y
	hud.onTouch(TouchAction::Down, 0, yRect.x + yRect.w * 0.5f, yRect.y + yRect.h * 0.5f, 2000);
	hud.onTouch(TouchAction::Up,   0, yRect.x + yRect.w * 0.5f, yRect.y + yRect.h * 0.5f, 2008);

	// At 2060ms (still inside 110ms pulse window), KEY_YES must still be active for SA-MP sync!
	const auto mid = hud.stepFrame(2060);
	EXPECT(mid.isKeyActive(SampKey::Yes));

	// After 2120ms, pulse expires cleanly
	const auto after = hud.stepFrame(2120);
	EXPECT(!after.isKeyActive(SampKey::Yes));
}

void testCombosMultiTouchAndAltSmartLatch()
{
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(makePresetLayout(PresetId::RoleplayHeavy));
	hud.setCapabilities(makeOnFootCaps(), 3000);

	std::array<RpStripLayoutItem, static_cast<size_t>(RpStripItem::Count)> items{};
	hud.computeRpStripItems(items);
	const auto& altR = items[static_cast<size_t>(RpStripItem::KeyAlt)].rect;
	const auto& yR   = items[static_cast<size_t>(RpStripItem::KeyY)].rect;
	const auto& nR   = items[static_cast<size_t>(RpStripItem::KeyN)].rect;

	// 1) True 2-finger combo: Hold ALT (finger 0) + tap Y (finger 1)
	hud.onTouch(TouchAction::Down, 0, altR.x + 10.0f, altR.y + 10.0f, 3000);
	hud.onTouch(TouchAction::Down, 1, yR.x + 10.0f,   yR.y + 10.0f,   3020);
	const auto comboOut = hud.stepFrame(3030);
	EXPECT(comboOut.isKeyActive(SampKey::Walk));
	EXPECT(comboOut.isKeyActive(SampKey::Yes));
	EXPECT(comboOut.slowWalkHeld);

	// Release both: because ALT was used in a combo, releasing it quickly must NOT leave altLatched on!
	hud.onTouch(TouchAction::Up, 1, yR.x + 10.0f,   yR.y + 10.0f,   3040);
	hud.onTouch(TouchAction::Up, 0, altR.x + 10.0f, altR.y + 10.0f, 3050);
	EXPECT(!hud.visualState().altLatched);

	// 2) Smart 1-thumb ALT tap-latch: quick tap ALT (80ms) -> latches, then tap N -> ALT+N fires & auto-unlatches!
	hud.onTouch(TouchAction::Down, 0, altR.x + 10.0f, altR.y + 10.0f, 3500);
	hud.onTouch(TouchAction::Up,   0, altR.x + 10.0f, altR.y + 10.0f, 3580);
	EXPECT(hud.visualState().altLatched);
	const auto latchedOut = hud.stepFrame(3650);
	EXPECT(latchedOut.isKeyActive(SampKey::Walk));
	EXPECT(latchedOut.slowWalkHeld);

	// Now tap N with the same thumb
	hud.onTouch(TouchAction::Down, 0, nR.x + 10.0f, nR.y + 10.0f, 3700);
	hud.onTouch(TouchAction::Up,   0, nR.x + 10.0f, nR.y + 10.0f, 3720);
	EXPECT(!hud.visualState().altLatched); // Auto-cleared after combo!
	const auto altN = hud.stepFrame(3730);
	EXPECT(altN.isKeyActive(SampKey::Walk));
	EXPECT(altN.isKeyActive(SampKey::No));

	// 3) Long hold ALT (>250ms) without combo -> releases cleanly without latching
	hud.onTouch(TouchAction::Down, 0, altR.x + 10.0f, altR.y + 10.0f, 4000);
	hud.onTouch(TouchAction::Up,   0, altR.x + 10.0f, altR.y + 10.0f, 4300);
	EXPECT(!hud.visualState().altLatched);
}

void testPubgAutoSprintLockAndRpOverlay()
{
	// Verify default fresh-install preset uses Joystick steering and 135% default joystick scale
	const auto defRp = makePresetLayout(PresetId::RoleplayHeavy);
	const auto defPubg = makePresetLayout(PresetId::PubgCompetitive);
	const auto defMin = makePresetLayout(PresetId::TwoFingerMinimal);
	EXPECT(defRp.prefs.vehicleSteering == VehicleSteeringMode::Joystick);
	EXPECT(defPubg.prefs.vehicleSteering == VehicleSteeringMode::Joystick);
	EXPECT(defMin.prefs.vehicleSteering == VehicleSteeringMode::Joystick);
	EXPECT(std::fabs(defRp.ctrl(ControlId::Joystick).scale - 1.35f) < 0.001f);
	EXPECT(std::fabs(defRp.ctrl(ControlId::VehJoystick).scale - 1.35f) < 0.001f);
	EXPECT(std::fabs(defPubg.ctrl(ControlId::Joystick).scale - 1.35f) < 0.001f);
	EXPECT(std::fabs(defMin.ctrl(ControlId::Joystick).scale - 1.35f) < 0.001f);

	// Verify v3 -> v4 JSON migration upgrades untouched 1.00x default joystick scale to 1.35x
	// while preserving user-customized joystick scales.
	{
		TouchHudLayout migrated{};
		const char* v3Default = "{\"version\":3,\"controls\":{\"joystick\":{\"x\":0.14,\"y\":0.74,\"scale\":1.0,\"opacity\":0.78,\"visible\":true},\"veh_joystick\":{\"x\":0.15,\"y\":0.76,\"scale\":1.0,\"opacity\":0.78,\"visible\":true}}}";
		EXPECT(deserializeLayoutJson(v3Default, migrated));
		EXPECT(std::fabs(migrated.ctrl(ControlId::Joystick).scale - 1.35f) < 0.001f);
		EXPECT(std::fabs(migrated.ctrl(ControlId::VehJoystick).scale - 1.35f) < 0.001f);

		TouchHudLayout customPreserved{};
		const char* v3Custom = "{\"version\":3,\"controls\":{\"joystick\":{\"x\":0.14,\"y\":0.74,\"scale\":1.15,\"opacity\":0.78,\"visible\":true}}}";
		EXPECT(deserializeLayoutJson(v3Custom, customPreserved));
		EXPECT(std::fabs(customPreserved.ctrl(ControlId::Joystick).scale - 1.15f) < 0.001f);
	}

	// Verify floating joystick zone defaults to left 25%, leaving 75% for camera look,
	// and respects custom joystickZoneWidth (clamped to [15%..50%]) with JSON persistence.
	{
		EXPECT(std::fabs(defRp.prefs.joystickZoneWidth - 0.25f) < 0.001f);

		TouchHudCore zoneHud;
		zoneHud.setScreenSize(1920.0f, 1080.0f);
		zoneHud.setLayout(defRp);
		zoneHud.setCapabilities(makeOnFootCaps(), 4500);

		// Touch at x = 28% of screen width (538px > 480px) -> must rotate camera, NOT activate joystick!
		zoneHud.onTouch(TouchAction::Down, 0, 538.0f, 650.0f, 4500);
		zoneHud.onTouch(TouchAction::Move, 0, 598.0f, 630.0f, 4510);
		const auto camOut = zoneHud.stepFrame(4520);
		EXPECT(!zoneHud.visualState().joystickActive);
		EXPECT(!camOut.stickTouched);
		EXPECT(camOut.lookActive);
		EXPECT(std::fabs(camOut.lookDeltaX - 60.0f) < 0.01f);
		zoneHud.onTouch(TouchAction::Up, 0, 598.0f, 630.0f, 4530);

		// Touch at x = 22% of screen width (422px < 480px) -> activates floating joystick cleanly!
		zoneHud.onTouch(TouchAction::Down, 1, 422.0f, 650.0f, 4540);
		EXPECT(zoneHud.visualState().joystickActive);
		zoneHud.onTouch(TouchAction::Up, 1, 422.0f, 650.0f, 4550);

		// Expand custom joystick zone to 40% -> x = 35% (672px < 768px) now activates floating joystick!
		auto customZone = defRp;
		customZone.prefs.joystickZoneWidth = 0.40f;
		zoneHud.setLayout(customZone);
		zoneHud.onTouch(TouchAction::Down, 2, 672.0f, 650.0f, 4560);
		EXPECT(zoneHud.visualState().joystickActive);
		zoneHud.onTouch(TouchAction::Up, 2, 672.0f, 650.0f, 4570);

		// JSON round-trip & range clamping [0.15 .. 0.50]
		const std::string zJson = serializeLayoutJson(customZone);
		TouchHudLayout zLoaded{};
		EXPECT(deserializeLayoutJson(zJson, zLoaded));
		EXPECT(std::fabs(zLoaded.prefs.joystickZoneWidth - 0.40f) < 0.001f);

		TouchHudLayout zClampedLo{}, zClampedHi{};
		EXPECT(deserializeLayoutJson("{\"version\":5,\"prefs\":{\"joystick_zone_width\":0.05}}", zClampedLo));
		EXPECT(std::fabs(zClampedLo.prefs.joystickZoneWidth - 0.15f) < 0.001f);
		EXPECT(deserializeLayoutJson("{\"version\":5,\"prefs\":{\"joystick_zone_width\":0.90}}", zClampedHi));
		EXPECT(std::fabs(zClampedHi.prefs.joystickZoneWidth - 0.50f) < 0.001f);
	}

	// Verify PUBG auto-sprint lock lifecycle (raised threshold prevents accidental triggers)
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(defRp);
	hud.setCapabilities(makeOnFootCaps(), 5000);

	const auto joyC = hud.controlCircle(ControlId::Joystick);
	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 5000);
	// Normal full-forward / mild overshoot (1.35 * radius) must NOT accidentally lock auto-sprint!
	hud.onTouch(TouchAction::Move, 0, joyC.cx, joyC.cy - joyC.r * 1.35f, 5010);
	EXPECT(!hud.visualState().sprintLocked);
	// Deliberate push straight up into raised sprint-lock badge (>= 1.50 * radius) -> locks auto-sprint!
	hud.onTouch(TouchAction::Move, 0, joyC.cx, joyC.cy - joyC.r * 1.60f, 5020);
	hud.onTouch(TouchAction::Up,   0, joyC.cx, joyC.cy - joyC.r * 1.60f, 5040);

	const auto runOut = hud.stepFrame(5050);
	EXPECT(hud.visualState().sprintLocked);
	EXPECT(runOut.sprintHeld);
	EXPECT(runOut.moveUD == -128);
	EXPECT(runOut.isKeyActive(SampKey::Sprint));

	// Pressing Aim must cancel PUBG auto-sprint lock cleanly
	const auto aimC = hud.controlCircle(ControlId::Aim);
	hud.onTouch(TouchAction::Down, 2, aimC.cx, aimC.cy, 5400);
	EXPECT(!hud.visualState().sprintLocked);

	// During rpStripOnly overlays (Scoreboard / SelectTextDraw / Menu), gameplay controls hide
	// while RP Strip stays active (for TAB / ESC) and background taps are not eaten as camera drag.
	auto tdCaps = makeOnFootCaps();
	tdCaps.rpStripOnly = true;
	hud.setCapabilities(tdCaps, 5500);
	EXPECT(!hud.isControlActive(ControlId::FireRight));
	EXPECT(!hud.isControlActive(ControlId::Joystick));
	EXPECT(hud.isControlActive(ControlId::RpStrip));
	EXPECT(!hud.onTouch(TouchAction::Down, 4, 960.0f, 540.0f, 5510));

	// Tapping TAB while rpStripOnly (Scoreboard open) always emits scoreboardJustPressed
	std::array<RpStripLayoutItem, static_cast<size_t>(RpStripItem::Count)> rpItems{};
	hud.computeRpStripItems(rpItems);
	const auto& tabR = rpItems[static_cast<size_t>(RpStripItem::KeyTab)].rect;
	EXPECT(hud.onTouch(TouchAction::Down, 5, tabR.x + 10.0f, tabR.y + 10.0f, 5600));
	EXPECT(hud.onTouch(TouchAction::Up,   5, tabR.x + 10.0f, tabR.y + 10.0f, 6000));
	const auto sbOut = hud.stepFrame(6010);
	EXPECT(sbOut.scoreboardJustPressed);
}

void testVehicleControlsAndQELookBehind()
{
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	auto L = makePresetLayout(PresetId::RoleplayHeavy);
	L.prefs.vehicleSteering = VehicleSteeringMode::Arrows;
	hud.setLayout(L);
	hud.setCapabilities(makeDriverCaps(), 6000);

	// Arrows mode: SteerLeft + Accel + Q + E (Look Behind 320!)
	const auto leftC  = hud.controlCircle(ControlId::VehSteerLeft);
	const auto accelC = hud.controlCircle(ControlId::VehAccel);
	const auto qC     = hud.controlCircle(ControlId::VehLookLeftQ);
	const auto eC     = hud.controlCircle(ControlId::VehLookRightE);

	hud.onTouch(TouchAction::Down, 0, leftC.cx,  leftC.cy,  6000);
	hud.onTouch(TouchAction::Down, 1, accelC.cx, accelC.cy, 6000);
	hud.onTouch(TouchAction::Down, 2, qC.cx,     qC.cy,     6000);
	hud.onTouch(TouchAction::Down, 3, eC.cx,     eC.cy,     6000);

	const auto vOut = hud.stepFrame(6010);
	EXPECT(vOut.vehSteerLR == -128);
	EXPECT(vOut.vehAccel == 255);
	EXPECT(vOut.isKeyActive(SampKey::Sprint));
	EXPECT(vOut.isKeyActive(SampKey::LookLeft));
	EXPECT(vOut.isKeyActive(SampKey::LookRight));
	EXPECT(vOut.lookBehindHeld);

	// Switch to Joystick steering mode and verify steering/pitch analog output NEVER triggers gas or brake!
	L.prefs.vehicleSteering = VehicleSteeringMode::Joystick;
	hud.setLayout(L);
	hud.onCancelAll(6100);
	const auto vJoy = hud.controlCircle(ControlId::VehJoystick);
	hud.onTouch(TouchAction::Down, 0, vJoy.cx, vJoy.cy, 6200);
	hud.onTouch(TouchAction::Move, 0, vJoy.cx + vJoy.r, vJoy.cy - vJoy.r, 6210);
	const auto jOut = hud.stepFrame(6220);
	EXPECT(jOut.vehSteerLR > 60);
	EXPECT(jOut.vehSteerUD < -60);
	EXPECT(jOut.vehAccel == 0);
	EXPECT(jOut.vehBrake == 0);
	EXPECT(!jOut.isKeyActive(SampKey::Sprint));
	EXPECT(!jOut.isKeyActive(SampKey::Jump));

	// Verify Q/E are positioned on the left half so left-side Q/E + right-side Fire work simultaneously
	EXPECT(L.ctrl(ControlId::VehLookLeftQ).cx < 0.30f);
	EXPECT(L.ctrl(ControlId::VehLookRightE).cx < 0.30f);
	const auto qLeft = hud.controlCircle(ControlId::VehLookLeftQ);
	const auto vFire = hud.controlCircle(ControlId::VehFire);
	hud.onCancelAll(6240);
	hud.onTouch(TouchAction::Down, 0, qLeft.cx, qLeft.cy, 6250);
	hud.onTouch(TouchAction::Down, 1, vFire.cx, vFire.cy, 6250);
	const auto qFireOut = hud.stepFrame(6260);
	EXPECT(qFireOut.lookLeftHeld);
	EXPECT(qFireOut.fireHeld);
	EXPECT(qFireOut.isKeyActive(SampKey::LookLeft));
	EXPECT(qFireOut.isKeyActive(SampKey::Fire));

	// Aircraft (non-Hydra) hides dead VehHorn; Hydra (520) exposes VehHorn as JET/HOVER thruster toggle
	L.prefs.vehicleSteering = VehicleSteeringMode::Arrows;
	hud.setLayout(L);
	ContextCapabilities planeCaps{};
	planeCaps.context = HudContext::Aircraft;
	planeCaps.isAircraftWithGear = true;
	planeCaps.isHydra = false;
	hud.setCapabilities(planeCaps, 6300);
	EXPECT(!hud.isControlActive(ControlId::VehHorn));
	EXPECT(hud.isControlActive(ControlId::VehPitchUp));

	planeCaps.isHydra = true;
	hud.setCapabilities(planeCaps, 6350);
	EXPECT(hud.isControlActive(ControlId::VehHorn));
	EXPECT(hud.isControlActive(ControlId::VehFlare));
	const auto jetBtn = hud.controlCircle(ControlId::VehHorn);
	const auto flareBtn = hud.controlCircle(ControlId::VehFlare);
	const auto pitchUpBtn = hud.controlCircle(ControlId::VehPitchUp);
	hud.onTouch(TouchAction::Down, 0, jetBtn.cx, jetBtn.cy, 6360);
	hud.onTouch(TouchAction::Down, 1, pitchUpBtn.cx, pitchUpBtn.cy, 6360);
	hud.onTouch(TouchAction::Down, 2, flareBtn.cx, flareBtn.cy, 6360);
	const auto hydraOut = hud.stepFrame(6370);
	EXPECT(hydraOut.hydraThrusterJustPressed);
	EXPECT(hydraOut.hydraFlareJustPressed);
	EXPECT(hydraOut.hydraFlareHeld);
	EXPECT(!hydraOut.hornHeld);
	EXPECT(hydraOut.vehSteerUD == -128);
	EXPECT(hydraOut.vehAccel == 0);
	EXPECT(hydraOut.vehBrake == 0);
	EXPECT(!hydraOut.isKeyActive(SampKey::AnalogUp)); // Pitch in Aircraft must not collide with Num8 Hydra thruster!

	// Stunt car airborne / Bike wheelie: Smart pitch mode activates VehPitchUp/Down for vehSteerUD
	ContextCapabilities stuntCaps = makeDriverCaps();
	stuntCaps.isAirborne = false;
	hud.setCapabilities(stuntCaps, 6400);
	EXPECT(!hud.isControlActive(ControlId::VehPitchUp));
	stuntCaps.isAirborne = true;
	hud.setCapabilities(stuntCaps, 6410);
	EXPECT(hud.isControlActive(ControlId::VehPitchUp));
	stuntCaps.isAirborne = false;
	stuntCaps.isBike = true;
	hud.setCapabilities(stuntCaps, 6420);
	EXPECT(hud.isControlActive(ControlId::VehPitchDown));
}

void testCustomComboAndCommandButtonsAndJsonRoundTrip()
{
	auto L = makePresetLayout(PresetId::RoleplayHeavy);
	L.prefs.aimMode = AimMode::Hold;
	L.prefs.vehicleSteering = VehicleSteeringMode::Joystick;
	L.prefs.lookSensitivity = 1.75f;
	L.ctrl(ControlId::FireRight).cx = 0.81f;
	L.ctrl(ControlId::FireRight).scale = 1.35f;

	L.customButtons[0].enabled = true;
	L.customButtons[0].actionType = CustomActionType::KeyCombo;
	L.customButtons[0].keyMask = keyBit(SampKey::Walk) | keyBit(SampKey::Yes);
	L.customButtons[0].setLabel("ALT+Y");

	L.customButtons[2].enabled = true;
	L.customButtons[2].actionType = CustomActionType::ChatCommand;
	L.customButtons[2].contextMask = kCtxBoth;
	L.customButtons[2].cx = 0.50f;
	L.customButtons[2].cy = 0.50f;
	L.customButtons[2].setLabel("背包");
	L.customButtons[2].setCommand("/inv");

	const std::string json = serializeLayoutJson(L);
	TouchHudLayout loaded{};
	EXPECT(deserializeLayoutJson(json, loaded));
	EXPECT(loaded.prefs.aimMode == AimMode::Hold);
	EXPECT(loaded.prefs.vehicleSteering == VehicleSteeringMode::Joystick);
	EXPECT(std::fabs(loaded.prefs.lookSensitivity - 1.75f) < 0.001f);
	EXPECT(std::fabs(loaded.ctrl(ControlId::FireRight).cx - 0.81f) < 0.001f);
	EXPECT(std::fabs(loaded.ctrl(ControlId::FireRight).scale - 1.35f) < 0.001f);
	EXPECT(loaded.customButtons[0].enabled);
	EXPECT(loaded.customButtons[0].keyMask == (keyBit(SampKey::Walk) | keyBit(SampKey::Yes)));
	EXPECT(std::strcmp(loaded.customButtons[0].label, "ALT+Y") == 0);
	EXPECT(loaded.customButtons[2].enabled);
	EXPECT(loaded.customButtons[2].actionType == CustomActionType::ChatCommand);
	EXPECT(std::strcmp(loaded.customButtons[2].command, "/inv") == 0);

	// Verify firing custom combo & command buttons in TouchHudCore
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(loaded);
	hud.setCapabilities(makeOnFootCaps(), 7000);

	const auto c0 = hud.customButtonCircle(0);
	const auto c2 = hud.customButtonCircle(2);
	hud.onTouch(TouchAction::Down, 0, c0.cx, c0.cy, 7000);
	hud.onTouch(TouchAction::Down, 1, c2.cx, c2.cy, 7000);
	const auto out = hud.stepFrame(7010);
	EXPECT(out.isKeyActive(SampKey::Walk));
	EXPECT(out.isKeyActive(SampKey::Yes));
	EXPECT(out.pendingCommands.size() == 1 && out.pendingCommands[0] == "/inv");

	// Malformed JSON must fail cleanly without crashing
	TouchHudLayout bad{};
	EXPECT(!deserializeLayoutJson("{not valid json", bad));
}

void testPcSampDirectionalQuantizationAndSpectating()
{
	// 1) Pure 8-way sector quantization: cardinal slight drift stays exact +/-128 on 1 axis;
	// 45-degree diagonal emits exact +/-128 on BOTH axes (matching PC WASD)!
	int16_t sLR = 0, sUD = 0;
	quantizeJoystickToPcSamp(0, 0, sLR, sUD);
	EXPECT(sLR == 0 && sUD == 0);

	// Inside deadzone / gentle tilt (< 36% = 46/128) -> 0 discrete server key
	quantizeJoystickToPcSamp(18, -20, sLR, sUD);
	EXPECT(sLR == 0 && sUD == 0);
	quantizeJoystickToPcSamp(-38, 0, sLR, sUD);
	EXPECT(sLR == 0 && sUD == 0);

	// 15-degree and 30-degree thumb rotation while pushing UP -> pure KEY_UP (-128), NO false KEY_LEFT/KEY_RIGHT!
	quantizeJoystickToPcSamp(28, -110, sLR, sUD);
	EXPECT(sLR == 0 && sUD == -128);
	quantizeJoystickToPcSamp(-55, -95, sLR, sUD); // ~30 deg left of straight up (< 35 deg threshold)
	EXPECT(sLR == 0 && sUD == -128);

	// Deliberate >= 36% pure horizontal push -> exact KEY_LEFT (-128)
	quantizeJoystickToPcSamp(-48, 0, sLR, sUD);
	EXPECT(sLR == -128 && sUD == 0);

	// 45-degree diagonal Up-Right -> exact KEY_RIGHT (+128) + KEY_UP (-128)
	quantizeJoystickToPcSamp(88, -88, sLR, sUD);
	EXPECT(sLR == 128 && sUD == -128);

	// Verify < 35% gentle horizontal stick push still produces continuous local movement (moveLR != 0)
	// while keeping server directional key detection (syncLR) at 0!
	{
		TouchHudCore gentleHud;
		gentleHud.setScreenSize(1920.0f, 1080.0f);
		gentleHud.setLayout(makePresetLayout(PresetId::RoleplayHeavy));
		gentleHud.setCapabilities(makeOnFootCaps(), 7800);
		const auto jc = gentleHud.controlCircle(ControlId::Joystick);
		gentleHud.onTouch(TouchAction::Down, 0, jc.cx, jc.cy, 7800);
		gentleHud.onTouch(TouchAction::Move, 0, jc.cx - jc.r * 0.28f, jc.cy, 7810);
		const auto gentleOut = gentleHud.stepFrame(7820);
		EXPECT(gentleOut.stickTouched);
		EXPECT(gentleOut.moveLR < -20);  // Smooth local analog movement preserved!
		EXPECT(gentleOut.syncLR == 0);   // No false discrete KEY_LEFT sent to server!
	}

	// Partial cardinal tilt (e.g. 50% push left) -> smooth local walk, exact KEY_LEFT (-128) sync!
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(makePresetLayout(PresetId::RoleplayHeavy));
	hud.setCapabilities(makeOnFootCaps(), 8000);

	const auto joyC = hud.controlCircle(ControlId::Joystick);
	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 8000);
	hud.onTouch(TouchAction::Move, 0, joyC.cx - joyC.r * 0.55f, joyC.cy, 8010);

	const auto halfLeft = hud.stepFrame(8020);
	EXPECT(halfLeft.moveLR < -40 && halfLeft.moveLR > -100); // Smooth continuous local walk
	EXPECT(halfLeft.syncLR == -128 && halfLeft.syncUD == 0); // Exact PC KEY_LEFT (-128)!

	// 2) Holding ALT (slow walk) keeps syncLR == -128!
	std::array<RpStripLayoutItem, static_cast<size_t>(RpStripItem::Count)> items{};
	hud.computeRpStripItems(items);
	const auto& altR = items[static_cast<size_t>(RpStripItem::KeyAlt)].rect;
	hud.onTouch(TouchAction::Down, 1, altR.x + 8.0f, altR.y + 8.0f, 8030);
	const auto slowLeft = hud.stepFrame(8040);
	EXPECT(slowLeft.slowWalkHeld);
	EXPECT(slowLeft.isKeyActive(SampKey::Walk));
	EXPECT(slowLeft.syncLR == -128);
	hud.onTouch(TouchAction::Up, 1, altR.x + 8.0f, altR.y + 8.0f, 8350);

	// 3) Ultra-fast 20ms directional flick latches syncLR/UD for >=110ms so menus never miss a tap,
	// while immediately flipping if flicked the opposite way!
	hud.onTouch(TouchAction::Up, 0, joyC.cx, joyC.cy, 8400);
	hud.stepFrame(8550); // Let prior pulse expire

	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 8600);
	hud.onTouch(TouchAction::Move, 0, joyC.cx + joyC.r * 0.8f, joyC.cy, 8610);
	hud.onTouch(TouchAction::Up,   0, joyC.cx + joyC.r * 0.8f, joyC.cy, 8620);

	const auto flickMid = hud.stepFrame(8660);
	EXPECT(flickMid.moveLR == 0);     // Local movement stops immediately on finger release
	EXPECT(flickMid.syncLR == 128);   // Sync pulse holds KEY_RIGHT (+128) for next SA-MP packet!

	// Immediate opposite flick overrides pulse without lag
	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 8670);
	hud.onTouch(TouchAction::Move, 0, joyC.cx - joyC.r * 0.8f, joyC.cy, 8675);
	const auto flickFlip = hud.stepFrame(8680);
	EXPECT(flickFlip.syncLR == -128);
	hud.onTouch(TouchAction::Up, 0, joyC.cx, joyC.cy, 8690);
	const auto flickExpired = hud.stepFrame(8820);
	EXPECT(flickExpired.syncLR == 0);

	// 4) Spectating context (/flymode, spectator target switch): Joystick + FreeCameraLook + Sprint/Jump/Fire active!
	ContextCapabilities specCaps{};
	specCaps.context = HudContext::Spectating;
	hud.setCapabilities(specCaps, 9000);
	EXPECT(hud.isControlActive(ControlId::Joystick));
	EXPECT(hud.isControlActive(ControlId::Sprint));
	EXPECT(hud.isControlActive(ControlId::Jump));
	EXPECT(hud.isControlActive(ControlId::FireRight));
	EXPECT(hud.isControlActive(ControlId::RpStrip));
	EXPECT(!hud.isControlActive(ControlId::Aim));
	EXPECT(!hud.isControlActive(ControlId::Crouch));

	// Camera drag on right half + Joystick push forward-left in Spectating
	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 9010);
	hud.onTouch(TouchAction::Move, 0, joyC.cx - joyC.r * 0.7f, joyC.cy - joyC.r * 0.7f, 9020);
	hud.onTouch(TouchAction::Down, 1, 1300.0f, 500.0f, 9010);
	hud.onTouch(TouchAction::Move, 1, 1360.0f, 480.0f, 9020);
	const auto specOut = hud.stepFrame(9030);
	EXPECT(specOut.syncLR == -128 && specOut.syncUD == -128);
	EXPECT(specOut.lookActive && std::fabs(specOut.lookDeltaX - 60.0f) < 0.01f);

	// 5) Passenger context exposes left VehJoystick for in-car directional menus without driving vehicle pedals
	ContextCapabilities passCaps{};
	passCaps.context = HudContext::InVehiclePassenger;
	hud.setCapabilities(passCaps, 9200);
	EXPECT(hud.isControlActive(ControlId::VehJoystick));
	EXPECT(!hud.isControlActive(ControlId::VehAccel));
	const auto vJoy = hud.controlCircle(ControlId::VehJoystick);
	hud.onTouch(TouchAction::Down, 0, vJoy.cx, vJoy.cy, 9210);
	hud.onTouch(TouchAction::Move, 0, vJoy.cx, vJoy.cy + vJoy.r * 0.8f, 9220);
	const auto passOut = hud.stepFrame(9230);
	EXPECT(passOut.vehSteerUD == 0);   // Passenger doesn't steer driver's vehicle
	EXPECT(passOut.syncUD == 128);     // Server receives KEY_DOWN (+128) in PassengerSync!
	// 6) Custom key combo label builder & UTF-8 safe truncation
	EXPECT(buildComboLabel(0u) == "KEY");
	EXPECT(buildComboLabel(keyBit(SampKey::Walk) | keyBit(SampKey::Yes)) == "ALT+Y");
	EXPECT(buildComboLabel(keyBit(SampKey::SecondaryAttack) | keyBit(SampKey::Jump) | keyBit(SampKey::LookLeft)) == "F+JMP+Q");
	{
		CustomButtonSlot utfSlot{};
		// 8 Chinese chars = 24 UTF-8 bytes; buffer is 24 bytes (max 23 payload bytes) -> must keep 7 complete chars (21 bytes), never slice mid-char!
		utfSlot.setLabel("一二三四五六七八");
		EXPECT(std::string(utfSlot.label) == "一二三四五六七");
		EXPECT(std::strlen(utfSlot.label) == 21u);
	}
}

void testSlowFrameStickyTapLatchAndCancelClearsAlt()
{
	TouchHudCore hud;
	hud.setScreenSize(1920.0f, 1080.0f);
	hud.setLayout(makePresetLayout(PresetId::RoleplayHeavy));
	hud.setCapabilities(makeOnFootCaps(), 1000);

	std::array<RpStripLayoutItem, static_cast<size_t>(RpStripItem::Count)> items{};
	hud.computeRpStripItems(items);
	const auto& yRect   = items[static_cast<size_t>(RpStripItem::KeyY)].rect;
	const auto& altRect = items[static_cast<size_t>(RpStripItem::KeyAlt)].rect;

	// 1) Fast 30ms tap on Y while a heavy frame stalls 180ms (> kMinKeyPulseMs = 110ms):
	// sticky pending tap mask must ensure the tap is NEVER dropped and still pulses >= 110ms!
	hud.onTouch(TouchAction::Down, 0, yRect.x + 8.0f, yRect.y + 8.0f, 1100);
	hud.onTouch(TouchAction::Up,   0, yRect.x + 8.0f, yRect.y + 8.0f, 1130);

	const auto slowFrame = hud.stepFrame(1280); // 180ms later — old wall-clock pulse would already be expired!
	EXPECT(slowFrame.isKeyActive(SampKey::Yes));

	const auto heldFrame = hud.stepFrame(1360); // 80ms after first observation — still held
	EXPECT(heldFrame.isKeyActive(SampKey::Yes));

	const auto doneFrame = hud.stepFrame(1450); // 170ms after first observation — cleanly released
	EXPECT(!doneFrame.isKeyActive(SampKey::Yes));

	// 2) Fast 25ms joystick flick across a 180ms frame stall still delivers syncLR = +128
	const auto joyC = hud.controlCircle(ControlId::Joystick);
	hud.onTouch(TouchAction::Down, 0, joyC.cx, joyC.cy, 2000);
	hud.onTouch(TouchAction::Move, 0, joyC.cx + joyC.r * 0.85f, joyC.cy, 2010);
	hud.onTouch(TouchAction::Up,   0, joyC.cx + joyC.r * 0.85f, joyC.cy, 2025);
	const auto slowFlick = hud.stepFrame(2200);
	EXPECT(slowFlick.syncLR == 128);
	const auto expiredFlick = hud.stepFrame(2400);
	EXPECT(expiredFlick.syncLR == 0);

	// 3) onCancelAll() (e.g. keyboard/dialog/editor close) clears smart ALT latch so KEY_WALK never sticks
	hud.onTouch(TouchAction::Down, 0, altRect.x + 8.0f, altRect.y + 8.0f, 3000);
	hud.onTouch(TouchAction::Up,   0, altRect.x + 8.0f, altRect.y + 8.0f, 3040);
	const auto altLatched = hud.stepFrame(3060);
	EXPECT(altLatched.isKeyActive(SampKey::Walk));
	hud.onCancelAll(3100);
	const auto afterCancel = hud.stepFrame(3250);
	EXPECT(!afterCancel.isKeyActive(SampKey::Walk));

	// 4) Custom button W/A/S/D directional keys + max 3-key combo cap & JSON round-trip
	auto L = makePresetLayout(PresetId::RoleplayHeavy);
	auto& cb = L.customButtons[0];
	cb.enabled = true;
	cb.actionType = CustomActionType::KeyCombo;
	cb.contextMask = kCtxBoth;
	cb.cx = 0.50f;
	cb.cy = 0.50f;
	cb.keyMask = keyBit(SampKey::Walk) | kComboDirUp | keyBit(SampKey::Yes);
	EXPECT(countComboKeys(cb.keyMask) == 3u);
	EXPECT(buildComboLabel(cb.keyMask) == "ALT+W+Y");

	// Over-limit 5-key mask must be sanitized down to <= 3 keys by sanitizeComboMask & clampAll
	L.customButtons[1].enabled = true;
	L.customButtons[1].keyMask = keyBit(SampKey::Walk) | keyBit(SampKey::Yes) | keyBit(SampKey::No)
		| kComboDirUp | kComboDirRight;
	L.clampAll();
	EXPECT(countComboKeys(L.customButtons[1].keyMask) == kMaxCustomComboKeys);

	// JSON round-trip preserves W/A/S/D directional combo bits cleanly
	const std::string json = serializeLayoutJson(L);
	TouchHudLayout loaded{};
	EXPECT(deserializeLayoutJson(json, loaded));
	EXPECT(loaded.customButtons[0].keyMask == (keyBit(SampKey::Walk) | kComboDirUp | keyBit(SampKey::Yes)));

	// Pressing ALT+W+Y custom button emits KEY_WALK + KEY_YES + forward moveUD/syncUD == -128 without leaking high bits!
	hud.setLayout(loaded);
	hud.setCapabilities(makeOnFootCaps(), 4000);
	const auto cbCircle = hud.customButtonCircle(0);
	hud.onTouch(TouchAction::Down, 0, cbCircle.cx, cbCircle.cy, 4010);
	const auto comboHeld = hud.stepFrame(4020);
	EXPECT(comboHeld.isKeyActive(SampKey::Walk));
	EXPECT(comboHeld.isKeyActive(SampKey::Yes));
	EXPECT((comboHeld.activeKeyMask & ~kSampKeyMaskAll) == 0u);
	EXPECT(comboHeld.moveUD == -128);
	EXPECT(comboHeld.syncUD == -128);
	hud.onTouch(TouchAction::Up, 0, cbCircle.cx, cbCircle.cy, 4030);
	const auto comboPulse = hud.stepFrame(4060);
	EXPECT(comboPulse.syncUD == -128);

	// 5) Aim button drag-to-look: pressing & dragging Aim rotates camera smoothly (scaled by lookSensitivity)
	//    while maintaining aimHeld / Handbrake and firing aimJustPressed on initial press.
	auto aimL = makePresetLayout(PresetId::PubgCompetitive);
	aimL.prefs.lookSensitivity = 1.5f;
	hud.setLayout(aimL);
	hud.setCapabilities(makeOnFootCaps(), 5000);
	const auto aimC = hud.controlCircle(ControlId::Aim);
	hud.onTouch(TouchAction::Down, 2, aimC.cx, aimC.cy, 5010);
	hud.onTouch(TouchAction::Move, 2, aimC.cx - 20.0f, aimC.cy + 10.0f, 5020);
	const auto aimDrag = hud.stepFrame(5025);
	EXPECT(aimDrag.aimJustPressed);
	EXPECT(aimDrag.aimHeld);
	EXPECT(aimDrag.isKeyActive(SampKey::Handbrake));
	EXPECT(aimDrag.lookActive);
	EXPECT(std::fabs(aimDrag.lookDeltaX - (-30.0f)) < 0.01f);
	EXPECT(std::fabs(aimDrag.lookDeltaY - 15.0f) < 0.01f);
	hud.onTouch(TouchAction::Up, 2, aimC.cx - 20.0f, aimC.cy + 10.0f, 5040);
	const auto aimAfterUp = hud.stepFrame(5050);
	EXPECT(!aimAfterUp.aimHeld);
	EXPECT(std::fabs(aimAfterUp.lookDeltaX) < 0.01f);
}

} // namespace

int main()
{
	testMultiFingerConcurrencyAndDragToAim();
	testMinPulseLatchSurvivesFastTap();
	testCombosMultiTouchAndAltSmartLatch();
	testPubgAutoSprintLockAndRpOverlay();
	testVehicleControlsAndQELookBehind();
	testCustomComboAndCommandButtonsAndJsonRoundTrip();
	testPcSampDirectionalQuantizationAndSpectating();
	testSlowFrameStickyTapLatchAndCancelClearsAlt();

	if (g_failures > 0) {
		std::fprintf(stderr, "touch_hud_core: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("touch_hud_core: all tests passed!\n");
	return 0;
}
