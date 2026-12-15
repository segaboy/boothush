# BootHush development

BootHush is a headless emulator and development platform for both fixed machines and developer-defined mainboards. Read `docs/project-direction.md` and `docs/machines.md` before making architectural decisions. Keep Windows and Linux headless builds on the same source line. Preserve the Mac, PC/AT, NES and x64 work and the separate opt-in player path.

Support combinations of donor components through versioned inventories and validated wiring. Keep existing board locks reproducible. Add a new reference version for new hardware. Maintain the CLI, Python generator and embeddable C interface together, using one runtime for headless and interactive hosts. Treat model availability, connectivity, observed guest activity and physical accuracy as different claims. Require evidence for each claimed capability.

Keep automated runs headless and bounded, avoid taking the user's desktop or input devices, preserve input media by default, and distinguish scheduled input, window-message injection, host input, replay, and guest-observed behavior. Report capabilities and determinism limits for each backend honestly. The owner's 2026-11-16 direction requires an opt-in human testing path where needed or requested. Maintain the Mac/286 live window and evidence launcher alongside headless automation; never infer human verification from synthetic messages or automatically opening a window. See `docs/human-testing.md`.

ClasSICK development uses this repository's local checkout to discover BootHush capabilities. When changing a command, supported machine behavior, diagnostic format, test procedure, or known limitation, update the relevant README and integration documentation in the same commit. Keep examples runnable and distinguish tested behavior from planned work.

Use `docs/classick-integration.md` as the entry point for the headless ClasSICK integration. Link to detailed device documentation rather than duplicating complete specifications. Keep generated ROMs, disk images, traces, and other test outputs out of Git. Use original or properly licensed test material.
