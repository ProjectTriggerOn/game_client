//=============================================================================
// input_producer.cpp
//
// The only place that reads the keyboard and mouse for gameplay.
//=============================================================================

#include "input_producer.h"
#include "game.h"
#include "key_logger.h"
#include "ms_logger.h"
#include "player_cam_fps.h"
#include "scene.h"

InputProducer* g_pInputProducer = nullptr;

net::FrameInput InputProducer::Sample() const
{
    net::FrameInput in{};

    // Raw aim angles, NOT the rendered front: the front carries the recoil
    // punch, and the sim applies the recoil state itself - feeding it punched
    // angles would apply it twice. Always sampled, so a paused player's aim
    // stays where they left it.
    in.yaw   = PlayerCamFps_GetRawYaw();
    in.pitch = PlayerCamFps_GetRawPitch();

    // The loading curtain is a masked scene transition: after the swap the
    // scene is already SCENE_GAME / PLAY, so without this check the player
    // would move and fire behind it.
    if (!Game_IsGameplayActive() || Game_IsPlayerInputLocked() ||
        SceneTransition_IsActive())
    {
        in.neutral = true;
        return in;
    }

    if (KeyLogger_IsPressed(KK_W)) in.moveY += 1.0f;
    if (KeyLogger_IsPressed(KK_S)) in.moveY -= 1.0f;
    if (KeyLogger_IsPressed(KK_D)) in.moveX += 1.0f;
    if (KeyLogger_IsPressed(KK_A)) in.moveX -= 1.0f;

    // held is the level this frame; triggered catches a press that was also
    // released within the frame, which the level alone would miss.
    if (KeyLogger_IsPressed(KK_SPACE))     in.held |= InputButtons::JUMP;
    if (isButtonDown(MBT_LEFT))            in.held |= InputButtons::FIRE;
    if (isButtonDown(MBT_RIGHT))           in.held |= InputButtons::ADS;
    if (KeyLogger_IsPressed(KK_R))         in.held |= InputButtons::RELOAD;
    if (KeyLogger_IsPressed(KK_E))         in.held |= InputButtons::INSPECT;
    if (KeyLogger_IsPressed(KK_LEFTSHIFT)) in.held |= InputButtons::SPRINT;

    if (KeyLogger_IsTrigger(KK_SPACE))     in.triggered |= InputButtons::JUMP;
    if (MSLogger_IsTrigger(MBT_LEFT))      in.triggered |= InputButtons::FIRE;
    if (MSLogger_IsTrigger(MBT_RIGHT))     in.triggered |= InputButtons::ADS;
    if (KeyLogger_IsTrigger(KK_R))         in.triggered |= InputButtons::RELOAD;
    if (KeyLogger_IsTrigger(KK_E))         in.triggered |= InputButtons::INSPECT;
    if (KeyLogger_IsTrigger(KK_LEFTSHIFT)) in.triggered |= InputButtons::SPRINT;

    return in;
}
