# Babylon Native review guidelines

Babylon Native runs Babylon.js on native platforms. It has several graphics backends (D3D11,
D3D12, Vulkan, Metal, OpenGL/OpenGL ES) and several JavaScript engines (Chakra, V8,
JavaScriptCore, QuickJS, Hermes). Most defects that reach review are code that is correct on one
backend or engine and wrong on another, or lifetime and threading bugs that tests rarely catch.

Use these guidelines when reviewing or writing a change. Each rule can be checked from the diff and
the pull request description. Before you report a finding, confirm it against the code. Say whether
it must be fixed or is a suggestion.

## Pull request description

- The description says what was wrong, how the change fixes it, and how it was validated (what was
  run, where, and the result). A bug fix links its issue with `Fixes #N` when one exists.
- It states, for every graphics backend and JavaScript engine, whether the change was tested,
  covered only by CI (name the jobs), not affected (say why) or not tested (say why, and the
  risk). One line can cover a group, such as "All engines: not affected, because ...".
- Claims such as "no behavior change", "tested on all backends" or a test count are backed by
  something a reviewer can check: command output, a CI run or a measurement. The description also
  says what wasn't verified.
- It matches the final code. Flag statements about files, behavior, tests or coverage that the
  diff contradicts.
- Gaps are stated as facts ("The Android app has no Dawn code path"), not as plans ("not supported
  yet", "for now"). Planned work links a public issue.
- One concern per pull request. Unrelated fixes, refactors, dependency bumps and CI changes go in
  separate pull requests. When a CI or build change must ship with a product change, the
  description explains it in its own paragraph.

## Tests

- A bug fix adds or changes a test that fails without the fix. The description says how it fails
  on the base commit. If no automated test is possible, it says why and gives manual reproduction
  steps.
- A test checks the result it claims to cover (pixels, values, state), not just that a call
  returned. A test that expects an error isn't coverage of the success path.
- Tests are independent: they pass in any order and when repeated, and restore any global state
  they change. A test that can fail by chance has a watchdog and reports how often it fails with
  and without the fix.
- New tests run in at least one CI job, and the description names it.
- Existing tests aren't weakened. Flag removed tests or assertions, weaker checks, new skips,
  `DISABLED_` prefixes, `it.only`, higher visual-test `errorRatio` or `threshold`, reference
  images updated without showing the new output is correct, and new sanitizer suppressions. Any
  such exclusion has a reason, a linked tracking issue, the affected configurations and a removal
  condition. It covers the narrowest scope possible, such as one test on one engine.
- A visual-test difference from the browser is fixed in Babylon Native, or in the upstream
  Playground scene (with its `playgroundId` bumped). Rewriting the scene in the test configuration
  (`replace` and similar fixtures) is a last resort: the entry says which Babylon Native limitation
  makes it necessary, links the tracking issue and states when it can be removed. A fixture
  identical to the one Babylon.js uses for the same test isn't a rewrite.
- Imported upstream conformance tests aren't edited to pass. A failing case is excluded for that
  engine instead.
- New test files follow their directory's naming: `Tests.<Area>[.<Sub>].cpp` in
  `Apps/UnitTests/Source`, and `tests.<area>[.<sub>].ts` for JavaScript tests.

## Platforms and engines

- Shared code doesn't branch on platform, backend or engine with `#if`. Prefer a capability query
  (such as a bgfx caps flag), then a per-platform source file. An `#if` needs a comment saying why
  those don't work.
- A capability is advertised only where it's implemented, and a test that uses it runs on each
  configuration that advertises it.
- A change applies only to the configurations that need it. If it's applied more widely, the
  description says why.
- Untranspiled JavaScript (`Apps/*/Scripts/**/*.js` and JavaScript embedded in native sources)
  must parse on Chakra. Flag optional chaining (`?.`), nullish coalescing (`??`), logical
  assignment (`||=`), optional catch binding, object spread and rest, class fields and private
  members (`#x`), async generators and `for await`, numeric separators, BigInt literals, newer
  regular expression features (named groups, lookbehind, `s`/`d`/`v` flags) and dynamic `import()`.
- That JavaScript and the unit-test JavaScript use only builtins Chakra has, or check for them
  first. Examples: `.flat()`, `.flatMap()`, `.at()`, `.findLast()` and `.toSorted()`. Chakra's
  `Array.prototype.sort` isn't stable, so a reference sort must break ties explicitly.

## JavaScript interface

- A native function called from JavaScript checks the argument count and each argument's type
  before converting it. Bad input throws a JavaScript `TypeError` or `RangeError`; it never
  crashes, asserts or reads out of bounds.
- Sizes, offsets and counts from JavaScript are checked against the buffers they index, with
  integer overflow ruled out, before anything is allocated or read. Allocations sized by
  JavaScript are bounded. Objects are unwrapped only after checking their native type.
- State read before calling back into JavaScript (a getter, `valueOf`, `ToNumber`) is read again
  afterwards.
- A change to a public contract (headers in `Include/` directories, JavaScript-visible API, build
  options) is called out under its own heading: what changes, who is affected, and whether it's
  compatible.
- Polyfills of web APIs follow the specification and browser behavior, including defaults, edge
  cases and errors. The description cites the specification section.
- When a change is paired with a Babylon.js change, the description links the counterpart, and
  both merge orders work: new Babylon Native with released Babylon.js, and released Babylon Native
  with new Babylon.js.
- Babylon.js npm packages are pinned to a published version, all at the same version (except
  `@babylonjs/havok`), with the lock file updated in the same change.

## Native robustness

- **Lifetime.** A GPU resource stays alive until every frame that uses it has been submitted, and
  is destroyed on the graphics thread. Work deferred to a later frame or another thread holds a
  strong reference or a checked handle. It doesn't capture raw `this` of an object JavaScript can
  dispose. Disposing an object with work in flight cancels or drains that work without crashing,
  leaking or calling back into the disposed object.
- **Threads.** A function that must run on a specific thread (JavaScript, render, platform UI)
  says so in a comment or an assertion. Shared data is protected by a lock or an atomic, or is
  handed over through a dispatcher. No lock is held while calling into JavaScript, waiting for a
  frame, or calling code that may take another lock.
- **Failures.** Every failure is handled or reported. JavaScript-facing code rejects the promise
  or throws with a message that names the operation. An unsupported format, backend or feature is
  rejected with an error. It never silently produces zeros, a black image or a no-op. Error paths
  leave no partial state and leak nothing.
- **Render state.** Defaults and state tracking match WebGL (culling, depth, blending, stencil,
  viewport). A change to them cites the WebGL behavior it matches.
- **Hot paths.** Work whose result doesn't change between calls (lookups, allocations, string
  building, state queries) isn't done per draw or per frame.

