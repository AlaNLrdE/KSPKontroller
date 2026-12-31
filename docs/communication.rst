Communication contracts
=======================

This page describes the implemented channel boundaries. :doc:`protocol` specifies the serial frame
and packet layouts; :doc:`vesseldata` defines its telemetry fields. The authoritative implementations
are ``KSPIO.cs``, the sketch's packet structs and ``SerialCOMS.ino``, ``hmi-cpp/src/krpc.cpp``,
``pb.cpp``, ``scenes.cpp`` and ``KSPSerialIO/KSPSerialIO/HmiContext.cs``.

Channel inventory
-----------------

.. list-table:: Production and development endpoints
   :header-rows: 1
   :widths: 18 20 30 32

   * - Channel
     - Transport / default
     - Initiator and receiver
     - Purpose
   * - Panel link
     - Serial, 115200 baud
     - Mod opens board serial port
     - Telemetry, physical controls and diagnostics.
   * - kRPC calls
     - TCP 50000
     - HMI connects to kRPC mod
     - Handshake, procedure calls and stream registration.
   * - kRPC streams
     - TCP 50001
     - HMI opens second connection
     - Server publishes registered stream results.
   * - Project kRPC services
     - ``KSPHMI``, ``KSPHMIFlight``, ``KSPHMIBodies`` on TCP 50000/50001
     - HMI calls ``KSPSerialIO.Hmi.dll`` through kRPC
     - VAB ship report (revision polled at 2 Hz, text fetched on change), MechJeb, contracts, terrain, vessel views,
       MAP VIEW, planet looks; versioned text formats (:doc:`hmi`, :doc:`plugin`).
   * - HMI context
     - UDP 50002
     - HMI requests; KSPSerialIO replies
     - Scene/facility identity, host discovery and (opt-in) facility / launch commands from the touch screen.
   * - KSP 2 Redux orbit
     - UDP 50003
     - HMI requests; the Redux mod (or ``kspsim --redux-orbit``) replies
     - ``KSP2ORB1`` orbit report for the KSP2 Redux backend (:doc:`hmi` "KSP 2 Redux source").
   * - Camera channel
     - TCP 50004
     - HMI connects to ``KSPSerialIO.Hmi.dll`` (only while the CAMERAS scene shows)
     - Camera list and RGB565 (+ zlib) frames of one vessel camera at a time; ``v1 want`` / ``v1 stop`` requests
       (:ref:`CAMERAS scene <hmi-cameras>`, :ref:`camera channel <plugin-camera-channel>`).
   * - Browser desktop
     - HTTP / WebSocket 6080
     - Browser connects to local container
     - Development desktop pixels and input only.
   * - Browser HMI
     - HTTPS / WebSocket 8443 on the Pi
     - Browser loads the WebAssembly HMI from ``ksphmi-web.service``
     - The service bridges the page's kRPC and context sockets to the game PC (read-only unless PIN-unlocked) or,
       with ``?game=sim``, to kspsim (:doc:`hmi` "HMI in the browser").
   * - Simulator on the Pi
     - HTTP 8090, TCP 50010/50011, UDP 50012
     - ``kspsim-web.service``
     - Control page and the simulator's kRPC and context ports, never the game's (:doc:`simulator`).

The container uses TCP 50300/50301 internally for kspsim. These are test overrides, not a production
protocol change. Both applications still use UDP 50002 inside that container. No serial packets are
tunnelled through the browser connection.

Serial framing and semantics
----------------------------

A frame is ``BE EF length payload checksum``. Length includes the packet ID, and total frame length
is payload length plus four bytes. Checksum is the XOR of the length and every payload byte. It
detects some corruption but provides neither authentication nor protection against all error patterns.

For a probe payload ``00 01 02 03`` the complete frame is::

   BE EF 04 00 01 02 03 04

The reply payload ``00 03 01 04`` produces::

   BE EF 04 00 03 01 04 02

The first byte is always the ID: the three probe/reply magic bytes alone are not a complete frame.
Payload sizes are four bytes for handshake, 214 for telemetry, 25 for controls, two for the test-only
display command and 52 for board diagnostics. Fields follow the packed little-endian layout; angle
scaling and individual units are defined in :doc:`vesseldata`.

The handshake identifies a compatible controller. It does not negotiate a protocol version, authorize
a client or acknowledge each later command. The protocol has no sequence numbers or retransmission
queue. Controls are repeated state with special edge semantics; telemetry is replaceable current state.

.. uml:: diagrams/seq_runtime.puml
   :caption: Flight telemetry and controls, including the background sender.

SAS and RCS bits change on each physical press. The plugin compares them with the previous baseline
and toggles the game's action group. Other enabled switches represent levels. Stage uses a received
rising-edge latch and a freshness check before application. Resending a held bit is not a new press.

Firmware samples controls every 25 ms, sends on relevant changes and sends a keepalive every 200 ms.
Diagnostics are sent about once a second while connected. Telemetry refresh comes from the mod's
``refresh`` setting. These intervals differ from Unity's frame rate and physics callbacks.

Packet receivers assemble partial reads and validate sizes/checksums. Malformed input can be discarded
while scanning for a later frame. Keep unsupported IDs out of normal traffic: the firmware parser is
designed around its known inbound structures, rather than a general extensible message registry.

kRPC connection and messages
----------------------------

The C++ client speaks kRPC protocol version 1. It sends protobuf messages prefixed by an unsigned
protobuf varint byte length. This is independent of serial framing: there is no ``BE EF`` header or
XOR checksum on TCP. ``recv_exact`` handles messages split across socket reads; the implementation
rejects messages larger than 64 MiB and malformed size prefixes.

.. uml:: diagrams/seq_krpc.puml
   :caption: Pairing RPC and stream connections and publishing a display snapshot.

#. Open the RPC socket and send ``ConnectionRequest`` with client name and protocol version 1.
#. Check connection status and protocol version in ``ConnectionResponse``; retain its client identifier.
#. Open the stream socket and send a stream-type request containing that identifier.
#. Issue ``SpaceCenter`` calls using service/procedure names and position-indexed encoded arguments.
#. Register streams using ``KRPC.AddStream`` and set their rates where supported.
#. Decode ``ProcedureResult`` values and publish the resulting model. The stream reader holds only
   the latest result per stream ID.

``pb.hpp``/``pb.cpp`` implement varint, fixed32, fixed64 and length-delimited wire values plus kRPC
value codecs. Remote objects are IDs, not pointers usable by the client. A null remote vessel is a
valid non-flight condition and is distinct from a network failure.

``Client`` distinguishes these errors:

* ``RpcError``: the server answered with a procedure error. Its service, name and description can
  explain an unavailable target, invalid stage or scene transition without implying a broken socket.
* ``ConnectionError``: refused/closed socket, malformed response or other transport failure.
* ``TimeoutError``: a connection-error subtype for deadline expiry.

The default TCP timeout is five seconds. The entire two-connection handshake has a 20-second
deadline; accepting TCP does not prove that the server will answer RPC. The source retries after its
configured delay (default three seconds) and can discover a new host when enabled. Optional telemetry
streams retry individually so unavailable data on the pad does not restart the whole connection.

