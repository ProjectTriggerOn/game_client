#pragma once
// The local player, client-side predicted: input moves m_Position at once,
// and server corrections arrive as a decaying render offset (soft) or a snap
// (hard).

#include <DirectXMath.h>
#include "collision.h"
#include "collision_world.h"
#include "model.h"
#include "model_ani.h"
#include "mouse.h"
#include "player_state_machine.h"
#include "net_common.h"
#include "../Network/recoil_math.h"

// One tick of input and the physics state it produced, kept for re-simulation.
struct InputHistoryEntry
{
	InputCmd cmd;                      // As sent to the server
	float worldInputX;                 // World-space input X (for replay)
	float worldInputZ;                 // World-space input Z (for replay)
	DirectX::XMFLOAT3 position;        // Resulting position after physics
	DirectX::XMFLOAT3 velocity;        // Resulting velocity after physics
	uint32_t stateFlags;               // State flags (grounded, jumping, etc.)
};

class PlayerFps
{
public:
	PlayerFps();
	~PlayerFps();

	void Initialize(const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT3& front,
	                CollisionWorld* pCollisionWorld = nullptr);
	void Finalize();
	void Update(double elapsed_time);
	void Draw();

	const DirectX::XMFLOAT3& GetPosition() const;      // Logic position (for gameplay)
	DirectX::XMFLOAT3 GetRenderPosition() const;        // Logic + Offset (for rendering)
	const DirectX::XMFLOAT3& GetFront() const;

	void ApplyServerCorrection(const NetPlayerState& serverState);
	// Hitmarker latch from the snapshot's lastShot* pair. Call right after
	// ApplyServerCorrection.
	void ApplyLastShot(const Snapshot& snap);

	AABB GetAABB() const;
	Capsule GetCapsule() const;

	DirectX::XMFLOAT3 GetEyePosition() const;

	std::string GetPlayerState() const;
	std::string GetWeaponState() const;
	std::string GetCurrentAniName() const;
	float GetCurrentAniDuration() const;
	float GetCurrentAniProgress() const;

	int GetFireCounter() const { return m_FireCounter; }

	void SetTeam(uint8_t teamId);
	uint8_t GetTeam() const { return m_TeamId; }

	uint8_t GetHealth() const { return m_Health; }
	bool IsDead() const { return m_IsDead; }
	// Locked while dead or during the respawn fade. The fade lock is client-side
	// presentation only, not server-enforced.
	bool IsInputLocked() const { return m_IsDead || m_RespawnLockTimer > 0.0; }

	int GetAmmo()        const { return m_Ammo; }
	int GetAmmoReserve() const { return m_AmmoReserve; }

	// InputProducer stamps outgoing cmd.tickId with this so it matches the
	// tickIds in m_InputHistory that RESIM looks up.
	uint32_t GetClientTick() const { return m_CurrentClientTick; }

	// Recoil accessors consumed by the native crosshair.
	bool IsADS() const;
	// For RecoilMath::MoveFactorFromVelocity: the crosshair needs the same
	// movement term the server feeds RecoilSpreadRadians.
	const DirectX::XMFLOAT3& GetVelocity() const { return m_Velocity; }
	// The crosshair reads the pool, not PlayerCamFps_GetPunch: the camera stores
	// punch+shotKick and shotKick must not reach the gap. The gap also depends on
	// the shooter's team (WeaponSpec).
	const RecoilMath::RecoilState& GetRecoilState() const { return m_Recoil; }

	// Hitmarker state for the native 2D pass.
	float GetHitmarkerAlpha() const { return m_HitmarkerAlpha; }
	bool  GetHitmarkerKill()  const { return m_HitmarkerKill; }

	// Debug info
	const char* GetCorrectionMode() const { return m_CorrectionMode; }
	float GetCorrectionError() const { return m_CorrectionError; }

private:
	// Consume one round and, if that emptied the mag, start the out-of-ammo
	// reload immediately, mirroring GameServer::ProcessFiring. Every fire site
	// must go through this.
	void ConsumeRound();

	// Predicted; authoritative state comes from the server.
	DirectX::XMFLOAT3 m_Position;         // Logic/Gameplay position
	DirectX::XMFLOAT3 m_Velocity;
	
