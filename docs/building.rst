Building and documentation
==========================

Everything goes through the ``ci`` script at the repository root (``./ci`` in Git Bash,
``.\ci.cmd`` in PowerShell or cmd).

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Command
     - Action
   * - ``./ci build_sketch``
     - Compile the firmware with arduino-cli (downloads it and the UNO R4 core if missing).
   * - ``./ci build_sketch_debug``
     - Compile the firmware with symbols and ``-Og`` into ``build/sketch-debug`` (see :doc:`debugging`).
   * - ``./ci build_KSPSerialIO``
     - Compile the plugin with msbuild, xbuild or dotnet, then ``KSPSerialIO.Hmi.dll`` (see below).
   * - ``./ci build_all``
     - Compile all three projects: the plugin, the firmware and the Pi HMI (``build_hmi``; in WSL on Windows).
   * - ``./ci deploy``
     - Build the plugin and install it into a local KSP. Lists the installs it finds and asks which one (see below).
   * - ``./ci save_log [LABEL]``
     - Copy ``KSP.log`` and ``Player.log`` of the last run to ``build/perf/LABEL/``. KSP overwrites them on every launch, so run it after each measured run, before starting the game again.
   * - ``./ci disable_mod`` / ``./ci enable_mod``
     - Move the plugin out of GameData and back, to compare performance with and without it. KSP must be closed.
   * - ``./ci deploy_all [PORT]``
     - Build the plugin and sketch, build/test/deploy the C++ HMI on the Pi, install the plugin and flash the board, then test the board. Requires KSP closed, a connected board and a reachable Pi with its dependencies and lingering configured. ``NO_TEST=1`` skips only the board test; Pi tests still run.
   * - ``./ci ksp_list``
     - List the KSP installs found on this machine.
   * - ``./ci install``
     - Install the already built plugin (same selection as ``deploy``). Needs ``./ci build_KSPSerialIO`` first.
   * - ``./ci docs``
     - Doxygen API reference into ``build/docs/html``.
   * - ``./ci diagrams``
     - Render every PlantUML diagram to SVG in ``build/diagrams``.
   * - ``./ci sphinx``
     - Build this site into ``build/sphinx`` (includes the Doxygen output under ``api/``).
   * - ``./ci upload_sketch [PORT]``
     - Upload the compiled sketch to the board (run ``build_sketch`` first). Finds the board by its FQBN when PORT is missing.
   * - ``./ci test_arduino [PORT]``
     - Compile, upload and test the board over USB serial (see below).
   * - ``./ci verify [ARGS]``
     - Every consistency check (``tools/verify.py``); ``--docs-only`` needs no hardware or install.
   * - ``./ci build_hmi`` / ``./ci test_hmi [--sim]``
     - Build the C++ HMI into ``build/hmi-cpp`` (MSYS2 on Windows, else WSL) and run its ctest suite (unit, render,
       layout audit); ``--sim`` also runs it against kspsim. See :doc:`testing`.
   * - ``./ci hmi [ARGS]``
     - Build and run the HMI on this PC (``--demo``: no game needed; ``--dual``: the touch and main screens as two
       portrait windows). Log in ``build/hmi-logs/latest.log``.
   * - ``./ci build_hmi_pi`` / ``./ci hmi_sysroot``
     - Cross-compile the HMI and its tests for the Pi (see `Cross-compiling the Pi HMI`_).
   * - ``./ci deploy_hmi`` / ``./ci install_hmi``
     - Install the HMI on the Pi from this PC (cross-built) or on the Pi itself, after its tests pass there; ends
       with the smoke test.
   * - ``./ci smoke_hmi``
     - Smoke test of the running Pi HMI: unit active, no crash or restart, display sizes against the HDMI modes,
       first frame, one USR1 screenshot per screen into ``build/hmi-logs/smoke-DATE/``. Exit 1 on FAIL.
   * - ``./ci hmi_logs [N]``
     - Last N lines of the Pi HMI's service log.
   * - ``./ci build_hmi_web`` / ``./ci test_hmi_web`` / ``./ci deploy_hmi_web [--install]``
     - The HMI as WebAssembly for browsers (:doc:`hmi` "HMI in the browser"): build, test against kspsim in Node,
       copy to the Pi's ``ksphmi-web.service`` (HTTPS 8443).
   * - ``./ci sim [ARGS]`` / ``./ci test_sim`` / ``./ci deploy_sim_web [--install]``
     - The simulator, its tests, and its install on the Pi as ``kspsim-web.service`` (:doc:`simulator`).
   * - ``./ci hmi_audio_dump`` / ``./ci hmi_audio_previews``
     - The Pi HMI's last 60 s of sound as WAV; every cockpit sound rendered offline.
   * - ``./ci ios_build`` / ``./ci ios_sim``
     - macOS only: the iPhone HMI (:doc:`development/ios`).
   * - ``./ci clean``
     - Remove build output.