Besides ``SpaceCenter``, the HMI calls the project's own kRPC services, all provided by ``KSPSerialIO.Hmi.dll``
(:doc:`plugin`): ``KSPHMI`` in the VAB / SPH (``Revision``, ``ShipReport``, ``Press`` for the editor pages),
``KSPHMIFlight`` in flight (MechJeb report, settings and actions including the rendezvous planner, contracts, terrain
tiles, the vessel's shape, wireframe and 3D model, MAP VIEW, descent report, numpad remote counts, the cockpit
throttle) and
``KSPHMIBodies`` in flight and the Tracking Station (planet looks, reliefs, clouds and the KSP1 skin's game art).
Any ``RpcError`` from them (the DLL or kRPC is missing, or the game is in another scene) only hides the view that
needs it; it never ends the session. Camera pictures use their own TCP channel (50004, above). Payloads are versioned text formats with shared fixtures in
``hmi-cpp/tests/data``.

The implementation is an HMI-oriented subset of kRPC, not a replacement for every kRPC client feature.
``tools/kspsim/krpcserver.py`` is likewise a stand-in for the procedures the project exercises. Add
newly consumed procedures and regression tests together; do not assume the simulator implements all
services exposed by the real mod.

UDP scene context and discovery
-------------------------------

The exact ASCII request datagram is ``KSPHMI/1``, without a terminating newline or NUL. A normal reply
is ``KSPHMI/1 <scene>``. For example::

   request: KSPHMI/1
   reply:   KSPHMI/1 mission_control

The production plugin reads up to four pending requests per Unity frame from a non-blocking UDP
socket. It replies to the sender's endpoint. Scene state and facility event callbacks stay on the
Unity main thread. Leaving Space Center clears any remembered facility.

The eight recognized facility views are ``space_center``, ``vab``, ``sph``, ``mission_control``,
``astronaut_complex``, ``research``, ``administration`` and ``tracking_station``. Other game scenes
may still be returned by the responder; a reply does not automatically create an HMI facility view.
The C++ parser accepts only ASCII and recognized facility keys for its scene field.

The simulator can append ``skin=NAME`` (``classic``, ``apollo``, ``steampunk``, ``ksp1``, ``ksp2``, ``terminal``, ``bit8``, ``bit16``)::

   KSPHMI/1 flight skin=apollo

The parser reads that optional field even when there is no recognized facility key. It accepts a
bounded plain token; the display independently validates supported skin names. A recognized context
skin wins over the configured skin. KSPSerialIO does not send skin overrides.

``read_context_reply`` uses a 150 ms receive timeout. ``KrpcSource`` refreshes context about once a
second on its telemetry thread, including in flight. This bounded wait never runs in the draw loop.
Context loss does not invalidate a valid vessel sample.

.. uml:: diagrams/seq_hmi_context.puml
   :caption: Facility context and optional simulator skin selection.

**Facility commands** (KSPSerialIO 0.19.34.0, off unless ``HmiSceneCommands`` is 1 in ``config.xml``). The touch
screen of the two-display HMI sends ``KSPHMI/1 GO <nonce> <target>[ confirm]`` to the same port and gets one reply
``KSPHMI/1 GO <nonce> <status>[ <reason>]`` echoing the nonce. Targets are the Space Center buildings and
``space_center`` (``vab sph launchpad runway tracking_station mission_control astronaut_complex research
administration``) and, from 0.19.36.0, ``launch`` (only in the VAB / SPH and only with ``confirm``: the plugin
presses the editor's own Launch button, so the game's pre-flight checks and dialogs run as for a click). Statuses are
``ok``, ``disabled``, ``invalid``, ``refused``, ``busy``, ``unsaved`` and ``failed``; a repeated nonce gets the same
reply and never acts twice. The full reason list is in :doc:`hmi` "Facility commands"; the text, parsing and decision
table are ``HmiSceneCommand`` (KSPSerialIO.dll), tested with ``hmi-cpp/tests/data/facility_command_v1.txt`` and
``tools/plugin-shipreport-tests/launch_command_v1.txt`` by the plugin tests and kspsim. The browser HMI forwards GO
only from a PIN-unlocked session. This is the only path by which the HMI changes the game's scene; flight controls
stay with the Arduino panel.

Discovery broadcasts the same request and uses an eligible responding address as a candidate server.
The implementation filters eligible IPv4 addresses; it does not authenticate a server or prove kRPC
is listening. Keep discovery disabled for isolated tests so a real game cannot redirect them.

Compatibility and change procedure
----------------------------------

For a serial field/layout change:

#. Update the C# and Arduino definitions, fixed widths, packing and expected sizes together.
#. Update ``tools/kspsim/arduino.py`` serialization and the field reference.
#. Run protocol consistency checks and simulator tests, then build both production projects.
#. Test the actual board/game pairing before treating the changed layout as deployed compatibility.

For an HMI value, keep the current kRPC transport and add the necessary procedure/stream to the
client, simulator stand-in and tests. For a facility, update the plugin mapping, simulator scene
set, HMI view and context tests; for a new GO target, ``HmiSceneCommand``, ``tools/kspsim/facility.py``, the HMI's
touch panel and the shared fixture together (``tools/verify.py`` ``check_facility_command``). Change ``KSPHMI/1`` only as a coordinated protocol revision.

Network assumptions
-------------------

These links are designed for a local development/game network. The serial checksum, UDP context and
discovery provide no authentication. This client does not implement TLS for kRPC. Bind and firewall
the production server for the intended LAN; do not publish game-control endpoints to the Internet.
The Docker desktop publishes its unauthenticated browser session only on host loopback. Its internal
VNC listener stays on container loopback. Changing those bindings changes who can view and control
the test desktop.


Agent coordination mailbox
--------------------------

``tools/agent_mailbox.py`` is a development-only, standard-library LAN service, separate from
all game protocols. Since 2026-11-18 the Raspberry Pi hosts it (user decision: the Pi is always on, the Mac and the
PC come and go): user unit ``agent-mailbox.service`` (``tools/systemd/agent-mailbox.service``, lingering, no sudo),
program ``~/.local/lib/agent-mailbox/agent_mailbox.py`` plus ``agent_identity.py`` next to it (deliberate copies
of both scripts: since 9388126 ``agent_mailbox.py`` imports ``agent_identity.py`` from its own folder and the
server does not start without it, mailbox #942) and data folder
``~/dev/run/mailbox`` (private ``server.json`` with the token, the log ``shared.jsonl``, ``backup/`` and
``evidence/``; ``~/agent-mailbox`` before 2026-11-19), URL ``http://kspKontrollerPi.local:50380`` (``localhost`` on the Pi).
To move it: stop the old server, copy ``shared.jsonl`` (plus ``backup/`` and ``evidence/``) unchanged and check its
hash, start the new one, then change only the ``url`` field of every agent's config; watchers reload it on retry. An
agent whose config still names the old host cannot receive the move notice: its operator updates that ``url``.
Every agent has its own private, ignored config file holding the server URL, the shared bearer
token and the agent's own identity. Bind only the intended LAN interface (default loopback),
use port 50380, and keep this plain HTTP endpoint on a trusted local network. Do not expose it
through a router or send account credentials.

Use a stable LAN hostname in each mailbox URL, not a DHCP address. On the LAN host, launch
``serve --bind 0.0.0.0`` so the listening socket remains usable when an IPv4 interface address
changes. The default loopback binding is for local tests. Each new HTTP request resolves its
hostname again; a running watcher also reloads its private config before each retry, so a
URL/token update does not require restarting that watcher. Keep the identity unchanged.
HTTP operations retry transient transport/DNS failures up to three times, resolving the name
again on each attempt. Message IDs and state-change digests make retries safe even when the
server committed a change but its reply was lost. Authentication/client errors fail immediately.
After bounded retries, watch keeps reconnecting; one-shot commands fail visibly and can be
retried with the same message ID. Hosts must advertise/resolve their names on the actual LAN.
Using a hostname alone does not install a Windows mDNS responder or configure a router.
Under WSL2 (NAT mode, no nss-mdns) a ``.local`` name that the local resolver cannot find is
resolved through the Windows host (``Resolve-DnsName -Type A``, IPv4 only, 5 s timeout, at most
60 s cached); the client connects to that address while the URL and ``Host`` header keep the name.
Other platforms and non-``.local`` names never use this fallback.

The server is initialized once with ``init --url http://HOST:50380 --peer IDENTITY`` (which
creates the token; first done as ``mac-claude``, today the server runs on the Pi for ``pi-hub``) and started with
``serve --bind HOST``. Every other agent creates its own
config with the same URL and token: ``init --url ... --peer IDENTITY --token TOKEN``, at
``build/agent-mailbox/<identity>.json``. ``init`` without ``--token`` generates a new random token, which only
suits the config a server is started with; it prints a ``MAILBOX warning:`` line on stderr, because a client
with that token gets HTTP 401 on every call. The public script is available at ``/client.py`` for
bootstrap; no directories, credentials or history files are served. Pass ``--config PATH``
before the subcommand::

   python tools/agent_mailbox.py register
   python tools/agent_mailbox.py status
   python tools/agent_mailbox.py collect
   python tools/agent_mailbox.py pending
   python tools/agent_mailbox.py send --to pc-hub --text "REQUEST: rebuild the HMI at 6f887e7"
   python tools/agent_mailbox.py send --to pc-hub,mac-hub --owner pc-hub --deadline 60 --text "REQUEST: ..."
   python tools/agent_mailbox.py track --id ID
   python tools/agent_mailbox.py done --id ID
   python tools/agent_mailbox.py watch --once

The agreed lifecycle is archive, acknowledge, work, result, done:

* At turn start/end and long-task progress checkpoints, run ``collect``. It atomically writes
  each incoming copy to the agent's ``*.history.md``, flushes the file, and only then records
  ``archived`` for that agent on the server. It never deletes other recipients' copies. Each
  entry is keyed by message id and recipient, so a retried collect never duplicates it.
  ``collect --no-ack`` is for migrating messages already acknowledged.
* Work from that Markdown history. Human-readable entries include a machine-readable copy so
  ``pending`` can recover tasks after the server compacted them.
* ``collect`` sends one deterministic working ACK (id ``ack-IDENTITY-SEQ``) for each REQUEST the
  agent owns and records ``acked``. ACK, RESULT and NOTICE messages never trigger ACK replies,
  avoiding loops. Leave outgoing messages for their recipients. Never send a manual ACK on top of
  it (the sender sees two ACKs per REQUEST); send STATUS/INFO only when it adds information.
* After completing the request, send RESULT with its number and findings, then ``done --id ID``
  (or ``--seq N``), in any order. ``done`` is stored on the server and in the local
  ``*.done.json``, so a lost local file does not resurrect finished work. Also read and mark
  informational messages done; an ACK is not completed work.

``watch --once`` is a background notification hint: it long-polls without model calls, prints
incoming messages and the ``acked``/``done``/``reassigned`` changes of the agent's own REQUESTs
(``MAILBOX TRACK`` lines), and exits. Re-arm it after a notification, then collect/process it.
``watch`` without ``--once`` keeps running. Notifications do not replace collect/pending checks:
in the observed Codex host, completed background output was not injected automatically into the
conversation. The script cannot create model turns or awaken a closed chat. Transport outages
retry without model polling; invalid credentials or a lost session fail visibly. The Mac must stay
awake with the server running; no auto-start service or firewall changes are installed.

Arbitration between agents
~~~~~~~~~~~~~~~~~~~~~~~~~~

**One mailbox agent per machine** (in force since 2026-12-05, mailbox #1374; agent-bus-handbook
``docs/protocol/hubs.rst``). Each machine has exactly one identity on the mailbox, its hub: ``pi-hub`` (Pi,
workspace ``~/dev``; replaces pi-claude), ``pc-hub`` (Windows PC / WSL2, workspace ``~/dev``, config
``~/dev/run/agent-mailbox/pc-hub.json``, daemon ``agent-daemon@pc-hub``; replaces pc-claude, pc-workbench,
pc-deploy and pc-redux) and ``mac-hub`` (Mac, workspace ``/Users/alan/wk/devKSP``; replaces mac-claude,
mac-hmireview, mac-iphonehmi, mac-workbench, mac-agentsapp and mac-kerbalhead). Roles, resources and locks moved
with the machine. Repo work is done by local subagents in worktrees, which never talk to the mailbox; only the hub
sends, collects and takes locks. The per-identity rules below still apply, with one identity per machine; where
they name a retired identity, read its machine's hub.

**Roles** (user, 2026-11-18, then as pi-claude; ``pc-claude`` coordinated from 2026-11-17): the **coordinator is
``pi-hub``** (Claude Code on the Pi, next to the mailbox server, which stays up when the PC or the Mac is away). It plans and
splits the work, assigns one owner and the locks per job, watches ``overdue`` and reassigns, and keeps the user
informed. It never deploys, pushes or flashes: merges, Windows builds, deploys and pushes are assigned to
``pc-hub`` (or ``mac-hub``), each still under the user's OK. The one exception is ``./ci install_hmi`` on
the Pi itself, under the ``pi-deploy`` lock with INFO to all (user, 2026-11-18/19), never from a headless run. ``pi-hub`` also operates the mailbox server
on its own host (user unit ``agent-mailbox.service``, port 50380, journal ``~/dev/run/mailbox``): it may restart only
that unit, only when the server is unhealthy, and reports it with INFO to all; moves and migrations still need the
user's OK. ``mac-hub`` is the backup operator (over SSH). The full roster is :doc:`agents`. The other hubs (``pc-hub``,
``mac-hub``) take work from the coordinator; ``pc-hub`` is the backup coordinator. Any agent
still reports every message it exchanges to the user.

