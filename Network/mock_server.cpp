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

    // Must match the PlayerFps spawn in Game_Initialize.
    m_PlayerState.tickId = 0;
    m_PlayerState.position = { -7.0f, 0.0f, -7.0f };  // Corner spawn
    m_PlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_PlayerState.yaw = 0.0f;
    m_PlayerState.pitch = 0.0f;
    m_PlayerState.stateFlags = NetStateFlags::IS_GROUNDED;
    m_PlayerState.health = 200;
    m_PlayerState.hitByPlayerId = 0xFF;
    m_PlayerState.fireCounter = 0;
    m_Ammo = WeaponConfig::MAG_SIZE;
    m_AmmoReserve = WeaponConfig::MAX_RESERVE;

    m_LastInputCmd = {};

    // Spawn remote bot player at a different corner
    m_RemotePlayerState = {};
    m_RemotePlayerState.tickId = 0;
    m_RemotePlayerState.position = { 7.0f, 0.0f, 7.0f };
    m_RemotePlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_RemotePlayerState.yaw = 0.0f;
    m_RemotePlayerState.pitch = 0.0f;
    m_RemotePlayerState.stateFlags = NetStateFlags::IS_GROUNDED;
    m_RemotePlayerState.health = MAX_HEALTH;
    m_RemotePlayerState.hitByPlayerId = 0xFF;
    m_RemotePlayerState.fireCounter = 0;
    m_RemoteHealth = MAX_HEALTH;
    m_RemoteRespawnTimer = 0.0;
    m_FireTimer = 0.0;
    m_FireCounter = 0;

    // Initialize display-only dummy bots on the team strips (matches the server
    // GetSpawnPosition layout): RED on the -Z side, BLUE on the +Z side. Even
    // indices are RED, odd are BLUE, so both team models appear on screen.
    for (int i = 0; i < MOCK_DUMMY_BOTS; i++)
    {
        uint8_t team  = (i % 2 == 0) ? PlayerTeam::RED : PlayerTeam::BLUE;
        int     k     = i / 2;                 // 0..3 within each team
        float   baseX = -6.0f + k * 4.0f;      // -6, -2, 2, 6
        float   baseZ = (team == PlayerTeam::RED) ? -7.0f : 7.0f;

        m_DummyTeams[i] = team;
        m_DummyBase[i]  = { baseX, 0.0f, baseZ };

        NetPlayerState& s = m_DummyBots[i];
        s = {};
        s.position = m_DummyBase[i];
        // Face the battlefield: RED (-Z side) looks +Z (yaw 0), BLUE looks -Z.
        s.yaw = (team == PlayerTeam::RED) ? 0.0f : 3.14159265f;
        s.stateFlags = NetStateFlags::IS_GROUNDED;
        s.health = MAX_HEALTH;
        s.hitByPlayerId = 0xFF;
        s.ammo = WeaponConfig::MAG_SIZE;
        s.ammoReserve = WeaponConfig::MAX_RESERVE;
    }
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

void MockServer::Tick()
{
    m_CurrentTick++;
    m_ServerTime += TICK_DURATION;

    // 1. Reload timer, before input, so a reload started this tick lasts the
    //    full RELOAD_DURATION.
    UpdateReloadTimer();

    // 2. Consume all pending input commands
    InputCmd cmd;
    while (m_pNetwork->ReceiveInputCmd(cmd))
    {
        ProcessInputCmd(cmd);
    }

    // 3. Simulate physics for this tick
    SimulatePhysics();

    // 4. Clear hit marker, then process combat
    m_PlayerState.hitByPlayerId = 0xFF;
    m_RemotePlayerState.hitByPlayerId = 0xFF;

    if (m_RemotePlayerState.stateFlags & NetStateFlags::IS_DEAD)
    {
        // Respawn timer
        m_RemoteRespawnTimer -= TICK_DURATION;
        if (m_RemoteRespawnTimer <= 0.0)
        {
            m_RemoteHealth = MAX_HEALTH;
            m_RemotePlayerState.stateFlags &= ~NetStateFlags::IS_DEAD;
            m_RemotePlayerState.stateFlags |= NetStateFlags::IS_GROUNDED;
            m_RemotePlayerState.position = { 7.0f, 0.0f, 7.0f };
            m_RemotePlayerState.velocity = { 0.0f, 0.0f, 0.0f };
            m_RemoteRespawnTimer = 0.0;
        }
    }
    else
    {
        ProcessFiring();
    }

    m_RemotePlayerState.health = m_RemoteHealth;

    // 5. Update tick ID in states (and ack of last processed input — see GameServer)
    m_PlayerState.tickId = m_CurrentTick;
    m_PlayerState.lastProcessedInputTick = m_LastInputCmd.tickId;
    m_PlayerState.fireCounter = m_FireCounter;
    m_PlayerState.ammo = m_Ammo;
    m_PlayerState.ammoReserve = m_AmmoReserve;

    // 5b. Advance display-only dummy bots (mock many-player render test)
    UpdateDummyBots();

    // 6. Broadcast
    BroadcastSnapshot();
}