The ci convention
-----------------

Every repo in this agent network follows the same rules for its build/test entry point, so that the user and
agents can drive any of them in the same way. KSPKontroller's ``ci`` is the reference implementation.

Entry points
   ``ci`` at the repository root is one bash script, stored with ``eol=lf``. ``ci.cmd``, stored with
   ``eol=crlf``, is a thin Windows launcher. It runs Git for Windows' ``bash.exe``, never a ``bash`` from
   ``PATH``, which may be WSL. It passes every argument through and returns bash's exit code. The user runs
   targets from PowerShell as ``.\ci.cmd <target>``. A macOS/Linux-only repo needs only ``ci``.
Portability
   The script must run on macOS ``/bin/bash`` 3.2 with ``set -euo pipefail``. It uses no associative arrays and no
   ``mapfile``, and expands arrays that may be empty as ``${a[@]+"${a[@]}"}``. It resolves ``ROOT`` from
   ``BASH_SOURCE`` so it works from any working directory. Platform-specific tools (``tasklist``, ``netsh``,
   ``cygpath``, ``xcrun``) sit behind an ``is_windows`` or ``uname`` check.
Help
   The header comment is the help text: one ``#   ./ci TARGET [ARGS]  what it does`` line per target, followed
   by an ``Environment overrides`` block. ``usage()`` prints that block. ``./ci``, ``./ci help``, ``-h`` and
   ``--help`` print it to stdout with exit code 0. An unknown target prints it to stderr with exit code 1.
   Dispatch is a single ``case "${1:-help}"`` block at the end of the file. Internal helper targets carry an
   ``# internal`` comment and stay out of the help text.
Exit codes and output
   0 means success and any other value means failure. ``die`` prints ``error: ...`` to stderr and exits 1, and
   progress lines start with ``==>``. A test target may document extra codes, such as ``test_arduino``'s 2 for
   "no board answered". Helpers whose output is captured with ``$(...)`` print only their value on stdout and
   send status messages to stderr.
Outputs
   Everything generated, downloaded or logged goes under ``build/``, which is git-ignored. That covers the venv
   (``build/venv``), toolchains, per-target build trees, saved logs (``build/perf/LABEL``), screenshots and the
   mailbox configs. ``./ci clean`` removes it. Tools are downloaded on first use rather than assumed to be
   installed.
Configuration
   Settings are environment variables with documented defaults, such as ``KSPDIR``, ``FQBN`` or
   ``DEVELOPER_DIR`` in an Xcode repo. A target that would otherwise have to choose between several candidates
   asks in a terminal and stops without one, so scripts must set the variable. Secrets and host addresses never
   go into the repo: use SSH aliases and the ignored configs under ``build/``.

Standard targets. Every repo provides the ones that apply to it, under these names:

