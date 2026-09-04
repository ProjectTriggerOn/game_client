#include "player_fps.h"
#include "player_cam_fps.h"
#include "animator.h"
#include "audio.h"
#include "key_logger.h"
#include "cube.h"
#include "debug_log.h"
#include "direct3d.h"
#include "fade.h"
#include "game.h"
#include "input_producer.h"
#include "mouse.h"
#include "ms_logger.h"
#include "reticle.h"
#include "shader_3d_ani.h"
#include "../UI/ui_manager.h"   // UI::PushDamageFlash

using namespace DirectX;

PlayerFps::PlayerFps()
	: m_Position({ 0,0,0 })
	, m_Velocity({ 0,0,0 })
	, m_RenderOffset({ 0,0,0 })
	, m_CorrectionMode("NONE")
	, m_CorrectionError(0.0f)
	, m_LastServerTick(0)
	, m_InputHistoryHead(0)
	, m_InputHistoryCount(0)
	, m_CurrentClientTick(0)
	, m_InResimulation(false)
	, m_ModelFront({ 0,0,1 })
	, m_CamRelativePos({ 0.0f, 0.0f,0.3f })
	, m_Height(1.6f)
	, m_CapsuleRadius(0.3f)
	, m_IsJump(false)
	, m_JumpPending(false)
	, m_pCollisionWorld(nullptr)
	, m_PhysicsAccumulator(0.0)
	, m_PrevPhysicsPosition({ 0,0,0 })
	, m_PhysicsAlpha(0.0f)
	, m_Model(nullptr)
	, m_Animator(nullptr)
	, m_ReticleModel(nullptr)
	, m_ReticleCenter({ 0.0f, 0.0f, 0.0f })
	, m_StateMachine(nullptr)
	, m_Ammo(WeaponConfig::MAG_SIZE)
	, m_AmmoReserve(WeaponConfig::MAX_RESERVE)
	, m_WeaponRPM(600.0)
	, m_FireTimer(0.0)
	, m_FireCounter(0)
	, m_TransitionFiring(false)
	, m_TeamId(PlayerTeam::RED)
	, m_Health(200)
	, m_IsDead(false)
	, m_WasDead(true)   // treat first connection as respawn so yaw is initialized
	, m_RespawnLockTimer(0.0)
{
}

PlayerFps::~PlayerFps()
{
	Finalize();
}

void PlayerFps::Initialize(const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT3& front,
                            CollisionWorld* pCollisionWorld)
{
	m_Position = position;
	m_pCollisionWorld = pCollisionWorld;
	m_Velocity = { 0.0f, 0.0f, 0.0f };
	m_RenderOffset = { 0.0f, 0.0f, 0.0f };
	m_CorrectionMode = "NONE";
	m_CorrectionError = 0.0f;
	m_LastServerTick = 0;
	m_PhysicsAccumulator = 0.0;
	m_PrevPhysicsPosition = position;
	m_PhysicsAlpha = 0.0f;
	m_WasDead = true;   // first snapshot will set yaw toward world center
	m_Ammo        = WeaponConfig::MAG_SIZE;
	m_AmmoReserve = WeaponConfig::MAX_RESERVE;

	XMStoreFloat3(&m_ModelFront, XMVector3Normalize(XMLoadFloat3(&front)));

	m_StateMachine = new PlayerStateMachine();
	
	const char* modelPath = (m_TeamId == PlayerTeam::BLUE)
		? "resource/model/blue_arm003.fbx"
		: "resource/model/red_arm003.fbx";
	m_Model = ModelAni_Load(modelPath);

	if (m_Model)
	{
		m_Animator = new Animator();
		m_Animator->Init(m_Model);
	}

	const char* reticlePath = (m_TeamId == PlayerTeam::BLUE)
		? "resource/model/blue_arm003_reticle.fbx"
		: "resource/model/red_arm003_reticle.fbx";
	m_ReticleModel = ModelLoad(reticlePath, 1.0f);
	Reticle_Initialize();
	m_ReticleCenter = Reticle_GetCenter(m_ReticleModel);
}

void PlayerFps::Finalize()
{
	if (m_Animator)
	{
		delete m_Animator;
		m_Animator = nullptr;
	}
	if (m_Model)
	{
		ModelAni_Release(m_Model);
		m_Model = nullptr;
	}
	if (m_ReticleModel)
	{
		ModelRelease(m_ReticleModel);
		m_ReticleModel = nullptr;
	}
}

void PlayerFps::SetTeam(uint8_t teamId)
{
	if (teamId == m_TeamId) return;
	m_TeamId = teamId;

	if (m_Animator)
	{
		delete m_Animator;
		m_Animator = nullptr;
	}
	if (m_Model)
	{
		ModelAni_Release(m_Model);
		m_Model = nullptr;
	}
	if (m_ReticleModel)
	{
		ModelRelease(m_ReticleModel);
		m_ReticleModel = nullptr;
	}

	const char* modelPath = (m_TeamId == PlayerTeam::BLUE)
		? "resource/model/blue_arm003.fbx"
		: "resource/model/red_arm003.fbx";
	m_Model = ModelAni_Load(modelPath);

	if (m_Model)
	{
		m_Animator = new Animator();
		m_Animator->Init(m_Model);
	}

	const char* reticlePath = (m_TeamId == PlayerTeam::BLUE)
		? "resource/model/blue_arm003_reticle.fbx"
		: "resource/model/red_arm003_reticle.fbx";
	m_ReticleModel = ModelLoad(reticlePath, 1.0f);
	Reticle_Initialize();
	m_ReticleCenter = Reticle_GetCenter(m_ReticleModel);
}

