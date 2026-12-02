# Panels

Frasy ships with a set of built-in UI panels, all togglable from the View menu or their hotkeys.

| Panel | Hotkey | Purpose |
|---|---|---|
| [Log Window](log-window.md) | F2 | Real-time application log stream |
| [Device Viewer](device-viewer.md) | F3 | Lists detected serial/USB devices |
| [Result Viewer](result-viewer.md) | F4 | Pass/fail results from the last run |
| [Result Analyzer](result-analyzer.md) | F5 | Statistical analysis across multiple runs |
| [Test Viewer](test-viewer.md) | F6 | Inspect and enable/disable sequences and tests |
| [CANopen Viewer](canopen-viewer.md) | F7 | Browse the CANopen object dictionary live |
| [Lua Profiler](lua-profiler.md) | F8 | Per-function timing for Lua sequences |

## Admin Mode

Setup features are kept from operators behind an admin mode, unlocked with a password from the **Admin** menu. It is
a hurdle, not security. The menu reads **Admin (unlocked)** while it's on, which lasts until **Lock admin mode** or
the application closes.

- The default password is `frasy`. Change it from **Admin → Change password...** while unlocked; its hash is saved in
  [`config.json`](../developer-guide/configuration.md#admin_password_hash).
- Products can put their own features behind it (see
  [Customizing the UI](../developer-guide/customizing-the-ui.md#admin-mode)). In the demo, F10 (skip hash
  verification) asks for the password while locked, and turns off when admin mode is locked.
