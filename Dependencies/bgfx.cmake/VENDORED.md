# bgfx.cmake provenance

- **Source:** https://github.com/bkaradzic/bgfx.cmake
- **Revision:** 5ae5fa5b121974b9de084539bb784d97fa4cd8a6
- **Upstream path:** `.`
- **License:** CC0 1.0 Universal (see [LICENSE](LICENSE))

Until `bnr vendor-verify` recognizes `.` as the upstream repository root, pass `--upstream-path=` when verifying this record.

## Local modifications

- `CMakeLists.txt`: Uses the same FetchContent names as Babylon Native so the parent can supply its own pins, keeps standalone fallback pins inline, and exposes the transient buffer options supported by the pinned bgfx.
- `README.md`: Documents the local FetchContent names and how to override the dependency sources.
- `cmake/bimg/bimg.cmake`: Explicitly lists the Windows Imaging Component encoder source and header for the pinned bimg.
- `cmake/bx/bx.cmake`: Excludes sources already compiled by the amalgamated build, suppresses the unnamed-struct warning for consumers of bx headers on Microsoft Visual C++, and stops installing the removed tinystl headers.
- `cmake/dependency-pins.cmake`: Reads inline fallback pins and still accepts the variable assignments used in older wrapper releases.
- `.github/CODEOWNERS`: Omitted because ownership is managed by the containing repository.
- `.github/workflows/ci.yml`: Omitted because Babylon Native does not run the standalone wrapper's continuous integration.
- `.github/workflows/format.yml`: Omitted because Babylon Native does not run the standalone wrapper's formatting workflow.
- `.github/workflows/release.yml`: Omitted because Babylon Native does not publish standalone wrapper releases.
- `cmake/dependencies.cmake`: Removed because the standalone fallback pins are declared inline.

## Local files

- `CMakeLists.txt`
- `README.md`
- `cmake/bimg/bimg.cmake`
- `cmake/bx/bx.cmake`
- `cmake/dependency-pins.cmake`
- `VENDORED.md`
