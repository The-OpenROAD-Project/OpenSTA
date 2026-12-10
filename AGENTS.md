# OpenSTA (OpenROAD fork) - AI agent context

This repo is the OpenROAD fork of OpenSTA
(`The-OpenROAD-Project/OpenSTA`, staged through
`The-OpenROAD-Project-private/OpenSTA`), checked out as the
`openroad/sta` submodule of OpenROAD. Upstream is
`parallaxsw/OpenSTA` (maintainer James Cherry). Not every change here
goes upstream, but every change must keep OpenROAD building and passing
against **both** this fork and stock upstream OpenSTA.

## Critical Rules

1. **No QoR or UI change without a compelling reason.** A change must
   not alter timing results (delays, slews, arrivals, slack, power), the
   Tcl command surface (command names, arguments, defaults), or report
   formats. If a change does alter any of these (bug fix, requested
   enhancement), say so **loudly and explicitly**: in your reply to the
   user, in the commit message, and in the PR description. Name what
   changes, why, and which `.ok` files moved. Never update a golden
   `.ok` silently.
2. **Follow `doc/CodingGuidelines.md`** for all C++ (naming, `.cc`/`.hh`,
   return type on its own line, one argument per line, no braces on
   single-statement `if`/`for`, `switchCaseNotHandled` default, no
   `map[]` lookups, no globals or `thread_local`, no nested classes).
   Format by hand; lines under 90 characters. Do not run clang-format
   on the tree: `.clang-format` is only an approximation (85 columns)
   and rewrites nearly every file. When a function is renamed, realign
   its wrapped arguments in the declaration, definition, every call,
   and `.i` files. OpenROAD itself follows the Google C++ Style Guide
   (always-braces, `.cpp`/`.h`, 80 columns, return type on the same
   line); do not apply those rules here.
3. **No guard-clause `return`/`continue`/`break`.** Upstream prefers
   positive `if` blocks that wrap the work, with `else` when needed.
   This includes bare `return;` in void functions.
   ```cpp
   // Don't
   if (visited.contains(vertex))
     continue;
   visit(vertex);

   // Do
   if (!visited.contains(vertex))
     visit(vertex);
   ```
   Check the diff before committing; review every hit that is not a
   value-returning `return` at the end of a function:
   ```bash
   git diff <base>..HEAD -U0 -- '*.cc' '*.hh' '*.i' \
     | grep '^+' | grep -v '^+++' \
     | grep -nE '\breturn\b|\bcontinue\b|\bbreak\b'
   ```
