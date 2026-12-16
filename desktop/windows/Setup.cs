// SPDX-License-Identifier: GPL-3.0-or-later
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("BootHush Setup")]
[assembly: AssemblyProduct("BootHush")]
[assembly: AssemblyVersion("1.0.0.0")]

internal static class Setup
{
    [STAThread]
    private static int Main(string[] args)
    {
        // This path never invokes the UI, settings, shell or registry code.
        if (args.Length != 0) {
            if (args.Length != 2 || args[0] != "/test-extract" ||
                !Path.IsPathRooted(args[1]) || Path.GetPathRoot(args[1]).Length != 3)
                return 2;
            try {
                string target = Path.GetFullPath(args[1]).TrimEnd('\\');
                if (!Directory.Exists(Path.GetDirectoryName(target)) ||
                    Contains(target, Product.Home) || Contains(Product.Home, target) ||
                    Contains(Path.GetDirectoryName(Product.Settings), target))
                    return 2;
                Extract(target);
                return 0;
            } catch (Exception ex) {
                Console.Error.WriteLine(ex.Message);
                return 1;
            }
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new SetupWindow());
        return 0;
    }

    private static bool Contains(string parent, string child)
    {
        return Product.Same(parent, child) ||
            Path.GetFullPath(child).StartsWith(Path.GetFullPath(parent).TrimEnd('\\') + "\\",
                                                StringComparison.OrdinalIgnoreCase);
    }

