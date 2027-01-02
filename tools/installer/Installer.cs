// Installs Beyond Good & Evil on a PS Vita, from a window with one button: finds the game on the PC, fetches irisEng from its
// own page, compiles its scripts, and copies everything to the console by USB, by Wi-Fi (the FTP server of VitaShell) or to a folder.
// Changes nothing in the game. Built by build.ps1 with the compiler that comes with Windows (C# 5).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("Beyond Good & Evil - PS Vita installer")]
[assembly: AssemblyProduct("Beyond Good & Evil for PS Vita (unofficial port)")]
[assembly: AssemblyCompany("SamTheDev01")]
[assembly: AssemblyCopyright("GPL v3, source on GitHub: samicocm12/beyond-good-evil-vita")]
[assembly: AssemblyVersion("1.0.1.0")]

// A failure told to the person as it is.
class Problem : Exception { public Problem(string text) : base(text) { } }

static class Text
{
    public static bool French = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "fr";
    public static string Of(string english, string french) { return French ? french : english; }
}

// Where the files go. Paths are relative to ux0:, with forward slashes.
abstract class Target : IDisposable
{
    public abstract long Size(string path);                 // -1: not there
    public abstract void Folder(string path);
    public abstract void Put(string path, Stream from, Action<long> done);
    public virtual long Free() { return long.MaxValue; }
    public virtual void Dispose() { }
}

class FolderTarget : Target
{
    readonly string root;
    public FolderTarget(string root) { this.root = root; }
    string Full(string path) { return Path.Combine(root, path.Replace('/', '\\')); }
    public override long Size(string path) { FileInfo f = new FileInfo(Full(path)); return f.Exists ? f.Length : -1; }
    public override void Folder(string path) { Directory.CreateDirectory(Full(path)); }
    public override long Free()
    {
        try { return new DriveInfo(Path.GetPathRoot(Path.GetFullPath(root))).AvailableFreeSpace; }
        catch (ArgumentException) { return long.MaxValue; }     // a network folder
    }
    public override void Put(string path, Stream from, Action<long> done)
    {
        // Under another name until it is whole: a copy cut short is never taken for the file.
        string part = Full(path) + ".part";
        using (FileStream to = new FileStream(part, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20))
        {
            Steps.Copy(from, to, done);
            to.Flush(true);
        }
        if (File.Exists(Full(path))) File.Delete(Full(path));
        File.Move(part, Full(path));
    }
}

