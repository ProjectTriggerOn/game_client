#pragma once
// Animation state machine for remote players: derives move and weapon
// animation from server velocity and state flags, with no local input.

#include <string>
#include "animator.h"

//-----------------------------------------------------------------------------
// RemoteMoveState - Movement state derived from server data
//-----------------------------------------------------------------------------
enum class RemoteMoveState
{
    IDLE,
    WALKING,
    RUNNING,
    JUMPING,
    FALLING,
};

enum class RemoteWeaponState
{
    NONE,           // No weapon action: lower body only
    FIRING,         // Fire animation (additive upper body)
    RELOAD,         // Reload with ammo left (additive upper body)
    RELOAD_EMPTY,   // Reload out of ammo (additive upper body)
};

enum class RemoteMoveDirection
{
    NONE,
    FORWARD,
    BACKWARD,
    LEFT,
    RIGHT,
    FORWARD_LEFT,
    FORWARD_RIGHT,
    BACKWARD_LEFT,
    BACKWARD_RIGHT,
};

class RemotePlayerStateMachine
{
public:
    RemotePlayerStateMachine();
    ~RemotePlayerStateMachine() = default;

    // Animation indices
    static constexpr int ANI_POSE_REF = 0;
    static constexpr int ANI_REFERENCE = 1;
    static constexpr int ANI_FIRE = 2;
    static constexpr int ANI_IDLE = 3;
    static constexpr int ANI_IDLE_RELAXED = 4;
    static constexpr int ANI_JUMP_LAND = 5;
    static constexpr int ANI_JUMP_LOOP = 6;
    static constexpr int ANI_JUMP_START = 7;
    static constexpr int ANI_RELOAD_AMMO_LEFT = 8;
    static constexpr int ANI_RELOAD_OUT_OF_AMMO = 9;
    
    // Run animations (8 dynamic directions)
    static constexpr int ANI_RUN_45_BACK_LEFT = 10;
    static constexpr int ANI_RUN_45_BACK_RIGHT = 11;
    static constexpr int ANI_RUN_45_UP_LEFT = 12;
    static constexpr int ANI_RUN_45_UP_RIGHT = 13;
    static constexpr int ANI_RUN_BACKWARD = 14;
    static constexpr int ANI_RUN_FORWARD = 15;
    static constexpr int ANI_RUN_STRAFE_LEFT = 16;
    static constexpr int ANI_RUN_STRAFE_RIGHT = 17;

    // Walk animations (8 dynamic directions)
    static constexpr int ANI_WALK_45_BACK_LEFT = 18;
    static constexpr int ANI_WALK_45_BACK_RIGHT = 19;
    static constexpr int ANI_WALK_45_UP_LEFT = 20;
    static constexpr int ANI_WALK_45_UP_RIGHT = 21;
    static constexpr int ANI_WALK_BACKWARD = 22;
    static constexpr int ANI_WALK_FORWARD = 23;
    static constexpr int ANI_WALK_STRAFE_LEFT = 24;
    static constexpr int ANI_WALK_STRAFE_RIGHT = 25;

    //-------------------------------------------------------------------------
    // State Setters (called when server state received)
    //-------------------------------------------------------------------------
    void SetPlayerState(RemoteMoveState state);
    void SetWeaponState(RemoteWeaponState state);
    
    //-------------------------------------------------------------------------
    // State Getters
    //-------------------------------------------------------------------------
    RemoteMoveState GetPlayerState() const { return m_PlayerState; }
    RemoteWeaponState GetWeaponState() const { return m_WeaponState; }
    RemoteMoveDirection GetMoveDirection() const { return m_MoveDirection; }
    
    void DeriveStateFromVelocity(float velX, float velZ, float velY, bool isGrounded, float yaw);
    
    void Update(double elapsed_time, Animator* animator);
    
    // Debug readout
    std::string GetPlayerStateString() const;
    std::string GetWeaponStateString() const;
    std::string GetMoveDirectionString() const;

private:
    RemoteMoveState m_PlayerState;
    RemoteWeaponState m_WeaponState;
    RemoteMoveDirection m_MoveDirection;
    float m_AccumulatedTime;
    
    // Fire overlap timer (RPM-based, matches local player)
    static constexpr float WEAPON_RPM = 600.0f;
    static constexpr float FIRE_INTERVAL = 60.0f / WEAPON_RPM;  // 0.1s at 600 RPM
    float m_FireTimer = 0.0f;
    bool m_WasFiring = false;
    bool m_WasReloading = false;
    
    RemoteMoveDirection CalculateDirection(float velX, float velZ, float yaw);
};
