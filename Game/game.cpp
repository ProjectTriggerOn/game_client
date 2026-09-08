#include "game.h"

#include "scene.h"
#include "collision_world.h"
#include "cube.h"
#include "map.h"
#include "shader.h"
#include "camera.h"
#include "direct3d.h"
#include "infinite_grid.h"
#include "keyboard.h"
#include "key_logger.h"
#include "mesh_field.h"
#include "sampler.h"
#include "light.h"
#include "model.h"
#include "model_ani.h"
#include "ms_logger.h"
#include "player_cam_tps.h"
#include "player_cam_fps.h"
#include "player_fps.h"
#include "i_network.h"
#include "impact_fx.h"
#include "mock_server.h"
#include "remote_player.h"
#include "input_producer.h"
#include "sky_dome.h"
#include "sprite.h"
#include "texture.h"
#include "fade.h"
#include "font.h"
#include "ui_widget.h"
#include "ui_manager.h"
#include "mouse.h"
#include "audio.h"
#include "audio_events.h"
#include "debug_log.h"
#include <cwchar>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cmath>
using namespace DirectX;

namespace{

	double g_AccumulatedTime = 0.0;
	MODEL* g_pModel = nullptr;
	MODEL_ANI* g_pModel0 = nullptr;
	int g_OverlayTexId = -1;  // white texture; reused to draw the native crosshair
#if defined(_DEBUG)
	bool isDebugCam = false;
	bool isDebugCollision = false;
#else
	constexpr bool isDebugCam = false;
	constexpr bool isDebugCollision = false;
#endif
	PlayerFps* g_PlayerFps;
	GameState g_GameState;
	
	// Correction state for debug display
	const char* g_CorrectionMode = "NONE";
	float g_CorrectionError = 0.0f;

	CollisionWorld g_CollisionWorld;

	// Client clock driving remote-player interpolation. File-scope so
	// Game_GetViewTick() can map the interp-delayed render time back into
	// server-tick space.
	double g_ClientClock = 0.0;

	constexpr double SERVER_TICK_RATE = 32.0;  // matches PlayerFps/GameServer TICK_RATE (private there)

	// (receiveTime, serverTick) per snapshot, on the same cadence as the
	// RemotePlayer snapshot buffers, so the interp-delayed render time can be
	// mapped to a fractional server tick.
	struct TickTimeEntry
	{
		double receiveTime;
		uint32_t serverTick;
	};
	std::vector<TickTimeEntry> g_TickTimeBuffer;
	constexpr size_t TICK_TIME_BUFFER_MAX = 32;

	// Scoring: newest snapshot, kill-feed dedup, scoreboard toggle.
	Snapshot g_LastSnapshot{};
	bool     g_HasSnapshot = false;
	uint32_t g_LastShownKillSeq = 0;   // highest kill seq already pushed to the feed
	bool     g_ScoreboardShown = false;

	// Newest snapshot of the frame, for audio event derivation. Derivation runs
	// once per frame rather than per snapshot: every signal it reads is cumulative
	// (fireCounter, latestKillSeq) or a level flag, so the newest snapshot carries
	// the full delta, and the footstep metronome stays on the frame clock.
	Snapshot        g_LatestSnapshot{};
	AudioEventState g_AudioEventState{};
	uint8_t         g_LastAudioEventCount = 0;  // debug readout: last derivation's event count

	AudioHandle g_AmbientLoop{};

	// Append {"id":I,"k":K,"d":D,"me":bool} rows for one team into a bounded
	// buffer; returns chars written.
	int AppendRosterTeam(const Snapshot& s, uint8_t team, char* out, int cap)
	{
		int n = 0;
		bool first = true;
		auto emit = [&](uint8_t id, uint16_t k, uint16_t d) {
			int avail = (cap > n) ? cap - n : 0;
			n += snprintf(out + n, avail,
				"%s{\"id\":%u,\"k\":%u,\"d\":%u,\"me\":%s}",
				first ? "" : ",", id, k, d,
				(id == s.localPlayerId) ? "true" : "false");
			first = false;
		};
		if (s.localPlayerTeam == team)
			emit(s.localPlayerId, s.localPlayer.kills, s.localPlayer.deaths);
		const uint8_t rc = (s.remotePlayerCount < (MAX_PLAYERS - 1))
			? s.remotePlayerCount : static_cast<uint8_t>(MAX_PLAYERS - 1);
		for (uint8_t i = 0; i < rc; ++i)
			if (s.remotePlayers[i].teamId == team)
				emit(s.remotePlayers[i].playerId,
					s.remotePlayers[i].state.kills,
					s.remotePlayers[i].state.deaths);
		return n;
	}

