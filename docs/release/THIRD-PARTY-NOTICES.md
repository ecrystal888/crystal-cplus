# Crystal C++ IDE third-party notices

This package is the Crystal C++ IDE Core technical preview. It contains the
project executable and C++ headers. Qt is not included in this package.

## nlohmann/json

Crystal distributes template source derived from nlohmann/json 3.12.0 under
the MIT License. The complete license text is installed at
`licenses/nlohmann-json/LICENSE.MIT`.

## GCC and MinGW-w64 runtime

The Windows executable is linked with the GCC C and C++ runtime supplied by
the locked GCC 16.2.0 / MinGW-w64 14.0.0 UCRT toolchain. The executable does
not import the GCC runtime DLLs. Distribution must preserve the applicable
upstream runtime notices for the exact locked toolchain. The standard GNU GCC
Runtime Library Exception, version 3.1, is supplied verbatim at
`licenses/gcc-runtime/COPYING.RUNTIME`. The project license text is supplied
as `LICENSE`.

The package also contains the official MinGW-w64 v14.0.0 `COPYING` file at
`licenses/mingw-w64/COPYING`. Its Zope Public License 2.1 terms cover the
toolchain except source-marked Public Domain, BSD, or LGPL portions. The
retained file SHA-256 is
`99a69660981156c21336fdb5661f89341b013c94e4bf9e1c7467b4745718397f`.

## Build and verification tools

GDB, CMake, Ninja, Git, GitHub CLI, GitHub MCP Server and Python are build or
verification tools for this package and are not interactive runtime
dependencies of the installed CLI. Their exact versions and source locations
are recorded in `LICENSE-INDEX.json` and `SBOM.spdx.json`.

## Qt

Qt 6.13.0 is the approved baseline for the future Qt GUI. No Qt source or
binary is present in this core preview package. Before shipping Qt, the
release must include the verified official source archive digest, applicable
LGPLv3/GPLv3 notices, relocatable Qt libraries, and the corresponding-source
information required by ADR-0005 and ADR-0012.

The generated SPDX and license index are inventory aids. Items marked
`NOASSERTION` require completion before distributing the relevant files or
code in a final product release.