.. list-table::
   :header-rows: 1
   :widths: 22 58 20

   * - Target
     - Meaning
     - Headless-safe
   * - ``help``
     - Print the usage text.
     - yes
   * - ``build`` / ``build_<part>`` / ``build_all``
     - Compile into ``build/``, without installing anything.
     - yes
   * - ``test`` / ``test_<part>``
     - Build, then run the unit tests with no hardware, game or remote host involved.
     - yes
   * - ``verify``
     - Run every consistency check in one stdlib-only script, each check a ``check_*`` function. A
       ``--docs-only`` (or similar) mode needs no hardware or install.
     - ``--docs-only`` only
   * - ``docs`` / ``sphinx``
     - Build the documentation into ``build/``, treating warnings as errors.
     - yes
   * - ``run`` / ``sim`` / ``hmi``
     - Run the app or simulator locally (``--demo`` when it needs no game).
     - no (interactive)
   * - ``deploy`` / ``deploy_<target>`` / ``install``
     - Write outside the repo: a shared game install, another host, a device or a store.
     - **no, user OK**
   * - ``upload_*`` / flash
     - Write firmware to a device.
     - **no, user OK**
   * - ``clean``
     - Remove ``build/`` and the other build outputs.
     - yes

Agents and headless runs
   An interactive agent session may run any build, test or verify target. Targets that write outside the
   repo, such as ``deploy*``, ``install``, ``upload_sketch``, ``deploy_hmi`` or anything that pushes or flashes,
   need the user's OK typed in that agent's chat (``docs/agents.rst``). They also need the matching lock, taken
   and checked before the action: ``ksp-gamedata`` for a game install, ``board-flash`` for a device and
   ``pi-deploy`` for the Pi. A Pi-only ``deploy_hmi`` is the one standing exception (see ``CLAUDE.md``). The
   wake daemon's headless profile (``tools/agent_daemon.py``) denies ``./ci`` entirely in every repo, because
   a single prefix rule cannot tell safe targets from writing ones. Headless runs call the underlying safe
   commands directly instead: ``python tools/verify.py --docs-only``, Python unit tests, and ``git
   fetch/log/diff``. Anything else gets a ``needs user`` reply. A repo that wants headless builds adds explicit
   allow rules for those commands to its daemon profile file, never for ``ci`` itself.

For ``arduino:renesas_uno`` builds, core 1.6.0's bundled WDT library incorrectly declares
only ``architectures=renesas``. The normal and debug build commands copy that installed
library into ``build/wdt-compat/<core-version>/WDT``, add ``renesas_uno`` to its metadata
and pass the copy explicitly to arduino-cli. The watchdog implementation and Arduino15
installation remain unchanged. Cores with corrected metadata use their library directly.

Testing the board
-----------------

``./ci test_arduino`` compiles the sketch, uploads it to the board and then runs
``tools/test_arduino.py``, which talks to the Arduino with the
real wire protocol, without KSP. It needs Python 3; ``pyserial`` is installed into
``build/venv`` automatically.

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Test
     - Passes when
   * - handshake
     - The plugin's probe ``1, 2, 3`` is answered with ``3, 1, 4``.
   * - telemetry
     - After one ``VesselData`` packet the board streams at least 3 ``ControlPacket`` frames per
       second (id 101, exactly 25 bytes, valid checksum) with a throttle in 0 to 1000.
   * - idle timeout
     - With no more telemetry the board stops sending after about 2 seconds.

Port selection: pass a port (``./ci test_arduino COM5``) or set ``ARDUINO_PORT``. If the board does
not answer there, or no port was given, every USB serial port is tried, Arduino boards (vendor id
``0x2341``) first. Bluetooth and other non-USB COM ports are skipped. The exit code is 0 when all
tests pass, 1 when one fails and 2 when no board answered.

Every run flashes the board. Set ``NO_UPLOAD=1`` to test the firmware that is already on it.
The board is found by the ``FQBN`` setting (UNO R4 WiFi by default), or pass the port. Close the Arduino
IDE's serial monitor and KSP first, since only one program can hold the port.

Deploying to KSP
----------------

``./ci deploy_all`` covers all three production projects. It checks KSP, the board and Pi SSH/package/linger
prerequisites before building. After the local plugin/sketch builds, it runs ``deploy_hmi``, which
cross-compiles the HMI here, copies it to the Pi and runs its tests there before restarting ``ksphmi.service``
(see `Cross-compiling the Pi HMI`_). Only then does it
install the plugin and flash the Arduino, so an unreachable Pi, missing Pi prerequisite or failed HMI build/test
stops the command before those hardware writes. This is not a transactional deployment: a later plugin or board
failure does not roll back a successful Pi deployment. See :doc:`hmi` for the Pi's one-time setup and SSH alias.

