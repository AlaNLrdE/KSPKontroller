---
name: agent-identity
description: Resolving, claiming and releasing a mailbox identity by (host, repo, scope) with tools/agent_identity.py and agent_mailbox.py whoami/claim/unclaim, the per-machine state dir and the daemon home pointer. Use when a session starts or ends on the mailbox bus, when a config path is not found, or when changing identity resolution.
---

## Commands

- `agent_mailbox.py whoami`: prints the resolution (host file, `.agent-bus.toml`, scope, branch, head, config
  candidates, home.json). Sends nothing; exit 2 when nothing resolves. Run it first when unsure.
- `agent_mailbox.py claim`: session start. Exit 3 and no change when a live local session (home.json or the daemon
  pause names a running process) or a live lease elsewhere (409) holds the identity: report it, never force.
- `agent_mailbox.py unclaim`: session end; resumes the daemon, keeps the worktree in home.json.
- Without `--config` every command uses the resolved identity; `--identity NAME` picks one of a comma list.

## Facts and gotchas

- host comes from `<state dir>/host`, never the hostname. State dir: `AGENT_BUS_STATE`, `%APPDATA%\agent-bus`,
  `~/.config/agent-bus` (Pi: `~/dev/run/agent-mailbox`). `build/agent-mailbox/` is only the fallback.
- The toml search stops at the first directory with `.git`: a worktree created from a branch without
  `.agent-bus.toml` resolves nothing (use `AGENT_IDENTITY` or `--config`).
- A tie between two entries is an error by design: make one entry more specific (deeper `subdir`, exact `branch`).
- The session file is per config, so a dead local session and the daemon share it: the live-local-pid check in
  home.json and the pause holder is what protects a running session, not the server lease.
- Headless daemon runs set `AGENT_DAEMON_RUN=1`; claim/unclaim are no-ops there (a hook would otherwise pause the
  daemon that started the run).
- A home.json worktree that was deleted stops headless runs and sends one `INFO ... unhealthy` to all: claim again
  from an existing worktree.
- Tests: `IdentityResolutionTest` and the claim tests in `tools/test_agent_mailbox.py`, `HomePointerTest` in
  `tools/test_agent_daemon.py`. In the Bash tool, Python test strings with many backslashes get mangled in heredocs:
  write edit scripts with the Write tool and build backslashes with `chr(92)`.
- Installing a copy of the mailbox (server in ~/.local/lib/agent-mailbox, or any other folder): copy `tools/agent_identity.py` next to `agent_mailbox.py`. Since 9388126 it is imported from the script's own folder; the Pi server's first restart on 9388126 crashed with `ModuleNotFoundError: agent_identity` (mailbox #942).
- WSL2 in NAT mode cannot resolve `NAME.local` (no nss-mdns, no sudo): `getent hosts kspKontrollerPi.local` fails and the client said "Name or service not known" while Windows resolved it. Since agent/wsl-mdns the client (`url_opener()`/`WslHTTPConnection` in `agent_mailbox.py`, used by every command, watch and the daemon) falls back, only on WSL and only for `.local` names after `socket.gaierror`, to `powershell.exe Resolve-DnsName -Type A` (5 s timeout, IPv4 validated, cache 60 s) and connects to that IP with the Host header and config still naming the host. `verify.py --lan-only` uses the same resolver and prints `(via Windows Resolve-DnsName)` when it answered. Never put the IP into a config. Tests: `tools/test_agent_wsl_resolve.py`.
- Signed user consent (2026-11-22, approved, not in force): the server copy also needs `tools/p256.py` next to
  `agent_mailbox.py`. It is imported lazily, so a missing copy does not crash the server: CONSENT is refused and
  `/health` reports `"consent": 0`. Signers must emit canonical JSON exactly as Python's
  `json.dumps(sort_keys=True, separators=(',', ':'), ensure_ascii=False)`; Swift's JSONSerialization escapes `/`
  as `\/` unless `.withoutEscapingSlashes` is set, and the server refuses that as non-canonical.

## Machine hubs (in force since 2026-12-05; handbook docs/protocol/hubs.rst, docs/agents.rst)

- Hubs do not use the (host, repo, scope) resolution above: the config is always
  `<workspace>/run/agent-mailbox/<host>-hub.json` (pc-hub `~/dev/run/agent-mailbox/pc-hub.json`). The resolver stays
  for repos that commit a `.agent-bus.toml`; KSPKontroller does not, so `whoami` here resolves nothing unless
  `AGENT_IDENTITY` or `--config` is given.

- `agent_daemon.py --workspace ROOT` runs `<host>-hub` at the `repo` workspace root (not a git repo). Config
  `<root>/run/agent-mailbox/<host>-hub.json` is looked up first, tools home defaults to `<root>/ksp1/KSPKontroller`,
  home pointers are ignored. A hub without `--workspace`, or `--workspace` with a per-repo identity, refuses to run.
  Installer: `agent_daemon_install.py --identity pc-hub --workspace ~/dev install --dry-run` (`--repo` excluded).
- Hub profile: the Agent tool is allowed; `git -C` read forms and `worktree add` for every checkout found under the
  root (depth 3, skipping `.repo`, `run`, `build`, dot dirs, and nothing below a checkout). The repo list and the
  `Agent(<name>)` denies for agent files whose frontmatter sets `permissionMode` are computed when the daemon
  starts: restart the daemon after adding a repo or such an agent file.
- `isolation: worktree` cannot work at the root: the hub creates worktrees with `git -C <repo> worktree add`.
  Subagents have the run's rules, so they cannot `git commit` either; the interactive hub commits.
- Order for an old identity: `reassign --from <old> --to <host>-hub`, then `retire <old>` (retire refuses while it
  owns REQUESTs; a REQUEST the hub itself sent is skipped). `serve --coordinator` must list the hub that
  reassigns. `history <old>` still shows a retired identity; texts closed by the retirement are kept in receipts.
- The installer's other-OS dry run derived the home from the tools path's grandparent (`/home/u/dev` for
  `~/dev/ksp1/KSPKontroller`); it now takes `/home/<u>` or `/Users/<u>`.