	void BuildScoreboardJson(const Snapshot& s, char* out, int cap)
	{
		int n = snprintf(out, cap, "{\"red\":[");
		n += AppendRosterTeam(s, PlayerTeam::RED, out + n, cap - n);
		n += snprintf(out + n, cap - n, "],\"blue\":[");
		n += AppendRosterTeam(s, PlayerTeam::BLUE, out + n, cap - n);
		snprintf(out + n, cap - n, "]}");
	}

	void BuildResultJson(const Snapshot& s, char* out, int cap)
	{
		int n = snprintf(out, cap,
			"{\"winner\":%u,\"red\":%u,\"blue\":%u,\"scoreboard\":",
			s.winningTeam, s.redScore, s.blueScore);
		BuildScoreboardJson(s, out + n, cap - n);
		int len = static_cast<int>(strlen(out));
		snprintf(out + len, cap - len, "}");
	}
}

NetworkDebugInfo g_NetDebugInfo;

void Game_Initialize()
{
	// The HUD page and input level derive from this (UIPolicy_Apply).
	g_GameState = PLAY;

	g_OverlayTexId   = Texture_LoadFromFile(L"resource/texture/white.png");
	Font_Initialize();
	Widget_Initialize();
	Map_Initialize();
	Map_RegisterColliders(g_CollisionWorld);

	SkyDome_Initialize(Map_GetSkyAsset());
	g_PlayerFps = new PlayerFps();
	g_PlayerFps->Initialize({ -7.0f, 0.0f, -7.0f }, { 0.0f, 0.0f, 1.0f }, &g_CollisionWorld);

	ImpactFx_Initialize();

	Camera_Initialize();
	PlayerCamTps_Initialize();
	PlayerCamFps_Initialize();
	PlayerCamFps_SetInvertY(true);
	// Mouse mode is owned by MousePolicy_Apply - no direct calls here
	Fade_Initialize();

	// Mock mode: re-arm the authoritative session so each game-scene entry starts
	// a fresh match instead of resuming the previous round's frozen state. ENet
	// modes own the match server-side (g_pMockServer is null). On the first boot
	// into the game scene the mock server does not exist yet; main() creates it
	// right after.
	extern MockServer* g_pMockServer;
	if (g_pMockServer) g_pMockServer->ResetSession();

	// A new match starts clean: scoreboard hidden, kill-feed dedup and audio
	// derivation reset, so nothing carries over from the previous match.
	g_HasSnapshot = false;
	g_LastShownKillSeq = 0;
	g_ScoreboardShown = false;
	g_LastAudioEventCount = 0;
	g_AudioEventState.Reset();
	UI::PushScoreboardVisible(false);

	// Not spatialised: the ambient bed is the room, not a point in it.
	g_AmbientLoop = Audio_PlayLoop(SoundId::AmbientLoop);
}

bool Game_WantsUICursor()
{
	// PAUSE/SETTING free the cursor via UI::IsModalActive instead.
	return isDebugCam;
}

bool Game_IsGameplayActive()
{
	return g_GameState == PLAY;
}

bool Game_IsMatchFrozen()
{
	// The server freezes movement and combat outside MatchState::PLAYING (see
	// game_server SimulatePhysics). The client has to freeze with it, or local
	// prediction would walk the player around for the whole countdown and then
	// snap back on every correction. Before the first snapshot there is nothing
	// to freeze against, and the mock network never leaves PLAYING.
	return g_HasSnapshot && g_LastSnapshot.matchState != MatchState::PLAYING;
}

