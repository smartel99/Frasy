# Test Viewer — Implementation Plan

Live, per-UUT view of the solution tree (sequences → tests) with coloured status bullets.
Builds on the existing skeleton in `Frasy/src/layers/test_viewer.{h,cpp}` (F6).

## Requirements

- Full tree is visible **before** a run starts: generated as soon as an environment is loaded.
- Bullets (same for sequences and tests):

  | State | Bullet |
  |---|---|
  | Not run yet | hollow ring, text colour |
  | Disabled | filled gray |
  | Skipped (unmet requirement) | hollow gray ring |
  | Running | filled orange |
  | Passed | filled green |
  | Failed / error | filled red |
  | Incomplete (sequence with a disabled test, none failed) | green ring, gray fill |

- Sequences collapsed by default, auto-expand when they start, auto-collapse when they **pass**
  (failed ones stay open). Manual toggling by the operator is otherwise respected.
- UUT selector with `<` `>` arrows + combo, same pattern as `ResultAnalyzer`.
- The Test Viewer is **read-only**: operators must not be able to disable tests in production.
- Enable/disable checkboxes live in a separate **Test Selection** window, not reachable by regular operators,
  and actually gate execution (locked while running).

## Current state (findings)

| Area | Status |
|---|---|
| `Models::Solution` | `unordered_map`s → **execution order is lost**. Generation inserts `Sequence{}` / `Test{}` → `enabled = false` by default. |
| `Sequence::state` / `Test::state` | `std::vector<ExecutionState>` already exists (per-UUT), never filled. |
| `MainApplicationLayer` | Doesn't override `GetSolution()` (viewer always sees the empty static one); `generate()` is commented out. |
| Environment loading | Owned by the derived app (`makeOrchestrator()` in demo, `loadProduct()` for MCP), both via `ProductProvider::setup()` → `Orchestrator::loadUserFiles()`. `MainApplicationLayer` gets no notification. |
| `Orchestrator::generate()` | Shares `m_running` with `runSolution()`: a run started during generation is rejected with a modal "already running" dialog, and `generate()` pops a modal "busy" dialog. |
| `__progress` | Added for headless mode (0129f9b). Only bound in the execution stage when `m_progressCallback` is set, which only `HeadlessRunner` does (feeds `ProgressReporter` → text/JSON on stdout). No-op in GUI and MCP. |
| Disabled/skipped | Disabled test emits `test_end(pass=true)` → indistinguishable from pass. Disabled sequence emits `sequence_start` and never `sequence_end`. |
| Aborts | A test/sequence that `error()`s out (stopAll, Lua error) never emits its `_end` → would stay orange forever. |
| `enable_list` | Gating works in Lua (`IsScopeEnabled`) but is reset to `{}` in `load_tests.lua` and never populated. `Enable/Disable` write `s[test] = bool` while `IsScopeEnabled` reads `test.enabled` → runtime error; missing test entry also errors. |
| Threading | `m_solution` is written by the generation thread and would be written by UUT threads; UI reads it unlocked. |
| Disabled → board result | A disabled or skipped scope keeps `result.pass = false` (`scope_result.lua` default), so its sequence fails and the board FAILS. Safe, but by accident of the defaults rather than an explicit rule. |
| Access control | No admin/debug mode exists in Frasy; the demo only has a hotkey (F10) for skip-verification. |

## Phases

Ordered so each phase builds and runs on its own, and the first visible result (tree before a run) lands early.
One commit per phase on `feature/test-viewer`.

```
1 Model ──► 2 Generate on load ──► 3 State tracking ──► 4 Lua events ──► 6a Enable wiring ──► rebase onto PR38
  ──► 4b Results from PR38 ──► 6c Dependencies ──► 5 Viewer UI ──► 7 Docs
                                                └──► 6b Test Selection window (unlock decision)
```

PR38 (`feature/test-report-result`, result strings and report formats) changes what Phase 4 built on: the branch is
rebased onto it after 6a, then 4b and 6c adapt to it.

### Phase 1 — Model

Foundation, no visible change. Everything else reads these structures.