// Client mirror of GameServer::ProcessFiring's ammo path. The server arms the
// empty reload the instant the mag runs dry, so every fire site here must too,
// or the server runs its reload while the client sits at 0 waiting for the next
// trigger pull. Ammo is predicted, never rolled back, and not synced during a
// reload, so nothing downstream repairs a mismatch. The refill still happens
// only on the state machine's natural timeout.
void PlayerFps::ConsumeRound()
{
	m_Ammo--;
	m_FireCounter++;

	// Predicted locally so the shot is heard without a round trip.
	Audio_PlayOneShot(SoundId::WeaponFire);

	if (m_Ammo == 0 && m_AmmoReserve > 0)
	{
		m_StateMachine->SetWeaponState(WeaponState::RELOADING_OUT_OF_AMMO);
		// The auto-reload starts now, so its "empty" cue plays with the shot that
		// emptied the mag, as on the manual R path.
		Audio_PlayOneShot(SoundId::WeaponReloadEmpty);
	}

	// ---- Recoil prediction ------------------------------------
	// Same pure table as the server: fireCounter was just incremented, so
	// (fireCounter-1) is this shot's pattern index. dt=0 — the per-frame
	// decay below owns recovery. AddPunch feeds the RENDERED offset only.
	{
		const bool ads = IsADS();
		// Per-shot increment: RecoilAdvance returns the new integrated pool;
		// the camera punch accumulator only receives THIS shot's delta, so the
		// rendered offset converges like the server's.
		float preDp = 0.0f, preDy = 0.0f;
		RecoilMath::RecoilTotalOffsets(m_Recoil, preDp, preDy);
		RecoilMath::RecoilAdvance(m_Recoil, m_TeamId,
		                          static_cast<uint16_t>(m_FireCounter & 0xFFFFu),
		                          ads, /*newlyFired=*/true, /*dt=*/0.0f, m_NowSec);
		float dp = 0.0f, dy = 0.0f;
		RecoilMath::RecoilTotalOffsets(m_Recoil, dp, dy);
		PlayerCamFps_AddPunch(dp - preDp, dy - preDy);   // increment only
	}
}

