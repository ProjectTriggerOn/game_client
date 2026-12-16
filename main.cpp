#include <sstream>
#include "debug_ostream.h"
#include "game_window.h"


#include <SDKDDKVer.h>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include "direct3d.h"
#include "sprite.h"
#include "shader.h"
#include "shader_3d.h"
#include "grid.h"
#include "sprite_anime.h"
#include "debug_text.h"
#include "texture.h"
#include <thread>
#include "system_timer.h"
#include <sstream>
#include "polygon.h"
#include "renderer.h"
#include "DirectXMath.h"
#include "key_logger.h"
#include "mouse.h"
#include "collision.h"
#include <Xinput.h>
#pragma comment(lib, "xinput.lib")
#include "game.h"

#include "audio.h"
#include "cube.h"
#include "fade.h"
#include "infinite_grid.h"
#include "light.h"
#include "mesh_field.h"
#include "ms_logger.h"
#include "sampler.h"
#include "scene.h"
#include "shader_3d_ani.h"
#include "shader_3d_unlit.h"
#include "shader_billboard.h"
#include "shader_field.h"
#include "shader_infinite.h"

#include "mock_server.h"
#include "mock_network.h"
#include "enet_client_network.h"
#include "input_producer.h"
#include "remote_player.h"
#include "i_network.h"
#include "config.h"
#include "exe_path.h"
#include "debug_log.h"
#include "asset_files.h"
#include "asset_version.h"
#include "game.h"
#include "map.h"
#include "mouse_policy.h"
#include "ui_policy.h"
#include "ui_manager.h"
#include "display_manager.h"
#include "player_cam_fps.h"

#include <timeapi.h>
#pragma comment(lib, "winmm.lib")   // timeBeginPeriod for the frame limiter

#include "frame_capture.h"

#include <cstdio>


LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

// Frame-cap target time (seconds/frame); 0 = uncapped. Driven by display.max_fps.
static double g_TargetFrameTime = 0.0;

// Non-null only in mock mode (debug visualization).
MockServer* g_pMockServer = nullptr;

INetwork* g_pNetwork = nullptr;
#if defined(_DEBUG)
ENetClientNetwork* g_pFloodNet = nullptr;   // flood debug target (used by ui_bridge.cpp)
bool g_FloodPanelOpen = false;              // F8-toggled flood panel (used by ui_policy.cpp)
#endif

// "mock", "local", or "remote" (config.toml)
static std::string g_NetworkMode;

