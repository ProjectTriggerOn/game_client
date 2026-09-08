#include "mock_server.h"
#include "i_network.h"
#include "debug_log.h"
#include "map.h"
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

    // A map with a real set of spawn points drives the spawns; one that marks
    // only one per team (default.map) keeps the compiled-in layout below, which
    // was tuned for it.
    const bool useMapSpawns =
        Map_GetSpawnCount(PlayerTeam::RED)  >= 3 &&
        Map_GetSpawnCount(PlayerTeam::BLUE) >= 3;
    if (useMapSpawns)
        Map_GetSpawn(PlayerTeam::RED, 0, &m_PlayerSpawnPos, &m_PlayerSpawnYaw);

    // Must match the PlayerFps spawn in Game_Initialize.
    m_PlayerState.tickId = 0;
    m_PlayerState.position = m_PlayerSpawnPos;
    m_PlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_PlayerState.yaw = m_PlayerSpawnYaw;
    m_PlayerState.pitch = 0.0f;
    m_PlayerState.stateFlags = NetStateFlags::IS_GROUNDED;
    m_PlayerState.health = 200;
    m_PlayerState.hitByPlayerId = 0xFF;
    m_PlayerState.fireCounter = 0;
    m_PlayerState.kills = 0;
    m_PlayerState.deaths = 0;
    m_PlayerState.ammo = WeaponConfig::MAG_SIZE;
    m_PlayerState.ammoReserve = WeaponConfig::MAX_RESERVE;

    m_LastInputCmd = {};

    m_FireTimer = 0.0;
    m_LastShotResult = LastShotResult::MISS;
    m_LastShotSeqMod = 0;

    // shotKick never decays, so a fresh round needs a clean recoil state.
    m_PlayerRecoil = RecoilMath::RecoilState{};

    // ResetSession routes through here, so this also starts each new round.
    m_MatchState = MatchState::PLAYING;
    m_RedScore = 0;
    m_BlueScore = 0;
    m_WinningTeam = MatchTeam::NONE;
    m_MatchTimeRemaining = MatchConfig::MATCH_DURATION;
    m_KillSeq = 0;
    for (auto& e : m_RecentKills) e = {};

    // Compiled-in layout: bot 0 (id 1) is BLUE at {7,0,7}; bots 1..8 (ids 2..9)
    // form two strips (even = RED on -Z, odd = BLUE on +Z).
    for (int i = 0; i < NUM_BOTS; i++)
    {
        Bot& b = m_Bots[i];
        b = Bot{};

        uint8_t           team;
        DirectX::XMFLOAT3 base;
        float             phase;
        if (i == 0)
        {
            team  = PlayerTeam::BLUE;
            base  = { 7.0f, 0.0f, 7.0f };
            phase = 7.0f;                   // locked 1m off the adjacent BLUE bot
        }
        else
        {
            int   k     = i - 1;            // 0..7 strip index
            team        = (k % 2 == 0) ? PlayerTeam::RED : PlayerTeam::BLUE;
            int   col   = k / 2;            // 0..3 within each team
            float baseX = -6.0f + col * 4.0f;  // -6, -2, 2, 6
            float baseZ = (team == PlayerTeam::RED) ? -7.0f : 7.0f;
            base  = { baseX, 0.0f, baseZ };
            phase = static_cast<float>(k);
        }

        float yaw = (team == PlayerTeam::RED) ? 0.0f : 3.14159265f;
        if (useMapSpawns)
        {
            // The local player holds RED index 0, so RED bots start at 1. Bots
            // don't collide, so a point near geometry is only cosmetic.
            const int count = Map_GetSpawnCount(team);
            const int first = (team == PlayerTeam::RED) ? 1 : 0;
            Map_GetSpawn(team, first + (i % (count - first > 0 ? count - first : 1)),
                         &base, &yaw);
        }

        b.team  = team;
        b.base  = base;
        b.phase = phase;

        NetPlayerState& s = b.state;
        s.position = base;
        // Compiled-in fallback: RED faces +Z, BLUE faces -Z; a map spawn overrides.
        s.yaw = yaw;
        s.stateFlags = NetStateFlags::IS_GROUNDED;
        s.health = MAX_HEALTH;
        s.hitByPlayerId = 0xFF;
        s.ammo = WeaponConfig::MAG_SIZE;
        s.ammoReserve = WeaponConfig::MAX_RESERVE;
        s.kills = 0;
        s.deaths = 0;

        // Stagger the fire cadence so the bots don't all shoot in unison.
        b.burstTimer = BOT_GAP_TIME + 0.2 * i;
    }
}

