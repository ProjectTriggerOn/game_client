#include "remote_player.h"
#include "reticle.h"
#include "shader_3d_ani.h"
#include "direct3d.h"
#include <cmath>
#include <algorithm>

using namespace DirectX;

RemotePlayer g_RemotePlayers[MAX_PLAYERS];
bool g_RemotePlayerActive[MAX_PLAYERS] = {};

namespace
{
    // Placeholder character colours, so the teams stay apart without the models.
    const XMFLOAT4 kRedPlaceholderColor  = { 0.85f, 0.22f, 0.20f, 1.0f };
    const XMFLOAT4 kBluePlaceholderColor = { 0.22f, 0.42f, 0.90f, 1.0f };
}

RemotePlayer::RemotePlayer()
    : m_InterpolationDelay(INTERPOLATION_DELAY)
    , m_MaxExtrapolationTime(MAX_EXTRAPOLATION_TIME)
    , m_RenderPosition{ 0.0f, 0.0f, 0.0f }
    , m_Velocity{ 0.0f, 0.0f, 0.0f }
    , m_Yaw(0.0f)
    , m_Pitch(0.0f)
    , m_StateFlags(0)
    , m_SyncMode("INIT")
    , m_LerpFactor(0.0f)
    , m_LastRenderTime(0.0)
    , m_StuckFrameCount(0)
    , m_LastRenderPosition{ 0.0f, 0.0f, 0.0f }
    , m_IsStuck(false)
    , m_IsActive(false)
    , m_TeamId(PlayerTeam::RED)
    , m_Height(1.6f)
    , m_ModelFront{ 0.0f, 0.0f, 1.0f }
    , m_Model(nullptr)
    , m_Animator(nullptr)
    , m_StateMachine(nullptr)
    , m_WeaponModel(nullptr)
    , m_ReticleModel(nullptr)
    , m_ReticleCenter({ 0.0f, 0.0f, 0.0f })
{
}

RemotePlayer::~RemotePlayer()
{
    Finalize();
}

void RemotePlayer::Initialize(const XMFLOAT3& position)
{
    m_RenderPosition = position;
    m_Velocity = { 0.0f, 0.0f, 0.0f };
    m_Yaw = 0.0f;
    m_Pitch = 0.0f;
    m_StateFlags = NetStateFlags::IS_GROUNDED;
    m_Height = 1.6f;
    m_ModelFront = { 0.0f, 0.0f, 1.0f };
    m_IsActive = true;
    m_SyncMode = "INIT";
    m_SnapshotBuffer.clear();
    
    const char* modelPath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/lpsp_tpc_blue_003.fbx"
        : "resource/model/lpsp_tpc_red_004.fbx";
    m_Model = ModelAni_Load(modelPath);

    if (m_Model)
    {
        m_Animator = new Animator();
        m_Animator->Init(m_Model);
    }

    const char* weaponPath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/m4_003.fbx"
        : "resource/model/ak_002.fbx";
    m_WeaponModel = ModelLoad(weaponPath, 1.0f);
    if (!m_WeaponModel) m_WeaponModel = ModelCreatePlaceholder(weaponPath);

    const char* reticlePath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/m4_003_reticle.fbx"
        : "resource/model/ak_002_reticle.fbx";
    m_ReticleModel = ModelLoad(reticlePath, 1.0f);
    Reticle_Initialize();
    m_ReticleCenter = Reticle_GetCenter(m_ReticleModel);

    m_StateMachine = new RemotePlayerStateMachine();
}

void RemotePlayer::Finalize()
{
    m_IsActive = false;
    m_SnapshotBuffer.clear();
    
    if (m_StateMachine)
    {
        delete m_StateMachine;
        m_StateMachine = nullptr;
    }
    
    if (m_Animator)
    {
        delete m_Animator;
        m_Animator = nullptr;
    }
    
    if (m_Model)
    {
        ModelAni_Release(m_Model);
        m_Model = nullptr;
    }

    if (m_WeaponModel)
    {
        ModelRelease(m_WeaponModel);
        m_WeaponModel = nullptr;
    }

    if (m_ReticleModel)
    {
        ModelRelease(m_ReticleModel);
        m_ReticleModel = nullptr;
    }
}

