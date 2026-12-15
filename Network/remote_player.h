#pragma once
//=============================================================================
// remote_player.h
//
// Represents another player in the game world, controlled by server data.
//
// Sync: every snapshot's state is pushed into a RemoteTimeline keyed by server
// tick. Once per frame the game samples it at the shared render tick from
// InterpClock (interpolate between ticks, extrapolate briefly past the newest,
// then hold).
//=============================================================================

#include <DirectXMath.h>
#include <string>
#include "protocol.h"
#include "remote_timeline.h"
#include "model_ani.h"
#include "model.h"
#include "remote_player_state_machine.h"

class RemotePlayer
{
public:
    RemotePlayer();
    ~RemotePlayer();

    void Initialize(const DirectX::XMFLOAT3& position);
    void Finalize();

    // Records the player's state at serverTick (older ticks fill gaps).
    void PushState(uint32_t serverTick, const RemotePlayerState& state);
    // Clears the timeline (new session, or the player left).
    void ResetTimeline();

    // Samples the timeline at renderTick and drives the animation.
    void Update(double elapsed_time, double renderTick);
    void Draw();

    const DirectX::XMFLOAT3& GetRenderPosition() const { return m_RenderPosition; }
    const DirectX::XMFLOAT3& GetVelocity() const { return m_Velocity; }
    float GetYaw() const { return m_Yaw; }
    float GetPitch() const { return m_Pitch; }
    bool IsActive() const { return m_IsActive; }
    bool IsDead() const { return (m_StateFlags & NetStateFlags::IS_DEAD) != 0; }
    float GetHeight() const { return m_Height; }
    DirectX::XMFLOAT3 GetEyePosition() const;

    // Debug overlay readout.
    const char* GetSyncMode() const { return m_SyncMode; }
    uint32_t GetNewestTick() const { return m_Timeline.NewestTick(); }
    double GetLastRenderTick() const { return m_LastRenderTick; }

    std::string GetPlayerStateString() const;
    std::string GetWeaponStateString() const;
    std::string GetMoveDirectionString() const;

    void SetActive(bool active)
    {
        if (!active && m_IsActive) m_Timeline.Reset();
        m_IsActive = active;
    }
    void SetTeam(uint8_t teamId);
    uint8_t GetTeam() const { return m_TeamId; }

private:
    void ApplyState(const RemotePlayerState& s);

private:
    net::RemoteTimeline m_Timeline;

    DirectX::XMFLOAT3 m_RenderPosition;
    DirectX::XMFLOAT3 m_Velocity;
    float m_Yaw;
    float m_Pitch;
    uint32_t m_StateFlags;
    const char* m_SyncMode;
    double m_LastRenderTick;

    bool m_IsActive;
    uint8_t m_TeamId;
    float m_Height;

    DirectX::XMFLOAT3 m_ModelFront;
    MODEL_ANI* m_Model;
    Animator* m_Animator;
    RemotePlayerStateMachine* m_StateMachine;
    MODEL* m_WeaponModel;
    MODEL* m_ReticleModel;  // Red-dot quad on the weapon sight, drawn unlit
    DirectX::XMFLOAT3 m_ReticleCenter;  // its centroid; weapon.reticle_scale scales about this
};

extern RemotePlayer g_RemotePlayers[];
extern bool g_RemotePlayerActive[];
