# PCG Windows build and installation

The root `Makefile` is a Windows convenience layer over Sunshine's CMake/Ninja
build. The scripts live in this repository; a private-cloud-gaming checkout is
not required. Other platforms continue to use the native instructions in
[Building](building.md).

## Prerequisites

Use 64-bit Windows, GNU Make, Git, Node.js 22.12+ from the 22 LTS line (or a
compatible newer LTS), and MSYS2 at `C:/msys64`. The Windows builds run through
`msys2_shell.cmd -defterm -here -no-start -ucrt64 -c`.

Initialize the source checkout:

```powershell
git submodule update --init --recursive
```

In the MSYS2 UCRT64 terminal, install the build dependencies:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
  mingw-w64-ucrt-x86_64-boost mingw-w64-ucrt-x86_64-cppwinrt \
  mingw-w64-ucrt-x86_64-curl-winssl mingw-w64-ucrt-x86_64-miniupnpc \
  mingw-w64-ucrt-x86_64-nlohmann-json mingw-w64-ucrt-x86_64-libvpl \
  mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-opus \
  mingw-w64-ucrt-x86_64-MinHook
```

Then use a normal Windows terminal in this repository:

```powershell
make doctor
make build
make test
make package
make install-plan PACKAGE="D:/path/to/reviewed-package"
make install PACKAGE="D:/path/to/reviewed-package"
```

`make` without a target prints help. `build` configures and compiles Sunshine
and its web UI. `test` builds the native test executable and runs the selected
controller, configuration, pairing, authorization and crypto regressions.
`package` builds and tests first, then creates a fresh directory under
`cmake-build-pcg/pcg-packages/`. It includes the executable, zlib, common/Windows
assets, web UI, provenance and a SHA-256 manifest. The concrete path is printed
and saved in `cmake-build-pcg/pcg-package-path.txt`.

`make install` without `PACKAGE` performs build, tests and packaging before
updating the service. Specifying `PACKAGE` installs exactly that previously
reviewed candidate without rebuilding. `install-plan` has the same package
selection rules and validates the package before printing the planned update.

These install targets update an **existing configured PCG SunshineService** and
the existing per-user ParsecStream copy. They retain the service registration,
tools and configuration paths. They back up configuration and replaced files,
check that pairing state/certificate/private-key contents remain unchanged before
and after startup, enable `pcg_router`, and check the advertised capability.
Failure restores the previous service files/configuration. Administrator access
is requested through Windows UAC for the actual service update. First-time
service registration and pairing use the PCG host setup workflow.

The elevated launcher uses native 64-bit Windows PowerShell and records startup
errors even if the source checkout cannot be opened. For updates requiring UAC,
the result path is printed under `%LOCALAPPDATA%/ParsecStream/deployments/`.
Inspect the JSON and its adjacent `.error.txt` file after a failure. The parent
requires an explicit success result before reporting completion. Successful
service updates also report the active inbound firewall rules for that executable;
the updater does not alter firewall rules.

## Options

```powershell
make package VERSION=2026.1212.2 JOBS=6
make build MSYS_ROOT=C:/msys64 BUILD_DIR=D:/Sunshine/cmake-build-release
make configure DEPENDENCY_CACHE=C:/BuildCache/Sunshine
make test TEST_FILTER="Input*:ClientAuthorizationTest.*"
make install-plan PACKAGE="D:/packages/Sunshine" SERVICE_ROOT="C:/Program Files/ParsecStream"
```

Build-directory names must start with `cmake-build-`. The version defaults to
the current date in `year.monthday.1` notation. An existing CPM source cache is
reused; a fresh build defaults to `%LOCALAPPDATA%/PrivateCloudGamingBuild/cpm`.
Keep the dependency cache on NTFS when the checkout is on exFAT. The custom build
disables Sunshine's native tray because the PCG trays manage it.

The installer validates all manifest entries and excludes configuration and
service-tool replacements from the payload. Backup directories under the
registered ParsecStream installation permit administrators and SYSTEM only.
Updating Sunshine restarts the service once; controller-source transfer during
normal play does not restart the stream.

## Controller vibration

With `pcg_router = enabled`, controller motor feedback travels from the host
router over the local duplex pipe and into Sunshine's normal Moonlight feedback
queue. No Moonlight protocol change is required. Each message addresses the
paired client's local controller, with ordering and input watermarks to reject
stale commands after reconnect or physical replacement. Motors stop on stream
reset, router disconnection, or 300 ms without a feedback refresh.

Update the PCG host worker with Sunshine so it understands the feedback capability
in PCI1 byte 136 and returns PCF1 messages. Older write-only adapters remain usable
with the updated host worker for input only. The build's default regression
selection includes the PCG feedback decoder, routing and stream mailbox tests.