void PlayerFps::Update(double elapsed_time)
{
	const float frameDt = static_cast<float>(elapsed_time);
	// Monotonic clock for the recoil decay-suspend window. Advanced before the
	// decay and fire sites below so a shot stamped this frame uses this frame's time.
	m_NowSec += elapsed_time;

	// Recoil punch decay at frame rate (fps-independent exponential). The
	// camera punch accumulator keeps its OWN recovery — it is a pure delta-sync
	// follower of the pool below (AddPunch is called only on fire/reconcile, so
	// the pool's per-frame negative delta is never fed to it). Same
	// exp(-decayHz*dt) rate as the pool (both read the shooter's WeaponSpec
	// decayHz), so the rendered view tracks the pool exactly. While the trigger
	// is down (a shot within the last FIRE_SUSPEND_DECAY_S) the camera does NOT
	// decay either — a burst keeps climbing; recovery starts only once
	// the pool's decay gate below clears.
	if (m_NowSec - m_Recoil.lastFireTime >= RecoilConfig::FIRE_SUSPEND_DECAY_S)
		PlayerCamFps_DecayPunch(RecoilConfig::SpecForTeam(m_TeamId).decayHz, frameDt);

	// Recoil pool decay at frame rate — SAME exponential formula the server
	// ticks with (one truth source). The exp(-decayHz*dt)
	// recovery is applied ONLY when nowSec is at least FIRE_SUSPEND_DECAY_S past
	// the last shot (see RecoilAdvance) — punch/bloom accumulate for a whole
	// burst, then return to zero once the trigger is released. Previously the
	// pool shrank between shots and punch plateaued ~5° after a few rounds; the
	// camera punch follows via its own gated decay + the reconcile delta.
	RecoilMath::RecoilAdvance(m_Recoil, m_TeamId,
	                          static_cast<uint16_t>(m_FireCounter & 0xFFFFu),
	                          /*ads=*/false, /*newlyFired=*/false,
	                          frameDt, m_NowSec);

	// Hitmarker fade, ~140ms linear.
	constexpr float HITMARKER_LIFE = 0.14f;
	if (m_HitmarkerAlpha > 0.0f)
		m_HitmarkerAlpha = std::fmax(0.0f, m_HitmarkerAlpha - frameDt / HITMARKER_LIFE);

	// Decay the correction render offset toward zero (~100ms), at frame rate.
	constexpr float OFFSET_DECAY_RATE = 20.0f;  // Faster decay = less visible correction
	float decayFactor = 1.0f - OFFSET_DECAY_RATE * frameDt;
	if (decayFactor < 0.0f) decayFactor = 0.0f;
	m_RenderOffset.x *= decayFactor;
	m_RenderOffset.y *= decayFactor;
	m_RenderOffset.z *= decayFactor;

	if (m_IsDead)
	{
		return;
	}

	// Respawn: keep rendering and play the draw, but lock gameplay input until the
	// fade ends. InputProducer sends neutral input while locked, so the server holds
	// us at the spawn point and prediction stays in sync. The camera stays live.
	if (m_RespawnLockTimer > 0.0)
	{
		m_RespawnLockTimer -= elapsed_time;
		m_ModelFront = PlayerCamFps_GetFront();
		m_StateMachine->SetPlayerState(PlayerState::IDLE);
		if (m_Model && m_Animator)
			m_StateMachine->Update(elapsed_time, m_Animator);
		return;
	}

	// Fixed-timestep physics at the server's tick rate, so prediction does not
	// diverge with a frame-rate dependent dt.
	const double maxDelta = TICK_DURATION * 4.0;  // Max 4 ticks per frame
	double clampedDelta = (elapsed_time > maxDelta) ? maxDelta : elapsed_time;
	m_PhysicsAccumulator += clampedDelta;

	InputCmd currentCmd;
	if (g_pInputProducer)
	{
		currentCmd = g_pInputProducer->GetLastInputCmd();
	}
	else
	{
		currentCmd = {};
		currentCmd.tickId = m_CurrentClientTick;
	}

	XMFLOAT3 camFront = PlayerCamFps_GetFront();
	m_ModelFront = camFront;

	// Must match the server exactly: world-space input from yaw only, not the 3D
	// camera vector.
	float yaw = currentCmd.yaw;
	float frontX = sinf(yaw);
	float frontZ = cosf(yaw);
	float rightX = frontZ;
	float rightZ = -frontX;

	float worldInputX = currentCmd.moveAxisX * rightX + currentCmd.moveAxisY * frontX;
	float worldInputZ = currentCmd.moveAxisX * rightZ + currentCmd.moveAxisY * frontZ;

	float inputMag = sqrtf(worldInputX * worldInputX + worldInputZ * worldInputZ);
	if (inputMag > 1.0f) { worldInputX /= inputMag; worldInputZ /= inputMag; }

	bool tryRunning = (currentCmd.buttons & InputButtons::SPRINT) != 0;

	// Jump is latched per frame so a press between physics ticks is not lost.
	if (KeyLogger_IsTrigger(KK_SPACE)) m_JumpPending = true;

	while (m_PhysicsAccumulator >= TICK_DURATION)
	{
		// For sub-tick interpolation.
		m_PrevPhysicsPosition = m_Position;
		const float dt = static_cast<float>(TICK_DURATION);

		// Resynced to the server tick on the first snapshot.
		m_CurrentClientTick++;

		InputCmd tickCmd = currentCmd;
		tickCmd.tickId = m_CurrentClientTick;

		ApplyPhysicsTick(worldInputX, worldInputZ, tickCmd.buttons, dt);

		RecordInputHistory(tickCmd, worldInputX, worldInputZ);

		m_PhysicsAccumulator -= TICK_DURATION;
	}

	// Sub-tick interpolation alpha (0.0 = at last tick, 1.0 = at next tick)
	m_PhysicsAlpha = static_cast<float>(m_PhysicsAccumulator / TICK_DURATION);

	if (inputMag > 0.01f)
	{
		m_StateMachine->SetPlayerState(tryRunning ? PlayerState::RUNNING : PlayerState::WALKING);
	}
	else
	{
		m_StateMachine->SetPlayerState(PlayerState::IDLE);
	}

	bool isPressingLeft = isButtonDown(MBT_LEFT);
	bool isPressingRight = isButtonDown(MBT_RIGHT);
	
	bool isRightTrigger = MSLogger_IsTrigger(MBT_RIGHT);
	WeaponState ws = m_StateMachine->GetWeaponState();
	bool isReloading = (ws == WeaponState::RELOADING || ws == WeaponState::RELOADING_OUT_OF_AMMO);
	if ((isPressingRight && !isReloading &&
	     ws != WeaponState::ADS && ws != WeaponState::ADS_FIRING) ||
	    (isRightTrigger && isReloading))
	{
		// Still true while ADS_IN plays out (the button is held), so play the sound
		// only on the actual state change. 2D like every local-player sound.
		if (ws != WeaponState::ADS_IN) Audio_PlayOneShot(SoundId::AdsIn);
		m_StateMachine->SetWeaponState(WeaponState::ADS_IN);
	}

	if (!isPressingRight && 
		(m_StateMachine->GetWeaponState() == WeaponState::ADS || 
		 m_StateMachine->GetWeaponState() == WeaponState::ADS_IN ||
		 m_StateMachine->GetWeaponState() == WeaponState::ADS_FIRING))
	{
		// Transition fire keeps firing if left is held. No edge guard needed: the
		// transition leaves all three states, so this can't re-enter from ADS_OUT.
		Audio_PlayOneShot(SoundId::AdsOut);
		m_StateMachine->SetWeaponState(WeaponState::ADS_OUT);
	}

	// Fire during ADS_IN / ADS_OUT on the additive layer.
	{
		WeaponState curWs = m_StateMachine->GetWeaponState();
		bool inTransition = (curWs == WeaponState::ADS_IN || curWs == WeaponState::ADS_OUT);

		if (inTransition && isPressingLeft)
		{
			if (!m_TransitionFiring) {
				m_TransitionFiring = true;
				m_FireTimer = 0.0;
				if (m_Ammo > 0) { ConsumeRound(); }
			} else {
				m_FireTimer += frameDt;
				const double fireInterval = 60.0 / m_WeaponRPM;
				if (m_FireTimer >= fireInterval) {
					m_FireTimer -= fireInterval;
					if (m_Ammo > 0) { ConsumeRound(); }
				}
			}
		}
		else
		{
			m_TransitionFiring = false;
		}
	}

	// ADS fire: click to start, hold for full-auto.
	if (isPressingLeft && m_StateMachine->GetWeaponState() == WeaponState::ADS)
	{
		if (m_Ammo > 0) {
			m_StateMachine->SetWeaponState(WeaponState::ADS_FIRING);
			m_FireTimer = 0.0;
			ConsumeRound();   // may immediately override *_FIRING with the empty reload
		} else if (m_AmmoReserve > 0) {
			// Only reachable if the mag was zeroed outside a shot (e.g. an ammo
			// sync); ConsumeRound auto-reloads on the last round.
			m_StateMachine->SetWeaponState(WeaponState::RELOADING_OUT_OF_AMMO);
		} else if (MSLogger_IsTrigger(MBT_LEFT)) {
			// Completely dry. This branch changes no state, so gate on the press
			// edge or a held trigger would click every frame.
			Audio_PlayOneShot(SoundId::WeaponFireEmpty);
		}
	}

	if (!isPressingLeft && m_StateMachine->GetWeaponState() == WeaponState::ADS_FIRING)
	{
		m_StateMachine->SetWeaponState(WeaponState::ADS);
	}

	if (m_StateMachine->GetWeaponState() == WeaponState::ADS_FIRING)
	{
		if (isPressingLeft) {
			m_FireTimer += frameDt;
			const double fireInterval = 60.0 / m_WeaponRPM;
			if (m_FireTimer >= fireInterval) {
				m_FireTimer -= fireInterval;
				m_Animator->SetSameAniOverlapAllow(true);
				if (m_Ammo > 0) { ConsumeRound(); }
				else if (m_AmmoReserve > 0) {
					// Only reachable if the mag was zeroed outside a shot (e.g. an
					// ammo sync); ConsumeRound auto-reloads on the last round.
					m_StateMachine->SetWeaponState(WeaponState::RELOADING_OUT_OF_AMMO);
				}
			}
		}
	}

	// Hip fire: click to start, hold for full-auto.
	if (isPressingLeft && m_StateMachine->GetWeaponState() == WeaponState::HIP)
	{
		if (m_Ammo > 0) {
			m_StateMachine->SetWeaponState(WeaponState::HIP_FIRING);
			m_FireTimer = 0.0;
			ConsumeRound();   // may immediately override *_FIRING with the empty reload
		} else if (m_AmmoReserve > 0) {
			// Only reachable if the mag was zeroed outside a shot (e.g. an ammo
			// sync); ConsumeRound auto-reloads on the last round.
			m_StateMachine->SetWeaponState(WeaponState::RELOADING_OUT_OF_AMMO);
		} else if (MSLogger_IsTrigger(MBT_LEFT)) {
			// Completely dry. This branch changes no state, so gate on the press
			// edge or a held trigger would click every frame.
			Audio_PlayOneShot(SoundId::WeaponFireEmpty);
		}
	}

	if (m_StateMachine->GetWeaponState() == WeaponState::HIP_FIRING)
	{
		if (isPressingLeft) {
			m_FireTimer += frameDt;
			const double fireInterval = 60.0 / m_WeaponRPM;
			if (m_FireTimer >= fireInterval) {
				m_FireTimer -= fireInterval;
				m_Animator->SetSameAniOverlapAllow(true);
				if (m_Ammo > 0) { ConsumeRound(); }
				else if (m_AmmoReserve > 0) {
					// Only reachable if the mag was zeroed outside a shot (e.g. an
					// ammo sync); ConsumeRound auto-reloads on the last round.
					m_StateMachine->SetWeaponState(WeaponState::RELOADING_OUT_OF_AMMO);
				}
			}
		}
	}

	if (KeyLogger_IsTrigger(KK_R))
	{
		WeaponState rws = m_StateMachine->GetWeaponState();
		bool alreadyReloading = (rws == WeaponState::RELOADING ||
		                         rws == WeaponState::RELOADING_OUT_OF_AMMO);
		if (!alreadyReloading && m_Ammo < WeaponConfig::MAG_SIZE && m_AmmoReserve > 0)
		{
			WeaponState nextReload = (m_Ammo == 0)
				? WeaponState::RELOADING_OUT_OF_AMMO
				: WeaponState::RELOADING;
			Audio_PlayOneShot(m_Ammo == 0 ? SoundId::WeaponReloadEmpty
			                              : SoundId::WeaponReload);
			m_StateMachine->SetWeaponState(nextReload);
		}
	}

	// Fire, sprint or jump presses (not holds) interrupt a reload.
	{
		WeaponState curWs = m_StateMachine->GetWeaponState();
		bool reloading = (curWs == WeaponState::RELOADING ||
		                    curWs == WeaponState::RELOADING_OUT_OF_AMMO);
		if (reloading) {
			bool fireTrig   = MSLogger_IsTrigger(MBT_LEFT);
			bool sprintTrig = KeyLogger_IsTrigger(KK_LEFTSHIFT);
			bool jumpTrig   = KeyLogger_IsTrigger(KK_SPACE);
			if (fireTrig || sprintTrig || jumpTrig) {
				m_StateMachine->SetWeaponState(WeaponState::HIP);
				// Doesn't set m_ReloadJustCompleted, so there is no refill.
			}
		}
	}

	if (KeyLogger_IsTrigger(KK_E))
	{
		m_StateMachine->SetWeaponState(WeaponState::INSPECTING);
	}

	// INSPECTING exits on any movement or action input
	if (m_StateMachine->GetWeaponState() == WeaponState::INSPECTING)
	{
		bool anyInput = isPressingLeft || isPressingRight ||
		                KeyLogger_IsPressed(KK_W) || KeyLogger_IsPressed(KK_A) ||
		                KeyLogger_IsPressed(KK_S) || KeyLogger_IsPressed(KK_D) ||
		                KeyLogger_IsTrigger(KK_R);
		if (anyInput)
			m_StateMachine->SetWeaponState(WeaponState::HIP);
	}

	if (m_Model && m_Animator)
	{
		m_StateMachine->Update(elapsed_time, m_Animator);

		// Refill from reserve only on a natural timeout.
		if (m_StateMachine->ConsumeReloadCompleted())
		{
			int needed = WeaponConfig::MAG_SIZE - m_Ammo;
			int refill = (m_AmmoReserve >= needed) ? needed : m_AmmoReserve;
			m_Ammo += refill;
			m_AmmoReserve -= refill;
		}

		// Fire animation on the additive layer during an ADS transition.
		if (m_TransitionFiring)
		{
			m_Animator->PlayAdditive(4, false, 1.0f);
		}
	}

}

