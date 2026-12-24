# Crystal C++ IDE Core 0.4.0-preview

This archive is the Windows x64 command-line and core-library technical
preview. It is not a desktop IDE release. The package contains no Qt GUI and
does not expose a production debug workflow.

## Included

- bin/crystal-cpp-ide.exe
- C++ headers under include/crystal/ide
- component check, candidate update, Git lock verification, and isolated
  bootstrap scripts under tools/
- config/components.lock.json
- project and component documentation under docs/
- GPLv3, third-party notices, GCC Runtime Library Exception 3.1, SPDX 2.3 SBOM,
  and machine-readable file/license indexes

## Command line

    bin\crystal-cpp-ide.exe --help
    bin\crystal-cpp-ide.exe --version

The CLI supports toolchain management, single-file build/run, and project
build/clean. See docs/development.md for examples.

## Component versions

Check all managed components without changing the installation:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\check-components.ps1

Prepare an auditable candidate update:

    powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\update-component.ps1 ...

The complete workflow is in docs/component-updates.md. Updated packages are
verified into an ignored candidate directory. They do not overwrite the
current executable or environment.

## Release verification

The archive accompanies a .sha256 sidecar file. The installed SBOM and license
index include file hashes. Verify both before using the package.

## Boundaries

- Core preview only; no GUI, debugger UI, install registry integration, or
  automatic background update.
- Component updates are explicit and require a supplied SHA-256.
- Qt is a future GUI dependency and is not included.
- Public final distribution additionally requires production signing, an
  accessible source release, and final third-party notice review.

See docs/release/RELEASE-PACKAGING.md and docs/release/THIRD-PARTY-NOTICES.md.
