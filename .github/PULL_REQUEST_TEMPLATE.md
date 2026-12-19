## Summary

<!-- Describe what this pull request changes and why. -->

## Type of change

- [ ] Bug fix
- [ ] New feature
- [ ] Refactor / cleanup
- [ ] Documentation / packaging

## Verification

- [ ] `ninja -C _build` builds cleanly with zero compiler warnings (`warning_level=2`)
- [ ] `meson test -C _build --print-errorlogs` passes
- [ ] Verified no stream keys are persisted, printed, or exposed in error messages
- [ ] Desktop/AppStream metadata validated if `data/` changed
