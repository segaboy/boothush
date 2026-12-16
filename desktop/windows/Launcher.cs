// SPDX-License-Identifier: GPL-3.0-or-later
using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Windows.Forms;
#if !PORTABLE
using Microsoft.Win32;
#endif

[assembly: AssemblyTitle("BootHush Desktop")]
[assembly: AssemblyProduct("BootHush")]
[assembly: AssemblyVersion("1.0.0.0")]

internal static class Launcher
{
    [STAThread]
    private static int Main(string[] args)
    {
        bool test = args.Length == 1 && args[0] == "--self-test";
        try {
            string self = Assembly.GetExecutingAssembly().Location;
            string root = Path.GetDirectoryName(self);
#if PORTABLE
            root = Path.Combine(root, "App");
            if (!File.Exists(Path.Combine(root, "BootHush.portable")))
                throw new IOException("Extract the entire BootHush folder before launching BootHush.exe.");
#else
            if (args.Length == 1 && args[0] == "/uninstall" && Product.Same(root, Product.Home)) {
                // Run a small independent copy so no installed executable is held open.
                string helper = Path.Combine(Path.GetTempPath(), "BootHush-Remove-" +
                                             Guid.NewGuid().ToString("N") + ".exe");
                File.Copy(self, helper, false);
                Process.Start(new ProcessStartInfo(helper, "/remove") {
                    UseShellExecute = false, WorkingDirectory = Path.GetTempPath()
                });
                return 0;
            }
            if (args.Length == 1 && args[0] == "/remove" &&
                Product.Same(root, Path.GetTempPath()) &&
                Path.GetFileName(self).StartsWith("BootHush-Remove-", StringComparison.Ordinal)) {
                if (MessageBox.Show("Close BootHush before continuing.\n\nRemove the application? " +
                    "Your workspace, repositories, cartridges and settings will be kept.",
                    "Remove BootHush", MessageBoxButtons.YesNo, MessageBoxIcon.Question,
                    MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                    return 0;
                Product.RemovePackage(Product.Home);
                File.Delete(Product.Shortcut);
                Registry.CurrentUser.DeleteSubKeyTree(Product.UninstallKey, false);
                return 0;
            }
#endif
            if (args.Length != 0 && !test) return 2;
            string py = Path.Combine(root, "python");
            var start = new ProcessStartInfo(Path.Combine(py, test ? "python.exe" : "pythonw.exe"),
                "-I -B \"" + Path.Combine(root, "desktop", "app.py") + "\"" +
                (test ? " --self-test" : "")) {
                UseShellExecute = false, WorkingDirectory = root, CreateNoWindow = true
            };
#if PORTABLE
            start.EnvironmentVariables["BOOTHUSH_BUILDS"] = Path.Combine(Path.GetDirectoryName(root), "Builds");
#endif
            start.EnvironmentVariables["BOOTHUSH_EXE"] = Path.Combine(root, "bin", "boothush.exe");
            start.EnvironmentVariables["BOOTHUSH_BOARD_LIBRARY"] = Path.Combine(root, "bin", "boothush_board.dll");
            start.EnvironmentVariables["BOOTHUSH_SDK"] = Path.Combine(root, "sdk");
            start.EnvironmentVariables["TCL_LIBRARY"] = Path.Combine(py, "tcl", "tcl8.6");
            start.EnvironmentVariables["TK_LIBRARY"] = Path.Combine(py, "tcl", "tk8.6");
            start.EnvironmentVariables.Remove("TCLLIBPATH");
            using (Process child = Process.Start(start)) {
                if (test) {
                    child.WaitForExit();
                    return child.ExitCode;
                }
            }
            return 0;
        } catch (Exception error) {
            if (test) return 1;
            MessageBox.Show(error.Message, "BootHush", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}
