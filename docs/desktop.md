# BootHush Desktop preview

Extract the entire portable archive into a writable location outside Git.
Open the extracted `BootHush` folder. There is no installer. Desktop
creates no registry entries, saved settings or shortcuts.

- **Windows x64** — Run `BootHush.exe`. The ZIP includes Python and Tk.
- **Linux x86-64** — Run `./BootHush` with Python 3.10+ and Tk available.
  ALSA is optional for sound.

Git is required for cloning, signing in and version control. GitHub project
discovery and release downloads use system curl. Local cartridges and
prepared ports work offline.

## Work from a source checkout

On Windows, double-click `BootHush-Dev.cmd` or run `.\BootHush-Dev.ps1`
from the clone. On Linux run `sh ./BootHush-Dev.sh`. A launch updates the
native CLI and board library, generates the original examples in a temporary
directory, and opens the same GUI with **Developer mode** in the header.
**Engine source** opens this checkout. Relaunch to load rebuilt native code
or changes to the GUI. Windows runs a temporary copy of the native binaries
so the compiler can replace the originals while the window is open.

Use Python 3.10+ with Tk, CMake, Ninja and MinGW Clang on Windows.
Linux needs Python 3.10+, Tk and the toolchain for `Makefile.linux`.
Set `BOOTHUSH_PYTHON` to select an interpreter. On Windows an existing
compatible CMake cache can supply the compiler, CMake and Python paths.

| Purpose | PowerShell | Linux shell |
| --- | --- | --- |
| Build and open Desktop | `.\BootHush-Dev.ps1` | `sh ./BootHush-Dev.sh` |
| Build and run a bounded demo | `.\BootHush-Dev.ps1 -SelfTest` | `sh ./BootHush-Dev.sh --self-test` |
| Build and print local paths as JSON | `.\BootHush-Dev.ps1 -BuildOnly` | `sh ./BootHush-Dev.sh --build-only` |
| Choose the workspace | `-Workspace D:\Games` | `--workspace ~/Games` |

The default workspace is the checkout's parent. New project folders and
clones live under `Projects/` and outputs under `Builds/`. Choose **Open
folder** for existing sibling games. **Copy AI instructions** includes
the stable build paths and the source checkout. Give the assistant access to
both repositories and the output folder. The source tree provides a template
at `docs/workspace-AGENTS.md` for a shared parent directory.

Developer mode checks `minimum_boothush_revision` in `project.lock.json`
against the engine's local commit history when opening a project. A missing
pin or incomplete history needs review. The check cannot certify uncommitted
changes. Keep the game and engine histories independent.

## Find my GitHub projects