	// Decaying offset that smooths server corrections.
	DirectX::XMFLOAT3 m_RenderOffset;
	const char* m_CorrectionMode;
	float m_CorrectionError;
	uint32_t m_LastServerTick;

	static constexpr int INPUT_HISTORY_SIZE = 10;  // 312.5ms @ 32Hz
	InputHistoryEntry m_InputHistory[INPUT_HISTORY_SIZE];
	int m_InputHistoryHead;            // Next write index (circular buffer)
	int m_InputHistoryCount;           // Current number of valid entries
	uint32_t m_CurrentClientTick;      // Client-side tick counter (synced with server)
	bool m_InResimulation;             // suppresses debug logs during ResimulateFromTick
	
	DirectX::XMFLOAT3 m_ModelFront;
	DirectX::XMFLOAT3 m_CamRelativePos;
	float m_Height;
	float m_CapsuleRadius;
	bool m_IsJump;
	bool m_JumpPending;   // buffers jump input across fixed-timestep ticks
	CollisionWorld* m_pCollisionWorld;

	// Fixed-timestep accumulator (must match server tick rate)
	static constexpr double TICK_RATE = 32.0;
	static constexpr double TICK_DURATION = 1.0 / TICK_RATE;
	double m_PhysicsAccumulator;
	DirectX::XMFLOAT3 m_PrevPhysicsPosition;  // For sub-tick interpolation
	float m_PhysicsAlpha;                       // Remainder fraction for render interpolation

	int  m_Ammo;
	int  m_AmmoReserve;

	double m_WeaponRPM;
	double m_FireTimer;
	int m_FireCounter;
	// Hitmarker, latched from the snapshot's lastShot* pair (see ApplyLastShot).
	// Alpha decays at frame rate; the kill variant recolors.
	float m_HitmarkerAlpha = 0.0f;   // 1..0 over HITMARKER_LIFE
	bool  m_HitmarkerKill  = false;
	// seqMod is an 8-bit wire value, so 0xFF is a real sequence and can't serve
	// as a "no latch" sentinel; hence the separate flag.
	bool    m_HasLatchedShot    = false;
	uint8_t m_LastLatchedShotSeq = 0;   // dedup: seqMod of the last latched shot
	// Damage-vignette rising-edge latch on hitByPlayerId.
	bool m_WasHit = false;
	// Recoil prediction: advanced in ConsumeRound, decayed per frame here with the
	// server's formula, reconciled in ApplyServerCorrection. This pool is the only
	// integrator; the camera just stores what PushRecoilToCamera hands it, and
	// punch never touches the camera's yaw/pitch.
	RecoilMath::RecoilState m_Recoil{};
	// Call after every mutation of m_Recoil (fire, per-frame decay, reconcile).
	void PushRecoilToCamera();
	// Frame-accumulated clock (s) for the recoil decay-suspend window: ConsumeRound
	// stamps m_Recoil.lastFireTime with it, and decay resumes FIRE_SUSPEND_DECAY_S
	// later. Frame time on purpose, not the snapshot tick domain.
	double m_NowSec = 0.0;
	bool m_TransitionFiring;
	uint8_t m_TeamId;
	uint8_t m_Health;
	bool m_IsDead;
	bool m_WasDead;
	double m_RespawnLockTimer;  // >0 = locked out of gameplay input during the respawn fade
	MODEL_ANI* m_Model;
	Animator* m_Animator;
	MODEL* m_ReticleModel;  // Red-dot quad on the weapon sight, drawn unlit
	DirectX::XMFLOAT3 m_ReticleCenter;  // its centroid; weapon.reticle_scale scales about this
	PlayerStateMachine* m_StateMachine;

	void RecordInputHistory(const InputCmd& cmd, float worldInputX, float worldInputZ);
	InputHistoryEntry* FindHistoryEntry(uint32_t tickId);
	void ClearInputHistory();
	uint32_t GetStateFlags() const;
	void ApplyPhysicsTick(float worldInputX, float worldInputZ, uint32_t buttons, float dt);
	void ResimulateFromTick(uint32_t serverTick);
};
