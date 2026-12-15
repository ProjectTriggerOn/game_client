#include "game.h"

#include "scene.h"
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
#include "crosshair_gap.h"
#include "i_network.h"
#include "impact_fx.h"
#include "remote_player.h"
#include "interp_clock.h"
#include "net_client_types.h"
#include "system_timer.h"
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
	// The F1 net overlay ships in Release too: it only reports what the client
	// was already told, so it is not a cheat surface.
	bool isDebugCollision = false;
#if defined(_DEBUG)
	// Free-fly camera is Debug-only: it detaches the view from the simulated player.
	bool isDebugCam = false;
#else
	constexpr bool isDebugCam = false;
#endif
	PlayerFps* g_PlayerFps;
	GameState g_GameState;
	
	// Remote-player render clock (C8): one render tick per frame, shared by
	// every RemotePlayer and reported to the server as the view tick.
	sim::InterpClock g_InterpClock;
	bool   g_HasRenderTick = false;
	double g_RenderTick = 0.0;

	// ========================================================================
	// Snapshot gate + scoring
	//
	// g_LastSnapshot is the newest ACCEPTED snapshot (the gate: a snapshot is
	// accepted only if its serverTick is newer). Older ones arrive reordered
	// and only fill gaps in the remote timelines.
	// ========================================================================
	Snapshot g_LastSnapshot{};
	bool     g_HasSnapshot = false;
	uint32_t g_LastShownKillSeq = 0;   // highest kill seq already pushed to the feed
	bool     g_ScoreboardShown = false;

	// Audio events are derived once per frame from the newest accepted
	// snapshot: every signal it reads is cumulative (fireCounter,
	// latestKillSeq) or a level flag, so the newest carries the full delta.
	AudioEventState g_AudioEventState{};
	uint8_t         g_LastAudioEventCount = 0;  // debug readout: last derivation's event count

	// Last DisconnectReason shown on the HUD banner (NONE = hidden).
	uint32_t g_ShownDisconnectReason = DisconnectReason::NONE;

	// Ambient bed loop handle. Started in Game_Initialize, stopped in
	// Game_Finalize, so a scene exit never leaves it playing.
	AudioHandle g_AmbientLoop{};

	// Append {"id":I,"k":K,"d":D,"me":bool} rows for one team into a bounded
	// buffer; returns chars written. Iterates the local player (under localTeam)
	// then the clamped remotes[], splitting by team.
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
		if (s.localTeam == team)
			emit(s.localPlayerId, s.localKills, s.localDeaths);
		const uint8_t rc = (s.remoteCount < (MAX_PLAYERS - 1))
			? s.remoteCount : static_cast<uint8_t>(MAX_PLAYERS - 1);
		for (uint8_t i = 0; i < rc; ++i)
			if (s.remotes[i].team == team)
				emit(s.remotes[i].playerId, s.remotes[i].kills, s.remotes[i].deaths);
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

	uint8_t ClampedRemoteCount(const Snapshot& s)
	{
		// A corrupted count must not read past remotes[].
		return (s.remoteCount < (MAX_PLAYERS - 1))
			? s.remoteCount : static_cast<uint8_t>(MAX_PLAYERS - 1);
	}

	// A reordered (older) snapshot only fills gaps in the timelines of players
	// who are currently in the match; it never changes who is.
	void PushRemotesOnly(const Snapshot& s)
	{
		const uint8_t rc = ClampedRemoteCount(s);
		for (uint8_t i = 0; i < rc; ++i)
		{
			const uint8_t rid = s.remotes[i].playerId;
			if (rid < MAX_PLAYERS && g_RemotePlayerActive[rid])
				g_RemotePlayers[rid].PushState(s.serverTick, s.remotes[i]);
		}
	}

	// An accepted snapshot also defines the active set: present = active,
	// absent = left (its timeline is cleared on deactivation).
	void PushRemotesAndActiveSet(const Snapshot& s)
	{
		const uint8_t rc = ClampedRemoteCount(s);
		bool seen[MAX_PLAYERS] = {};
		for (uint8_t i = 0; i < rc; ++i)
		{
			const uint8_t rid = s.remotes[i].playerId;
			if (rid >= MAX_PLAYERS) continue;
			seen[rid] = true;
			g_RemotePlayerActive[rid] = true;
			g_RemotePlayers[rid].SetActive(true);
			g_RemotePlayers[rid].SetTeam(s.remotes[i].team);
			g_RemotePlayers[rid].PushState(s.serverTick, s.remotes[i]);
		}
		for (int i = 0; i < MAX_PLAYERS; i++)
		{
			if (g_RemotePlayerActive[i] && !seen[i])
			{
				g_RemotePlayerActive[i] = false;
				g_RemotePlayers[i].SetActive(false);
			}
		}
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

	SkyDome_Initialize(Map_GetSkyAsset());
	g_PlayerFps = new PlayerFps();
	g_PlayerFps->Initialize();

	ImpactFx_Initialize();

	Camera_Initialize();
	PlayerCamTps_Initialize();
	PlayerCamFps_Initialize();
	PlayerCamFps_SetInvertY(true);
	// Mouse mode is owned by MousePolicy_Apply - no direct calls here
	Fade_Initialize();

	// Every game-scene entry is a new session: PLAY and NEXT MATCH call
	// BeginJoinSession and then (re)load this scene behind the curtain. The
	// server may restart its tick numbering, so every tick-keyed tracker starts
	// over: the snapshot gate, the interp clock, every remote timeline, the
	// kill-feed seq and the audio derivation. PlayerFps was just new'd, so its
	// prediction is fresh too. Hidden scoreboard, zeroed debug readout.
	g_HasSnapshot = false;
	g_LastSnapshot = Snapshot{};
	g_InterpClock.Reset();
	g_HasRenderTick = false;
	g_RenderTick = 0.0;
	for (int i = 0; i < MAX_PLAYERS; i++)
	{
		g_RemotePlayers[i].ResetTimeline();
		g_RemotePlayers[i].SetActive(false);
		g_RemotePlayerActive[i] = false;
	}
	g_LastShownKillSeq = 0;
	g_ScoreboardShown = false;
	g_LastAudioEventCount = 0;
	g_AudioEventState.Reset();
	g_NetDebugInfo = NetworkDebugInfo{};
	g_ShownDisconnectReason = DisconnectReason::NONE;
	UI::PushScoreboardVisible(false);
	UI::PushConnectionError(DisconnectReason::NONE);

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

	// Pause / settings is a menu overlay, not a world freeze. Nothing here
	// early-returns: the network is drained every frame (or the snapshot stream
	// backs up), remote players keep interpolating, and the local prediction
	// keeps stepping and sending one command per tick - the sampler gives
	// neutral input while gameplay is inactive, so the server keeps the player
	// still instead of underrunning. Only the camera and the debug toggles
	// need gameplay to be active.
	const bool gameplayActive = (g_GameState == PLAY) && !SceneTransition_IsActive();

	if (gameplayActive)
	{
		if (KeyLogger_IsTrigger(KK_F1)) isDebugCollision = !isDebugCollision;
#if defined(_DEBUG)
		if (KeyLogger_IsTrigger(KK_C))  isDebugCam = !isDebugCam;
#endif
	}

	// ========================================================================
	// Snapshot pipeline (C4): drain everything that arrived this frame.
	//
	// Older than the last accepted: fill remote timeline gaps, nothing else.
	// Newer: accept it - remotes and the active set, per-tick effects (the
	// hitmarker latch, the damage flash, the kill feed), HUD, match end,
	// metrics. Local prediction and the interp clock then run ONCE with the
	// newest accepted snapshot.
	// ========================================================================
	extern INetwork* g_pNetwork;

	Snapshot snap;
	double   recvTime = 0.0;
	bool     acceptedAny = false;
	double   newestRecvTime = 0.0;
	while (g_pNetwork && g_pNetwork->ReceiveSnapshot(snap, recvTime))
	{
		if (g_HasSnapshot && !TickNewer(snap.serverTick, g_LastSnapshot.serverTick))
		{
			PushRemotesOnly(snap);
			continue;
		}

		g_NetDebugInfo.tickDelta = g_HasSnapshot ? snap.serverTick - g_LastSnapshot.serverTick : 0;
		g_NetDebugInfo.lastServerTick = snap.serverTick;
		g_NetDebugInfo.hasData = true;
		g_NetDebugInfo.snapshotsThisSecond++;

		g_LastSnapshot = snap;
		g_HasSnapshot = true;
		acceptedAny = true;
		newestRecvTime = recvTime;

		PushRemotesAndActiveSet(snap);
		g_PlayerFps->ApplyLastShot(snap);
		g_PlayerFps->ApplyHitBy(snap);

		// Live HUD: team scores + match timer (dirty-flag dedups to 1 call/frame)
		UI::PushScores(snap.redScore, snap.blueScore);
		UI::PushMatchTimer(snap.matchTimeRemaining);
		// Pre-match phase banner. matchTimeRemaining doubles as the COUNTDOWN
		// clock (see MatchState in protocol.h), so the same value drives both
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

			// Leave the server's match room now that the round is over. Sitting
			// on the result screen must NOT count as occupying a slot: if it
			// did, one player pressing NEXT MATCH would reach MIN_PLAYERS on
			// their own and yank everyone still reading the scoreboard into the
			// next round. NEXT MATCH is what rejoins.
			//
			// Safe to do mid-loop: the result payload is already built from this
			// snapshot, and dropping the queue just ends the drain early.
			g_pNetwork->LeaveSession();
		}
	}

	// Refused or dropped (version mismatch, server full, shutdown): say why on
	// the HUD. Re-pushed every frame while set, like the phase banner, so it
	// survives the HUD page being injected after the refusal arrived;
	// BeginJoinSession clears the reason, so a rejoin hides it.
	{
		const uint32_t reason = g_pNetwork ? g_pNetwork->LastDisconnectReason()
		                                   : static_cast<uint32_t>(DisconnectReason::NONE);
		if (reason != g_ShownDisconnectReason || reason != DisconnectReason::NONE)
		{
			g_ShownDisconnectReason = reason;
			UI::PushConnectionError(static_cast<int>(reason));
		}
	}

	const double rttSeconds = g_pNetwork ? g_pNetwork->GetRTT() / 1000.0 : 0.0;
	if (acceptedAny)
	{
		g_InterpClock.OnSnapshot(g_LastSnapshot.serverTick, newestRecvTime);
		g_PlayerFps->OnSnapshot(g_LastSnapshot, rttSeconds);
		g_NetDebugInfo.inputLead = g_LastSnapshot.inputLead;
		g_NetDebugInfo.underruns = g_LastSnapshot.underruns;
	}

	// One render tick per frame for every remote player and for the view tick
	// the local commands carry (Game_GetViewTick), so the server rewinds to
	// exactly what was drawn.
	if (g_HasSnapshot)
	{
		g_HasRenderTick = g_InterpClock.Advance(SystemTimer_GetTime(),
		                                        g_LastSnapshot.serverTick, g_RenderTick);
	}

	// Local player: sample, latch, predict every due tick, send.
	g_PlayerFps->Update(elapsed_time);
	ImpactFx_Update(elapsed_time);

	if (gameplayActive)
	{
		// Push live HUD data to the UI (C++ -> JS).
		UI::PushHealth(g_PlayerFps->GetHealth(), MatchConfig::MAX_HEALTH);
		UI::PushAmmo(g_PlayerFps->GetAmmo(), g_PlayerFps->GetAmmoReserve());
	}

	// Tab scoreboard: an overlay WITHIN the hud page (Display level - no cursor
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

	// Debug readout
	{
		const net::LocalPrediction& pred = g_PlayerFps->Prediction();
		g_NetDebugInfo.targetLead = pred.Clock().TargetLead();
		g_NetDebugInfo.resyncs = pred.ResyncCount();
		g_NetDebugInfo.jumps = pred.JumpCount();
		g_NetDebugInfo.pauses = pred.PauseCount();
		g_NetDebugInfo.renumbers = pred.RenumberCount();
		g_NetDebugInfo.corrections = g_PlayerFps->GetCorrectionCount();
		g_NetDebugInfo.lastCorrectionError = g_PlayerFps->GetCorrectionError();
		g_NetDebugInfo.interpDelayTicks = g_InterpClock.HasData() ? g_InterpClock.DelayTicks() : 0.0;
		g_NetDebugInfo.rttMs = g_pNetwork ? g_pNetwork->GetRTT() : 0;
		g_NetDebugInfo.snapshotRateTimer += elapsed_time;
		if (g_NetDebugInfo.snapshotRateTimer >= 1.0)
		{
			g_NetDebugInfo.snapshotsPerSecond = g_NetDebugInfo.snapshotsThisSecond;
			g_NetDebugInfo.snapshotsThisSecond = 0;
			g_NetDebugInfo.snapshotRateTimer -= 1.0;
		}
	}

	SkyDome_SetPosition(g_PlayerFps->GetRenderPosition());

	// Camera follows the local player - frozen while paused (modal mouse delta
	// is zero anyway).
	if (gameplayActive)
	{
		if (isDebugCam)
		{
			PlayerCamTps_Update_Maya(elapsed_time, g_PlayerFps->GetRenderPosition());
		}
		else {
			PlayerCamFps_Update(elapsed_time, g_PlayerFps->GetEyePosition());
		}
	}

	// Remote players render the shared render tick.
	if (g_HasRenderTick)
	{
		for (int i = 0; i < MAX_PLAYERS; i++)
		{
			if (g_RemotePlayerActive[i])
				g_RemotePlayers[i].Update(elapsed_time, g_RenderTick);
		}
	}

	// Positions resolve to the remote player's render position so the sound lines
	// up with the model the player can see, not the raw server state.
	if (g_HasSnapshot)
	{
		AudioEvent    events[32];
		uint8_t       dropped = 0;
		const uint8_t count = AudioEvents_Derive(g_AudioEventState, g_LastSnapshot,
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

	// Debug draw: collision shapes + the debug text overlay (F1 toggle)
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

		// Draw all world AABB colliders
		for (const sim::Collider& collider : Map_GetColliders())
		{
			XMFLOAT4 color = collider.isGround
				? XMFLOAT4{ 0.0f, 0.5f, 1.0f, 1.0f }   // blue for ground
				: XMFLOAT4{ 1.0f, 0.5f, 0.0f, 1.0f };   // orange for walls
			AABB box;
			box.min = ToXM(collider.box.min);
			box.max = ToXM(collider.box.max);
			Collision_DebugDraw(box, color);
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
		const bool  ads = g_PlayerFps->IsADS();

		// ADS blend, so arm length does not pop. Game_Draw has no frame dt, so this
		// uses a fixed factor (~90% in 10 frames); the frame-rate dependence is not
		// noticeable. IsADS() covers ADS_IN/ADS_OUT, so it eases across the whole
		// transition.
		static float s_adsBlend = 0.0f;
		const float adsTarget = ads ? 1.0f : 0.0f;
		s_adsBlend += (adsTarget - s_adsBlend) * 0.2f;
		const float arm = 10.0f + (6.0f - 10.0f) * s_adsBlend;   // 10 → 6 px

		// The gap eases toward its target (see crosshair_gap.h). Spread switches hard
		// between ADS and HIP (1.2° -> 0.2° base cone); smoothing absorbs that pop
		// and damps frame-to-frame jitter.
		static float s_gap = Crosshair::GAP_BASE_PX;
		// Movement term from the player's own velocity via the same helper the
		// server uses, so the gap shows the cone the server will actually use.
		const DirectX::XMFLOAT3& vel = g_PlayerFps->GetVelocity();
		const float moveFactor = RecoilMath::MoveFactorFromVelocity(vel.x, vel.z);
		const float gapTarget = Crosshair::GapTargetPixels(
			g_PlayerFps->GetRecoilState(), g_PlayerFps->GetTeam(), ads, moveFactor);
		s_gap += (gapTarget - s_gap) * 0.2f;
		// Clamp the eased state itself so recovery eases down from the visible cap.
		s_gap = Crosshair::ClampGap(s_gap);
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
	// The frame's render tick (C8): what the player sees of remote players,
	// so the server rewinds to exactly what was drawn. 0/0 = no data yet, the
	// server must not rewind.
	outTick = 0;
	outFrac = 0.0f;
	if (!g_HasRenderTick) return;
	const double whole = std::floor(g_RenderTick);
	outTick = static_cast<uint32_t>(whole);
	outFrac = static_cast<float>(g_RenderTick - whole);
}

double Game_GetRenderTick()
{
	return g_HasRenderTick ? g_RenderTick : 0.0;
}

int Game_LastAudioEventCount() { return (int)g_LastAudioEventCount; }

