#include "remote_player_state_machine.h"
#include <cmath>
#include <DirectXMath.h>

using namespace DirectX;

RemotePlayerStateMachine::RemotePlayerStateMachine()
    : m_PlayerState(RemotePlayerState::IDLE)
    , m_WeaponState(RemoteWeaponState::NONE)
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
    
    // Base layer (lower body): always driven by movement state.
    int animationIndex = ANI_IDLE;
    bool isLoopAnimation = true;
    float blendTime = 0.2f;
    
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
        animationIndex = ANI_JUMP_LOOP;
        isLoopAnimation = true;
        break;
        
    case RemotePlayerState::FALLING:
        animationIndex = ANI_JUMP_LAND;
        isLoopAnimation = false;
        break;
    }
    
    animator->PlayCrossFade(animationIndex, isLoopAnimation, blendTime);
    
    // Additive layer (upper body): weapon actions overlaid on movement.
    switch (m_WeaponState)
    {
    case RemoteWeaponState::FIRING:
    {
        // First shot plays immediately, the rest at the RPM interval.
        if (!m_WasFiring)
        {
            animator->PlayAdditive(ANI_FIRE, false, 1.0f);
            m_FireTimer = 0.0f;
            m_WasFiring = true;
        }
        else
        {
            m_FireTimer += static_cast<float>(elapsed_time);
            if (m_FireTimer >= FIRE_INTERVAL)
            {
                m_FireTimer -= FIRE_INTERVAL;
                animator->PlayAdditive(ANI_FIRE, false, 1.0f);
            }
        }
        break;
    }
    case RemoteWeaponState::RELOAD:
        if (m_WasFiring) m_WasFiring = false;
        if (!m_WasReloading)
        {
            animator->PlayAdditive(ANI_RELOAD_AMMO_LEFT, false, 1.0f);
            m_WasReloading = true;
        }
        break;
    case RemoteWeaponState::RELOAD_EMPTY:
        if (m_WasFiring) m_WasFiring = false;
        if (!m_WasReloading)
        {
            animator->PlayAdditive(ANI_RELOAD_OUT_OF_AMMO, false, 1.0f);
            m_WasReloading = true;
        }
        break;
    case RemoteWeaponState::NONE:
    default:
        if (m_WasFiring) m_WasFiring = false;
        if (m_WasReloading) m_WasReloading = false;
        if (animator->IsAdditiveActive())
            animator->StopAdditive(0.15);
        break;
    }
    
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
    case RemoteWeaponState::NONE:         return "NONE";
    case RemoteWeaponState::FIRING:       return "FIRING";
    case RemoteWeaponState::RELOAD:       return "RELOAD";
    case RemoteWeaponState::RELOAD_EMPTY: return "RELOAD_EMPTY";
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
