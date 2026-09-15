#include "player_cam_fps.h"
#include "key_logger.h"
#include "direct3d.h"
#include "shader_3d.h"
#include "shader_field.h"
#include "shader_infinite.h"
#include "mouse.h"
#include "shader_3d_ani.h"
#include <algorithm>
#include <iomanip>
#include <ostream>
#include <sstream>

#include "ms_logger.h"
#include "net_common.h"
#include "i_network.h"
#include "input_producer.h"
#include "remote_player.h"
#include "game.h"
#include "config.h"
#include "audio.h"

using namespace DirectX;

namespace
{
	XMFLOAT3 g_CameraPosition{ 0.0f, 0.0f, 0.0f };
	XMFLOAT3 g_CameraFront{ 0.0f, 0.0f, 1.0f };
	
	float g_cameraYaw = 0.0f;
	float g_cameraPitch = 0.0f;
	bool g_invertY = false;

	XMFLOAT4X4 g_ViewMatrix{};
	XMFLOAT4X4 g_ProjectionMatrix{};
	hal::DebugText* g_DebugText = nullptr;

	float g_Sensitivity = 0.002f;

	// Recoil punch: a VISUAL offset added when building the view, never written
	// into g_cameraYaw/g_cameraPitch (the raw aim).
	float g_punchPitch = 0.0f;
	float g_punchYaw   = 0.0f;

	// Vertical FOV in radians; fixed while the display.fov subscription is disabled.
	float g_Fov = XM_PIDIV4;   // 45° default
}

void PlayerCamFps_Initialize()
{
	g_cameraYaw = 0.0f;
	g_cameraPitch = 0.0f;
	g_CameraFront = { 0.0f, 0.0f, 1.0f };

	// Initialize runs on every scene entry but must subscribe exactly once;
	// Subscribe fires immediately with any persisted value.
	static bool s_subscribed = false;
	if (!s_subscribed) {
		s_subscribed = true;
		auto& cfg = Config::GetInstance();
		cfg.Subscribe("input.sensitivity",
		              [](const ConfigValue& v) { g_Sensitivity = (float)v.AsFloat(); });
		cfg.Subscribe("input.invert_y",
		              [](const ConfigValue& v) { g_invertY = v.AsBool(); });
		// FOV is DISABLED: changing it distorts the viewmodel, which has no FOV
		// compensation yet. Re-enable together with the FOV row in settings.html.
		// cfg.Subscribe("display.fov",
		//               [](const ConfigValue& v) { g_Fov = XMConvertToRadians((float)v.AsFloat()); });
	}

	// Built in Release too (the F1 overlay ships). PlayerCamFps_Debug's null
	// guard covers a failed construction - don't remove it.
	g_DebugText = new hal::DebugText(Direct3D_GetDevice(), Direct3D_GetDeviceContext(),
		L"resource/texture/consolab_ascii_512.png",
		Direct3D_GetBackBufferWidth(), Direct3D_GetBackBufferHeight(),
		0.0f, 20.0f,
		0, 0,
		0.0f, 16.0f
	);
}

void PlayerCamFps_Finalize()
{
	delete g_DebugText;
	g_DebugText = nullptr;
}

void PlayerCamFps_Update([[maybe_unused]] double elapsed_time, const DirectX::XMFLOAT3& position)
{
	int dx = MSLogger_GetX();
	int dy = MSLogger_GetY();

	g_cameraYaw += dx * g_Sensitivity;
	if (g_invertY)
	{
		g_cameraPitch -= dy * g_Sensitivity;
	}
	else
	{
		g_cameraPitch += dy * g_Sensitivity;
	}

	// Clamp pitch to avoid flipping
	constexpr float PITCH_LIMIT = XM_PIDIV2 - 0.01f;
	g_cameraPitch = std::max(-PITCH_LIMIT, std::min(g_cameraPitch, PITCH_LIMIT));

	// The RENDERED angles include the punch; the raw aim angles stay untouched
	// for input and the command. The rendered view is the aim line the server casts.
	const float renderedYaw   = g_cameraYaw + g_punchYaw;
	const float renderedPitch = g_cameraPitch + g_punchPitch;
	float x = cosf(renderedPitch) * sinf(renderedYaw);
	float y = sinf(renderedPitch);
	float z = cosf(renderedPitch) * cosf(renderedYaw);

	XMVECTOR front = XMVector3Normalize(XMVectorSet(x, y, z, 0.0f));
	XMStoreFloat3(&g_CameraFront, front);

	// `position` is already the eye; the caller applies any offset.
	g_CameraPosition = position;
	DirectX::XMVECTOR vPos = XMLoadFloat3(&g_CameraPosition);

	XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	XMMATRIX view = XMMatrixLookToLH(vPos, front, up);

	XMStoreFloat4x4(&g_ViewMatrix, view);

	float aspectRatio = static_cast<float>(Direct3D_GetBackBufferWidth()) / static_cast<float>(Direct3D_GetBackBufferHeight());
	float fov = g_Fov; // vertical FOV (radians)
	float nearZ = 0.1f;
	float farZ = 1000.0f;
	XMMATRIX projection = XMMatrixPerspectiveFovLH(fov, aspectRatio, nearZ, farZ);

	XMStoreFloat4x4(&g_ProjectionMatrix, projection);
}