void PlayerFps::Draw()
{
	if (!m_Model) return;

	// Arms are attached to the camera: basis at camera position + m_CamRelativePos.
	
	XMFLOAT3 camPos = PlayerCamFps_GetPosition(); // Should be Camera position
	XMFLOAT3 camFront3 = PlayerCamFps_GetFront();
	
	XMVECTOR cPos = XMLoadFloat3(&camPos);
	XMVECTOR cFront = XMVector3Normalize(XMLoadFloat3(&camFront3));
	XMVECTOR cUp = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	
	XMVECTOR cRight = XMVector3Normalize(XMVector3Cross(cUp, cFront));
	cUp = XMVector3Cross(cFront, cRight);

	XMVECTOR modelPos = cPos 
		+ cRight * m_CamRelativePos.x 
		+ cUp * m_CamRelativePos.y 
		+ cFront * m_CamRelativePos.z;

	XMMATRIX world = XMMatrixIdentity();
	world = XMMatrixRotationX(XMConvertToRadians(-90.0f)) * world; // Rotate -90 degrees around X to align model's up with world's up

	world.r[0] = cRight;
	world.r[1] = cUp;
	world.r[2] = cFront;
	world.r[3] = XMVectorSet(0,0,0,1); 

	world.r[3] = XMVectorSetW(modelPos, 1.0f);

	world = XMMatrixRotationY(XMConvertToRadians(180.0f))  * world; // Rotate 180 degrees around Y to face camera
	world = XMMatrixTranslation(0.0f, -1.085f, 0.0f) * world; // Adjust vertical position if needed

	ModelAni_Draw(m_Model, world, m_Animator, true);

	// The sight is rigid-bound to the "weapon" bone, so that bone's skinning matrix
	// places the bind-pose reticle quad on it. RotationX(90) mirrors ModelAni_Draw's isBlender path.
	if (m_ReticleModel && m_Animator && m_Model->BoneMapping.count("weapon"))
	{
		const int boneIdx = m_Model->BoneMapping.at("weapon");
		const std::vector<XMFLOAT4X4>& boneMatrices = m_Animator->GetFinalBoneMatrices();
		if (boneIdx >= 0 && (size_t)boneIdx < boneMatrices.size())
		{
			XMMATRIX bone = XMLoadFloat4x4(&boneMatrices[boneIdx]);
			XMMATRIX worldAni = XMMatrixRotationX(XMConvertToRadians(90.0f)) * world;
			Reticle_Draw(m_ReticleModel, m_ReticleCenter, bone * worldAni);
		}
	}
}

const DirectX::XMFLOAT3& PlayerFps::GetPosition() const
{
	return m_Position;
}

const DirectX::XMFLOAT3& PlayerFps::GetFront() const
{
	return m_ModelFront;
}

// Lerp between the last two physics ticks plus the decaying correction offset.
DirectX::XMFLOAT3 PlayerFps::GetRenderPosition() const
{
	float a = m_PhysicsAlpha;
	return {
		m_PrevPhysicsPosition.x + (m_Position.x - m_PrevPhysicsPosition.x) * a + m_RenderOffset.x,
		m_PrevPhysicsPosition.y + (m_Position.y - m_PrevPhysicsPosition.y) * a + m_RenderOffset.y,
		m_PrevPhysicsPosition.z + (m_Position.z - m_PrevPhysicsPosition.z) * a + m_RenderOffset.z
	};
}