void MockServer::ProcessInputCmd(const InputCmd& cmd)
{
    uint32_t prevButtons = m_PrevButtons;
    m_PrevButtons = cmd.buttons;
    uint32_t newlyPressed = cmd.buttons & ~prevButtons;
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
        if (m_ReloadTimer <= 0.0 && m_Ammo < WeaponConfig::MAG_SIZE && m_AmmoReserve > 0)
        {
            if (m_Ammo == 0) {
                m_ReloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
                flags |= NetStateFlags::IS_RELOAD_EMPTY;
            } else {
                m_ReloadTimer = WeaponConfig::RELOAD_DURATION;
            }
            // Set now so ProcessFiring blocks fire this tick. UpdateReloadTimer
            // already ran this tick, so the reload lasts exactly RELOAD_DURATION.
            flags |= NetStateFlags::IS_RELOADING;
        }
    }

    // Pressing FIRE/ADS/SPRINT/JUMP interrupts a reload.
    constexpr uint32_t INTERRUPT_MASK =
        InputButtons::FIRE | InputButtons::ADS |
        InputButtons::SPRINT | InputButtons::JUMP;
    if (m_ReloadTimer > 0.0 && (newlyPressed & INTERRUPT_MASK))
    {
        m_ReloadTimer = 0.0;
        flags &= ~NetStateFlags::IS_RELOADING;
        flags &= ~NetStateFlags::IS_RELOAD_EMPTY;
        // no refill
    }

    // Inspect holds until any action input.
    bool hasActionInput = (cmd.buttons & (InputButtons::FIRE | InputButtons::ADS | InputButtons::RELOAD | InputButtons::JUMP | InputButtons::SPRINT)) != 0
        || fabsf(cmd.moveAxisX) > 0.01f || fabsf(cmd.moveAxisY) > 0.01f;

    if (cmd.buttons & InputButtons::INSPECT)
    {
        flags |= NetStateFlags::IS_INSPECTING;
    }
    else if ((flags & NetStateFlags::IS_INSPECTING) && hasActionInput)
    {
        flags &= ~NetStateFlags::IS_INSPECTING;
    }

    m_PlayerState.stateFlags = flags;
}

