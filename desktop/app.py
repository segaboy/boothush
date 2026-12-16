"""BootHush Desktop. Launching the workbench never starts a guest or captures input."""
import argparse
import json
import os
from pathlib import Path
from queue import Queue, Empty
import subprocess
import sys
import tempfile
from threading import Thread

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(ROOT / "sdk"), str(ROOT)]
from boothush import BootHush
from desktop.git_panel import GitPanel
from desktop import github_projects
from desktop.workspace import Workspace, configured_root, portable_workspace, probe, fetch_port, handoff, HIDDEN


def developer_mode():
    configured = os.environ.get("BOOTHUSH_DEV_ROOT")
    return bool(configured and Path(configured).resolve() == ROOT
                and (ROOT / "scripts/dev_launcher.py").is_file()
                and not (ROOT / "BootHush.portable").exists())


def examples():
    if developer_mode() and os.environ.get("BOOTHUSH_DEV_EXAMPLES"):
        return Path(os.environ["BOOTHUSH_DEV_EXAMPLES"])
    return ROOT / "examples"


def backend():
    name = "boothush.exe" if os.name == "nt" else "boothush"
    binary = ROOT / "bin" / name
    if developer_mode():
        binary = Path(os.environ["BOOTHUSH_EXE"])
        if os.name == "nt" and os.environ.get("BOOTHUSH_DEV_RUNTIME"):
            runtime = Path(os.environ["BOOTHUSH_DEV_RUNTIME"])
            binary = runtime / name
            os.environ.setdefault("BOOTHUSH_DEV_LIBRARY", os.environ["BOOTHUSH_BOARD_LIBRARY"])
            os.environ["BOOTHUSH_BOARD_LIBRARY"] = str(runtime / "boothush_board.dll")
    elif binary.is_file():
        # An installed desktop always uses its companion library, even when
        # launched from a developer shell with a different SDK configured.
        library = (ROOT / "bin" / "boothush_board.dll" if os.name == "nt"
                   else ROOT / "lib" / "libboothush_board.so")
        os.environ["BOOTHUSH_BOARD_LIBRARY"] = str(library.resolve(strict=True))
    elif os.environ.get("BOOTHUSH_EXE"):
        binary = Path(os.environ["BOOTHUSH_EXE"])
    else:
        raise ValueError("Set BOOTHUSH_EXE to a built BootHush executable before launching from source.")
    return BootHush(binary)


def sample():
    path = examples() / "Starship.bhc"
    return path if path.is_file() else ROOT / "out" / "bhc-win64" / "Starship.bhc"


def project_source(folder):
    if (folder / "port.json").is_file():
        return folder
    packages = list(folder.glob("*.bhp"))
    if len(packages) == 1:
        return packages[0]
    raise ValueError("This project has no prepared port.json or single .bhp. See its README for source build steps.")


def test_game(bh, path):
    from desktop.player import smoke
    # Exercise the actual frozen playback path, including a board with no display.
    result = smoke(bh, path)
    return (f"{result['published_frames']} frames   /   {result['controls_reads']} input reads"
            f"   /   {result['audio_samples']} audio samples   /   650 ms guest time")


def run_player(path):
    cmd = [sys.executable, "-I", "-B", str(HERE / "app.py"), "--player", str(path)]
    # Let the player own its own event loop. No shell or package-supplied arguments.
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, creationflags=HIDDEN)
    if result.returncode:
        message = result.stderr.decode("utf-8", "replace").strip()
        raise RuntimeError(message[-500:] or "The player could not open this game.")
    return "Playtest closed. No progress was saved."


def reveal(folder):
    if os.name == "nt":
        os.startfile(str(folder))
    else:
        subprocess.Popen(["xdg-open", str(folder)], close_fds=True)


# Keep Tk out of headless testing and port assembly.
BG, PANEL, LINE = "#0e171e", "#17252f", "#344751"
TEXT, DIM, MINT, INK = "#eff6f5", "#a8bbc4", "#74e2be", "#09231e"
FONT = "Segoe UI" if os.name == "nt" else "DejaVu Sans"


