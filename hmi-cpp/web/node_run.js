// Runs the web build of the HMI (ksphmi.js) in Node against a ksphmi_web.py service, without a browser:
//   node node_run.js BUNDLE_DIR WS_BASE OUT_PNG [ksphmi arguments...]
// e.g. node node_run.js build/hmi-web ws://127.0.0.1:8480/ws/ shot.png --seconds 8
// The HMI draws off-screen (no page), saves --screenshot in its in-memory file system, and this copies it to
// OUT_PNG. Used by ./ci test_hmi_web (tests/test_web_service.py, EndToEndTest).
'use strict';
const fs = require('fs');
const path = require('path');

const [bundle, base, out, ...rest] = process.argv.slice(2);
if (!bundle || !base || !out) {
  console.error('usage: node node_run.js BUNDLE_DIR WS_BASE OUT_PNG [ksphmi arguments...]');
  process.exit(2);
}

if (typeof WebSocket === 'undefined') {
  console.error('this Node has no global WebSocket (Node 22+ needed)');
  process.exit(2);
}
const shot = '/tmp/ksphmi-node.png';

async function main() {
  // The same session the page reads: the kRPC ports the service bridges.
  // A base ending in /ws/sim/ is the simulator page (?game=sim): its session names the simulator's ports.
  const session = base.replace(/^ws/, 'http').replace(/\/ws\/sim\/$/, '/api/session?game=sim').replace(/\/ws\/$/, '/api/session');
  const info = await (await fetch(session)).json();
  globalThis.Module = {
    ksphmiSocketBase: base,
    ksphmiLocalConfig: ['source = "krpc"', '[krpc]', `address = "${info.game}"`, `rpc_port = ${info.rpc_port}`,
      `stream_port = ${info.stream_port}`, 'discovery = false', '[audio]', 'enabled = false', ''].join('\n'),
    arguments: ['--screenshot', shot, ...rest],
    onExit: (code) => {
      try {
        fs.writeFileSync(out, Module.FS.readFile(shot));
        console.log(`node_run: wrote ${out} (exit ${code})`);
      } catch (e) {
        console.log(`node_run: no screenshot (exit ${code}): ${e}`);
      }
      setImmediate(() => process.exit(code));  // the UDP channel's WebSocket would keep Node running
    },
  };
  // Evaluated at global scope, as a page's <script> is: required as a CommonJS module, ksphmi.js would declare its
  // own `var Module` and never see this one.
  const file = path.resolve(bundle, 'ksphmi.js');
  globalThis.require = require;
  globalThis.__filename = file;
  globalThis.__dirname = path.dirname(file);
  require('vm').runInThisContext(fs.readFileSync(file, 'utf8'), { filename: file });
}
main().catch((e) => { console.error(`node_run: ${e}`); process.exit(1); });
