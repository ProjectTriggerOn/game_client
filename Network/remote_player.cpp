//=============================================================================
// remote_player.cpp
//
// RemotePlayer: renders the state sampled from its RemoteTimeline at the
// frame's render tick.
//=============================================================================

#include "remote_player.h"
#include "reticle.h"
#include "shader_3d_ani.h"
#include "direct3d.h"
#include <cmath>
#include <algorithm>

using namespace DirectX;

RemotePlayer g_RemotePlayers[MAX_PLAYERS];
bool g_RemotePlayerActive[MAX_PLAYERS] = {};

RemotePlayer::RemotePlayer()
    : m_RenderPosition{ 0.0f, 0.0f, 0.0f }
    , m_Velocity{ 0.0f, 0.0f, 0.0f }
    , m_Yaw(0.0f)
    , m_Pitch(0.0f)
    , m_StateFlags(0)
    , m_SyncMode("INIT")
    , m_LastRenderTick(0.0)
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
    m_Timeline.Reset();
    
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
    m_Timeline.Reset();
    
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

    const char* reticlePath = (m_TeamId == PlayerTeam::BLUE)
        ? "resource/model/m4_003_reticle.fbx"
        : "resource/model/ak_002_reticle.fbx";
    m_ReticleModel = ModelLoad(reticlePath, 1.0f);
    Reticle_Initialize();
    m_ReticleCenter = Reticle_GetCenter(m_ReticleModel);
}

//-----------------------------------------------------------------------------
// PushState / ResetTimeline
//-----------------------------------------------------------------------------
void RemotePlayer::PushState(uint32_t serverTick, const RemotePlayerState& state)
{
    m_Timeline.Push(serverTick, state);
}

void RemotePlayer::ResetTimeline()
{
    m_Timeline.Reset();
    m_SyncMode = "NODATA";
}

//-----------------------------------------------------------------------------
// ApplyState - copy a sampled state into the render fields
//-----------------------------------------------------------------------------
void RemotePlayer::ApplyState(const RemotePlayerState& s)
{
    m_RenderPosition = { s.position.x, s.position.y, s.position.z };
    m_Velocity = { s.velocity.x, s.velocity.y, s.velocity.z };
    m_Yaw = s.yaw;
    m_Pitch = s.pitch;
    m_StateFlags = s.flags;
}

//-----------------------------------------------------------------------------
// Update - sample the timeline at the render tick (called every frame)
//-----------------------------------------------------------------------------
void RemotePlayer::Update(double elapsed_time, double renderTick)
{
    if (!m_IsActive) return;
    m_LastRenderTick = renderTick;

    RemotePlayerState sampled{};
    bool extrapolated = false;
    if (!m_Timeline.Sample(renderTick, sampled, extrapolated))
    {
        m_SyncMode = "NODATA";
        return;
    }
    m_SyncMode = extrapolated ? "EXTRAP" : "INTERP";
    ApplyState(sampled);

    // Update model facing direction
    m_ModelFront.x = sinf(m_Yaw);
    m_ModelFront.y = 0.0f;
    m_ModelFront.z = cosf(m_Yaw);

    // Update state machine based on velocity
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