int APIENTRY WinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPSTR lpCmdLine, _In_ int nCmdShow)
{
	// MUST be first: DLLs ship in bin\ and are all /DELAYLOAD-ed, so none has
	// resolved yet. This also drops CWD and PATH from the DLL search order, which
	// is why the post-build stages every DLL into $(TargetDir).
	SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	AddDllDirectory((ExeDirW() + L"bin").c_str());

#if !defined(_DEBUG) && !defined(DEBUG)
	// Asset loaders use CWD-relative paths, so Release pins the CWD to the exe
	// dir (Debug runs on VS's project-dir CWD). Unconditional on purpose: a
	// missing resource\ should fail loudly, not run on an inherited CWD's assets.
	SetCurrentDirectoryW(ExeDirW().c_str());
#endif

	(void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);

	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

	// Frame capture args are parsed before Config loads because --scene
	// overrides the boot scene. A bad command line is fatal; the error path
	// keys on captureRequested (set by the --capture switch itself, not by
	// whether its path parsed) so an unattended run never parks on a dialog.
	const FrameCaptureOptions captureOptions = FrameCapture_ParseArgs(lpCmdLine);
	if (!captureOptions.ok)
	{
		if (captureOptions.captureRequested)
		{
			const char* message = "[capture] invalid command line\n";
			OutputDebugStringA(message);
			std::fputs(message, stderr);
			std::fflush(stderr);
		}
		else
		{
			MessageBoxW(nullptr,
				L"Invalid command line.\n\n"
				L"See README.md, \"Deterministic frame capture\".",
				L"TriggerOn: bad arguments", MB_OK | MB_ICONERROR);
		}
		return 1;
	}

	// Load config early (window size). Exe-relative first so the shipped build
	// finds config\config.toml regardless of CWD (a shortcut with a blank
	// "Start in", or a script launch); fall back to the CWD-relative path for
	// running from the repo root in Debug. A missing file falls back to
	// built-in defaults. user_settings.toml is written beside the config it
	// overrides.
	{
		const std::string exeDir = ExeDirA();
		std::string cfgPath  = exeDir + "config\\config.toml";
		std::string userPath = exeDir + "config\\user_settings.toml";
		if (!std::filesystem::exists(cfgPath)) {
			cfgPath  = "config\\config.toml";
			userPath = "config\\user_settings.toml";
		}
		Config::GetInstance().Load(cfgPath, userPath);
	}

	// Subscribe fires immediately; VSync only sets a static, so it's safe before
	// Direct3D_Initialize.
	Config::GetInstance().Subscribe("display.vsync", [](const ConfigValue& v) {
		Direct3D_SetVSyncInterval(v.AsBool() ? 1u : 0u);
	});
	Config::GetInstance().Subscribe("display.max_fps", [](const ConfigValue& v) {
		const int cap = (int)v.AsInt();
		g_TargetFrameTime = cap > 0 ? 1.0 / (double)cap : 0.0;
	});

	DebugLog_Initialize();

	constexpr auto pak = "resource/game.pak";
	std::error_code pakError;
	const bool hasPak = std::filesystem::exists(pak, pakError);
	if (pakError || (hasPak && !AssetFiles::Mount(pak, TRIGGERON_ASSET_VERSION))) {
		MessageBoxA(nullptr, "Cannot read resource/game.pak for asset version "
			TRIGGERON_ASSET_VERSION ". Replace the pack or remove it to run with loose assets.",
			"TriggerOn", MB_OK | MB_ICONERROR);
		DebugLog_Finalize();
		return 1;
	}
	if (hasPak) DebugLog_Printf("asset", "Mounted %s for %s", pak, TRIGGERON_ASSET_VERSION);

	HWND hWnd = GameWindow_Generate(hInstance);

	SystemTimer_Initialize();

	if (!Direct3D_Initialize(hWnd)) {
		// Direct3D_Initialize logged the specific failure. In capture mode report
		// to stderr instead of showing a dialog; exit non-zero either way.
		if (captureOptions.captureRequested) {
			const char* message = "[d3d] Direct3D_Initialize failed\n";
			OutputDebugStringA(message);
			std::fputs(message, stderr);
			std::fflush(stderr);
		} else {
			MessageBoxW(hWnd,
				L"Failed to initialize Direct3D (device, swap chain or back-buffer view).",
				L"TriggerOn: Direct3D_Initialize failed", MB_OK | MB_ICONERROR);
		}
		return 1;
	}

	// Bind the capture window and probe the D3D debug-layer queue before the first frame.
	FrameCapture_Initialize(hWnd, captureOptions);

	KeyLogger_Initialize();

	MSLogger_Initialize(hWnd);

	Audio_Initialize();

	Shader_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	// HDR renderer owns the scene colour/depth targets and the tone-map pass.
	// Must exist before the first frame and before Display::Update can resize.
	if (!Renderer_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext())) {
		if (FrameCapture_IsActive()) {
			const char* message = "[renderer] Renderer_Initialize failed\n";
			OutputDebugStringA(message);
			std::fputs(message, stderr);
			std::fflush(stderr);
		} else {
			MessageBox(hWnd,
				"The HDR renderer failed to initialize (fullscreen/tonemap shader or HDR/depth target creation).",
				"TriggerOn: Renderer_Initialize failed",
				MB_OK | MB_ICONERROR);
		}
		return -1;
	}

	Shader_3D_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Shader_InfiniteGrid_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Shader_3D_Ani_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Shader_3DUnlit_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	// Without its cbuffers every lit shader samples zero-filled memory, so this
	// failure stops boot.
	if (!Light_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext())) {
		MessageBox(hWnd,
			"Lighting subsystem failed to initialize (one of the PS cbuffers could not be created).",
			"TriggerOn: Light_Initialize failed",
			MB_OK | MB_ICONERROR);
		return -1;
	}

	Sampler_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Texture_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Polygon_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Sprite_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	SpriteAnime_Initialize();

	// Once per process, not per game-scene entry; only ImpactFx's vertex buffer
	// is per-scene.
	Shader_Billboard_Initialize();

	Fade_Initialize();

	// UI: after Fade, before Scene. GetClientRect gives physical pixels.
	{
		RECT rc{};
		GetClientRect(hWnd, &rc);
		const UINT dpi = GetDpiForWindow(hWnd);
		float dpiScale = (dpi > 0) ? (float)dpi / 96.0f : 1.0f;
		if (dpiScale < 1.0f) dpiScale = 1.0f;
		if (dpiScale > 2.0f) dpiScale = 2.0f;   // cap very-high-DPI (250%+) at 2x
		UI::Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext(),
		               rc.right - rc.left, rc.bottom - rc.top, dpiScale);
	}

	// Needs Direct3D and UI up; the persisted mode applies on the first Update.
	Display::Initialize(hWnd);

	// [debug].start_scene = "game" | "title" | "ui_test" | "editor"
	{
		const std::string bootScene = Config::GetInstance().GetString("debug", "start_scene", "game");
		if      (bootScene == "ui_test") Scene_SetBootScene(SCENE_UI_TEST);
#ifdef EDITOR_ENABLED
		else if (bootScene == "editor")  Scene_SetBootScene(SCENE_EDITOR);
#endif // EDITOR_ENABLED
		else if (bootScene == "title")   Scene_SetBootScene(SCENE_TITLE);
		else                             Scene_SetBootScene(SCENE_GAME);
	}

	// --scene overrides the config boot scene before Scene_Initialize; the
	// parser already rejected scenes this build does not have.
	if (!captureOptions.scene.empty())
	{
		if      (captureOptions.scene == "title") Scene_SetBootScene(SCENE_TITLE);
		else if (captureOptions.scene == "game")  Scene_SetBootScene(SCENE_GAME);
#ifdef EDITOR_ENABLED
		else if (captureOptions.scene == "editor") Scene_SetBootScene(SCENE_EDITOR);
#endif
	}

	// Load the active map BEFORE Scene_Initialize: booting into the game scene
	// builds box-brush draw instances inside Game_Initialize from the loaded map.
	// [network].map names the file under resource/maps/ (no extension) and must
	// match the server's --map (checksum handshake).
	{
		const std::string mapName =
			Config::GetInstance().GetString("network", "map", "default");
		std::string mapPath = "resource/maps/" + mapName + ".map";
		if (!Map_LoadFromFile(mapPath.c_str()))
		{
			OutputDebugStringA(("[MAP] WARNING: failed to load " + mapPath +
			                    "; falling back to default.map\n").c_str());
			Map_LoadFromFile("resource/maps/default.map");
		}
	}

	Scene_Initialize();

	g_NetworkMode = Config::GetInstance().GetString("network", "mode", "mock");

	static MockNetwork g_MockNetwork;
	static MockServer g_MockServer;
	static ENetClientNetwork g_ENetNetwork;

	if (g_NetworkMode == "local" || g_NetworkMode == "remote")
	{
		std::string serverHost = (g_NetworkMode == "remote")
			? Config::GetInstance().GetString("network", "remote_host", "127.0.0.1")
			: Config::GetInstance().GetString("network", "local_host", "127.0.0.1");
		uint16_t serverPort = static_cast<uint16_t>(Config::GetInstance().ServerPort());

		g_ENetNetwork.SetServerAddress(serverHost.c_str(), serverPort);
		// Host only, no connection: joining is BeginJoinSession, so a client on
		// the title menu is not counted as a player.
		g_ENetNetwork.Initialize();
		// Before any join: a MAP_INFO checksum mismatch drops the peer.
		g_ENetNetwork.SetExpectedMapChecksum(Map_GetCollisionChecksum());
		g_pNetwork = &g_ENetNetwork;
#if defined(_DEBUG)
		g_pFloodNet = &g_ENetNetwork;
#endif
		g_pMockServer = nullptr;
	}
	else
	{
		// Colliders must exist before the mock server starts. Game_Initialize
		// also registers them, but only on game-scene entry; booting into another
		// scene would otherwise let the server drop the player through an empty
		// world. Idempotent.
		Map_RegisterColliders(*Game_GetCollisionWorld());

		g_MockNetwork.Initialize();
		g_MockServer.Initialize(&g_MockNetwork, Game_GetCollisionWorld());
		g_pNetwork = &g_MockNetwork;
		g_pMockServer = &g_MockServer;
	}

	// Booting straight into the game scene skips the PLAY button that joins.
	if (Scene_GetCurrent() == SCENE_GAME && g_pNetwork)
	{
		g_pNetwork->BeginJoinSession();
	}

	static InputProducer g_InputProducer;
	g_InputProducer.Initialize(g_pNetwork);
	extern InputProducer* g_pInputProducer;
	g_pInputProducer = &g_InputProducer;

	// All MAX_PLAYERS slots start inactive.
	extern RemotePlayer g_RemotePlayers[];
	extern bool g_RemotePlayerActive[];
	for (int i = 0; i < MAX_PLAYERS; i++)
	{
		g_RemotePlayers[i].Initialize({ 0.0f, 0.0f, 0.0f });
		g_RemotePlayers[i].SetActive(false);
		g_RemotePlayerActive[i] = false;
	}

	Cube_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Shader_Field_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	MeshField_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	InfiniteGrid_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());



	Grid_Initialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

	Collision_DebugInitialize(Direct3D_GetDevice(), Direct3D_GetDeviceContext());

