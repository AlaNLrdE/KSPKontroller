// The KSP HMI page (docs/hmi.rst "HMI in the browser"): asks the Pi's web service (ksphmi_web.py) for the session,
// starts ksphmi.js (the C++ HMI as WebAssembly) on the canvas, forwards pointer, wheel and keys to it, and shows
// the READ-ONLY / CONTROL badge. Control needs the PIN; the service enforces it, this page only asks.
// ?game=sim targets the simulator on the Pi (kspsim-web.service) instead of the game PC: control without the PIN,
// and the badge links to the simulator's control page.
'use strict';

(function () {
  var canvas = document.getElementById('hmi');
  var status = document.getElementById('status');
  var lock = document.getElementById('lock');
  var pinbox = document.getElementById('pinbox');
  var session = null;
  var simulator = /(^|[?&])game=sim(&|$)/.test(location.search.slice(1));

  function show(text) {
    status.textContent = text;
    status.style.display = text ? 'flex' : 'none';
  }
  // Errors go on the page, not only to the console: the HMI's ERROR lines, exceptions, aborts (last 6 kept).
  var errorBox = document.getElementById('error'), errors = [];
  function fail(text) {
    errors.push(String(text));
    if (errors.length > 6) errors.shift();
    errorBox.textContent = errors.join('\n');
    errorBox.style.display = 'block';
  }
  errorBox.addEventListener('click', function () { errorBox.style.display = 'none'; errors = []; });
  window.addEventListener('error', function (e) { fail('error: ' + (e.message || e.error)); });
  window.addEventListener('unhandledrejection', function (e) { fail('error: ' + (e.reason && e.reason.message || e.reason)); });
  function mb(n) { return (n / 1048576).toFixed(1) + ' MB'; }

  // --- READ-ONLY / CONTROL ---------------------------------------------------------------------------------
  function badge(info) {
    session = info;
    if (info && info.simulator) {
      lock.textContent = 'SIMULATOR - control page';
      lock.className = 'control';
      lock.title = 'This page shows kspsim on the Pi, not the game. Click to open the simulator\'s control page.';
      return;
    }
    var control = info && !info.read_only;
    lock.textContent = control ? 'CONTROL (' + Math.ceil(info.unlocked_seconds / 60) + ' min) - lock' : 'READ-ONLY';
    lock.className = control ? 'control' : '';
    lock.title = control ? 'Commands reach the game. Click to go back to read-only.'
      : (info && info.pin_configured ? 'Read-only. Click to unlock control with the PIN.'
        : 'Read-only. No PIN is configured on the Pi ([web] pin in config.local.toml).');
  }
  function refresh() {
    return fetch('/api/session' + (simulator ? '?game=sim' : ''), { credentials: 'same-origin', cache: 'no-store' })
      .then(function (r) { return r.json(); }).then(function (info) { badge(info); return info; });
  }
  function post(path, body) {
    return fetch(path, { method: 'POST', credentials: 'same-origin', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {}) }).then(function (r) {
      return r.json().catch(function () { return {}; }).then(function (j) { j.ok = r.ok; return j; });
    });
  }
  lock.addEventListener('click', function () {
    if (session && session.simulator) { window.open(session.control_page, '_blank', 'noopener'); return; }
    if (session && !session.read_only) { post('/api/lock').then(refresh); return; }
    if (session && !session.pin_configured) { alert(lock.title); return; }
    document.getElementById('pinerr').textContent = '';
    pinbox.style.display = 'flex';
    document.getElementById('pin').value = '';
    document.getElementById('pin').focus();
  });
  document.getElementById('pincancel').addEventListener('click', function () { pinbox.style.display = 'none'; });
  document.getElementById('pinform').addEventListener('submit', function (e) {
    e.preventDefault();
    post('/api/unlock', { pin: document.getElementById('pin').value }).then(function (j) {
      if (!j.ok) { document.getElementById('pinerr').textContent = j.error || 'refused'; return; }
      pinbox.style.display = 'none';
      refresh();
      canvas.focus();
    });
  });
  setInterval(refresh, 30000);

  // --- canvas size: the page's pixels (capped), shown letter-boxed ---------------------------------------------
  function pageSize() {
    var dpr = Math.min(window.devicePixelRatio || 1, 2);
    var w = Math.round(window.innerWidth * dpr), h = Math.round(window.innerHeight * dpr);
    var scale = Math.min(1, 2560 / w, 1600 / h);  // software frames: keep them affordable
    return [Math.max(640, Math.round(w * scale)), Math.max(400, Math.round(h * scale))];
  }
  function place() {
    if (!canvas.width) return;
    var s = Math.min(window.innerWidth / canvas.width, window.innerHeight / canvas.height);
    var w = canvas.width * s, h = canvas.height * s;
    canvas.style.width = w + 'px';
    canvas.style.height = h + 'px';
    canvas.style.left = (window.innerWidth - w) / 2 + 'px';
    canvas.style.top = (window.innerHeight - h) / 2 + 'px';
  }
  window.addEventListener('resize', place);

  // --- input -> ksphmi_web_input (src/webout.cpp) ----------------------------------------------------------
  function send(type, a, b, c) {
    if (window.Module && Module.calledRun && Module._ksphmi_web_input) Module._ksphmi_web_input(type, a | 0, b | 0, c | 0);
  }
  function at(e) {
    var r = canvas.getBoundingClientRect();
    return [Math.round((e.clientX - r.left) * canvas.width / r.width),
            Math.round((e.clientY - r.top) * canvas.height / r.height)];
  }
  var held = 0;
  canvas.addEventListener('pointermove', function (e) { var p = at(e); send(1, p[0], p[1], held); });
  canvas.addEventListener('pointerdown', function (e) {
    canvas.focus();
    canvas.setPointerCapture(e.pointerId);
    var p = at(e), button = [1, 2, 3][e.button] || 1;
    held |= 1 << (button - 1);
    send(1, p[0], p[1], held);
    send(2, button, p[0], p[1]);
    e.preventDefault();
  });
  canvas.addEventListener('pointerup', function (e) {
    var p = at(e), button = [1, 2, 3][e.button] || 1;
    held &= ~(1 << (button - 1));
    send(3, button, p[0], p[1]);
  });
  canvas.addEventListener('contextmenu', function (e) { e.preventDefault(); });
  canvas.addEventListener('wheel', function (e) { send(4, e.deltaY < 0 ? 1 : -1); e.preventDefault(); },
    { passive: false });
  window.addEventListener('blur', function () { send(7); });

  // DOM key -> SDL keycode (the HMI reads keycodes, plus scancodes for , . /), as SDL's own Emscripten port does.
  var SDLK = { Escape: 27, Backspace: 8, Enter: 13, Tab: 9, ' ': 32, F5: 0x4000003e, F9: 0x40000042,
    Shift: 0x400000e1, Control: 0x400000e0, Alt: 0x400000e2 };
  var SCAN = { Comma: 54, Period: 55, Slash: 56 };
  function keycode(e) {
    if (e.code && /^Numpad\d$/.test(e.code)) {
      var n = +e.code.slice(6);
      return n === 0 ? 0x40000062 : 0x40000058 + n;  // SDLK_KP_0, SDLK_KP_1..9
    }
    if (e.code === 'NumpadEnter') return 0x40000058;
    if (e.code === 'NumpadAdd') return 0x40000057;
    if (e.code === 'NumpadSubtract') return 0x40000056;
    if (e.code === 'NumpadDecimal') return 0x40000063;
    if (SDLK[e.key] !== undefined) return SDLK[e.key];
    if (e.key && e.key.length === 1) return e.key.toLowerCase().charCodeAt(0);
    return 0;
  }
  function mods(e) { return (e.shiftKey ? 1 : 0) | (e.ctrlKey ? 0x40 : 0) | (e.altKey ? 0x100 : 0); }
  function key(type) {
    return function (e) {
      if (document.activeElement !== canvas || e.repeat) return;
      var k = keycode(e);
      if (!k) return;
      send(type, k, SCAN[e.code] || 0, mods(e));
      if (!e.metaKey) e.preventDefault();
    };
  }
  window.addEventListener('keydown', key(5));
  window.addEventListener('keyup', key(6));

  // --- start ---------------------------------------------------------------------------------------------------
  if (!window.crossOriginIsolated) {
    show('This page needs a cross-origin isolated context (HTTPS and the service\'s COOP/COEP headers).\n' +
         'Open it through ksphmi-web (https://<pi>:8443/), accept its certificate, and reload.');
    return;
  }
  refresh().then(function (info) {
    var size = pageSize();
    var config = [
      '# written by the web page (app.js) from /api/session; the Pi\'s service picks the game PC itself',
      'source = "krpc"',
      '[krpc]',
      'address = "' + String(info.game || 'game').replace(/[^A-Za-z0-9_.:-]/g, '') + '"',
      'rpc_port = ' + (info.rpc_port | 0),
      'stream_port = ' + (info.stream_port | 0),
      'discovery = false',
      '[audio]',
      'enabled = false',
      ''].join('\n');
    window.Module = {
      // The simulator's sockets go through /ws/sim/ (ksphmi_web.py bridges them to kspsim, not the game PC).
      ksphmiSocketBase: info.simulator ? (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/ws/sim/'
        : undefined,
      ksphmiCanvas: canvas,
      ksphmiLocalConfig: config,
      ksphmiResized: place,
      ksphmiFirstFrame: function () { place(); show(''); },
      arguments: ['--size', size[0] + 'x' + size[1]],
      print: function (t) { console.log(t); if (/ ERROR /.test(t)) fail(t); },
      printErr: function (t) { console.log(t); if (/ ERROR /.test(t)) fail(t); },
      setStatus: function (t) {
        if (!t || Module.ksphmiFrames) return;
        // The packager counts unpacked bytes against the gzip size: show the bytes only.
        var m = /Downloading data\.\.\. \((\d+)\/\d+\)/.exec(t);
        show('Loading the KSP HMI...\n' + (m ? 'Downloading data... ' + mb(+m[1]) + ' of about 63 MB' : t));
      },
      onAbort: function (what) { show(''); fail('The HMI stopped: ' + what + ' (reload the page)'); },
    };
    var script = document.createElement('script');
    script.src = 'ksphmi.js';
    script.onerror = function () { show('ksphmi.js is missing: build it with ./ci build_hmi_web.'); };
    document.body.appendChild(script);
  }).catch(function (e) { show('Cannot reach the web service: ' + e); });
})();