// The FTP server of VitaShell: one connection, one file at a time.
class FtpTarget : Target
{
    readonly string host;
    TcpClient control;
    StreamReader reader;
    public FtpTarget(string host, int port)
    {
        this.host = host;
        control = Connect(host, port);
        reader = new StreamReader(control.GetStream(), Encoding.ASCII);
        Need(Reply());
        string user = Send("USER anonymous");
        if (user[0] == '3') Need(Send("PASS anonymous"));
        Need(Send("TYPE I"));
    }
    static TcpClient Connect(string host, int port)
    {
        TcpClient c = new TcpClient();
        try
        {
            if (!c.BeginConnect(host, port, null, null).AsyncWaitHandle.WaitOne(8000) || !c.Connected) throw new SocketException(10060);
        }
        catch (SocketException)
        {
            c.Close();
            throw new Problem(Text.Of("The Vita does not answer at " + host + ":" + port + ". Is the FTP screen of VitaShell open, and the PC on the same network?",
                                      "La Vita ne répond pas à l'adresse " + host + ":" + port + ". L'écran FTP de VitaShell est-il ouvert, et le PC sur le même réseau ?"));
        }
        c.ReceiveTimeout = c.SendTimeout = 60000;
        return c;
    }
    string Reply()
    {
        string line = reader.ReadLine();
        if (line == null || line.Length < 3) throw new IOException("FTP: connection closed");
        if (line.Length > 3 && line[3] == '-')
        {
            string end = line.Substring(0, 3) + " ";
            while (line != null && !line.StartsWith(end)) line = reader.ReadLine();
            if (line == null) throw new IOException("FTP: connection closed");
        }
        return line;
    }
    string Send(string command)
    {
        byte[] b = Encoding.ASCII.GetBytes(command + "\r\n");
        control.GetStream().Write(b, 0, b.Length);
        return Reply();
    }
    static string Need(string reply)
    {
        if (reply[0] > '3') throw new IOException("FTP: " + reply);
        return reply;
    }
    static string Full(string path) { return "/ux0:/" + path; }
    // FTP does not say how much room is left.
    static string Hint { get { return Text.Of("\n\nIs the Vita still on, near the Wi-Fi, with 2.3 GB free on its card?", "\n\nLa Vita est-elle toujours allumée, près du Wi-Fi, avec 2,3 Go libres sur sa carte ?"); } }
    public override long Size(string path)
    {
        string r = Send("SIZE " + Full(path));
        long size;
        return r.StartsWith("213") && long.TryParse(r.Substring(4).Trim(), out size) ? size : -1;
    }
    public override void Folder(string path) { Send("MKD " + Full(path)); }     // refused when it is there already
    public override void Put(string path, Stream from, Action<long> done)
    {
        Match m = Regex.Match(Need(Send("PASV")), @"\((\d+),(\d+),(\d+),(\d+),(\d+),(\d+)\)");
        if (!m.Success) throw new IOException("FTP: PASV");
        using (TcpClient data = Connect(host, int.Parse(m.Groups[5].Value) * 256 + int.Parse(m.Groups[6].Value)))
        {
            Need(Send("STOR " + Full(path)));
            try { Steps.Copy(from, data.GetStream(), done); }
            catch (IOException e) { throw new IOException(e.Message + Hint); }
        }
        string end = Reply();
        if (end[0] > '3') throw new IOException("FTP: " + end + Hint);
    }
    public override void Dispose()
    {
        try { Send("QUIT"); } catch (IOException) { }
        control.Close();
    }
}

class Steps
{
    const string IrisUrl = "https://github.com/ka87/irisEng/releases/download/version_0_2_3/irisEng-windows-release-x64-0.2.3.zip";
    const string IrisSum = "ebc8fae1f1591ba9eeda6cbc359d42f3c366ff636db30e7376e608608f9089bc";     // SHA-256, given on that page
    const string SpeSum = "1964445ca4cf774925fd069d8ae2c71a9a026005", BfSum = "74d8e6fe454d02182cc844147a3e805603243b01";

    public Action<string, double> Say;      // what is being done; how far, from 0 to 1, or -1
    public string Game, Iris;
    public static readonly string Work = Path.Combine(Path.GetTempPath(), "BeyondGoodEvil-Vita");
    static readonly string Ready = Path.Combine(Work, "ready");
    public static volatile bool Cancelled;

    public static void Copy(Stream from, Stream to, Action<long> done)
    {
        byte[] buffer = new byte[1 << 18];
        long total = 0;
        for (int n; (n = from.Read(buffer, 0, buffer.Length)) > 0; )
        {
            if (Cancelled) throw new OperationCanceledException();
            to.Write(buffer, 0, n);
            done(total += n);
        }
    }

    public static bool IsGame(string folder)
    {
        try { return File.Exists(Path.Combine(folder, "sally_clean.bf")) && File.Exists(Path.Combine(folder, "jade.spe")); }
        catch (ArgumentException) { return false; }
    }

    public static string FindGame()
    {
        List<string> places = new List<string>();
        foreach (string key in new[] { @"SOFTWARE\WOW6432Node\GOG.com\Games", @"SOFTWARE\GOG.com\Games" })
            using (RegistryKey games = Registry.LocalMachine.OpenSubKey(key))
                foreach (string id in games == null ? new string[0] : games.GetSubKeyNames())
                    using (RegistryKey g = games.OpenSubKey(id))
                        if ((g.GetValue("gameName") as string ?? "").StartsWith("Beyond Good")) places.Add(g.GetValue("path") as string);
        foreach (DriveInfo d in DriveInfo.GetDrives().Where(d => d.DriveType == DriveType.Fixed && d.IsReady))
            foreach (string folder in new[] { "", "GOG Games", "Games", "Jeux", @"Program Files (x86)\GOG Galaxy\Games", @"Program Files (x86)\GOG.com" })
                try { places.AddRange(Directory.GetDirectories(Path.Combine(d.RootDirectory.FullName, folder), "*Beyond*")); }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
        return places.FirstOrDefault(p => p != null && IsGame(p));
    }

