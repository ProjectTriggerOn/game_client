#include "scene.h"

#include "game.h"
#include "title.h"
#include "scene_ui_test.h"
#ifdef EDITOR_ENABLED
#include "scene_editor.h"
#endif // EDITOR_ENABLED
#include "ui_manager.h"
#include "fade.h"

namespace
{
	scene g_CurrentScene = SCENE_GAME;
	scene g_NextScene = g_CurrentScene;
	bool g_BootSceneLocked = false;     // boot scene can no longer change after Scene_Initialize
	bool g_ReloadPending = false;       // re-enter the current scene (see Scene_Reload)
}

void Scene_SetBootScene(scene scene)
{
	if (g_BootSceneLocked) return;
	g_CurrentScene = scene;
	g_NextScene = scene;
}

void Scene_Initialize()
{
	g_BootSceneLocked = true;
	switch (g_CurrentScene)
	{
	case SCENE_TITLE:
		Title_Initialize();
		break;
	case SCENE_GAME:
		Game_Initialize();
		break;
	case SCENE_RESULT:

		break;
	case SCENE_UI_TEST:
		UITest_Initialize();
		break;
#ifdef EDITOR_ENABLED
	case SCENE_EDITOR:
		SceneEditor_Initialize();
		break;
#endif // EDITOR_ENABLED
	default:
		break;
	}
}

void Scene_Finalize()
{
	switch (g_CurrentScene)
	{
	case SCENE_TITLE:
		Title_Finalize();
		break;
	case SCENE_GAME:
		Game_Finalize();
		break;
	case SCENE_RESULT:

		break;
	case SCENE_UI_TEST:
		UITest_Finalize();
		break;
#ifdef EDITOR_ENABLED
	case SCENE_EDITOR:
		SceneEditor_Finalize();
		break;
#endif // EDITOR_ENABLED
	default:
		break;
	}
}

void Scene_Update(double elapsed_time)
{
	switch (g_CurrentScene)
	{
	case SCENE_TITLE:
		Title_Update(elapsed_time);
		break;
	case SCENE_GAME:
		Game_Update(elapsed_time);
		break;
	case SCENE_RESULT:

		break;
	case SCENE_UI_TEST:
		UITest_Update(elapsed_time);
		break;
#ifdef EDITOR_ENABLED
	case SCENE_EDITOR:
		SceneEditor_Update(elapsed_time);
		break;
#endif // EDITOR_ENABLED
	default:
		break;
	}
}

void Scene_Draw()
{
	switch (g_CurrentScene)
	{
	case SCENE_TITLE:
		Title_Draw();
		break;
	case SCENE_GAME:

		Game_Draw();
		break;
	case SCENE_RESULT:

		break;
	case SCENE_UI_TEST:
		UITest_Draw();
		break;
#ifdef EDITOR_ENABLED
	case SCENE_EDITOR:
		SceneEditor_Draw();
		break;
#endif // EDITOR_ENABLED
	default:
		break;
	}
}

void Scene_Refresh()
{
	if (g_CurrentScene != g_NextScene)
	{
		Scene_Finalize();
		g_CurrentScene = g_NextScene;
		Scene_Initialize();
		g_ReloadPending = false;   // a real swap already rebuilt the scene
	}
	else if (g_ReloadPending)
	{
		g_ReloadPending = false;
		Scene_Finalize();
		Scene_Initialize();
	}
}

void Scene_Change(scene scene)
{
	g_NextScene = scene;
}

void Scene_Reload()
{
	// Deferred to Scene_Refresh rather than torn down here: Finalize releases
	// resources this frame's Scene_Draw still needs (Game_Finalize deletes
	// g_PlayerFps), and the end-of-frame slot is also where a real swap puts its
	// heavy Initialize - behind the fully opaque curtain.
	g_ReloadPending = true;
}

scene Scene_GetCurrent()
{
	return g_CurrentScene;
}

void Restart_Game()
{
	Game_Finalize();
	Game_Initialize();
}

// Masked scene transition: cover (curtain fades to black), swap the scene while
// fully black so the heavy init hitch lands on a black frame, hold a minimum
// loading time, then reveal. UI::SetCurtain is only called from
// SceneTransition_Update (the main loop), never from the JS bridge callback that
// starts a transition, so EvaluateScript is not re-entered.
namespace
{
	enum class TransitionPhase { Idle, Covering, Loading, Revealing };

