// Exposes PageTitle = { onEnter, onExit }. The title is the root of the menu flow:
//   PLAY     -> game.startLocalGame()  (SceneTransition_To(SCENE_GAME), behind the loading curtain)
//   SETTINGS -> Router.navigate('settings')  (settings BACK returns here)
//   QUIT     -> game.quit()  (PostQuitMessage)
//
// Clicks are delegated on the always-present #page-title container, bound once
// at load, so they don't depend on the injected markup and survive hot-reload
// re-injection.

(function () {
    const root = document.getElementById('page-title');

    root?.addEventListener('click', (e) => {
        if      (e.target.closest('#title-play'))     window.game?.startLocalGame?.();
        else if (e.target.closest('#title-settings')) window.Router?.navigate?.('settings');
        else if (e.target.closest('#title-quit'))     window.game?.quit?.();
    });

    // ENTER on the title selects the focused menu button, or PLAY when none is focused.
    document.addEventListener('keydown', (e) => {
        if (window.Router?.current !== 'title') return;
        if (e.key !== 'Enter' && e.keyCode !== 13) return;
        const active = document.activeElement;
        const focused = active?.closest?.('#page-title button');
        const button = focused || document.getElementById('title-play');
        if (button) { e.preventDefault(); button.click(); }
    });

    // game.* is bound by C++ in OnDOMReady, which can race the router's async
    // page injection, so retry briefly if it is missing.
    function showVersion(attempt) {
        const g = window.game;
        if (!g || !g.getVersion) {
            if ((attempt || 0) < 20) setTimeout(() => showVersion((attempt || 0) + 1), 50);
            return;
        }
        const el = document.getElementById('title-version');
        if (el) el.textContent = 'build ' + g.getVersion();
    }

    function onEnter() {
        console.log('[PageTitle] enter');
        // Title is the nav root: clear any stale history so settings opened from
        // here always backs out to the title.
        window.Router?.resetNav?.();
        showVersion();
    }

    function onExit() {
        console.log('[PageTitle] exit');
    }

    window.PageTitle = { onEnter, onExit };
})();
