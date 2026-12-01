# Requirements

Requirements express **ordering constraints** and **conditional execution** between sequences
and tests. They are passed to `Requires()` which either silently passes or skips the current
scope.

---

## How Requirements Work

```lua
Requires(Sequence("Setup"):ToPass())
```

1. `Sequence("Setup")` returns a **scope requirement** object pointing at the "Setup" sequence.
2. `:ToPass()` creates a **runtime requirement** that checks whether "Setup" passed.
3. `Requires()` evaluates the requirement:
    - If met → execution continues normally.
    - If unmet → the current scope is **skipped** (not failed).

The skip reason, in logs and reports, says which requirement was unmet: `UnmetRequirement: Sequence "Setup" has not
passed`. It carries no stack traceback. A custom requirement without a reason gives where it was required instead:
`UnmetRequirement: requirement at MyProduct/test.lua:12`. That is the line of the `Requires()` call: a helper
function that calls `Requires()` gives its own line. `return Requires(...)` and `pcall(Requires, ...)` leave no line to
give, and the reason is `UnmetRequirement: requirement (no reason given)`.

### Stage Behavior

| Stage | Order Requirements | `ToPass()`, `ToFail()`, `ToBeComplete()` | Custom (`RequirementSpecifier`) |
|---|---|---|---|
| **Generation** | Collected and fed to the sort algorithm | Always return `true` | Evaluated: unmet fails generation |
| **Validation** | Ignored (sort already done) | Always return `true` | Evaluated: unmet skips the scope |
| **Execution** | Ignored (sort already done) | Evaluated for real | Evaluated for real |

This means ordering is determined at generation time, and conditional execution is enforced at
runtime.

---

## Scope Requirements

Scope requirements are obtained by calling `Sequence()` or `Test()` as getters (without a
function body). They provide both **order methods** and **runtime methods**.

### Getting a Scope

```lua
-- Current sequence
Sequence()

-- A named sequence
Sequence("Power On")

-- Current test
Test()

-- A named test in the current sequence
Test("Check Voltage")

-- A test in another sequence
Sequence("Power On"):Test("Check Voltage")
```

### `:Test(name)`

Narrows the scope to a specific test within the referenced sequence.

```lua
Sequence("Setup"):Test("Initialize"):ToPass()
```

### `:Value(name)`

Retrieves an exported value from the referenced scope (set via `Expect(...):ExportAs(name)`).

```lua
local refVoltage = Sequence("Calibration"):Test("Reference"):Value("ref_voltage")
```

---

## Order Requirements

Order requirements influence how the sort algorithm arranges sequences and tests during
generation. They only affect **ordering**, not whether something runs.

### `:ToBeFirst()`

Places the current scope at the beginning of the execution plan.

```lua
Sequence("Setup", function()
    Requires(Sequence():ToBeFirst())
    -- ...
end)
```

### `:ToBeLast()`

Places the current scope at the end of the execution plan.

```lua
Sequence("Teardown", function()
    Requires(Sequence():ToBeLast())
    -- ...
end)
```

### `:ToBeBefore()`

The **referenced** scope must run before the **current** scope.

```lua
Sequence("B", function()
    -- "A" must run before "B"
    Requires(Sequence("A"):ToBeBefore())
    -- ...
end)
```

!!! note
    `:ToBeBefore()` means "the thing I'm pointing at should be before me." It creates a
    dependency from the current scope onto the referenced scope.

### `:ToBeAfter()`

The **referenced** scope must run after the **current** scope.

```lua
Sequence("A", function()
    -- "B" must run after "A"
    Requires(Sequence("B"):ToBeAfter())
    -- ...
end)
```

### `:ToBeRightBefore()`

Like `:ToBeBefore()` but implies direct adjacency (no other scope between them) when possible.

```lua
Requires(Sequence("Calibration"):ToBeRightBefore())
```

### `:ToBeRightAfter()`

Like `:ToBeAfter()` but implies direct adjacency.

```lua
Requires(Sequence("Verification"):ToBeRightAfter())
```

### Forward References

