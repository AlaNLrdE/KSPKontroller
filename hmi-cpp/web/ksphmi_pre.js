// Part of ksphmi.js (Emscripten --pre-js, docs/hmi.rst "HMI in the browser"): the browser-thread side of the
// HMI's sockets (src/webnet.cpp), its canvas (src/webout.cpp) and the files the page prepares before main().
//
// The page (web/app.js) or a Node test sets, before loading ksphmi.js:
//   Module.ksphmiSocketBase  "wss://host:8443/ws/" (default: this page's origin + /ws/)
//   Module.ksphmiCanvas      the <canvas> that shows the HMI (none in Node: the HMI draws off-screen)
//   Module.ksphmiLocalConfig text of /run/config.local.toml (kRPC address and ports, no discovery)
//   Module.ksphmiEnv         extra environment variables
// This code also runs in every pthread worker; only the browser thread uses it.

function ksphmiHeap() {
  // With pthreads and memory growth the views must follow the (shared) buffer: never keep one.
  return new Uint8Array(wasmMemory.buffer);
}

Module.ksphmiNet = {
  socks: {},
  base: function () {
    if (Module.ksphmiSocketBase) return Module.ksphmiSocketBase;
    return (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + '/ws/';
  },
  event: function (id, kind, ptr, size) {
    if (Module._ksphmi_net_event) Module._ksphmi_net_event(id, kind, ptr, size);
  },
  // One WebSocket per TCP connection (/ws/tcp/PORT) or per UDP port (/ws/udp/PORT); see ksphmi_web.py.
  open: function (id, udp, port) {
    var self = this;
    var s = { ws: null, queue: [], opened: false };
    this.socks[id] = s;
    try {
      s.ws = new WebSocket(this.base() + (udp ? 'udp/' : 'tcp/') + port);
    } catch (e) {
      delete this.socks[id];
      this.event(id, 3, 0, 0);
      return;
    }
    s.ws.binaryType = 'arraybuffer';
    s.ws.onopen = function () {
      s.opened = true;
      for (var i = 0; i < s.queue.length; ++i) s.ws.send(s.queue[i]);
      s.queue = [];
      self.event(id, 1, 0, 0);
    };
    s.ws.onmessage = function (e) {
      if (!(e.data instanceof ArrayBuffer)) return;
      var d = new Uint8Array(e.data);
      var p = Module._malloc(Math.max(1, d.length));
      ksphmiHeap().set(d, p);
      self.event(id, 2, p, d.length);
    };
    s.ws.onclose = function () {
      if (self.socks[id] !== s) return;
      delete self.socks[id];
      self.event(id, 3, 0, s.opened ? 1 : 0);
    };
  },
  send: function (id, ptr, size) {
    var bytes = ksphmiHeap().slice(ptr, ptr + size);  // a copy: WebSocket.send refuses shared memory
    Module._free(ptr);
    var s = this.socks[id];
    if (!s) return;
    if (s.opened) s.ws.send(bytes);
    else s.queue.push(bytes);
  },
  close: function (id) {
    var s = this.socks[id];
    if (!s) return;
    delete this.socks[id];
    try { s.ws.close(); } catch (e) { /* already closing */ }
  },
};

if (Module.ksphmiCanvas) {
  // One frame: the ARGB8888 surface (0xAARRGGBB words) -> the canvas' RGBA bytes, opaque.
  Module.ksphmiBlit = function (ptr, w, h, pitch) {
    var canvas = Module.ksphmiCanvas;
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
      Module.ksphmiImage = null;
      if (Module.ksphmiResized) Module.ksphmiResized();
    }
    var ctx = Module.ksphmiContext || (Module.ksphmiContext = canvas.getContext('2d', { alpha: false }));
    var img = Module.ksphmiImage || (Module.ksphmiImage = ctx.createImageData(w, h));
    var src = new Uint32Array(wasmMemory.buffer, ptr, (pitch >> 2) * h);
    var dst = new Uint32Array(img.data.buffer);
    var stride = pitch >> 2;
    for (var y = 0; y < h; ++y) {
      var s = y * stride, d = y * w;
      for (var x = 0; x < w; ++x) {
        var p = src[s + x];
        dst[d + x] = 0xff000000 | ((p & 0xff) << 16) | (p & 0xff00) | ((p >>> 16) & 0xff);
      }
    }
    ctx.putImageData(img, 0, 0);
    Module.ksphmiFrames = (Module.ksphmiFrames || 0) + 1;
    if (Module.ksphmiFrames === 1 && Module.ksphmiFirstFrame) Module.ksphmiFirstFrame();
  };
}

Module.preRun = [].concat(Module.preRun || [], [function () {
  ENV.KSPHMI_APP_DIR = '/app';
  ENV.XDG_CACHE_HOME = '/cache';
  ENV.HOME = '/home';
  if (Module.ksphmiLocalConfig) {
    FS.mkdirTree('/run');
    FS.writeFile('/run/config.local.toml', Module.ksphmiLocalConfig);
    ENV.KSPHMI_LOCAL_CONFIG = '/run/config.local.toml';
  }
  var extra = Module.ksphmiEnv || {};
  for (var k in extra) ENV[k] = String(extra[k]);
  // main() runs in a pthread whose ENV is its own: it imports these (webout.cpp, import_environment).
  var names = ['KSPHMI_APP_DIR', 'XDG_CACHE_HOME', 'HOME', 'KSPHMI_LOCAL_CONFIG'].concat(Object.keys(extra));
  Module.ksphmiEnvText = names.filter(function (n) { return ENV[n] !== undefined; })
    .map(function (n) { return n + '=' + ENV[n]; }).join('\n');
  // Disk caches (vessel models, body looks, terrain) persist in IndexedDB when the browser has it.
  FS.mkdirTree('/cache');
  FS.mkdirTree('/home');
  // Emscripten 3.x/4.x exposes IDBFS as a global (linked by -lidbfs.js); FS.filesystems is gone (Chrome, 2026-12-04:
  // "Cannot read properties of undefined (reading 'IDBFS')" stopped the page after the download).
  var idbfs = typeof IDBFS !== 'undefined' ? IDBFS : (FS.filesystems && FS.filesystems.IDBFS);
  if (typeof indexedDB !== 'undefined' && idbfs) {
    try {
      FS.mount(idbfs, { autoPersist: true }, '/cache');  // saved when a cache file is closed
      addRunDependency('ksphmi-idbfs');
      FS.syncfs(true, function (err) {
        if (err) console.warn('ksphmi: cache not loaded from IndexedDB', err);
        removeRunDependency('ksphmi-idbfs');
      });
      var save = function () { FS.syncfs(false, function () {}); };
      setInterval(save, 60000);
      if (typeof addEventListener === 'function') addEventListener('pagehide', save);
    } catch (e) {
      console.warn('ksphmi: no IndexedDB cache', e);
    }
  }
}]);
