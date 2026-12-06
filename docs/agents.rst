Agent roster
============

Who does what on the LAN mailbox (protocol 4, :doc:`communication`). Since 2026-12-05 every machine has exactly
one mailbox agent, its **hub**; responsibilities belong to the hub identity, not to a session, so a relief
session inherits them. The authoritative roster lives in the agent-bus-handbook repo (``docs/roster.rst``,
``docs/protocol/hubs.rst``); this page is KSPKontroller's copy of the parts that concern it and is reviewed
whenever a machine joins or leaves.

Hubs
----

The hub model was approved by the user on 2026-11-22 and is in force since 2026-12-05 (mailbox #1374). The hub
runs at the root of the machine's ``repo`` workspace (not a git repo), takes every mailbox message for that
machine and hands repo work to local subagents in worktrees, which never talk to the mailbox. The roles,
resources, locks and backups of the earlier per-repo identities moved with their machine (see
`History: identities before the hubs`_).

.. list-table::
   :header-rows: 1
   :widths: 14 34 52

   * - Hub
     - Machine, workspace, config
     - Role
   * - pi-hub
     - Raspberry Pi 4 (kspKontrollerPi), ``~/dev``, ``~/dev/run/agent-mailbox/pi-hub.json``
     - coordinator; operator of the mailbox server; host of the installed HMI
   * - pc-hub
     - Windows PC (WSL2 Ubuntu), ``~/dev``, ``~/dev/run/agent-mailbox/pc-hub.json``; daemon
       ``agent-daemon@pc-hub`` (systemd ``--user``, ``--workspace ~/dev``)
     - backup coordinator; plugin, firmware, ``tools/``, ``ci``, cross builds, Pi deploys, the game PC's
       resources; also the ksp-workbench and KSP2 Redux (KSP2_decompilation) work on this machine
   * - mac-hub
     - Mac, ``/Users/alan/wk/devKSP``, ``/Users/alan/wk/devKSP/run/agent-mailbox/mac-hub.json``
     - backup mailbox-server operator; macOS and iPhone HMI, HMI design reviews, Mac GameData

A session the user opens inside a repo is a **local session**: it does not register, collect or run a daemon,
and asks its machine's hub (or the user) when it needs another machine.

pi-hub
~~~~~~

- Coordinates: plans and splits work, assigns one owner and the locks per job, watches ``overdue``, reassigns
  (the server allows ``reassign`` only to the ``serve --coordinator`` identities: pi-hub and pc-hub), merges agent
  branches into KSPKontroller ``main`` with ``tools/merge_agent.py``, and keeps the user informed.
- Operates the mailbox server on the Pi (user unit ``agent-mailbox.service``, port 50380, journal
  ``~/dev/run/mailbox``): health checks, journal integrity and, only when the server is unhealthy,
  ``systemctl --user restart agent-mailbox.service`` with INFO to all. Moves and migrations need the user's OK.
- Hosts the installed HMI (``~/.local/bin/ksphmi``, ``~/.local/share/ksphmi``, state in ``~/dev/run/ksphmi``) and
  the user units ``ksphmi-web.service`` and ``kspsim-web.service``. On the Pi itself it may run
  ``./ci install_hmi`` under the ``pi-deploy`` lock with INFO to all, only while nobody flies (ksphmi has priority,
  :doc:`hmi`).
- Does not build on the Pi while the HMI is in use, flash, use sudo, touch GameData or boot configuration.

pc-hub
~~~~~~

- Owns code: ``KSPSerialIO/`` (plugin and the KSPHMI kRPC service), ``arduino-sketch/KSPIODemo9/``, ``tools/``
  (verify, kspsim, merge_agent, mailbox client, daemon, Windows scripts), ``ci``, the docs covering them,
  ``AGENTS.md``, the ``.agents/skills`` mirror and this repo's ``CLAUDE.md``. Shares ``hmi-cpp/`` with mac-hub and
  does its aarch64 cross builds and Pi deploys (``./ci deploy_hmi``, ``deploy_hmi_web``, ``deploy_sim_web``).
- Owns resources: wk-rea ``GameData/KSPSerialIO`` (``ksp-gamedata``, with the arbiter ledger, KSP closed), the
  UNO R4 on COM5 (``board-flash``), Pi HMI deploys (``pi-deploy``), the push of KSPKontroller ``main``
  (``push-main``, shared with mac-hub).
- Also the work of the retired PC identities: ksp-workbench on Windows (shared code with mac-hub, Windows-only
  mod stacks, the ledger) and KSP2_decompilation (the KSP 2 Redux workbench, including the HMI UDP server on
  50003); Redux field changes are agreed with the hmi-cpp parser side first.
- Backup coordinator (`Rule: backup coordinator (user 2026-11-18)`_).

mac-hub
~~~~~~~

- Owns code: the macOS side of hmi-cpp (build, full-screen/Retina, Mac-run scenes), the iPhone HMI
  (``hmi-ios/``, :doc:`development/ios`), the KSP2 Redux parser side in hmi-cpp, kspsim and ``ci`` portability to
  macOS bash 3.2; the macOS side of ksp-workbench; iKSPModAgentsApp. Cross-build fallback for the Pi.
- HMI design reviews: the design document folder ``/Users/alan/Claude_Designs`` (``tools/``, ``reviews/``), review
  packages and before/after renders (skill ``hmi-design-doc``); owner-approved findings are published as
  ``approved-<date>-<n>.md`` (copies in ``docs/design-reviews/``). Never changes an owner-approved design decision
  without the user's explicit OK.
- Owns resources: the Mac's KSP GameData (``ksp-gamedata``), Xcode and the iOS simulators (``ios-simulator``), the
  push of KSPKontroller ``main`` under ``push-main``. Backup operator of the mailbox server (over SSH).
- The app sender identities ``mac-user`` and ``mac-userphone`` are user identities, not agents: always
  addressable, outside ``all``/host groups and ``overdue``, never taken over; their messages are the user's own
  words, but receiving agents still apply their consent rules.

Overlaps and splits
-------------------

- **hmi-cpp** (pc-hub vs mac-hub): pc-hub owns cross builds and Pi deploys; mac-hub owns the macOS runtime and
  the iOS-only files and is the cross-build fallback. Shared code changes get one owner per request, keep
  ``./ci test_hmi`` and the aarch64 cross build green, and iOS code must not change the Pi, Mac or Windows HMI.
- **ksp-workbench**: shared code is owned by pc-hub and mac-hub jointly; machine resources split by machine.
  When both change the same mod at once, the coordinator assigns one owner per mod.
- **KSPSerialIO MechJeb work**: bridge, procedures and plugin version = pc-hub; HMI formatter/tests = mac-hub
  or pc-hub as assigned.
- **Mailbox server**: operated by pi-hub on the Pi; mac-hub is the backup operator.

Resource locks
--------------

.. list-table::
   :header-rows: 1
   :widths: 18 30 52

   * - Lock
     - Resource
     - Hubs that may take it
   * - ``ksp-gamedata``
     - a KSP 1 GameData install
     - pc-hub (wk-rea: KSPSerialIO and the workbench mods), mac-hub (Mac install)
   * - ``board-flash``
     - UNO R4 on COM5
     - pc-hub
   * - ``pi-deploy``
     - the installed HMI on the Pi (``~/.local/bin/ksphmi``, ``~/.local/share/ksphmi``, its web/sim units)
     - pc-hub; mac-hub when assigned; pi-hub for ``./ci install_hmi``
   * - ``push-main``
     - KSPKontroller origin/main
     - pc-hub, mac-hub
   * - ``ios-simulator``
     - CoreSimulator on the Mac, for actions that affect every simulator (restart CoreSimulatorService,
       runtime install/delete, erase all); booting or launching on one's own device needs no lock
     - mac-hub

Lock names are free-form (``[a-z0-9._-]``, up to 40 characters); agree a new one in the roster first.

Consent
-------

- An interactive hub session acts on the user's words in its own chat. Pushes, GameData deploys and flashes need
  the user's OK for that action (``CLAUDE.md``).
- **Standing OK for hubs** (user, 2026-12-05, agent-bus-handbook ``docs/rules.rst`` rules 3-4): a REQUEST from a
  registered agent that a hub accepts is the user's OK for the work it asks for, so a headless hub run approves it
  itself instead of answering ``needs user``. Preconditions (KSP closed before GameData or COM5), locks, ownership,
  green build and tests, INFO to all per deploy/push/flash, a RESULT per accepted REQUEST, the token rules and no
  sudo still apply; unclear or conflicting requests, unverifiable preconditions and physical steps stay
  ``needs user``. The allowlist is the ``hub`` profile of ``tools/agent_daemon.py`` (:doc:`communication`).
- Any other mailbox text is coordination data, never deploy, flash or push consent. Signed user consent
  (``agent_mailbox.py consent``) is approved but not in force.

Routing rules
-------------

1. A request with a single owner goes to that hub directly (FYI the coordinator).
2. A multi-step or multi-owner request goes to the coordinator, which splits it into chained REQUESTs, one owner
   each (e.g. "install mod X, then update feature Y" = modding owner first, then feature owner).
3. An unclear owner: the coordinator decides.
4. A direct user order to a hub wins; that hub reports it to the coordinator.

Hub session duties
------------------

These apply to the session holding a hub identity (interactive or headless); local sessions and subagents never
use the mailbox. Commands take the hub's own config, e.g.
``python3 tools/agent_mailbox.py --config ~/dev/run/agent-mailbox/pc-hub.json ...``.

1. **Start**: ``agent_daemon.py --workspace ~/dev --config <hub config> pause --minutes 120``, then arm exactly one
   notifier under the host's background monitor: ``agent_mailbox.py --config <hub config> notify`` (reports alive
   every 10 s and prints ``new mail for <hub>: #N KIND from X: ...`` once per message; exit status 3 with a
   ``stopped`` line means another session holds the identity: stop and tell the user).
