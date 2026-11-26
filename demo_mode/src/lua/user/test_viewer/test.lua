--- @file    test.lua
--- @brief   test_viewer — sequences reaching every Test Viewer state, differently on each UUT.
---
--- UUT 1 passes everything it runs, UUT 2 fails a measurement and a handshake, UUT 3 aborts at the link check,
--- in the last sequence.
--- Every test pauses when executing (Context.values.gui.pace ms, 400 by default) so progress can be followed.
--- Toggle sequences and tests in the Test Viewer (F6) between runs: they are skipped and shown disabled.

local function Pace()
    if Context.info.stage ~= Stage.execution then return end
    local gui = Context.values.gui or {}
    SleepFor(gui.pace or 400)
end

local function IsUut(uut) return Context.info.uut == uut end

Sequence("Power", function()
    Requires(Sequence():ToBeFirst())
    Test("Supply", function()
        Pace()
        Expect(3.3, "Supply voltage"):ToBeInRange(3.2, 3.4)
    end)
    Test("Current", function()
        Requires(Test("Supply"):ToPass())
        Pace()
        Expect(0.12, "Idle current"):ToBeInRange(0.1, 0.2)
    end)
    Test("Reset", function()
        Requires(Test("Current"):ToPass())
        Pace()
        Expect(true, "Reset released"):ToBeTrue()
    end)
end)

-- Fails on UUT 2.
Sequence("Measurements", function()
    Requires(Sequence("Power"):ToPass())
    Test("Voltage", function()
        Pace()
        Expect(5.0, "Rail voltage"):ToBeInPercentage(5.0, 2.0)
    end)
    Test("Frequency", function()
        Pace()
        Expect(IsUut(2) and 47.0 or 50.0, "Frequency"):ToBeInRange(49.5, 50.5)
    end)
    Test("Temperature", function()
        Pace()
        Expect(25.0, "Temperature"):ToBeInRange(15.0, 40.0)
    end)
end)

-- Skipped on UUT 2, with its tests: its required sequence failed.
Sequence("Calibration", function()
    Requires(Sequence("Measurements"):ToPass())
    Test("Offset", function()
        Pace()
        Expect(0.01, "Offset"):ToBeInRange(-0.05, 0.05)
    end)
    Test("Gain", function()
        Requires(Test("Offset"):ToPass())
        Pace()
        Expect(1.0, "Gain"):ToBeInPercentage(1.0, 1.0)
    end)
end)

-- Last, so UUT 3's abort only cuts its own run short (no Sync() in this product: an abort stops every UUT's
-- later sections). UUT 2: the handshake fails and the transfer is skipped. UUT 3: aborts at the link check, the
-- report is never reached.
Sequence("Communication", function()
    Requires(Sequence():ToBeLast())
    Requires(Sequence("Power"):ToPass())
    Test("Handshake", function()
        Pace()
        Expect(not IsUut(2), "Handshake"):ToBeTrue()
    end)
    Test("Transfer", function()
        Requires(Test("Handshake"):ToPass())
        Pace()
    end)
    Test("Link", function()
        Requires(Test("Transfer"):ToBeBefore())
        Pace()
        if IsUut(3) then Expect(false, "Link alive", { policy = ErrorPolicy.stopAll }):ToBeTrue() end
    end)
    Test("Report", function()
        Requires(Test("Link"):ToPass())
        Pace()
    end)
end)

-- Disables one of its own tests from Lua. A test-level Disable needs the test registered: tests are registered
-- when their sequence's body runs, so it is done here, after the Test() calls.
Sequence("Optional", function()
    Test("Basic", function() Pace() end)
    Test("Extended", function() Pace() end)
    if Context.info.stage == Stage.execution then Orchestrator.Disable("Optional", "Extended") end
end)
