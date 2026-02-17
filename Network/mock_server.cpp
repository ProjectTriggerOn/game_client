#include "mock_server.h"
#include "i_network.h"
#include <cmath>

MockServer::MockServer()
    : m_pNetwork(nullptr)
    , m_Accumulator(0.0)
    , m_ServerTime(0.0)
    , m_CurrentTick(0)
    , m_PlayerState{}
    , m_LastInputCmd{}
{
}

MockServer::~MockServer()
{
    Finalize();
}

void MockServer::Initialize(INetwork* pNetwork, CollisionWorld* pCollisionWorld)
{
    m_pNetwork = pNetwork;
    m_pCollisionWorld = pCollisionWorld;
    m_Accumulator = 0.0;
    m_ServerTime = 0.0;
    m_CurrentTick = 0;

    // Initialize player state (match Player_Fps spawn in Game_Initialize)
    m_PlayerState.tickId = 0;
    m_PlayerState.position = { 0.0f, 0.0f, -20.0f };  // Same as game.cpp
    m_PlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_PlayerState.yaw = 0.0f;
    m_PlayerState.pitch = 0.0f;
    m_PlayerState.stateFlags = NetStateFlags::IS_GROUNDED;
    m_PlayerState.health = 200;
    m_PlayerState.hitByPlayerId = 0xFF;
    m_PlayerState.fireCounter = 0;

    m_LastInputCmd = {};
}

void MockServer::Finalize()
{
    m_pNetwork = nullptr;
}

void MockServer::Update(double deltaTime)
{
    if (!m_pNetwork) return;

    // At most 4 ticks per frame, so a frame spike can't spiral.
    const double maxDelta = TICK_DURATION * 4.0;
    deltaTime = (deltaTime > maxDelta) ? maxDelta : deltaTime;

    m_Accumulator += deltaTime;

    while (m_Accumulator >= TICK_DURATION)
    {
        Tick();
        m_Accumulator -= TICK_DURATION;
    }
}

//-----------------------------------------------------------------------------
// Tick - Fixed rate game logic (32Hz)
// 
// This is where all authoritative game logic runs:
//   1. Consume input commands from client
//   2. Simulate physics
//   3. Update game state
//   4. Broadcast snapshot to client
//-----------------------------------------------------------------------------
void MockServer::Tick()
{
    m_CurrentTick++;
    m_ServerTime += TICK_DURATION;

    // 1. Consume all pending input commands
    //    In a real server, we'd buffer and process inputs properly
    InputCmd cmd;
    while (m_pNetwork->ReceiveInputCmd(cmd))
    {
        ProcessInputCmd(cmd);
    }

    // 2. Simulate physics for this tick
    SimulatePhysics();

    // 3. Update tick ID in state
    m_PlayerState.tickId = m_CurrentTick;

    // 4. Broadcast snapshot to client
    BroadcastSnapshot();
}

void MockServer::ProcessInputCmd(const InputCmd& cmd)
{
    m_LastInputCmd = cmd;

    m_PlayerState.yaw = cmd.yaw;
    m_PlayerState.pitch = cmd.pitch;

    uint32_t flags = m_PlayerState.stateFlags;

    if (cmd.buttons & InputButtons::FIRE)
        flags |= NetStateFlags::IS_FIRING;
    else
        flags &= ~NetStateFlags::IS_FIRING;

    if (cmd.buttons & InputButtons::ADS)
        flags |= NetStateFlags::IS_ADS;
    else
        flags &= ~NetStateFlags::IS_ADS;

    if (cmd.buttons & InputButtons::RELOAD)
    {
        // Start reload latch — keep IS_RELOADING active for duration
        if (m_ReloadTimer <= 0.0)
            m_ReloadTimer = RELOAD_DURATION;
    }
    
    // Reload latch timer
    if (m_ReloadTimer > 0.0)
    {
        flags |= NetStateFlags::IS_RELOADING;
        m_ReloadTimer -= TICK_DURATION;
        if (m_ReloadTimer <= 0.0)
        {
            m_ReloadTimer = 0.0;
            flags &= ~NetStateFlags::IS_RELOADING;
        }
    }
    else
    {
        flags &= ~NetStateFlags::IS_RELOADING;
    }

    m_PlayerState.stateFlags = flags;
}