const DirectX::XMFLOAT3& PlayerCamFps_GetFront()
{
	return g_CameraFront;
}

const DirectX::XMFLOAT3& PlayerCamFps_GetPosition()
{
	return g_CameraPosition;
}

void PlayerCamFps_SetPosition(const DirectX::XMFLOAT3& position)
{
	g_CameraPosition = position;
}

void PlayerCamFps_SetFront(const DirectX::XMFLOAT3& front)
{
	g_CameraFront = front;
}

void PlayerCamFps_SetYaw(float yaw)
{
	g_cameraYaw = yaw;
}

void PlayerCamFps_SetPitch(float pitch)
{
	constexpr float PITCH_LIMIT = DirectX::XM_PIDIV2 - 0.01f;
	if (pitch > PITCH_LIMIT)  pitch = PITCH_LIMIT;
	if (pitch < -PITCH_LIMIT) pitch = -PITCH_LIMIT;
	g_cameraPitch = pitch;
}

float PlayerCamFps_GetRawYaw()
{
	return g_cameraYaw;
}

float PlayerCamFps_GetRawPitch()
{
	return g_cameraPitch;
}

void PlayerCamFps_SetPunch(float punchPitch, float punchYaw)
{
	// Pure store: the recoil pool owns accumulate and decay.
	g_punchPitch = punchPitch;
	g_punchYaw   = punchYaw;
}

void PlayerCamFps_GetPunch(float& punchPitch, float& punchYaw)
{
	punchPitch = g_punchPitch;
	punchYaw   = g_punchYaw;
}

void PlayerCamFps_SetInvertY(bool invert)
{
	g_invertY = invert;
}

bool PlayerCamFps_GetInvertY()
{
	return g_invertY;
}

void PlayerCamFps_SetSensitivity(float s)
{
	g_Sensitivity = s;
}

float PlayerCamFps_GetSensitivity()
{
	return g_Sensitivity;
}

const DirectX::XMFLOAT4X4& PlayerCamFps_GetViewMatrix()
{
	return g_ViewMatrix;
}

const DirectX::XMFLOAT4X4& PlayerCamFps_GetProjectMatrix()
{
	return g_ProjectionMatrix;
}