    // The card of a Vita that VitaShell shows as a drive.
    public static string FindVita()
    {
        foreach (DriveInfo d in DriveInfo.GetDrives().Where(d => d.DriveType == DriveType.Removable || d.DriveType == DriveType.Fixed))
            try
            {
                string r = d.RootDirectory.FullName;
                if (d.IsReady && Directory.Exists(r + "app") && Directory.Exists(r + "appmeta") && Directory.Exists(r + "data")) return r;
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        return null;
    }

    string Sum(HashAlgorithm how, string path, string what)
    {
        using (how)
        using (FileStream f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20))
        {
            byte[] buffer = new byte[1 << 20];
            for (int n; (n = f.Read(buffer, 0, buffer.Length)) > 0; )
            {
                if (Cancelled) throw new OperationCanceledException();
                how.TransformBlock(buffer, 0, n, null, 0);
                Say(what, (double)f.Position / f.Length);
            }
            how.TransformFinalBlock(buffer, 0, 0);
            return BitConverter.ToString(how.Hash).Replace("-", "").ToLowerInvariant();
        }
    }

    string FetchIris()
    {
        string told = Text.Of("Downloading irisEng (138 MB)", "Téléchargement d'irisEng (138 Mo)"), check = Text.Of("Checking irisEng", "Vérification d'irisEng");
        string beside = Iris ?? Directory.GetFiles(AppDomain.CurrentDomain.BaseDirectory, "irisEng-windows-release-x64-0.2.3*.zip").FirstOrDefault();
        if (beside != null && Sum(SHA256.Create(), beside, check) == IrisSum) return beside;
        string zip = Path.Combine(Work, "irisEng.zip");
        if (File.Exists(zip) && Sum(SHA256.Create(), zip, check) == IrisSum) return zip;
        ServicePointManager.SecurityProtocol = (SecurityProtocolType)3072;      // TLS 1.2
        HttpWebRequest ask = (HttpWebRequest)WebRequest.Create(IrisUrl);
        ask.UserAgent = "BeyondGoodEvil-Vita-installer";
        try
        {
            using (WebResponse answer = ask.GetResponse())
            using (Stream from = answer.GetResponseStream())
            using (FileStream to = File.Create(zip))
                Copy(from, to, n => Say(told, answer.ContentLength > 0 ? (double)n / answer.ContentLength : -1));
        }
        catch (WebException e)
        {
            throw new Problem(Text.Of("irisEng could not be downloaded: ", "irisEng n'a pas pu être téléchargé : ") + e.Message
                              + Text.Of("\nYou can also download it yourself and put the zip beside this program:\n", "\nTu peux aussi le télécharger toi-même et mettre le zip à côté de ce programme :\n") + IrisUrl);
        }
        if (Sum(SHA256.Create(), zip, check) != IrisSum)
        {
            File.Delete(zip);
            throw new Problem(Text.Of("The download of irisEng is damaged. Start again.", "Le téléchargement d'irisEng est abîmé. Recommence."));
        }
        return zip;
    }