class Workbench:
    def __init__(self, root, bh, workspace):
        import tkinter as tk
        from tkinter import filedialog, messagebox, simpledialog
        self.tk, self.pick, self.alert, self.ask = tk, filedialog, messagebox, simpledialog
        self.root, self.bh, self.ws = root, bh, workspace
        self.tasks = Queue()
        self.updater = None
        self.busy = False
        self.download = None
        self.repo = self.source = self.media = self.cart = None
        self.git = GitPanel(self)
        self.dev = developer_mode()
        self.state = tk.StringVar()
        self.url = tk.StringVar()
        root.title("BootHush  /  Source checkout" if self.dev else "BootHush Desktop")
        root.configure(bg=BG)
        root.columnconfigure(0, weight=1)
        root.rowconfigure(2, weight=1)
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.head = tk.Frame(root, bg=BG)
        self.head.grid(row=0, column=0, sticky="ew", padx=28, pady=(22, 17))
        badge = tk.Canvas(self.head, width=40, height=40, bg=BG, highlightthickness=0)
        badge.pack(side="left", padx=(0, 10))
        badge.create_rectangle(5, 5, 35, 35, fill=MINT, width=0)
        for k in (10, 17, 24, 31):
            for a, b, c, d in [(0,k,5,k), (35,k,40,k), (k,0,k,5), (k,35,k,40)]:
                badge.create_line(a,b,c,d, fill=MINT, width=2)
        badge.create_text(20, 20, text="B", fill=INK, font=(FONT, 15, "bold"))
        self.label(self.head, "BootHush", 19, TEXT, True).pack(side="left")
        self.label(self.head, "DEVELOPER MODE" if self.dev else "DESKTOP", 9,
                   MINT if self.dev else DIM, True).pack(side="left", padx=14, pady=(6, 0))
        self.button(self.head, "Workspace", lambda: reveal(self.ws.root)).pack(side="right")
        self.button(self.head, "Update", self.update_boothush, True).pack(side="right", padx=(8, 8))

        if self.dev:
            self.button(self.head, "Engine source", lambda: reveal(ROOT)).pack(side="right", padx=8)
        nav = tk.Frame(root, bg=BG)
        nav.grid(row=1, column=0, padx=28, sticky="ew")
        self.tabs = []
        for i, name in enumerate(("Projects", "Build cartridge", "Test game", "Git")):
            nav.columnconfigure(i, weight=1, uniform="tabs")
            tab = self.button(nav, name, lambda n=i: self.show(n))
            tab.grid(row=0, column=i, sticky="ew", padx=(0 if i == 0 else 4, 0))
            self.tabs.append(tab)
        self.page = tk.Frame(root, bg=PANEL, padx=24, pady=22)
        self.page.grid(row=2, column=0, sticky="nsew", padx=28, pady=(10, 14))
        self.status = self.label(root, "", 10, DIM)
        self.status.configure(textvariable=self.state, wraplength=700, anchor="w")
        self.status.grid(row=3, column=0, sticky="ew", padx=28, pady=(0, 18))
        self.show(0)
        self.note(f"Workspace    {workspace.root}")
        if os.environ.get("BOOTHUSH_UPDATE_RESULT") and (ROOT / "BootHush.portable").is_file():
            from desktop.update_apply import finish
            self.submit("Finishing the BootHush update.", lambda: finish(workspace.root), self.note)
        root.update_idletasks()
        scale = root.winfo_fpixels("1i") / 96
        root.minsize(round(740 * scale), round(555 * scale))
        root.geometry(f"{round(805 * scale)}x{round(590 * scale)}")
        root.bind("<Configure>", self.resize, add=True)
        root.after(80, self.poll)

    def resize(self, event):
        if event.widget is self.root:
            self.status.configure(wraplength=max(300, event.width - 65))

    def label(self, parent, text, size=10, color=DIM, bold=False):
        return self.tk.Label(parent, text=text, bg=parent["bg"], fg=color, anchor="w",
                             justify="left", font=(FONT, size, "bold" if bold else "normal"))

    def button(self, parent, text, callback, accent=False):
        def invoke():
            if not self.busy:
                try:
                    callback()
                except Exception as exc:
                    self.note(str(exc), True)
        return self.tk.Button(parent, text=text, command=invoke, font=(FONT, 10, "bold"),
                              bg=MINT if accent else LINE, fg=INK if accent else TEXT,
                              activebackground="#a2f3d7", activeforeground=INK, padx=16, pady=8,
                              borderwidth=0, highlightthickness=1, highlightbackground=parent["bg"],
                              highlightcolor=MINT, relief="flat", cursor="hand2")

    def note(self, text, error=False):
        self.state.set(str(text)[:420])
        self.status.configure(fg="#ffb790" if error else DIM)

    def row(self, pady=5):
        line = self.tk.Frame(self.page, bg=PANEL)
        line.pack(fill="x", pady=pady)
        return line

    def field(self, text, callback, button):
        line = self.row()
        self.button(line, button, callback).pack(side="right", padx=(12, 0))
        self.label(line, text, 10, TEXT).pack(side="left", fill="x", expand=True)

    def intro(self, title, subtitle):
        self.label(self.page, title, 17, TEXT, True).pack(anchor="w")
        self.label(self.page, subtitle).pack(anchor="w", pady=(4, 14))

    def prepare_page(self, page):
        self.current = page
        for i, tab in enumerate(self.tabs):
            tab.configure(bg=MINT if i == page else BG, fg=INK if i == page else DIM)
        for item in self.page.winfo_children():
            item.destroy()

    def show(self, page):
        self.prepare_page(page)
        (self.projects_page, self.build_page, self.test_page, self.git.show)[page]()

    def projects_page(self):
        top = self.row(0)
        self.button(top, "My GitHub projects", self.find_projects, True).pack(side="right")
        self.label(top, "Open a game project", 17, TEXT, True).pack(side="left")
        self.label(self.page, "Sign in on the Git tab to find your games, or clone by address below.").pack(
            anchor="w", pady=(4, 14))
        self.label(self.page, "GITHUB URL  /  OWNER/REPOSITORY", 9, MINT, True).pack(anchor="w")
        line = self.row()
        self.button(line, "Clone project", self.clone).pack(side="right", padx=(10, 0))
        entry = self.tk.Entry(line, textvariable=self.url, font=(FONT, 11), bg=BG, fg=TEXT,
                              insertbackground=MINT, relief="flat", width=36, highlightthickness=1,
                              highlightbackground=LINE, highlightcolor=MINT)
        entry.pack(side="left", fill="both", expand=True)
        entry.bind("<Return>", lambda _: self.clone() if not self.busy else None)
        folders = self.row()
        self.button(folders, "Open folder", self.open_project).pack(side="right")
        self.button(folders, "New project", self.new_project).pack(side="right", padx=8)
        self.label(folders, self.repo.name if self.repo else "No project selected",
                   10, TEXT).pack(side="left", fill="x", expand=True)
        actions = self.row(12)
        if self.repo:
            self.button(actions, "Copy AI instructions", self.copy_prompt).pack(side="left")
            self.button(actions, "Show files", lambda: reveal(self.repo)).pack(side="left", padx=8)
            self.button(actions, "Git & push", lambda: self.show(3), True).pack(side="right")
            self.button(actions, "Build cartridge", self.from_project).pack(side="right", padx=8)
        else:
            self.button(actions, "Show projects", lambda: reveal(self.ws.projects)).pack(side="left")
            self.button(actions, "Try the demo", self.demo).pack(side="right")

    def find_projects(self):
        def find():
            return github_projects.discover(self.git.managed,
                                            lambda msg: self.tasks.put((None, msg, None)))

        self.submit("Checking your GitHub repositories for BootHush projects.", find, self.project_list)

    def project_list(self, catalog):
        self.prepare_page(0)
        top = self.row(0)
        self.button(top, "Refresh", self.find_projects).pack(side="right")
        self.label(top, f"GitHub  /  {catalog.owner}", 15, TEXT, True).pack(side="left")
        count = len(catalog.games)
        details = f"{count} BootHush project{'s' if count != 1 else ''} in {catalog.scanned} repositories"
        if catalog.skipped:
            details += f"   /   {catalog.skipped} could not be checked"
        self.label(self.page, details, 10, MINT).pack(anchor="w", pady=(5, 8))
        actions = self.tk.Frame(self.page, bg=PANEL)
        actions.pack(side="bottom", fill="x", pady=(8, 0))
        self.button(actions, "Back", lambda: self.show(0)).pack(side="left")
        if not catalog.games:
            self.label(self.page, "To appear here, a game needs a BootHush game.json on its default branch.").pack(
                anchor="w", pady=12)
            self.note("Create or open a project, then use Copy AI instructions for the repository layout.")
            return
        info = self.label(self.page, "", 10, TEXT)
        info.pack(side="bottom", anchor="w", fill="x", pady=(8, 0))
        box = self.tk.Frame(self.page, bg=PANEL)
        box.pack(fill="both", expand=True)
        scroll = self.tk.Scrollbar(box)
        scroll.pack(side="right", fill="y")
        games = self.tk.Listbox(box, height=5, exportselection=False, bg=BG, fg=TEXT, activestyle="none",
                                selectbackground=MINT, selectforeground=INK, borderwidth=0,
                                highlightthickness=1, highlightbackground=LINE, font=(FONT, 11),
                                yscrollcommand=scroll.set)
        scroll.configure(command=games.yview)
        games.pack(fill="both", expand=True)
        for game in catalog.games:
            visibility = "Private" if game.private else "Public"
            archived = "   /   Archived" if game.archived else ""
            games.insert("end", f"  {game.marker['title']}    /    {game.repository}    /    {visibility}{archived}")

        selected = None

        def select(_=None):
            nonlocal selected
            if not games.curselection():
                selected = None
                return
            game = catalog.games[games.curselection()[0]]
            folder = github_projects.local_folder(self.ws, game, self.dev)
            media = "Original media required" if game.marker["requires_original_media"] else "Original game"
            info.configure(text=f"{game.marker['game_id']}   /   v{game.marker['version']}   /   {media}")
            choose.configure(text="Open local" if folder else "Clone & open")
            self.note(folder or self.ws.projects / game.repository.split("/")[1])
            selected = game, folder

        def open_game():
            if not selected:
                return
            game, folder = selected
            self.submit("Checking the local project." if folder else "Cloning and checking the project.",
                        lambda: github_projects.acquire(self.ws, game, self.dev, self.git.managed, folder),
                        self.select_project)

        choose = self.button(actions, "Clone & open", open_game, True)
        choose.pack(side="right")
        games.bind("<<ListboxSelect>>", select)
        games.bind("<Double-Button-1>", lambda _: choose.invoke())
        games.bind("<Return>", lambda _: choose.invoke())
        games.selection_set(0)
        games.focus_set()
        select()

    def build_page(self):
        self.intro("Build a private cartridge", "Use a trusted port and original media stored outside Git. Files stay local.")
        source = self.source.name if self.source else "Choose a port"
        self.label(self.page, self.port_label if self.source else source, 11, TEXT, True).pack(anchor="w")
        choices = self.row()
        for label, callback in [("GitHub release", self.download_port), ("Project folder", self.pick_project_port),
                                ("Open .bhp", self.pick_port)]:
            self.button(choices, label, callback).pack(side="left", padx=(0, 8))
        demo = examples() / "port-demo"
        if (demo / "Starship.bhp").is_file() and not self.source:
            self.button(choices, "Try sample", lambda: self.select_port(demo / "Starship.bhp")).pack(side="left")
        if self.source:
            self.label(self.page, self.revisions, 10, MINT).pack(anchor="w", pady=(6, 0))
        self.field(self.media.name if self.media else "Original media", self.pick_media, "Choose file")
        actions = self.row(9)
        self.button(actions, "Show builds", lambda: reveal(self.ws.builds)).pack(side="left")
        self.button(actions, "Build & verify", self.build, True).pack(side="right")

    def test_page(self):
        self.intro("Test a game", "Run a short headless check or open the keyboard player. Playtests use temporary state.")
        self.field(self.cart.name if self.cart else "Select a trusted .bhc", self.pick_game, "Open cartridge")
        if self.cart:
            self.label(self.page, self.game_label, 12, MINT, True).pack(anchor="w", pady=8)
        actions = self.row(12)
        self.button(actions, "Starship demo", self.demo).pack(side="left")
        self.button(actions, "Play", self.play_game, True).pack(side="right")
        self.button(actions, "Quick test", self.check_game).pack(side="right", padx=8)
        self.label(self.page, "WASD   Move       Space   Action       P   Pause       Esc   Close", 10).pack(anchor="w")

    def update_boothush(self):
        if self.dev or (ROOT / "scripts/dev_launcher.py").is_file():
            from desktop.source_update import update_checkout
            self.submit("Checking the BootHush main branch.", lambda: update_checkout(ROOT), self.note)
            return
        from desktop import update

        def check():
            work = update.prepare(ROOT, lambda message: self.tasks.put((None, message, None)))
            return update.handoff(work) if work else None

        def ready(helper):
            if helper is None:
                self.note("BootHush is up to date.")
                return
            self.updater = helper
            self.note("Update verified. Restarting BootHush.")
            self.close()

        self.submit("Checking GitHub for a tested BootHush update.", check, ready)

    def submit(self, message, task, finish):
        if self.busy:
            return
        self.busy = True
        self.note(message)
        self.root.configure(cursor="watch")

        def worker():
            try:
                self.tasks.put((finish, task(), None))
            except Exception as exc:
                self.tasks.put((None, None, exc))
        Thread(target=worker, daemon=False).start()

    def poll(self):
        try:
            finish, result, error = self.tasks.get_nowait()
        except Empty:
            pass
        else:
            if finish is None and error is None:
                self.note(result)
                self.root.after(80, self.poll)
                return
            self.busy = False
            self.root.configure(cursor="")
            try:
                if error is not None:
                    raise error
                finish(result)
            except Exception as exc:
                self.note(str(exc), True)
        if self.updater is None:
            self.root.after(80, self.poll)

    def close(self):
        if self.busy:
            self.note("Finish the current task or close the playtest window first.")
            return
        if self.download:
            self.download.cleanup()
        self.root.destroy()

    def open_project(self):
        path = self.pick.askdirectory(title="Open trusted project", initialdir=self.ws.projects, mustexist=True)
        if path:
            self.select_project(Path(path).resolve())

    def new_project(self):
        name = self.ask.askstring("New project", "New folder name under Projects", parent=self.root)
        if name:
            self.select_project(self.ws.create_project(name))
            self.note("Empty project created. Copy AI instructions to start a new game repository.")

    def select_project(self, folder):
        probe(folder)
        self.repo = folder
        self.show(0)
        if self.dev:
            from desktop.project_git import engine_status
            self.submit("Checking the game's minimum engine revision.",
                        lambda: engine_status(ROOT, folder), lambda status: self.note(f"{folder}   /   {status}"))
        else:
            self.note(f"Write check passed for BootHush. Your AI needs separate access to {folder}")

    def clone(self):
        url = self.url.get()
        self.submit("Cloning into Projects…", lambda: self.ws.clone(url, self.git.managed), self.select_project)

    def copy_prompt(self):
        self.root.clipboard_clear()
        exe = Path(os.environ["BOOTHUSH_EXE"]) if self.dev else self.bh.executable
        self.root.clipboard_append(handoff(self.ws, self.repo, ROOT, exe, development=self.dev))
        self.note("Instructions copied. Give your AI access to the game, engine source and Builds."
                  if self.dev else "Instructions copied. Give your AI access to the project and Builds folders.")

    def from_project(self):
        self.select_port(project_source(self.repo))

    def pick_project_port(self):
        folder = self.pick.askdirectory(title="Folder with port.json", initialdir=self.ws.projects, mustexist=True)
        if folder:
            self.select_port(project_source(Path(folder).resolve()))

    def pick_port(self):
        path = self.pick.askopenfilename(title="Open trusted port",
                                         filetypes=[("BootHush port", "*.bhp"), ("Port recipe", "port.json")])
        if path:
            self.select_port(Path(path))

    def download_port(self):
        url = self.ask.askstring("Open a public port release", "GitHub URL or owner/repository",
                                 initialvalue=self.url.get(), parent=self.root)
        if url:
            self.select_port(None, url=url)

    def select_port(self, path, url=None):
        from port import inspect_port
        self.source = self.media = None
        if self.download:
            self.download.cleanup()
            self.download = None
        self.show(1)

        def check():
            if url:
                self.ws.check_outputs()
                temp = tempfile.TemporaryDirectory(dir=self.ws.builds, prefix=".release-")
                try:
                    file = fetch_port(url, temp.name)
                    return file, inspect_port(file), temp
                except Exception:
                    temp.cleanup()
                    raise
            return path, inspect_port(path), None

        def ready(result):
            self.source, desc, self.download = result
            self.port_label = f"{desc['title']}   /   v{desc['version']}"
            self.revisions = "Required media   ·   " + "  or  ".join(m["label"] for m in desc["media"])
            self.show(1)
            self.note("Select your own matching file. BootHush reads it in place and checks its digest.")
        self.submit("Checking port…", check, ready)

    def pick_media(self):
        if not self.source:
            self.note("Choose a port first.", True)
            return
        demo = examples() / "port-demo"
        initial = {"initialdir": str(demo)} if self.source == demo / "Starship.bhp" else {}
        path = self.pick.askopenfilename(title="Select original media outside Git", **initial)
        if path:
            self.media = Path(path)
            self.show(1)
            self.note("The original stays where it is. The private cartridge goes in Builds.")

    def build(self):
        if not (self.source and self.media):
            self.note("Choose a port and its original media before building.", True)
            return

        def finished(result):
            self.media = None
            self.select_game(result)
            self.note(f"Private cartridge verified in Builds. Keep this file out of Git.   {self.cart.name}")
        self.submit("Verifying media and assembling a private copy…",
                    lambda: self.ws.assemble(self.bh, self.source, self.media), finished)

    def pick_game(self):
        path = self.pick.askopenfilename(title="Open a trusted cartridge", initialdir=self.ws.builds,
                                         filetypes=[("BootHush cartridges", "*.bhc")])
        if path:
            self.load_game(Path(path))

    def demo(self):
        if not sample().is_file():
            raise FileNotFoundError("Generate Starship with examples/starboard.py or use the bundled sample.")
        self.load_game(sample())

    def load_game(self, path):
        self.cart = None
        self.show(2)
        self.submit("Verifying cartridge through guest reset…",
                    lambda: (path, self.bh.verify_cartridge(path)), self.select_game)

    def select_game(self, result):
        self.cart, info = result
        meta = info["manifest"]
        console = meta.get("console", {}).get("name", "Custom board")
        private = "   /   Private" if meta.get("private_media") else ""
        self.game_label = f"{meta['title']}   /   {console}   /   v{meta['version']}{private}"
        self.show(2)
        self.note("Verified through guest reset. Quick test runs 650 ms without opening a window.")

    def check_game(self):
        if self.cart:
            self.submit("Running bounded test…", lambda: test_game(self.bh, self.cart), self.note)
        else:
            self.pick_game()

    def play_game(self):
        if self.cart:
            self.submit("Playtest running. Press Esc in the player to close it.",
                        lambda: run_player(self.cart), self.note)
        else:
            self.pick_game()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, help="use an existing or new workspace this session")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--player", type=Path, help="explicit interactive keyboard playtest")
    mode.add_argument("--self-test", action="store_true", help="run the bundled example without opening a window")
    args = parser.parse_args()
    try:
        bh = backend()
        ws = portable_workspace(ROOT) if not args.player else None
        if ws is not None and args.workspace:
            raise ValueError("Portable BootHush uses Projects and Builds next to the launcher.")
        if developer_mode() and args.workspace:
            ws = Workspace.prepare(args.workspace, install=ROOT)
        if args.self_test:
            from desktop.player import smoke
            info = bh.verify_cartridge(sample())
            frame = smoke(bh, sample(), buttons=8)
            if (frame["published_frames"], frame["controls_reads"]) != (7, 14):
                raise RuntimeError("The Starship check did not match its expected guest output.")
            if sys.stdout is not None:
                print(json.dumps(dict(status="ok", sha256=info["sha256"], **frame)))
            return 0
        if args.player:
            from desktop.player import play
            play(bh, args.player)
            return 0
        import tkinter as tk
        from tkinter import filedialog, messagebox
        root = tk.Tk()
        root.withdraw()
        if ws is None:
            try:
                selected = args.workspace or configured_root()
            except (ValueError, OSError):
                selected = None
        while ws is None:
            if not selected:
                selected = filedialog.askdirectory(parent=root, title="Choose a BootHush workspace")
                if not selected:
                    root.destroy()
                    return 0
            try:
                ws = Workspace.prepare(selected, save=args.workspace is None, install=ROOT,
                                       exe=bh.executable)
                break
            except (ValueError, OSError) as exc:
                messagebox.showerror("Choose another workspace", str(exc), parent=root)
                selected = None
        workbench = Workbench(root, bh, ws)
        root.deiconify()
        root.mainloop()
        if workbench.updater is not None:
            workbench.updater.stdin.write(b"install")
            workbench.updater.stdin.close()
    except Exception as error:
        if sys.stderr is not None:
            print(str(error), file=sys.stderr)
        elif not args.self_test:
            from tkinter import messagebox
            messagebox.showerror("BootHush", str(error))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
