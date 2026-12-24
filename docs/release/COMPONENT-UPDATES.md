# Component checks and manual updates

Crystal does not download updates during normal builds or execution. Update
actions are explicit, hash-verified, and staged outside the active tool
environment.

## Check versions

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\check-components.ps1
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\check-components.ps1 -Json

The check covers GCC, MinGW-w64, GDB, Make, CMake, Ninja, Git for Windows,
GitHub MCP Server, GitHub CLI, nlohmann/json, and Qt. It reports current,
latest, status, source, and check time.

## Prepare a candidate

For an independently packaged component, provide the exact version, official
source, archive URL, and SHA-256:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\update-component.ps1 -Name cmake -Version 4.5.2 -OfficialSource https://github.com/Kitware/CMake/releases/tag/v4.5.2 -PackageSource https://cmake.org/files/v4.5/cmake-4.5.2-windows-x86_64.zip -PackageSha256 146cb18047db605762c0ac1297fc52236d6d03ac0b866a40bbd680534d96d01d

Add -PackageFile with an already downloaded archive to work offline. The
archive is copied and hashed again before a candidate is accepted.

By default the requested version must match the latest official check and the
source host must match the approved official or package hosts for the
component. -AllowNonLatest and -AllowCustomSource are explicit overrides for
documented compatibility work. Downloads are limited to 2 GiB by default,
have a ten minute overall deadline, and must not redirect to unapproved hosts.

The result is written under out/component-updates by default and contains:

- components.lock.json marked pending-validation
- update-record.json with old/new versions, source, hash, and archive path
- downloads/ with the verified archive

The active environment and active component manifest are not changed.

## Bundled components

GDB, Make, and MinGW-w64 are not updated independently. Updating GCC requires
-IncludeBundled. The updater extracts mingw64/version_info.txt from the
hash-verified GCC archive and records all bundled versions in one candidate:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\update-component.ps1 -Name gcc -Version REPLACE_WITH_LATEST_ARCHIVE_VERSION -OfficialSource https://gcc.gnu.org/releases.html -PackageSource REPLACE_WITH_OFFICIAL_ARCHIVE_URL -PackageSha256 REPLACE_WITH_64_HEX_SHA256 -PackageFile path\to\verified-archive.7z -IncludeBundled

Attempts to change a bundled version without its verified parent archive are
rejected.

## Validate in isolation

Bootstrap GCC, CMake, and Ninja from the candidate into a new root:

    tools\bootstrap-environment.ps1 -Manifest out\component-updates\candidate\components.lock.json -InstallRoot O:\environment\candidate-version

Run the Debug and Release test suites with the new environment before using
it. Components without an automatic installer adapter, including Git, GitHub
CLI, GitHub MCP Server, nlohmann/json, and Qt, remain verified archives for
their documented manual installation or source build. No tool installs or
executes an unverified package for these components.

## Source-maintainer promotion

In a source checkout, promote a fully validated candidate:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\update-component.ps1 -Promote -CandidateManifest out\component-updates\candidate\components.lock.json

Promotion rechecks package hashes and bundled parent evidence, rejects changes
to unmarked components, and atomically replaces config/components.lock.json.