#if defined(_DEBUG) || defined(DEBUG)

	hal::DebugText dt(Direct3D_GetDevice(), Direct3D_GetDeviceContext(),
		L"resource/texture/consolab_ascii_512.png",
		Direct3D_GetBackBufferWidth(), Direct3D_GetBackBufferHeight(),
		0.0f, 900.0f,
		0, 0,
		0.0f, 16.0f
	);

#endif // _DEBUG || DEBUG

	ShowWindow(hWnd, nCmdShow);

	UpdateWindow(hWnd);

	Mouse_SetVisible(true);

	// Raise the timer resolution so Sleep(1) in the frame limiter is ~1ms, not
	// the default ~15ms (paired with timeEndPeriod after the loop).
	timeBeginPeriod(1);

	double exec_last_time = SystemTimer_GetTime();
	double fps_last_time = exec_last_time;
	double current_time = 0.0;
	ULONG frame_count = 0;
	// Monotonic frame index for capture scheduling. frame_count above resets
	// every second for the FPS readout and cannot drive --capture-frame or
	// --resize-at.
	unsigned long capture_frame = 0;
	double fps = 0.0;
	// Log-once state for back-buffer loss/recovery (see the frame loop).
	bool backBufferLost = false;


	MSG msg;


	do{
		// W pump: the retrieving function decides WM_CHAR encoding, and the A
		// variant turns non-ASCII into '?'.
		if (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE))
		{
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		else {

			current_time = SystemTimer_GetTime();
			double elapsed_time = current_time - fps_last_time;
			
			if (elapsed_time >= 1.0)
			{
				fps = frame_count / elapsed_time;
				fps_last_time = current_time;
				frame_count = 0;
			}

			elapsed_time = current_time - exec_last_time;
			exec_last_time = current_time;

			// No drawable back-buffer view: skip the frame and retry at the current
			// client size each frame. Calling Direct3D_Resize directly bypasses
			// Display::OnWindowResize's same-size guard, which would suppress the
			// retry.
			if (!Direct3D_HasBackBuffer())
			{
				if (!backBufferLost)
				{
					backBufferLost = true;
					hal::dout << "[d3d] back-buffer view lost; skipping frames until it can be reacquired" << std::endl;
				}

				RECT client{};
				if (GetClientRect(hWnd, &client))
				{
					const int cw = client.right - client.left;
					const int ch = client.bottom - client.top;
					if (cw > 0 && ch > 0)
						Direct3D_Resize(static_cast<unsigned int>(cw), static_cast<unsigned int>(ch));
				}

				if (Direct3D_HasBackBuffer())
				{
					backBufferLost = false;
					const unsigned int bw = Direct3D_GetBackBufferWidth();
					const unsigned int bh = Direct3D_GetBackBufferHeight();
					hal::dout << "[d3d] back-buffer view recovered (" << bw << "x" << bh << ")" << std::endl;
					Display::PublishBackBufferSize();
				}
				else
				{
					continue;
				}
			}

			KeyLogger_Update();
			MSLogger_Update();

			// Capture mode skips UI input (and the InputProducer update below) so
			// mouse movement cannot change a hover state between runs.
			if (!FrameCapture_IsActive())
				UI::ProcessInput();

			// Before Scene_Update, so last frame's finished one-shots don't count
			// against the voice budget while this frame's sounds are allocated.
			Audio_BeginFrame();

			// --resize-at lands before Scene_Update so this frame's cameras and
			// UI already see the new back-buffer size.
			FrameCapture_OnFrameStart(capture_frame);

			Scene_Update(elapsed_time);

			// After Scene_Update so this frame's sounds use this frame's view. The
			// FPS camera, not Graphics/camera.cpp, which is never updated in play.
			// Outside gameplay it is stale, but only 2D sounds play there.
			{
				const DirectX::XMFLOAT3& camPos   = PlayerCamFps_GetPosition();
				const DirectX::XMFLOAT3& camFront = PlayerCamFps_GetFront();
				AudioListener listener{ camPos, camFront, DirectX::XMFLOAT3(0.0f, 1.0f, 0.0f) };
				Audio_SetListener(listener);
			}

			// The sole owners of cursor state and UI input level/page. After
			// Scene_Update so this frame's state changes are seen.
			MousePolicy_Apply();
			UIPolicy_Apply();

			// Input sampling and the mock simulation run only in the game scene, so
			// typing into a UI text field elsewhere can't move the player. ENet
			// PollEvents always runs to keep the connection alive.
			const bool inGameScene = (Scene_GetCurrent() == SCENE_GAME);
#if defined(_DEBUG)
			// The panel is modal while open; the flood itself runs in the background.
			if (inGameScene && KeyLogger_IsTrigger(KK_F8))
			{
				g_FloodPanelOpen = !g_FloodPanelOpen;
				UI::SetFloodPanelVisible(g_FloodPanelOpen);
			}
#endif

			if (inGameScene && !FrameCapture_IsActive())
			{
				g_InputProducer.Update(elapsed_time);
			}

			if (g_NetworkMode == "local" || g_NetworkMode == "remote")
			{
				g_ENetNetwork.PollEvents();
#if defined(_DEBUG)
				g_ENetNetwork.DriveFloodDebug(elapsed_time);
#endif
			}
			else if (inGameScene)
			{
				g_MockServer.Update(elapsed_time);
			}

			Fade_Update(elapsed_time);

			// Before Scene_Refresh, so a swap requested this frame is applied at
			// end of frame behind the opaque curtain.
			SceneTransition_Update(elapsed_time);

			SpriteAnime_Update(elapsed_time);

			// Before Direct3D_Clear, so a swap-chain resize lands before this
			// frame's draw.
			Display::Update(elapsed_time);

			// A resize this frame may have lost the back-buffer view; skip drawing
			// and let the next iteration retry.
			if (!Direct3D_HasBackBuffer())
			{
				if (!backBufferLost)
				{
					backBufferLost = true;
					hal::dout << "[d3d] back-buffer view lost; skipping frames until it can be reacquired" << std::endl;
				}
				frame_count++;
				capture_frame++;
				continue;
			}

			Direct3D_Clear();

			Sprite_Begin();

			Scene_Draw();

			UI::Render();   // above 3D/2D

			// Death/respawn tint above the UI. Skipped during a scene transition so
			// it can't paint over the loading curtain.
			if (!SceneTransition_IsActive())
				Fade_Draw();





#if defined(_DEBUG) || defined(DEBUG)


#endif // _DEBUG || DEBUG

			// Read the back buffer before Present swaps it: F11 saves a PNG; at
			// --capture-frame it also writes the D3D debug-layer log. True = stop.
			const bool captureDone = FrameCapture_OnBeforePresent(capture_frame);

			Direct3D_Present();

			if (captureDone)
				PostQuitMessage(0);

			Scene_Refresh();

			frame_count++;
			capture_frame++;

			// Frame cap, only meaningful with VSync off: Sleep until the last ~2ms,
			// then spin. exec_last_time is this frame's start.
			if (g_TargetFrameTime > 0.0) {
				const double frameEnd = exec_last_time + g_TargetFrameTime;
				for (;;) {
					const double now = SystemTimer_GetTime();
					const double remain = frameEnd - now;
					if (remain <= 0.0) break;
					if (remain > 0.002) Sleep(1);
				}
			}
		}
	} while (msg.message != WM_QUIT);

	timeEndPeriod(1);

	if (g_NetworkMode == "local" || g_NetworkMode == "remote")
	{
		g_ENetNetwork.Finalize();
	}
	else
	{
		g_MockServer.Finalize();
		g_MockNetwork.Finalize();
	}
	g_pNetwork = nullptr;

	// Unconditional, like Collision_DebugInitialize: F1 draws it in Release too.
	Collision_DebugFinalize();

	Cube_Finalize();

	Scene_Finalize();

	Audio_Finalize();

	// Leave exclusive fullscreen + release DXGI enum before Direct3D_Finalize.
	Display::Finalize();

	UI::Finalize();

	Fade_Finalize();

	Shader_Billboard_Finalize();

	SpriteAnime_Finalize();

	Texture_Finalize();

	Sprite_Finalize();

	Texture_AllRelease();

	Shader_Finalize();

	Shader_3D_Finalize();

	Shader_InfiniteGrid_Finalize();

	Shader_3DUnlit_Finalize();

	Light_Finalize();

	Sampler_Finalize();

	InfiniteGrid_Finalize();

	Grid_Finalize();

	Shader_3D_Ani_Finalize();

	Polygon_Finalize();

	// Renderer resources before the device/context they were created on.
	Renderer_Finalize();

	Direct3D_Finalize();

	Mouse_Finalize();

	DebugLog_Finalize();

	if (FrameCapture_HasError())
		return 1;
	// A capture run that was interrupted before both its PNG and log were
	// written in this run must not report success (old files may still exist).
	if (FrameCapture_IsActive() && !FrameCapture_CaptureComplete())
		return 1;
	return static_cast<int>(msg.wParam);

}


