#include "remote_player_state_machine.h"
#include <cmath>
#include <DirectXMath.h>

using namespace DirectX;

RemotePlayerStateMachine::RemotePlayerStateMachine()
    : m_PlayerState(RemotePlayerState::IDLE)
    , m_WeaponState(RemoteWeaponState::HIP)
    , m_MoveDirection(RemoteMoveDirection::NONE)
    , m_AccumulatedTime(0.0f)
{
}

void RemotePlayerStateMachine::SetPlayerState(RemotePlayerState state)
{
    m_PlayerState = state;
}

void RemotePlayerStateMachine::SetWeaponState(RemoteWeaponState state)
{
    m_WeaponState = state;
}

void RemotePlayerStateMachine::DeriveStateFromVelocity(float velX, float velZ, float velY, bool isGrounded, float yaw)
{
    float horizontalSpeed = sqrtf(velX * velX + velZ * velZ);
    
    constexpr float IDLE_THRESHOLD = 0.5f;
    constexpr float WALK_THRESHOLD = 3.0f;
    constexpr float RUN_THRESHOLD = 6.0f;
    
    if (horizontalSpeed > IDLE_THRESHOLD)
    {
        m_MoveDirection = CalculateDirection(velX, velZ, yaw);
    }
    else
    {
        m_MoveDirection = RemoteMoveDirection::NONE;
    }

    if (!isGrounded)
    {
        if (velY > 0.5f)
        {
            m_PlayerState = RemotePlayerState::JUMPING;
        }
        else
        {
            m_PlayerState = RemotePlayerState::FALLING;
        }
    }
    else
    {
        if (horizontalSpeed < IDLE_THRESHOLD)
        {
            m_PlayerState = RemotePlayerState::IDLE;
        }
        else if (horizontalSpeed < RUN_THRESHOLD)
        {
            m_PlayerState = RemotePlayerState::WALKING;
        }
        else
        {
            m_PlayerState = RemotePlayerState::RUNNING;
        }
    }
}

RemoteMoveDirection RemotePlayerStateMachine::CalculateDirection(float velX, float velZ, float yaw)
{
    // Angle in the XZ plane: 0 = forward (+Z), +PI/2 = right (+X).
    float moveAngle = atan2f(velX, velZ);

    // Relative to the facing yaw.
    float probYaw = yaw; 
    
    float relativeAngle = moveAngle - probYaw;

    // Normalize to [-PI, PI]
    while (relativeAngle > XM_PI) relativeAngle -= XM_2PI;
    while (relativeAngle < -XM_PI) relativeAngle += XM_2PI;

    float deg = XMConvertToDegrees(relativeAngle);
    
    // Shift so 0 is 0..45, 1 is 45..90? 
    // Easier to offset by 22.5 (half slice) and floor.
    // Range [-180, 180]. Add 180+22.5 = 202.5. Range [22.5, 382.5]. / 45.
    
    float shifted = deg + 180.0f + 22.5f;
    if (shifted >= 360.0f) shifted -= 360.0f;
    
    int sector = static_cast<int>(shifted / 45.0f);
    // 0: Back (-180)
    // 1: Back-Left (-135) 
    // 2: Left (-90)
    // 3: Forward-Left (-45)
    // 4: Forward (0)
    // 5: Forward-Right (45)
    // 6: Right (90)
    // 7: Back-Right (135)
    // Note: atan2(x, z) -> Z=0, X=90.
    // relative = move - yaw.
    // If relative is 0 => Forward.
    
    // Let's re-verify the sector mapping logic relative to 0.
    // 0 deg +/- 22.5 -> Forward.
    // 45 deg +/- 22.5 -> Forward-Right
    // 90 deg +/- 22.5 -> Right (if +X is Right)
    // etc.
    // My previous calc assumed -180 start.
    // simpler: add 360 to handle negatives easily, then offset.
    
    float angleDeg = XMConvertToDegrees(relativeAngle); // -180 to 180
    if (angleDeg < 0) angleDeg += 360.0f; // 0 to 360. 0 is Forward.
    
    // 8 sectors of 45 degrees, each centred on its direction (0 = forward).
    angleDeg += 22.5f;
    if (angleDeg >= 360.0f) angleDeg -= 360.0f;
    
    int octant = static_cast<int>(angleDeg / 45.0f);
    
    switch (octant)
    {
    case 0: return RemoteMoveDirection::FORWARD;
    case 1: return RemoteMoveDirection::FORWARD_RIGHT;
    case 2: return RemoteMoveDirection::RIGHT;
    case 3: return RemoteMoveDirection::BACKWARD_RIGHT;
    case 4: return RemoteMoveDirection::BACKWARD;
    case 5: return RemoteMoveDirection::BACKWARD_LEFT;
    case 6: return RemoteMoveDirection::LEFT;
    case 7: return RemoteMoveDirection::FORWARD_LEFT;
    default: return RemoteMoveDirection::FORWARD;
    }
}


