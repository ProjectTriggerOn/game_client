// Exposes PagePause = { onEnter, onExit }. The buttons only change GameState
// through game.* verbs; C++ UIPolicy_Apply derives the page and input level from
// GameState. Esc belongs to gameplay, so there is no key handler here (two
// consumers would ping-pong).
//
// Clicks are delegated on the always-present #page-pause container and bound
// once at load. Binding in onEnter would be fragile: Router.show skips onEnter
// when the page is already current, so a failed bind would never be retried.

(function () {
    const VERBS = {
        'pause-resume':   () => window.game?.resume?.(),
        'pause-settings': () => window.game?.openSettings?.(),
        'pause-quit':     () => window.game?.returnToTitle?.(),
    };

    document.getElementById('page-pause')?.addEventListener('click', (e) => {
        for (const id in VERBS) {
            if (e.target.closest('#' + id)) { VERBS[id](); return; }
        }
    });

    window.PagePause = {
        onEnter() { console.log('[PagePause] enter'); },
        onExit()  { console.log('[PagePause] exit'); },
    };
})();
