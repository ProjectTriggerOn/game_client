// The only place that reads the keyboard and mouse for gameplay.

#include "input_producer.h"
#include "debug_log.h"
#include "game.h"
#include "scene.h"
#include "i_network.h"
#include "key_logger.h"
#include "ms_logger.h"
#include "player_cam_fps.h"

InputProducer* g_pInputProducer = nullptr;

// Must stay at or above the 32 Hz server tick, which consumes one input per
// tick. 60 Hz leaves about 2x margin.
static constexpr double SEND_RATE_HZ  = 60.0;
static constexpr double SEND_INTERVAL = 1.0 / SEND_RATE_HZ;

// Single-frame edges, OR-ed together between sends so none is dropped. Held
// buttons and the sticky JUMP just use the latest frame.
static constexpr uint32_t EDGE_BUTTONS = InputButtons::RELOAD | InputButtons::INSPECT;

InputProducer::InputProducer()
    : m_pNetwork(nullptr)
    , m_TargetTick(0)
    , m_MoveAxisX(0.0f)
    , m_MoveAxisY(0.0f)
    , m_Yaw(0.0f)
    , m_Pitch(0.0f)
    , m_Buttons(InputButtons::NONE)
    , m_SendAccumulator(0.0)
    , m_PendingEdges(0)
    , m_JumpPending(false)
    , m_LastCmd{}
{
}

void InputProducer::Initialize(INetwork* pNetwork)
{
    m_pNetwork = pNetwork;
    m_TargetTick = 0;
    m_MoveAxisX = 0.0f;
    m_MoveAxisY = 0.0f;
    m_Yaw = 0.0f;
    m_Pitch = 0.0f;
    m_Buttons = InputButtons::NONE;
    m_SendAccumulator = 0.0;
    m_PendingEdges = 0;
    m_JumpPending = false;
    m_LastCmd = {};
    m_LastServerState = {};
    m_HasServerState = false;
}

void InputProducer::Finalize()
{
    m_pNetwork = nullptr;
}

void InputProducer::Update(double deltaTime)
{
    if (!m_pNetwork) return;

    // Every frame, so prediction (on its own 32 Hz tick) always sees fresh
    // input and triggers on non-send frames aren't missed.
    SampleInput();
    m_LastCmd = BuildInputCmd();

    m_PendingEdges |= (m_LastCmd.buttons & EDGE_BUTTONS);

    m_SendAccumulator += deltaTime;
    if (m_SendAccumulator < SEND_INTERVAL)
        return;
    // Keep the remainder for a steady cadence, but drop the backlog after a
    // hitch so there is never more than one send per frame.
    m_SendAccumulator = (m_SendAccumulator > SEND_INTERVAL * 2.0)
        ? 0.0 : (m_SendAccumulator - SEND_INTERVAL);

    InputCmd cmd = m_LastCmd;
    cmd.buttons = (cmd.buttons & ~EDGE_BUTTONS) | m_PendingEdges;
    m_PendingEdges = 0;
    m_pNetwork->SendInputCmd(cmd);

    // Jump trace: SPACE_TRIG -> SENT (one or more) -> CONSUMED_BY_SERVER ->
    // LOCAL_PREDICT_JUMP.
    if (DebugLog_IsEnabled() && DebugLog_LogJumpEvents() &&
        (cmd.buttons & InputButtons::JUMP))
    {
        DebugLog_Printf("JUMP",
            "SENT targetTick=%u cmdTick=%u buttons=0x%02X JumpPending=%d",
            m_TargetTick, cmd.tickId, cmd.buttons, (int)m_JumpPending);
    }

    // Clear the sticky jump only once the server shows us airborne, so frame
    // and tick timing can't lose it.
    if (m_JumpPending && m_HasServerState)
    {
        if ((m_LastServerState.stateFlags & NetStateFlags::IS_JUMPING) ||
            !(m_LastServerState.stateFlags & NetStateFlags::IS_GROUNDED))
        {
            m_JumpPending = false;
            if (DebugLog_IsEnabled() && DebugLog_LogJumpEvents())
            {
                DebugLog_Printf("JUMP",
                    "CONSUMED_BY_SERVER targetTick=%u serverFlags=0x%X",
                    m_TargetTick, m_LastServerState.stateFlags);
            }
        }
    }

    // Increment target tick for next frame
    // (Server will process commands in order)
    m_TargetTick++;
}

