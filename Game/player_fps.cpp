#include "player_fps.h"
#include "player_cam_fps.h"
#include "animator.h"
#include "audio.h"
#include "direct3d.h"
#include "fade.h"
#include "game.h"
#include "i_network.h"
#include "impact_fx.h"
#include "input_producer.h"
#include "map.h"
#include "net_client_types.h"
#include "reticle.h"
#include "shader_3d_ani.h"
#include "../UI/ui_manager.h"   // UI::PushDamageFlash

#include <cmath>

using namespace DirectX;

extern INetwork* g_pNetwork;

namespace
{
	// A correction this large is a teleport (respawn, match reset): snap the
	// rendered body instead of sliding it across the map.
	constexpr float RENDER_OFFSET_SNAP = 2.0f;
	// Render offset decay rate (1/s): a correction fades out over ~100 ms.
	constexpr float OFFSET_DECAY_RATE = 20.0f;
	constexpr double RESPAWN_FADE_TIME = 0.25;
	constexpr float HITMARKER_LIFE = 0.14f;

	XMFLOAT3 Lerp(const sim::Vec3& a, const sim::Vec3& b, float t)
	{
		return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
	}
}

PlayerFps::PlayerFps()
	: m_RenderOffset({ 0,0,0 })
	, m_ModelFront({ 0,0,1 })
	, m_CamRelativePos({ 0.0f, 0.0f,0.3f })
	, m_TeamId(PlayerTeam::RED)
	, m_Joined(false)
	, m_WasDead(false)
	, m_RespawnLockTimer(0.0)
	, m_TransitionFiring(false)
	, m_Model(nullptr)
	, m_Animator(nullptr)
	, m_ReticleModel(nullptr)
	, m_ReticleCenter({ 0.0f, 0.0f, 0.0f })
	, m_StateMachine(nullptr)
{
}

PlayerFps::~PlayerFps()
{
	Finalize();
}

void PlayerFps::Initialize()
{
	m_StateMachine = new PlayerStateMachine();
	ReloadModels();
	ResetSession();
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
	delete m_StateMachine;
	m_StateMachine = nullptr;
}

void PlayerFps::ResetSession()
{
	m_Prediction.Reset(m_TeamId);
	m_Builder.Reset();
	m_RenderOffset = { 0.0f, 0.0f, 0.0f };
	m_Corrections = 0;
	m_CorrectionError = 0.0f;
	m_HitmarkerAlpha = 0.0f;
	m_HitmarkerKill = false;
	m_HasLatchedShot = false;
	m_WasHit = false;
	m_Joined = false;
	m_WasDead = false;
	m_RespawnLockTimer = 0.0;
	m_TransitionFiring = false;
	if (m_StateMachine) m_StateMachine->SetWeaponState(WeaponState::TAKING_OUT);
	PlayerCamFps_SetPunch(0.0f, 0.0f);
}

void PlayerFps::ReloadModels()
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

void PlayerFps::SetTeam(uint8_t teamId)
{
	m_Prediction.SetTeam(teamId);
	if (teamId == m_TeamId) return;
	m_TeamId = teamId;
	ReloadModels();
}

//-----------------------------------------------------------------------------
// PushRecoilToCamera - the camera punch is the recoil pool's view offset,
// lerped across the tick like the body. The sim applies the same offsets to
// the shot ray (ComputeShotRay), so what the player sees is where the round
// goes.
//-----------------------------------------------------------------------------
void PlayerFps::PushRecoilToCamera()
{
	float p0 = 0.0f, y0 = 0.0f, p1 = 0.0f, y1 = 0.0f;
	RecoilMath::RecoilTotalOffsets(m_Prediction.Previous().recoil, p0, y0);
	RecoilMath::RecoilTotalOffsets(m_Prediction.Current().recoil, p1, y1);
	const float a = m_Prediction.Alpha();
	PlayerCamFps_SetPunch(p0 + (p1 - p0) * a, y0 + (y1 - y0) * a);
}

void PlayerFps::OnSnapshot(const Snapshot& snap, double rttSeconds)
{
	SetTeam(snap.localTeam);

	const bool dead = (snap.local.flags & NetStateFlags::IS_DEAD) != 0;
	// Join and respawn face the server's spawn yaw. The predicted yaw cannot
	// be used: replay re-applies the commands sent before the respawn, which
	// carry the old camera yaw.
	if (!m_Joined || (m_WasDead && !dead))
	{
		PlayerCamFps_SetYaw(snap.local.yaw);
		PlayerCamFps_SetPitch(0.0f);
		m_StateMachine->SetWeaponState(WeaponState::TAKING_OUT);
		m_RenderOffset = { 0.0f, 0.0f, 0.0f };
	}
	if (m_Joined && m_WasDead && !dead)
	{
		Fade_Start(RESPAWN_FADE_TIME, false, { 0.0f, 0.0f, 0.0f });
		m_RespawnLockTimer = RESPAWN_FADE_TIME;
	}
	if (m_Joined && !m_WasDead && dead)
	{
		Fade_Start(0.5, true, { 0.5f, 0.0f, 0.0f });
	}
	m_Joined = true;
	m_WasDead = dead;

	const sim::Vec3 before = m_Prediction.Current().position;
	net::PredictionOutput out;
	m_Prediction.OnSnapshot(snap, rttSeconds, PlayerCamFps_GetRawYaw(),
	                        PlayerCamFps_GetRawPitch(), Map_GetColliders(), out);
	if (out.reconcile.corrected && !out.reconcile.ignored)
	{
		++m_Corrections;
		m_CorrectionError = out.reconcile.positionError;
		const sim::Vec3 after = m_Prediction.Current().position;
		m_RenderOffset.x += before.x - after.x;
		m_RenderOffset.y += before.y - after.y;
		m_RenderOffset.z += before.z - after.z;
		const float lenSq = m_RenderOffset.x * m_RenderOffset.x +
		                    m_RenderOffset.y * m_RenderOffset.y +
		                    m_RenderOffset.z * m_RenderOffset.z;
		if (lenSq > RENDER_OFFSET_SNAP * RENDER_OFFSET_SNAP)
			m_RenderOffset = { 0.0f, 0.0f, 0.0f };
	}
}