    // scripts.pak and the fonts, in Ready; kept there for another go.
    void MakeScripts()
    {
        string pak = Path.Combine(Ready, "scripts.pak"), fonts = Path.Combine(Ready, "fonts"), iris = Path.Combine(Work, "iris");
        if (File.Exists(pak)) return;
        string zip = FetchIris(), told = Text.Of("Unpacking irisEng", "Ouverture d'irisEng");
        if (Directory.Exists(iris)) Directory.Delete(iris, true);
        using (ZipArchive z = ZipFile.OpenRead(zip))
        {
            string bat = z.Entries.Select(e => e.FullName.Replace('\\', '/')).First(n => n == "compile_ai_sources.bat" || n.EndsWith("/compile_ai_sources.bat"));
            string top = bat.Substring(0, bat.Length - "compile_ai_sources.bat".Length);
            int done = 0;
            foreach (ZipArchiveEntry e in z.Entries)
            {
                if (Cancelled) throw new OperationCanceledException();
                Say(told, (double)done++ / z.Entries.Count);
                string name = e.FullName.Replace('\\', '/');       // this zip has its paths the Windows way
                if (name.EndsWith("/") || !name.StartsWith(top)) continue;
                name = name.Substring(top.Length);
                if (name != "tools/irisEngAiCompiler.exe" && !name.StartsWith("data/bge_ai_sourcecode_full/") && !name.StartsWith("data/fonts/")) continue;
                string path = Path.GetFullPath(Path.Combine(iris, name));
                if (!path.StartsWith(iris + "\\")) continue;
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                e.ExtractToFile(path, true);
            }
        }
        string data = Path.Combine(iris, "data"), sources = Path.Combine(data, "bge_ai_sourcecode_full");
        string made = Path.Combine(iris, "scripts"), tables = Path.Combine(iris, "tables"), failures = Path.Combine(iris, "failures.txt");
        int wanted = File.ReadAllLines(Path.Combine(sources, "behaviours.txt")).Count(l => l.Trim() != "");
        int all = wanted + Directory.GetFiles(Path.Combine(sources, "var")).Length;
        Directory.CreateDirectory(made);
        Directory.CreateDirectory(tables);
        told = Text.Of("Making the scripts of the game", "Fabrication des scripts du jeu");
        // What compile_ai_sources.bat of irisEng runs.
        ProcessStartInfo info = new ProcessStartInfo(Path.Combine(iris, @"tools\irisEngAiCompiler.exe"), string.Format(
            "batch --vars \"{0}\\var\" --keys \"{0}\\keys.tsv\" --var-out \"{1}\" --fct-dir \"{0}\\fct\" --ofc-out \"{2}\" --plan \"{0}\\behaviours.txt\" --log \"{3}\\log.txt\" --fail-log \"{4}\" --built-list \"{3}\\built.txt\" --progress 1000",
            sources, tables, made, iris, failures));
        info.EnvironmentVariables["IRISENG_AI_VARS"] = Path.Combine(sources, "var");
        info.EnvironmentVariables["IRISENG_AI_KEYS"] = Path.Combine(sources, "keys.tsv");
        info.UseShellExecute = false;
        info.CreateNoWindow = true;
        using (Process p = Process.Start(info))
            while (!p.WaitForExit(500))
            {
                if (Cancelled)
                {
                    p.Kill();
                    p.WaitForExit();
                    throw new OperationCanceledException();
                }
                Say(told, Math.Min(1.0, (double)(Directory.GetFiles(made).Length + Directory.GetFiles(tables).Length) / all));
            }
        var scripts = new DirectoryInfo(made).GetFiles("*.ofc").Where(f => Regex.IsMatch(f.Name, "^[0-9A-Fa-f]{8}\\.ofc$"))
                          .Select(f => new { Key = Convert.ToUInt32(f.Name.Substring(0, 8), 16), File = f }).OrderBy(s => s.Key).ToList();
        if (scripts.Count < wanted)
            throw new Problem(Text.Of(scripts.Count + " scripts out of " + wanted + " were made. See ", scripts.Count + " scripts sur " + wanted + " ont été faits. Voir ")
                              + failures);
        Directory.CreateDirectory(fonts);
        foreach (string f in Directory.GetFiles(Path.Combine(data, "fonts"))) File.Copy(f, Path.Combine(fonts, Path.GetFileName(f)), true);
        // "SIDP", how many, then for each its key, place and length; then the scripts.
        using (BinaryWriter w = new BinaryWriter(File.Create(pak + ".part")))
        {
            w.Write(Encoding.ASCII.GetBytes("SIDP"));
            w.Write((uint)scripts.Count);
            uint at = (uint)(8 + 12 * scripts.Count);
            foreach (var s in scripts) { w.Write(s.Key); w.Write(at); w.Write((uint)s.File.Length); at += (uint)s.File.Length; }
            foreach (var s in scripts) w.Write(File.ReadAllBytes(s.File.FullName));
        }
        File.Move(pak + ".part", pak);
        Directory.Delete(iris, true);
        if (File.Exists(Path.Combine(Work, "irisEng.zip"))) File.Delete(Path.Combine(Work, "irisEng.zip"));
    }

