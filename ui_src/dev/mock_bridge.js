// Browser stand-in for the C++ JS bridge, so the UI can be iterated on in
// Chrome/Edge without launching the game. Loaded by dev.html only.
//
// Provides window.game.* mocks, a top-right overlay showing the current page
// with page-switch buttons, and F1=hud / F2=title (mirroring the debug keys in
// main.cpp). Apart from onDisplayRevertTick, the window.on* callbacks are
// never fired.

(function () {
    'use strict';

    const STORAGE_KEY = 'triggeron_ui_mock_config';

    // Should match the defaults in config/config.toml.
    const DEFAULT_CONFIG = {
        'client.window_width':  1920,
        'client.window_height': 1080,
        'input.sensitivity':    0.002,
        'input.invert_y':       true,
        'audio.master':         0.8,
        'audio.sfx':            1.0,
        'audio.ui':             0.8,
        'audio.music':          0.6,
        'audio.ambient':        0.5,
        'display.mode':         'windowed',
        'display.width':        1920,
        'display.height':       1080,
        'display.aspect_ratio': 'all',
        'display.monitor_index':0,
        'display.vsync':        true,
        'display.max_fps':      0,
        'network.mode':         'mock',
        'network.map':          'yard',
        'network.server_port':  7777,
        'network.local_host':   '127.0.0.1',
        'network.remote_host':  '127.0.0.1',
    };

    // Canned monitor/mode enumeration, standing in for the C++ DXGI query.
    const MOCK_MONITORS = [
        { index: 0, name: '\\\\.\\DISPLAY1', primary: true,
          desktop: { width: 2560, height: 1440, refresh: 144 },
          modes: [
            { width: 3440, height: 1440 }, { width: 2560, height: 1440 },
            { width: 2560, height: 1080 }, { width: 1920, height: 1200 },
            { width: 1920, height: 1080 }, { width: 1680, height: 1050 },
            { width: 1600, height: 900 },  { width: 1280, height: 1024 },
            { width: 1280, height: 720 },  { width: 1024, height: 768 },
          ] },
        { index: 1, name: '\\\\.\\DISPLAY2', primary: false,
          desktop: { width: 1920, height: 1080, refresh: 60 },
          modes: [
            { width: 1920, height: 1080 }, { width: 1600, height: 900 },
            { width: 1280, height: 720 },  { width: 1024, height: 768 },
          ] },
    ];

    // Mock C++-owned revert countdown (setInterval stand-in for Display::Update).
    let revertTimer = null;
    function stopRevert() { if (revertTimer) { clearInterval(revertTimer); revertTimer = null; } }
    function startRevert() {
        stopRevert();
        let left = 15;
        window.onDisplayRevertTick?.(left);
        revertTimer = setInterval(() => {
            left -= 1;
            if (left <= 0) { stopRevert(); window.onDisplayRevertTick?.(0); }
            else window.onDisplayRevertTick?.(left);
        }, 1000);
    }

    function loadConfig() {
        try {
            const raw = localStorage.getItem(STORAGE_KEY);
            return raw ? { ...DEFAULT_CONFIG, ...JSON.parse(raw) } : { ...DEFAULT_CONFIG };
        } catch (e) {
            return { ...DEFAULT_CONFIG };
        }
    }

    let config = loadConfig();

    window.game = {
        setState(name) {
            console.log('[mock] game.setState', name);
            window.Router?.show?.(name);
        },
        quit() {
            console.log('[mock] game.quit');
            alert('[mock] game.quit() called');
        },
        startLocalGame() {
            console.log('[mock] game.startLocalGame');
            window.Router?.show?.('hud');
        },
        returnToTitle() {
            console.log('[mock] game.returnToTitle');
            window.Router?.show?.('title');
        },
        nextMatch() {
            // The real bridge reconnects and rebuilds the scene behind the
            // loading curtain; here only the page swaps.
            console.log('[mock] game.nextMatch');
            window.Router?.show?.('hud');
        },
        getConfig(key) {
            return key in config ? config[key] : null;
        },
        setConfig(key, value) {
            console.log('[mock] game.setConfig', key, '=', value);
            config[key] = value;
        },
        saveConfig() {
            console.log('[mock] game.saveConfig → localStorage');
            localStorage.setItem(STORAGE_KEY, JSON.stringify(config));
        },
        getDisplayInfo() {
            return JSON.stringify({
                current: {
                    mode:    config['display.mode'],
                    width:   config['display.width'],
                    height:  config['display.height'],
                    monitor: config['display.monitor_index'],
                    vsync:   config['display.vsync'],
                    maxFps:  config['display.max_fps'],
                    aspect:  config['display.aspect_ratio'],
                },
                monitors: MOCK_MONITORS,
            });
        },
        applyDisplaySettings(mode, w, h, monitor) {
            console.log('[mock] applyDisplaySettings', mode, w, h, monitor);
            config['display.mode'] = mode;
            config['display.width'] = w;
            config['display.height'] = h;
            config['display.monitor_index'] = monitor;
            startRevert();   // show the confirm dialog + countdown
        },
        confirmDisplaySettings() {
            console.log('[mock] confirmDisplaySettings');
            stopRevert();
            window.onDisplayRevertTick?.(0);
            localStorage.setItem(STORAGE_KEY, JSON.stringify(config));
        },
        revertDisplaySettings() {
            console.log('[mock] revertDisplaySettings');
            stopRevert();
            window.onDisplayRevertTick?.(0);
        },
        getPlayerList() {
            return [
                { id: 1, name: 'You',   team: 'RED',  ready: true  },
                { id: 2, name: 'Bot 1', team: 'RED',  ready: true  },
                { id: 3, name: 'Bot 2', team: 'BLUE', ready: false },
                { id: 4, name: 'Bot 3', team: 'BLUE', ready: true  },
            ];
        },
        getVersion() {
            return 'mock-dev / ' + new Date().toISOString().slice(0, 10);
        },
        // Stands in for C++ UIPolicy_DerivePage. There is no GameState in the
        // browser, so it always boots to title.
        getBootPage() {
            return 'title';
        },
        log(msg) {
            console.log('[ui]', msg);
        },
    };

    window.addEventListener('keydown', (e) => {
        if (e.key === 'F1') { e.preventDefault(); window.game.setState('hud');   }
        if (e.key === 'F2') { e.preventDefault(); window.game.setState('title'); }
    });

    function buildOverlay() {
        const div = document.createElement('div');
        div.id = 'mock-dev-overlay';
        div.style.cssText = `
            position: fixed; top: 8px; right: 8px; z-index: 99999;
            background: rgba(0, 0, 0, 0.78); color: #6cf;
            padding: 10px 14px; min-width: 180px;
            font: 11px/1.45 'Consolas', monospace;
            border: 1px solid #6cf; border-radius: 4px;
            pointer-events: auto; user-select: none;
        `;
        div.innerHTML = `
            <div style="color:#6cf; font-weight:bold; margin-bottom:6px;">MOCK BRIDGE</div>
            <div>page: <span id="mock-cur" style="color:#fff;">?</span></div>
            <div style="margin-top:6px;">
                <button data-page="title" style="margin-right:4px;">title</button>
                <button data-page="hud">hud</button>
            </div>
            <div style="margin-top:6px; color:#888;">F1=hud  F2=title</div>
        `;
        document.body.appendChild(div);

        div.querySelectorAll('button').forEach((b) => {
            b.style.cssText = `
                background: #222; color: #6cf; border: 1px solid #6cf;
                padding: 2px 8px; font: 11px monospace; cursor: pointer;
            `;
            b.addEventListener('click', () => window.game.setState(b.dataset.page));
        });

        setInterval(() => {
            const el = document.getElementById('mock-cur');
            if (el) el.textContent = window.Router?.current || '?';
        }, 200);
    }

    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', buildOverlay);
    } else {
        buildOverlay();
    }

    console.log('[mock_bridge] loaded — game.* stubbed, F1/F2 bound, overlay attached.');
})();