void PlayerFps::Update(double elapsed_time)
{
	const float frameDt = static_cast<float>(elapsed_time);

	if (m_HitmarkerAlpha > 0.0f)
		m_HitmarkerAlpha = std::fmax(0.0f, m_HitmarkerAlpha - frameDt / HITMARKER_LIFE);

	float decayFactor = 1.0f - OFFSET_DECAY_RATE * frameDt;
	if (decayFactor < 0.0f) decayFactor = 0.0f;
	m_RenderOffset.x *= decayFactor;
	m_RenderOffset.y *= decayFactor;
	m_RenderOffset.z *= decayFactor;

	if (m_RespawnLockTimer > 0.0)
		m_RespawnLockTimer -= elapsed_time;

	// Sample before stepping, in the same frame: the input a tick is built
	// from is never a frame old.
	const net::FrameInput in = g_pInputProducer ? g_pInputProducer->Sample() : net::FrameInput{};
	m_Builder.Latch(in);

	uint32_t viewTick = 0;
	float viewFrac = 0.0f;
	Game_GetViewTick(viewTick, viewFrac);

	net::PredictionOutput out;
	m_Prediction.Advance(elapsed_time, m_Builder, viewTick, viewFrac, Map_GetColliders(), out);
	if (g_pNetwork)
	{
		for (const InputPacket& packet : out.packets)
			g_pNetwork->SendInputPacket(packet);
	}

	// One-shot sounds and effects come only from live steps: a replay never
	// re-plays a shot the player already heard.
	bool fired = false;
	for (const net::PredictedStep& step : out.steps)
	{
		if (step.events.fired)
		{
			fired = true;
			Audio_PlayOneShot(SoundId::WeaponFire);
			if (step.hasShot) ImpactFx_OnShot(step.shot);
		}
		if (step.events.reloadStarted)
		{
			Audio_PlayOneShot((m_Prediction.Current().flags & NetStateFlags::IS_RELOAD_EMPTY) != 0
				? SoundId::WeaponReloadEmpty : SoundId::WeaponReload);
		}
		if (step.events.dryFire) Audio_PlayOneShot(SoundId::WeaponFireEmpty);
		if (step.events.jumped)  Audio_PlayOneShot(SoundId::JumpStart);
		if (step.events.landed)  Audio_PlayOneShot(SoundId::JumpLand);
	}

	PushRecoilToCamera();
	m_ModelFront = PlayerCamFps_GetFront();
	UpdateWeaponAnimation(in, fired, elapsed_time);
}

