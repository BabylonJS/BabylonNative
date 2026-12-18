# Vendored code

- **Source:** https://github.com/nodejs/node
- **Revision:** def0bdf8abee441cfcbf793a8dc24a6f3b899573 (v24.13.0)
- **Upstream path:** test/js-native-api
- **License:** MIT (see ../../LICENSE)

## Local modifications
- `test_general/test.js`: expects `napi_get_version` to report 5, or 10 on Hermes (marked `[BN patch]`; see ../../README.md#source).

## Local files
- `**/CMakeLists.txt`
- `test_arraybuffer_detach/**`
- `VENDORED.md`
