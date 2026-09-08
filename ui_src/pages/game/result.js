// Exposes PageResult = { onEnter, onExit }. Shown when a snapshot reports
// matchState == ENDED: C++ sets GameState to RESULT, which UIPolicy_Apply maps
// to 'result' at Modal level so the cursor is free.
//
// onMatchResult is global rather than tied to onEnter because the C++ push can
// arrive just before the page is shown. The buttons only call
// game.returnToTitle / game.nextMatch; the next game entry starts a fresh match
// (MockServer::ResetSession in mock mode, a reconnect in ENet mode).

(function () {
    function rosterHtml(arr) {
        return (arr || []).map((p) =>
            '<div class="sb-row' + (p.me ? ' sb-me' : '') + '">' +
            '<span>#' + p.id + '</span><span>' + p.k + ' / ' + p.d + '</span></div>'
        ).join('');
    }

    // C++ → JS: UI::PushMatchResult(json)
    //   { winner: 0|1|2, red: N, blue: N, scoreboard: { red:[...], blue:[...] } }
    window.onMatchResult = function (json) {
        let d;
        try { d = JSON.parse(json); } catch (e) { return; }

        const WIN_TEXT = ['RED WINS', 'BLUE WINS', 'DRAW'];
        const WIN_CLASS = ['w-red', 'w-blue', 'w-draw'];
        const wl = document.querySelector('#page-result .result-winner');
        if (wl) {
            wl.textContent = WIN_TEXT[d.winner] || 'MATCH OVER';
            wl.className = 'result-winner ' + (WIN_CLASS[d.winner] || '');
        }

        const r = document.querySelector('#page-result .result-red');
        if (r) r.textContent = d.red;
        const b = document.querySelector('#page-result .result-blue');
        if (b) b.textContent = d.blue;

        const sb = d.scoreboard || { red: [], blue: [] };
        const rb = document.querySelector('#page-result .sb-red .sb-rows');
        if (rb) rb.innerHTML = rosterHtml(sb.red);
        const bb = document.querySelector('#page-result .sb-blue .sb-rows');
        if (bb) bb.innerHTML = rosterHtml(sb.blue);
    };

    document.getElementById('page-result')?.addEventListener('click', (e) => {
        if (e.target.closest('#result-return')) window.game?.returnToTitle?.();
        // NEXT MATCH joins a fresh match on the same server (C++ reconnects
        // behind the loading curtain and rebuilds the scene). No page change
        // here; the curtain and UIPolicy_Apply decide what is shown next.
        else if (e.target.closest('#result-next')) window.game?.nextMatch?.();
    });

    window.PageResult = {
        onEnter() { console.log('[PageResult] enter'); },
        onExit()  { console.log('[PageResult] exit'); },
    };
})();
