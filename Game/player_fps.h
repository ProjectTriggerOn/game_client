#pragma once
//=============================================================================
// player_fps.h
//
// The local player: first-person arms, weapon animation and the player's
// predicted state. Movement, firing, ammo, reload and recoil are the shared
// sim's, stepped by net::LocalPrediction at the server's 64 Hz from one
// command per tick; this class turns that prediction into what the player
// sees and hears.
//=============================================================================

#include <DirectXMath.h>
#include <string>

#include "collision.h"
#include "command_builder.h"
#include "local_prediction.h"
#include "model.h"
#include "model_ani.h"
#include "player_state_machine.h"
#include "protocol.h"

class PlayerFps
{
public:
	PlayerFps();
	~PlayerFps();

	void Initialize();
	void Finalize();

	// A new session (join, NEXT MATCH, reconnect): the server may restart its
	// tick numbering, so the prediction forgets everything and waits for the
	// first snapshot to seed the clock.
	void ResetSession();

	// Once per frame, after OnSnapshot: samples and latches this frame's input,
	// predicts every tick that is due, sends one InputPacket per tick, and
	// updates the presentation (render offset, camera punch, animation, sound).
	void Update(double elapsed_time);

	// Once per frame with the newest snapshot accepted that frame: reconcile,
	// clock steering and resync, and the join / death / respawn edges.
	void OnSnapshot(const Snapshot& snap, double rttSeconds);

	// For every accepted snapshot, in order: the hitmarker latch and the
	// damage-flash edge are per server tick, so none may be skipped.
	void ApplyLastShot(const Snapshot& snap);
	void ApplyHitBy(const Snapshot& snap);

	void Draw();

	DirectX::XMFLOAT3 GetPosition() const;        // predicted position (gameplay)
	DirectX::XMFLOAT3 GetRenderPosition() const;  // sub-tick lerp + correction offset
	const DirectX::XMFLOAT3& GetFront() const;

	AABB GetAABB() const;
	Capsule GetCapsule() const;
	DirectX::XMFLOAT3 GetEyePosition() const;

	std::string GetPlayerState() const;
	std::string GetWeaponState() const;
	std::string GetCurrentAniName() const;
	float GetCurrentAniDuration() const;
	float GetCurrentAniProgress() const;

	void SetTeam(uint8_t teamId);
	uint8_t GetTeam() const { return m_TeamId; }

	uint8_t GetHealth() const { return m_Prediction.Current().health; }
	bool IsDead() const { return (m_Prediction.Current().flags & NetStateFlags::IS_DEAD) != 0; }
	// Only the respawn fade locks input; a dead player keeps sending commands
	// (the sim turns the view and nothing else).
	bool IsInputLocked() const { return m_RespawnLockTimer > 0.0; }
	int GetAmmo() const { return m_Prediction.Current().ammo; }
	int GetAmmoReserve() const { return m_Prediction.Current().ammoReserve; }
	bool IsADS() const { return (m_Prediction.Current().flags & NetStateFlags::IS_ADS) != 0; }
	DirectX::XMFLOAT3 GetVelocity() const;
	const RecoilMath::RecoilState& GetRecoilState() const { return m_Prediction.Current().recoil; }
	int GetFireCounter() const { return m_Prediction.Current().fireCounter; }

	float GetHitmarkerAlpha() const { return m_HitmarkerAlpha; }
	bool  GetHitmarkerKill()  const { return m_HitmarkerKill; }

	const net::LocalPrediction& Prediction() const { return m_Prediction; }
	uint32_t GetClientTick() const { return m_Prediction.NewestTick(); }
	uint32_t GetCorrectionCount() const { return m_Corrections; }
	float GetCorrectionError() const { return m_CorrectionError; }

private:
	void ReloadModels();
	void UpdateWeaponAnimation(const net::FrameInput& in, bool fired, double elapsed_time);
	void PushRecoilToCamera();

	net::LocalPrediction m_Prediction;
	net::CommandBuilder  m_Builder;

	// Visual offset from a corrected reconcile: the rendered body keeps its
	// pre-correction position and decays toward the corrected one.
	DirectX::XMFLOAT3 m_RenderOffset;
	uint32_t m_Corrections = 0;
	float m_CorrectionError = 0.0f;

	DirectX::XMFLOAT3 m_ModelFront;
	DirectX::XMFLOAT3 m_CamRelativePos;

	float m_HitmarkerAlpha = 0.0f;   // 1..0 over HITMARKER_LIFE
	bool  m_HitmarkerKill  = false;
	// The latest shot result rides in every snapshot until the next shot
	// resolves, so latch by its seq: one marker per resolved shot.
	bool    m_HasLatchedShot     = false;
	uint8_t m_LastLatchedShotSeq = 0;
	bool m_WasHit = false;

	uint8_t m_TeamId;
	bool m_Joined;              // first snapshot of this session seen
	bool m_WasDead;
	double m_RespawnLockTimer;  // >0 = input neutral during the respawn fade
	// Fire during an ADS transition plays as an additive layer over it.
	bool m_TransitionFiring;

	MODEL_ANI* m_Model;
	Animator* m_Animator;
	MODEL* m_ReticleModel;  // Red-dot quad on the weapon sight, drawn unlit
	DirectX::XMFLOAT3 m_ReticleCenter;  // its centroid; weapon.reticle_scale scales about this

	PlayerStateMachine* m_StateMachine;
};
