# Core preview packaging

The CPack External package is a reproducible Windows x64 ZIP for the core
command-line workbench. It is not a final desktop IDE package.

## Build

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release --target crystal-cpp-ide
cpack --config build\windows-x64-release\CPackConfig.cmake -C Release
```

The archive and sidecar checksum are written to:

```text
build/windows-x64-release/package/crystal-cpp-ide-core-0.4.0-preview-windows-x64.zip
build/windows-x64-release/package/crystal-cpp-ide-core-0.4.0-preview-windows-x64.zip.sha256
```

CPack stages the normal install tree and delegates ZIP creation to
`tools/create-reproducible-zip.ps1`. Entries are sorted, compressed with a
fixed method, and assigned the same 1980-01-01 timestamp. Running packaging
twice for the same installed tree must produce the same archive SHA-256.

## Package contents

- `bin/crystal-cpp-ide.exe`;
- installed C++ headers;
- package-specific `README.md`, `LICENSE`, `NOTICE` and `THIRD-PARTY-NOTICES.md`;
- component check/update/bootstrap tools and `config/components.lock.json`;
- development, component-update and release documentation under `docs/`;
- `licenses/nlohmann-json/LICENSE.MIT`;
- `licenses/gcc-runtime/COPYING.RUNTIME`;
- SPDX 2.3 JSON with file SHA-256 checksums;
- machine-readable and Markdown license indexes.

`tools/verify-release-package.ps1` verifies archive checksum, duplicate and
unsafe paths, complete actual/index/SBOM file sets, metadata consistency, file
hashes and the executable version smoke test. CI passes both
`-RequireCleanSource` and `-ExpectedSourceCommit`; a dirty tree or mismatched
commit cannot be presented as a public release package. Mutation tests add an
unindexed file, a duplicate entry and a wrong commit to prove each rejection.

## Open release controls

The generated index deliberately records unresolved distribution facts:

- exact MinGW-w64 runtime notice material supplied by the locked toolchain
  must be retained in the final public release package; the standard GCC
  Runtime Library Exception 3.1 text is already included verbatim;
- Qt is not present in this core preview and requires a verified official
  source archive SHA-256 before integration;
- production code signing, remote CI execution and product-level Qt GUI
  acceptance remain outside this core preview packaging slice.