	TransitionPhase g_TransPhase    = TransitionPhase::Idle;
	scene           g_TransTarget   = SCENE_TITLE;
	double          g_TransTimer    = 0.0;
	bool          (*g_TransReady)() = nullptr;  // optional load-complete gate (see SceneTransition_To)
	bool            g_TransReload   = false;    // re-enter the current scene instead of swapping

	// TRANS_FADE_TIME must stay >= the #curtain CSS opacity transition (0.3s in
	// shared.css) so the curtain is fully opaque before the swap and fully clear
	// before input unlocks.
	constexpr double TRANS_FADE_TIME = 0.35;  // cover / reveal duration
	// Hold bounds. With no ready gate the load already finished in the swap frame,
	// so the hold is exactly TRANS_MIN_HOLD; an async gate holds until it reports
	// ready, capped at TRANS_MAX_HOLD.
	constexpr double TRANS_MIN_HOLD = 0.40;   // minimum loading-screen display (anti-flash)
	constexpr double TRANS_MAX_HOLD = 30.0;   // safety cap if a ready gate never fires
}

void SceneTransition_To(scene target, bool (*ready)())
{
	if (g_TransPhase != TransitionPhase::Idle) return;  // ignore re-entrant requests
	g_TransTarget = target;
	g_TransReady  = ready;   // null => purely time-based hold (synchronous load)
	g_TransReload = false;
	g_TransPhase  = TransitionPhase::Covering;
	g_TransTimer  = 0.0;
	// Drop any native fade (e.g. the death overlay) so it can't bleed over the
	// curtain or into the next scene. Native state only, so safe from the JS
	// bridge callback.
	Fade_Reset();
}

void SceneTransition_Reload(bool (*ready)())
{
	if (g_TransPhase != TransitionPhase::Idle) return;  // ignore re-entrant requests
	g_TransTarget = Scene_GetCurrent();   // unused on this path; kept consistent
	g_TransReady  = ready;
	g_TransReload = true;
	g_TransPhase  = TransitionPhase::Covering;
	g_TransTimer  = 0.0;
	Fade_Reset();
}

void SceneTransition_Update(double elapsed_time)
{
	if (g_TransPhase == TransitionPhase::Idle) return;

	// Re-assert every frame (Curtain.show() is idempotent) so a hot-reload DOM
	// rebuild mid-transition can't strand the curtain hidden. Safe to
	// EvaluateScript here: this is the main loop.
	if (g_TransPhase == TransitionPhase::Covering || g_TransPhase == TransitionPhase::Loading)
		UI::SetCurtain(true);

	// Clamp the per-frame step so a single stutter frame can't outrun the CSS
	// curtain fade (which advances per rendered frame) and swap the scene before
	// the screen is actually black.
	g_TransTimer += (elapsed_time > 0.05 ? 0.05 : elapsed_time);

	switch (g_TransPhase)
	{
	case TransitionPhase::Covering:
		// Curtain is now fully opaque: swap behind it. Scene_Refresh (end of this
		// frame) runs the heavy init while the screen is black.
		if (g_TransTimer >= TRANS_FADE_TIME)
		{
			if (g_TransReload)
				Scene_Reload();
			else
				Scene_Change(g_TransTarget);
			g_TransPhase = TransitionPhase::Loading;
			g_TransTimer = 0.0;
		}
		break;

	case TransitionPhase::Loading:
		// Hold until the target is ready and the minimum hold has elapsed
		// (anti-flash), or the safety cap fires. A null gate counts as ready: the
		// synchronous load already finished when the scene swapped.
		{
			const bool ready = (g_TransReady == nullptr) || g_TransReady();
			if ((ready && g_TransTimer >= TRANS_MIN_HOLD) || g_TransTimer >= TRANS_MAX_HOLD)
			{
				UI::SetCurtain(false);   // main loop: safe
				g_TransPhase = TransitionPhase::Revealing;
				g_TransTimer = 0.0;
			}
		}
		break;

	case TransitionPhase::Revealing:
		if (g_TransTimer >= TRANS_FADE_TIME)
			g_TransPhase = TransitionPhase::Idle;
		break;

	default:
		break;
	}
}

bool SceneTransition_IsActive()
{
	return g_TransPhase != TransitionPhase::Idle;
}