void RemotePlayerStateMachine::Update(double elapsed_time, Animator* animator)
{
    if (!animator) return;
    
    m_AccumulatedTime += static_cast<float>(elapsed_time);
    
    int animationIndex = ANI_IDLE;
    bool isLoopAnimation = true;
    float blendTime = 0.2f; // Increased blend time for smoother 8-way transitions
    
    // Logic: Weapon State Override? Or Base Movement?
    // Usually Movement is Base, Upper Body is Weapon.
    // For now, assuming full body generic animations.
    
    // 1. Movement State
    switch (m_PlayerState)
    {
    case RemotePlayerState::IDLE:
        animationIndex = ANI_IDLE;
        break;
        
    case RemotePlayerState::WALKING:
        switch (m_MoveDirection)
        {
        case RemoteMoveDirection::FORWARD:        animationIndex = ANI_WALK_FORWARD; break;
        case RemoteMoveDirection::BACKWARD:       animationIndex = ANI_WALK_BACKWARD; break;
        case RemoteMoveDirection::LEFT:           animationIndex = ANI_WALK_STRAFE_LEFT; break;
        case RemoteMoveDirection::RIGHT:          animationIndex = ANI_WALK_STRAFE_RIGHT; break;
        case RemoteMoveDirection::FORWARD_LEFT:   animationIndex = ANI_WALK_45_UP_LEFT; break;
        case RemoteMoveDirection::FORWARD_RIGHT:  animationIndex = ANI_WALK_45_UP_RIGHT; break;
        case RemoteMoveDirection::BACKWARD_LEFT:  animationIndex = ANI_WALK_45_BACK_LEFT; break;
        case RemoteMoveDirection::BACKWARD_RIGHT: animationIndex = ANI_WALK_45_BACK_RIGHT; break;
        default:                                  animationIndex = ANI_WALK_FORWARD; break;
        }
        break;
        
    case RemotePlayerState::RUNNING:
        switch (m_MoveDirection)
        {
        case RemoteMoveDirection::FORWARD:        animationIndex = ANI_RUN_FORWARD; break;
        case RemoteMoveDirection::BACKWARD:       animationIndex = ANI_RUN_BACKWARD; break;
        case RemoteMoveDirection::LEFT:           animationIndex = ANI_RUN_STRAFE_LEFT; break;
        case RemoteMoveDirection::RIGHT:          animationIndex = ANI_RUN_STRAFE_RIGHT; break;
        case RemoteMoveDirection::FORWARD_LEFT:   animationIndex = ANI_RUN_45_UP_LEFT; break;
        case RemoteMoveDirection::FORWARD_RIGHT:  animationIndex = ANI_RUN_45_UP_RIGHT; break;
        case RemoteMoveDirection::BACKWARD_LEFT:  animationIndex = ANI_RUN_45_BACK_LEFT; break;
        case RemoteMoveDirection::BACKWARD_RIGHT: animationIndex = ANI_RUN_45_BACK_RIGHT; break;
        default:                                  animationIndex = ANI_RUN_FORWARD; break;
        }
        break;
        
    case RemotePlayerState::JUMPING:
        animationIndex = ANI_JUMP_LOOP; // Or JUMP_START
        isLoopAnimation = true;
        break;
        
    case RemotePlayerState::FALLING:
        animationIndex = ANI_JUMP_LAND; // Or keep loop
        isLoopAnimation = false;
        break;
    }
    
    // 2. Weapon State Overrides (Full body vs Upper Body todo: partial blend)
    // For now, assuming full body overrides if explicitly in a weapon action state.
    
    // Note: If IDLE, we might want to show Idle or Idle_Relaxed or a gun pose.
    // The user provided 'idle@rifle_tpc' (ANI_IDLE) and 'idle_relaxed' (ANI_IDLE_RELAXED).
    // Let's assume IDLE state uses ANI_IDLE by default.
    
    switch (m_WeaponState)
    {
    case RemoteWeaponState::HIP_FIRING:
        animationIndex = ANI_FIRE;
        isLoopAnimation = false;
        break;
    case RemoteWeaponState::RELOADING:
        animationIndex = ANI_RELOAD_AMMO_LEFT; // Default to this one
        isLoopAnimation = false;
        break;
    case RemoteWeaponState::ADS:
        // No ADS specific walk/run present in simple list, but might just affect upper body in future.
        // For now, if moving, keep movement. If Idle, maybe use pose ref?
        // Logic: if Moving, ignore ADS state for full body ani.
        if (m_PlayerState == RemotePlayerState::IDLE)
        {
             // Maybe use Reference pose or specific ADS idle? 
             // List has 'pose_ref' and 'reference'.
        }
        break;
    default:
        break;
    }
    
    // Play animation with crossfade
    animator->PlayCrossFade(animationIndex, isLoopAnimation, blendTime);
    animator->Update(elapsed_time);
}

