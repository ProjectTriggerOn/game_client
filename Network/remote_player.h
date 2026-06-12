#pragma once
//=============================================================================
// remote_player.h
//
// Represents another player in the game world, controlled by server data.
// 
// Sync Strategy: INTERPOLATION + EXTRAPOLATION (with snapshot buffer)
//   - Maintains buffer of recent server snapshots
//   - Render time is delayed by ~100ms for interpolation
//   - Interpolates between snapshots for smooth movement
//   - Extrapolates if no recent data (packet loss)
//   - Snaps if too far behind
//=============================================================================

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
    static constexpr double INTERPOLATION_DELAY = 0.1;    // render 100ms behind newest data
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
    
    void SetActive(bool active) { m_IsActive = active; }
    void SetTeam(uint8_t teamId);
    uint8_t GetTeam() const { return m_TeamId; }

private:
    void InterpolateBetween(const RemoteSnapshot& a, const RemoteSnapshot& b, double renderTime);
    
    void ExtrapolateFrom(const RemoteSnapshot& latest, double dt);

private:
    std::vector<RemoteSnapshot> m_SnapshotBuffer;
    static const size_t MAX_BUFFER_SIZE = 32;
    
    // Interpolation parameters
    double m_InterpolationDelay;    // How far behind real-time we render (100ms)
    double m_MaxExtrapolationTime;  // Max time to extrapolate (150ms)
    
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
};

// Indexed by playerId.
extern RemotePlayer g_RemotePlayers[];
extern bool g_RemotePlayerActive[];