void RemotePlayer::SetTeam(uint8_t teamId)
{
    if (teamId == m_TeamId) return;
    m_TeamId = teamId;

    if (m_Animator)
    {
        delete m_Animator;
        m_Animator = nullptr;
    }
    if (m_Model)
    {
        ModelAni_Release(m_Model);
        m_Model = nullptr;
    }

    const char* modelPath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/lpsp_tpc_blue_003.fbx"
        : "resource/model/lpsp_tpc_red_004.fbx";
    m_Model = ModelAni_Load(modelPath);

    if (m_Model)
    {
        m_Animator = new Animator();
        m_Animator->Init(m_Model);
    }

    if (m_WeaponModel)
    {
        ModelRelease(m_WeaponModel);
        m_WeaponModel = nullptr;
    }
    if (m_ReticleModel)
    {
        ModelRelease(m_ReticleModel);
        m_ReticleModel = nullptr;
    }
    const char* weaponPath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/m4_003.fbx"
        : "resource/model/ak_002.fbx";
    m_WeaponModel = ModelLoad(weaponPath, 1.0f);
    if (!m_WeaponModel) m_WeaponModel = ModelCreatePlaceholder(weaponPath);

    const char* reticlePath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/m4_003_reticle.fbx"
        : "resource/model/ak_002_reticle.fbx";
    m_ReticleModel = ModelLoad(reticlePath, 1.0f);
    Reticle_Initialize();
    m_ReticleCenter = Reticle_GetCenter(m_ReticleModel);
}

void RemotePlayer::PushSnapshot(const NetPlayerState& state, double currentTime)
{
    RemoteSnapshot snapshot;
    snapshot.state = state;
    snapshot.receiveTime = currentTime;
    
    m_SnapshotBuffer.push_back(snapshot);
    
    while (m_SnapshotBuffer.size() > MAX_BUFFER_SIZE)
    {
        m_SnapshotBuffer.erase(m_SnapshotBuffer.begin());
    }
}

void RemotePlayer::Update(double elapsed_time, double currentTime)
{
    if (!m_IsActive) return;
    
    double renderTime = currentTime - m_InterpolationDelay;
    m_LastRenderTime = renderTime;  // debug readout
    
    // For stuck detection
    DirectX::XMFLOAT3 prevPos = m_RenderPosition;
    
    if (m_SnapshotBuffer.empty())
    {
        m_SyncMode = "NODATA";
        m_LerpFactor = 0.0f;
        return;
    }
    
    // Find adjacent snapshots with snap[i].time <= renderTime < snap[i+1].time.
    int fromIdx = -1;
    int toIdx = -1;
    
    for (size_t i = 0; i + 1 < m_SnapshotBuffer.size(); ++i)
    {
        double t0 = m_SnapshotBuffer[i].receiveTime;
        double t1 = m_SnapshotBuffer[i + 1].receiveTime;
        
        if (t0 >= t1) continue;  // out of order or duplicate
        
        if (t0 <= renderTime && renderTime < t1)
        {
            fromIdx = static_cast<int>(i);
            toIdx = static_cast<int>(i + 1);
            break;
        }
    }
    
    if (fromIdx >= 0 && toIdx >= 0)
    {
        m_SyncMode = "INTERP";
        InterpolateBetween(m_SnapshotBuffer[fromIdx], m_SnapshotBuffer[toIdx], renderTime);
    }
    else
    {
        const RemoteSnapshot& oldest = m_SnapshotBuffer.front();
        const RemoteSnapshot& newest = m_SnapshotBuffer.back();
        
        if (renderTime < oldest.receiveTime)
        {
            // renderTime is before every buffered snapshot
            m_SyncMode = "WAIT";
            m_RenderPosition = oldest.state.position;
            m_Velocity = oldest.state.velocity;
            m_Yaw = oldest.state.yaw;
            m_Pitch = oldest.state.pitch;
            m_StateFlags = oldest.state.stateFlags;
            m_LerpFactor = 0.0f;
        }
        else if (renderTime >= newest.receiveTime)
        {
            double timeSinceNewest = renderTime - newest.receiveTime;
            
            if (timeSinceNewest < m_MaxExtrapolationTime)
            {
                m_SyncMode = "EXTRAP";
                ExtrapolateFrom(newest, timeSinceNewest);
            }
            else
            {
                m_SyncMode = "SNAP";
                m_RenderPosition = newest.state.position;
                m_Velocity = newest.state.velocity;
                m_Yaw = newest.state.yaw;
                m_Pitch = newest.state.pitch;
                m_StateFlags = newest.state.stateFlags;
                m_LerpFactor = 1.0f;
            }
        }
    }
    
    // Stuck: position unchanged for 3+ frames while moving.
    float velMag = sqrtf(m_Velocity.x * m_Velocity.x + m_Velocity.z * m_Velocity.z);
    bool posChanged = (prevPos.x != m_RenderPosition.x || 
                       prevPos.y != m_RenderPosition.y || 
                       prevPos.z != m_RenderPosition.z);
    
    if (!posChanged && velMag > 0.1f)
    {
        m_StuckFrameCount++;
        if (m_StuckFrameCount >= 3)
        {
            m_IsStuck = true;
        }
    }
    else
    {
        m_StuckFrameCount = 0;
        m_IsStuck = false;
    }
    m_LastRenderPosition = m_RenderPosition;
    
    m_ModelFront.x = sinf(m_Yaw);
    m_ModelFront.y = 0.0f;
    m_ModelFront.z = cosf(m_Yaw);
    
    bool isGrounded = (m_StateFlags & NetStateFlags::IS_GROUNDED) != 0;
    if (m_StateMachine)
    {
        m_StateMachine->DeriveStateFromVelocity(
            m_Velocity.x, m_Velocity.z, m_Velocity.y, isGrounded, m_Yaw
        );
        
        if (m_StateFlags & NetStateFlags::IS_RELOADING)
        {
            if (m_StateFlags & NetStateFlags::IS_RELOAD_EMPTY)
                m_StateMachine->SetWeaponState(RemoteWeaponState::RELOAD_EMPTY);
            else
                m_StateMachine->SetWeaponState(RemoteWeaponState::RELOAD);
        }
        else if (m_StateFlags & NetStateFlags::IS_FIRING)
        {
            m_StateMachine->SetWeaponState(RemoteWeaponState::FIRING);
        }
        else
        {
            m_StateMachine->SetWeaponState(RemoteWeaponState::NONE);
        }
        
        m_StateMachine->Update(elapsed_time, m_Animator);
    }
    
    // Drop old snapshots, keeping at least 3 as interpolation margin.
    while (m_SnapshotBuffer.size() > 3 && 
           m_SnapshotBuffer.front().receiveTime < renderTime - 0.5)
    {
        m_SnapshotBuffer.erase(m_SnapshotBuffer.begin());
    }
}