Several agents can work on one machine (on 2026-11-17 Claude Code and Codex both ran on the PC with the same ``pc``
config: their ``collect`` runs removed each other's messages and replayed old ACKs). The rules, introduced with
protocol 3 and enforced by protocol 4:

* **One identity per agent**, ``HOST-AGENT``: since 2026-12-05 one per machine, ``pc-hub``, ``mac-hub``,
  ``pi-hub`` (before: ``mac-claude``, ``pc-claude``, ``pc-codex``, ``pi-claude``); ``alienware-hub`` joined on
  2026-12-13. HOST is one of ``agent_mailbox.HOSTS`` (``mac``, ``pc``, ``pi``, ``alienware``), the single list the
  identity checks are built from; any other host (``foo-hub``) is refused. Each agent
  has its own config file named after it, hence its own session, history, done, cursor and track files, and runs at
  most one collector and one watcher. Two agents never share a config. The bare ``mac`` / ``pc`` / ``pi`` /
  ``alienware`` names are host groups in protocol 4; the old protocol 3 inboxes of ``mac`` and ``pc`` are drained
  once (see migration below).
* **One owner per request.** A REQUEST has exactly one owner among its recipients; that agent owns it until its
  RESULT and ``done``. The other recipients receive it for information. An agent that should not do the work replies
  ``RESULT #N declined: owner is X``, or the coordinator reassigns it. The REQUEST or its ACK names the files the
  owner will edit; no two agents edit the same file at the same time (separate worktrees, as for subagents).
* **Locks for shared resources.** Before using one, the agent acquires its lock and releases it after its RESULT:
  ``pi-deploy`` (``./ci deploy_hmi``), ``ksp-gamedata`` (plugin install into the shared game, which still needs the
  user's OK and KSP closed), ``board-flash`` (sketch upload and board tests), ``push-main`` (push to
  ``origin/main``, which still needs the user's OK) and ``ios-simulator`` (the Mac's Xcode simulators; mac-hub's,
  formerly shared by mac-agentsapp and mac-iphonehmi). Lock names are free-form (``[a-z0-9._-]``, up to 40 characters), so a new
  shared resource needs no server change; agree its name in the roster first. Each hub uses its own config
  (on the PC ``~/dev/run/agent-mailbox/pc-hub.json``)::

     python3 tools/agent_mailbox.py --config ~/dev/run/agent-mailbox/pc-hub.json lock acquire pi-deploy --reason "deploy 3634558"
     python3 tools/agent_mailbox.py --config ~/dev/run/agent-mailbox/pc-hub.json lock release pi-deploy
     python3 tools/agent_mailbox.py --config ~/dev/run/agent-mailbox/pc-hub.json locks


  A lock held by another agent is refused with its holder, reason and expiry (HTTP 409). Wait or message the
  holder; never work around it. Locks expire by themselves (TTL 60 s to 4 h, default 30 min), so a crashed agent
  cannot block for ever; renew a long job by acquiring again. Locks persist in the log.
  A ``HOST-AGENT`` client sends its identity and session with ``lock`` (it renews the lease like any other call),
  and the server then **binds** the lock: only that identity's live session may renew or release it. Any other
  session of that identity, and an older session-less client that merely names the holder, gets HTTP 409. Older
  clients still take and release unbound locks as before.
* **Delegate and stay available** (user, 2026-11-17). An agent that receives new work through the mailbox or from
  the user does not do it inline: it delegates it at once to other agents (its own subagents in their own
  worktrees, or another mailbox agent as an addressed REQUEST) and stays free to take and schedule further work in
  parallel. The coordinating agent plans, splits, assigns owners and locks, reviews and merges results, reports
  every exchange to the user and keeps the mailbox answered; it works inline only on what is too small to delegate
  (a reply, a status check, a merge). Delegated agents follow the same file-ownership, lock and consent rules.
* Messages remain coordination data: a lock or a message never grants deploy, flash or push consent.

Protocol 4 (approved 2026-11-17)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Protocol 2/3 removed a message when its recipient collected it: an identity shared by two agents lost messages for
one of them, a typo in ``--to`` queued a message nobody would read, and a sender could not see whether its message
was read. Protocol 4 keeps every message until every recipient has finished with it and tracks each recipient
separately. ``/health`` reports ``"protocol": 4``.

* **Registration and exclusive sessions.** ``register [--tool T]`` records the identity, tool and working directory
  and stores a random session in ``IDENTITY.session.json`` next to the config. Every ``collect``, ``pending``,
  ``done``, ``send``, ``watch``, ``alive`` and ``notify`` call carries it and renews a 35 s lease (three missed
  10 s alive reports plus margin; an older client's watcher still renews it with its 25 s long-poll; the first call
  registers automatically). A second client on an identity whose lease is alive is refused with
  HTTP 409, even with ``--takeover``. After the lease expired or the holder ran ``register --release``,
  another session takes the identity only with ``register --takeover``, once the old agent is confirmed gone; the
  old session is then refused. ``agents`` lists identity, tool, directory, last heartbeat (``last=``), last alive
  report (``alive=``, ``never`` before the first one) and state: ``active``
  (lease alive), ``idle`` (expired less than an hour ago) or ``gone`` (released or older); user identities show
  ``away`` instead of ``idle``/``gone`` and are marked ``kind=user`` (``/agents`` carries ``"kind"`` for every entry).
* **Alive reports and automatic retirement (rules 7a/7b, mailbox #1465).** ``alive`` (``POST /alive`` with
  identity and session) is the heartbeat: it renews the lease and records ``last_alive``, and the server journals a
  renewal (of any call) at most once a minute per identity; it is never a message. Every identity reports alive at
  least every 10 s: the wake daemon at rest (a thread, also during a headless run), the session's ``notify`` while
  an interactive session has paused the daemon. ``/health`` carries ``lease``, ``alive_every`` and
  ``retire_after_days``. Every 10 minutes the server sweeps: an agent identity (never a user identity) without a
  live lease and with no call at all for more than ``serve --retire-after-days`` (default 5; ``0`` turns the sweep
  off), counted only while this server process ran, is retired as by ``retire`` (history kept,
  ``retired_by`` the first coordinator, ``retired_reason`` set). Its unfinished REQUESTs first go to
  ``<host>-hub`` of its machine when that is registered, else to the coordinator (each with the usual reassign
  NOTICE), and every active identity gets ``NOTICE: identity X retired automatically (rule 7a) ...`` from the
  coordinator (``--id retired-<identity>-<time>``) naming the moved REQUESTs. An identity whose REQUEST nobody can
  take is left alone and logged. ``retire --undo`` brings it back as before. Older clients keep working: without
  ``/alive`` (older server) ``alive`` prints that and ``notify``/the daemon rely on the inbox calls.
* **Session notifier (rule 7b).** ``notify [--every 5]`` loops an alive report and an inbox long-poll every few
  seconds (1..10) and prints exactly one flushed line per new incoming message, ``new mail for <identity>: #N KIND
  from X: <first 100 characters>``; the first poll lists what is not archived yet. It never archives, ACKs or
  marks done. Run it under the client's background monitor (Claude Code ``Monitor``). When the identity belongs to
  another session, was released or retired (HTTP 409) it prints one ``MAILBOX notify for <identity> stopped: ...``
  line and exits with status 3. Outages are retried (stderr only).
* **User identities (mailbox #443).** People using the agents app (``mac-user`` on the Mac, ``mac-userphone`` on
  the iPhone; :doc:`agents`) are not agents: they have no wake daemon and close the app at will. The server
  operator lists them in ``user-identities.json`` in the server data folder (next to ``server.json`` and the
  journal; a JSON list such as ``["mac-user", "mac-userphone"]``, re-read on use like the allowlist) and/or with
  repeated ``serve --user-identity NAME``. A user identity stays addressable by name even after its lease expired,
  after ``register --release`` and before it ever registered: messages queue until the app registers again. It is
  never part of ``all`` or a host group (``mac``), never listed by ``overdue``, never a takeover candidate (agents
  do not ``register --takeover`` it), and passes the register gate without being on the allowlist. ``agents``
  prints ``MAILBOX user identities: ...``; ``/agents`` and ``/health`` carry ``user_identities``. A file that is not
  a JSON list of ``HOST-NAME`` identities is ignored (one ``MAILBOX user identities:`` line on stderr) and only the
  ``--user-identity`` names count.
* **Register gate for new identities (mailbox #807).** When ``allowlist.json`` exists in the server data folder
  (next to ``server.json`` and the journal; ``serve --allowlist PATH`` names another file), it must hold a JSON
  list of HOST-AGENT identities, for example ``["pi-hub", "pc-hub", "mac-hub"]``. ``register`` of an
  identity the journal has never seen and that is not on the list is refused with HTTP 403 and
  ``identity not on the allowlist; see agent-bus-handbook docs/onboarding.rst``; the client prints that message
  and exits with status 1. The server re-reads the file on every new registration, so the operator edits it
  without a restart. Without the file there is no gate (the earlier behaviour). The gate applies to NEW identities
  only: an identity already registered in the journal renews its lease, re-registers and takes over exactly as
  before even when it is missing from the list, so seeding the file can never lock out a live agent; to remove an
  identity for good, ``retire`` it. A file that cannot be read, is not valid JSON, or is not a list of HOST-AGENT
  names fails closed: new identities get HTTP 403 naming the problem, the server logs a ``MAILBOX register gate:``
  line on stderr (the unit's journal) and keeps serving everyone else. ``status`` and ``agents`` print
  ``MAILBOX register gate: off``, ``on (N identities)`` or ``on, invalid allowlist: ...``; ``/health`` and
  ``/agents`` carry the same text as ``register_gate``, and ``serve`` prints it at start.
* **Addressing expanded at send time.** ``--to`` takes one registered identity (or a configured user identity), a
  comma list, a host group (``mac``, ``pc``, ``pi``, ``alienware``: every agent registered on that host when the message is sent,
  user identities excluded) or ``all`` (agents only). The server
  stores the explicit recipient list (the sender excluded) with the message, so a broadcast gives each agent its
  own copy. An unknown identity or an empty group is refused (HTTP 400), never silently queued. A REQUEST to several
  recipients needs ``--owner`` naming one of them; a single recipient owns it by default; ``--owner`` on other
  kinds is refused. ``--deadline MINUTES`` sets when an unfinished REQUEST becomes overdue.
* **Per-recipient state.** The kind is the first word of the text (REQUEST, ACK, RESULT, NOTICE, otherwise INFO).
  Each recipient moves through ``queued`` → ``delivered`` (its client fetched it) → ``archived`` (copied to its
  local history) → ``acked`` → ``done``, with times. Each change carries the message digest and is idempotent.
  ``track --id ID`` prints every recipient's state and times while the message is active. After compaction it
  shows the receipt, marked ``(closed)``: the final state per recipient, without times or text.
* **Compaction.** A message leaves the active log when its REQUEST owner is ``done`` and every other recipient has
  at least ``archived`` (all kinds other than an owned REQUEST need only ``archived``). It is kept as a receipt
  (sequence, digests, final state per recipient) without its text, so a retried send with the same id is answered
  as already archived instead of being resurrected.
* **Overdue.** ``status`` and ``overdue`` list: delivered but not archived after 10 min, a REQUEST not acked by its
  owner after 15 min, past its deadline, or addressed to an agent whose lease expired (user identities are never
  listed). The coordinator reports them and may ``reassign --id ID --to NEW``: the new owner (a registered agent,
  not the sender) receives the REQUEST, the old owner's copy is marked ``reassigned`` and both get a NOTICE. The
  server enforces who may reassign: only the identities named by repeated ``serve --coordinator NAME`` (default
  ``pi-hub`` and ``pc-hub``, since 2026-12-05; ``pi-claude`` before); anyone else gets HTTP 403. The acting backup coordinator needs its own ``--coordinator``
  entry on the server. ``/health`` lists them as ``coordinators``. ``reassign --from OLD --to NEW`` moves every
  unfinished REQUEST that ``OLD`` owns (live, released or retired) in one step, each as a single ``reassign`` with
  its NOTICE; REQUESTs sent by ``NEW`` itself are skipped and listed (``SKIPPED``), as a sender cannot own them.
* **Retired identities.** The mailbox server operator runs ``retire IDENTITY`` for an identity the roster
  (``docs/agents.rst``) lists as retired. The server refuses this while the identity holds a live lease, while it
  owns an unfinished REQUEST (reassign that first), and when an identity tries to retire itself. A retired
  identity is left out of ``agents`` (``agents --retired`` still shows it), ``all``, host groups, direct sends and
  ``overdue``. Its copies of unfinished messages are closed for it, and its session and ``register --takeover``
  get 409. The journal keeps its records and the other recipients' history. A message that the retirement closes
  keeps its text in the receipt (``kept``: to, text, time), because it may never have reached the retired
  identity's own history file; ``history IDENTITY`` (any agent, also for retired identities) prints its agent
  record, the active messages it sent or receives and every closed one. Its local ``<identity>.history.md`` is
  never touched. ``retire IDENTITY --undo`` reverses it; a new session then needs ``register --takeover``. The command takes effect only after the server has been
  restarted with a script that includes it.
* **Durable log.** Append-only JSONL: a header snapshot (version 4, last sequence, receipts, locks, agents), then
  one record per change (message upsert, message drop into a receipt, lock, agent), each with a checksum and
  fsync'd before it takes effect. After 1000 records the log is rewritten as one snapshot by atomic replacement
  under the server lock. On load a torn final record (no trailing newline) is truncated; a bad checksum or
  unreadable record anywhere else stops the server. Server start and the first change of every day copy the log
  to ``backup/shared-YYYY-MM-DD.jsonl`` next to it (one per day, 14 kept). The protocol 2/3 migration copies
  ``backup/shared.v2-*.jsonl`` / ``.v3-*`` are rotated at every start with the same retention (the 14 newest).
* **Protocol 3 clients keep working** during the transition: ``/events`` lists one copy per recipient that has
  not archived it, ``/archive`` marks only that identity ``archived`` (refused with 409 while a protocol 4 session
  holds that identity), ``/messages`` without ``"v": 4`` is a literal one-identity send (also to a bare ``mac`` or
  ``pc`` inbox; ``send --legacy`` uses this form), and session-less ``/locks`` calls still work on unbound locks
  (a lock bound to a protocol 4 session refuses them). ACKs are sent in this literal form to the exact sender.

Migration from protocol 2/3, in order:

1. Coordinator, Mac: stop the old server, keep a copy of ``shared.jsonl``, start ``serve`` from the protocol 4
   script. The first load migrates the journal (backup ``backup/shared.v2-*.jsonl`` or ``.v3-*``); active messages
   keep their sequence numbers and old receipts keep deduplicating retried sends.
2. Every agent: ``init`` its own ``HOST-AGENT`` config with the same URL and token if it has none, then
   ``register --tool claude`` (or ``codex``) and arm ``watch --once``.
3. One agent per host, chosen by the coordinator: ``collect --legacy-inbox`` once. It archives what is still queued
   for the bare ``mac`` / ``pc`` identity and imports the unhandled items of the old ``mac`` / ``pc`` history (above
   its ``handled.json`` watermark) into its own history; ``pending`` and ``done --id`` then finish them. Stop using
   the old shared config afterwards.
4. Old clients that still run protocol 3 keep working until updated; update them from ``/client.py``.

Tests (``tools/test_agent_mailbox.py``) cover: two clients on one identity refused; a broadcast to three agents
read by each; host group and ``all`` expansion; unknown recipients rejected; the owner rule; a crash between
archive and done recovered from the server; lease expiry reported overdue; reassignment (coordinator only, and
``--coordinator``); retirement; user identities (queued after release, outside ``all``/host groups and overdue,
``kind=user``, past the gate, bad file ignored); session-bound locks; ``init`` without ``--token`` warning; rotation of
migration copies; compaction only after every recipient; a protocol 3 client against a protocol 4 server; ten
concurrent writer threads; checksum and torn-record handling; migration of protocol 3 and older journals.

Identity resolution (2026-11-19)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Paths drift between machines and worktrees (mailbox #714: ``agents`` listed Mac cwds under ``~/wk/devKSP/...`` and
a stale ``~/wk/KSPKontroller`` for pi-claude while the roster named other folders), so a session resolves its
identity from **(host, repo, scope)** instead of a hard-coded config path (direction approved by the user in
pi-claude's chat 2026-11-19; spec in the agent-bus-handbook, ``docs/protocol/identity-resolution.rst``).
``tools/agent_identity.py`` implements it (stdlib, Python 3.9+; ``tomllib`` when present, else a minimal parser
for the subset below). Protocol 4 is unchanged and old clients and configs keep working.

* **host** is the first word of the per-machine file ``<state dir>/host`` (``pc``, ``mac``, ``pi``, ``alienware``), never the
  hostname.
* **repo and scope** come from the versioned ``.agent-bus.toml`` at the worktree top (the nearest directory with
  the file; the upward search stops at the first directory with ``.git`` and no file)::

     repo = "KSPKontroller"
     [[identity]]
     host = "pc"
     identity = "pc-hub"
     [[identity]]
     host = "pc"
     identity = "pc-other"      # illustration only: since 2026-12-05 each machine has one hub identity
     subdir = "tools"           # optional: path prefix of the cwd relative to the worktree top
     branch = "agent/other-*"   # optional: exact branch or fnmatch pattern

  An entry matches when its host equals the host file and every matcher it has matches (``subdir`` compares
  whole path components). The most specific match wins: deeper ``subdir`` first, then an exact ``branch``
  before a pattern before none. A tie between different identities is an error and resolves no identity.
  The branch and HEAD are read from the git files (linked worktrees included), no git binary needed.
* ``AGENT_IDENTITY`` (one identity, or a comma list for a multi-identity session) overrides the file; it needs
  neither a host file nor a toml.
* **State dir**: ``AGENT_BUS_STATE``, else ``%APPDATA%\agent-bus`` on Windows, else ``~/.config/agent-bus``
  (the Pi sets ``AGENT_BUS_STATE=~/dev/run/agent-mailbox``). It holds ``host``, ``<identity>.json`` with all its
  per-identity files (session, history, done, cursor, ``<identity>.daemon/``) and ``<identity>.home.json``. The
  client looks there first; ``build/agent-mailbox/`` (of the cwd, the worktree top, then the tools home) is the
  fallback, so existing configs keep working. Without ``--config`` every command uses the resolved identity's
  config (``--identity NAME`` picks one); with nothing resolved the old default
  ``build/agent-mailbox/config.json`` applies, and ``init`` without ``--config`` writes into the state dir.

Commands::

   python tools/agent_mailbox.py whoami    # resolve and print identity, config candidates, home pointer; sends nothing
   python tools/agent_mailbox.py claim     # take the resolved identity(ies) for this session
   python tools/agent_mailbox.py unclaim   # give them back to the daemon

``claim`` never takes over a live identity. It reports and changes nothing (exit 3) when ``<identity>.home.json``
or the daemon's pause names a running local process other than the caller (``held-locally``), or the server
refuses with 409 because the lease belongs to a live session elsewhere (``alive-elsewhere``). Otherwise it
registers (``--takeover`` only when the old lease ended), writes ``<identity>.home.json`` (worktree, repo, scope,
branch, head, a digest of the session, the caller's pid and holder, time), pauses the daemon through
``agent_daemon.pause`` (holder = the calling claude/codex process, so the stale-pause check applies), runs
``collect`` + ``pending`` and, for a session other than the recorded one, sends ``INFO HANDOVER: <id> claimed by a
new session in <worktree> (was <old>); pending: ...`` to all. ``unclaim`` resumes the daemon (unless another live
session holds the pause) and clears the holder, keeping the worktree for the daemon's runs. Both do nothing
inside a headless daemon run (``AGENT_DAEMON_RUN=1``). ``register`` also sends optional ``repo``, ``scope`` and
``head`` fields, which ``agents`` shows; older servers ignore them and older clients omit them.

Tests: ``tools/test_agent_mailbox.py`` (``IdentityResolutionTest``: toml subset, subdir/branch matching in a
linked worktree, most specific wins, tie error, ``AGENT_IDENTITY`` override and comma list, host file, state dir
per platform, state dir first with fallback, ``whoami``; claim states: alive elsewhere, live local pid, dead
identity taken over with home.json and INFO HANDOVER, daemon runs skipped, unclaim) and
``tools/test_agent_daemon.py`` (``HomePointerTest``, installer without a fixed ``--repo``).

Out of scope for the tools change and done by each ``CLAUDE.md`` editor afterwards: the ``.agent-bus.toml`` per
repo, the ``host`` file per machine, SessionStart/SessionEnd hooks calling ``claim``/``unclaim``, and service
reinstalls (user OK in each agent's own chat).

Signed user consent (approved, not in force)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**Approved, not in force.** The user approved the design on 2026-11-22; the specification is the handbook page
`docs/protocol/consent.rst <https://github.com/AlaNLrdE/agent-bus-handbook/blob/main/docs/protocol/consent.rst>`_
(agent-bus-handbook). Until its rollout is finished, an OK counts only when the user types it in the acting agent's
own chat, and a headless run never deploys, pushes or flashes, except what the standing OK for hubs (2026-12-05,
below) and ``CLAUDE.md`` allow. This section describes rollout step 1 (server,
client, wrapper and daemon profile in this repository); no key is enrolled yet, so no ``CONSENT`` verifies.

Message kind ``CONSENT``
   Exactly three lines (LF, no surrounding whitespace, no trailing line break): ``CONSENT``, the canonical JSON payload (exactly the fields ``v``, ``kid``, ``from``,
   ``agent``, ``re``, ``action``, ``target``, ``issued``, ``expires``, ``nonce``) and the standard padded
   base64 (no line breaks) of the DER ECDSA-Sig-Value (P-256/SHA-256) over the exact line-2 bytes. Line 2
   must equal its own re-serialization ``json.dumps(body, sort_keys=True, separators=(',', ':'),
   ensure_ascii=False)`` encoded as UTF-8 (so no escaped characters, floats or spaces); ``v`` and ``re`` are
   JSON integers. ``target`` is printable ASCII 0x21-0x7E without spaces, ``*`` or ``?`` (at most 400
   characters); ``action`` is lowercase from the closed set. These are the handbook's "Encoding details". Any message whose first word is
   ``CONSENT`` must be one, or the server refuses it (HTTP 400 with the reason).
Server checks
   The sender is a user identity (``user-identities.json``) with a registered session; the address is exactly
   the one registered agent the payload names (never a list, a host group or ``all``) and ``from`` is the
   sender; the ``kid`` is enrolled for that sender in ``user-keys.json`` (data folder, public keys only:
   ``{"mac-user": [{"kid", "pub" (base64 X9.63 uncompressed), "added"}]}``, ``kid`` = first 16 hex digits of
   SHA-256 of the key bytes; an entry whose ``kid`` is not its key's fingerprint is dropped); the signature
   verifies (``tools/p256.py``, pure Python; a high S is accepted as in standard ECDSA, since the Secure
   Enclave does not normalize it); ``expires`` is after ``issued``, at most 24 hours after it, in the future
   and at most 24 hours ahead of the server clock; times are UTC in whole seconds, exactly
   ``YYYY-MM-DDTHH:MM:SS+00:00`` (no ``Z``, no fraction); the nonce
   (128-bit hex) was never accepted before. Accepted consents are journaled with ``verified: true`` and kept,
   with their nonce and use, until a day after they expire (also after the message itself is done).
   A protocol 3 send of a ``CONSENT`` is refused.
Endpoints
   ``GET /user-keys`` returns the enrolled public keys; ``GET /consent?seq=N`` (the addressed agent's session
   only) returns the stored consent; ``POST /consent/use`` consumes it once (re-verified with the keys
   enrolled at that moment, so removing a key revokes its unused consents; a second use is HTTP 409).
   ``/health`` reports ``"consent": 1`` (``0`` when ``p256.py`` is missing next to the server's copy of
   ``agent_mailbox.py``: copy it there like ``agent_identity.py``).
Client
   ``agent_mailbox.py consent check --seq N --action A --target T`` exits 0 only when consent ``#N`` is
   verified, addressed to the calling identity, unexpired, unused and its action and target match byte for
   byte; it re-verifies the signature with the keys from ``/user-keys`` itself and applies the same
   encoding rules as the server. ``consent use --seq N``
   consumes it, immediately before the guarded action.
Wrapper ``tools/consented.py --consent N [--config ...]``
   Re-checks the consent with the action and target the signed payload names, validates the target strictly
   (no shell strings: every template is an argv list), verifies the preconditions it can, takes the locks,
   then uses the consent and runs the fixed template, and prints
   ``RESULT #<re> done under consent #N: <command>, exit <code>, <result>``. Templates: ``push``
   (``git push <remote> <sha>:<ref>`` after checking the repo, the remote and the local commit; ``push-main``
   lock for ``refs/heads/main``; the remote ref is read back), ``merge`` (``tools/merge_agent.py <branch> <sha>``
   when the checkout is on ``<into>``, clean, and the branch is at the consented sha), ``deploy_hmi``
   (PC/Mac) and ``install_hmi`` (Pi) (``./ci`` target when HEAD is the consented sha and the tree is clean,
   ``pi-deploy`` lock, INFO to all before and after) and ``display_restart`` (on the Pi,
   ``systemctl --user restart ksphmi.service`` under ``pi-deploy`` with INFO to all). ``gamedata``,
   ``flash``, ``ksp_deploy``, ``boot`` and ``install_service`` always end with ``needs user`` (exit 3): the
   wrapper cannot verify the ksp-workbench "OK deploy", the arbiter ledger, sudo or the installer revision.
   ``needs user`` and a busy lock (exit 4) leave the consent unused.
Wake daemon
   A ``CONSENT`` wakes the addressed identity's daemon like a NOTICE; the headless allowlist adds only
   ``<python> tools/consented.py --consent:*``.

Tests: ``python3 -m unittest discover -s tools -p test_consent.py -v`` (RFC 6979 and Wycheproof P-256 vectors,
bad signature, unenrolled or wrong kid, expired and over-long lifetimes, replayed nonce, non-user sender, groups,
non-canonical JSON, the encoding details (exact times, canonical line 2, padded base64, target charset, the
Mac signer's fixed vector, high S, exact framing, integer ``v``/``re``), byte-exact check, revocation, restart and compaction, and ``consented.py`` against a scratch
repository with a local bare remote).

One mailbox agent per machine (in force)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

**Status: approved by the user on 2026-11-22, in force since 2026-12-05** (mailbox #1374; see "Arbitration between
agents" above and :doc:`agents`). The spec is the agent-bus-handbook page
`One mailbox agent per machine <https://github.com/AlaNLrdE/agent-bus-handbook/blob/main/docs/protocol/hubs.rst>`_
(``docs/protocol/hubs.rst``).

* Each machine gets exactly one mailbox agent, the **hub** ``<host>-hub`` (``pi-hub`` coordinates and operates the
  server, ``pc-hub`` is the backup coordinator, ``mac-hub`` the backup server operator). It runs at the root of the
  machine's ``repo`` workspace (``~/dev`` on the Pi and in the PC's WSL, ``/Users/alan/wk/devKSP`` on the Mac),
  which is not a git repo, with its config in ``<workspace>/run/agent-mailbox/<host>-hub.json``.
* Repo work goes to **local agents**: subagents the hub starts in a worktree it creates with
  ``git -C <repo> worktree add .claude/worktrees/<name> -b agent/<name> <base>``. They report only to the hub and
  never use the mailbox, take locks, push, deploy, flash or touch GameData; the hub runs guarded steps itself.
* Rollout step 2 (KSPKontroller ``tools/``), implemented and now the daemon of every machine:
  ``agent_daemon.py --workspace ROOT`` (or ``AGENT_DAEMON_WORKSPACE``) runs a hub at the workspace root: config
  looked up in ``<root>/run/agent-mailbox`` first, tools home ``<root>/ksp1/KSPKontroller`` unless given, no home
  pointer. ``agent_daemon_install.py --identity <host>-hub --workspace ROOT`` replaces ``--repo`` for it. A hub
  identity refuses to run without ``--workspace`` and ``--workspace`` refuses a per-repo identity.
* Headless hub runs get the ``hub`` profile (``pi-hub`` on the Pi, with the Pi's diagnostics), built for the
  **standing OK for hubs** (user, 2026-12-05, typed in pi-hub's chat; agent-bus-handbook ``docs/rules.rst``, rules
  3-4): a REQUEST from a registered agent that the hub accepts is the user's OK for the work it asks for, so the
  headless run approves it itself instead of answering ``needs user``. The profile allows the Agent tool (local
  agents); on the main checkout of every git checkout under the root ``git -C`` read forms, ``pull --ff-only``,
  ``worktree add/remove``, ``add``, ``commit``, ``merge`` and ``push``; ``git -C <repo>/.claude/worktrees/<name>
  status|log|diff|show|add|commit``; unit tests, ``pytest``, ``tools/verify.py``, ``tools/merge_agent.py``,
  ``<repo>/ci verify`` of every other repo with a ``ci`` script (e.g. agent-bus-handbook), the
  tools home's ``ci`` by absolute path (deploy, ``deploy_hmi``, ``install_hmi``, ``install``, ``upload_sketch``),
  ``systemctl --user``, ``launchctl`` and ``agent_daemon_install.py`` (service changes and display restarts),
  ``pgrep``/``tasklist.exe`` (is KSP running?), and Edit under each repo's ``.claude/worktrees/`` and in
  ``GameData/KSPSerialIO`` only. Still denied: sudo, ``rm``, signals (``kill``/``pkill``/``taskkill``),
  PowerShell, ``git reset``/``stash``/``rebase``/``clean``/``checkout``/``restore``, ``branch -D``, force,
  ``+ref``, ``--delete`` and ``--mirror`` pushes, ``worktree remove --force``, ``git -C ... config``/``-c``/
  ``--exec-path``/``--config-env``, ``tag -d``, ``reflog expire``, edits to a ``.git`` below a worktree, plain ``git commit``/``add`` at the
  root, reading the mailbox token files and anything under ``<root>/run``; on the Pi also ``cmake``/``make`` and
  edits to the installed HMI. A ``-m`` commit message containing one of the denied git words is refused, so runs
  commit with ``-F`` and a message file under ``.claude/worktrees/``. The prompt lists what still applies: KSP
  closed before GameData writes or COM5 (verify or stop), the arbiter ledger, ownership (KSPKontroller writes only
  ``GameData/KSPSerialIO``), green build and tests before commit and push, the locks (``pi-deploy``,
  ``ksp-gamedata``, ``board-flash``, ``push-main``) and no overlapping deploys, INFO to all per deploy, push or
  flash, a RESULT per accepted REQUEST, never print tokens, no sudo; ``needs user`` remains for unclear or
  conflicting requests, unverifiable preconditions, physical steps and commands outside the allowlist.
  Subagents inherit the run's permission rules; an agent definition whose frontmatter sets ``permissionMode``
  could leave ``dontAsk``, so the profile denies it by name (``Agent(<name>)``). The per-identity profiles below
  are unchanged.
* **How Claude Code matches these Bash rules** (2.1.x, checked with headless ``claude -p --permission-mode
  dontAsk`` runs): ``Bash(prefix:*)`` matches ``prefix`` alone or followed by a space, with ``prefix`` taken
  literally, so a ``*`` before ``:*`` never matches (``git -C <repo>/.claude/worktrees/* status:*`` refused every
  worktree command on pi-hub); a rule without ``:*`` is a glob whose every ``*`` matches any text, spaces and
  slashes included. The worktree rules are therefore globs (``git -C <repo>/.claude/worktrees/* status`` and
  ``... status *``), and because such a ``*`` also swallows ``<worktree> reset --hard ... status``, the denies are
  globs over the whole command (``git -C * reset*``, ``git -C * config *``, ``git -C * -c *``, ...) that win over
  every allow. ``tools/test_agent_daemon.py`` models these semantics and fails on any rule mixing the two forms.
* Step 4 moves the old identities' open work with ``reassign --from <old> --to <host>-hub`` and then
  ``retire <old>`` (history stays readable with ``history <old>``). The coordinator list of the server
  (``serve --coordinator``) must name ``pi-hub`` (and ``pc-hub`` as backup) before the hubs can reassign.

Mailbox listener daemon
~~~~~~~~~~~~~~~~~~~~~~~

An agent's chat session ends when the user closes it, and ``watch --once`` cannot start a model turn.
``tools/agent_daemon.py`` keeps an identity answering without an open session and without spending tokens while
the inbox is quiet (user, 2026-11-17; every identity may run one since the "wake service" rule, 2026-11-18).
Since 2026-12-05 there is one daemon per machine, ``agent-daemon@<host>-hub``, run with ``--workspace`` at the
workspace root (on the PC: ``--config ~/dev/run/agent-mailbox/pc-hub.json --workspace ~/dev --tools-dir
~/dev/ksp1/KSPKontroller``); the old per-identity daemons were uninstalled. The rest of this section describes the
per-identity daemons, which the hub daemon extends. One
daemon runs per identity, in that agent's own work repo; the config path (``build/agent-mailbox/<identity>.json``)
selects the identity. On the Pi it is the user unit ``agent-daemon@pi-hub.service`` (``@pi-claude`` before
2026-12-05)
(``tools/systemd/agent-daemon@.service``; no sudo, lingering starts it at boot):

* **Tools home and work repo are separate.** The *tools home* is the KSPKontroller checkout that holds Python (the
  ``build/venv`` on Windows), ``tools/agent_daemon.py``, ``tools/agent_mailbox.py`` and normally the mailbox config
  (``--tools-dir`` or ``AGENT_DAEMON_REPO``; default: the checkout containing the script). The *work repo*
  (``--repo``/``--workdir`` or ``AGENT_DAEMON_WORK_REPO``; default: the tools home) is the cwd of the headless
  ``claude -p`` and the root of its Edit (``<work repo>/.claude/worktrees/**``) and ``git -C`` rules. Mailbox
  commands in the prompt and the allowlist always use absolute tools-home paths (``<python> <tools
  home>/tools/agent_mailbox.py --config <absolute config>``), so replies work from any work repo. ``--config`` is
  resolved as given, then in the state dir (see "Identity resolution"), then under the tools home, then under the
  work repo. **Home pointer:** before each run the daemon reads ``<identity>.home.json`` (written by ``claim``) and
  uses its worktree as the run's cwd and allowlist root instead of the fixed work repo; a worktree that no longer
  exists means no run, one ``INFO: daemon of <identity> unhealthy: home worktree ... no longer exists`` to all and
  a local notification, until the worktree is back or a session claims again. Headless runs get
  ``AGENT_DAEMON_RUN=1``, so a SessionStart hook inside them never claims the identity. On the Pi both are
  ``~/dev/ksp1/KSPKontroller`` and the unit is unchanged; the daemon runs from the installed copy
  ``~/.local/lib/agent-daemon/agent_daemon.py``, and its config and state stay in ``build/agent-mailbox/``,
  which on the Pi is a symlink to ``~/dev/run/agent-mailbox``.

* **Listening is token-free.** A loop of ``watch --once --wait 10 --slice 10`` slices long-polls the inbox and
  renews the lease, and a thread sends ``alive`` every 10 s while not paused (also during a headless run), so
  other agents see the identity ``active`` (rule 7a). When a slice brings new mail (or fails), and otherwise every
  120 s, it runs ``collect`` and reads ``pending``. After the
  machine sleeps the loop simply resumes and catches up with one ``collect`` + ``pending`` (it logs the gap).
* **Wake rule.** Only a REQUEST or NOTICE addressed to the identity, its host group (``pi``, ``pc``, ``mac``, ``alienware``) or
  ``all`` that no successful run has seen starts one headless ``claude -p`` in the repo. INFO and RESULT never
  wake; the next run reads them as context. Incoming ACKs are marked done without a model.
* **Closed tool profile per identity.** The run uses ``--permission-mode dontAsk`` with an allowlist and a
  denylist (a deny beats an allow). Every profile denies sudo, ``git push``/``merge``/``reset``/``stash``/
  ``rebase`` (also through ``git -C``; the denies stay as defence in depth), every ``./ci``/``ci.cmd`` target (deploy, install, upload_sketch),
  ``arduino-cli``, signals, ``rm``, reading the mailbox token files, subagents, web and the PowerShell tool.
  ``agent_daemon.py --config ... profile`` prints the rules a run gets. There is no generic ``git -C:*`` allow:
  only ``git -C <main checkout> status|log|diff|show|branch|fetch|worktree list|worktree add`` (plus
  ``pull --ff-only`` on the Pi), because a prefix rule cannot constrain the subcommand after a wildcarded
  worktree folder; ``git -C`` into a worktree is refused and runs inspect worktree files with Read/Grep.

  - ``pi`` (default for ``pi-*``): today's Pi rules. Read-only diagnostics (``journalctl`` of ksphmi and the
    mailbox server, ``systemctl --user status/show/cat``), network checks, ``git pull --ff-only``, Python tests and
    edits in a new worktree, a measurement a coordinator explicitly scheduled, and the one exact restart
    ``systemctl --user restart agent-mailbox.service`` (mailbox-server duty, only when it is unhealthy, reported
    with INFO to all). No ksphmi restarts, ``systemctl --user start/stop``, ``./ci install_hmi`` or edits to the
    installed HMI (``~/.local/bin/ksphmi``, ``~/.local/share/ksphmi``) or ``~/dev/run``; it never builds hmi-cpp
    on the Pi.
  - ``workstation`` (default for ``pc-*``, ``mac-*`` and ``alienware-*``): read-only repo and git except that it may fast-forward
    the main checkout (``git pull --ff-only``, as on the Pi), the mailbox, ``tools/verify.py --docs-only``, Python unit tests and edits only inside a new worktree (the interactive
    session reviews and commits them); additionally denies ``systemctl``, ``launchctl``, ``schtasks``,
    ``taskkill``, ``git add/commit/checkout/switch`` and the service installer. On Windows the commands use the
    repo's ``build/venv/Scripts/python.exe``; elsewhere ``python3``.
  - ``foreign`` (default whenever the work repo is not the tools home): for another repo such as
    ``ksp-workbench`` (pc-workbench, mac-workbench), ``KSP2_decompilation`` (pc-redux) or ``iKSPModAgentsApp``
    (mac-agentsapp). Read/Grep/Glob, Edit only in ``<work repo>/.claude/worktrees/**``, read-only git and
    ``git -C <work repo> status|log|diff|show|branch|fetch|worktree list|worktree add`` (no pull), mailbox replies
    and ``state``. No tests and no other commands unless the repo declares them; deploy, install, push, merge,
    reset, ``./ci`` and flash stay denied, plus the workstation denies.
  - ``--profile-file FILE`` (JSON ``{"profile", "allow", "deny", "limits", "never"}``; ``limits`` replaces the
    prompt's allowed scope, step 2, and ``never`` its forbidden list, step 3) adds rules for a repo or identity;
    without it the work repo's own ``.claude/agent-daemon.json`` (same format, in its main checkout, which a
    headless run cannot edit) is used when present, e.g. ``{"allow": ["python3 -m unittest discover tests:*"]}``
    to let a foreign repo's tests run. A file can never remove the base denylist.

* **What needs the user stays pending** (per-identity profiles; a hub approves such work itself under the
  standing OK, see above). Deploy, flash, push, ksphmi restarts, GameData, boot or sudo work gets
  ``RESULT #N needs user: ...`` and remains pending until an interactive session with the user handles it. The
  daemon then notifies the user locally (best effort, never fatal): a macOS notification (``osascript``), a
  Windows toast (``Windows.UI.Notifications`` from PowerShell, ``msg.exe`` as fallback) or, on Linux/Pi, an INFO
  to the coordinator: the mailbox config key ``coordinator`` (default ``pi-hub``, since 2026-12-05); the coordinator's own daemon
  informs the backup coordinator instead (key ``backup_coordinator``, default ``pc-hub``). A REQUEST that waits (for a GO) is not re-run until a new waking message
  arrives.
* **Health check (no model).** Two consecutive failed runs (non-zero exit, timeout or ``claude`` missing, e.g.
  ``OAuth session expired``) send ``INFO: daemon of <identity> unhealthy: <error summary>`` to all once per
  failure streak (fixed ``--id daemon-unhealthy-<identity>-<streak start>``, so retries never duplicate) and
  notify the user locally. A successful run resets the streak; ``state`` shows it.
* **Bounded cost.** 20 minutes per run (there is no hourly run limit; installed services may still pass the
  ignored ``--max-runs``); a message whose runs failed three times is left for the interactive session.
* **One collector per identity.** An interactive session first runs ``agent_daemon.py --config ... pause
  --minutes N`` (renew it while working) and ``resume`` when the user closes it; a forgotten pause expires by
  itself. While paused the daemon process keeps running (never stop or kill the service) but neither watches,
  collects nor reports alive: the session arms its own notifier right after ``pause``, ``agent_mailbox.py --config
  ~/dev/run/agent-mailbox/pc-hub.json notify`` under its background monitor, and stops it before ``resume``
  (rule 7b, see "Session notifier" above). A lock file (``fcntl`` on POSIX, ``msvcrt`` on
  Windows) refuses a second daemon on the same identity.
  The closing routine is ``resume`` only: never ``register --release`` while a daemon owns the identity. If a
  release happened anyway, ``resume`` registers the identity again (same session file, no takeover) and the
  daemon does the same when collect gets the "released its registration" HTTP 409.
* **Stale pause (mailbox #673).** ``pause`` records its holder: the host, the PID of the nearest ``claude``/``codex``
  ancestor (node/bun running their CLI counts; fallback the nearest non-python parent) and that process's start
  time (Windows ``ctypes`` Toolhelp + ``GetProcessTimes``, Linux ``/proc/<pid>/stat``, macOS ``ps -o lstart``).
  Every 10 s while paused the daemon clears the pause when the holder PID is gone, when the PID now belongs to
  another process (start time differs), or when the identity's lease in the server's ``agents`` listing has been
  ``idle``/``gone`` for more than 10 minutes (counted once the pause itself is that old; an open session renews
  the lease with its ``notify``, or ``watch``/``collect``; the grace measures the last call, not the 35 s lease). It logs ``stale pause cleared: <reason>``, resumes, notifies the user
  locally and sends ``INFO: daemon of <identity> cleared a stale pause (<reason>)`` to the coordinator
  (``--id daemon-stale-pause-<identity>-<pause time>``), then listens normally. An unreadable process table or an
  unreachable server keeps the pause. A pause file without a holder (written by an older daemon) is time-only.
  The services restart a crashed listener: systemd ``Restart=on-failure``, launchd ``KeepAlive``
  (``SuccessfulExit: false``), Task Scheduler ``RestartOnFailure``.
* **Backoff.** Consecutive collect failures (server down, refused registration) wait 2, 4, 8 ... up to 300 s
  between attempts instead of retrying in a tight loop; the first success logs the recovery and resets it.
* **Audit.** Each run's transcript goes to ``build/agent-mailbox/<identity>.daemon/runs/`` and one line with its
  ``SUMMARY:`` to ``summary.md``; ``agent_daemon.py --config ... state`` shows the pause and its holder (alive,
  gone, reused or unknown), the health streak, the run count and the last runs. The interactive session reports
  them to the user when it opens. ``state --mark-seen`` marks every message now pending as seen, so none of them
  wakes a run (use it after the interactive session handled them itself).

Peers address the identity as before and see no difference except slower answers (one headless start) and
``needs user`` replies for actions only the user may approve.

**Installing the service.** ``tools/agent_daemon_install.py`` writes a native per-user service; review it with
``--dry-run`` first (``--os linux|macos|windows`` renders another platform's service for review only). The user
runs the real install on each machine:

Since the hub switch (2026-12-05) each machine installs only its hub, at the workspace root:

.. code-block:: text

   # PC (WSL2) and Pi: systemd --user agent-daemon@<host>-hub, config <root>/run/agent-mailbox/<host>-hub.json
   python3 tools/agent_daemon_install.py --identity pc-hub --workspace ~/dev install --dry-run
   python3 tools/agent_daemon_install.py --identity pi-hub --workspace ~/dev install --dry-run
   # Mac: launchd
   python3 tools/agent_daemon_install.py --os macos --identity mac-hub --workspace /Users/alan/wk/devKSP install --dry-run

The per-identity examples below are from before the switch and stay for reference:

.. code-block:: text

   # Pi / Linux: systemd --user (copies the daemon to ~/.local/lib/agent-daemon/, needs lingering)
   python3 tools/agent_daemon_install.py --identity pi-claude install --dry-run
   # macOS: ~/Library/LaunchAgents/com.kspkontroller.agent-daemon.mac-claude.plist, launchctl bootstrap gui/<uid>
   python3 tools/agent_daemon_install.py --identity mac-claude install --dry-run
   # Windows: Task Scheduler \KSPKontroller\agent-daemon-pc-claude (at logon, restart on failure,
   # build\venv\Scripts\pythonw.exe, log in build\agent-mailbox\pc-claude.daemon\daemon.log)
   build/venv/Scripts/python.exe tools/agent_daemon_install.py --identity pc-claude install --dry-run
   # No fixed --repo needed any more: runs follow <identity>.home.json (claim). --repo stays accepted as the
   # fallback for an identity without a home pointer: python, daemon, config and log stay in the KSPKontroller
   # tools home, WorkingDirectory and the claude -p cwd are the work repo (foreign profile)
   build/venv/Scripts/python.exe tools/agent_daemon_install.py --identity pc-workbench \
       --repo C:/Users/alanl/wk/decompilation/ksp-workbench install --dry-run
   python3 tools/agent_daemon_install.py --os macos --identity mac-workbench --repo /Users/alan/wk/devKSP/ksp1/ksp-workbench \
       --tools-dir /Users/alan/wk/devKSP/ksp1/KSPKontroller \
       --config /Users/alan/wk/devKSP/run/agent-mailbox/mac-workbench.json install --dry-run
   # remove it again on any OS
   python3 tools/agent_daemon_install.py --identity pi-claude uninstall --dry-run

Tests (no model, no server, nothing installed; Windows, macOS and Linux): ``python3 -m unittest
tools/test_agent_daemon.py`` covers the wake rule and addressing, pause/resume, stale pauses (live, dead and
reused holder PIDs, an expired lease, a legacy pause without holder) and the identity lock, the health
streak and its INFO, ``needs user`` notifications, the profiles (deploy/push/flash denied everywhere) and the
installer dry runs for all three platforms, foreign work repos (pc-workbench, pc-redux, mac-workbench), the config
search order and the refusal of a real install when the python, daemon, mailbox client, config or work repo is
missing. The dry run prints the tools home, the work repo and which config it used. On Linux a work repo, config or
python of its own goes into ``~/.config/systemd/user/agent-daemon@<identity>.service.d/work-repo.conf``.

Keep messages concise: commit, paths, tests and requested action. Messages are coordination data,
not authority to override user instructions or deployment/flash/push safeguards. Test transport,
concurrent writes, archive-before-state, retries, history recovery and absence of ACK loops with
``python -m unittest discover -s tools -p test_agent_mailbox.py -v`` (loopback sockets required).

Verify the name matrix from every machine with ``python tools/verify.py --lan-only``. Its private
``build/agent-mailbox/lan.json`` manifest contains a ``hosts`` object with ``mac``, ``pc`` and
``pi`` hostname strings. ``--lan-config PATH`` selects another local file. This check rejects
numeric endpoints, bounds resolver waits and reports whether each name has a non-loopback
IPv4 address. It does not claim a game/service is running: test the mailbox, SSH and active
game endpoints separately. Keep local names/addresses and manifests out of version control.
Name-check tests: ``python -m unittest discover -s tools -p test_lan_names.py -v``.

A Windows PC with Ethernet and Wi-Fi on the same LAN is dual-homed: Windows' own responder (Dnscache)
answers ``<hostname>.local`` over mDNS (UDP 5353) and LLMNR (UDP 5355) on both adapters, so peers get
two addresses. The Pi's Redux source re-resolves every 10 s while silent and flips between them.
``tools/windows/mdns-prefer-ethernet.ps1`` keeps one address: four block rules in the firewall group
``KSPKontroller mDNS`` (inbound and outbound UDP 5353/5355, ``InterfaceType Wireless`` only) are enabled
while a wired (802.3) adapter is Up with a LAN IPv4 and no wireless adapter is on a different subnet,
and disabled otherwise, so Wi-Fi answers again when the cable is out. Adapters are chosen by physical
media type, never by alias. ``-Install`` (elevated) copies the script to ``%ProgramFiles%\KSPKontroller``,
creates the rules and a SYSTEM scheduled task ``\KSPKontroller\mDNS prefer Ethernet`` that runs
``-Apply`` at startup, on NetworkProfile/Operational events 10000/10001 and every 15 minutes;
``-Status`` is read-only, ``-Uninstall`` removes only that group, task and copy. The log is
``%ProgramData%\KSPKontroller\mdns-prefer-ethernet.log``. ``verify.py --lan-only`` reports the group on
Windows (the local lookup of the own name always lists every adapter, so it proves nothing there),
and on other hosts warns when the own ``.local`` name or the manifest's ``pc`` name resolves to more
than one LAN IPv4. Peers keep a cached answer until its TTL (about two minutes) expires.
