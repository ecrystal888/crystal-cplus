# Public release candidate workflow

The manual GitHub workflow release-public.yml prepares a signed Core preview
candidate and its corresponding source archive. It does not create a tag,
push, or publish a GitHub Release.

## Required external controls

- a repository remote with the workflow committed;
- a protected GitHub environment named public-release;
- CRYSTAL_SIGNING_PFX_BASE64, containing an approved Authenticode PFX;
- CRYSTAL_SIGNING_PFX_PASSWORD;
- a Windows runner containing signtool.exe and access to the timestamp server
  configured by sign-release-executable.ps1.

The workflow also accepts one environment secret named CRYSTAL_CPLUS. Its
value can be a Base64 PFX for an empty-password certificate, JSON with
pfxBase64 and password fields, Base64-encoded JSON with the same fields, or a
combined PEM certificate/private-key file. PEM material is converted to a
temporary PFX with a randomly generated export password. Secret contents are
parsed only inside the runner process and are never printed.

The private key and password are never written to the repository. The workflow
decodes the PFX into the runner temporary directory, imports it into the
runner account certificate store, signs the installed executable, verifies
Authenticode, and removes the certificate and PFX in cleanup paths.

## Workflow order

1. Verify all component versions and the exact Git for Windows version.
2. Build and run all Release tests.
3. Install the package tree and sign bin/crystal-cpp-ide.exe.
4. Regenerate SBOM and file hashes after signing.
5. Create the deterministic ZIP and verify complete file sets.
6. Create a Git archive for the exact source commit and verify it.
7. Upload signed binary/source ZIPs, checksums, and source-release metadata as
   workflow artifacts.

## Local commands that do not require a certificate

    tools\create-source-release.ps1 -RequireCleanSource
    tools\verify-source-release.ps1 -Archive out\release\crystal-cpp-ide-core-0.4.0-preview-source.zip -ExpectedSourceCommit <full-sha>

The signing script can be tested only with an approved non-production
certificate. Production signing must run through the protected environment.

Successful workflow artifacts are release candidates. Publishing them still
requires review of the signature, SBOM, license index, source archive, checksum,
and release notes.