// Exactly once per Tick(), before input processing, so a reload started in
// ProcessInputCmd isn't decremented in its own tick.
void MockServer::UpdateReloadTimer()
{
    uint32_t& flags = m_PlayerState.stateFlags;

    if (m_ReloadTimer > 0.0)
    {
        flags |= NetStateFlags::IS_RELOADING;
        m_ReloadTimer -= TICK_DURATION;
        if (m_ReloadTimer <= 0.0)
        {
            m_ReloadTimer = 0.0;
            flags &= ~NetStateFlags::IS_RELOADING;
            flags &= ~NetStateFlags::IS_RELOAD_EMPTY;

            int needed = WeaponConfig::MAG_SIZE - m_Ammo;
            int refill = (m_AmmoReserve >= needed) ? needed : m_AmmoReserve;
            m_Ammo += static_cast<uint8_t>(refill);
            m_AmmoReserve -= static_cast<uint8_t>(refill);
        }
    }
    else
    {
        flags &= ~NetStateFlags::IS_RELOADING;
    }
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
            // Slight overspeed allowed for bunny hops.
            const float airCap = maxSpeed * PhysicsConfig::AIR_STRAFE_SPEED_MULT;
            if (horizSpeed > airCap)
            {
                float scale = airCap / horizSpeed;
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

// Returns the entry distance (or exit, if the origin is inside).
static bool RaySphere(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& dir,
                      const DirectX::XMFLOAT3& center, float radius, float& outT)
{
    float ocx = origin.x - center.x;
    float ocy = origin.y - center.y;
    float ocz = origin.z - center.z;
    float a = dir.x * dir.x + dir.y * dir.y + dir.z * dir.z;
    float h = ocx * dir.x + ocy * dir.y + ocz * dir.z;
    float c = ocx * ocx + ocy * ocy + ocz * ocz - radius * radius;
    float disc = h * h - a * c;
    if (disc < 0.0f) return false;
    float sqrtDisc = sqrtf(disc);
    float t = (-h - sqrtDisc) / a;
    if (t < 0.0f) t = (-h + sqrtDisc) / a;
    if (t < 0.0f) return false;
    outT = t;
    return true;
}

// Vertical capsule: cylinder + two hemispheres.
static bool RayCapsule(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& dir,
                       const DirectX::XMFLOAT3& capBottom, float capHeight, float capRadius,
                       float& outT)
{
    constexpr float MAX_RANGE = 200.0f;

    // Hemisphere centres
    DirectX::XMFLOAT3 segA = { capBottom.x, capBottom.y + capRadius, capBottom.z };
    DirectX::XMFLOAT3 segB = { capBottom.x, capBottom.y + capHeight - capRadius, capBottom.z };
    float segDirY = segB.y - segA.y;
    float segLenSq = segDirY * segDirY; // axis is vertical

    float bestT = MAX_RANGE + 1.0f;
    bool hasHit = false;

    // 1. Infinite cylinder clamped to the segment
    if (segLenSq > 1e-8f)
    {
        float segLen = sqrtf(segLenSq);
        float dDotAxis = dir.y;
        float ocx = origin.x - segA.x;
        float ocy = origin.y - segA.y;
        float ocz = origin.z - segA.z;
        float ocDotAxis = ocy;

        float dPerpX = dir.x, dPerpY = dir.y - dDotAxis, dPerpZ = dir.z;
        float ocPerpX = ocx, ocPerpY = ocy - ocDotAxis, ocPerpZ = ocz;

        float a = dPerpX * dPerpX + dPerpY * dPerpY + dPerpZ * dPerpZ;
        float b = dPerpX * ocPerpX + dPerpY * ocPerpY + dPerpZ * ocPerpZ;
        float c = ocPerpX * ocPerpX + ocPerpY * ocPerpY + ocPerpZ * ocPerpZ - capRadius * capRadius;

        float disc = b * b - a * c;
        if (disc >= 0.0f && a > 1e-8f)
        {
            float sqrtDisc = sqrtf(disc);
            float t = (-b - sqrtDisc) / a;
            if (t < 0.0f) t = (-b + sqrtDisc) / a;
            if (t >= 0.0f && t <= MAX_RANGE)
            {
                float hitOnAxis = ocDotAxis + t * dDotAxis;
                if (hitOnAxis >= 0.0f && hitOnAxis <= segLen)
                {
                    bestT = t;
                    hasHit = true;
                }
            }
        }
    }

    // 2. Bottom hemisphere
    float tSphere;
    if (RaySphere(origin, dir, segA, capRadius, tSphere))
    {
        if (tSphere <= MAX_RANGE && tSphere < bestT)
        {
            bestT = tSphere;
            hasHit = true;
        }
    }

    // 3. Top hemisphere
    if (RaySphere(origin, dir, segB, capRadius, tSphere))
    {
        if (tSphere <= MAX_RANGE && tSphere < bestT)
        {
            bestT = tSphere;
            hasHit = true;
        }
    }

    if (hasHit) { outT = bestT; return true; }
    return false;
}

// Slab method.
static bool RayAABB(const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& dir,
                    const DirectX::XMFLOAT3& aabbMin, const DirectX::XMFLOAT3& aabbMax,
                    float& outT)
{
    constexpr float MAX_RANGE = 200.0f;
    float tMin = 0.0f;
    float tMax = MAX_RANGE;

    auto slabTest = [&](float o, float d, float lo, float hi) -> bool {
        if (fabsf(d) < 1e-8f)
            return (o >= lo && o <= hi);
        float inv = 1.0f / d;
        float t1 = (lo - o) * inv;
        float t2 = (hi - o) * inv;
        if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
        if (t1 > tMin) tMin = t1;
        if (t2 < tMax) tMax = t2;
        return tMin <= tMax;
    };

    if (!slabTest(origin.x, dir.x, aabbMin.x, aabbMax.x)) return false;
    if (!slabTest(origin.y, dir.y, aabbMin.y, aabbMax.y)) return false;
    if (!slabTest(origin.z, dir.z, aabbMin.z, aabbMax.z)) return false;

    outT = tMin;
    return true;
}

void MockServer::ProcessFiring()
{
    if (m_PlayerState.stateFlags & (NetStateFlags::IS_RELOADING | NetStateFlags::IS_INSPECTING))
    {
        m_FireTimer = 0.0;
        return;
    }

    bool isFiring = (m_LastInputCmd.buttons & InputButtons::FIRE) != 0;

    if (!isFiring)
    {
        m_FireTimer = 0.0;
        return;
    }

    double fireInterval = 60.0 / RED_RPM;

    bool shouldFire = false;
    if (m_FireTimer <= 0.0)
    {
        shouldFire = true;
        m_FireTimer = fireInterval;
    }
    else
    {
        m_FireTimer -= TICK_DURATION;
        if (m_FireTimer <= 0.0)
        {
            shouldFire = true;
            m_FireTimer += fireInterval;
        }
    }

    if (!shouldFire) return;

    if (m_Ammo == 0)
    {
        // Auto-reload on an empty mag (held FIRE, or after an interrupted reload)
        if (m_AmmoReserve > 0 && m_ReloadTimer <= 0.0) {
            m_ReloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
            m_PlayerState.stateFlags |= NetStateFlags::IS_RELOADING;
            m_PlayerState.stateFlags |= NetStateFlags::IS_RELOAD_EMPTY;
        }
        return;
    }

    m_Ammo--;
    m_FireCounter++;

    // Auto-reload as soon as the last round is fired
    if (m_Ammo == 0 && m_AmmoReserve > 0 && m_ReloadTimer <= 0.0) {
        m_ReloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
        m_PlayerState.stateFlags |= NetStateFlags::IS_RELOADING;
        m_PlayerState.stateFlags |= NetStateFlags::IS_RELOAD_EMPTY;
    }

    DirectX::XMFLOAT3 eyePos = {
        m_PlayerState.position.x,
        m_PlayerState.position.y + 1.5f,
        m_PlayerState.position.z
    };

    // Ray direction from yaw/pitch
    float cosPitch = cosf(m_PlayerState.pitch);
    DirectX::XMFLOAT3 rayDir = {
        sinf(m_PlayerState.yaw) * cosPitch,
        sinf(m_PlayerState.pitch),
        cosf(m_PlayerState.yaw) * cosPitch
    };

    // Test against remote bot capsule
    float hitDist = 0.0f;
    if (RayCapsule(eyePos, rayDir, m_RemotePlayerState.position,
                   PLAYER_HEIGHT, CAPSULE_RADIUS, hitDist))
    {
        // Check if a wall is closer than the player hit
        float wallDist = 99999.0f;
        if (m_pCollisionWorld)
        {
            for (const auto& col : m_pCollisionWorld->GetColliders())
            {
                float t = 0.0f;
                if (RayAABB(eyePos, rayDir, col.aabb.min, col.aabb.max, t))
                {
                    if (t < wallDist) wallDist = t;
                }
            }
        }

        // Only damage if player is closer than the nearest wall
        if (hitDist < wallDist)
        {
            if (m_RemoteHealth > RED_DAMAGE)
            {
                m_RemoteHealth -= RED_DAMAGE;
            }
            else
            {
                m_RemoteHealth = 0;
                m_RemotePlayerState.stateFlags |= NetStateFlags::IS_DEAD;
                m_RemoteRespawnTimer = RESPAWN_TIME;
                m_RemotePlayerState.velocity = { 0.0f, 0.0f, 0.0f };
            }

            // Hit marker for local player
            m_PlayerState.hitByPlayerId = 1;
        }
    }
}

//-----------------------------------------------------------------------------
// UpdateDummyBots - Pace the display-only bots left/right along their strip so
// remote interpolation + velocity-derived animation can be eyeballed in mock.
//-----------------------------------------------------------------------------
void MockServer::UpdateDummyBots()
{
    const float t   = static_cast<float>(m_ServerTime);
    const float w   = 0.6f;   // angular speed (rad/s)
    const float amp = 1.5f;   // pace amplitude (m), kept small to avoid overlap

    for (int i = 0; i < MOCK_DUMMY_BOTS; i++)
    {
        const float ph = static_cast<float>(i);
        const DirectX::XMFLOAT3& base = m_DummyBase[i];

        m_DummyBots[i].position = { base.x + sinf(t * w + ph) * amp, base.y, base.z };
        m_DummyBots[i].velocity = { cosf(t * w + ph) * amp * w, 0.0f, 0.0f };
        m_DummyBots[i].tickId = m_CurrentTick;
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

    // Include remote bot player (the shootable combat bot is id 1)
    m_RemotePlayerState.tickId = m_CurrentTick;
    snapshot.remotePlayers[0].playerId = 1;
    snapshot.remotePlayers[0].teamId = PlayerTeam::BLUE;
    snapshot.remotePlayers[0].state = m_RemotePlayerState;

    // Append display-only dummy bots after the combat bot (ids 2..).
    uint8_t remoteCount = 1;
    for (int i = 0; i < MOCK_DUMMY_BOTS && remoteCount < MAX_PLAYERS - 1; i++)
    {
        snapshot.remotePlayers[remoteCount].playerId = static_cast<uint8_t>(2 + i);
        snapshot.remotePlayers[remoteCount].teamId = m_DummyTeams[i];
        snapshot.remotePlayers[remoteCount].state = m_DummyBots[i];
        remoteCount++;
    }
    snapshot.remotePlayerCount = remoteCount;

    m_pNetwork->SendSnapshot(snapshot);
}

