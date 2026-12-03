# Test Viewer

**Hotkey:** ++f6++

The Test Viewer shows the solution tree, all sequences and tests in execution order, with a status bullet
for each, live on one UUT at a time. The tree is there as soon as a product is loaded: it is generated
when the environment loads, before any run.

---

## UUT Selector

The `<` `>` arrows and the combo at the top pick the UUT shown. Each entry carries a bullet with that
UUT's overall state (idle, waiting, running, passed, failed, error, incomplete or disabled). Switching UUT shows
that UUT's states and folds the tree again for it (see [Folding](#folding)).

## Status Bullets

Sequences and tests share the same bullets. Hover a row for the state's name. Before a run, unticking a
checkbox, or disabling a UUT, shows at once: the scope, and what reads its values, turn gray. A scope that
already has a result from the last run keeps it until the next run starts.

| Bullet | State |
|---|---|
| Hollow ring, text colour | Not run yet (or waiting) |
| Filled orange | Running |
| Filled green | Passed |
| Filled red | Failed, or error (aborted, Lua error) |
| Hollow gray ring | Skipped: an unmet requirement |
| Filled gray | Disabled |
| Green ring, gray fill | Incomplete: a sequence holding a disabled test, none failed |

A scope disabled because it reads a value of a disabled one says so in its tooltip, e.g.
`Disabled: reads "ref" of Calibration/Measure Reference`.

## Folding

Sequences start folded. A sequence opens when it starts running or fails, and folds again when it passes or
ends incomplete; a failed sequence stays open. Only changes of state fold or unfold, so what you fold or unfold
yourself stays that way. While a test runs on the selected UUT, the tree scrolls to it.

## Disabled Warning

When any sequence or test is disabled, an orange line above the tree says how many, e.g.
`1 sequence and 2 tests disabled: boards will end incomplete, not passed.` A board with a disabled scope
is never a pass (see [Scope Results](../architecture/test-lifecycle.md#scope-results)).

## Enable/Disable Sequences and Tests

Before starting a run, sequences and tests can be toggled on or off with the checkboxes on the right.
They are locked while a run is in progress. Disabled items don't run: their result is `disabled`, and a
sequence with a disabled test is `incomplete` rather than passed. A test that reads a value of a disabled
one is disabled with it, and shown `disabled` from the start of the run. A mandatory test or sequence
(`ToBeEnabled()`, see [Requirements](../lua-reference/requirements.md)) can't be unticked, nor can what
it needs to run: its sequence, the tests of a mandatory sequence, and anything whose values they read. A
refused click leaves the checkbox as it was and logs which mandatory scope needs it.

!!! note "Moving to a separate window"
    The checkboxes will move to a separate Test Selection window that regular operators can't reach, so
    that the Test Viewer itself is read-only.

This is useful for:

- **Debugging** — run only the sequence you're working on.
- **Partial retesting** — skip sequences that already passed on a previous run.
- **Development** — disable tests that depend on hardware not yet connected.

---

## See Also

- [Test Lifecycle](../architecture/test-lifecycle.md) — how the Solution tree is structured
- [Sequences & Tests](../lua-reference/sequences-and-tests.md) — defining sequences and tests
- [Requirements](../lua-reference/requirements.md) — how disabled scopes interact with requirements