void RemotePlayer::InterpolateBetween(const RemoteSnapshot& a, const RemoteSnapshot& b, double renderTime)
{
    // Respawn/teleport guard. A respawn moves the player and clears IS_DEAD in
    // the same snapshot; lerping across it would slide the model across the map
    // as it reappears. Snap to 'b' when IS_DEAD differs (the reliable trigger,
    // and the only one for mock bots that respawn ~1.5 m away) or when the
    // displacement exceeds what is plausible for the pair's time gap.
    const bool aDead = (a.state.stateFlags & NetStateFlags::IS_DEAD) != 0;
    const bool bDead = (b.state.stateFlags & NetStateFlags::IS_DEAD) != 0;

    const float dx = b.state.position.x - a.state.position.x;
    const float dy = b.state.position.y - a.state.position.y;
    const float dz = b.state.position.z - a.state.position.z;
    const float jumpSq = dx * dx + dy * dy + dz * dz;

    // Well above run speed (8 m/s) plus jump/fall headroom, and scaled by the
    // gap so a fast player across a few dropped snapshots still lerps.
    const double gap = b.receiveTime - a.receiveTime;
    const float maxStep = 14.0f * static_cast<float>(gap > 0.0 ? gap : 0.0) + 0.5f;

    if (aDead != bDead || jumpSq > maxStep * maxStep)
    {
        m_RenderPosition = b.state.position;
        m_Velocity       = b.state.velocity;
        m_Yaw            = b.state.yaw;
        m_Pitch          = b.state.pitch;
        m_StateFlags     = b.state.stateFlags;
        m_LerpFactor     = 1.0f;
        return;
    }

    double duration = b.receiveTime - a.receiveTime;
    if (duration <= 0.0) duration = 0.001;
    
    float t = static_cast<float>((renderTime - a.receiveTime) / duration);
    t = std::max(0.0f, std::min(1.0f, t));
    m_LerpFactor = t;  // debug readout
    
    m_RenderPosition.x = a.state.position.x + (b.state.position.x - a.state.position.x) * t;
    m_RenderPosition.y = a.state.position.y + (b.state.position.y - a.state.position.y) * t;
    m_RenderPosition.z = a.state.position.z + (b.state.position.z - a.state.position.z) * t;
    
    // Velocity drives the animation state.
    m_Velocity.x = a.state.velocity.x + (b.state.velocity.x - a.state.velocity.x) * t;
    m_Velocity.y = a.state.velocity.y + (b.state.velocity.y - a.state.velocity.y) * t;
    m_Velocity.z = a.state.velocity.z + (b.state.velocity.z - a.state.velocity.z) * t;
    
    // Shortest path for yaw, or the model spins at the +-PI wrap.
    float yawDiff = b.state.yaw - a.state.yaw;
    if (yawDiff > XM_PI)       yawDiff -= XM_2PI;
    else if (yawDiff < -XM_PI) yawDiff += XM_2PI;
    m_Yaw = a.state.yaw + yawDiff * t;

    m_Pitch = a.state.pitch + (b.state.pitch - a.state.pitch) * t;
    
    m_StateFlags = b.state.stateFlags;
}