void InputProducer::SampleInput()
{
    // Sampled even while paused, so aim stays put. Raw angles, not the rendered
    // front: the server adds its own recoil punch, so sending the punched view
    // would apply it twice.
    m_Yaw   = PlayerCamFps_GetRawYaw();
    m_Pitch = PlayerCamFps_GetRawPitch();

    // No movement or buttons while paused, in a menu or outside the game scene;
    // the tick and aim are still reported.
    m_MoveAxisX = 0.0f;
    m_MoveAxisY = 0.0f;
    m_Buttons   = InputButtons::NONE;

    // Also neutralize input while a masked scene transition is up (loading
    // curtain): after the swap the scene is SCENE_GAME / PLAY, so without this the
    // player would move/fire behind the black curtain.
    // Game_IsMatchFrozen covers the non-live match phases (waiting for players,
    // the pre-match countdown, the result screen): the server ignores movement
    // and fire there, so predicting them locally would only produce three
    // seconds of rubber-banding.
    if (!Game_IsGameplayActive() || Game_IsPlayerInputLocked() ||
        SceneTransition_IsActive() || Game_IsMatchFrozen())
    {
        m_JumpPending = false;
        return;
    }

    if (KeyLogger_IsPressed(KK_W)) m_MoveAxisY += 1.0f;
    if (KeyLogger_IsPressed(KK_S)) m_MoveAxisY -= 1.0f;
    if (KeyLogger_IsPressed(KK_D)) m_MoveAxisX += 1.0f;
    if (KeyLogger_IsPressed(KK_A)) m_MoveAxisX -= 1.0f;

    // Sticky until the server consumes it.
    if (KeyLogger_IsTrigger(KK_SPACE))
    {
        m_JumpPending = true;
        if (DebugLog_IsEnabled() && DebugLog_LogJumpEvents())
        {
            DebugLog_Printf("JUMP", "SPACE_TRIG targetTick=%u", m_TargetTick);
        }
    }
    if (m_JumpPending)
    {
        m_Buttons |= InputButtons::JUMP;
    }
    
    if (isButtonDown(MBT_LEFT))
        m_Buttons |= InputButtons::FIRE;
    
    if (isButtonDown(MBT_RIGHT))
        m_Buttons |= InputButtons::ADS;
    
    if (KeyLogger_IsTrigger(KK_R))
        m_Buttons |= InputButtons::RELOAD;
    
    if (KeyLogger_IsTrigger(KK_E))
        m_Buttons |= InputButtons::INSPECT;
    
    if (KeyLogger_IsPressed(KK_LEFTSHIFT))
        m_Buttons |= InputButtons::SPRINT;
}

InputCmd InputProducer::BuildInputCmd() const
{
    InputCmd cmd{};
    // Same tick domain as PlayerFps's input history. The server echoes it as
    // lastProcessedInputTick so the client can find the entry to resimulate.
    cmd.tickId = Game_GetClientTick();
    cmd.moveAxisX = m_MoveAxisX;
    cmd.moveAxisY = m_MoveAxisY;
    cmd.yaw = m_Yaw;
    cmd.pitch = m_Pitch;
    cmd.buttons = m_Buttons;
    // Lag compensation: the (fractional) server tick on screen, since remote
    // players render behind. The server rewinds hitboxes to it when this cmd
    // fires; viewTick 0 means no rewind.
    Game_GetViewTick(cmd.viewTick, cmd.viewTickFrac);
    return cmd;
}