void Game_Update(double elapsed_time)
{
	// ESC is handled only here (the UI menus never bind it). State flips only;
	// cursor mode, UI input level and the active page all derive from GameState.
	// Ignored during a masked scene transition: a PAUSE<->PLAY flip there would
	// re-enable local prediction behind the loading curtain.
	if (!SceneTransition_IsActive() && KeyLogger_IsTrigger(KK_ESCAPE))
	{
		switch (g_GameState)
		{
		case PLAY:    g_GameState = PAUSE; break;
		case PAUSE:   g_GameState = PLAY;  break;
		case SETTING: g_GameState = PAUSE; break;  // ESC backs out of settings to pause
		default: break;
		}
	}

	// Pause/settings freeze the local player only. The network must keep
	// draining or the snapshot stream backs up, and remote players keep
	// interpolating: an MP pause is a menu overlay, not a world freeze.
	// PlayerFps::Update reads input directly, so it and the camera run only while
	// playing and not behind a masked transition's curtain (matching the
	// InputProducer gate).
	const bool gameplayActive = (g_GameState == PLAY) && !SceneTransition_IsActive();

	if (gameplayActive)
	{
#if defined(_DEBUG)
		if (KeyLogger_IsTrigger(KK_C))  isDebugCam = !isDebugCam;
		if (KeyLogger_IsTrigger(KK_F1)) isDebugCollision = !isDebugCollision;
#endif

		g_PlayerFps->Update(elapsed_time);

		// Push live HUD data to the UI (C++ → JS).
		UI::PushHealth(g_PlayerFps->GetHealth(), 200);
		UI::PushAmmo(g_PlayerFps->GetAmmo(), g_PlayerFps->GetAmmoReserve());

		// Raycasts an impact for each new round on the local fire counter.
		ImpactFx_Update(elapsed_time);
	}

	// Local player uses client-side prediction, not interpolation; corrections go
	// through PlayerFps's render offset.
	extern INetwork* g_pNetwork;
	extern RemotePlayer g_RemotePlayers[];
	extern bool g_RemotePlayerActive[];
	extern InputProducer* g_pInputProducer;

	// Advances every frame; drives remote-player interpolation.
	g_ClientClock += elapsed_time;

	Snapshot snap;
	while (g_pNetwork && g_pNetwork->ReceiveSnapshot(snap))
	{
		// Local reconciliation is frozen while paused; snapshots are still drained
		// for remote players.
		if (gameplayActive)
		{
			g_PlayerFps->ApplyServerCorrection(snap.localPlayer);
			g_PlayerFps->ApplyLastShot(snap);
			g_PlayerFps->SetTeam(snap.localPlayerTeam);

			// Feed server state to InputProducer (for jump-pending logic)
			if (g_pInputProducer)
			{
				g_pInputProducer->SetLastServerState(snap.localPlayer);
			}
		}

		// Clamp the count to the array bound: a corrupted snapshot could otherwise
		// read past the Snapshot struct.
		const uint8_t remoteCount = (snap.remotePlayerCount < (MAX_PLAYERS - 1))
			? snap.remotePlayerCount
			: static_cast<uint8_t>(MAX_PLAYERS - 1);
		bool seenThisSnap[MAX_PLAYERS] = {};
		for (uint8_t i = 0; i < remoteCount; i++)
		{
			uint8_t rid = snap.remotePlayers[i].playerId;
			if (rid < MAX_PLAYERS)
			{
				seenThisSnap[rid] = true;
				g_RemotePlayerActive[rid] = true;
				g_RemotePlayers[rid].SetActive(true);
				g_RemotePlayers[rid].SetTeam(snap.remotePlayers[i].teamId);
				g_RemotePlayers[rid].PushSnapshot(snap.remotePlayers[i].state, g_ClientClock);
			}
		}
		// Deactivate players absent from this snapshot (disconnected)
		for (int i = 0; i < MAX_PLAYERS; i++)
		{
			if (g_RemotePlayerActive[i] && !seenThisSnap[i])
			{
				g_RemotePlayerActive[i] = false;
				g_RemotePlayers[i].SetActive(false);
			}
		}

		// Cache for debug display
		g_NetDebugInfo.tickDelta = snap.tickId - g_NetDebugInfo.prevServerTick;
		g_NetDebugInfo.prevServerTick = snap.tickId;
		g_NetDebugInfo.lastServerTick = snap.tickId;
		g_NetDebugInfo.lastServerTime = snap.serverTime;
		g_NetDebugInfo.lastServerState = snap.localPlayer;
		g_NetDebugInfo.hasData = true;
		g_NetDebugInfo.snapshotsThisSecond++;

		// Record (receiveTime, serverTick) for lag-comp view-tick computation.
		// A backward tick means the server restarted, so the mapping is stale.
		if (!g_TickTimeBuffer.empty() && snap.tickId < g_TickTimeBuffer.back().serverTick)
		{
			g_TickTimeBuffer.clear();
		}
		g_TickTimeBuffer.push_back({ g_ClientClock, snap.tickId });
		if (g_TickTimeBuffer.size() > TICK_TIME_BUFFER_MAX)
		{
			g_TickTimeBuffer.erase(g_TickTimeBuffer.begin());
		}

		// --- Scoring ---------------------------------------------------------
		g_LastSnapshot = snap;
		g_HasSnapshot = true;

		// Live HUD: team scores + match timer (dirty-flag dedups to 1 call/frame)
		UI::PushScores(snap.redScore, snap.blueScore);
		UI::PushMatchTimer(snap.matchTimeRemaining);
		// Pre-match phase banner. matchTimeRemaining doubles as the COUNTDOWN
		// clock (see MatchState in net_common.h), so the same value drives both
		// the timer and the 3-2-1 - the phase is what tells them apart.
		UI::PushMatchPhase(snap.matchState, snap.matchTimeRemaining);

		// Kill feed: replay new ring entries in (lastShown, latest], clamped to
		// the ring window so a reset or dropped events can't loop/underflow.
		uint32_t latest = snap.latestKillSeq;
		if (latest < g_LastShownKillSeq) g_LastShownKillSeq = latest;  // match/server reset
		uint32_t startSeq = g_LastShownKillSeq;
		if (latest > KILL_FEED_SIZE && startSeq < latest - KILL_FEED_SIZE)
			startSeq = latest - KILL_FEED_SIZE;
		for (uint32_t k = startSeq; k < latest; ++k)
		{
			const KillFeedEntry& e = snap.recentKills[k % KILL_FEED_SIZE];
			UI::PushKillFeed(e.killerId, e.victimId, e.killerTeam, e.victimTeam);
		}
		g_LastShownKillSeq = latest;

		// Match end -> RESULT. Push the result payload first so the page is
		// populated when UIPolicy_Apply shows it next frame.
		if (snap.matchState == MatchState::ENDED && g_GameState != RESULT)
		{
			char rjson[1536];
			BuildResultJson(snap, rjson, sizeof(rjson));
			UI::PushMatchResult(rjson);
			g_GameState = RESULT;
		}
		// ...and back out of it. The server rearms a finished match on its own
		// once the room drops below MatchConfig::MIN_PLAYERS, so a player who
		// just sits on the result screen while the OTHER one leaves for a
		// rematch would be stranded there while a new match ran without them.
		// Only PLAY is restored: PAUSE/SETTING are the player's own state and
		// must not be stolen by an incoming snapshot.
		else if (snap.matchState != MatchState::ENDED && g_GameState == RESULT)
		{
			g_GameState = PLAY;
		}

		// Audio derivation runs once per frame after this loop, on the newest snapshot.
		g_LatestSnapshot = snap;
	}

	// Tab scoreboard: an overlay within the hud page (Display level, no cursor
	// unlock). Driven by held key state; refresh live K/D while held.
	const bool wantScoreboard = gameplayActive && KeyLogger_IsPressed(KK_TAB);
	if (wantScoreboard != g_ScoreboardShown)
	{
		g_ScoreboardShown = wantScoreboard;
		UI::PushScoreboardVisible(wantScoreboard);
	}
	if (wantScoreboard && g_HasSnapshot)
	{
		char sjson[1536];
		BuildScoreboardJson(g_LastSnapshot, sjson, sizeof(sjson));
		UI::PushScoreboard(sjson);
	}

	// Update snapshot receive rate (once per second)
	g_NetDebugInfo.snapshotRateTimer += elapsed_time;
	if (g_NetDebugInfo.snapshotRateTimer >= 1.0)
	{
		g_NetDebugInfo.snapshotsPerSecond = g_NetDebugInfo.snapshotsThisSecond;
		g_NetDebugInfo.snapshotsThisSecond = 0;
		g_NetDebugInfo.snapshotRateTimer -= 1.0;
	}

	// Update debug info from player correction
	g_CorrectionMode = g_PlayerFps->GetCorrectionMode();
	g_CorrectionError = g_PlayerFps->GetCorrectionError();

	SkyDome_SetPosition(g_PlayerFps->GetPosition());

	// Frozen while paused.
	if (gameplayActive)
	{
		if (isDebugCam)
		{
			PlayerCamTps_Update_Maya(elapsed_time, g_PlayerFps->GetPosition());
		}
		else {
			PlayerCamFps_Update(elapsed_time, g_PlayerFps->GetEyePosition());
		}
	}

	// Update all active RemotePlayer instances (every frame for smooth interpolation)
	for (int i = 0; i < MAX_PLAYERS; i++)
	{
		if (g_RemotePlayerActive[i])
			g_RemotePlayers[i].Update(elapsed_time, g_ClientClock);
	}

	// Positions resolve to the remote player's render position so the sound lines
	// up with the model the player can see, not the raw server state.
	if (g_HasSnapshot)
	{
		AudioEvent    events[32];
		uint8_t       dropped = 0;
		const uint8_t count = AudioEvents_Derive(g_AudioEventState, g_LatestSnapshot,
		                                         elapsed_time, events, 32, &dropped);
		g_LastAudioEventCount = count;
		// The buffer is sized for a bad frame, not an impossible one. Overflow is
		// dropped; log it so a missing sound has a visible cause.
		if (dropped) DebugLog_Printf("audio", "event buffer full - dropped %u events", (unsigned)dropped);
		for (uint8_t i = 0; i < count; ++i)
		{
			const AudioEvent& e = events[i];
			if (e.playerId == AUDIO_EVENT_LOCAL)
			{
				Audio_PlayOneShot(e.id, e.gainScale);
			}
			else if (e.playerId < MAX_PLAYERS && g_RemotePlayerActive[e.playerId])
			{
				Audio_PlayOneShotAt(e.id, g_RemotePlayers[e.playerId].GetRenderPosition(),
				                    e.gainScale);
			}
		}
	}

	Fade_Update(elapsed_time);
}

