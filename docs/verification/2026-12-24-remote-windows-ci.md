# Remote Windows CI acceptance

- Date: 2026-12-24
- Repository: https://github.com/ecrystal888/crystal-cplus
- Accepted commit: f5e5fb6a1403a07914e5c31500e4171f6133cbd3
- Workflow: Crystal C++ IDE CI
- Run: https://github.com/ecrystal888/crystal-cplus/actions/runs/51563206085
- Result: success

All Windows steps completed successfully:

1. pinned checkout;
2. locked GCC download and SHA-256 verification;
3. bundled MinGW-w64, GDB, and Make version verification;
4. exact Git for Windows version verification;
5. all managed component latest-version checks;
6. full Debug CTest;
7. full Release CTest;
8. clean Release rebuild and binary reproducibility comparison;
9. two-package deterministic ZIP comparison;
10. clean-source package verification and file-set mutation tests;
11. installed executable smoke test and forbidden runtime DLL check;
12. Git whitespace check.

The run completed from a clean GitHub-hosted Windows runner without an O:
drive or local environment state. This supplies the first remote Windows CI
evidence required by CR-REL-002.

Production signing is intentionally not part of this push workflow. It
requires the protected public-release environment and approved certificate
secrets, and remains a separate manual release candidate step.
