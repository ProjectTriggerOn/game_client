#ifndef GAME_H
#define GAME_H
#include "mouse.h"

class PlayerFps; // local player lives in game.cpp's anonymous namespace


enum GameState
{
	TITLE,
	READY,
	COUNTDOWN,
	PLAY,
	PAUSE,
	SETTING,
	RESULT,
};

void Game_Initialize();

void Game_Update(double elapsed_time);

void Game_Draw();

void Game_Finalize();

void Game_SetState(GameState state);

GameState Game_GetState();

// True while gameplay needs a free cursor (debug TPS cam). PAUSE/SETTING go
// through UI::IsModalActive instead. Read by MousePolicy_Apply each frame;
// do not call Mouse_SetMode directly.
bool Game_WantsUICursor();

// True only while actively playing (SCENE_GAME + GameState PLAY). Consumed by
// InputProducer (zero input otherwise) and the HUD data push.
bool Game_IsGameplayActive();

// Local-player accessor. g_PlayerFps itself lives in game.cpp's anonymous
// namespace (internal linkage), so cross-TU consumers go through this.
PlayerFps* Game_GetLocalPlayer();

// Newest tick the local prediction has stepped (debug readout).
uint32_t Game_GetClientTick();

// True during the short respawn fade: the input sampler sends neutral
// movement/buttons while it is set.
bool Game_IsPlayerInputLocked();

// This frame's remote render tick from InterpClock::Advance, split into whole
// tick and fraction. Stamped into every command as viewTick/viewFrac for lag
// compensation. outTick == 0 means "no data yet" - the server must not rewind.
void Game_GetViewTick(uint32_t& outTick, float& outFrac);
// The same render tick as one double (debug readout); 0 before any data.
double Game_GetRenderTick();

// Debug readout: how many audio events the last snapshot derivation produced.
int Game_LastAudioEventCount();









#endif 