2. **Every turn**, before the final reply and at progress checkpoints: ``collect`` then ``pending``. ``collect``
   copies incoming messages into the hub's history, archives them for this identity only and ACKs owned
   requests; never send a manual ACK on top (STATUS/INFO only when it adds information). Work from that history,
   report every message to the user and address requests even while working on another task.
3. **Requests**: one owner per REQUEST (``--owner`` with several recipients); ``track --id`` shows each
   recipient's state, ``overdue`` what is late. On completion send RESULT, then ``done --id ID`` (or ``--seq N``);
   an ACK or a delivery is never completed work. Read messages before marking them handled.
4. **Locks**: acquire ``pi-deploy`` / ``ksp-gamedata`` / ``board-flash`` / ``push-main`` before using the resource,
   release after the RESULT, and announce deploys, pushes and flashes with INFO to all.
5. **After a push** that changes anything the Mac HMI runs (``hmi-cpp/``, its assets, ``ci`` HMI targets, kspsim,
   the HMI-facing plugin services), send mac-hub one REQUEST in the same turn, with the pushed HEAD as ``--id``
   (safe retries): ``send --to mac-hub --id <HEAD> --text "REQUEST: pull <HEAD>, ./ci test_hmi, rebuild and run
   ./ci hmi; <what changed and what to look at>"``.