Order requirements support **forward references** — you can reference sequences or tests that
haven't been defined yet. The generation stage retries unresolved references until all are
satisfied or no progress can be made.

---

## Runtime Requirements

Runtime requirements are evaluated during **execution only**. They determine whether a scope
actually runs based on the results of previously-executed scopes.

### `:ToPass()`

The scope runs only if the referenced scope passed. A `disabled` scope counts as passed, and so
does a sequence that is `incomplete` because some of its tests are disabled: disabling a scope
doesn't skip its dependents. A `fail` or `skipped` scope doesn't count as passed.

!!! note "Reading a value of a disabled scope"
    A disabled scope produces no values, so a scope that reads one with `:Value()` is disabled
    with it (see [Enabling/Disabling at Runtime](../architecture/test-lifecycle.md#enablingdisabling-at-runtime)).
    Only reads made at generation are seen: a read generation didn't see raises an
    "Undetected dependency" error. At validation it stops the whole run before any UUT executes; at
    execution it stops the run of that UUT.

```lua
Sequence("Functional", function()
    Requires(Sequence("Power On"):ToPass())
    -- Skipped if "Power On" failed
end)

Test("Data Transfer", function()
    Requires(Test("Basic Link"):ToPass())
    -- Skipped if "Basic Link" failed
end)
```

This is the most common runtime requirement. It also implicitly creates an ordering constraint
(the referenced scope must run before the current one).

### `:ToFail()`

The scope runs only if the referenced scope **failed or was skipped**.
It's meant for extra diagnostics on a failure, so a `disabled` or `incomplete` scope, which counts
as passed, doesn't meet it.

```lua
Sequence("Error Recovery", function()
    Requires(Sequence("Main Test"):ToFail())
    -- Only runs if "Main Test" failed or was skipped
end)
```

### `:ToBeComplete()`

The scope runs unless the referenced scope was **skipped**: `pass`, `fail`, `disabled` and
`incomplete` all meet it.

```lua
Test("Cleanup", function()
    Requires(Test("Dangerous Operation"):ToBeComplete())
    -- Skipped if "Dangerous Operation" was itself skipped
end)
```

### `:ToBeEnabled()`

Makes the current scope **mandatory**: the operator can't disable it in the Test Viewer. It only
applies to the scope it's called from, and adds no ordering.

```lua
Sequence("Power", function()
    Test("Supply", function()
        Requires(Test():ToBeEnabled())       -- this test is mandatory
    end)
end)

Sequence("Safety", function()
    Requires(Sequence():ToBeEnabled())       -- the sequence and every test in it are mandatory
    Test("Interlock", function() end)
end)
```

While a scope is mandatory, the operator can't disable anything whose disabling, through the
value cascade (`:Value()` reads, see `:ToPass()`), would disable a mandatory scope, its sequence, or
a test of a mandatory sequence. That includes the values a mandatory test reads, and the values
its sequence body reads. If a regeneration makes a scope the operator had disabled mandatory, it is
enabled again, with what it needs, and a warning in the log; a sequence enabled again runs its
enabled tests again too.

Asking it of another scope, such as `Requires(Sequence("Other"):ToBeEnabled())`, fails generation.
At validation and execution it is always met: a mandatory scope is never disabled.

### `:HasPassed()` / `:HasFailed()`

Direct boolean queries (not wrapped in `Requires()`). Useful for branching logic within a test
body. They return the real result: a `disabled` or `incomplete` scope hasn't passed.
`:HasFailed()` is `not :HasPassed()`, so it is `true` for a `skipped`, `disabled` or `incomplete`
scope too; use `:ToFail()` to run only after a real failure.

```lua
Test("Conditional Check", function()
    if Sequence("Optional"):HasPassed() then
        -- Do extra verification
    end
end)
```

---

## Custom Requirements with `RequirementSpecifier`

For requirements that don't fit the scope-based model, create a custom runtime requirement with
`RequirementSpecifier()`:

```lua
Requires(RequirementSpecifier(function()
    return os.clock() < 300  -- Only run within first 5 minutes
end, "Within the first 5 minutes"))
```

**Parameters:**

| Name | Type | Description |
|---|---|---|
| `fn` | `function() → boolean` | Must return `true` (met) or `false` (unmet) |
| `reason` | `string?` | What is required. The skip reason is `UnmetRequirement: <reason>`; without it, the file and line of the `Requires()` call |

**Returns:** A `RuntimeRequirement` object compatible with `Requires()`.

!!! warning
    `Requires()` calls custom requirement functions in **every stage**, unlike scope requirements, which are always
    met during generation and validation. A function that is unmet during generation makes generation fail: return
    `true` outside `Stage.execution` when the condition only makes sense at run time.

---

## Combining Requirements

Multiple `Requires()` calls act as logical **AND** — all must be met for the scope to run:

```lua
Sequence("Advanced", function()
    Requires(Sequence("Setup"):ToPass())         -- Setup must pass
    Requires(Sequence("Calibration"):ToPass())   -- AND Calibration must pass
    Requires(Sequence():ToBeAfter())             -- AND runs after both
    -- ...
end)
```

If any single requirement is unmet, the scope is skipped.

---

## Common Patterns

### Linear Sequence Ordering

```lua
Sequence("Step 1", function()
    Requires(Sequence():ToBeFirst())
    -- ...
end)

Sequence("Step 2", function()
    Requires(Sequence("Step 1"):ToPass())
    -- ...
end)

Sequence("Step 3", function()
    Requires(Sequence("Step 2"):ToPass())
    -- ...
end)
```

### Test Dependencies Within a Sequence

```lua
Sequence("Communication", function()
    Test("Open Port", function()
        -- ...
    end)

    Test("Handshake", function()
        Requires(Test("Open Port"):ToPass())
        -- ...
    end)

    Test("Data Exchange", function()
        Requires(Test("Handshake"):ToPass())
        -- ...
    end)
end)
```

### Cross-Sequence Test Dependencies

```lua
Sequence("Calibration", function()
    Test("Measure Reference", function()
        local ref = measureReference()
        Expect(ref, "Reference"):ToBeInRange(4.9, 5.1):ExportAs("ref_value")
    end)
end)

Sequence("Verification", function()
    Requires(Sequence("Calibration"):ToPass())

    -- If "Measure Reference" is disabled, so is this test (see :ToPass()).
    Test("Compare to Reference", function()
        local ref = Sequence("Calibration"):Test("Measure Reference"):Value("ref_value")
        local measured = readVoltage()
        Expect(measured, "Matches Reference"):ToBeNear(ref, 0.1)
    end)
end)
```

### Always-Run Teardown

```lua
Sequence("Teardown", function()
    Requires(Sequence():ToBeLast())
    -- No :ToPass() requirement — runs regardless of previous failures

    Test("Power Off", function()
        disablePower()
    end)
end)
```

---

## Summary Table

| Method | Type | Effect |
|---|---|---|
| `:ToBeFirst()` | Order | Place scope first |
| `:ToBeLast()` | Order | Place scope last |
| `:ToBeBefore()` | Order | Referenced runs before current |
| `:ToBeAfter()` | Order | Referenced runs after current |
| `:ToBeRightBefore()` | Order | Adjacent before |
| `:ToBeRightAfter()` | Order | Adjacent after |
| `:ToPass()` | Runtime + Order | Run only if referenced passed (or is disabled, or incomplete) |
| `:ToFail()` | Runtime + Order | Run only if referenced failed or was skipped |
| `:ToBeComplete()` | Runtime + Order | Run only if referenced was not skipped (disabled is fine) |
| `:ToBeEnabled()` | Selection | The current scope is mandatory: the operator can't disable it |
| `:HasPassed()` | Query | Returns `true` if referenced passed |
| `:HasFailed()` | Query | Returns `true` if referenced has not passed |

---

## See Also

- [Sequences & Tests](sequences-and-tests.md) — `Requires()`, `Sequence()`, `Test()`
- [Test Lifecycle](../architecture/test-lifecycle.md) — how the sort algorithm uses order requirements
- [Expectations](expectations.md) — `:ExportAs()` for sharing values between scopes