void MockServer::Finalize()
{
    m_pNetwork = nullptr;
}

void MockServer::ResetSession()
{
    // Initialize() resets all state and allocates nothing.
    Initialize(m_pNetwork, m_pCollisionWorld);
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

    // Once ENDED, the world freezes (no respawns, movement or firing) but input
    // is still drained so the queue never backs up.
    const bool playing = (m_MatchState == MatchState::PLAYING);

    // 0. Local player respawn
    if (playing && (m_PlayerState.stateFlags & NetStateFlags::IS_DEAD))
        UpdatePlayerRespawn();
    const bool playerAlive = (m_PlayerState.stateFlags & NetStateFlags::IS_DEAD) == 0;

    // 1. Reload timer, before input, so a reload started this tick lasts the
    //    full RELOAD_DURATION.
    if (playing && playerAlive)
        UpdateReloadTimer();

    // 2. Input: always drained, even when ENDED. A dead player gets camera only.
    InputCmd cmd;
    while (m_pNetwork->ReceiveInputCmd(cmd))
    {
        ProcessInputCmd(cmd);
    }

    // 3. Physics (frozen while dead)
    if (playing && playerAlive)
        SimulatePhysics();

    // 3b. Bots move before the player's shots resolve (GameServer's order), so a
    // shot at viewTick == m_CurrentTick tests post-move positions. A bot hit
    // this tick sets hitByPlayerId, which survives to the broadcast.
    m_PlayerState.hitByPlayerId = 0xFF;
    if (playing)
        UpdateBots();

    // 4. The player's shots, unless a bot killed the player this tick.
    if (playing && (m_PlayerState.stateFlags & NetStateFlags::IS_DEAD) == 0)
        ProcessFiring();

    // 4b. One tick of recoil decay, after ProcessFiring to match the client's
    // accumulate-then-decay order.
    RecoilMath::RecoilAdvance(m_PlayerRecoil, LOCAL_PLAYER_TEAM, m_PlayerState.fireCounter,
                              /*ads=*/false, /*newlyFired=*/false,
                              static_cast<float>(TICK_DURATION), m_ServerTime);
    m_PlayerState.punchPitch    = m_PlayerRecoil.punchPitch;
    m_PlayerState.punchYaw      = m_PlayerRecoil.punchYaw;
    m_PlayerState.shotKickPitch = m_PlayerRecoil.shotKickPitch;

    // 5. Tick id and input ack
    m_PlayerState.tickId = m_CurrentTick;
    m_PlayerState.lastProcessedInputTick = m_LastInputCmd.tickId;

    // 5b. Lag-comp history: exactly the state about to be broadcast, including
    // respawn teleports.
    for (int i = 0; i < NUM_BOTS; i++)
    {
        Bot& b = m_Bots[i];
        BotHistoryEntry& h = b.history[m_CurrentTick % BOT_HISTORY_SIZE];
        h.tick = m_CurrentTick;
        h.position = b.state.position;
        h.alive = (b.state.stateFlags & NetStateFlags::IS_DEAD) == 0;
    }

    // 5c. Match clock and win condition (score limit or time limit).
    if (m_MatchState == MatchState::PLAYING)
    {
        m_MatchTimeRemaining -= TICK_DURATION;
        if (m_RedScore >= MatchConfig::SCORE_LIMIT ||
            m_BlueScore >= MatchConfig::SCORE_LIMIT ||
            m_MatchTimeRemaining <= 0.0)
        {
            if (m_MatchTimeRemaining < 0.0) m_MatchTimeRemaining = 0.0;
            m_MatchState = MatchState::ENDED;
            m_WinningTeam = (m_RedScore > m_BlueScore) ? PlayerTeam::RED
                          : (m_BlueScore > m_RedScore) ? PlayerTeam::BLUE
                          : MatchTeam::DRAW;
        }
    }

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

    // Dead players get camera only (as in GameServer).
    if (m_PlayerState.stateFlags & NetStateFlags::IS_DEAD)
        return;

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
        if (m_ReloadTimer <= 0.0 && m_PlayerState.ammo < WeaponConfig::MAG_SIZE && m_PlayerState.ammoReserve > 0)
        {
            if (m_PlayerState.ammo == 0) {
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

            int needed = WeaponConfig::MAG_SIZE - m_PlayerState.ammo;
            int refill = (m_PlayerState.ammoReserve >= needed) ? needed : m_PlayerState.ammoReserve;
            m_PlayerState.ammo += static_cast<uint8_t>(refill);
            m_PlayerState.ammoReserve -= static_cast<uint8_t>(refill);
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
    
    // From PhysicsConfig, shared with client prediction, the real server and
    // the recoil spread; a local copy could desync them.
    constexpr float MAX_WALK_SPEED = PhysicsConfig::MAX_WALK_SPEED;
    constexpr float MAX_RUN_SPEED  = PhysicsConfig::MAX_RUN_SPEED;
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

    if (m_PlayerState.ammo == 0)
    {
        // Auto-reload on an empty mag (held FIRE, or after an interrupted reload)
        if (m_PlayerState.ammoReserve > 0 && m_ReloadTimer <= 0.0) {
            m_ReloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
            m_PlayerState.stateFlags |= NetStateFlags::IS_RELOADING;
            m_PlayerState.stateFlags |= NetStateFlags::IS_RELOAD_EMPTY;
        }
        return;
    }

    m_PlayerState.ammo--;
    m_PlayerState.fireCounter++;

    // Auto-reload as soon as the last round is fired
    if (m_PlayerState.ammo == 0 && m_PlayerState.ammoReserve > 0 && m_ReloadTimer <= 0.0) {
        m_ReloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
        m_PlayerState.stateFlags |= NetStateFlags::IS_RELOADING;
        m_PlayerState.stateFlags |= NetStateFlags::IS_RELOAD_EMPTY;
    }

    // Recoil for this shot (fireCounter already counts it). dt = 0: Tick()
    // applies the per-tick decay right after.
    const bool adsShot = (m_PlayerState.stateFlags & NetStateFlags::IS_ADS) != 0;
    RecoilMath::RecoilAdvance(m_PlayerRecoil, LOCAL_PLAYER_TEAM, m_PlayerState.fireCounter,
                              adsShot, /*newlyFired=*/true, /*dt=*/0.0f, m_ServerTime);

    DirectX::XMFLOAT3 eyePos = {
        m_PlayerState.position.x,
        m_PlayerState.position.y + 1.5f,
        m_PlayerState.position.z
    };

    // Bullets follow the punched view the client renders, plus this shot's
    // deterministic cone offset. Same formula as GameServer::ProcessFiring.
    float dPitch = 0.0f, dYaw = 0.0f;
    RecoilMath::RecoilTotalOffsets(m_PlayerRecoil, dPitch, dYaw);
    // From the authoritative velocity, which the client's crosshair also reads
    // from the snapshot, so both sides get the same cone.
    const float moveFactor = RecoilMath::MoveFactorFromVelocity(
        m_PlayerState.velocity.x, m_PlayerState.velocity.z);
    const float spread = RecoilMath::RecoilSpreadRadians(
        LOCAL_PLAYER_TEAM, adsShot, m_PlayerRecoil.bloomDeg, moveFactor);
    float coneDP = 0.0f, coneDY = 0.0f;
    RecoilMath::RecoilConeOffset(spread, m_PlayerState.fireCounter, coneDP, coneDY);
    const float aimYaw   = m_PlayerState.yaw + dYaw + coneDY;
    const float aimPitch = m_PlayerState.pitch + dPitch + coneDP;
    float cosPitch = cosf(aimPitch);
    DirectX::XMFLOAT3 rayDir = {
        sinf(aimYaw) * cosPitch,
        sinf(aimPitch),
        cosf(aimYaw) * cosPitch
    };

    // Lag compensation: clamp the reported view tick (same rules as GameServer)
    // and rewind bots to what the client saw.
    uint32_t viewTick = m_LastInputCmd.viewTick;
    float viewFrac = m_LastInputCmd.viewTickFrac;
    if (viewTick != 0)
    {
        const uint32_t minTick = (m_CurrentTick > LagCompConfig::MAX_REWIND_TICKS)
            ? m_CurrentTick - LagCompConfig::MAX_REWIND_TICKS : 1u;
        if (viewTick < minTick) viewTick = minTick;
        if (viewTick > m_CurrentTick)
        {
            viewTick = m_CurrentTick;
            viewFrac = 0.0f;  // never extrapolate forward server-side
        }
        if (!(viewFrac >= 0.0f && viewFrac < 1.0f)) viewFrac = 0.0f;  // NaN-safe
    }

    // A bot hit counts only in front of the nearest wall (static geometry is
    // not rewound).
    float wallDist = 99999.0f;
    if (m_pCollisionWorld)
    {
        for (const auto& col : m_pCollisionWorld->GetColliders())
        {
            float t = 0.0f;
            if (RayAABB(eyePos, rayDir, col.aabb.min, col.aabb.max, t) && t < wallDist)
                wallDist = t;
        }
    }

    int   hitBot   = -1;
    float bestDist = wallDist;
    for (int i = 0; i < NUM_BOTS; i++)
    {
        const Bot& b = m_Bots[i];
        if (b.state.stateFlags & NetStateFlags::IS_DEAD)
            continue;
        if (b.team == LOCAL_PLAYER_TEAM)
            continue;  // no friendly fire

        DirectX::XMFLOAT3 botPos;
        if (!GetRewoundBotPosition(b, viewTick, viewFrac, botPos))
            continue;  // dead at the time the client saw it

        float d = 0.0f;
        if (RayCapsule(eyePos, rayDir, botPos, PLAYER_HEIGHT, CAPSULE_RADIUS, d)
            && d < bestDist)
        {
            bestDist = d;
            hitBot   = i;
        }
    }

    if (viewTick != 0)
    {
        const double rewindTicks =
            static_cast<double>(m_CurrentTick - viewTick) - viewFrac;
        DebugLog_Printf("LAGCOMP",
            "view=%u+%.2f rewind=%.1ft (%.0fms) hit=%s id=%d dist=%.2f",
            viewTick, viewFrac,
            rewindTicks, rewindTicks * TICK_DURATION * 1000.0,
            hitBot >= 0 ? "yes" : "no",
            hitBot >= 0 ? hitBot + 1 : 0,
            hitBot >= 0 ? bestDist : 0.0f);
    }

    if (hitBot >= 0)
    {
        // Hitmarker: kill if the target can't survive RED_DAMAGE (DamageBot
        // kills when health <= dmg).
        m_LastShotResult = (m_Bots[hitBot].state.health > RED_DAMAGE)
            ? LastShotResult::HIT_PLAYER
            : LastShotResult::HIT_KILL;
        DamageBot(hitBot, RED_DAMAGE, /*killerId=*/0);  // local player = id 0
    }

    // Record the shot result for the local player's snapshot (hitmarker,
    // client side) — mirrors GameServer::ProcessFiring's tail. HIT_PLAYER /
    // HIT_KILL were already written in the hit branch above; here we only
    // stamp MISS on a clean whiff, so the kill marker is never clobbered.
    // seqMod dedups the cross-tick persistent result on the client.
    if (hitBot < 0)
        m_LastShotResult = LastShotResult::MISS;
    m_LastShotSeqMod = static_cast<uint8_t>(m_PlayerState.fireCounter & 0xFFu);
}

// Bot motion: a sinusoid along X around a fixed base. RespawnBot uses PACE_W to
// re-anchor the phase so a respawned bot paces out of its spawn.
static constexpr float PACE_W   = 0.6f;   // angular speed (rad/s)
static constexpr float PACE_AMP = 1.5f;   // amplitude (m), small so bots don't overlap

static void PaceBot(NetPlayerState& s, const DirectX::XMFLOAT3& base,
                    float serverTime, float phase)
{
    const float a = serverTime * PACE_W + phase;
    s.position = { base.x + sinf(a) * PACE_AMP, base.y, base.z };
    s.velocity = { cosf(a) * PACE_AMP * PACE_W, 0.0f, 0.0f };
}

// Dead bots hold still and count down to respawn. Bots never run out of
// reserve ammo. The pace peaks at 0.9 m/s, so the interpolation delay offsets a
// rendered bot by only ~0.056 m, inside the capsule radius; lag-comp rewind
// still runs but isn't needed to land tracking shots at this speed.
void MockServer::UpdateBots()
{
    const float t = static_cast<float>(m_ServerTime);

    for (int i = 0; i < NUM_BOTS; i++)
    {
        Bot& b = m_Bots[i];

        if (b.state.stateFlags & NetStateFlags::IS_DEAD)
        {
            b.respawnTimer -= TICK_DURATION;
            if (b.respawnTimer <= 0.0)
                RespawnBot(b, i);
            b.state.tickId = m_CurrentTick;
            continue;  // no move or fire while dead or on the respawn tick
        }

        PaceBot(b.state, b.base, t, b.phase);
        UpdateBotWeapon(b, i);

        b.state.tickId      = m_CurrentTick;
    }
}

// Bursts of BOT_BURST_TIME separated by BOT_GAP_TIME, at BOT_FIRE_RPM, with an
// auto-reload when the mag empties. The client only reads IS_FIRING and
// IS_RELOADING; its remote state machine paces the fire animation itself.
void MockServer::UpdateBotWeapon(Bot& b, int index)
{
    uint32_t& flags = b.state.stateFlags;

    // Reloading blocks firing.
    if (b.reloadTimer > 0.0)
    {
        flags |= NetStateFlags::IS_RELOADING;   // IS_RELOAD_EMPTY set when it began
        flags &= ~NetStateFlags::IS_FIRING;
        b.reloadTimer -= TICK_DURATION;
        if (b.reloadTimer <= 0.0)
        {
            b.reloadTimer = 0.0;
            b.state.ammo = WeaponConfig::MAG_SIZE;
            flags &= ~(NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY);
            b.firing = false;
            b.burstTimer = BOT_GAP_TIME;
        }
        return;
    }

    b.burstTimer -= TICK_DURATION;

    if (b.firing)
    {
        flags |= NetStateFlags::IS_FIRING;

        b.fireTimer -= TICK_DURATION;
        if (b.fireTimer <= 0.0)
        {
            b.fireTimer += 60.0 / BOT_FIRE_RPM;
            if (b.state.ammo > 0)
            {
                b.state.ammo--;
                b.state.fireCounter++;
                BotFireShot(b, index);
            }
            if (b.state.ammo == 0)
            {
                b.reloadTimer = WeaponConfig::RELOAD_OUT_OF_AMMO_DURATION;
                flags |= NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY;
                flags &= ~NetStateFlags::IS_FIRING;
                b.firing = false;
                return;
            }
        }

        if (b.burstTimer <= 0.0)
        {
            b.firing = false;
            flags &= ~NetStateFlags::IS_FIRING;
            b.burstTimer = BOT_GAP_TIME;
        }
    }
    else
    {
        flags &= ~NetStateFlags::IS_FIRING;
        if (b.burstTimer <= 0.0)
        {
            // New burst; the first shot fires next tick.
            b.firing = true;
            b.fireTimer = 0.0;
            b.burstTimer = BOT_BURST_TIME;
        }
    }
}

void MockServer::RespawnBot(Bot& b, int index)
{
    NetPlayerState& s = b.state;
    s.health = MAX_HEALTH;
    s.position = b.base;
    s.velocity = { 0.0f, 0.0f, 0.0f };

    // Re-anchor the sinusoid at the base now, or the next PaceBot would jump the
    // bot up to PACE_AMP away in one tick.
    b.phase = -static_cast<float>(m_ServerTime) * PACE_W;
    s.stateFlags &= ~(NetStateFlags::IS_DEAD | NetStateFlags::IS_FIRING |
                      NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY);
    s.stateFlags |= NetStateFlags::IS_GROUNDED;

    b.respawnTimer = 0.0;
    b.reloadTimer = 0.0;
    b.fireTimer = 0.0;
    b.firing = false;
    b.burstTimer = BOT_GAP_TIME + 0.2 * index;  // re-stagger
    s.ammo = WeaponConfig::MAG_SIZE;
    s.ammoReserve = WeaponConfig::MAX_RESERVE;
}

// Ids: local player = 0, bot index i = i+1.
void MockServer::RegisterKill(uint8_t killerId, uint8_t victimId)
{
    auto teamOf = [&](uint8_t id) -> uint8_t {
        return (id == 0) ? LOCAL_PLAYER_TEAM : m_Bots[id - 1].team;
    };
    auto killsRef = [&](uint8_t id) -> uint16_t& {
        return (id == 0) ? m_PlayerState.kills : m_Bots[id - 1].state.kills;
    };
    auto deathsRef = [&](uint8_t id) -> uint16_t& {
        return (id == 0) ? m_PlayerState.deaths : m_Bots[id - 1].state.deaths;
    };

    const uint8_t kTeam = teamOf(killerId);
    const uint8_t vTeam = teamOf(victimId);
    killsRef(killerId)++;
    deathsRef(victimId)++;
    if (kTeam == PlayerTeam::RED) m_RedScore++; else m_BlueScore++;

    KillFeedEntry& kf = m_RecentKills[m_KillSeq % KILL_FEED_SIZE];
    kf.killerId   = killerId;
    kf.victimId   = victimId;
    kf.killerTeam = kTeam;
    kf.victimTeam = vTeam;
    m_KillSeq++;
}

void MockServer::DamageBot(int victimIndex, uint8_t dmg, uint8_t killerId)
{
    Bot& b = m_Bots[victimIndex];
    if (b.state.health > dmg)
    {
        b.state.health -= dmg;
        return;
    }

    b.state.health = 0;
    b.state.stateFlags |= NetStateFlags::IS_DEAD;
    b.state.stateFlags &= ~(NetStateFlags::IS_FIRING |
                            NetStateFlags::IS_RELOADING |
                            NetStateFlags::IS_RELOAD_EMPTY);
    b.state.velocity = { 0.0f, 0.0f, 0.0f };
    b.respawnTimer = RESPAWN_TIME;
    b.firing = false;
    b.reloadTimer = 0.0;
    RegisterKill(killerId, static_cast<uint8_t>(victimIndex + 1));
}

// The client handles the death fade and respawn snap from the snapshot.
void MockServer::DamagePlayer(uint8_t dmg, uint8_t killerId)
{
    uint32_t& flags = m_PlayerState.stateFlags;
    if (flags & NetStateFlags::IS_DEAD)
        return;

    if (m_PlayerState.health > dmg)
    {
        m_PlayerState.health -= dmg;
        return;
    }

    m_PlayerState.health = 0;
    flags |= NetStateFlags::IS_DEAD;
    flags &= ~(NetStateFlags::IS_FIRING | NetStateFlags::IS_RELOADING |
               NetStateFlags::IS_RELOAD_EMPTY | NetStateFlags::IS_INSPECTING);
    m_PlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_PlayerRespawnTimer = RESPAWN_TIME;
    m_ReloadTimer = 0.0;
    RegisterKill(killerId, /*victimId=*/0);
}

// Straight along the bot's facing (pitch 0), never aimed. Hits the closest
// live enemy in front of the nearest wall; the facing layout alone produces
// RED/BLUE crossfire and BLUE bots hitting the player.
void MockServer::BotFireShot(const Bot& shooter, int shooterIndex)
{
    const DirectX::XMFLOAT3 eye = {
        shooter.state.position.x,
        shooter.state.position.y + BOT_EYE_HEIGHT,
        shooter.state.position.z
    };
    const float yaw = shooter.state.yaw;
    const DirectX::XMFLOAT3 dir = { sinf(yaw), 0.0f, cosf(yaw) };

    // Static geometry occludes shots. No rewind: bots see live positions.
    float bestDist = 99999.0f;
    if (m_pCollisionWorld)
    {
        for (const auto& col : m_pCollisionWorld->GetColliders())
        {
            float t = 0.0f;
            if (RayAABB(eye, dir, col.aabb.min, col.aabb.max, t) && t < bestDist)
                bestDist = t;
        }
    }

    int  hitBot    = -1;
    bool hitPlayer = false;

    // Same-team bots neither take damage nor block, as in
    // GameServer::RaycastPlayers.
    for (int j = 0; j < NUM_BOTS; j++)
    {
        if (j == shooterIndex) continue;
        const Bot& tb = m_Bots[j];
        if (tb.state.stateFlags & NetStateFlags::IS_DEAD) continue;
        if (tb.team == shooter.team) continue;

        float d = 0.0f;
        if (RayCapsule(eye, dir, tb.state.position, PLAYER_HEIGHT, CAPSULE_RADIUS, d)
            && d < bestDist)
        {
            bestDist = d; hitBot = j; hitPlayer = false;
        }
    }

    // Only enemy bots can hit the local player.
    if (shooter.team != LOCAL_PLAYER_TEAM &&
        (m_PlayerState.stateFlags & NetStateFlags::IS_DEAD) == 0)
    {
        float d = 0.0f;
        if (RayCapsule(eye, dir, m_PlayerState.position, PLAYER_HEIGHT, CAPSULE_RADIUS, d)
            && d < bestDist)
        {
            bestDist = d; hitBot = -1; hitPlayer = true;
        }
    }

    const uint8_t shooterId = static_cast<uint8_t>(shooterIndex + 1);
    if (hitPlayer)
    {
        // Drives the player's damage flash.
        m_PlayerState.hitByPlayerId = shooterId;
        DamagePlayer(BOT_DAMAGE, shooterId);
    }
    else if (hitBot >= 0)
        DamageBot(hitBot, BOT_DAMAGE, shooterId);
}

// The client snaps to this position on the IS_DEAD -> alive edge.
void MockServer::UpdatePlayerRespawn()
{
    m_PlayerRespawnTimer -= TICK_DURATION;
    if (m_PlayerRespawnTimer > 0.0)
        return;

    m_PlayerRespawnTimer = 0.0;
    m_PlayerState.health = MAX_HEALTH;
    m_PlayerState.position = m_PlayerSpawnPos;
    m_PlayerState.yaw      = m_PlayerSpawnYaw;
    m_PlayerState.velocity = { 0.0f, 0.0f, 0.0f };
    m_PlayerState.stateFlags &= ~(NetStateFlags::IS_DEAD | NetStateFlags::IS_FIRING |
                                  NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY |
                                  NetStateFlags::IS_INSPECTING);
    m_PlayerState.stateFlags |= NetStateFlags::IS_GROUNDED;
    m_PlayerState.ammo = WeaponConfig::MAG_SIZE;
    m_PlayerState.ammoReserve = WeaponConfig::MAX_RESERVE;
    m_ReloadTimer = 0.0;
    m_FireTimer = 0.0;
    m_PrevButtons = 0;  // reset edge detection across respawn
    // No stale hitmarker after revival.
    m_LastShotResult = LastShotResult::MISS;
    m_LastShotSeqMod = 0;
    // shotKick never decays, so pre-death recoil would otherwise skew aim.
    m_PlayerRecoil = RecoilMath::RecoilState{};
}

// Mirrors GameServer::GetRewoundPosition. History for tick N is written at the
// end of tick N, so the current tick's position is the live state.
bool MockServer::GetRewoundBotPosition(const Bot& bot, uint32_t viewTick,
                                       float viewFrac,
                                       DirectX::XMFLOAT3& outPos) const
{
    // 0 = no data; >= current tick = no lag. Either way, the live position
    // (callers skip bots that are dead now).
    if (viewTick == 0 || viewTick >= m_CurrentTick)
    {
        outPos = bot.state.position;
        return true;
    }

    const BotHistoryEntry& a = bot.history[viewTick % BOT_HISTORY_SIZE];
    if (a.tick != viewTick)  // older than the buffer / never written
    {
        outPos = bot.state.position;
        return true;
    }
    if (!a.alive)
        return false;  // the client saw a dead bot

    outPos = a.position;
    if (viewFrac <= 0.0f) return true;

    // B is viewTick+1's entry, or the live position if viewTick+1 is the
    // current tick (history not yet written).
    DirectX::XMFLOAT3 posB{};
    bool haveB = false;
    if (viewTick + 1 == m_CurrentTick)
    {
        posB = bot.state.position;
        haveB = true;
    }
    else
    {
        const BotHistoryEntry& b = bot.history[(viewTick + 1) % BOT_HISTORY_SIZE];
        if (b.tick == viewTick + 1 && b.alive)
        {
            posB = b.position;
            haveB = true;
        }
    }
    if (!haveB) return true;

    // Don't lerp across a respawn teleport; the midpoint never existed.
    const float dx = posB.x - outPos.x;
    const float dy = posB.y - outPos.y;
    const float dz = posB.z - outPos.z;
    if (dx * dx + dy * dy + dz * dz >
        REWIND_TELEPORT_GUARD * REWIND_TELEPORT_GUARD)
        return true;

    outPos.x += dx * viewFrac;
    outPos.y += dy * viewFrac;
    outPos.z += dz * viewFrac;
    return true;
}

void MockServer::BroadcastSnapshot()
{
    if (!m_pNetwork) return;

    Snapshot snapshot = {};
    snapshot.tickId = m_CurrentTick;
    snapshot.serverTime = m_ServerTime;
    snapshot.localPlayer = m_PlayerState;
    snapshot.localPlayerId = 0;
    snapshot.localPlayerTeam = LOCAL_PLAYER_TEAM;
    // The recipient's own latest shot, for the hitmarker.
    snapshot.lastShotResult = m_LastShotResult;
    snapshot.lastShotSeqMod = m_LastShotSeqMod;

    snapshot.matchState         = m_MatchState;
    snapshot.winningTeam        = m_WinningTeam;
    snapshot.redScore           = m_RedScore;
    snapshot.blueScore          = m_BlueScore;
    snapshot.matchTimeRemaining = static_cast<float>(m_MatchTimeRemaining);
    snapshot.latestKillSeq      = m_KillSeq;
    for (int k = 0; k < KILL_FEED_SIZE; ++k)
        snapshot.recentKills[k] = m_RecentKills[k];

    // NUM_BOTS == MAX_PLAYERS - 1, so remotePlayers[] holds them exactly.
    for (int i = 0; i < NUM_BOTS; i++)
    {
        snapshot.remotePlayers[i].playerId = static_cast<uint8_t>(i + 1);
        snapshot.remotePlayers[i].teamId   = m_Bots[i].team;
        snapshot.remotePlayers[i].state    = m_Bots[i].state;
    }
    snapshot.remotePlayerCount = static_cast<uint8_t>(NUM_BOTS);

    m_pNetwork->SendSnapshot(snapshot);
}

