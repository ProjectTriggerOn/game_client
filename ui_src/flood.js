// Load/stress test panel (Debug builds only). Drives game.setFloodDebug and
// polls game.getFloodStats for the readout. The panel builds its own DOM and
// stylesheet link, so index.html carries no flood markup and Release can leave
// flood.js and flood.css out of resource/ui. Shown/hidden from C++ via
// window.FloodPanel.show()/hide() (F8). Every bridge call is feature-checked,
// so it is inert where the API is absent (e.g. the browser mock).
(function () {
    var panel = null, statsTimer = null;

    function el(id) { return document.getElementById(id); }

    // Push the current control values to the C++ flood driver.
    function apply() {
        if (!window.game || !game.setFloodDebug) return;
        var on = el('flood-on').checked;
        var rate = parseInt(el('flood-rate').value, 10) || 0;
        var mode = parseInt(el('flood-mode').value, 10) || 0;
        el('flood-rate-val').textContent = rate;
        game.setFloodDebug(on, rate, mode);
        poll();
    }

    // Pull live stats (actual send rate + this client's snapshot interval).
    function poll() {
        if (!window.game || !game.getFloodStats) return;
        try {
            var s = JSON.parse(game.getFloodStats());
            el('flood-readout').textContent =
                'send ' + s.sendRate + '/s   snap ' + s.snapMs + 'ms' +
                '   fx ' + (s.fxDecals || 0) + 'D ' + (s.fxParticles || 0) + 'P';
        } catch (e) {}
    }

    function build() {
        if (!el('flood-css')) {
            var link = document.createElement('link');
            link.id = 'flood-css';
            link.rel = 'stylesheet';
            link.href = 'flood.css';
            document.head.appendChild(link);
        }
        var div = document.createElement('div');
        div.id = 'flood-panel';
        div.className = 'hidden';
        div.innerHTML =
            '<h3>FLOOD STRESS TEST (F8)</h3>' +
            '<div class="row"><label><input type="checkbox" id="flood-on"> flood on</label></div>' +
            '<div class="row"><span>rate</span>' +
                '<input type="range" id="flood-rate" min="60" max="100000" step="60" value="2000">' +
                '<span id="flood-rate-val">2000</span>/s</div>' +
            '<div class="row"><span>mode</span>' +
                '<select id="flood-mode">' +
                    '<option value="0">valid (L1/L3)</option>' +
                    '<option value="1">junk (L3)</option>' +
                    '<option value="2">oversized (L2)</option>' +
                '</select></div>' +
            '<div id="flood-readout">send 0/s   snap 0ms</div>' +
            '<div class="hint">fx = bullet holes / live particles</div>' +
            '<div class="hint">load runs in background; F8 to close &amp; observe</div>';
        document.body.appendChild(div);
        return div;
    }

    function wire() {
        panel = el('flood-panel') || build();
        el('flood-on').addEventListener('change', apply);
        el('flood-rate').addEventListener('input', apply);
        el('flood-mode').addEventListener('change', apply);
    }

    window.FloodPanel = {
        show: function () {
            if (!panel) wire();
            if (panel) panel.classList.remove('hidden');
            poll();
            if (!statsTimer) statsTimer = setInterval(poll, 250);
        },
        hide: function () {
            if (panel) panel.classList.add('hidden');
            if (statsTimer) { clearInterval(statsTimer); statsTimer = null; }
        }
    };
})();
