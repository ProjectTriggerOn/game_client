#include "score.h"

#include <algorithm>

#include "sprite.h"
#include "texture.h"



static constexpr int SCORE_FONT_SIZE = 32;

namespace
{
	unsigned int g_Score = 0;
	unsigned int g_ViewScore = 0;
	unsigned int g_CounterStop = 1;
	int g_Digit = 1;
	float g_X = 0.0f , g_Y = 0.0f;
	int g_ScoreTexId = -1;

	

}

static void  drawNumber(float x, float y, int number);


void Score_Initialize(float x, float y, int digit)
{
	g_ViewScore = 0;
	g_Digit = digit;
	g_Score = 0;
	g_X = x;
	g_Y = y;

	for (int i = 0; i < digit; ++i)
	{
		g_CounterStop *= 10;
	}

	g_CounterStop--;//

	g_ScoreTexId = Texture_LoadFromFile(L"resource/texture/game_num_font.png");
}

void Score_Finalize()
{
}

void Score_Draw()
{
	unsigned int temp = std::min(g_ViewScore, g_CounterStop);
	for (int i = 0; i < g_Digit; ++i)
	{
		int n = temp % 10;
		float x = g_X + (g_Digit - i - 1) * SCORE_FONT_SIZE;
		drawNumber(x, g_Y, n);
		temp /= 10;
	}
}

void Score_Update()
{
	g_ViewScore = std::min(g_ViewScore + 1, g_Score);
}

unsigned int Score_GetScore()
{
	return g_Score;
}

void Score_AddScore(int score)
{
	g_ViewScore = g_Score;
	g_Score += score;
}
void Score_Reset()
{
	g_Score = 0;
}

static void drawNumber(float x, float y, int number)
{
	Sprite_Draw(g_ScoreTexId,x,y,SCORE_FONT_SIZE*number,0, SCORE_FONT_SIZE, SCORE_FONT_SIZE);
}