Cross-compiling the Pi HMI
--------------------------

Deploys from the PC or the Mac cross-compile the HMI (user, 2026-11-17: the Pi builds far slower than the PC);
on the Pi itself ``./ci install_hmi`` builds natively from its ``~/dev`` checkout (user, 2026-11-19, see
:doc:`hmi`). This PC (inside WSL) or a Linux machine builds ``ksphmi`` and its test programs for the Pi's
aarch64 Debian 13:

``./ci hmi_sysroot [--force]``
   Copies the Pi's headers, gcc runtime, crt objects, pkg-config files and the libraries SDL2, SDL2_ttf and
   libstdc++ need (``ldd`` closure, about 60 MB, about 30 s) into ``build/pi-sysroot``.
   ``hmi-cpp/cmake/pi-sysroot-files.sh`` lists them on the Pi. Absolute links are made relative, and ``lib``
   points to ``usr/lib`` (merged ``/usr``). The copy is made again only when ``build/pi-sysroot/.stamp``
   changes: the sha256 of the Pi's ``dpkg-query -W`` list plus the checksum of the file list.
``./ci build_hmi_pi``
   Runs ``hmi_sysroot``, then builds with ``hmi-cpp/cmake/aarch64-pi.cmake`` (``CMAKE_SYSROOT``, pkg-config
   limited to the sysroot) and ``-DKSPHMI_TEST_SOURCE_DIR=.``, so that the tests read ``config.toml`` and
   ``tests/data`` from their working directory on the Pi. The compiler is ``aarch64-linux-gnu-g++`` when it is
   installed. Otherwise Ubuntu 24.04's cross g++ 13 is unpacked without root (``apt-get download``), and so is
   Ninja. ccache is used when installed. On WSL the build tree, the toolchain and a mirror of the sysroot live
   on WSL's ext4 (``~/.cache/ksphmi-cross/<cksum of the checkout path>``), because NTFS through ``/mnt/c`` is
   about five times slower (108 s instead of 22 s cold, and 26 s instead of 0.1 s for a no-op). Only the
   programs are copied to ``build/hmi-cpp-pi``.

   Measured on this PC: 22 s cold, 6 s after touching one ``.cpp``, 4 s with nothing to do.

   It then checks with ``readelf -V`` that the Pi's own ``libc``/``libstdc++``/``libgcc_s`` (their copies in the
   sysroot) define every ``GLIBC_``/``GLIBCXX_``/``CXXABI_``/``GCC_`` version the programs need. A cross g++
   newer than the Pi's gcc 14 would build fine and then fail at start on the Pi. g++ 13 needs at most
   ``GLIBCXX_3.4.30``, and the Pi has ``3.4.33``.

Once installed, the toolchain is one line in WSL or Ubuntu: ``sudo apt install -y g++-aarch64-linux-gnu cmake
ninja-build``. Without sudo the unpacked copy is enough.

``./ci deploy_hmi`` uses this path whenever a cross compiler is available. It takes a lock on the Pi
(``~/dev/run/ksphmi/.deploy.lock``, so only one deploy runs at a time; a lock older than 30 minutes is taken over
with a warning). It then cross-builds, copies the programs and the hmi-cpp files (``config.toml``, assets, systemd,
test data) to ``~/.local/share/ksphmi.next`` and runs the Pi test tier (below) there, at nice 15 and the idle I/O class (``HMI_PI_YIELD``: the running HMI has top
priority on the Pi, user rule 2026-12-05; ``ksphmi.service`` itself carries the highest CPU/IO weights). Only
when all of them pass does it install: ``~/.local/bin/ksphmi`` and ``~/.local/bin/ksptui`` (the terminal HMI,
:doc:`tui`; no service) are replaced by a rename, the previous binaries stay as ``ksphmi.prev`` and ``ksptui.prev``, and the staged files (without the test programs) replace
``~/.local/share/ksphmi``. Then it restarts the service and runs the smoke test (``./ci smoke_hmi``, see
:doc:`hmi`: no crash or systemd restart, display sizes, first frame, USR1 screenshots; a FAIL fails the deploy
without rolling back). A failed test leaves the running HMI untouched and the
new one in ``ksphmi.next`` for inspection. Without a cross compiler it prints a warning and falls back to an
on-Pi CMake build in ``~/.cache/ksphmi-build``.

