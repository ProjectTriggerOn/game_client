#ifndef GAME_H
#define GAME_H
#include "mouse.h"
#include "collision_world.h"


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

const char* Game_GetCorrectionMode();
float Game_GetCorrectionError();

// For MockServer initialization.
CollisionWorld* Game_GetCollisionWorld();

// Stamps cmd.tickId in the same domain as PlayerFps::m_InputHistory so the
// server's lastProcessedInputTick ack can be looked up.
uint32_t Game_GetClientTick();









#endif 