void RemotePlayer::ExtrapolateFrom(const RemoteSnapshot& latest, double dt)
{
    float fdt = static_cast<float>(dt);
    
    m_RenderPosition.x = latest.state.position.x + latest.state.velocity.x * fdt;
    m_RenderPosition.y = latest.state.position.y + latest.state.velocity.y * fdt;
    m_RenderPosition.z = latest.state.position.z + latest.state.velocity.z * fdt;
    
    m_Velocity = latest.state.velocity;
    m_Yaw = latest.state.yaw;
    m_Pitch = latest.state.pitch;
    m_StateFlags = latest.state.stateFlags;
}

void RemotePlayer::Draw()
{
    if (!m_IsActive || !m_Model) return;
    if (m_StateFlags & NetStateFlags::IS_DEAD) return;

    XMMATRIX rotation = XMMatrixRotationY(m_Yaw + XM_PI);
    XMMATRIX translation = XMMatrixTranslation(
        m_RenderPosition.x,
        m_RenderPosition.y,
        m_RenderPosition.z
    );
    XMMATRIX world = rotation * translation;

    // Without the character model, a box of its size keeps the player visible.
    if (!m_Model->AiScene)
    {
        ModelAni_DrawPlaceholder(m_Model, world,
            (m_TeamId == PlayerTeam::BLUE) ? kBluePlaceholderColor : kRedPlaceholderColor);
        return;
    }

    if (m_Animator)
    {
        ModelAni_Draw(m_Model, world, m_Animator, true);

        // Weapon attachment via "weapon" bone
        if (m_WeaponModel && m_Model->BoneMapping.count("weapon"))
        {
            int boneIdx = m_Model->BoneMapping.at("weapon");
            XMMATRIX weaponBone = XMLoadFloat4x4(&m_Animator->GetBoneGlobalMatrix(boneIdx));

            XMMATRIX preRot  = XMMatrixRotationX(XMConvertToRadians(90.0f));
            XMMATRIX postRot = XMMatrixRotationX(XMConvertToRadians(90.0f));

            // Per-weapon offset (RED=ak, BLUE=m4)
            XMMATRIX offset = (m_TeamId == PlayerTeam::BLUE)
                ? XMMatrixTranslation(0.0f, 0.0f, 0.03f)   // m4
                : XMMatrixTranslation(0.0f, 0.0f, 0.07f);  // ak

            XMMATRIX weaponWorld = offset * postRot * weaponBone * preRot * world;
            ModelDraw(m_WeaponModel, weaponWorld);

            // Drawn unlit so the red dot stays bright regardless of lighting.
            if (m_ReticleModel)
            {
                Reticle_Draw(m_ReticleModel, m_ReticleCenter, weaponWorld);
            }
        }
    }
}

XMFLOAT3 RemotePlayer::GetEyePosition() const
{
    XMFLOAT3 eyePos = m_RenderPosition;
    eyePos.y += m_Height * 0.85f;
    return eyePos;
}

std::string RemotePlayer::GetPlayerStateString() const
{
    if (m_StateMachine)
        return m_StateMachine->GetPlayerStateString();
    return "N/A";
}

std::string RemotePlayer::GetWeaponStateString() const
{
    if (m_StateMachine)
        return m_StateMachine->GetWeaponStateString();
    return "N/A";
}

std::string RemotePlayer::GetMoveDirectionString() const
{
    if (m_StateMachine)
        return m_StateMachine->GetMoveDirectionString();
    return "N/A";
}

double RemotePlayer::GetOldestSnapshotTime() const
{
    if (m_SnapshotBuffer.empty()) return 0.0;
    return m_SnapshotBuffer.front().receiveTime;
}

double RemotePlayer::GetNewestSnapshotTime() const
{
    if (m_SnapshotBuffer.empty()) return 0.0;
    return m_SnapshotBuffer.back().receiveTime;
}
