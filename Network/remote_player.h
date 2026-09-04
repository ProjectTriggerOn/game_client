#pragma once
// Another player, driven by server data. Buffers received states and renders
// INTERPOLATION_DELAY behind the newest: interpolates between buffered states,
// extrapolates briefly past the newest, then snaps.

#include <DirectXMath.h>
#include <vector>
#include "net_common.h"
#include "model_ani.h"
#include "model.h"
#include "remote_player_state_machine.h"

struct RemoteSnapshot
{
    NetPlayerState state;
    double receiveTime;     // Local time when received
};

class RemotePlayer
{
public:
    // Also used by Game_GetViewTick() for the view tick reported for lag comp.
    static constexpr double INTERPOLATION_DELAY = 0.0625; // render 62.5ms (2 snapshot ticks @ 32Hz) behind newest data
    static constexpr double MAX_EXTRAPOLATION_TIME = 0.15; // beyond this, render SNAPs to newest

    RemotePlayer();
    ~RemotePlayer();

    void Initialize(const DirectX::XMFLOAT3& position);
    void Finalize();
    
    void PushSnapshot(const NetPlayerState& state, double currentTime);
    
    // Every frame.
    void Update(double elapsed_time, double currentTime);
    
    void Draw();
    
    const DirectX::XMFLOAT3& GetRenderPosition() const { return m_RenderPosition; }
    const DirectX::XMFLOAT3& GetVelocity() const { return m_Velocity; }
    float GetYaw() const { return m_Yaw; }
    float GetPitch() const { return m_Pitch; }
    bool IsActive() const { return m_IsActive; }
    bool IsDead() const { return (m_StateFlags & NetStateFlags::IS_DEAD) != 0; }
    float GetHeight() const { return m_Height; }
    
    DirectX::XMFLOAT3 GetEyePosition() const;
    
    // Network diagnostics for the HUD
    const char* GetSyncMode() const { return m_SyncMode; }
    size_t GetBufferSize() const { return m_SnapshotBuffer.size(); }
    double GetInterpolationDelay() const { return m_InterpolationDelay; }
    float GetLerpFactor() const { return m_LerpFactor; }
    double GetLastRenderTime() const { return m_LastRenderTime; }
    double GetOldestSnapshotTime() const;
    double GetNewestSnapshotTime() const;
    bool IsStuck() const { return m_IsStuck; }
    std::string GetPlayerStateString() const;
    std::string GetWeaponStateString() const;
    std::string GetMoveDirectionString() const;
    
    void SetActive(bool active)
    {
        // On reactivation (e.g. a reconnect), drop states buffered before the
        // gap, or the next Update would interpolate across it and rubber-band
        // the model from its old position.
        if (active && !m_IsActive) m_SnapshotBuffer.clear();
        m_IsActive = active;
    }
    void SetTeam(uint8_t teamId);
    uint8_t GetTeam() const { return m_TeamId; }

private:
    void InterpolateBetween(const RemoteSnapshot& a, const RemoteSnapshot& b, double renderTime);
    
    void ExtrapolateFrom(const RemoteSnapshot& latest, double dt);

private:
    std::vector<RemoteSnapshot> m_SnapshotBuffer;
    static const size_t MAX_BUFFER_SIZE = 32;
    
    double m_InterpolationDelay;
    double m_MaxExtrapolationTime;
    
    // Render state
    DirectX::XMFLOAT3 m_RenderPosition;
    DirectX::XMFLOAT3 m_Velocity;
    float m_Yaw;
    float m_Pitch;
    uint32_t m_StateFlags;
    
    // HUD diagnostics
    const char* m_SyncMode;
    float m_LerpFactor;
    double m_LastRenderTime;
    int m_StuckFrameCount;
    DirectX::XMFLOAT3 m_LastRenderPosition;
    bool m_IsStuck;
    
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

// Indexed by playerId.
extern RemotePlayer g_RemotePlayers[];
extern bool g_RemotePlayerActive[];