    private static void Extract(string target)
    {
        if (File.Exists(target) || Directory.Exists(target))
            throw new IOException("The destination already exists.");
        Directory.CreateDirectory(target);
        Product.CheckDirectory(target);
        using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("BootHush.zip"))
        using (var payload = new ZipArchive(stream, ZipArchiveMode.Read)) {
            foreach (ZipArchiveEntry entry in payload.Entries) {
                string name = Product.Member(target, entry.FullName);
                Directory.CreateDirectory(Path.GetDirectoryName(name));
                using (var source = entry.Open())
                using (var file = new FileStream(name, FileMode.CreateNew, FileAccess.Write))
                    source.CopyTo(file);
            }
            var records = Product.Inventory(target);
            if (payload.Entries.Count != records.Count + 1 ||
                records.Any(record => Product.Digest(record.Key) != record.Value))
                throw new InvalidDataException("Package verification failed.");
        }
    }

    private static Dictionary<string, object> ReadSettings()
    {
        if (!File.Exists(Product.Settings)) return new Dictionary<string, object>();
        return new JavaScriptSerializer().Deserialize<Dictionary<string, object>>(
            File.ReadAllText(Product.Settings, Encoding.UTF8)) ?? new Dictionary<string, object>();
    }

    internal static string DefaultWorkspace()
    {
        try {
            object value;
            if (ReadSettings().TryGetValue("workspace", out value) && value is string)
                return (string)value;
        } catch (Exception) { /* Show the default. Installation will report invalid settings. */ }
        return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "BootHush");
    }

    private static void Probe(string dir)
    {
        for (DirectoryInfo current = new DirectoryInfo(dir); current != null; current = current.Parent) {
            string git = Path.Combine(current.FullName, ".git");
            if (File.Exists(git) || Directory.Exists(git))
                throw new IOException("Keep the workspace outside Git repositories.");
            if (current.Exists) Product.CheckDirectory(current.FullName);
        }
        Directory.CreateDirectory(dir);
        string probe = Path.Combine(dir, ".boothush-probe-" + Guid.NewGuid().ToString("N"));
        using (var f = File.Open(probe, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            f.WriteByte(1);
        try {
            File.Move(probe, probe + ".ok");
            probe += ".ok";
        } finally {
            File.Delete(probe);
        }
    }

    private static string CheckWorkspace(string input)
    {
        input = input.Trim();
        if (!Path.IsPathRooted(input) || Path.GetPathRoot(input).Length < 3)
            throw new IOException("Choose a full workspace path.");
        string dir = Path.GetFullPath(input);
        if (Product.Same(dir, Path.GetPathRoot(dir)))
            throw new IOException("Choose a folder below the drive root.");
        if (Contains(Product.Home, dir) || Contains(dir, Product.Home) ||
            Contains(Path.GetDirectoryName(Product.Settings), dir))
            throw new IOException("Choose a workspace separate from the application and settings folders.");
        Probe(dir);
        Probe(Path.Combine(dir, "Projects"));
        Probe(Path.Combine(dir, "Builds"));
        return dir;
    }

    private static void Register(string workspace)
    {
        string launcher = Path.Combine(Product.Home, "BootHush.exe");
        Directory.CreateDirectory(Path.GetDirectoryName(Product.Shortcut));
        var shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell", true));
        var link = shell.GetType().InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null,
                                                 shell, new object[] { Product.Shortcut });
        link.GetType().InvokeMember("TargetPath", BindingFlags.SetProperty, null, link, new object[] { launcher });
        link.GetType().InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, link, new object[] { Product.Home });
        link.GetType().InvokeMember("Save", BindingFlags.InvokeMethod, null, link, null);

        using (var key = Registry.CurrentUser.CreateSubKey(Product.UninstallKey)) {
            key.SetValue("DisplayName", "BootHush");
            key.SetValue("InstallLocation", Product.Home);
            key.SetValue("DisplayIcon", launcher);
            key.SetValue("UninstallString", "\"" + launcher + "\" /uninstall");
            key.SetValue("NoModify", 1);
            key.SetValue("NoRepair", 1);
        }

        var config = ReadSettings();
        config["workspace"] = workspace;
        config["BOOTHUSH_EXE"] = Path.Combine(Product.Home, "bin", "boothush.exe");
        config["BOOTHUSH_SDK"] = Path.Combine(Product.Home, "sdk");
        config["BOOTHUSH_BUILDS"] = Path.Combine(workspace, "Builds");
        Directory.CreateDirectory(Path.GetDirectoryName(Product.Settings));
        Product.CheckDirectory(Path.GetDirectoryName(Product.Settings));
        string temp = Product.Settings + "." + Guid.NewGuid().ToString("N");
        try {
            File.WriteAllText(temp, new JavaScriptSerializer().Serialize(config), new UTF8Encoding(false));
            if (File.Exists(Product.Settings))
                File.Replace(temp, Product.Settings, null);
            else
                File.Move(temp, Product.Settings);
        } finally {
            File.Delete(temp);
        }
    }

    internal static string Install(string input)
    {
        string workspace = CheckWorkspace(input);
        Directory.CreateDirectory(Product.Programs);
        Product.CheckDirectory(Product.Programs);
        string id = Guid.NewGuid().ToString("N");
        string stage = Path.Combine(Product.Programs, "BootHush.new-" + id);
        string previous = Path.Combine(Product.Programs, "BootHush.old-" + id);
        bool upgrade = Directory.Exists(Product.Home);
        if (upgrade) Product.Inventory(Product.Home);
        ReadSettings();
        Extract(stage);
        if (upgrade) Directory.Move(Product.Home, previous);
        try {
            Directory.Move(stage, Product.Home);
            try {
                Register(workspace);
            } catch {
                Directory.Move(Product.Home, stage);
                if (!upgrade) {
                    File.Delete(Product.Shortcut);
                    Registry.CurrentUser.DeleteSubKeyTree(Product.UninstallKey, false);
                }
                throw;
            }
        } catch {
            if (upgrade) Directory.Move(previous, Product.Home);
            throw;
        }
        if (upgrade) {
            try { Product.RemovePackage(previous); }
            catch (IOException) { /* Preserve locked or user-modified content. */ }
            catch (UnauthorizedAccessException) { }
            if (Directory.Exists(previous)) return "Previous files kept in " + previous;
        }
        return "Open BootHush from your Start menu.";
    }
}

internal sealed class SetupWindow : Form
{
    private readonly TextBox path = new TextBox();
    private readonly Button browse = new Button();
    private readonly Button submit = new Button();
    private readonly Label status = new Label();
    private readonly Label heading = new Label();
    private readonly Color text = Color.FromArgb(236, 242, 246);
    private readonly Color secondary = Color.FromArgb(177, 193, 207);
    private readonly Color accent = Color.FromArgb(112, 228, 190);
    private bool busy;
    private bool done;