// Reconcile with a server snapshot: re-simulate from the acked input on a
// moderate error, teleport on a large one, otherwise leave prediction alone.
void PlayerFps::ApplyServerCorrection(const NetPlayerState& serverState)
{
	if (serverState.tickId <= m_LastServerTick && m_LastServerTick != 0)
		return;

	// ---- Recoil reconciliation -------------------------------
	// Soft-correct small punch drift toward the server's integrated value;
	// hard-snap on gross divergence (packet loss / prediction blowup).
	// fireCounter regression (server behind us) resets the pool — those
	// shots never happened server-side.
	{
		// Snapshot the pool offsets BEFORE any correction so the visual punch
		// accumulator can be synced by delta at the end.
		float preDp = 0.0f, preDy = 0.0f;
		RecoilMath::RecoilTotalOffsets(m_Recoil, preDp, preDy);

		const uint16_t serverFire = serverState.fireCounter;
		const uint16_t myFire = static_cast<uint16_t>(m_FireCounter & 0xFFFFu);
		if (serverFire != myFire &&
		    static_cast<uint16_t>(serverFire - myFire) > 0x8000u)
		{
			// Server is behind us (wrap-aware comparison).
			m_FireCounter = serverFire;
			m_Recoil = RecoilMath::RecoilState{};
		}
		constexpr float HARD_SNAP_RAD = 0.0524f;   // ~3°
		const float errP = serverState.punchPitch - m_Recoil.punchPitch;
		const float errY = serverState.punchYaw   - m_Recoil.punchYaw;
		if (fabsf(errP) > HARD_SNAP_RAD || fabsf(errY) > HARD_SNAP_RAD)
		{
			m_Recoil.punchPitch = serverState.punchPitch;
			m_Recoil.punchYaw   = serverState.punchYaw;
		}
		else
		{
			m_Recoil.punchPitch += errP * 0.3f;
			m_Recoil.punchYaw   += errY * 0.3f;
		}
		m_Recoil.shotKickPitch = serverState.shotKickPitch;  // authoritative acc.

		// Sync the visual punch accumulator with the reconciled pool: hard reset
		// must be visible to the camera immediately, or a stale punch lingers
		// until the next shot.
		float postDp = 0.0f, postDy = 0.0f;
		RecoilMath::RecoilTotalOffsets(m_Recoil, postDp, postDy);
		PlayerCamFps_AddPunch(postDp - preDp, postDy - preDy);
	}

	// For the MODE_CHANGE log at the end.
	const char* prevMode = m_CorrectionMode ? m_CorrectionMode : "NONE";

	// While stuck in SOFT, log every N server ticks to see whether the error and
	// render offset converge or run away.
	if (DebugLog_IsEnabled() && DebugLog_LogSoftModeState() &&
		m_CorrectionMode && strcmp(m_CorrectionMode, "SOFT") == 0)
	{
		const int interval = DebugLog_GetSoftStateIntervalTicks();
		if (interval > 0 && (serverState.tickId % static_cast<uint32_t>(interval)) == 0)
		{
			float pdx = m_Position.x - serverState.position.x;
			float pdy = m_Position.y - serverState.position.y;
			float pdz = m_Position.z - serverState.position.z;
			float perr = sqrtf(pdx * pdx + pdy * pdy + pdz * pdz);
			DebugLog_Printf("CORR",
				"SOFT_PERSIST cTick=%u sTick=%u err=%.3fm renderOffset=(%.2f,%.2f,%.2f) "
				"clientIsJump=%d serverGrounded=%d",
				m_CurrentClientTick, serverState.tickId, perr,
				m_RenderOffset.x, m_RenderOffset.y, m_RenderOffset.z,
				(int)m_IsJump,
				(int)((serverState.stateFlags & NetStateFlags::IS_GROUNDED) != 0));
		}
	}

	// Initialize client tick from first server snapshot
	if (m_CurrentClientTick == 0)
	{
		m_CurrentClientTick = serverState.tickId;
		// History built before the first snapshot is in the pre-sync tick
		// domain, so server acks can never match it.
		ClearInputHistory();
	}
	else
	{
		// Resync if frame-rate variance or packet loss let the tick drift too far.
		int tickDrift = static_cast<int>(m_CurrentClientTick) - static_cast<int>(serverState.tickId);

		// Normally the client leads by about RTT/2, a few ticks.
		if (tickDrift > 10 || tickDrift < -5)
		{
			DebugLog_Printf("CORR",
				"TICK_DRIFT_RESET drift=%d cTick=%u sTick=%u (clearing history)",
				tickDrift, m_CurrentClientTick, serverState.tickId);
			m_CurrentClientTick = serverState.tickId;
			ClearInputHistory();  // History is no longer valid
		}
	}

	m_LastServerTick = serverState.tickId;

	// Correction thresholds with hysteresis to prevent rapid switching
	// RESIM: Re-simulate when error exceeds threshold
	// HARD: Teleport for true divergence (collision bug, respawn, teleport)
	// Use lower threshold if already correcting to avoid flickering between OK/RESIM
	const bool wasCorrect = (m_CorrectionMode == nullptr || strcmp(m_CorrectionMode, "OK") == 0);
	const float RESIM_THRESHOLD = wasCorrect ? 0.25f : 0.1f;  // Higher to enter, lower to stay
	constexpr float HARD_SNAP_THRESHOLD = 4.0f;                // Full teleport

	float dx = m_Position.x - serverState.position.x;
	float dy = m_Position.y - serverState.position.y;
	float dz = m_Position.z - serverState.position.z;
	float error = sqrtf(dx * dx + dy * dy + dz * dz);

	m_CorrectionError = error;

	if (error > HARD_SNAP_THRESHOLD)
	{
		// True divergence (bug / respawn): teleport immediately.
		m_CorrectionMode = "SNAP";
		m_Position = serverState.position;
		m_PrevPhysicsPosition = serverState.position;
		m_Velocity = serverState.velocity;
		m_RenderOffset = { 0.0f, 0.0f, 0.0f };
		m_IsJump = !(serverState.stateFlags & NetStateFlags::IS_GROUNDED);

		ClearInputHistory();
	}
	else if (error > RESIM_THRESHOLD)
	{
		// lastProcessedInputTick is in our cmd.tickId domain (serverState.tickId is
		// the server's own counter), so it is the only key that can match.
		const uint32_t ackTick = serverState.lastProcessedInputTick;
		InputHistoryEntry* serverEntry = (ackTick != 0) ? FindHistoryEntry(ackTick) : nullptr;

		if (!serverEntry)
		{
			// Captured before the fallback so the log shows the buffer as it was
			// when the lookup failed.
			uint32_t oldestTick = 0, newestTick = 0;
			if (m_InputHistoryCount > 0)
			{
				oldestTick = newestTick = m_InputHistory[0].cmd.tickId;
				for (int i = 1; i < m_InputHistoryCount; ++i)
				{
					uint32_t t = m_InputHistory[i].cmd.tickId;
					if (t < oldestTick) oldestTick = t;
					if (t > newestTick) newestTick = t;
				}
			}
			DebugLog_Printf("CORR",
				"SOFT_FALLBACK cTick=%u sTick=%u err=%.3fm dx=%.2f dy=%.2f dz=%.2f "
				"histCount=%d histRange=[%u..%u] requestedTick=%u "
				"renderOffsetBefore=(%.2f,%.2f,%.2f) clientIsJump=%d serverGrounded=%d",
				m_CurrentClientTick, serverState.tickId, error, dx, dy, dz,
				m_InputHistoryCount, oldestTick, newestTick, ackTick,
				m_RenderOffset.x, m_RenderOffset.y, m_RenderOffset.z,
				(int)m_IsJump,
				(int)((serverState.stateFlags & NetStateFlags::IS_GROUNDED) != 0));

			// History miss (cmd too old, dropped, or the first snapshot): align to
			// the server and smooth via the render offset, like RESIM below but
			// with nothing to replay from.
			DirectX::XMFLOAT3 originalPredictedPos = m_Position;
			m_Position    = serverState.position;
			m_Velocity    = serverState.velocity;
			m_IsJump      = !(serverState.stateFlags & NetStateFlags::IS_GROUNDED);
			// Assigned, not added, so the offset can't grow across consecutive misses.
			m_RenderOffset.x = originalPredictedPos.x - m_Position.x;
			m_RenderOffset.y = originalPredictedPos.y - m_Position.y;
			m_RenderOffset.z = originalPredictedPos.z - m_Position.z;
			m_CorrectionMode = "SOFT";  // keep the literal: debug_log filters key off it
		}
		else
		{
			DirectX::XMFLOAT3 originalPredictedPos = m_Position;

			serverEntry->position = serverState.position;
			serverEntry->velocity = serverState.velocity;
			serverEntry->stateFlags = serverState.stateFlags;

			m_Position = serverState.position;
			m_Velocity = serverState.velocity;
			m_IsJump = !(serverState.stateFlags & NetStateFlags::IS_GROUNDED);

			ResimulateFromTick(ackTick);

			// Report the post-resim error at the ack tick; near zero if physics is deterministic.
			InputHistoryEntry* verifyEntry = FindHistoryEntry(ackTick);
			if (verifyEntry)
			{
				float vdx = verifyEntry->position.x - serverState.position.x;
				float vdy = verifyEntry->position.y - serverState.position.y;
				float vdz = verifyEntry->position.z - serverState.position.z;
				float verifyError = sqrtf(vdx * vdx + vdy * vdy + vdz * vdz);

				m_CorrectionError = verifyError;
			}

			// Start the rendered position at the old prediction; the offset then decays.
			m_RenderOffset.x = originalPredictedPos.x - m_Position.x;
			m_RenderOffset.y = originalPredictedPos.y - m_Position.y;
			m_RenderOffset.z = originalPredictedPos.z - m_Position.z;

			m_CorrectionMode = "RESIM";
		}
	}
	else
	{
		// ===== NO CORRECTION =====
		// Prediction is accurate (<0.1m error)
		m_CorrectionMode = "OK";
	}

	// Diagnostics: mode transitions, threshold-based correction rows and
	// client/server grounded-state mismatch.
	if (DebugLog_IsEnabled())
	{
		const char* nowMode = m_CorrectionMode ? m_CorrectionMode : "NONE";
		bool serverGrounded = (serverState.stateFlags & NetStateFlags::IS_GROUNDED) != 0;
		bool clientAirborne = m_IsJump;

		if (strcmp(prevMode, nowMode) != 0)
		{
			DebugLog_Printf("CORR",
				"MODE_CHANGE %s->%s cTick=%u sTick=%u err=%.3fm",
				prevMode, nowMode, m_CurrentClientTick, serverState.tickId, error);
		}

		if (DebugLog_LogEveryCorrection() || error > DebugLog_GetErrorThreshold())
		{
			DebugLog_Printf("CORR",
				"%s cTick=%u sTick=%u err=%.3fm dx=%.2f dy=%.2f dz=%.2f "
				"renderOffset=(%.2f,%.2f,%.2f) clientIsJump=%d serverGrounded=%d",
				nowMode, m_CurrentClientTick, serverState.tickId, error, dx, dy, dz,
				m_RenderOffset.x, m_RenderOffset.y, m_RenderOffset.z,
				(int)clientAirborne, (int)serverGrounded);
		}

		// Grounded-state mismatch is the main suspect when jumps fail or lag: the
		// client predicts a jump only when !m_IsJump, the server accepts JUMP only
		// when IS_GROUNDED.
		if (clientAirborne == serverGrounded)
		{
			DebugLog_Printf("CORR",
				"STATE_MISMATCH client_isJump=%d server_grounded=%d mode=%s err=%.3fm sTick=%u",
				(int)clientAirborne, (int)serverGrounded, nowMode, error, serverState.tickId);
		}
	}

	// Health and death
	m_Health = serverState.health;
	bool isDead = (serverState.stateFlags & NetStateFlags::IS_DEAD) != 0;

	if (isDead && !m_WasDead)
	{
		// Just died: fade to red.
		Fade_Start(0.5, true, { 0.5f, 0.0f, 0.0f });
		m_IsDead = true;

		ClearInputHistory();
	}
	else if (!isDead && m_WasDead)
	{
		// Just respawned: short fade-in from black, with input locked for the same
		// time so control returns when it ends. The lock is client-side presentation
		// only (neutral input); the server already treats the player as alive. A
		// respawn-protection window that must hold for everyone belongs on the server.
		constexpr double RESPAWN_FADE_TIME = 0.25;
		Fade_Start(RESPAWN_FADE_TIME, false, { 0.0f, 0.0f, 0.0f });
		m_RespawnLockTimer = RESPAWN_FADE_TIME;
		m_IsDead = false;
		m_JumpPending = false;
		m_Position = serverState.position;
		m_PrevPhysicsPosition = serverState.position;
		m_Velocity = serverState.velocity;
		m_RenderOffset = { 0.0f, 0.0f, 0.0f };
		m_IsJump = !(serverState.stateFlags & NetStateFlags::IS_GROUNDED);

		// Face toward world center (0, 0, 0)
		float toCenterX = 0.0f - serverState.position.x;
		float toCenterZ = 0.0f - serverState.position.z;
		float yaw = atan2f(toCenterX, toCenterZ);
		PlayerCamFps_SetYaw(yaw);
		PlayerCamFps_SetPitch(0.0f);

		// Play the draw on respawn, as at match start. Set here on the rising edge,
		// not in the per-frame lock block, or it would restart every frame. No sound:
		// there is no correct asset for the respawn cue.
		m_StateMachine->SetWeaponState(WeaponState::TAKING_OUT);

		ClearInputHistory();
		m_CurrentClientTick = serverState.tickId;
	}
	bool wasDeadBefore = m_WasDead;
	m_WasDead = isDead;

	// Sync authoritative ammo only on respawn or a large divergence, so RTT doesn't
	// make the HUD flicker during continuous fire. Skipped while either side reloads:
	// the server's ammo is transient then, and prediction owns reload completion.
	bool serverReloading = (serverState.stateFlags & NetStateFlags::IS_RELOADING) != 0;
	WeaponState clientWs = m_StateMachine ? m_StateMachine->GetWeaponState() : WeaponState::HIP;
	bool clientReloading = (clientWs == WeaponState::RELOADING || clientWs == WeaponState::RELOADING_OUT_OF_AMMO);
	static constexpr int AMMO_SYNC_THRESHOLD = 2;
	int ammoDiff = abs(static_cast<int>(serverState.ammo) - m_Ammo);
	int reserveDiff = abs(static_cast<int>(serverState.ammoReserve) - m_AmmoReserve);
	if (!serverReloading && !clientReloading &&
	    ((!isDead && wasDeadBefore) || ammoDiff > AMMO_SYNC_THRESHOLD || reserveDiff > AMMO_SYNC_THRESHOLD))
	{
		m_Ammo = serverState.ammo;
		m_AmmoReserve = serverState.ammoReserve;
	}

	// ---- Damage vignette pulse --------------------------------
	// hitByPlayerId rising edge (0xFF -> attacker id) fires the HUD flash.
	// Push is fire-and-forget; the DOM owns the decay. Falling edge just
	// clears the latch — no animation.
	{
		const bool hit = (serverState.hitByPlayerId != 0xFF);
		if (hit && !m_WasHit)
			UI::PushDamageFlash();
		m_WasHit = hit;
	}
}