// Movement: snappy ground control with no sliding,
// momentum kept in the air with limited air control. Velocity moves toward a
// target rather than accumulating forces.
void MockServer::SimulatePhysics()
{
    const float dt = static_cast<float>(TICK_DURATION);
    
    // ========================================================================
    // MOVEMENT PARAMETERS
    // ========================================================================
    constexpr float MAX_WALK_SPEED = 5.0f;    // Walking speed
    constexpr float MAX_RUN_SPEED  = 8.0f;    // Sprinting speed
    constexpr float GROUND_ACCEL   = 50.0f;   // high: snappy ground control
    constexpr float AIR_ACCEL      = 2.0f;    // low: limited air control
    constexpr float GRAVITY        = 20.0f;   // heavy, quick jumps
    constexpr float JUMP_VELOCITY  = 8.0f;
    
    bool isGrounded = (m_PlayerState.stateFlags & NetStateFlags::IS_GROUNDED) != 0;
    bool wasGroundedAtStart = isGrounded;
    
    // 1. Target velocity from input
    float yaw = m_LastInputCmd.yaw;
    
    float frontX = sinf(yaw);
    float frontZ = cosf(yaw);
    float rightX = frontZ;
    float rightZ = -frontX;
    
    float moveX = m_LastInputCmd.moveAxisX * rightX + m_LastInputCmd.moveAxisY * frontX;
    float moveZ = m_LastInputCmd.moveAxisX * rightZ + m_LastInputCmd.moveAxisY * frontZ;
    
    // Diagonals are no faster.
    float moveMag = sqrtf(moveX * moveX + moveZ * moveZ);
    if (moveMag > 1.0f)
    {
        moveX /= moveMag;
        moveZ /= moveMag;
        moveMag = 1.0f;
    }
    
    float maxSpeed = (m_LastInputCmd.buttons & InputButtons::SPRINT) ? MAX_RUN_SPEED : MAX_WALK_SPEED;
    
    float targetVelX = moveX * maxSpeed;
    float targetVelZ = moveZ * maxSpeed;
    
    // 2. Ground vs air
    if (isGrounded)
    {
        // vel += clamp(target - vel, -accel*dt, accel*dt), per axis
        float accelStep = GROUND_ACCEL * dt;
        
        float diffX = targetVelX - m_PlayerState.velocity.x;
        if (fabsf(diffX) <= accelStep)
            m_PlayerState.velocity.x = targetVelX;
        else
            m_PlayerState.velocity.x += (diffX > 0 ? accelStep : -accelStep);
        
        float diffZ = targetVelZ - m_PlayerState.velocity.z;
        if (fabsf(diffZ) <= accelStep)
            m_PlayerState.velocity.z = targetVelZ;
        else
            m_PlayerState.velocity.z += (diffZ > 0 ? accelStep : -accelStep);
        
        if (m_LastInputCmd.buttons & InputButtons::JUMP)
        {
            m_PlayerState.velocity.y = JUMP_VELOCITY;
            m_PlayerState.stateFlags &= ~NetStateFlags::IS_GROUNDED;
            m_PlayerState.stateFlags |= NetStateFlags::IS_JUMPING;
            isGrounded = false;
        }
    }
    else
    {
        // Air: no friction; input only nudges the velocity (air strafing).
        float airStep = AIR_ACCEL * dt;
        
        if (moveMag > 0.01f)
        {
            m_PlayerState.velocity.x += moveX * airStep;
            m_PlayerState.velocity.z += moveZ * airStep;
            
            float horizSpeed = sqrtf(m_PlayerState.velocity.x * m_PlayerState.velocity.x + 
                                     m_PlayerState.velocity.z * m_PlayerState.velocity.z);
            if (horizSpeed > maxSpeed * 1.2f)  // Allow slight overspeed from bunny hop
            {
                float scale = (maxSpeed * 1.2f) / horizSpeed;
                m_PlayerState.velocity.x *= scale;
                m_PlayerState.velocity.z *= scale;
            }
        }
    }
    
    // 3. Gravity, only if airborne at the start of the tick
    if (!wasGroundedAtStart)
    {
        m_PlayerState.velocity.y -= GRAVITY * dt;
    }
    
    // 4. Integrate
    m_PlayerState.position.x += m_PlayerState.velocity.x * dt;
    m_PlayerState.position.z += m_PlayerState.velocity.z * dt;
    m_PlayerState.position.y += m_PlayerState.velocity.y * dt;
    
    // 5. Capsule vs world AABBs
    if (m_pCollisionWorld)
    {
        auto result = m_pCollisionWorld->ResolveCapsule(
            m_PlayerState.position, PLAYER_HEIGHT, CAPSULE_RADIUS,
            m_PlayerState.velocity);
        m_PlayerState.position = result.position;
        m_PlayerState.velocity = result.velocity;
        if (result.isGrounded)
        {
            m_PlayerState.stateFlags |= NetStateFlags::IS_GROUNDED;
            m_PlayerState.stateFlags &= ~NetStateFlags::IS_JUMPING;
        }
        else
        {
            m_PlayerState.stateFlags &= ~NetStateFlags::IS_GROUNDED;
        }
    }
    else
    {
        // No collision world: floor at y = 0
        if (m_PlayerState.position.y <= 0.0f)
        {
            m_PlayerState.position.y = 0.0f;
            m_PlayerState.velocity.y = 0.0f;
            m_PlayerState.stateFlags |= NetStateFlags::IS_GROUNDED;
            m_PlayerState.stateFlags &= ~NetStateFlags::IS_JUMPING;
        }
    }
}

void MockServer::BroadcastSnapshot()
{
    if (!m_pNetwork) return;

    Snapshot snapshot = {};
    snapshot.tickId = m_CurrentTick;
    snapshot.serverTime = m_ServerTime;
    snapshot.localPlayer = m_PlayerState;
    snapshot.localPlayerId = 0;
    snapshot.localPlayerTeam = PlayerTeam::RED;

    // Mirror local player as remote player for TP model debug (offset 3m forward)
    snapshot.remotePlayers[0].playerId = 1;
    snapshot.remotePlayers[0].teamId = PlayerTeam::RED;
    snapshot.remotePlayers[0].state = m_PlayerState;
    snapshot.remotePlayers[0].state.position.x += sinf(m_PlayerState.yaw) * 3.0f;
    snapshot.remotePlayers[0].state.position.z += cosf(m_PlayerState.yaw) * 3.0f;
    snapshot.remotePlayers[0].state.yaw += DirectX::XM_PI/2;  // Face opposite direction
    snapshot.remotePlayerCount = 1;

    m_pNetwork->SendSnapshot(snapshot);
}

