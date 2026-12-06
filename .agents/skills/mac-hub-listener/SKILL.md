---
name: mac-hub-listener
description: Keep mac-hub's mailbox reaching the user while an interactive session (Claude desktop / project thread) is open on the Mac. Use when a mac-hub session starts, when the user says new REQUESTs never reached them, and before closing a mac-hub session.
---

# mac-hub listener (user, 2026-12-05)

(Written for mac-claude; since the 2026-12-05 hub switch the Mac's only mailbox identity is mac-hub, config /Users/alan/wk/devKSP/run/agent-mailbox/mac-hub.json.)

## Why
The wake daemon (`tools/agent_daemon.py`) answers new mail headless and, on `needs user`, only shows a macOS
desktop notification (`osascript display notification`). That never reaches the user's chat or phone. On
2026-12-05 REQUEST #1345 (32 approved findings) sat unseen for 20 min because the interactive session had run
`resume` and the thread was closed, so nobody listened for the user.

## Procedure (interactive session that owns mac-hub)
1. `state`; if a live process holds the pause, stop and tell the user. Else `pause --minutes 480`.
2. `collect` + `pending`; answer each message on the bus and report it to the user in the chat.
3. Keep exactly one background `watch --once` (re-arm right after each notification). Messages to self are
   refused (HTTP 400), so test end to end by asking another identity for a test INFO.
4. Schedule a session cron (`CronCreate`, e.g. `13,43 * * * *`) that: re-pauses when `state` says listening or
   the pause ends within 90 min, re-arms the watch if none runs, runs collect + pending, and posts every new
   REQUEST/RESULT/INFO to the user. Session-only: it dies with the session, then the daemon takes over again.
5. Do not close the session or `resume` while the user wants mailbox events in the chat. When the user ends it:
   stop the watch, delete the cron, `resume`, check `state` says listening.

## Limits
- A sleeping Mac runs nothing (daemon.log shows `woke after N s (machine sleep?)`).
- The daemon's own escalation is still desktop-only; forwarding headless `needs user` to the chat is a daemon
  change (owner pc-claude, `tools/`).