    // BeyondGoodEvil.vpk, downloaded beside this program; a browser may have made it "BeyondGoodEvil (1).vpk".
    public static string[] Packages() { return Directory.GetFiles(AppDomain.CurrentDomain.BaseDirectory, "BeyondGoodEvil*.vpk"); }

    string FindPackage()
    {
        string[] all = Packages();
        if (all.Length == 0)
            throw new Problem(Text.Of("BeyondGoodEvil.vpk is missing. Download it from the same page and put it in the same folder as this program.",
                                      "Il manque BeyondGoodEvil.vpk. Télécharge-le sur la même page et mets-le dans le même dossier que ce programme."));
        foreach (string p in all) if (Sum(SHA256.Create(), p, Text.Of("Checking BeyondGoodEvil.vpk", "Vérification de BeyondGoodEvil.vpk")) == Package.Sum) return p;
        throw new Problem(Text.Of("BeyondGoodEvil.vpk is damaged, or is not of the same version as this program. Download both again from the same page.",
                                  "BeyondGoodEvil.vpk est abîmé, ou n'est pas de la même version que ce programme. Retélécharge les deux sur la même page."));
    }

    static Stream Inside(string name) { return Assembly.GetExecutingAssembly().GetManifestResourceStream(name); }

    public void Run(Func<Target> open)
    {
        if (!IsGame(Game)) throw new Problem(Text.Of("The game is not in this folder.", "Le jeu n'est pas dans ce dossier."));
        string package = FindPackage();
        Directory.CreateDirectory(Ready);
        if (new DriveInfo(Path.GetPathRoot(Work)).AvailableFreeSpace < 1500L << 20)
            throw new Problem(Text.Of("1.5 GB must be free on " + Path.GetPathRoot(Work), "Il faut 1,5 Go libres sur " + Path.GetPathRoot(Work)));
        open().Dispose();       // the console first: no long work for one that does not answer
        string check = Text.Of("Checking the game", "Vérification du jeu"), bf = Path.Combine(Game, "sally_clean.bf"), spe = Path.Combine(Game, "jade.spe");
        if (Sum(SHA1.Create(), spe, check) != SpeSum || Sum(SHA1.Create(), bf, check) != BfSum)
            throw new Problem(Text.Of("This is not the right version of the game: it must be the GOG version of 2003, not the 20th Anniversary Edition.",
                                      "Ce n'est pas la bonne version du jeu : il faut la version GOG de 2003, pas l'édition 20e anniversaire."));
        MakeScripts();
        using (Target to = open())
        {
            const string at = "data/bgevita";
            List<KeyValuePair<string, Func<Stream>>> files = new List<KeyValuePair<string, Func<Stream>>>();
            Action<string, Func<Stream>> add = (name, from) => files.Add(new KeyValuePair<string, Func<Stream>>(name, from));
            add("BeyondGoodEvil.vpk", () => File.OpenRead(package));
            add(at + "/engine.ini", () => Inside("engine.ini"));
            if (to.Size(at + "/vita.cfg") < 0) add(at + "/vita.cfg", () => Inside("vita.cfg"));        // the person's own, if there
            add(at + "/data/scripts.pak", () => File.OpenRead(Path.Combine(Ready, "scripts.pak")));
            foreach (string f in Directory.GetFiles(Path.Combine(Ready, "fonts"))) { string font = f; add(at + "/data/fonts/" + Path.GetFileName(font), () => File.OpenRead(font)); }
            string bonus = Path.Combine(Game, "BGEMakingOf.bik");
            foreach (string f in new[] { spe, bf, bonus })
            {
                string big = f, name = at + "/" + Path.GetFileName(f);
                if (File.Exists(big) && to.Size(name) != new FileInfo(big).Length) add(name, () => new FileStream(big, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20));
            }
            long total = 0, before = 0;
            foreach (var f in files) using (Stream s = f.Value()) total += s.Length;
            if (to.Free() < total + (20L << 20))
                throw new Problem(Text.Of((total >> 20) + " MB must be free there.", "Il faut " + (total >> 20) + " Mo libres à cet endroit."));
            foreach (string folder in new[] { "data", at, at + "/data", at + "/data/fonts" }) to.Folder(folder);
            Stopwatch time = Stopwatch.StartNew();
            string told = Text.Of("Copying", "Copie");
            foreach (var f in files)
                using (Stream s = f.Value())
                {
                    to.Put(f.Key, s, n =>
                    {
                        double part = (double)(before + n) / total, left = time.Elapsed.TotalMinutes * (1 - part) / part;
                        Say(told + (time.Elapsed.TotalSeconds > 10 && left > 0.9 ? Text.Of(", about " + Math.Ceiling(left) + " min left", ", encore environ " + Math.Ceiling(left) + " min") : ""), part);
                    });
                    if (to.Size(f.Key) != s.Length) throw new IOException(Text.Of("Not copied whole: ", "Copie incomplète : ") + f.Key);
                    before += s.Length;
                }
        }
    }
}

