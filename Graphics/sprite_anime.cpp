#include "sprite_anime.h"
#include "sprite.h"
#include "texture.h"
#include <DirectXMath.h>
using namespace DirectX;

struct AnimePatternData {
	int m_TextureId = -1;
	int m_PatternMax = 0;
	int m_PatternCol = 1;
	XMUINT2 m_StartPosition {0,0};
	XMUINT2 m_PatternSize = { 0,0 };
	bool m_IsLooped = true;
	double m_second_per_pattern = 0.1; // seconds per animation frame
};


struct AnimePlayData {
	int m_PatternId = -1;
	int m_PatternNum = 0;
	double m_AccumulatedTime = 0.0;
	bool m_isStopped = false;
};

static constexpr int ANIM_PATTERN_MAX = 128;
static AnimePatternData g_AnimePattern[ANIM_PATTERN_MAX];
static constexpr int ANIM_PLAY_MAX = 256;
static AnimePlayData g_AnimePlayData[ANIM_PLAY_MAX];



void SpriteAnime_Initialize()
{
	for (AnimePatternData& data : g_AnimePattern) {
		data.m_TextureId = -1;

	}

	for (AnimePlayData& data : g_AnimePlayData) {
		data.m_PatternId = -1;
		data.m_isStopped = false;
	}
}

void SpriteAnime_Finalize(void)
{
}

void SpriteAnime_Update(double elapsed_time)
{
	for (int i = 0; i < ANIM_PLAY_MAX; i++) {
		if (g_AnimePlayData[i].m_PatternId < 0) continue;
		AnimePatternData* pAnmPtrnData = &g_AnimePattern[g_AnimePlayData[i].m_PatternId];

		if (g_AnimePlayData[i].m_AccumulatedTime >= pAnmPtrnData->m_second_per_pattern) {

			g_AnimePlayData[i].m_PatternNum++;
			
			if (g_AnimePlayData[i].m_PatternNum >= pAnmPtrnData->m_PatternMax) {

				if (pAnmPtrnData->m_IsLooped) {

					g_AnimePlayData[i].m_PatternNum = 0;

				}
				else {

					g_AnimePlayData[i].m_PatternNum = pAnmPtrnData->m_PatternMax - 1; // non-looping animations hold on the last frame
					g_AnimePlayData[i].m_isStopped = true;
				}
				
			}
			g_AnimePlayData[i].m_AccumulatedTime -= pAnmPtrnData->m_second_per_pattern;
			
		}
		g_AnimePlayData[i].m_AccumulatedTime += elapsed_time;
	}
}
	void SpriteAnime_Draw(int playid, float x, float y, float dw, float dh) {

		int anm_ptrn_id = g_AnimePlayData[playid].m_PatternId;

		AnimePatternData* pAnmPtrnData = &g_AnimePattern[anm_ptrn_id];

		Sprite_Draw(pAnmPtrnData->m_TextureId,
			x, y, dw, dh,
			pAnmPtrnData->m_StartPosition.x + pAnmPtrnData->m_PatternSize.x 
			* (g_AnimePlayData[playid].m_PatternNum % pAnmPtrnData->m_PatternCol),
			pAnmPtrnData->m_StartPosition.y + pAnmPtrnData->m_PatternSize.y 
			* (g_AnimePlayData[playid].m_PatternNum / pAnmPtrnData->m_PatternCol),
			pAnmPtrnData->m_PatternSize.x,
			pAnmPtrnData->m_PatternSize.y);

	}

	int SpriteAnime_PatternRegister(int textrueId, int pattern_max, double second_per_pattern,
		const DirectX::XMUINT2& pattern_size, const DirectX::XMUINT2& start_position, bool isLooped, int pattern_col)
	{
		for (int i = 0; i < ANIM_PATTERN_MAX; i++) {

			if (g_AnimePattern[i].m_TextureId >= 0)continue;

			g_AnimePattern[i].m_TextureId = textrueId;
			g_AnimePattern[i].m_PatternMax = pattern_max;
			g_AnimePattern[i].m_second_per_pattern = second_per_pattern;
			g_AnimePattern[i].m_PatternCol = pattern_col;
			g_AnimePattern[i].m_StartPosition = start_position;
			g_AnimePattern[i].m_PatternSize = pattern_size;
			g_AnimePattern[i].m_IsLooped = isLooped;
			return i;
		}
		return -1;
	}

	int SpriteAnime_CreatePlayer(int anime_pattern_id)
	{
		for (int i = 0; i < ANIM_PLAY_MAX; i++) {
			if (g_AnimePlayData[i].m_PatternId >= 0)continue;
			g_AnimePlayData[i].m_PatternId = anime_pattern_id;
			g_AnimePlayData[i].m_PatternNum = 0;
			g_AnimePlayData[i].m_AccumulatedTime = 0.0;
			g_AnimePlayData[i].m_isStopped = false;
			return i;
		}	
		return -1;
	}

	bool SpriteAnime_IsStopped(int index)
	{
		return g_AnimePlayData[index].m_isStopped;
	}

	void SpriteAnime_DestroyPlayer(int index)
	{
		g_AnimePlayData[index].m_PatternId = -1;
	}

