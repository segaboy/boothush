# BootHush development workspace

Apply these instructions only to BootHush and games being built or tested
with it. They have no effect on unrelated projects in this directory.

- Resolve the requested game's Git root and the BootHush source checkout
  separately. Use the developer's selected checkout, normally `boothush/`
  here. Read each relevant repository's instructions and inspect pending
  changes before editing. Keep existing games where they are. New games go
  in `Projects/<game>/` with independent Git history.
- Follow `boothush/docs/game-development.md`. When asked to extend BootHush
  for a game, reproduce the missing behavior, implement it in the shared
  engine and add a regression test. Keep game logic in the game repository.
  Preserve hardware locks unless intentionally upgrading the machine.
- After engine changes, rebuild from that checkout. Use
  `.\BootHush-Dev.ps1 -SelfTest` on Windows or `sh ./BootHush-Dev.sh --self-test`
  on Linux from its root. Run the relevant engine regressions. Point game
  tools at the same freshly built executable, board library and source SDK.
  Build a new cartridge and test that file headlessly with bounded execution.
  Open interactive windows only on request.
- Keep original media read-only outside Git. Place private outputs, derived
  assets and test evidence in `Builds/` outside both repositories. Use
  synthetic fixtures for public checks. Keep the last passing build.
- Record the game's minimum tested engine commit in `project.lock.json`
  as described in the guide. If required changes are uncommitted, flag the
  local dependency in the build report. Never claim a commit contains them.
- Report changes to each repository separately, with the resulting artifact,
  test evidence and any unverified hosts. Keep commits and remotes separate.
  Authentication alone never authorizes a push. Push, tag or publish only
  when requested, after reviewing the destination and outgoing changes.
