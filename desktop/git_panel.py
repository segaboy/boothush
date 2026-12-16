"""Git controls for the selected game. All network operations require a user action."""
from . import project_git as git


class GitPanel:
    def __init__(self, desktop):
        self.ui = desktop
        self.managed = False
        self.result = ""

    def show(self):
        ui = self.ui
        self.state = None
        self.repo = ui.repo
        row = ui.row(0)
        self.auth = ui.button(row, "Sign in again" if self.managed else "Sign in to GitHub", self.sign_in)
        self.auth.pack(side="right")
        ui.label(row, self.repo.name if self.repo else "Project Git", 15, "#eff6f5", True).pack(side="left")
        if not self.repo:
            ui.intro("Choose a game to get started",
                     "Open or clone a project in Projects. You can sign in before cloning a private game.")
            actions = ui.row()
            ui.button(actions, "My GitHub projects", ui.find_projects, True).pack(side="left")
            ui.button(actions, "Go to projects", lambda: ui.show(0)).pack(side="left", padx=8)
            ui.note("Browser sign-in uses Git Credential Manager. Existing Git credentials also work.")
            return
        if not (self.repo / ".git").exists():
            ui.label(ui.row(), "This folder has no Git history yet.").pack(side="left")
            ui.button(ui.row(), "Initialize Git", self.initialize, True).pack(side="left")
            ui.note("Initialize a local main branch for this game. You can link a GitHub repo later.")
            return
        line = ui.row()
        ui.button(line, "Refresh", self.show_again).pack(side="right")
        self.summary = ui.label(line, "Reading branch and origin...", 10, "#74e2be", True)
        self.summary.pack(side="left", fill="x", expand=True)
        ui.label(ui.page, "Select files to commit.  A  Added      M  Modified      D  Deleted      ??  New",
                 9).pack(anchor="w", pady=(0, 4))
        line = ui.row(0)
        scroll = ui.tk.Scrollbar(line)
        scroll.pack(side="right", fill="y")
        self.files = ui.tk.Listbox(line, height=6, selectmode="multiple", exportselection=False,
                                   bg="#0e171e", fg="#eff6f5", selectbackground="#74e2be",
                                   selectforeground="#09231e", selectborderwidth=0, borderwidth=0,
                                   highlightthickness=1, highlightbackground="#344751",
                                   font=("TkFixedFont", 10), yscrollcommand=scroll.set)
        scroll.configure(command=self.files.yview)
        self.files.pack(fill="x", expand=True)
        self.actions = ui.row(8)
        ui.submit("Checking local Git history.", lambda: git.inspect(self.repo), self.render)

    def show_again(self):
        self.ui.show(3)

    def render(self, state):
        ui = self.ui
        self.state = state
        origin = state.destination or "No origin"
        self.summary.configure(text=f"{state.branch}   /   {state.head[:9] or 'New branch'}   /   {origin}")
        for change in state.changes:
            flagged = "  [private]" if git.restricted(change.path) else ""
            self.files.insert("end", f"  {change.code}    {change.path}{flagged}")
            if flagged:
                self.files.itemconfig("end", fg="#ffb790")
        if state.changes:
            ui.button(self.actions, "Commit selected", self.commit).pack(side="left")
        if state.destination and state.head:
            ui.button(self.actions, "Review push", self.review, True).pack(side="right")
        elif not state.destination:
            ui.button(self.actions, "Link GitHub repo", self.link, True).pack(side="right")
        count = len(state.changes)
        summary = (f"{count} changed files. Push sends committed history only." if count else
                   "Working tree clean. Review push to check for outgoing commits.")
        ui.note(self.result or summary)
        self.result = ""

    def updated(self, message):
        self.result = message
        self.show_again()

    def sign_in(self):
        def connected(message):
            self.managed = True
            self.auth.configure(text="Sign in again")
            self.ui.note(message)
        self.ui.submit("Finish sign-in in your browser. Git Credential Manager saves your login.",
                       git.sign_in, connected)

    def initialize(self):
        ui = self.ui
        if ui.alert.askyesno("Initialize Git", f"Start a local main branch in {self.repo}?",
                             parent=ui.root, default="no"):
            ui.submit("Initializing local repository.", lambda: git.initialize(self.repo),
                      lambda _: self.updated("Git initialized locally. Choose files for the first commit."))

    def link(self):
        ui = self.ui
        address = ui.ask.askstring("Link an existing GitHub repository",
                                   "Enter owner/repository or an HTTPS URL for origin.\n"
                                   "For a first push, use an empty GitHub repository.", parent=ui.root)
        if address:
            ui.submit("Adding origin.", lambda: git.set_origin(self.repo, address),
                      lambda _: self.updated("Linked locally. No files have been sent."))

    def commit(self):
        ui = self.ui
        paths = [self.state.changes[i].path for i in self.files.curselection()]
        if not paths:
            ui.note("Choose at least one file to commit.", True)
            return
        if any(map(git.restricted, paths)):
            ui.note("Deselect private files. Keep original media, personal builds and credentials outside Git.", True)
            return
        message = ui.ask.askstring("Local commit",
                                   f"Commit {len(paths)} selected files on {self.state.branch}.\n"
                                   "Enter a short message describing the change.", parent=ui.root)
        if message:
            ui.submit("Committing the selected files locally.",
                      lambda: git.commit(self.repo, self.state, paths, message),
                      lambda head: self.updated(f"Committed {head[:10]} locally. Review push when ready."))

    def review(self):
        self.ui.submit("Checking the destination and outgoing commits.",
                       lambda: git.review_push(self.repo, self.managed), self.confirm)

    def confirm(self, plan):
        ui = self.ui
        dialog = ui.tk.Toplevel(ui.root)
        dialog.title("Review outgoing commits")
        dialog.transient(ui.root)
        dialog.configure(bg="#17252f", padx=20, pady=16)
        dialog.columnconfigure(0, weight=1)
        dialog.rowconfigure(2, weight=1)
        ui.label(dialog, f"{self.repo.name}   /   {plan.branch}", 15, "#eff6f5", True).grid(sticky="w")
        ui.label(dialog, "Check every outgoing commit for private media and credentials.", 10).grid(
            sticky="w", pady=(4, 10))
        view = ui.tk.Text(dialog, width=74, height=15, wrap="char", bg="#0e171e", fg="#eff6f5",
                          padx=12, pady=10, relief="flat")
        scroll = ui.tk.Scrollbar(dialog, command=view.yview)
        view.configure(yscrollcommand=scroll.set)
        view.grid(row=2, column=0, sticky="nsew")
        scroll.grid(row=2, column=1, sticky="ns")
        current = plan.previous or "New branch"
        view.insert("end", f"Destination   {plan.destination}\nBranch        {plan.branch}\n"
                    f"Remote        {current}\nPush          {plan.head}\n\n"
                    f"OUTGOING COMMITS   {plan.count}" + (" (latest 25)" if plan.count > 25 else "") +
                    f"\n{plan.subjects}\n\nFILES TOUCHED   {len(plan.paths)}\n" + "\n".join(plan.paths))
        view.configure(state="disabled")
        actions = ui.tk.Frame(dialog, bg="#17252f")
        actions.grid(row=3, column=0, sticky="ew", pady=(12, 0))

        def publish():
            dialog.destroy()
            ui.submit("Pushing the reviewed commit to origin.",
                      lambda: git.push(self.repo, plan, self.managed), self.updated)

        cancel = ui.button(actions, "Cancel", dialog.destroy)
        cancel.pack(side="left")
        ui.button(actions, f"Push {plan.count} commit" + ("s" if plan.count != 1 else ""),
                  publish, True).pack(side="right")
        dialog.bind("<Escape>", lambda _: dialog.destroy())
        dialog.grab_set()
        cancel.focus_set()
        ui.note("Ready for review. No changes have been sent.")