4. **Avoid new public API.** Prefer changing existing functions. If a new
   function or Tcl/SWIG command that OpenROAD calls is truly needed (rare),
   gate it so OpenROAD still builds with stock OpenSTA. See
   [Fork-only API](#fork-only-api).
5. **Every new test is registered.** See
   [Adding a Regression](#adding-a-regression).
6. Never post to GitHub (comments, reviews, PRs) or push without the
   user's explicit OK for that specific action.

## Agent Skills

Skills live in `.agents/skills/` (`.claude/skills` links there).

| Skill | Purpose |
|-------|---------|
| `review-pr` | Review a PR: OpenSTA bug classes, a checklist of this file's rules, draft notes for a human to post |

## Fork-only API

The fork identifies itself with the `STA_OPENROAD_FORK` macro, defined
in this repo's `BUILD.bazel` (the AnalysisCorner work introduced it):

- C++: the `opensta_lib` `cc_library` has `defines = ["STA_OPENROAD_FORK"]`,
  so every dependent sees it.
- SWIG: the `sta_swig_defs` target passes `-DSTA_OPENROAD_FORK` to
  dependent swig modules (e.g. `dbSta`).

Because the define ships with this submodule, swapping in stock OpenSTA
drops it automatically. OpenROAD code that uses fork-only API must guard
it and fall back to stock behavior:

```cpp
#ifdef STA_OPENROAD_FORK
  sta->forkOnlyFunction(...);
#else
  // Stock OpenSTA path, same results.
#endif
```

```swig
// openroad/dbSta/src/dbSta.i
#ifdef STA_OPENROAD_FORK
%include "search/AnalysisCorner.i"
#endif
```

Mark fork-only additions in this repo with an `// OpenROAD fork:`
comment so they are easy to find when merging upstream. Reuse
`STA_OPENROAD_FORK`; do not invent per-feature macros. The CMake build
here does not set the define; OpenROAD builds with Bazel only.

Every public declaration in `include/sta/` or a `.i` file that stock
upstream lacks (a new function, member, class, or Tcl/SWIG command,
however small) carries `// OpenROAD fork:` on the declaration itself,
and gets a `doc/ApiChanges.md` entry tagged "(OpenROAD fork only)". The
declaration is what an OpenROAD developer reads before calling it, and
`grep -rn 'OpenROAD fork:' include` is how they tell fork-only API from
upstream API. OpenROAD's own rules require any call to such API to be
wrapped in `#ifdef STA_OPENROAD_FORK`.

Before adding fork-only API, ask whether the change belongs upstream. A
fix to code that came from upstream goes to `parallaxsw/OpenSTA`; it
needs no marker and no guard. When upstream adopts a fork-only API,
remove its marker here and the `#ifdef` guards in OpenROAD.

## Adding a Regression

There are two test trees. Pick the one matching the work.

### Top-level `test/` (upstream-style public tests)

1. Add `test/<test>.tcl`. First line is a one-line comment describing
   the test (`head -1` shows it). Reuse existing small Liberty/Verilog
   files; compress large ones.
2. **Add `<test>` to the `record_public_tests` list in
   `test/regression_vars.tcl`** (alphabetical). Upstream's Tcl
   regression driver runs only tests listed there, and `test/save_ok`
   reads the same list, so an unlisted test cannot be saved.
3. Build `sta`, then from `test/`:
   ```bash
   bash regression.sh ../build/sta <test>   # runs, diffs vs <test>.ok
   ./save_ok <test>                         # results/<test>.log -> <test>.ok
   ```
   Read `results/<test>.log` before saving; the `.ok` is the spec.
4. CTest registers it automatically (`tcl.<test>`) via the `*.ok` glob
   in `test/CMakeLists.txt`. Most of these ctests check only the exit
   code (`liberty_binary*` also diff against the `.ok`), so step 3's
   diff is what validates the output. A self-checking test
   with no `.ok` must be listed there with `sta_tcl_test(<test>)`.

### Per-module `<module>/test/` (fork-only coverage)

1. Add `<module>/test/<module>_<name>.tcl`. Shared data is at
   `../../test/`.
2. Register `<name>` (without the `<module>_` prefix) in
   `<module>/test/CMakeLists.txt` under `sta_module_tests`. The ctest
   is `tcl.<module>.<name>` and diffs against the `.ok`. Do not add
   these to `test/regression_vars.tcl`.
3. From the module test dir, run the test, read the log, then save:
   ```bash
   ./regression -R '<module>_<name>$'   # writes results/<module>_<name>.log
   ./save_ok <module>_<name>            # log -> <module>_<name>.ok
   ```
4. C++ unit tests go in `<module>/test/cpp/Test<Module>*.cc` (GTest).
   Register each new executable with `sta_cpp_test(<TestName>)` in
   `<module>/test/cpp/CMakeLists.txt`, or it is never built or run.

## Build and Test

```bash
# Standalone sta (from this directory)
cmake -B build && cmake --build build --parallel   # binary: build/sta

cd test && ./regression                    # everything (ctest wrapper)
ctest --test-dir build -R 'tcl\.<test>$'   # one top-level test
cd search/test && ./regression             # one module (ctest wrapper)

# OpenROAD against this fork (from tools/OpenROAD/)
bazelisk build //:openroad
bazelisk test //openroad/dbSta/test/... //openroad/rsz/test/...
```

Before calling a change done:

- `sta` builds; `ctest` passes and no top-level `.ok` diffs, or every
  diff is explained per rule 1. From `test/`, run every public test:
  ```bash
  for t in $(sed -n '/^record_public_tests {/,/^}/p' regression_vars.tcl \
               | grep -v '[{}#]'); do
    bash regression.sh ../build/sta $t > /dev/null || echo "FAIL $t"
  done
  ```
- OpenROAD builds against this fork. If the change touches API OpenROAD
  calls, also confirm OpenROAD builds against stock upstream OpenSTA.

## Git

- `git commit -s` (DCO).
- After committing here, `git add openroad/sta` in OpenROAD and commit
  the submodule bump there.
- Record API changes visible to callers in `doc/ApiChanges.md` and user
  visible changes in `doc/ChangeLog.md`.

## `.cursor/rules`

`.cursor/rules/` comes from upstream and describes James Cherry's own
setup (the private `pvt/test` driver, local paths). Those test
instructions do not apply to this fork. Where they conflict with this
file, this file wins. Do not edit `.cursor/rules/`; changes there
conflict on every upstream merge.

## Code Notes

- Debug output: `debugPrint(debug_, "category", level, ...)`. Always-on
  messages: `report_->warn(id, ...)` etc. with a new unique ID
  (`etc/FindMessages.tcl` lists them).
- File-local helpers: `static` inside `namespace sta`, not an anonymous
  namespace.
- Keep hot paths (search, delay calc) free of logging, allocation, and
  full-graph traversals; prefer incremental updates.
- Do not add comments or reformat unchanged code; keep diffs small so
  upstream merges stay easy.