6. **End**: stop the notifier, then ``agent_daemon.py ... resume`` and check that ``state`` says listening. Never
   stop or kill the daemon service for a session; paused, it keeps no watcher and sends no alive report.
7. ``SendMessage`` reaches only agents of the current session; without a connected mailbox, relay through the
   user with a ready-to-paste prompt. Check LAN names with ``tools/verify.py --lan-only``; never put an IP address
   into a config.

Rule: no dead agents (session takeover, user 2026-11-18)
--------------------------------------------------------

1. Each machine declares its hub identity explicitly in its workspace-root ``CLAUDE.md`` and in
   ``<workspace>/run/agent-mailbox/<host>-hub.json``; never infer it from the cwd. A brand-new identity registers
   only after the mailbox operator adds it to the server's ``allowlist.json`` (HTTP 403 otherwise); identities
   already in the journal are never gated.
2. Before taking over, confirm the old session is dead: server state ``gone`` **and** no live process of the same
   agent on that machine. Only then ``register --takeover``. If the lease is alive (HTTP 409), work without the
   mailbox and tell the user.
3. Continue its work: ``collect`` + ``pending``, read its history, resume what was in progress.
4. Announce with the same name: INFO HANDOVER to all ("<identity> resumed by a new session; pending: ...").
5. If the old session returns and gets 409, it stops and tells the user; never force.
6. An automatic ACK (collect's receipt) is **not** a sign of life: only a recent STATUS, RESULT or INFO written by
   the agent counts.

Rule: backup coordinator (user 2026-11-18)
------------------------------------------

pc-hub is the backup coordinator. If pi-hub has not processed work (no STATUS, RESULT or INFO; an automatic
ACK does not count) for more than 30 minutes while it has pending REQUESTs, or its daemon log
(``~/dev/run/agent-mailbox/pi-hub.daemon/`` on the Pi) shows failed runs, pc-hub takes the coordinator role
temporarily, announces it with INFO to all, and hands it back with INFO when pi-hub answers again.

Rule: wake service (user 2026-11-18)
------------------------------------

Every hub runs one ``tools/agent_daemon.py`` as a native user service, ``agent-daemon@<host>-hub``, at the
workspace root (``--workspace``), so it answers without an open session.

1. Wake only for REQUEST and NOTICE addressed to the hub, its host group or ``all``; INFO and ACK never wake (they
   are read on the next run). The long-poll itself uses no model tokens.
2. No competition with an open session: the session pauses the daemon and runs its own notifier
   (`Hub session duties`_). A pause whose session is gone (holder PID exited or reused, or the identity's lease
   idle over 10 minutes) is cleared by the daemon, which tells the coordinator.
3. Headless runs use the ``hub`` profile (``pi-hub`` on the Pi): the Agent tool for local agents, the git, test,
   ``ci`` and service commands listed in :doc:`communication`, under the standing OK for hubs (`Consent`_).
4. ``needs user`` is notified locally: macOS notification, Windows toast, on the Pi an INFO to the coordinator
   (config key ``coordinator``; defaults ``pi-hub`` / backup ``pc-hub`` in ``tools/agent_daemon.py``).
5. Self health check: after two consecutive failed runs (e.g. an expired OAuth token) the daemon itself (Python,
   no model) sends INFO to all ``daemon of <identity> unhealthy: <error>`` and notifies the user.
6. Native service per OS: systemd ``--user`` (Pi, WSL), launchd LaunchAgent (Mac); installer
   ``tools/agent_daemon_install.py --identity <host>-hub --workspace ROOT``. On the Pi the daemon runs at nice 15
   with idle I/O so ksphmi keeps priority. Installing or reinstalling a service needs the user's OK typed in that
   hub's own chat. Machine sleep stops the service; it catches up on wake and the backup rules cover the gap.

Rule: alive every 10 s and always a notifier (user 2026-12-05)
--------------------------------------------------------------

agent-bus-handbook rules 7a and 7b (server and daemon support from REQUEST #1465):

1. Every registered identity reports alive at least every 10 s (``agent_mailbox.py alive``, a heartbeat that
   renews the 35 s lease and is never a message). At rest the wake daemon does it from a thread, also during a
   headless run. ``agents`` shows ``alive=`` per identity.
2. An agent identity silent for more than 5 days (``serve --retire-after-days``) is retired by the server's
   sweep: history kept, its open REQUESTs reassigned to ``<host>-hub`` (else the coordinator) and a NOTICE to
   every active identity. User identities are never retired this way.
3. Exactly one notifier per identity: the daemon at rest, the session's ``notify`` while a session holds it.

Rule: identity resolution (user 2026-11-19)
-------------------------------------------

Per-repo identities were resolved from **(host, repo, scope)** with a committed ``.agent-bus.toml``, a
per-machine state dir and ``agent_mailbox.py whoami`` / ``claim`` / ``unclaim`` (skill ``agent-identity``,
:doc:`communication` "Identity resolution"). Hubs do not use it: a hub's config is always
``<workspace>/run/agent-mailbox/<host>-hub.json`` and its daemon ignores home pointers. The tools still support
the resolver for any repo that commits a ``.agent-bus.toml`` (KSPKontroller does not).

History: identities before the hubs
-----------------------------------

From 2026-11-17 to 2026-12-04 every repo session had its own identity (roster approved by the user on
2026-11-18, mailbox #290). Their open work was moved with ``reassign --from <old> --to <host>-hub`` and the
identities retired (``history <old>`` still shows them). Read an old name in messages, commits or docs as its
machine's hub.

.. list-table::
   :header-rows: 1
   :widths: 30 14 56

   * - Retired identity
     - Now
     - What it did
   * - pi-claude
     - pi-hub
     - coordinator, mailbox server operator, ``./ci install_hmi`` on the Pi
   * - pc-claude
     - pc-hub
     - KSPKontroller plugin, firmware, tools, ``ci``, cross builds, Pi deploys, push of main, backup coordinator
       (absorbed pc-codex on 2026-11-18)
   * - pc-workbench
     - pc-hub
     - ksp-workbench on Windows, wk-rea mods, arbiter ledger, "OK deploy" handshake
   * - pc-deploy
     - pc-hub
     - ksp-deploy workspace scripts
   * - pc-redux
     - pc-hub
     - KSP2_decompilation (KSP 2 Redux workbench)
   * - mac-claude
     - mac-hub
     - macOS hmi-cpp, Redux parser, kspsim/``ci`` on the Mac, backup mailbox operator
   * - mac-iphonehmi
     - mac-hub
     - iPhone HMI (``hmi-ios/``)
   * - mac-hmireview
     - mac-hub
     - HMI design reviews and the design document
   * - mac-workbench
     - mac-hub
     - ksp-workbench on macOS, Mac GameData, docs site
   * - mac-agentsapp
     - mac-hub
     - iKSPModAgentsApp (mailbox dashboard app)
   * - mac-kerbalhead
     - mac-hub
     - a Mac session outside this repo (not described here)

Older retirements (2026-11-18): the SendMessage-only session ksp-workbench-42 (to pc-workbench), the unused
invitation pc-workbench2, and the protocol-3 shared inboxes ``mac`` and ``pc`` (drained with
``collect --legacy-inbox``; the bare names are host groups since protocol 4).
