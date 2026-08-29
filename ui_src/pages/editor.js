// Level editor panels. Dock sizes come from C++ (onEditorLayout) because C++
// hit-tests the same numbers to route each click to the UI or the 3D viewport;
// this file only writes them into CSS variables.

(function () {
    const root = document.getElementById('page-editor');
    const ed   = () => window.editor;            // absent in the browser preview harness

    function el(id) { return document.getElementById(id); }

    // C++ -> page

    window.onEditorLayout = function (json) {
        let d;
        try { d = JSON.parse(json); } catch (e) { console.error('[PageEditor] bad layout', e); return; }
        const s = document.documentElement.style;
        s.setProperty('--dock-top-h',   d.topH   + 'px');
        s.setProperty('--dock-right-w', d.rightW + 'px');
    };

    window.onEditorStatus = function (json) {
        let s;
        try { s = JSON.parse(json); } catch (e) { console.error('[PageEditor] bad status', e); return; }

        root.querySelectorAll('#ed-tools .ed-btn').forEach((b) => {
            b.classList.toggle('active', b.dataset.tool === s.tool);
        });

        const snap = el('ed-snap');
        if (snap) snap.checked = !!s.snap;

        const undo = el('ed-undo'), redo = el('ed-redo');
        if (undo) undo.disabled = !s.canUndo;
        if (redo) redo.disabled = !s.canRedo;

        const counts = el('ed-counts');
        if (counts) counts.textContent =
            s.boxes + ' BOX   ' + s.models + ' MODEL   ' + s.colliders + ' COL';
    };

    // page -> C++

    root.addEventListener('click', (e) => {
        const btn = e.target.closest('button, [data-tool]');
        if (!btn || btn.disabled || !ed()) return;

        if (btn.dataset.tool) { ed().setTool(btn.dataset.tool); return; }

        switch (btn.id) {
            case 'ed-undo':   ed().undo();            break;
            case 'ed-redo':   ed().redo();            break;
            case 'ed-delete': ed().deleteSelection(); break;
            case 'ed-save':   ed().save();            break;
            case 'ed-reload': ed().reload();          break;
        }
    });

    root.addEventListener('change', (e) => {
        if (e.target.id === 'ed-snap' && ed()) ed().setSnap(e.target.checked);
    });

    // ROT is exchanged in DEGREES; C++ stores radians and converts on both
    // sides of the bridge, so this file never sees a radian.
    const FIELDS = ['pos', 'rot', 'scale', 'cmin', 'cmax'];

    function rowInputs(field) {
        const row = root.querySelector('.ed-row[data-field="' + field + '"]');
        return row ? Array.from(row.querySelectorAll('input')) : [];
    }

    function fmt(v) {
        // Trailing-zero-free fixed point: 2.5 not 2.5000, 0 not 0.0000.
        return String(Math.round(v * 10000) / 10000);
    }

    function fillRow(field, values) {
        const inputs = rowInputs(field);
        inputs.forEach((inp, i) => {
            // Never clobber the field being typed into: the gizmo pushes a
            // payload every frame while dragging.
            if (document.activeElement === inp) return;
            inp.value = fmt(values[i]);
        });
    }

    window.onEditorSelection = function (json) {
        let s;
        try { s = JSON.parse(json); } catch (e) { console.error('[PageEditor] bad selection', e); return; }

        // Null until router.js injects this page's markup, and a C++->JS
        // push must not throw.
        const xform  = el('ed-xform');
        const colSec = el('ed-collider');
        const nosel  = el('ed-nosel');
        const id     = el('ed-sel-id');

        if (!s.has) {
            if (xform)  xform.hidden = true;
            if (colSec) colSec.hidden = true;
            if (nosel)  nosel.hidden = false;
            if (id)     id.textContent = 'none';
            return;
        }

        if (nosel) nosel.hidden = true;
        if (id)    id.textContent = s.kind.toUpperCase() + ' #' + s.index;

        if (s.kind === 'collider') {
            if (xform)  xform.hidden = true;
            if (colSec) colSec.hidden = false;
            fillRow('cmin', s.collider.min);
            fillRow('cmax', s.collider.max);
            const g = el('ed-isground');
            if (g && document.activeElement !== g) g.checked = !!s.collider.isGround;
        } else {
            if (colSec) colSec.hidden = true;
            if (xform)  xform.hidden = false;
            fillRow('pos',   s.pos);
            fillRow('rot',   s.rot);
            fillRow('scale', s.scale);
        }
    };

    // Commit on change (blur after an edit, or Enter), never per keystroke, so
    // one edit is one undo step.
    root.addEventListener('change', (e) => {
        const inp = e.target;
        if (inp.tagName !== 'INPUT' || inp.type !== 'text' || !ed()) return;
        const row = inp.closest('.ed-row');
        if (!row) return;

        const field = row.dataset.field;
        if (!FIELDS.includes(field)) return;

        const v = rowInputs(field).map((i) => parseFloat(i.value));
        if (v.some((n) => !isFinite(n))) return;      // reject garbage; C++ keeps the old value
        ed().setTransform(field, v[0], v[1], v[2]);
    });

    root.addEventListener('change', (e) => {
        if (e.target.id === 'ed-isground' && ed()) ed().setColliderGround(e.target.checked);
    });

    // Enter commits (blur fires `change`); Escape restores the value cached on
    // focusin. A blanked field would stay empty, since PublishSelection dedupes
    // on content, and would make every later edit to that row fail isFinite.
    root.addEventListener('keydown', (e) => {
        if (e.target.tagName !== 'INPUT') return;
        if (e.key === 'Enter')  { e.target.blur(); }
        if (e.key === 'Escape') { e.target.value = e.target.dataset.prev || ''; e.target.blur(); }
    });

    // While a text field has focus C++ must ignore every editor hotkey, or
    // typing into it also triggers them and Ctrl+Z undoes the map instead of the
    // text. focusin/focusout bubble, unlike focus/blur.
    //
    // Gated on type === 'text' rather than tagName: WebKit focuses a checkbox
    // (#ed-snap, #ed-isground) on click, which would disable every hotkey until
    // the user clicked elsewhere.
    root.addEventListener('focusin',  (e) => {
        if (e.target.type === 'text') {
            e.target.dataset.prev = e.target.value;   // Escape restore target
            ed()?.setTextFocus?.(true);
        }
    });
    root.addEventListener('focusout', (e) => {
        if (e.target.type === 'text') ed()?.setTextFocus?.(false);
    });

    function onEnter() {
        // Clear a focus flag stranded by a previous visit or a hot reload; a
        // stale `true` disables every editor hotkey in C++.
        ed()?.setTextFocus?.(false);
        // The markup is injected asynchronously, after OnDOMReady has already
        // flushed C++'s pushes into the empty page, so ask for a fresh push now
        // that the panels exist.
        ed()?.refresh?.();
    }

    function onExit() {
        ed()?.setTextFocus?.(false);
        ed()?.setPointerCapture?.(false);
    }

    window.PageEditor = { onEnter, onExit };
})();