//-----------------------------------------------------------------------------
// UpdateWeaponAnimation - the arms follow the predicted sim state: reload,
// inspect and ADS from its flags, firing from this frame's fired steps. Only
// the one-shot animations (ADS in/out, fire, draw) time out on their own.
//-----------------------------------------------------------------------------
void PlayerFps::UpdateWeaponAnimation(const net::FrameInput& in, bool fired, double elapsed_time)
{
	if (!m_StateMachine) return;

	const float inputMag = std::sqrt(in.moveX * in.moveX + in.moveY * in.moveY);
	if (!in.neutral && inputMag > 0.01f)
	{
		m_StateMachine->SetPlayerState((in.held & InputButtons::SPRINT) != 0
			? PlayerState::RUNNING : PlayerState::WALKING);
	}
	else
	{
		m_StateMachine->SetPlayerState(PlayerState::IDLE);
	}

	const uint32_t flags = m_Prediction.Current().flags;
	const bool reloading  = (flags & NetStateFlags::IS_RELOADING) != 0;
	const bool ads        = (flags & NetStateFlags::IS_ADS) != 0;
	const bool inspecting = (flags & NetStateFlags::IS_INSPECTING) != 0;
	const bool firing     = (flags & NetStateFlags::IS_FIRING) != 0;

	WeaponState ws = m_StateMachine->GetWeaponState();
	const auto set = [&](WeaponState next) {
		if (ws != next) m_StateMachine->SetWeaponState(next);
		ws = next;
	};

	if (reloading)
	{
		set((flags & NetStateFlags::IS_RELOAD_EMPTY) != 0
			? WeaponState::RELOADING_OUT_OF_AMMO : WeaponState::RELOADING);
	}
	else
	{
		// The reload finished or was cancelled by a trigger edge.
		if (ws == WeaponState::RELOADING || ws == WeaponState::RELOADING_OUT_OF_AMMO)
			set(WeaponState::HIP);

		if (inspecting)
		{
			set(WeaponState::INSPECTING);
		}
		else
		{
			if (ws == WeaponState::INSPECTING) set(WeaponState::HIP);

			// The draw after a spawn plays out unless the player acts.
			const bool drawing = ws == WeaponState::TAKING_OUT;
			if (!drawing || ads || fired)
			{
				const bool adsFamily = ws == WeaponState::ADS || ws == WeaponState::ADS_IN ||
				                       ws == WeaponState::ADS_FIRING;
				if (ads)
				{
					if (!adsFamily)
					{
						Audio_PlayOneShot(SoundId::AdsIn);
						set(WeaponState::ADS_IN);
					}
					if (fired && (ws == WeaponState::ADS || ws == WeaponState::ADS_FIRING))
					{
						if (ws == WeaponState::ADS_FIRING && m_Animator)
							m_Animator->SetSameAniOverlapAllow(true);
						set(WeaponState::ADS_FIRING);
					}
					else if (ws == WeaponState::ADS_FIRING && !firing)
					{
						set(WeaponState::ADS);
					}
				}
				else
				{
					if (adsFamily)
					{
						Audio_PlayOneShot(SoundId::AdsOut);
						set(WeaponState::ADS_OUT);
					}
					if (fired && (ws == WeaponState::HIP || ws == WeaponState::HIP_FIRING ||
					              ws == WeaponState::TAKING_OUT))
					{
						if (ws == WeaponState::HIP_FIRING && m_Animator)
							m_Animator->SetSameAniOverlapAllow(true);
						set(WeaponState::HIP_FIRING);
					}
				}
			}
		}
	}

	m_TransitionFiring = firing &&
		(ws == WeaponState::ADS_IN || ws == WeaponState::ADS_OUT);

	if (m_Model && m_Animator)
	{
		m_StateMachine->Update(elapsed_time, m_Animator);
		// The state machine stops additive layers outside ADS; re-assert the
		// fire layer every frame of a transition, as v1 did.
		if (m_TransitionFiring)
			m_Animator->PlayAdditive(4, false, 1.0f);
	}
}

void PlayerFps::Draw()
{
	if (!m_Model) return;

	// Arms are attached to the camera: basis at camera position + m_CamRelativePos.
	
	XMFLOAT3 camPos = PlayerCamFps_GetPosition();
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

DirectX::XMFLOAT3 PlayerFps::GetPosition() const
{
	return ToXM(m_Prediction.Current().position);
}

const DirectX::XMFLOAT3& PlayerFps::GetFront() const
{
	return m_ModelFront;
}

DirectX::XMFLOAT3 PlayerFps::GetVelocity() const
{
	return ToXM(m_Prediction.Current().velocity);
}

//-----------------------------------------------------------------------------
// GetRenderPosition - the body between the last two predicted ticks, plus the
// decaying correction offset.
//-----------------------------------------------------------------------------
DirectX::XMFLOAT3 PlayerFps::GetRenderPosition() const
{
	const XMFLOAT3 p = Lerp(m_Prediction.Previous().position, m_Prediction.Current().position,
	                        m_Prediction.Alpha());
	return { p.x + m_RenderOffset.x, p.y + m_RenderOffset.y, p.z + m_RenderOffset.z };
}

AABB PlayerFps::GetAABB() const
{
	const XMFLOAT3 p = GetPosition();
	return {
		{ p.x - 1.0f, p.y, p.z - 1.0f },
		{ p.x + 1.0f, p.y + PhysicsConfig::PLAYER_HEIGHT, p.z + 1.0f }
	};
}

Capsule PlayerFps::GetCapsule() const
{
	const XMFLOAT3 p = GetPosition();
	const float r = PhysicsConfig::CAPSULE_RADIUS;
	return {
		{ p.x, p.y + r, p.z },
		{ p.x, p.y + PhysicsConfig::PLAYER_HEIGHT - r, p.z },
		r
	};
}

DirectX::XMFLOAT3 PlayerFps::GetEyePosition() const
{
	XMFLOAT3 eye = GetRenderPosition();
	eye.y += PhysicsConfig::EYE_HEIGHT;
	return eye;
}

void PlayerFps::ApplyLastShot(const Snapshot& snap)
{
	const bool hit = (snap.lastShotResult != LastShotResult::MISS);
	if (hit && (!m_HasLatchedShot || snap.lastShotSeqMod != m_LastLatchedShotSeq))
	{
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

void PlayerFps::ApplyHitBy(const Snapshot& snap)
{
	const bool hit = (snap.hitByPlayerId != 0xFF);
	if (hit && !m_WasHit)
		UI::PushDamageFlash();
	m_WasHit = hit;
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