- `ExecutionState`: add `skipped` (unmet requirement), keep `disabled` for operator/Lua disable.
- `Solution`: add `std::vector<std::string> sequenceOrder`; `Sequence`: add `std::vector<std::string> testOrder`.
  Filled in `runStageGenerate()` by walking sections → stages → subsequences → test stages, first-appearance order,
  deduped (a sequence can be split across sections).
- Generation creates entries as enabled, and **preserves existing enable flags** on regenerate.
  Flags are cleared only when the environment or tests folder changes (MCP `run_tests`, F9 and Reload
  call `loadUserFiles()` again for the same product).
- `Solution::ResetStates(std::size_t uutCount)`: resize `state` vectors to `uutCount + 1` (UUTs are 1-based),
  set each to `disabled` if not enabled, else `idle`.
- Parsing and replacing are split so the live solution is never half-built:
  `static Solution FromGeneration(std::istream&)` (throws on bad input) and
  `ReplaceWith(Solution&& fresh, std::size_t uutCount)` (copies flags, resets states, move-assigns).

**Done when:** generating the demo product gives the expected order, all entries enabled.

### Phase 2 — Generate on environment load

First visible milestone: the existing skeleton viewer shows the tree as soon as a product is picked.
Needs Phase 1, or every entry shows as disabled.