// Hitmarker latch. The snapshot repeats this player's latest resolved shot,
// tagged with its fireCounter low byte, until the next shot replaces it. Only
// the first snapshot with a new seq fires the marker, so the fade isn't
// restarted every snapshot. A miss advances the latch too, so an older hit
// can't re-fire after it.
void PlayerFps::ApplyLastShot(const Snapshot& snap)
{
	const bool hit = (snap.lastShotResult != LastShotResult::MISS);
	if (hit && (!m_HasLatchedShot || snap.lastShotSeqMod != m_LastLatchedShotSeq))
	{
		// New hit (or the first ever): fire the marker.
		m_LastLatchedShotSeq = snap.lastShotSeqMod;
		m_HasLatchedShot     = true;
		m_HitmarkerKill      = (snap.lastShotResult == LastShotResult::HIT_KILL);
		m_HitmarkerAlpha     = 1.0f;
	}
	else if (!hit)
	{
		m_LastLatchedShotSeq = snap.lastShotSeqMod;
		m_HasLatchedShot     = true;
	}
}

AABB PlayerFps::GetAABB() const
{
	return {
		{m_Position.x - 1.0f, m_Position.y, m_Position.z - 1.0f },
		{m_Position.x + 1.0f, m_Position.y + m_Height, m_Position.z + 1.0f}
	};
}