class Window : Form
{
    TextBox game = new TextBox(), address = new TextBox();
    Button change = new Button(), go = new Button();
    RadioButton usb = new RadioButton(), wifi = new RadioButton(), folder = new RadioButton();
    ProgressBar bar = new ProgressBar();
    Label status = new Label();
    System.Windows.Forms.Timer look = new System.Windows.Forms.Timer();
    string drive, output;
    bool working, closing;
    public string Iris, Result;
    public bool Auto;

    public Window()
    {
        Text = "Beyond Good & Evil - PS Vita";
        Font = new Font("Segoe UI", 10);
        AutoScaleDimensions = new SizeF(96, 96);
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(560, 400);
        FormBorderStyle = FormBorderStyle.FixedSingle;
        MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);

        PictureBox picture = new PictureBox { Left = 20, Top = 16, Width = 72, Height = 72, SizeMode = PictureBoxSizeMode.Zoom };
        picture.Image = Image.FromStream(Assembly.GetExecutingAssembly().GetManifestResourceStream("icon"));
        Label title = new Label { Left = 108, Top = 16, Width = 430, Height = 40, Text = "Beyond Good && Evil", Font = new Font("Segoe UI", 16, FontStyle.Bold) };
        Label under = new Label { Left = 110, Top = 56, Width = 430, Height = 24, Text = global::Text.Of("Installation on a PS Vita", "Installation sur une PS Vita"), ForeColor = SystemColors.GrayText };

        Label one = new Label { Left = 20, Top = 106, Width = 520, Height = 22, Text = global::Text.Of("Your game (GOG version of 2003)", "Ton jeu (version GOG de 2003)") };
        game.SetBounds(20, 130, 410, 26);
        game.TextChanged += delegate { Refresh_(); };
        change.SetBounds(440, 129, 100, 28);
        change.Text = global::Text.Of("Browse...", "Parcourir...");
        change.Click += delegate { string f = Pick(global::Text.Of("The folder of the game, with sally_clean.bf in it", "Le dossier du jeu, avec sally_clean.bf dedans"), game.Text); if (f != null) game.Text = f; };

        Label two = new Label { Left = 20, Top = 172, Width = 520, Height = 22, Text = global::Text.Of("Your Vita", "Ta Vita") };
        usb.SetBounds(20, 196, 520, 24);
        wifi.SetBounds(20, 224, 330, 24);
        wifi.Text = global::Text.Of("By Wi-Fi: address shown by VitaShell:", "En Wi-Fi : adresse affichée par VitaShell :");
        address.SetBounds(360, 223, 180, 26);
        address.Enabled = false;
        folder.SetBounds(20, 252, 520, 24);
        folder.Text = global::Text.Of("Later: only put the files in a folder of this PC", "Plus tard : seulement mettre les fichiers dans un dossier du PC");
        usb.Checked = true;
        EventHandler changed = delegate { address.Enabled = wifi.Checked; if (wifi.Checked) address.Focus(); Refresh_(); };
        usb.CheckedChanged += changed; wifi.CheckedChanged += changed; folder.CheckedChanged += changed;
        address.TextChanged += delegate { Refresh_(); };

