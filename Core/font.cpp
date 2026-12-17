#include "font.h"
#include "texture.h"
#include "Sprite.h"
#include <windows.h>
#include <map>
#include <string>
#include <fstream>
#include <sstream>
#include <vector>

#include "asset_fallback.h"
#include "direct3d.h"
#include "font_metrics.h"

// Render info for a single BMFont glyph.
struct CharInfo
{
	int srcX, srcY;
	int srcW, srcH;
	int xoffset, yoffset;
	int xadvance;
};

static int g_FontTextureID = -1;
static std::map<wchar_t, CharInfo> g_CharMap;

// Unknown glyphs advance 16 px.
static int GetCharWidth(wchar_t c)
{
	auto it = g_CharMap.find(c);
	if (it != g_CharMap.end()) {
		return it->second.xadvance;
	}
	return 16;
}


void Font_Initialize()
{
	// The glyph table and its page only work as a pair, so the fallback font
	// replaces both when either is missing or unreadable. Both keep lineHeight 32.
	const char* fntPath = "resource/texture/rfont.fnt";
	const wchar_t* pagePath = L"resource/texture/rfont_0.png";
	const char* fallbackFnt = "resource/fallback/fallback_mono_32.fnt";
	const wchar_t* fallbackPage = L"resource/fallback/fallback_mono_32_0.png";
	const bool fntMissing = !AssetFiles::Exists(fntPath);
	bool usingFallback = fntMissing || !AssetFiles::Exists(pagePath);
	if (usingFallback)
	{
		AssetFallback_ReportMissing(fntMissing ? fntPath : "resource/texture/rfont_0.png",
		                            "using resource/fallback/fallback_mono_32.fnt");
		fntPath = fallbackFnt;
		pagePath = fallbackPage;
	}

	g_CharMap.clear();
	const char* fontError = FontMetrics::Load(fntPath, g_CharMap);
	if (fontError && !usingFallback)
	{
		AssetFallback_ReportMissing(fntPath, fontError);
		g_CharMap.clear();
		fntPath = fallbackFnt;
		pagePath = fallbackPage;
		fontError = FontMetrics::Load(fntPath, g_CharMap);
	}
	if (fontError) AssetFallback_ReportMissing(fntPath, fontError);
	g_FontTextureID = Texture_LoadFromFile(pagePath);
}

void Font_Finalize()
{
	g_CharMap.clear();
}

void Font_Draw(const wchar_t* text, float dx, float dy, const DirectX::XMFLOAT4& color)
{
	if (g_FontTextureID < 0 || g_CharMap.empty()) return;

	float cursorX = dx;
	float cursorY = dy;

	for (int i = 0; text[i] != L'\0'; ++i)
	{
		wchar_t c = text[i];
		if (c == L'\n') {
			cursorX = dx;
			cursorY += 48.0f;
			continue;
		}

		auto it = g_CharMap.find(c);
		if (it == g_CharMap.end()) {
			cursorX += 16;
			continue;
		}

		const CharInfo& info = it->second;
		float finalX = cursorX + info.xoffset;
		float finalY = cursorY + info.yoffset;

		Sprite_Draw(g_FontTextureID, finalX, finalY, (float)info.srcW, (float)info.srcH,
			info.srcX, info.srcY, info.srcW, info.srcH, color);

		cursorX += info.xadvance;
	}
}

void Font_Draw(const wchar_t* text, float dx, float dy, const DirectX::XMFLOAT4& color, float scale)
{
	if (g_FontTextureID < 0 || g_CharMap.empty()) return;

	float cursorX = dx;
	float cursorY = dy;

	for (int i = 0; text[i] != L'\0'; ++i)
	{
		wchar_t c = text[i];
		if (c == L'\n') {
			cursorX = dx;
			cursorY += 48.0f;
			continue;
		}

		auto it = g_CharMap.find(c);
		if (it == g_CharMap.end()) {
			cursorX += 16;
			continue;
		}

		const CharInfo& info = it->second;
		float finalX = cursorX + info.xoffset;
		float finalY = cursorY + info.yoffset;

		Sprite_Draw(g_FontTextureID, finalX, finalY, (float)info.srcW * scale, (float)info.srcH * scale,
			info.srcX, info.srcY, info.srcW, info.srcH, color);

		cursorX += info.xadvance;
	}
}

void Font_DrawWrapped(const wchar_t* text, float dx, float dy, float maxWidth, const DirectX::XMFLOAT4& color)
{
	if (g_FontTextureID < 0 || g_CharMap.empty()) return;

	float cursorY = dy;
	const float lineHeight = 48.0f;

	std::wstring remainingText(text);
	while (!remainingText.empty())
	{
		size_t breakPos = std::wstring::npos;
		float currentLineWidth = 0;

		// First character that doesn't fit.
		for (size_t i = 0; i < remainingText.length(); ++i) {
			currentLineWidth += GetCharWidth(remainingText[i]);
			if (currentLineWidth > maxWidth) {
				breakPos = i;
				break;
			}
		}

		if (breakPos != std::wstring::npos) {
			// Prefer breaking at the last space or punctuation.
			size_t wordBreakPos = remainingText.find_last_of(L" \t,.", breakPos);
			if (wordBreakPos != std::wstring::npos && wordBreakPos > 0) {
				breakPos = wordBreakPos;
			}

			std::wstring lineToDraw = remainingText.substr(0, breakPos);
			Font_Draw(lineToDraw.c_str(), dx, cursorY, color);
			remainingText = remainingText.substr(breakPos);

			while (!remainingText.empty() && (remainingText[0] == L' ' || remainingText[0] == L'\t')) {
				remainingText.erase(0, 1);
			}
		}
		else {
			Font_Draw(remainingText.c_str(), dx, cursorY, color);
			remainingText.clear();
		}

		cursorY += lineHeight;
	}
}

float Font_MeasureWidth(const wchar_t* text)
{
	float width = 0.0f;
	for (int i = 0; text[i] != L'\0'; ++i)
	{
		auto it = g_CharMap.find(text[i]);
		width += (it != g_CharMap.end()) ? static_cast<float>(it->second.xadvance) : 16.0f;
	}
	return width;
}

float Font_LineHeight()
{
	return 32.0f; // rfont.fnt: lineHeight=32
}