Capsule PlayerFps::GetCapsule() const
{
	return {
		{ m_Position.x, m_Position.y + m_CapsuleRadius, m_Position.z },
		{ m_Position.x, m_Position.y + m_Height - m_CapsuleRadius, m_Position.z },
		m_CapsuleRadius
	};
}

DirectX::XMFLOAT3 PlayerFps::GetEyePosition() const
{
	// Use interpolated position for smooth camera
	float a = m_PhysicsAlpha;
	DirectX::XMFLOAT3 eyePos;
	eyePos.x = m_PrevPhysicsPosition.x + (m_Position.x - m_PrevPhysicsPosition.x) * a;
	eyePos.y = m_PrevPhysicsPosition.y + (m_Position.y - m_PrevPhysicsPosition.y) * a + 1.5f;
	eyePos.z = m_PrevPhysicsPosition.z + (m_Position.z - m_PrevPhysicsPosition.z) * a;
	return eyePos;
}

float PlayerFps::GetSpreadRadians() const
{
	const bool ads = IsADS();
	return RecoilMath::RecoilSpreadRadians(m_TeamId, ads, m_Recoil.bloomDeg, 0.0f);
}

bool PlayerFps::IsADS() const
{
	const WeaponState ws = m_StateMachine->GetWeaponState();
	return ws == WeaponState::ADS || ws == WeaponState::ADS_FIRING ||
	       ws == WeaponState::ADS_IN || ws == WeaponState::ADS_OUT;
}

std::string PlayerFps::GetPlayerState() const
{
	return PlayerStateToString(m_StateMachine->GetPlayerState());
}

std::string PlayerFps::GetWeaponState() const
{
	return WeaponStateToString(m_StateMachine->GetWeaponState());
}

std::string PlayerFps::GetCurrentAniName() const
{
	if (m_Model && m_Animator)
	{
		int aniIndex = m_Animator->GetCurrentAnimationIndex();
		if (aniIndex >= 0 && aniIndex < static_cast<int>(m_Model->Animations.size()))
		{
			return m_Model->Animations[aniIndex].name;
		}
	}
	return "No Animation";
}

float PlayerFps::GetCurrentAniDuration() const
{
	if (m_Model && m_Animator)
	{
		int aniIndex = m_Animator->GetCurrentAnimationIndex();
		if (aniIndex >= 0 && aniIndex < static_cast<int>(m_Model->Animations.size()))
		{
			return static_cast<float>(m_Model->Animations[aniIndex].duration);
		}
	}
	return 0.0f;
}

float PlayerFps::GetCurrentAniProgress() const
{
	if (m_Animator)
	{
		return m_Animator->GetCurrAniProgress();
	}
	return 0.0f;
}

// Input history and re-simulation for prediction reconciliation.

