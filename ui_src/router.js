// SPA page switching, page lifecycle hooks and markup preloading.
//
// Two ways pages change:
//   - State-driven (game scene): C++ UIPolicy_Apply calls Router.show(name);
//     the page is a pure function of GameState, with no nav stack.
//   - Navigation-driven (menus/lobby): Router.navigate(name) / back() keep a
//     small history so a shared page (e.g. settings) returns to wherever it
//     was opened from.
//
// PAGES maps the logical page name used everywhere else (#page-NAME,
// window.PageName, Router.show, C++ ShowPage) to its markup path under pages/,
// so pages can move between folders without touching call sites.

(function () {
    const PAGES = {
        'title':    'title',        // top-level / title scene
        'settings': 'settings',     // shared (game pause + future lobby)
        'hud':      'game/hud',     // game scene
        'pause':    'game/pause',   // game scene
        'result':   'game/result',  // game scene end screen (RESULT GameState)
        'editor':   'editor',       // level editor viewport overlay
        // future: 'lobby-home': 'lobby/home', 'armory': 'lobby/armory', ...
    };

    const names = () => Object.keys(PAGES);
    const cap   = (s) => s.split('-').map(w => w[0].toUpperCase() + w.slice(1)).join('');
    const hook  = (n) => window['Page' + cap(n)];   // 'lobby-home' → window.PageLobbyHome
    const el    = (n) => document.getElementById('page-' + n);

    const Router = {
        current: null,
        stack: [],              // navigation history (navigation-driven scenes only)
        ready: null,            // Promise resolved once all page markup is loaded

        // Low-level switch: show exactly one page, hide the rest. Does NOT touch
        // the nav stack. C++ (state-driven) and the boot/reload path use this.
        show(name) {
            if (!(name in PAGES)) {
                console.warn('[Router] unknown page:', name);
                return;
            }
            if (this.current === name) return;

            if (this.current) hook(this.current)?.onExit?.();

            names().forEach((p) => el(p).classList.add('hidden'));
            el(name).classList.remove('hidden');

            this.current = name;
            hook(name)?.onEnter?.();
        },

        // Navigation-driven: remember where we are, then go to `name`.
        // Use this from menu/lobby buttons so back() can return here.
        navigate(name) {
            if (this.current && this.current !== name) this.stack.push(this.current);
            this.show(name);
        },

        // Pop the nav history and return there. No-op if the stack is empty.
        back() {
            const prev = this.stack.pop();
            if (prev) this.show(prev);
        },

        // Clear nav history (call when a scene takes over via state-driven control).
        resetNav() {
            this.stack.length = 0;
        },
    };

    // Hot-reload helper: re-insert a stylesheet <link> with a cache-bust query
    // so an edited CSS file is re-fetched without a full page reload.
    window.reloadCSS = function (path) {
        const links = document.querySelectorAll('link[rel=stylesheet]');
        for (const l of links) {
            // Match the query-stripped href: after the first reload the link
            // already carries a ?t= cache-bust.
            if (l.href.split('?')[0].endsWith(path)) {
                const clone = l.cloneNode();
                clone.href = l.href.split('?')[0] + '?t=' + Date.now();
                l.parentNode.replaceChild(clone, l);
                return;
            }
        }
    };

    window.Router = Router;

    // Menu click sound, from one capture-phase listener for the whole SPA:
    // some buttons (title -> SETTINGS, settings BACK) navigate purely in JS and
    // never reach a C++ verb. uiClick is optional so the browser harness and
    // the window before the bridge is bound no-op.
    document.addEventListener('click', (e) => {
        if (e.target?.closest?.('button')) window.game?.uiClick?.();
    }, true);

    // Loading curtain: a top-most overlay outside the Router pages, so it stays
    // up across the page/scene switch underneath. C++ toggles it
    // (UI::SetCurtain) to mask the scene-transition hitch; the fade is CSS
    // (#curtain in shared.css). #curtain is static markup in index.html, so it
    // exists from DOMReady without waiting on the page fetches.
    window.Curtain = {
        show() { document.getElementById('curtain')?.classList.add('visible'); },
        hide() { document.getElementById('curtain')?.classList.remove('visible'); },
    };

    // Startup: inject every page's markup, then show the boot page. It comes
    // from C++ (game.getBootPage) so a hot-reload View::Reload lands on the page
    // matching the current GameState; 'title' in the browser harness or before
    // the bridge is bound.
    Router.ready = (async function init() {
        try {
            await Promise.all(names().map(async (name) => {
                const path = 'pages/' + PAGES[name] + '.html';
                const res = await fetch(path);
                if (!res.ok) {
                    console.error('[Router] failed to load ' + path, res.status);
                    return;
                }
                el(name).innerHTML = await res.text();
            }));
            console.log('[Router] all pages loaded');
            Router.show(window.game?.getBootPage?.() || 'title');
        } catch (e) {
            console.error('[Router] init failed:', e);
        }
    })();
})();
