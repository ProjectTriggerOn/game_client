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

// Fixed client->server send rate, decoupled from frame rate. Must stay >= the
// 32Hz server tick (the server consumes one input per tick); 60Hz gives ~2x
// margin and matches the common vsync default, while capping high-fps clients.
static constexpr double SEND_RATE_HZ  = 60.0;
static constexpr double SEND_INTERVAL = 1.0 / SEND_RATE_HZ;

// RELOAD/INSPECT are single-frame client edges (KeyLogger_IsTrigger); they must
// be OR-accumulated between throttled sends so one is never dropped. FIRE/ADS/
// SPRINT are held (level) and JUMP is sticky, so those use the latest frame.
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

    // 1. Sample + build EVERY frame so client-side prediction (which reads
    //    GetLastInputCmd() on its own fixed 32Hz tick) always sees fresh input,
    //    and so one-shot triggers on non-send frames are not missed.
    SampleInput();
    m_LastCmd = BuildInputCmd();

    // 2. OR-accumulate one-shot edges so the throttled send below never drops a
    //    RELOAD/INSPECT that landed on a non-send frame.
    m_PendingEdges |= (m_LastCmd.buttons & EDGE_BUTTONS);

    // 3. Throttle the SEND to a fixed rate, decoupled from frame rate — a high-fps
    //    client must not flood the server. Prediction/history/client-tick are
    //    already fixed 32Hz, so this leaves them (and reconciliation) untouched.
    m_SendAccumulator += deltaTime;
    if (m_SendAccumulator < SEND_INTERVAL)
        return;
    // Carry the remainder for steady cadence; drop the backlog after a big hitch
    // so we never burst more than one cmd per frame.
    m_SendAccumulator = (m_SendAccumulator > SEND_INTERVAL * 2.0)
        ? 0.0 : (m_SendAccumulator - SEND_INTERVAL);

    // 4. Send the latest cmd with the accumulated edges folded in.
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
    // ========================================================================
    // Camera Angles (from PlayerCamFps) — always sampled so a paused player's
    // aim direction stays where they left it (camera doesn't move while paused).
    // ========================================================================
    DirectX::XMFLOAT3 camFront = PlayerCamFps_GetFront();
    m_Yaw   = atan2f(camFront.x, camFront.z);
    m_Pitch = asinf(camFront.y);

    // No movement or buttons while paused, in a menu or outside the game scene;
    // the tick and aim are still reported.
    m_MoveAxisX = 0.0f;
    m_MoveAxisY = 0.0f;
    m_Buttons   = InputButtons::NONE;

    // Also neutralize input while a masked scene transition is up (loading
    // curtain): after the swap the scene is SCENE_GAME / PLAY, so without this the
    // player would move/fire behind the black curtain.
    if (!Game_IsGameplayActive() || Game_IsPlayerInputLocked() || SceneTransition_IsActive())
    {
        m_JumpPending = false;  // drop sticky jump while paused / locked / transitioning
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
