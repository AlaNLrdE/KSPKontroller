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

// A small ws:// client (binary messages only) in place of Node's own WebSocket: Node 24.22's undici client aborted
// every upgrade in WSL (2026-12-04, "The operation was aborted" before the 101 arrived) while Python's worked.
class NodeWebSocket {
  constructor(url) {
    const u = new URL(url);
    this.binaryType = 'arraybuffer';
    this.readyState = 0;
    const net = require('net'), crypto = require('crypto');
    const key = crypto.randomBytes(16).toString('base64');
    const expect = crypto.createHash('sha1').update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC11B65').digest('base64');
    this.sock = net.connect(+u.port || 80, u.hostname, () => {
      this.sock.setNoDelay(true);
      this.sock.write(`GET ${u.pathname} HTTP/1.1\r\nHost: ${u.host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n` +
        `Sec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`);
    });
    let buf = Buffer.alloc(0), open = false;
    this.sock.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      if (!open) {
        const end = buf.indexOf('\r\n\r\n');
        if (end < 0) return;
        const head = buf.slice(0, end).toString();
        buf = buf.slice(end + 4);
        if (!/^HTTP\/1\.1 101/.test(head) || !head.includes(expect)) { this.sock.destroy(); return; }
        open = true;
        this.readyState = 1;
        if (this.onopen) this.onopen();
      }
      for (;;) {
        if (buf.length < 2) return;
        let n = buf[1] & 0x7f, at = 2;
        if (n === 126) { if (buf.length < 4) return; n = buf.readUInt16BE(2); at = 4; }
        else if (n === 127) { if (buf.length < 10) return; n = Number(buf.readBigUInt64BE(2)); at = 10; }
        if (buf.length < at + n) return;
        const op = buf[0] & 0x0f, payload = buf.slice(at, at + n);
        buf = buf.slice(at + n);
        if (op === 8) { this.sock.end(); return; }
        if ((op === 2 || op === 1 || op === 0) && this.onmessage) {
          this.onmessage({ data: payload.buffer.slice(payload.byteOffset, payload.byteOffset + payload.length) });
        }
      }
    });
    this.sock.on('close', () => { this.readyState = 3; if (this.onclose) this.onclose({ code: open ? 1000 : 1006 }); });
    this.sock.on('error', () => {});
  }
  send(data) {
    const p = Buffer.from(data.buffer ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength) : data);
    const mask = require('crypto').randomBytes(4);
    const n = p.length;
    const head = n < 126 ? Buffer.from([0x82, 0x80 | n])
      : n < 65536 ? Buffer.from([0x82, 0x80 | 126, n >> 8, n & 255]) : null;
    if (!head) throw new Error('message too large');
    for (let i = 0; i < n; ++i) p[i] ^= mask[i & 3];
    this.sock.write(Buffer.concat([head, mask, p]));
  }
  close() { this.sock.end(); }
}
globalThis.WebSocket = NodeWebSocket;
const shot = '/tmp/ksphmi-node.png';

async function main() {
  // The same session the page reads: the kRPC ports the service bridges.
  const info = await (await fetch(base.replace(/^ws/, 'http').replace(/\/ws\/$/, '/api/session'))).json();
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