        bar.SetBounds(20, 296, 520, 14);
        bar.Maximum = 1000;
        status.SetBounds(20, 316, 520, 24);
        go.SetBounds(380, 348, 160, 38);
        go.Font = new Font("Segoe UI", 11, FontStyle.Bold);
        go.Click += delegate { if (working) { Steps.Cancelled = true; go.Enabled = false; } else Start(); };
        AcceptButton = go;
        Controls.AddRange(new Control[] { picture, title, under, one, game, change, two, usb, wifi, address, folder, bar, status, go });

        game.Text = Steps.FindGame() ?? "";
        look.Interval = 1500;
        look.Tick += delegate { if (!working) { drive = Steps.FindVita(); Refresh_(); } };
        look.Start();
        drive = Steps.FindVita();
        Refresh_();
        FormClosing += (s, e) => { if (working) { e.Cancel = closing = true; Steps.Cancelled = true; go.Enabled = false; } };
    }

    string Pick(string told, string from)
    {
        using (FolderBrowserDialog d = new FolderBrowserDialog { Description = told, SelectedPath = from })
            return d.ShowDialog(this) == DialogResult.OK ? d.SelectedPath : null;
    }

    static bool Address(string typed, out string host, out int port)
    {
        Match m = Regex.Match(typed.Trim(), @"^(?:ftp://)?(\d{1,3}(?:\.\d{1,3}){3})(?::(\d{1,5}))?/?$");
        host = m.Groups[1].Value;
        port = m.Groups[2].Success ? int.Parse(m.Groups[2].Value) : 1337;
        IPAddress a;
        return m.Success && port > 0 && port < 65536 && IPAddress.TryParse(host, out a);
    }

    void Refresh_()
    {
        if (working) return;
        usb.Text = global::Text.Of("By USB cable: ", "Par câble USB : ") + (drive != null ? global::Text.Of("Vita found (" + drive + ")", "Vita trouvée (" + drive + ")")
                   : global::Text.Of("open VitaShell and press SELECT", "ouvre VitaShell et appuie sur SELECT"));
        string host; int port;
        bool found = Steps.IsGame(game.Text), package = Steps.Packages().Length > 0, there = folder.Checked || (usb.Checked ? drive != null : Address(address.Text, out host, out port));
        go.Text = global::Text.Of("Install", "Installer");
        go.Enabled = found && package && there;
        status.ForeColor = SystemColors.GrayText;
        status.Text = !package ? global::Text.Of("Put BeyondGoodEvil.vpk in the same folder as this program.", "Mets BeyondGoodEvil.vpk dans le même dossier que ce programme.")
                      : !found ? global::Text.Of("Choose the folder of the game.", "Choisis le dossier du jeu.") : !there ? global::Text.Of("Waiting for the Vita.", "En attente de la Vita.")
                      : global::Text.Of("Ready.", "Prêt.");
    }

    void Lock(bool on)
    {
        working = on;
        foreach (Control c in new Control[] { game, change, usb, wifi, folder }) c.Enabled = !on;
        address.Enabled = !on && wifi.Checked;
        if (on) go.Text = global::Text.Of("Cancel", "Annuler");
    }

    public void Begin(string from, string to, string iris)      // for a test without a hand on the window
    {
        Auto = true; Iris = iris; game.Text = from;
        if (to.StartsWith("ftp://")) { wifi.Checked = true; address.Text = to; }
        else if (to == "usb") usb.Checked = true;
        else { folder.Checked = true; output = to; }
        Shown += delegate { Start(); };
    }

    void Start()
    {
        string host = null; int port = 0;
        Func<Target> open;
        if (folder.Checked)
        {
            if (!Auto) output = Pick(global::Text.Of("Where to put the files (2.3 GB)", "Où mettre les fichiers (2,3 Go)"), "");
            if (output == null) return;
            string at = output;
            open = () => new FolderTarget(at);
        }
        else if (usb.Checked) { string at = drive; open = () => new FolderTarget(at); }
        else { Address(address.Text, out host, out port); open = () => new FtpTarget(host, port); }
        Steps.Cancelled = false;
        Lock(true);
        status.ForeColor = SystemColors.ControlText;
        int last = -1; string lastText = null;
        Steps steps = new Steps { Game = game.Text, Iris = Iris };
        steps.Say = (what, part) =>
        {
            int p = part < 0 ? 0 : (int)(part * 1000);
            if (p == last && what == lastText) return;
            last = p; lastText = what;
            BeginInvoke((Action)delegate { bar.Value = Math.Max(0, Math.Min(1000, p)); status.Text = what + "  " + p / 10 + " %"; });
        };
        Thread t = new Thread(() =>
        {
            string failure = null;
            try { steps.Run(open); }
            catch (OperationCanceledException) { failure = ""; }
            catch (Problem e) { failure = e.Message; }
            catch (Exception e)
            {
                failure = global::Text.Of("It stopped: ", "L'installation s'est arrêtée : ") + e.Message
                          + global::Text.Of("\n\nStart again: what is already done is kept.", "\n\nRecommence : ce qui est déjà fait est gardé.");
                try { File.WriteAllText(Path.Combine(Steps.Work, "error.txt"), e.ToString()); } catch (IOException) { }
            }
            BeginInvoke((Action)delegate { Finish(failure); });
        });
        t.IsBackground = true;
        t.Start();
    }

    void Finish(string failure)
    {
        Lock(false);
        Result = failure ?? "ok";
        bar.Value = failure == null ? 1000 : 0;
        Refresh_();
        if (closing || Auto) { Close(); return; }
        if (failure == "") { status.Text = global::Text.Of("Cancelled.", "Annulé."); return; }
        if (failure != null) { MessageBox.Show(this, failure, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
        status.Text = global::Text.Of("Copied.", "Copié.");
        string first = folder.Checked ? global::Text.Of("1. Copy what is in this folder to ux0: on the Vita.\n", "1. Copie le contenu de ce dossier dans ux0: sur la Vita.\n")
                       : global::Text.Of("1. On the Vita, leave the USB or FTP screen with Circle.\n", "1. Sur la Vita, quitte l'écran USB ou FTP avec Rond.\n");
        MessageBox.Show(this, global::Text.Of("Almost done. What is left is on the Vita:\n\n", "C'est presque fini. Le reste se fait sur la Vita :\n\n") + first
            + global::Text.Of("2. In VitaShell, open ux0: then BeyondGoodEvil.vpk, and say yes.\n3. Once only: Settings > HENkaku Settings > Enable Unsafe Homebrew.\n4. Start the game.",
                              "2. Dans VitaShell, ouvre ux0: puis BeyondGoodEvil.vpk, et accepte.\n3. Une seule fois : Paramètres > Paramètres HENkaku > Activer les homebrews unsafe.\n4. Lance le jeu."),
            Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
        if (folder.Checked) Process.Start("explorer.exe", "\"" + output + "\"");
    }
}

static class Program
{
    [System.Runtime.InteropServices.DllImport("user32.dll")] static extern bool SetProcessDPIAware();

    // --auto <game> <usb | ftp://address:port | folder> [irisEng zip]: no question; 0 when all went well, result in error.txt.
    [STAThread]
    static int Main(string[] a)
    {
        SetProcessDPIAware();
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Window w = new Window();
        bool auto = a.Length >= 3 && a[0] == "--auto";
        if (auto) w.Begin(a[1], a[2], a.Length > 3 ? a[3] : null);
        Application.Run(w);
        if (auto && w.Result != "ok") File.WriteAllText(Path.Combine(Steps.Work, "error.txt"), w.Result ?? "");
        return !auto || w.Result == "ok" ? 0 : 1;
    }
}