void PlayerCamFps_Debug(const PlayerFps& pf)
{
	if (!g_DebugText) return;

	extern NetworkDebugInfo g_NetDebugInfo;
	extern INetwork* g_pNetwork;

	std::stringstream ss;

	// Fields are packed several to a line: the screen holds only ~33 lines, and
	// a full lobby's remote list must still fit below the local readout.
	ss << "=== Network ===\n";
	if (g_pNetwork)
	{
		// ENet packetLoss is fixed-point (value / 65536 = fraction)
		float lossPercent = g_pNetwork->GetPacketLoss() * 100.0f / 65536.0f;
		ss << "Connected: " << (g_pNetwork->IsConnected() ? "YES" : "NO")
		   << "   RTT: " << g_pNetwork->GetRTT() << "ms"
		   << "   PacketLoss: " << std::fixed << std::setprecision(1) << lossPercent << "%\n";
		ss << "InputsSent: " << g_pNetwork->GetTotalInputsSent()
		   << "   SnapQueue: " << g_pNetwork->GetSnapshotQueueSize() << "\n";
	}
	ss << "SnapRate: " << g_NetDebugInfo.snapshotsPerSecond << "/s (expect 32)"
	   << "   TickDelta: " << g_NetDebugInfo.tickDelta << " (expect 1)\n";

	// Lag compensation: the view tick we report in InputCmd.viewTick
	{
		uint32_t viewTick = 0;
		float viewFrac = 0.0f;
		Game_GetViewTick(viewTick, viewFrac);
		if (viewTick != 0)
		{
			// How far behind "now" the viewed world is, i.e. how far the server
			// rewinds hitboxes for our shots (client tick ~ server tick).
			const double lagTicks = static_cast<double>(Game_GetClientTick())
				- (static_cast<double>(viewTick) + static_cast<double>(viewFrac));
			ss << "LagComp: viewing tick " << viewTick
			   << " (-" << std::fixed << std::setprecision(1) << lagTicks
			   << "t / " << std::setprecision(0) << (lagTicks * 1000.0 / 32.0)
			   << "ms behind)\n";
		}
		else
		{
			ss << "LagComp: no view data\n";
		}
	}

	ss << "\n=== Server (32Hz) ===\n";
	if (g_NetDebugInfo.hasData)
	{
		const NetPlayerState& srvState = g_NetDebugInfo.lastServerState;
		ss << "Tick: " << g_NetDebugInfo.lastServerTick
		   << "   Time: " << std::fixed << std::setprecision(1) << g_NetDebugInfo.lastServerTime << "s"
		   << "   Pos: " << std::setprecision(1)
		   << srvState.position.x << ", "
		   << srvState.position.y << ", "
		   << srvState.position.z << "\n";
	}
	else
	{
		ss << "NO DATA\n";
	}

	ss << "\n=== Correction ===  Mode: " << Game_GetCorrectionMode()
	   << "   Error: " << std::fixed << std::setprecision(3) << Game_GetCorrectionError() << "m\n";

	extern InputProducer* g_pInputProducer;
	ss << "=== Input (C->S) ===";
	if (g_pInputProducer)
	{
		const InputCmd& cmd = g_pInputProducer->GetLastInputCmd();
		ss << "  MoveAxis: " << std::fixed << std::setprecision(1)
		   << cmd.moveAxisX << ", " << cmd.moveAxisY << "   Buttons: ";
		if (cmd.buttons & InputButtons::FIRE) ss << "FIRE ";
		if (cmd.buttons & InputButtons::ADS) ss << "ADS ";
		if (cmd.buttons & InputButtons::JUMP) ss << "JUMP ";
		if (cmd.buttons & InputButtons::SPRINT) ss << "SPRINT ";
		if (cmd.buttons == InputButtons::NONE) ss << "NONE";
	}
	ss << "\n";

	ss << "\n=== Player ===\n";
	ss << "Team: " << (pf.GetTeam() == PlayerTeam::RED ? "RED" : "BLUE")
	   << "   Health: " << (int)pf.GetHealth() << "/200" << (pf.IsDead() ? " [DEAD]" : "")
	   << "   " << pf.GetPlayerState() << " / " << pf.GetWeaponState()
	   << "   FireCounter: " << pf.GetFireCounter() << " (Srv: " << g_NetDebugInfo.lastServerState.fireCounter << ")\n";

	// Audio lines sit with the local player (the listener) so the variable-length
	// remote list can't push them off-screen.
	ss << "AUDIO " << (Audio_IsAvailable() ? "on" : "SILENT")
	   << " voices=" << Audio_ActiveVoiceCount()
	   << " events=" << Game_LastAudioEventCount() << "\n";
	// Listener pose fed to the spatialiser (main.cpp's Audio_SetListener); it
	// should track the camera frame to frame.
	ss << "AUDIO listener pos=(" << std::fixed << std::setprecision(2)
	   << g_CameraPosition.x << "," << g_CameraPosition.y << "," << g_CameraPosition.z
	   << ") front=(" << g_CameraFront.x << "," << g_CameraFront.y << "," << g_CameraFront.z << ")\n";

	// One line per remote so a full lobby (nine remotes) fits on screen.
	extern RemotePlayer g_RemotePlayers[];
	extern bool g_RemotePlayerActive[];
	int activeRemotes = 0;
	for (int rpi = 0; rpi < MAX_PLAYERS; rpi++)
		if (g_RemotePlayerActive[rpi] && g_RemotePlayers[rpi].IsActive()) activeRemotes++;

	ss << "\n=== Remotes (" << activeRemotes << ") ===\n";
	for (int rpi = 0; rpi < MAX_PLAYERS; rpi++)
	{
		if (!g_RemotePlayerActive[rpi] || !g_RemotePlayers[rpi].IsActive()) continue;
		RemotePlayer& rp = g_RemotePlayers[rpi];
		// SyncMode is padded so the columns after it line up (modes are 4-6 chars).
		ss << "[" << rpi << "] "
		   << (rp.GetTeam() == PlayerTeam::RED ? "RED " : "BLU ")
		   << std::left << std::setw(6) << rp.GetSyncMode() << std::right
		   << " buf=" << rp.GetBufferSize()
		   << " t=" << std::fixed << std::setprecision(2) << rp.GetLerpFactor()
		   << " d=" << std::setprecision(0) << (rp.GetInterpolationDelay() * 1000.0) << "ms";
		if (rp.IsStuck()) ss << " STUCK";
		ss << "\n";
	}

	g_DebugText->SetText(ss.str().c_str());
	g_DebugText->Draw();
	g_DebugText->Clear();
}