Sign in on the **Git** tab, then choose **My GitHub projects** on the
**Projects** tab. Desktop lists games in public and private repositories
owned by the signed-in account. It checks each default branch for the
[v1 marker](project-layout.md#discovery-marker). You can keep using
`owner/repository` for an organization, a collaborator's game or a
repository without a marker. If access is limited, check the account
and repository permissions before refreshing.

Select a game to see its version, media requirement and destination.
**Clone & open** uses a new `Projects/<repository>` folder.
**Open local** reuses the checkout there. Developer Mode also recognizes
an existing checkout directly under the workspace. Desktop checks the
Git origin, identity, lock and required files before opening the selected
game. If a folder conflicts, inspect it with **Open folder**. Desktop
leaves it intact. **Refresh** checks GitHub again and leaves local
branches alone.

Discovery reads the saved GitHub credential through Git for the duration
of the request and sends it to `api.github.com` over HTTPS. Desktop keeps
no copy on disk. The lookup reads account and repository metadata and
root `game.json` files. It never uploads local files, runs the game's
build script or requests original media. A source checkout can use its
own build process. Follow its README to build. **Build cartridge**
requires a prepared `port.json` or `.bhp`.

## Commit and push a game

1. In **Git**, choose **Sign in to GitHub** to use Git Credential Manager's
   browser flow. Install Git and Git Credential Manager on the host for
   this action. The manager handles credentials outside the portable folder.
   A configured Git helper or an existing GitHub SSH origin can also work
   without using this button. Set up any SSH keys and host trust in Git first.
2. In **Projects**, [find your games](#find-my-github-projects), open a
   trusted folder or clone `owner/repository`. Choose **Git & push**. For a new
   independent game folder, choose **Initialize Git** to start `main`.
   **Link GitHub repo** adds an existing repository as `origin`. For a new
   project create an empty repository on GitHub first.
3. Select individual changes and choose **Commit selected**. This writes
   a local commit using your Git author identity and the selected paths.
   Resolve conflicts, partially staged changes and author configuration
   with Git. Choose **Refresh** after edits outside Desktop.
4. **Review push** checks the current branch against origin and lists the
   destination, commit IDs, recent subjects and files touched by the
   outgoing history. Inspect the changes and confirm **Push** only when
   ready. Cancel sends no commits. If origin moved, reconcile in Git and
   repeat the review. No force push, extra branches or tags are requested.

Desktop supports a single GitHub HTTPS or SSH push destination, or a local
bare repository. It checks names for common private files including `.bhc`,
ROM dumps and keys, even when later removed. Names alone cannot identify
every private asset. Review the files yourself. Git hooks and local
configuration apply, so open only trusted projects. The app never stages
all files or pushes on sign-in, a game build or a local commit.

## Take the folder with you

| Inside `BootHush/` | What it contains |
| --- | --- |
| `Projects/<game>/` | One independent Git repository per game. |
| `Builds/` | Generated files and verified personal cartridges. Keep this outside every repository. |
| `App/` | Shared engine in `bin/`, SDK in `sdk/`, guides, examples, the `BootHush.portable` marker and Windows Python. |

**To move**, close all games, build tools and Desktop. Move the whole
`BootHush/` folder. Keep your original media wherever you choose
outside Git and the project. Desktop leaves it there.

## Update BootHush

Choose **Update** in the top bar. Portable Desktop uses system curl to
download the matching package from the official GitHub repository.
It requires neither Git nor an account. The release workflow publishes
a desktop prerelease only after Windows and Linux pass and their sample
cartridges and ports match. Desktop checks the package size and SHA-256
against GitHub, validates its contents and revision, and runs a headless
game test before switching. Leave enough free space for a second copy.

Desktop restarts automatically. Only `App/` and the launcher are replaced.
Keep personal files out of `App/`. If the replacement or its launch test
fails, the helper attempts to restore the earlier version. Close other
running copies before trying again. An interrupted update may leave a
`.bh-update-*` folder containing the previous application.

In **Developer Mode**, Update fetches the official BootHush `main` and
fast-forwards the clean checkout. It stops for local edits, diverged
commits and other branches. Relaunch BootHush-Dev to rebuild. Neither
mode pulls changes into a game repository.

**For older copies without Update**, close everything and extract a
fresh [portable prerelease](https://github.com/segaboy/boothush/releases) alongside the
old one. Move your complete `Projects/` and `Builds/` folders into the
new copy, including hidden Git files. Keep the new launcher and `App/`
together. Check the toolchain pins in each game before rebuilding.

## Try a game

Under **Test game**, choose **Starship demo**. **Quick test** runs 650 ms
of guest time without a window and reports frames, input reads and audio
samples. **Play** opens the keyboard player. Use WASD to move, Space for
action, P to pause and Esc to close. This preview uses temporary play
state. This player does not yet support gamepads or persistent saves.
For a headless check, run `.\BootHush.exe --self-test` in PowerShell
or `./BootHush --self-test` on Linux from the extracted folder.

## Build a personal cartridge

1. Choose **Build cartridge**, **Try sample**, then **Choose file**.
   Select `Starfield.bin` under `App/examples/port-demo/`.
2. Choose **Build & verify**. Find the verified `.bhc` in `Builds/` and
   try it in **Test game**.

For another game, select a trusted [prepared port](ports.md). Open a
`.bhp`, choose a project with a prepared `port.json` or one root `.bhp`,
or use **GitHub release** for a project with one `.bhp` on its latest
release. Source alone needs developer preparation. Select your matching
original file in place. The assembler checks its size and SHA-256 and
copies declared ranges into guest images. **Keep the cartridge private.**
It contains those imported bytes.

## Develop a game

Under **Projects**, create an empty folder, clone a GitHub project
or open an existing checkout. Choose **Copy AI instructions**. Give the
assistant write access to the game folder and `Builds/`, plus read and
execute access to `App/`. Developers supply their guest compilers.

Follow the [game development guide](game-development.md). Copy
[`App/examples/project_paths.py`](../examples/project_paths.py) into
`Projects/<game>/tools/` for relative SDK discovery. CI can override
`BOOTHUSH_EXE`, `BOOTHUSH_SDK` and `BOOTHUSH_BUILDS` with absolute paths.

## Package the preview from source

Use a staged SDK for the target platform and fresh output paths. Windows
also needs the verified sample, 64-bit CPython 3.12 with Tcl/Tk and the
.NET Framework compiler.

```powershell
python -I -B scripts/build_desktop_windows.py --sdk out/package --sample out/ship.bhc --portable --output out/BootHush-Portable-Windows-x64.zip
```

```sh
python3 -I -B scripts/build_desktop_linux.py --sdk out/package --output out/BootHush-Portable-Linux-x86_64.tar.gz
```
