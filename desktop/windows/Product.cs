// SPDX-License-Identifier: GPL-3.0-or-later
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;

internal static class Product
{
    internal const string Manifest = "BootHush.install";
    internal const string Signature = "BootHush Desktop 1";
    internal const string UninstallKey =
        @"Software\Microsoft\Windows\CurrentVersion\Uninstall\BootHush.Desktop";
    internal static string Local { get { return Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData); } }
    internal static string Programs { get { return Path.Combine(Local, "Programs"); } }
    internal static string Home { get { return Path.Combine(Programs, "BootHush"); } }
    internal static string Settings { get { return Path.Combine(Local, "BootHush", "settings.json"); } }
    internal static string Shortcut { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "BootHush.lnk"); } }

    internal static bool Same(string a, string b)
    {
        return string.Equals(Path.GetFullPath(a).TrimEnd('\\'), Path.GetFullPath(b).TrimEnd('\\'),
                             StringComparison.OrdinalIgnoreCase);
    }

    internal static void CheckDirectory(string dir)
    {
        if ((File.GetAttributes(dir) & FileAttributes.ReparsePoint) != 0)
            throw new IOException("BootHush cannot manage a linked folder: " + dir);
    }

    internal static string Member(string root, string name)
    {
        if (string.IsNullOrEmpty(name) || name.IndexOfAny(new[] { '\\', ':', '\0' }) >= 0 ||
            name.Split('/').Any(part => part.Length == 0 || part.EndsWith(".") || part.EndsWith(" ")))
            throw new InvalidDataException("Invalid package path.");
        string path = Path.GetFullPath(Path.Combine(root, name.Replace('/', '\\')));
        if (!path.StartsWith(Path.GetFullPath(root).TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Invalid package root.");
        return path;
    }

    internal static string Digest(string path)
    {
        using (var hash = SHA256.Create())
        using (var file = File.OpenRead(path))
            return BitConverter.ToString(hash.ComputeHash(file)).Replace("-", "").ToLowerInvariant();
    }

    internal static Dictionary<string, string> Inventory(string root)
    {
        CheckDirectory(root);
        string file = Path.Combine(root, Manifest);
        if (!File.Exists(file) || (File.GetAttributes(file) & FileAttributes.ReparsePoint) != 0)
            throw new IOException("Unrecognized installation at " + root + ". No files were replaced.");
        string[] lines = File.ReadAllLines(file, Encoding.UTF8);
        if (lines.Length < 2 || lines[0] != Signature)
            throw new InvalidDataException("Invalid BootHush installation record.");
        var result = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (string line in lines.Skip(1)) {
            if (line.Length < 67 || line.Substring(64, 2) != "  ")
                throw new InvalidDataException("Invalid installation record entry.");
            string member = Member(root, line.Substring(66));
            for (string parent = Path.GetDirectoryName(member); !Same(root, parent);
                 parent = Path.GetDirectoryName(parent))
                if (Directory.Exists(parent)) CheckDirectory(parent);
            if (File.Exists(member) && (File.GetAttributes(member) & FileAttributes.ReparsePoint) != 0)
                throw new IOException("Linked installed file: " + member);
            result.Add(member, line.Substring(0, 64));
        }
        return result;
    }

    // Only remove unmodified package members under a recognized product tree.
    // Unowned files and nonempty folders survive upgrade and removal.
    internal static void RemovePackage(string root)
    {
        if (!Same(Path.GetDirectoryName(root), Programs) ||
            !(Same(root, Home) || Path.GetFileName(root).StartsWith("BootHush.old-", StringComparison.Ordinal)))
            throw new IOException("Unexpected product location.");
        CheckDirectory(Programs);
        var members = Inventory(root);
        var folders = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var item in members) {
            if (File.Exists(item.Key) && Digest(item.Key) == item.Value)
                File.Delete(item.Key);
            for (string parent = Path.GetDirectoryName(item.Key); !Same(root, parent);
                 parent = Path.GetDirectoryName(parent))
                folders.Add(parent);
        }
        File.Delete(Path.Combine(root, Manifest));
        foreach (string folder in folders.OrderByDescending(s => s.Length).Concat(new[] {root}))
            if (Directory.Exists(folder) && !Directory.EnumerateFileSystemEntries(folder).Any())
                Directory.Delete(folder);
    }
}