**Pi test tiers.** The full test set took too long on the Pi (user, 2026-12-06), so ``deploy_hmi``, ``install_hmi`` and
``build_hmi_pi`` take a tier (``HMI_PI_TESTS`` in ``ci``):

* **quick** (the default; fixes, tests and features in development): ``ksphmi_tests``, ``ksphmi_redux_tests``,
  ``ksphmi_intro_tests``, ``ksphmi_audio_tests``, ``ksphmi_label_tests`` (``HMI_PI_TESTS_QUICK``),
  ``test_setup_kiosk.py``, ``test_screenshots.py`` (the real ``ksphmi`` draws frames on the Pi) and the
  ``ksptui --dump`` frame, then the smoke test after the restart. Its job is to never install an HMI that crashes
  on the Pi.
* **full** (``--full`` or ``HMI_PI_FULL=1``; required for major releases, and when a render/layout result may
  differ on the Pi's aarch64 build): the quick set plus ``ksphmi_render_tests`` (render and layout audit) and
  ``ksptui_tests`` (golden frames), ``HMI_PI_TESTS_FULL``.

The PC and the Mac still run every suite (``./ci test_hmi``) before any deploy. The cross build always produces
both tiers' programs; only the chosen tier is copied to and run on the Pi.

``./ci install_hmi`` (on the Pi itself, Linux/aarch64 only, never while the HMI is in use: builds belong on the
PC) builds the same targets natively, at the same low priority, with the same
options (``-DKSPHMI_TEST_SOURCE_DIR=.``, Ninja when installed) into ``build/hmi-cpp-pi`` of that checkout, then
runs the same lock, staging, tests, install, restart and kiosk steps with local commands.

macOS (not implemented yet): clang is already a cross compiler. ``./ci hmi_sysroot`` works there. A Darwin
branch of ``build_hmi_pi_here`` would pass ``--target=aarch64-linux-gnu``, ``-fuse-ld=lld`` (Homebrew
``lld``) and the sysroot, and would use the Pi's own gcc 14 libstdc++ headers and crt files from
``usr/lib/gcc/aarch64-linux-gnu/14`` in the sysroot (already copied). The ABI check is then trivially
satisfied.

``./ci deploy`` builds the plugin and copies ``KSPSerialIO.dll``, ``PsimaxSerial.dll`` and, the first
time, ``config.xml`` to ``GameData/KSPSerialIO`` of a local KSP install, and ``KSPSerialIO.Hmi.dll`` to
``GameData/KSPSerialIO/Plugins`` when it was built.

``KSPSerialIO.Hmi.dll`` (the Pi's VAB ship report, :doc:`plugin`) is a separate .NET 4.7.1 project,
``KSPSerialIO/KSPSerialIO.Hmi/KSPSerialIO.Hmi.csproj``, not part of ``KSPSerialIO.sln`` (which targets 3.5).
``./ci build_KSPSerialIO`` builds it right after ``KSPSerialIO.dll`` with ``-p:KSPDIR=<install>`` (chosen as for
``deploy``; set ``KSPDIR`` to skip the question) and the .NET 4.7.1 reference assemblies downloaded into
``build/refasm-net471``. It references the install's ``KSP_x64_Data/Managed`` assemblies and
``GameData/kRPC/KRPC.Core.dll``, read-only. Without an install or without kRPC it is skipped with a warning; the
main plugin builds either way. ``./ci verify`` reports it as ``ship report: installed``. An existing ``config.xml`` is
never overwritten. It refuses to run while KSP is open, because the game keeps the DLL locked.

The installs are detected, not guessed, and ``./ci ksp_list`` shows them:

* the one launched last, read from Unity's ``Player.log`` (``Mono path[0]``), listed first;
* every Steam library in ``libraryfolders.vdf``;
* common GOG and ``Games`` folders on drives C: to H:.

Under WSL the same search covers the Windows side (``/mnt/c/Users/*/AppData/LocalLow`` for ``Player.log``,
the Windows Steam folders, ``/mnt/c`` to ``/mnt/h``), a Windows-style ``KSPDIR`` (``C:/...``) is converted with
``wslpath``, and the closed-game check also asks ``tasklist.exe``, because ``pgrep`` cannot see the Windows
``KSP_x64.exe`` (``KSP_WSL=0`` or ``1`` overrides the detection; ``tools/verify.py`` does the same).

With one install it is used directly. With several, ``ci`` prints a numbered list and asks which to
use (Enter picks the first). Without a terminal it stops instead of choosing, so scripts must set
``KSPDIR``, which also skips the question:

.. code-block:: text

   KSP installs found:
     1) C:/Users/alanl/wk/wk-rea/Kerbal Space Program  [last launched]
     2) D:/SteamLibrary/steamapps/common/Kerbal Space Program  [Steam]
   Install into which one? [1-2, Enter = 1]:

The default ``config.xml`` ships a macOS ``DefaultPort`` (discovery still finds the board on its own) and 115200 baud. An existing ``config.xml`` is never overwritten; ``RESET_CONFIG=1 ./ci deploy`` replaces it and keeps the old one as ``config.xml.bak``. Edit
``GameData/KSPSerialIO/PluginData/KSPSerialIO/config.xml`` in the install for your port (for
example ``COM5``) and ``BaudRate`` 115200 so KSP does not have to scan every serial port.

Linux PC host
-------------

The PC moves from Windows 11 + WSL2 to Kubuntu 26.04 LTS (2026-12-06). The Mac and Windows/WSL keep working;
``ci`` and ``tools/verify.py`` tell the platforms apart by themselves (``uname``, ``/proc/version``). On native
Linux everything runs in the normal shell: no wrapper, no ``tasklist``.

**Serial port.** The UNO R4 WiFi is a USB CDC device: ``/dev/ttyACM0`` (``arduino-cli board list`` shows it, so
``./ci upload_sketch`` and ``deploy_all`` find it without an argument). The device belongs to group ``dialout``; the
user must be a member once, then log out and in again (``id -nG`` lists it):

.. code-block:: bash

   sudo usermod -aG dialout "$USER"

Without it the port opens with "Permission denied" (``KSPSerialIO[LINK] candidate /dev/ttyACM0: open failed``).
Only one program may hold the port: close the Arduino IDE's serial monitor (and ModemManager probing, if it ever
grabs the board) before KSP or a flash.

**KSP under Proton or native.** Steam installs KSP 1.12.5 into
``~/.local/share/Steam/steamapps/common/Kerbal Space Program`` (``~/.steam/steam`` points there; the Flatpak Steam
uses ``~/.var/app/com.valvesoftware.Steam/.local/share/Steam``). ``./ci ksp_list`` searches all three and the
Proton prefix's ``Player.log`` (``steamapps/compatdata/220200/pfx/.../LocalLow/Squad/Kerbal Space Program``,
whose ``Z:/`` paths are read as Linux paths). Set ``KSPDIR`` when there is more than one:

.. code-block:: bash

   export KSPDIR="$HOME/.local/share/Steam/steamapps/common/Kerbal Space Program"

* **Proton** (Properties > Compatibility > force a Proton version; the usual case): Steam installs the Windows
  build, ``KSP_x64.exe`` runs under wine and the plugin sees a Windows: COM ports from the wine registry (wine maps
  ``/dev/ttyACM0`` to a COM name such as ``COM33``; when the ``SERIALCOMM`` key is empty the plugin falls back to
  ``SerialPort.GetPortNames()``, 0.19.39.0), ``KSP.log`` in the install folder, ``Player.log`` inside the prefix.
  Switching between Proton and native makes Steam download the other build into the same folder.
* **Native** (``KSP.x86_64``): the plugin also probes ``/dev/ttyACM*`` and ``/dev/ttyUSB*`` directly; the perf line
  has no Windows memory API (``private_mb=-1``, see :doc:`plugin`); ``Player.log`` is in
  ``~/.config/unity3d/Squad/Kerbal Space Program``; ``KSPSerialIO.Hmi`` builds against ``KSP_Data/Managed``.

**KSP closed.** Rule 1 of ``CLAUDE.md`` holds on Linux too. ``./ci`` (``ksp_running``) and ``tools/verify.py``
(``ksp_running``) run ``pgrep -f`` with one pattern that matches the native ``KSP.x86_64``, the macOS app and the
Proton game (a ``/`` or ``\`` followed by ``KSP_x64.exe`` or ``KSP.exe`` as a whole word, so a shell command that only
mentions the name does not count). When ``pgrep`` is missing or fails (exit code above 1) the state is unknown and
the check fails closed: ``ci`` stops, ``verify.py`` reports the game as running. ``pgrep`` comes from ``procps``,
installed on Kubuntu by default.

**Pi cross-build in an Ubuntu 24.04 distrobox.** ``./ci build_hmi_pi`` and ``deploy_hmi`` need a cross g++ no newer
than the Pi's gcc 14 (the ``readelf -V`` check above): Ubuntu 24.04's ``g++-13-aarch64-linux-gnu``, either installed
or unpacked by ``hmi_unpack_debs`` with ``apt-get download``, which asks the host's own archive for exactly those
package names. Kubuntu 26.04 is not 24.04: its default ``aarch64-linux-gnu-g++`` is newer than the Pi's gcc 14 (the
programs would need ``GLIBCXX`` versions the Pi lacks) and the g++ 13 cross packages may be gone from its archive. So the PC builds the Pi HMI inside an Ubuntu 24.04 container that shares the
home folder (checkout, ``~/.ssh`` with the ``ksphmi`` alias, ``~/.cache``):

.. code-block:: bash

   sudo apt install -y distrobox podman                       # once, on Kubuntu
   distrobox create --name ksp-cross --image ubuntu:24.04     # once
   distrobox enter ksp-cross -- sudo apt install -y g++-aarch64-linux-gnu cmake ninja-build \
       pkg-config rsync openssh-client                        # once (or let hmi_unpack_debs unpack g++ 13)
   cd ~/dev/ksp1/KSPKontroller
   distrobox enter ksp-cross -- ./ci deploy_hmi               # every Pi deploy

Do not install ``g++-aarch64-linux-gnu`` on the Kubuntu host itself: ``hmi_cross_env`` prefers an installed
compiler, and the host's would fail the version check. Everything else (plugin, sketch, ``./ci test_hmi``, kspsim,
``./ci verify``) runs on the host.

Requirements for the documentation
----------------------------------

* **Python 3** with ``pip`` (a virtual environment is created in ``build/venv``).
* **Java** to run PlantUML. ``plantuml.jar`` is downloaded to ``build/tools`` unless the
  ``PLANTUML_JAR`` environment variable points to one.
* **Doxygen** for the mod, firmware and HMI API reference.
* **Graphviz** for graph layouts used by PlantUML and Doxygen.
* Python packages are listed in ``docs/requirements.txt``.

Diagram conventions
-------------------

Diagrams are PlantUML sources in ``docs/diagrams``, one per file, and use standard UML notation:
class, sequence, state machine, activity and deployment diagrams. They are included with the
``uml`` directive, so editing a ``.puml`` file and rebuilding is all that is needed. Class
diagrams can use PlantUML's built-in layout engine; Graphviz is installed for other graph layouts.
The authoring and strict validation workflow is documented in :doc:`documentation`.

HMI and simulator development
-----------------------------

Use ``./ci build_hmi``, ``./ci test_hmi`` and ``./ci hmi --demo`` for a supported native toolchain (Linux,
macOS, or MSYS2 UCRT64 on Windows; WSL when MSYS2 is missing, see :doc:`hmi`).
``./ci test_hmi_container`` builds and tests in Docker; ``./ci hmi_desktop`` runs the real HMI and
kspsim GUI together. ``./ci test_hmi_desktop`` validates their GUI/protocol/browser path. On macOS with
Xcode, ``./ci ios_build`` builds the iPhone HMI for the iOS Simulator and ``./ci ios_sim`` runs it there
against kspsim on loopback (:doc:`development/ios`). See
:doc:`testing` for prerequisites, architecture selection, artifact paths and coverage limits.