std::string RemotePlayerStateMachine::GetPlayerStateString() const
{
    switch (m_PlayerState)
    {
    case RemotePlayerState::IDLE: return "IDLE";
    case RemotePlayerState::WALKING: return "WALKING";
    case RemotePlayerState::RUNNING: return "RUNNING";
    case RemotePlayerState::JUMPING: return "JUMPING";
    case RemotePlayerState::FALLING: return "FALLING";
    default: return "UNKNOWN";
    }
}

std::string RemotePlayerStateMachine::GetWeaponStateString() const
{
    switch (m_WeaponState)
    {
    case RemoteWeaponState::HIP: return "HIP";
    case RemoteWeaponState::HIP_FIRING: return "FIRING";
    case RemoteWeaponState::ADS: return "ADS";
    case RemoteWeaponState::ADS_FIRING: return "ADS_FIRE";
    case RemoteWeaponState::RELOADING: return "RELOAD";
    default: return "UNKNOWN";
    }
}

std::string RemotePlayerStateMachine::GetMoveDirectionString() const
{
    switch (m_MoveDirection)
    {
    case RemoteMoveDirection::NONE: return "NONE";
    case RemoteMoveDirection::FORWARD: return "FWD";
    case RemoteMoveDirection::BACKWARD: return "BWD";
    case RemoteMoveDirection::LEFT: return "LEFT";
    case RemoteMoveDirection::RIGHT: return "RIGHT";
    case RemoteMoveDirection::FORWARD_LEFT: return "FWD_L";
    case RemoteMoveDirection::FORWARD_RIGHT: return "FWD_R";
    case RemoteMoveDirection::BACKWARD_LEFT: return "BWD_L";
    case RemoteMoveDirection::BACKWARD_RIGHT: return "BWD_R";
    default: return "UNK";
    }
}