void PlayerFps::RecordInputHistory(const InputCmd& cmd, float worldInputX, float worldInputZ)
{
	InputHistoryEntry& entry = m_InputHistory[m_InputHistoryHead];
	entry.cmd = cmd;
	entry.worldInputX = worldInputX;
	entry.worldInputZ = worldInputZ;
	entry.position = m_Position;
	entry.velocity = m_Velocity;
	entry.stateFlags = GetStateFlags();

	m_InputHistoryHead = (m_InputHistoryHead + 1) % INPUT_HISTORY_SIZE;

	if (m_InputHistoryCount < INPUT_HISTORY_SIZE)
		m_InputHistoryCount++;
}

InputHistoryEntry* PlayerFps::FindHistoryEntry(uint32_t tickId)
{
	// Linear search; the buffer is tiny.
	for (int i = 0; i < m_InputHistoryCount; i++)
	{
		int index = (m_InputHistoryHead - 1 - i + INPUT_HISTORY_SIZE) % INPUT_HISTORY_SIZE;
		if (m_InputHistory[index].cmd.tickId == tickId)
		{
			return &m_InputHistory[index];
		}
	}
	return nullptr;
}

void PlayerFps::ClearInputHistory()
{
	m_InputHistoryHead = 0;
	m_InputHistoryCount = 0;
}

uint32_t PlayerFps::GetStateFlags() const
{
	uint32_t flags = 0;
	if (m_IsJump)
		flags |= NetStateFlags::IS_JUMPING;
	if (!m_IsJump)
		flags |= NetStateFlags::IS_GROUNDED;
	return flags;
}

void PlayerFps::ResimulateFromTick(uint32_t serverTick)
{
	// Replay serverTick+1 .. m_CurrentClientTick from history.
	const float dt = static_cast<float>(TICK_DURATION);

	m_InResimulation = true;
	for (uint32_t tick = serverTick + 1; tick <= m_CurrentClientTick; tick++)
	{
		InputHistoryEntry* entry = FindHistoryEntry(tick);
		if (!entry)
		{
			// Shouldn't happen if the buffer is big enough.
			break;
		}

		ApplyPhysicsTick(entry->worldInputX, entry->worldInputZ, entry->cmd.buttons, dt);

		entry->position = m_Position;
		entry->velocity = m_Velocity;
		entry->stateFlags = GetStateFlags();
	}
	m_InResimulation = false;
}

void PlayerFps::ApplyPhysicsTick(float worldInputX, float worldInputZ, uint32_t buttons, float dt)
{
	// ========================================================================
	// Movement parameters (match server)
	// ========================================================================
	constexpr float MAX_WALK_SPEED = 5.0f;
	constexpr float MAX_RUN_SPEED  = 8.0f;
	constexpr float GROUND_ACCEL   = 50.0f;
	constexpr float AIR_ACCEL      = 2.0f;
	constexpr float GRAVITY        = 20.0f;
	constexpr float JUMP_VELOCITY  = 8.0f;

	// Already in world space.
	float inputX = worldInputX;
	float inputZ = worldInputZ;
	float inputMag = sqrtf(inputX * inputX + inputZ * inputZ);
	bool tryRunning = (buttons & InputButtons::SPRINT) != 0;
	bool jumpPressed = (buttons & InputButtons::JUMP) != 0;

	float maxSpeed = tryRunning ? MAX_RUN_SPEED : MAX_WALK_SPEED;
	float targetVelX = inputX * maxSpeed;
	float targetVelZ = inputZ * maxSpeed;

	if (!m_IsJump)  // Grounded
	{
		float accelStep = GROUND_ACCEL * dt;

		float diffX = targetVelX - m_Velocity.x;
		if (fabsf(diffX) <= accelStep)
			m_Velocity.x = targetVelX;
		else
			m_Velocity.x += (diffX > 0 ? accelStep : -accelStep);

		float diffZ = targetVelZ - m_Velocity.z;
		if (fabsf(diffZ) <= accelStep)
			m_Velocity.z = targetVelZ;
		else
			m_Velocity.z += (diffZ > 0 ? accelStep : -accelStep);

		// Jump (consume pending input)
		if (jumpPressed && m_JumpPending)
		{
			if (!m_InResimulation && DebugLog_IsEnabled() && DebugLog_LogJumpEvents())
			{
				DebugLog_Printf("PHYS", "LOCAL_PREDICT_JUMP cTick=%u", m_CurrentClientTick);
			}
			m_Velocity.y = JUMP_VELOCITY;
			m_IsJump = true;
			m_JumpPending = false;
		}
		else if (!m_InResimulation && jumpPressed && DebugLog_IsEnabled() && DebugLog_LogJumpEvents())
		{
			// JUMP is set this tick, but the pending press was already consumed
			// (or never set).
			DebugLog_Printf("PHYS", "JUMP_NOT_PENDING cTick=%u (grounded but JumpPending=false)",
				m_CurrentClientTick);
		}
	}
	else  // Airborne
	{
		// Local prediction rejects a jump while airborne. If this repeats while the
		// server reports IS_GROUNDED (see STATE_MISMATCH), jumps will seem to fail.
		if (!m_InResimulation && jumpPressed && DebugLog_IsEnabled() && DebugLog_LogJumpEvents())
		{
			DebugLog_Printf("PHYS",
				"LOCAL_REJECT_AIRBORNE cTick=%u m_IsJump=1 (client thinks airborne)",
				m_CurrentClientTick);
		}

		float airStep = AIR_ACCEL * dt;

		if (inputMag > 0.01f)
		{
			m_Velocity.x += inputX * airStep;
			m_Velocity.z += inputZ * airStep;

			float horizSpeed = sqrtf(m_Velocity.x * m_Velocity.x + m_Velocity.z * m_Velocity.z);
			if (horizSpeed > maxSpeed * 1.2f)
			{
				float scale = (maxSpeed * 1.2f) / horizSpeed;
				m_Velocity.x *= scale;
				m_Velocity.z *= scale;
			}
		}

		m_Velocity.y -= GRAVITY * dt;
	}

	m_Position.x += m_Velocity.x * dt;
	m_Position.z += m_Velocity.z * dt;
	m_Position.y += m_Velocity.y * dt;

	// Capsule vs world AABBs
	if (m_pCollisionWorld)
	{
		auto result = m_pCollisionWorld->ResolveCapsule(
			m_Position, m_Height, m_CapsuleRadius, m_Velocity);
		m_Position = result.position;
		m_Velocity = result.velocity;
		if (result.isGrounded)
			m_IsJump = false;
		else
			m_IsJump = true;
	}
	else
	{
		if (m_Position.y <= 0.0f)
		{
			m_Position.y = 0.0f;
			m_Velocity.y = 0.0f;
			m_IsJump = false;
		}
	}
}


