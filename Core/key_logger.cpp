#include "key_logger.h"

#include "frame_capture.h"

static Keyboard_State g_PrevState{};

static Keyboard_State g_TriggerState{};

static Keyboard_State g_ReleaseState{};


void KeyLogger_Initialize(void)
{
	Keyboard_Initialize();
}

void KeyLogger_Update()
{
	// Capture mode ignores native input: keep held keys and edges neutral.
	if (FrameCapture_IsActive())
	{
		g_PrevState = Keyboard_State{};
		g_TriggerState = Keyboard_State{};
		g_ReleaseState = Keyboard_State{};
		return;
	}

	const Keyboard_State* currentState = Keyboard_GetState();
	LPBYTE pCurrent = (LPBYTE)currentState;
	LPBYTE pPrev = (LPBYTE)&g_PrevState;
	LPBYTE pTrigger = (LPBYTE)&g_TriggerState;
	LPBYTE pRelease = (LPBYTE)&g_ReleaseState;
	// Trigger is the 0 -> 1 edge, release the 1 -> 0 edge.
	for (int i = 0; i < sizeof(Keyboard_State); ++i)
	{
		pTrigger[i] = (pPrev[i] ^ pCurrent[i]) & pCurrent[i];
		pRelease[i] = (pPrev[i] ^ pCurrent[i]) & pPrev[i];

	}

	g_PrevState = *currentState;
}

bool KeyLogger_IsPressed(Keyboard_Keys key)
{
	if (FrameCapture_IsActive()) return false;
	return Keyboard_IsKeyDown(key);
}

bool KeyLogger_IsTrigger(Keyboard_Keys key)
{
	if (FrameCapture_IsActive()) return false;
	return Keyboard_IsKeyDown(key,&g_TriggerState);
}

bool KeyLogger_IsReleased(Keyboard_Keys key)
{
	if (FrameCapture_IsActive()) return false;
	return Keyboard_IsKeyDown(key, &g_ReleaseState);
}