void Game_Draw()
{
	Sampler_SetFilterAnisotropic();

	// default.map authors an env block; 0.5 is the fallback for maps without one.
	if (Map_HasEnvironment()) {
		Light_SetAmbient(Map_GetAmbient());
	} else {
		Light_SetAmbient({ 0.5f, 0.5f, 0.5f });
	}

	XMFLOAT4X4 mtxView = isDebugCam ? PlayerCamTps_GetViewMatrix() : PlayerCamFps_GetViewMatrix();
	XMFLOAT4X4 mtxProj = isDebugCam ? PlayerCamTps_GetPerspectiveMatrix() : PlayerCamFps_GetProjectMatrix();
	XMMATRIX view = XMLoadFloat4x4(&mtxView);
	XMMATRIX proj = XMLoadFloat4x4(&mtxProj);
	XMFLOAT3 cam_pos = isDebugCam ? PlayerCamTps_GetPosition() : PlayerCamFps_GetPosition();

	Camera_SetMatrixToShader(view, proj);

	// The first LIGHT_DIRECTIONAL in the .map; falls back to a straight-down white
	// sun when the map has none.
	{
		XMFLOAT3 sunDir  = { 0.0f, -1.0f, 0.0f };
		XMFLOAT3 sunColor = { 1.0f, 1.0f, 1.0f };
		XMFLOAT3 authored;
		if (Map_GetDirectionalLight(&authored, &sunColor)) {
			sunDir = authored;
		}
		XMVECTOR v = XMLoadFloat3(&sunDir);
		v = XMVector3Normalize(v);
		XMFLOAT4 dir;
		XMStoreFloat4(&dir, v);
		Light_SetDirectionalWorld(dir, { sunColor.x, sunColor.y, sunColor.z, 1.0f });
	}

	Light_SetSpecularWorld(cam_pos, 4.0f, { 0.3f, 0.3f, 0.3f, 1.0f });

	// The shader gate is (fogEnd > fogStart), so values pass through as-is.
	if (Map_HasEnvironment()) {
		Light_SetFog(true, Map_GetFogColor(), Map_GetFogStart(), Map_GetFogEnd());
	} else {
		Light_SetFog(false, { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f);
	}

	// Keeps the point-light cbuffer filled with the lights closest to the camera;
	// no GPU traffic while the active set is unchanged.
	Map_UpdatePointLightsNearCamera(cam_pos);

	// Single upload point for all lighting cbuffers (see light.cpp).
	Light_Flush();

	SkyDome_Draw();

	// Opaque world geometry goes down before the players: anything translucent in
	// the player pass (the sight reticle) needs the map already in the depth and
	// colour buffers, or the sky dome shows through it.
	Cube_SetUVMode(CUBE_UV_PER_FACE);
	Map_Draw();

	g_PlayerFps->Draw();

	extern RemotePlayer g_RemotePlayers[];
	extern bool g_RemotePlayerActive[];
	for (int i = 0; i < MAX_PLAYERS; i++)
	{
		if (g_RemotePlayerActive[i])
			g_RemotePlayers[i].Draw();
	}

	// Bullet holes + impact particles: occluded by the map, write no depth.
	ImpactFx_SetCamera(mtxView);
	ImpactFx_Draw();

	// Debug draw: collision shapes (F3 toggle)
	if (isDebugCollision)
	{
		// Depth test off so outlines show through map objects.
		Direct3D_SetDepthEnable(false);

		Collision_DebugSetViewProj(view * proj);

		// Local player capsule (green)
		Capsule playerCapsule = g_PlayerFps->GetCapsule();
		Collision_DebugDraw(playerCapsule, { 0.0f, 1.0f, 0.0f, 1.0f });

		// Remote player capsules (red)
		for (int i = 0; i < MAX_PLAYERS; i++)
		{
			if (g_RemotePlayerActive[i] && !g_RemotePlayers[i].IsDead())
			{
				XMFLOAT3 rpos = g_RemotePlayers[i].GetRenderPosition();
				float height = g_RemotePlayers[i].GetHeight();
				float radius = 0.3f;
				Capsule remoteCapsule;
				remoteCapsule.pointA = { rpos.x, rpos.y + radius, rpos.z };
				remoteCapsule.pointB = { rpos.x, rpos.y + height - radius, rpos.z };
				remoteCapsule.radius = radius;
				Collision_DebugDraw(remoteCapsule, { 1.0f, 0.2f, 0.2f, 1.0f });
			}
		}

		// World AABB colliders
		for (const auto& collider : g_CollisionWorld.GetColliders())
		{
			XMFLOAT4 color = collider.isGround
				? XMFLOAT4{ 0.0f, 0.5f, 1.0f, 1.0f }   // blue for ground
				: XMFLOAT4{ 1.0f, 0.5f, 0.0f, 1.0f };   // orange for walls
			Collision_DebugDraw(collider.aabb, color);
		}

		// Shooting ray (yellow)
		XMFLOAT3 eyePos = g_PlayerFps->GetEyePosition();
		XMFLOAT3 fwd = { mtxView._13, mtxView._23, mtxView._33 };
		float rayLen = 200.0f;
		XMFLOAT3 rayEnd = {
			eyePos.x + fwd.x * rayLen,
			eyePos.y + fwd.y * rayLen,
			eyePos.z + fwd.z * rayLen
		};
		Collision_DebugDrawLine(eyePos, rayEnd, { 1.0f, 1.0f, 0.0f, 1.0f });

		Direct3D_SetDepthEnable(true);

		// Debug draw overwrote CB0; restore the 2D ortho projection.
		Sprite_Begin();

		PlayerCamFps_Debug(*g_PlayerFps);
	}

	float sw = (float)Direct3D_GetBackBufferWidth();
	float sh = (float)Direct3D_GetBackBufferHeight();

	Direct3D_SetDepthEnable(false);

	// Native four-arm dynamic crosshair (not Ultralight, so it is frame-locked
	// and pixel-exact). The inner gap follows the predicted spread cone plus the
	// recoil punch; arms shorten in ADS.
	if (g_GameState == PLAY && g_PlayerFps)
	{
		const float cx = sw * 0.5f;
		const float cy = sh * 0.5f;
		constexpr float TH = 2.0f;                  // line thickness (px)
		float dP = 0.0f, dY = 0.0f;
		PlayerCamFps_GetPunch(dP, dY);
		// rad -> px: tuned so bloomMax (1.5° ≈ 0.026 rad) lands ~24px at 1080p.
		constexpr float PX_PER_RAD = 900.0f;
		const float spreadPx = g_PlayerFps->GetSpreadRadians() * PX_PER_RAD;
		const float punchPx  = fabsf(dP) * (PX_PER_RAD * 2.5f);  // punch opens wider
		const bool  ads      = g_PlayerFps->IsADS();

		// ADS blend (no arm-length pop on the ADS transition).
		// Game_Draw has no frame dt (its signature takes no time), so the
		// blend converges with a fixed exponential factor — ~90% in 10 frames
		// (≈80ms at 75Hz), frame-rate dependent but imperceptibly so. IsADS()
		// already covers ADS_IN/ADS_OUT, so this eases across the whole
		// weapon-state-machine transition, matching the arm-length intent.
		static float s_adsBlend = 0.0f;
		const float adsTarget = ads ? 1.0f : 0.0f;
		s_adsBlend += (adsTarget - s_adsBlend) * 0.2f;
		const float arm = 10.0f + (6.0f - 10.0f) * s_adsBlend;   // 10 → 6 px

		// Inner gap eases toward its target (base + spread + punch). The
		// spread's ADS/HIP difference is a HARD switch inside
		// GetSpreadRadians (1.2° → 0.2° base cone); smoothing the gap absorbs
		// that pop instead of the crosshair snapping open/closed. The gap is
		// draw-layer state, so this also dampens spread jitter between frames.
		static float s_gap = 4.0f;
		const float gapTarget = 4.0f + spreadPx + punchPx;
		s_gap += (gapTarget - s_gap) * 0.2f;
		// Visual cap applied AFTER smoothing — the punch pulse alone is ~470px
		// at the 12° PUNCH_MAX (0.21 rad × 2250px/rad), which shoves the arms
		// off-screen. Truncating a punch pulse at the cap is accepted: the
		// visual bound wins, the crosshair never leaves the screen area
		// The eased state itself is pinned so a
		// recovery eases down from the visible 36px instead of stalling there
		// while a hidden higher value decays.
		constexpr float GAP_MAX = 36.0f;
		if (s_gap > GAP_MAX) s_gap = GAP_MAX;
		const float gapClamped = s_gap;

		const XMFLOAT4 BLACK = { 0.0f, 0.0f, 0.0f, 0.55f };
		const XMFLOAT4 WHITE = { 1.0f, 1.0f, 1.0f, 0.9f };
		// Four arms, each a 1px-larger black underlay then the white core, so it
		// stays crisp on any background. The arms fade out as ADS completes (the
		// player aims with the iron sight), riding the same blend as the arm shrink.
		// The hitmarker below does not fade, so hit feedback stays visible sighted.
		const float adsFade = 1.0f - s_adsBlend;
		if (adsFade <= 0.01f)
		{
			// fully sighted, nothing to draw
		}
		else
		{
			const XMFLOAT4 armBlack = { BLACK.x, BLACK.y, BLACK.z, BLACK.w * adsFade };
			const XMFLOAT4 armWhite = { WHITE.x, WHITE.y, WHITE.z, WHITE.w * adsFade };
			Sprite_Draw(g_OverlayTexId, cx - TH * 0.5f - 1.0f, cy - gapClamped - arm - 1.0f, TH + 2.0f, arm + 2.0f, armBlack);
			Sprite_Draw(g_OverlayTexId, cx - TH * 0.5f,       cy - gapClamped - arm,         TH,        arm,        armWhite);
			Sprite_Draw(g_OverlayTexId, cx - TH * 0.5f - 1.0f, cy + gapClamped - 1.0f,        TH + 2.0f, arm + 2.0f, armBlack);
			Sprite_Draw(g_OverlayTexId, cx - TH * 0.5f,       cy + gapClamped,               TH,        arm,        armWhite);
			Sprite_Draw(g_OverlayTexId, cx - gapClamped - arm - 1.0f, cy - TH * 0.5f - 1.0f,  arm + 2.0f, TH + 2.0f, armBlack);
			Sprite_Draw(g_OverlayTexId, cx - gapClamped - arm,       cy - TH * 0.5f,         arm,        TH,         armWhite);
			Sprite_Draw(g_OverlayTexId, cx + gapClamped - 1.0f,       cy - TH * 0.5f - 1.0f,  arm + 2.0f, TH + 2.0f, armBlack);
			Sprite_Draw(g_OverlayTexId, cx + gapClamped,             cy - TH * 0.5f,         arm,        TH,         armWhite);
		}
	}

	// Hitmarker: four 45° rotated ticks in an X just outside the arm tips;
	// white = hit, red = kill. PlayerFps owns the ~140ms fade.
	if (g_GameState == PLAY && g_PlayerFps)
	{
		const float a = g_PlayerFps->GetHitmarkerAlpha();
		if (a > 0.0f)
		{
			const float cx = sw * 0.5f, cy = sh * 0.5f;
			// Each tick runs outward from radius O to O+L along a 45° diagonal, so its
			// midpoint is at radius O+L/2:
			//   mx,my = centre + (O+L/2)·(dx,dy)/√2
			// Sprite_Draw positions a rect by its unrotated top-left:
			//   sx = mx - sw/2,  sy = my - sh/2
			// Screen y is down and positive RotationZ turns +x toward +y, so +45° leans
			// "╲" (NW-SE) and -45° leans "╱" (NE-SW). NE & SW and NW & SE are collinear
			// pairs, so the four bars read as one X.
			constexpr float O = 14.0f;         // inner radius (tick inner end)
			constexpr float L = 13.0f;         // tick length along the diagonal
			constexpr float CORE_T = 2.0f;     // white/red core thickness, matches the crosshair arm TH
			constexpr float OUTLINE_T = 4.0f;  // black underlay thickness (1px a side), same as the crosshair arm outline
			constexpr float PI = 3.14159265f;
			const float ang[4] = { -PI / 4.0f, +PI / 4.0f, +PI / 4.0f, -PI / 4.0f };
			                        // NE=╱     NW=╲       SE=╲       SW=╱
			const XMFLOAT4 BLACK = { 0.0f, 0.0f, 0.0f, 0.7f * a };
			const XMFLOAT4 WHITE = { 1.0f, 1.0f, 1.0f, 1.0f * a };
			const XMFLOAT4 RED   = { 1.0f, 0.25f, 0.25f, 1.0f * a };
			const XMFLOAT4& col =
				g_PlayerFps->GetHitmarkerKill() ? RED : WHITE;
			// Corner directions: NE, NW, SE, SW (X shape).
			const float dx[4] = {  1.0f, -1.0f,  1.0f, -1.0f };
			const float dy[4] = { -1.0f, -1.0f,  1.0f,  1.0f };
			const int texW = (int)Texture_GetWidth(g_OverlayTexId);
			const int texH = (int)Texture_GetHeight(g_OverlayTexId);
			const float mid = O + L * 0.5f;   // tick midpoint radius
			const float invSqrt2 = 0.70710678f;
			for (int c = 0; c < 4; c++)
			{
				const float mx = cx + mid * invSqrt2 * dx[c];
				const float my = cy + mid * invSqrt2 * dy[c];
				// Black underlay first (1px thicker each long side), then the
				// core; both length L, rotated about the same midpoint.
				Sprite_Draw(g_OverlayTexId,
					mx - L * 0.5f, my - OUTLINE_T * 0.5f,
					L, OUTLINE_T, 0, 0, texW, texH, ang[c], BLACK);
				Sprite_Draw(g_OverlayTexId,
					mx - L * 0.5f, my - CORE_T * 0.5f,
					L, CORE_T, 0, 0, texW, texH, ang[c], col);
			}
		}
	}

	// Fade overlay (depth off so it covers everything including crosshair)
	Fade_Draw();

	Direct3D_SetDepthEnable(true);
}

void Game_Finalize()
{
	Audio_StopLoop(g_AmbientLoop);
	g_AmbientLoop = AudioHandle{};

	Camera_Finalize();
	PlayerCamTps_Finalize();
	PlayerCamFps_Finalize();
	// Game_Initialize news a PlayerFps on every game-scene entry, so free it here.
	// Impact FX goes first: it shares the D3D device that is still alive here.
	ImpactFx_Finalize();
	g_PlayerFps->Finalize();
	delete g_PlayerFps;
	g_PlayerFps = nullptr;
	ModelAni_Release(g_pModel0);
	Map_Finalize();
	Font_Finalize();
	Widget_Finalize();
	// Clear any death/respawn fade so a full-screen tint can't persist onto the
	// next scene (e.g. quitting to title while dead).
	Fade_Reset();
	Fade_Finalize();
}

void Game_SetState(GameState state)
{
	g_GameState = state;
}

GameState Game_GetState()
{
	return g_GameState;
}

const char* Game_GetCorrectionMode()
{
	return g_CorrectionMode;
}

float Game_GetCorrectionError()
{
	return g_CorrectionError;
}

CollisionWorld* Game_GetCollisionWorld()
{
	return &g_CollisionWorld;
}

PlayerFps* Game_GetLocalPlayer()
{
	return g_PlayerFps;
}

uint32_t Game_GetClientTick()
{
	return g_PlayerFps ? g_PlayerFps->GetClientTick() : 0;
}

bool Game_IsPlayerInputLocked()
{
	return g_PlayerFps ? g_PlayerFps->IsInputLocked() : false;
}

void Game_GetViewTick(uint32_t& outTick, float& outFrac)
{
	// Map the interp-delayed render time (what the player actually sees of remote
	// players) back into server-tick space, using the same bracketing rules as
	// RemotePlayer::Update so the reported tick matches the render.
	outTick = 0;  // sentinel: no data, server must not rewind
	outFrac = 0.0f;
	if (g_TickTimeBuffer.empty()) return;

	const double renderTime = g_ClientClock - RemotePlayer::INTERPOLATION_DELAY;

	// INTERP: find consecutive pair with t0 <= renderTime < t1. Pairs with
	// t0 >= t1 (snapshots drained in the same frame share one receiveTime) are
	// skipped, as in RemotePlayer::Update.
	for (size_t i = 0; i + 1 < g_TickTimeBuffer.size(); ++i)
	{
		const TickTimeEntry& a = g_TickTimeBuffer[i];
		const TickTimeEntry& b = g_TickTimeBuffer[i + 1];
		if (a.receiveTime >= b.receiveTime) continue;
		if (a.receiveTime <= renderTime && renderTime < b.receiveTime)
		{
			const double alpha = (renderTime - a.receiveTime) / (b.receiveTime - a.receiveTime);
			// Lerp in tick space: the tick gap may be >1 on drops, matching the position
			// lerp RemotePlayer does across the same pair.
			const double fracTick = static_cast<double>(a.serverTick)
				+ static_cast<double>(b.serverTick - a.serverTick) * alpha;
			outTick = static_cast<uint32_t>(fracTick);
			outFrac = static_cast<float>(fracTick - static_cast<double>(outTick));
			return;
		}
	}

	// EXTRAP / SNAP: renderTime past the newest snapshot
	const TickTimeEntry& newest = g_TickTimeBuffer.back();
	if (renderTime >= newest.receiveTime)
	{
		double ahead = renderTime - newest.receiveTime;
		// Beyond the extrapolation limit RemotePlayer snaps to the newest
		// snapshot, so report exactly that tick.
		if (ahead > RemotePlayer::MAX_EXTRAPOLATION_TIME) ahead = 0.0;
		const double fracTick = static_cast<double>(newest.serverTick) + ahead * SERVER_TICK_RATE;
		outTick = static_cast<uint32_t>(fracTick);
		outFrac = static_cast<float>(fracTick - static_cast<double>(outTick));
	}
	// renderTime < oldest (WAIT mode) → outTick stays 0 (no compensation)
}

int Game_LastAudioEventCount() { return (int)g_LastAudioEventCount; }