## Shaders

- A change that alters successful compiled shader output, the cache format or cache hashing
  increments `CACHE_VERSION` in `Plugins/ShaderCache/Source/ShaderCacheImpl.cpp`, with a
  `// <version>: <reason>` comment. The version never decreases.
- Shader changes report results for every output language: HLSL (D3D11, D3D12), MSL (Metal),
  SPIR-V (Vulkan) and GLSL/GLSL ES (OpenGL, OpenGL ES).

## Dependencies

- Git dependencies are pinned to a full 40-character commit SHA, never a branch. Archive downloads
  have a `URL_HASH`. Changed npm requirements update their `package-lock.json`.
- Dependencies come from their public upstream or a fork owned by the project's organization,
  never a personal fork or a private repository.
- A dependency update names the old and new revision and summarizes what it brings in.
- A new dependency says why it's needed and what it costs in binary size. Each third-party
  component has its license file next to it and an entry in `NOTICE.md`. Vendored code records
  its source, revision, upstream path and license.

## Style and documentation

- C and C++ changes follow `.clang-format`. Added lines have no trailing whitespace and use LF
  line endings, unless the file type requires otherwise.
- New code matches the surrounding code and reuses existing infrastructure (dispatchers, loggers,
  the Playground's `DumpFailure` reporting, build helpers) rather than adding a parallel
  mechanism.
- No commented-out code, unused code, debugging output, `debugger` statements, debugger breaks or
  modal dialogs. No debugging-only flags (`--capture`, `--break-on-fail`, `--debug-trace`,
  `--include-excluded`) in CI pipelines.
- Read the diff as one change, not commit by commit. Flag code that only an earlier iteration of
  the change needed (an unused helper, parameter, option or include, or a workaround for a problem
  the change now fixes), logic the change duplicates or that an existing helper already provides,
  and shortcuts such as a hard-coded value, a broad suppression or a sleep where the proper fix is
  within the change's scope.
- `TODO`, `FIXME`, `HACK` and `XXX` comments reference a tracking issue, for example
  `// TODO(#1234): ...`.
- Comments in changed code, and in unchanged code next to it, are still true after the change.
- New `BABYLON_NATIVE_*` and `JSRUNTIMEHOST_*` build options are documented with what they do,
  their default and the platforms they apply to. New Playground command-line flags, `DumpFailure`
  categories and test settings are documented too.

## Cost

- A change that noticeably grows a binary, build time or CI time says so, with the measurement and
  why it's worth it. CI changes report job durations, with macOS and Windows runners called out.