    private void Caption(Label label, string copy, int y, int height, float size, Color color, bool bold)
    {
        label.SetBounds(32, y, 550, height);
        label.Text = copy;
        label.UseMnemonic = false;
        label.ForeColor = color;
        label.Font = new Font("Segoe UI", size, bold ? FontStyle.Bold : FontStyle.Regular);
        Controls.Add(label);
    }

    private void Action(Button button, string copy, int x, int y, int width, bool primary)
    {
        button.SetBounds(x, y, width, 36);
        button.Text = copy;
        button.Font = new Font("Segoe UI Semibold", 10);
        button.FlatStyle = FlatStyle.Flat;
        button.FlatAppearance.BorderSize = 0;
        button.BackColor = primary ? accent : Color.FromArgb(54, 71, 90);
        button.ForeColor = primary ? BackColor : text;
        Controls.Add(button);
    }

    internal SetupWindow()
    {
        Text = "BootHush Setup";
        AutoScaleDimensions = new SizeF(96F, 96F);
        AutoScaleMode = AutoScaleMode.Dpi;
        StartPosition = FormStartPosition.CenterScreen;
        BackColor = Color.FromArgb(20, 28, 39);
        Font = new Font("Segoe UI", 10);
        ClientSize = new Size(610, 334);
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        Caption(new Label(), "BOOTHUSH    /    DESKTOP", 24, 23, 10, accent, true);
        Caption(heading, "Choose your workspace", 53, 46, 21, text, true);
        Caption(new Label(), "BootHush will clone game projects here. Choose a folder your coding assistant can edit.",
                105, 50, 11, secondary, false);
        var field = new Panel { BackColor = Color.FromArgb(38, 50, 66) };
        field.SetBounds(32, 162, 434, 36);
        path.BorderStyle = BorderStyle.None;
        path.SetBounds(10, 7, 414, 25);
        path.BackColor = field.BackColor;
        path.ForeColor = text;
        path.Text = Setup.DefaultWorkspace();
        path.AccessibleName = "Development workspace";
        field.Controls.Add(path);
        Controls.Add(field);
        Action(browse, "Browse...", 476, 162, 102, false);
        Caption(status, "Installed for your account. Removing the app keeps your projects and cartridges.",
                212, 52, 10, secondary, false);
        Action(submit, File.Exists(Path.Combine(Product.Home, Product.Manifest)) ? "Update" : "Install",
               452, 270, 126, true);
        AcceptButton = submit;
        browse.Click += delegate {
            using (var picker = new FolderBrowserDialog()) {
                picker.Description = "Choose the BootHush workspace";
                if (Directory.Exists(path.Text)) picker.SelectedPath = path.Text;
                if (picker.ShowDialog(this) == DialogResult.OK) path.Text = picker.SelectedPath;
            }
        };
        submit.Click += delegate {
            if (done) { Close(); return; }
            busy = true;
            submit.Enabled = browse.Enabled = path.Enabled = false;
            status.Text = "Verifying and installing BootHush...";
            string workspace = path.Text;
            var worker = new BackgroundWorker();
            worker.DoWork += (s, e) => { e.Result = Setup.Install(workspace); };
            worker.RunWorkerCompleted += (s, e) => {
                busy = false;
                submit.Enabled = true;
                if (e.Error != null) {
                    path.Enabled = browse.Enabled = true;
                    status.Text = "Setup could not finish. Check the selected folder and close any running copy of BootHush.";
                    MessageBox.Show(this, e.Error.GetBaseException().Message, Text, MessageBoxButtons.OK,
                                    MessageBoxIcon.Warning);
                    return;
                }
                done = true;
                heading.Text = "BootHush is ready";
                status.Text = (string)e.Result;
                submit.Text = "Done";
            };
            worker.RunWorkerAsync();
        };
        FormClosing += (s, e) => { if (busy) e.Cancel = true; };
    }
}