- Orchestrator:
  - `std::atomic<std::uint64_t> m_loadId`, bumped at the end of a successful `loadUserFiles()`; `getLoadId()`.
  - Split generation from runs: own `std::future<void> m_generating` (`isGenerating()`), so `isRunning()` only
    reflects runs. `std::mutex m_generateMutex` is held for the whole of `runStageGenerate()`, so background and
    run-time generation serialize.
  - `runSolution()` no longer collides with a background generation: its `runStageGenerate(regenerate)` waits on
    `m_generateMutex`, then returns immediately when already generated.
  - `loadUserFiles()` and the product callback setters (`setLoadUser*`, `setPopupImport`, `setProgressCallback`)
    take `m_generateMutex`: they wait for an in-flight generation, which reads the state they reset and may be
    calling the callback being replaced.
  - `bool generate()`: returns false and logs a warning if running or already generating (no modal dialog).
  - `bool setSequenceEnable()` / `setTestEnable()`: thread-safe, return false and ignore unknown names (they may
    come from a reader's copy taken before a regeneration).
  - `m_running` and `m_generating` are the last members, so their destructors wait for their thread while
    everything it uses still exists.
  - `std::mutex m_solutionMutex` + `std::atomic<std::uint64_t> m_solutionRevision`. Needed now because the UI
    reads while the generation thread writes. Generation parses with `FromGeneration()` outside the lock, then
    `ReplaceWith()` and the revision bump happen under it.
  - Copy on change: `std::uint64_t getSolutionRevision() const` (atomic read) and
    `Models::Solution getSolution() const` (copy under lock). Each reader (Test Viewer, Test Selection) keeps its
    own copy and last seen revision; idle frames cost one atomic read:
    ```cpp
    if (const auto revision = getSolutionRevision(); revision != m_lastRevision) {
        m_lastRevision = revision;    // Read before copying: a change in between only costs one extra copy.
        m_solution     = getSolution();
    }
    ```
    Chosen over a change callback: it would fire on worker threads, where ImGui can't be touched, so it could
    only set the same "dirty" flag, and it would need a subscriber list.
- `Lua::GenerateOnLoad` (`generate_on_load.h`): `update()` calls `generate()` when `getLoadId()` changed and the
  orchestrator is idle, and only marks the load as handled once `generate()` accepted it. A load made during a run
  or a generation is generated once idle again, unless that run or generation already generated it
  (`getGeneratedLoadId()`, set by `runStageGenerate()` under `m_generateMutex`): regenerating would reset the
  run's states, e.g. right after every MCP `run_tests`, which loads and runs in the same frame.
- `MainApplicationLayer`:
  - `onUpdate()` calls `GenerateOnLoad::update()`. Works for every app without the derived class having to call
    anything, and stays on the main thread.
  - `onDetach()` waits for an in-flight generation: product callbacks may capture the derived layer, which is
    destroyed before `m_orchestrator`.
  - Overrides `GetSolution()` / `GetSolutionRevision()`; `generate()` → `m_orchestrator.generate()`.

**Done when:** picking a product (dropdown, startup, or MCP `load_product`) fills the viewer; MCP
`load_product` immediately followed by `run_tests` runs normally; headless output unchanged.

### Phase 3 — Orchestrator state tracking

C++ side of live progress. Needs Phase 1 (state vectors) and Phase 2 (mutex/revision).

- Always bind `__progress.report` in the execution stage. The binding updates `m_solution` states under lock,
  bumps the revision, then forwards to `m_progressCallback` if set (headless unchanged).
- Handle new types `sequence_disabled`, `sequence_skipped`, `test_disabled`, `test_skipped`.
  Start / end events never overwrite a `disabled`/`skipped` state; `*_disabled` / `*_skipped` always apply,
  and on a sequence also to its tests still idle.
- Rules in the model (`Solution::SetSequenceState()`, `SetTestState()`, `ApplyProgress()`, `DisableUut()`,
  `FinishRun()`), the orchestrator only locks and bumps the revision.
- `runTests()` resets the states right after the run's generation (`resetRunStates()`), so a regeneration can't
  undo it.
- On every way out of `runTests()` (scope guard): any node still `running` → `error`; anything still `idle`
  stays empty (never reached, e.g. after a stopAll).
- UUT marked `Disabled` → all its nodes `disabled`.

**Done when:** real runs in `FrasyTest_OrchestratorSolution` leave correct live and final states.
Note for test products: test bodies also run during generation (to collect requirements), so runtime-only
code must check `Context.info.stage == Stage.execution`.

### Phase 4 — Lua events (`orchestrator.lua`)

Small Lua-only change. Harmless alone; meaningful once Phase 3 consumes it.

- `RunSequence`: report `sequence_skipped` in the `UnmetRequirement` branch and `sequence_disabled` in the
  disabled branch. Both report `sequence_start` and never `sequence_end` today, so after Phase 3 alone such a
  sequence ends as `error` (aborted) once the run ends.
- `RunTest`: report `test_disabled` / `test_skipped` before the existing `test_end`. After Phase 3 alone those
  tests show as `passed`.
- Orchestrator tests: a sequence skipped because its required sequence failed, a sequence and a test disabled
  in Lua, a test skipped by a requirement (`FrasyTest_OrchestratorSolution`, real runs). Exact event order for
  each outcome in `FrasyTest_Orchestrator` (`progress_events.cpp`, recording `__progress` mock).
- Demo hashes regenerated (`demo_mode/generate_hashes.bat`), as `AGENTS.md` asks; that file isn't read at runtime
  (see follow-ups).
- No `test_end(false)` before `error(...)` re-raises (dropped): Phase 3's end-of-run cleanup already turns aborts
  into `error`, which the viewer shows apart from `failed`, and the extra `test_end` would change headless output.
- New event types reach products' `setProgressCallback()` (additive); `pass` is `true` on them, like the
  `test_end(true)` Lua reports for skipped tests.
- Headless drops unknown types (`else { return; }`), so its stdout stays the same.

### Phase 5 — Viewer UI (`test_viewer.{h,cpp}`)

Needs 1–4 for real data, but can be developed against 1–3.

- Interface: `getSolution()` by value + `getSolutionRevision()`, `getUutCount()`, `isRunning()`,
  `getUutState(uut)` (to tag disabled UUTs in the combo).
- Header: `<` combo `>` UUT selector; combo entries show a bullet with the UUT's overall state.
- Body: bullet + tree, no checkboxes. Sequences via `TreeNodeEx`, tests as
  `Leaf | NoTreePushOnOpen`, iterated via `sequenceOrder` / `testOrder`.
- Banner at the top when any sequence or test is disabled, so it's obvious every board will fail.
- Bullet: `ImDrawList::AddCircle` (hollow) / `AddCircleFilled`, colours per the table above;
  tooltip with the state name.
- Auto fold: per-UUT cache of the last seen sequence state; on `idle→running` → `SetNextItemOpen(true)`,
  on `running→passed` → `SetNextItemOpen(false)`. Only on transitions, so manual toggles stick.
  Switching UUT re-applies the rule from scratch for that UUT (running/failed open, others closed).
- Optional: `SetScrollHereY()` when a test becomes running on the selected UUT.

Done as:

- `TestViewer::Interface` gains `GetUutState(uut)` and `IsRunning()` (additive). The UUT count comes from the
  solution copy (state vectors are sized `uutCount + 1`), so no getter for it.
- Rules without ImGui in `layers/test_viewer_rules.{h,cpp}`, tested by `FrasyTest_TestViewer`: bullet per
  `ExecutionState` and `UutState` (`incomplete`: green ring, gray fill; `IncompleteFailed` is red), the fold
  decision, the UUT count, the banner and the tooltip.
- Folding also closes a sequence that ends `incomplete`, and opens on any change to failed or error (a failure seen
  without its run, between two frames); a failed or errored one stays open. `SetNextItemOpen()` goes right before
  `TreeNodeEx()`: the bullet's `Dummy()` would clear it.
- Found while checking the GUI: states only followed the flags at generation and run start. `ApplySelection()`
  updates idle/disabled states when a flag or a UUT's disabled state changes, and after a generation; a past
  run's results stay.
- Banner: "N sequences and M tests disabled: boards will end incomplete, not passed." (PR38: a disabled scope
  makes the board incomplete, not failed).
- Tooltip: the state, and for a scope disabled by the value cascade, the value it reads (`DisabledBy`, computed
  only while hovered).
- The checkboxes stay in a right-hand column, locked while running, until 6b moves them (agreed); removing them and
  `setSequenceEnable` / `setTestEnable` from `TestViewer::Interface` moved to 6b.
- `docs/panels/test-viewer.md` rewritten here (user-visible); Phase 7 keeps the rest of the docs.

### Phase 6a — Enable/disable wiring (before Phase 5)

Needs Phase 1. Must land before Phase 5 shows states: until flags gate Lua, `ResetStates()` marks an unchecked
entry `disabled` while Lua still runs it, and its failures or aborts would be shown as gray.

- `resetRunStates()` snapshots `Solution::DisabledScopes()` (only what's disabled, in order) under the solution
  lock; `pushEnableList()` (`pushSelection()` since 4b) writes it after `loadTests()` in every validation and
  execution state (generation doesn't need it). Nothing disabled → `{}`, as before, so headless and MCP see no change.
- Shape `{ [seq] = { enabled = b, tests = { [test] = { enabled = b } } } }`: tests nested so a test named
  `enabled` can't collide with the sequence's flag (the first draft had them flat).
- `Orchestrator.Enable/Disable` write that shape. `Disable(seq)` keeps its tests' flags; `Enable(seq)` after
  `Disable(seq)` re-enables (it did nothing before). `IsScopeEnabled` treats a missing sequence or test entry as
  enabled.
- `setSequenceEnable` / `setTestEnable` return `false` while running: the run uses its start snapshot.
- Lua-side test-level `Disable` needs the test registered, i.e. from its sequence's body after `Test()` (tests are
  registered when the body runs); the fixture's `Generate()` registers everything, real runs don't.
- Tests: Lua shape and semantics (`enable_disable.cpp`, `progress_events.cpp` through `Orchestrator.Disable`),
  `DisabledScopes()` (`FrasyTest_Models`), real runs gated by the C++ flags with marker files proving Lua skipped
  them, setters refused during a run (`FrasyTest_OrchestratorSolution`).
- Demo product `demo_mode/src/lua/user/test_viewer` (3 UUTs): every state, UUT-dependent outcomes (UUT 2 fails and
  skips, UUT 3 aborts in the last sequence), a test disabled from Lua, paced tests (`Context.values.gui.pace`,
  400 ms by default) to follow progress. Toggled from the F6 skeleton's checkboxes until 5 / 6b. Run as is by
  `DemoTestViewerTest` (pace 0), with and without C++ toggles, so it can't drift from what it claims.
  No `Sync()` in it: an abort stops every UUT's later sections (see follow-ups), which would hide the other UUTs'
  results; a sequence running across sections is covered by the orchestrator tests instead.

### Phase 4b — Results from PR38

After the rebase onto PR38, whose `test_end` / `sequence_end` carry a `Report::Result` (`pass`, `fail`,
`skipped`, `disabled`, `incomplete`).

- Rebase fallout first, in its own commits: PR38's tests wrote the flat `enable_list` directly and now go through
  `Orchestrator.Disable`; progress and run tests read result strings; aborts end `fail`, so a run-level `error`
  is covered by a sequence split by `Sync()` that another UUT's abort cuts short.
- `ApplyProgress(type, uut, name, parent, Report::Result)`; Phase 4's `*_skipped` / `*_disabled` events are
  dropped, the end events carry skips.
- `ExecutionState` gains `incomplete` (additive) rather than being replaced by idle / running / `Report::Result`:
  `idle`, `running`, `waiting` and `error` have no result, and the enum is visible to derived apps.
- Start events never overwrite `disabled` / `skipped`; end events always apply. Only `skipped` / `disabled`
  sequence ends cascade to idle tests: tests that never ran stay `idle` under a failed sequence, although the
  report fails them.
- The operator wins (review finding 2): C++ writes its snapshot to a separate `Context.orchestrator.selection`
  (`pushSelection()`); `IsScopeEnabled` requires both it and `enable_list`. `Orchestrator.Enable` on a scope the
  operator disabled leaves it disabled and logs a warning; Lua can still disable more. A scope Lua enabled again
  would otherwise run while shown gray, and end `disabled` instead of `error` when cut short.
- A test that stops the run now ends `fail`: `error` remains only for scopes still running when the run ends.
- `progress_events.cpp` stays next to PR38's `progress.cpp`: it checks the exact order through real generation and
  across sections.
- Demo: `Optional` and the toggled `Measurements` (UUT 1 and 3) end `incomplete`; the demo no longer reaches
  `error`. The bullet of `incomplete` is decided in Phase 5.

### Phase 6c — Scope dependencies

Fixes review finding 1 (validation states get the selection, so a disabled scope can break a dependent that
reads it). Disabling cascades only through values; any other requirement on a disabled scope is met or unmet so
that its dependents still run.

Edges recorded at generation (which runs every body once):

- `run` (D → D): D called `Requires(Test():ToBeEnabled())` or `Requires(Sequence():ToBeEnabled())`, so D is
  mandatory. Always to itself (6c.4: requiring another scope to be enabled has no real use, and was dropped).
- `value` (D → X): D read one of X's values with `X:Value(name)`.

Ordering requirements, `ToPass`, `ToFail` and `ToBeComplete` need no edge: after 6c.1, disabling their target
only changes whether the dependent runs. A dependent that also reads a value of its target has a `value` edge (6c.3).

**6c.0 — Only the operator disables (breaking, agreed)**

Lua's `Orchestrator.Enable` / `Disable` (public since the first Lua framework) let a script disable a scope on some
UUTs only, which breaks teams (`Team.Sync` mismatches, a sequence disabled on one UUT never syncs its tests) and
every rule below. Removed:

- `Enable` / `Disable` stay as stubs raising "were removed", so a product still calling them fails with a reason
  instead of `attempt to call a nil value`. `enable_list` is gone; `IsScopeEnabled` reads only the selection.
- With it go the operator-wins warning and its tests, and the demo's `Optional` sequence. Tests that disabled
  through `Orchestrator.Disable` write the selection as the host does (`Deselect()` in the fixture).
- Scripts skip a scope with a requirement instead (`skipped`).

**6c.1 — Requirements on a disabled scope (Lua)**

- At execution, on a disabled target: `ToPass` and `ToBeComplete` are met, so dependents run; `ToFail` is unmet
  (it's meant for extra diagnostics on a real failure). A scope skipped by its own requirement still counts as not
  passed.
- `HasPassed` / `HasFailed` keep the real result (as PR38 states); the disabled scope stays disabled in logs and
  reports, and the board is `incomplete`.
- `Team.Sync` is unchanged: after 6c.0 a scope is disabled on every UUT or none, so teammates send the same status
  for it.
- PR38's `ExecutionTest.RequirementOnDisabledTest_SkipsDependent` changes on purpose.
- Tests (every requirement kind on a disabled test and sequence, skipped vs disabled), `requirements.md`, demo: a
  sequence requiring a toggled one still runs.
- Merged together with 6c.3, never alone: until then, a `ToPass` dependent that reads a `Value()` of a disabled
  target runs and aborts the UUT's run with `NotFound` (it used to be skipped). `requirements.md` says so until 6c.3.

**6c.2 — Recording dependencies (Lua, then C++)**

- Generation's `Value()` records `{ from, to, kind = "value", name }` on a successful read, deduplicated
  (generation retries a test whose value isn't exported yet). `run` edges come with `ToBeEnabled()` in 6c.4; the
  format already carries a `kind`.
- Exported to a separate `lua/dependencies.json`; the solution JSON is reloaded and walked by Lua, so it stays as is.
- `Models::Solution::LoadDependencies()` loads the edges into the fresh solution; `ReplaceWith` carries them.
  `runStageGenerate` deletes both files first, so a failed write fails the generation.
- Limit, documented: only calls that run at generation are seen. A sequence body that raises aborts generation, so a
  `Value()` read there only works if its source generated first (pre-existing).

**6c.3 — Value cascade (C++)**

- Effective disabled set: the operator's flags (a disabled sequence takes its tests) plus every scope that reads a
  value of one in the set, transitively (cycles included). Computed, not stored: enabling a source again brings its
  readers back, and the checkboxes stay the operator's. A read from a sequence body disables the sequence; a
  sequence whose tests are all disabled by the cascade stays enabled (`incomplete`), as when the operator unticks
  them.
- Used by `DisabledScopes()` (so `pushSelection()` sends it, validation included) and `ResetStates()` (readers gray
  from the start of the run). `Solution::DisabledBy(sequence, test)` gives the value dependency that disabled a
  scope (nullopt when enabled or disabled by the operator), for 6b.
- A read of a disabled scope that generation didn't see raises "Undetected dependency: <reader> reads <name> of
  <source>, which is disabled ... make the read unconditional" at validation and execution, instead of `NotFound`.
  Checked in `Orchestrator.GetValue`, so direct calls are covered too.
- Integration run with verification on, which fixes finding 1.
- Test: a `ToPass` dependent reading a `Value()` of a deselected source ends disabled, and the run goes on. The
  `requirements.md` caveat from 6c.1 is replaced.
- Demo: Calibration's `Gain` reads Measurements' `Voltage` value; toggling `Voltage` off disables `Gain`.
- An undetected read at validation fails the validation, so no UUT executes; at execution it stops that UUT.
- For 6b, noted: `DisabledBy()` recomputes the cascade on each call, and `RequiredBy()` (6c.4) copies the solution
  and runs it twice, so the tree reads both once per solution revision, not per row and frame. Later: reports only say "Disabled" for a cascaded scope; the cause could be pushed
  with the selection and used as the reason (e.g. "reads ref of Cal/Ref").

**6c.4 — `Requires(Test():ToBeEnabled())`, mandatory scopes**

- Restricted to the current scope (agreed): requiring another scope to be enabled had no real use, and its target
  could be undeclared at validation and execution (no ordering). Generation records a `run` edge to itself; once
  every body has run, an edge to another scope fails generation with a clear message. At validation and execution
  it is always met.
- C++: `LoadDependencies` only accepts `run` edges to their own scope. `RequiredBy(sequence, test)` simulates
  disabling and returns the mandatory scope that wouldn't run anymore: the scope itself, its sequence, a test of a
  mandatory sequence, or a value source read by one (through the cascade). Enabling never breaks one.
- `setSequenceEnable` / `setTestEnable` refuse such a disable. After a regeneration, `ReplaceWith` enables
  mandatory scopes the operator had disabled (`EnableRequired()`, which follows sequences, tests and value
  sources), and the orchestrator logs a warning per scope.
- Tests, `requirements.md`, `test-lifecycle.md`, panel page, demo: Power's `Supply` is mandatory.

Public API: `Orchestrator.Enable` / `Disable` removed (6c.0, breaking); `ToBeEnabled()` is new (current scope
only); `ToPass` / `ToBeComplete` / `ToFail` change on a disabled target; setters refuse to disable mandatory scopes
and what they need; new queries (`DisabledBy`, `RequiredBy`).

### Phase 6b — Test Selection window

Needs 6a and 6c. Waits for the unlock decision (see open points).

- Move the checkboxes out of the Test Viewer, and `setSequenceEnable` / `setTestEnable` out of
  `TestViewer::Interface` (from Phase 5).
- New `TestSelection` layer: same ordered tree, one checkbox per sequence/test, all inside
  `BeginDisabled(isRunning())`. "Enable all" button.
- Not in the operator's menu or hotkeys. How it's unlocked is **to be decided** (see open points).

### Phase 7 — Docs

- `docs/panels/test-viewer.md` was rewritten in Phase 5; update it again when 6b moves the checkboxes.
- Model changes in `docs/architecture/test-lifecycle.md` are updated in each phase that changes them.

## Verification

Manual in `demo_mode`: multi-UUT run, one test disabled, one sequence disabled, one forced failure, one stopAll
abort, one unmet requirement; quick product switching; MCP `load_product` + `run_tests` back-to-back.
Check headless text and JSON output is unchanged.

Orchestrator-level behaviour is covered by `FrasyTest_OrchestratorSolution` (no hardware: products written to
disk, marker files make generation slow or broken, or hold a test while its live state is checked), including
`GenerateOnLoad` and real `runSolution()` runs on 2 UUTs (without verification, avoiding its two modal-dialog
preconditions). It is Debug only (other configurations verify the `lua/user` hash) and runs serially (shared
`lua/solution.json` and `logs/last`). The GUI itself is checked manually in `demo_mode`.

### Profiling copy on change (after Phase 5)

- Demo product `src/lua/user/large_solution/`: generated sequences/tests (e.g. 50 sequences × 20 tests,
  long names), 4+ UUTs, tests that finish fast so progress events arrive at a high rate.
- `FRASY_PROFILE_SCOPE` around `getSolution()` and the viewer render; read in the Profiler window
  or `profile_events.json`.
- Measure: copy time per frame, copies per second during the run, lock wait seen by UUT threads in
  `__progress.report`, and total run time with the viewer open vs closed.
- If the copy shows up: split a structure revision (generation) from a state revision (progress), and copy
  only the state vectors on state changes.

## Open points

- How the Test Selection window is unlocked: derived-app hook (e.g. `virtual bool canSelectTests()` on
  `MainApplicationLayer`, default `false`), a `config.json` key, build type (non-Dist only), or a mix.
  Any of these is public API and is flagged before implementation.
- Whether enable flags persist across runs (current plan) or reset after each run.

## Found along the way (separate follow-ups)

- `runSolution()` captures `serials` by reference in its async lambda. Current callers pass vectors that outlive
  the run, but a temporary would be read after it is freed.
- `loadUserFiles()` clears `m_expectationsVectors` twice and never clears `m_expectationsMutexes`, which grows
  by `uutCount + 1` on every load.
- `loadUserFiles()` runs on the UI thread in the demo and now waits for an in-flight generation: switching product
  during a generation freezes the UI for up to one generation. The demo's F9 is level-triggered, so one tap
  reloads on several frames and hits this on almost every reload.
- The product callback setters wait for a generation, but not for a run's validation and execution, whose UUT
  threads also call those callbacks. Replacing a callback during a run (product switch while running) is still
  a race; it predates this work.
- `OrchestratorTestFixture` registers `Team.Fail` with `lua.set_function("Team.Fail", ...)`, which creates a
  global named `Team.Fail` instead of a field of `Team`: Lua calling `Team.Fail()` hits nil.
- In `OrchestratorTestFixture`, `ScopeRequirement` keeps the implementation of the stage it was first required in
  (generation), so `ToPass()` isn't checked after switching to the execution stage. Real runs use one Lua state
  per stage and aren't affected.
- The demo's user-Lua hash is written where nothing reads it. `demo_mode/generate_hashes.bat` writes
  `src/lua/hash`, but CMake only syncs `src/lua/user` to `lua/user`, and `verifyHash()` reads `lua/user/hash`, so
  a non-Debug demo build fails the hash check whatever that file holds. The value is also computed over
  working-copy bytes (CRLF with `core.autocrlf`), so an LF checkout hashes differently. It had not been
  regenerated since the headless and MCP commits; regenerated in its own commit, which fixes nothing at runtime.
- `scripts/Windows/generate_hashes.bat` (a Frasy build step) assumes Frasy is a product's submodule
  (`../../src/lua/user`); building from this repository prints "The system cannot find the path specified".
- When one UUT's run fails (abort, Lua error), `runSections()` stops before the next section for every UUT
  (`hasAnyUutCrashed()`): the other UUTs' later sequences are never run and end as `error` / empty in the viewer.
  Possibly intended for teams and sync barriers, but surprising with independent UUTs.
