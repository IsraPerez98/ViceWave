using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyProduct("ViceWave Installer")]
[assembly: AssemblyTitle("ViceWave Installer")]
[assembly: AssemblyVersion("1.0.0.0")]
[assembly: AssemblyInformationalVersion("1.0")]

// Registers ViceWave as an app for the current user: a copy of this exe in %LOCALAPPDATA%, Start menu and desktop
// shortcuts, and an entry in Apps & features. No admin rights. Game builds are not touched by it.
static class AppRegistration
{
    const string Key = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\LarpRadio";
    public static string InstallDir { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "ViceWave"); } }
    public static string InstalledExe { get { return Path.Combine(InstallDir, "ViceWave.exe"); } }
    static string StartMenu { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "ViceWave"); } }
    static string DesktopLink { get { return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "ViceWave.lnk"); } }

    public static bool IsInstalledCopy()
    {
        return string.Equals(Path.GetFullPath(Application.ExecutablePath), Path.GetFullPath(InstalledExe), StringComparison.OrdinalIgnoreCase);
    }
    public static bool IsRegistered() { using (var k = Registry.CurrentUser.OpenSubKey(Key)) return k != null && File.Exists(InstalledExe); }

    static void Link(string path, string args, string description)
    {
        var shellType = Type.GetTypeFromProgID("WScript.Shell");
        object shell = Activator.CreateInstance(shellType);
        object link = shellType.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, shell, new object[] { path });
        Type lt = link.GetType();
        lt.InvokeMember("TargetPath", BindingFlags.SetProperty, null, link, new object[] { InstalledExe });
        lt.InvokeMember("Arguments", BindingFlags.SetProperty, null, link, new object[] { args });
        lt.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, link, new object[] { InstallDir });
        lt.InvokeMember("Description", BindingFlags.SetProperty, null, link, new object[] { description });
        lt.InvokeMember("IconLocation", BindingFlags.SetProperty, null, link, new object[] { InstalledExe + ",0" });
        lt.InvokeMember("Save", BindingFlags.InvokeMethod, null, link, null);
    }

    public static void Register(bool desktop)
    {
        // The app was called Larp Radio before; take that registration's files out.
        try { var oldDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs", "Larp Radio"); if (Directory.Exists(oldDir)) Directory.Delete(oldDir, true); } catch { }
        try { var oldMenu = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Programs), "Larp Radio"); if (Directory.Exists(oldMenu)) Directory.Delete(oldMenu, true); } catch { }
        try { var oldLink = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), "Larp Radio.lnk"); if (File.Exists(oldLink)) File.Delete(oldLink); } catch { }
        Directory.CreateDirectory(InstallDir);
        if (!IsInstalledCopy()) File.Copy(Application.ExecutablePath, InstalledExe, true);
        Directory.CreateDirectory(StartMenu);
        Link(Path.Combine(StartMenu, "ViceWave.lnk"), "--editor", "Tune the radio and install it into a build");
        Link(Path.Combine(StartMenu, "ViceWave Setup.lnk"), "--setup", "Install or remove ViceWave in a LARP folder");
        if (desktop) Link(DesktopLink, "--editor", "Tune the radio and install it into a build");
        using (var k = Registry.CurrentUser.CreateSubKey(Key)) {
            k.SetValue("DisplayName", "ViceWave");
            k.SetValue("DisplayVersion", "1.0");
            k.SetValue("Publisher", "DeccanHYD");
            k.SetValue("DisplayIcon", InstalledExe + ",0");
            k.SetValue("InstallLocation", InstallDir);
            k.SetValue("UninstallString", "\"" + InstalledExe + "\" --unregister");
            k.SetValue("QuietUninstallString", "\"" + InstalledExe + "\" --unregister --quiet");
            k.SetValue("NoModify", 1, RegistryValueKind.DWord);
            k.SetValue("NoRepair", 1, RegistryValueKind.DWord);
        }
    }

    public static void Unregister()
    {
        try { if (Directory.Exists(StartMenu)) Directory.Delete(StartMenu, true); } catch { }
        try { if (File.Exists(DesktopLink)) File.Delete(DesktopLink); } catch { }
        try { Registry.CurrentUser.DeleteSubKeyTree(Key, false); } catch { }
        // The running exe cannot delete itself; a hidden command waits for it to exit, then removes the folder.
        var cmd = "/c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + InstallDir + "\"";
        Process.Start(new ProcessStartInfo("cmd.exe", cmd) { CreateNoWindow = true, UseShellExecute = false, WindowStyle = ProcessWindowStyle.Hidden });
    }
}

sealed class Engine : IDisposable
{
    static readonly string[] Payload = {
        "node.exe", "NODE-LICENSE.txt", "engine/Install.mjs", "engine/builds.mjs", "engine/editor/server.mjs", "engine/editor/ui/index.html", "engine/LICENSE", "engine/README.txt", "engine/CREDITS.txt",
        "engine/audio-check.exe", "engine/audio-setup.mjs",
        "engine/assets/SpotifyRadio.rgb", "engine/mods/SpotifyRadio.ini",
        "engine/mods/SpotifyRadioMetadata.exe", "engine/mods/SpotifySpatialAudio.exe",
        "engine/mods/zSpotifyRadioTrial.dll", "engine/mods/LarpRadioVise.asi", "engine/tools/prepare-wktt-logo.mjs", "engine/tools/reencode-chunk.mjs"
    };
    string directory;

    void Extract()
    {
        if (directory != null) return;
        directory = Path.Combine(Path.GetTempPath(), "LarpRadioSetup-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(directory);
        try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("SpotifyRadio.Payload"))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read))
                foreach (var name in Payload) {
                    var entry = zip.GetEntry(name) ?? zip.GetEntry(name.Replace('/', '\\'));
                    if (entry == null) throw new InvalidDataException("Missing setup component: " + name);
                    var file = Path.Combine(directory, name);
                    Directory.CreateDirectory(Path.GetDirectoryName(file));
                    using (var input = entry.Open())
                    using (var output = new FileStream(file, FileMode.CreateNew, FileAccess.Write))
                        input.CopyTo(output);
                }
        } catch { Dispose(); throw; }
    }

    static string Quote(string value)
    {
        return "\"" + Regex.Replace(value, "(\\\\*)(\"|$)", m =>
            m.Groups[1].Value + m.Groups[1].Value + (m.Groups[2].Value == "\"" ? "\\\"" : "")) + "\"";
    }

    public string Run(string action, string root, string game, Action<string> progress)
    {
        Extract();
        string script = Path.Combine(directory, "engine", "Install.mjs");
        var start = new ProcessStartInfo(Path.Combine(directory, "node.exe"),
            Quote(script) + " " + Quote(action) + " " + Quote(root) +
            (String.IsNullOrWhiteSpace(game) ? "" : " " + Quote(game))) {
            WorkingDirectory = Path.GetDirectoryName(script), UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        start.EnvironmentVariables.Remove("NODE_OPTIONS");
        start.EnvironmentVariables.Remove("NODE_PATH");
        var stdout = new StringBuilder();
        var stderr = new StringBuilder();
        using (var process = new Process {StartInfo = start}) {
            process.OutputDataReceived += (sender, e) => {
                if (e.Data == null) return;
                if (e.Data.StartsWith("@stage:", StringComparison.Ordinal)) {
                    if (progress != null) progress(e.Data.Substring(7));
                }
                else stdout.AppendLine(e.Data);
            };
            process.ErrorDataReceived += (sender, e) => { if (e.Data != null) stderr.AppendLine(e.Data); };
            process.Start();
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            process.WaitForExit();
            if (process.ExitCode != 0) throw new InvalidOperationException((stdout.ToString() + stderr).Trim());
        }
        return stdout.ToString().Trim();
    }

    // The editor: a local web page served by the bundled Node, shown in an app window. Runs until the page closes.
    public int RunEditor()
    {
        Extract();
        string script = Path.Combine(directory, "engine", "editor", "server.mjs");
        var start = new ProcessStartInfo(Path.Combine(directory, "node.exe"), Quote(script)) {
            WorkingDirectory = Path.GetDirectoryName(script), UseShellExecute = false, CreateNoWindow = true
        };
        start.EnvironmentVariables.Remove("NODE_OPTIONS");
        start.EnvironmentVariables.Remove("NODE_PATH");
        using (var process = Process.Start(start)) { process.WaitForExit(); return process.ExitCode; }
    }

    public static string Licenses()
    {
        using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("SpotifyRadio.Payload"))
        using (var zip = new ZipArchive(stream, ZipArchiveMode.Read)) {
            var text = new StringBuilder();
            foreach (string name in new[]{"engine/CREDITS.txt", "engine/LICENSE", "NODE-LICENSE.txt"}) {
                var entry = zip.GetEntry(name) ?? zip.GetEntry(name.Replace('/', '\\'));
                using (var reader = new StreamReader(entry.Open(), Encoding.UTF8))
                    text.AppendLine(name).AppendLine().AppendLine(reader.ReadToEnd()).AppendLine();
            }
            return text.ToString().Replace("\r\n", "\n").Replace("\n", "\r\n");
        }
    }

    public void Dispose()
    {
        if (directory == null) return;
        var folders = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var name in Payload) {
            var file = Path.Combine(directory, name);
            try { File.Delete(file); } catch (IOException) {}
            for (var folder = Path.GetDirectoryName(file); folder != directory; folder = Path.GetDirectoryName(folder))
                folders.Add(folder);
        }
        foreach (var folder in folders.OrderByDescending(value => value.Length).Concat(new[]{directory}))
            try { Directory.Delete(folder, false); } catch (IOException) {}
        directory = null;
    }
}

sealed class Layout
{
    public string root { get; set; }
    public string mods { get; set; }
    public string game { get; set; }
    public bool installed { get; set; }
    public bool viceHook { get; set; }
}

static class Native
{
    [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
    static extern int SetWindowTheme(IntPtr window, string app, string ids);
    [DllImport("dwmapi.dll")]
    static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

    // Dark scrollbars for a text box (Windows 10 1809 and later; ignored elsewhere).
    public static void DarkScroll(Control control)
    {
        try { SetWindowTheme(control.Handle, "DarkMode_Explorer", null); } catch { }
    }

    // Dark title bar. The caption, text and border colours apply on Windows 11 and are ignored on Windows 10.
    public static void DarkFrame(Form form, Color caption, Color text, Color border)
    {
        try {
            int on = 1;
            DwmSetWindowAttribute(form.Handle, 20, ref on, 4);
            DwmSetWindowAttribute(form.Handle, 19, ref on, 4);
            int value = caption.R | (caption.G << 8) | (caption.B << 16);
            DwmSetWindowAttribute(form.Handle, 35, ref value, 4);
            value = text.R | (text.G << 8) | (text.B << 16);
            DwmSetWindowAttribute(form.Handle, 36, ref value, 4);
            value = border.R | (border.G << 8) | (border.B << 16);
            DwmSetWindowAttribute(form.Handle, 34, ref value, 4);
        } catch { }
    }
}

static class Shapes
{
    public static GraphicsPath Rounded(Rectangle r, int radius)
    {
        var path = new GraphicsPath();
        int d = radius * 2;
        path.AddArc(r.X, r.Y, d, d, 180, 90);
        path.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        path.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        path.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }

    public static Color Mix(Color a, Color b, float t)
    {
        return Color.FromArgb((int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
    }

    public static bool Has(string family)
    {
        foreach (var f in FontFamily.Families) if (f.Name == family) return true;
        return false;
    }
}

sealed class RoundButton : Button
{
    bool hot, down;

    public RoundButton()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        FlatStyle = FlatStyle.Flat;
    }

    protected override void OnMouseEnter(EventArgs e) { hot = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { hot = down = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnMouseDown(MouseEventArgs e) { down = true; Invalidate(); base.OnMouseDown(e); }
    protected override void OnMouseUp(MouseEventArgs e) { down = false; Invalidate(); base.OnMouseUp(e); }
    protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
    protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
    protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent != null ? Parent.BackColor : SystemColors.Control);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Color fill = BackColor;
        if (Enabled && down) fill = Shapes.Mix(fill, Color.Black, 0.18f);
        else if (Enabled && hot) fill = Shapes.Mix(fill, Color.White, 0.10f);
        Color text = Enabled ? ForeColor : Shapes.Mix(ForeColor, fill, 0.45f);
        var rect = new Rectangle(0, 0, Width - 1, Height - 1);
        using (var path = Shapes.Rounded(rect, 9))
        using (var brush = new SolidBrush(fill))
        using (var pen = new Pen(FlatAppearance.BorderColor)) {
            g.FillPath(brush, path);
            g.DrawPath(pen, path);
        }
        if (Focused && ShowFocusCues) {
            using (var path = Shapes.Rounded(new Rectangle(2, 2, Width - 5, Height - 5), 7))
            using (var pen = new Pen(Color.FromArgb(235, 235, 235), 2)) g.DrawPath(pen, path);
        }
        TextRenderer.DrawText(g, Text, Font, ClientRectangle, text,
            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine |
            TextFormatFlags.NoPrefix | TextFormatFlags.EndEllipsis);
    }
}

sealed class RoundPanel : Panel
{
    public Color Fill = Color.Black, Line = Color.Gray;
    public int Radius = 10;

    public RoundPanel()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        e.Graphics.Clear(Parent != null ? Parent.BackColor : BackColor);
        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
        using (var path = Shapes.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), Radius))
        using (var brush = new SolidBrush(Fill))
        using (var pen = new Pen(Line)) {
            e.Graphics.FillPath(brush, path);
            e.Graphics.DrawPath(pen, path);
        }
    }
}

// A tuner scale. The needle rests where the install is (not found, found, installed) and sweeps while setup works.
sealed class Dial : Control
{
    readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
    float pos = 0.14f, rest = 0.14f;
    bool running;
    double phase;
    public Color Needle = Color.FromArgb(30, 215, 96), Ticks = Color.FromArgb(70, 80, 72);

    public Dial()
    {
        SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                 ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        timer.Interval = 16;
        timer.Tick += (sender, e) => Step();
    }

    public float Rest { get { return rest; } set { rest = value; Wake(); } }
    public bool Running { get { return running; } set { running = value; Wake(); } }
    void Wake() { if (!timer.Enabled) timer.Start(); }

    void Step()
    {
        float target;
        if (running) { phase += 0.045; target = 0.5f + 0.42f * (float)Math.Sin(phase); }
        else target = rest;
        pos += (target - pos) * 0.12f;
        if (!running && Math.Abs(target - pos) < 0.0015f) { pos = target; timer.Stop(); }
        Invalidate();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) timer.Dispose();
        base.Dispose(disposing);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent != null ? Parent.BackColor : BackColor);
        float s = g.DpiX / 96f;
        int step = Math.Max(5, (int)(7 * s)), baseline = Height - (int)(5 * s);
        float needle = 2 + pos * (Width - 5);
        for (int i = 0, x = (int)(3 * s); x < Width - 2; ++i, x += step) {
            int h = (int)((i % 5 == 0 ? 14 : 7) * s);
            float near = Math.Max(0f, 1f - Math.Abs(x - needle) / (70f * s));
            Color tick = Shapes.Mix(Ticks, Needle, near * 0.85f);
            using (var pen = new Pen(tick)) g.DrawLine(pen, x, baseline, x, baseline - h);
        }
        using (var pen = new Pen(Shapes.Mix(Ticks, Parent != null ? Parent.BackColor : BackColor, 0.35f)))
            g.DrawLine(pen, 0, baseline + 1, Width, baseline + 1);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        foreach (var layer in new[]{new[]{9f, 28f}, new[]{5f, 70f}, new[]{2f, 255f}}) {
            using (var pen = new Pen(Color.FromArgb((int)layer[1], Needle), layer[0] * s / 2f))
                g.DrawLine(pen, needle, 2 * s, needle, baseline + 3 * s);
        }
    }
}

sealed class Setup : Form
{
    static readonly Color Background = Color.FromArgb(13, 16, 14);
    static readonly Color Panel2 = Color.FromArgb(20, 24, 21);
    static readonly Color Card = Color.FromArgb(29, 34, 30);
    static readonly Color Border = Color.FromArgb(46, 54, 48);
    static readonly Color Foreground = Color.FromArgb(238, 243, 238);
    static readonly Color Muted = Color.FromArgb(150, 160, 152);
    static readonly Color Green = Color.FromArgb(30, 215, 96);
    static readonly Color Warning = Color.FromArgb(255, 184, 107);
    static readonly string Sans = Shapes.Has("Segoe UI Variable Text") ? "Segoe UI Variable Text" : "Segoe UI";
    static readonly string Display = Shapes.Has("Segoe UI Variable Display") ? "Segoe UI Variable Display" : "Segoe UI Semibold";
    readonly Engine engine = new Engine();
    readonly ComboBox language = new ComboBox();
    readonly TextBox root = new TextBox(), game = new TextBox(), details = new TextBox();
    readonly Label subtitle = new Label(), rootLabel = new Label(), gameLabel = new Label(),
        state = new Label(), audioTitle = new Label(), audioGuide = new Label(), status = new Label();
    readonly Button browse = new RoundButton(), browseGame = new RoundButton(), detect = new RoundButton(),
        install = new RoundButton(), update = new RoundButton(), uninstall = new RoundButton(),
        mixer = new RoundButton(), confirm = new RoundButton(), verify = new RoundButton(), setupAudio = new RoundButton(),
        diagnose = new RoundButton();
    readonly Dial progress = new Dial();
    readonly LinkLabel legal = new LinkLabel();
    readonly System.Windows.Forms.Timer refresh = new System.Windows.Forms.Timer();
    Layout layout;
    bool busy, changing, spanish, manualGame;
    Dictionary<string, object> lastPreview;

    string T(string en, string es) { return spanish ? es : en; }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        Native.DarkFrame(this, Background, Foreground, Border);
    }

    public Setup()
    {
        Text = "ViceWave Setup"; try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(900, 740);
        MinimumSize = new Size(820, 700);
        BackColor = Background;
        ForeColor = Foreground;
        Font = new Font(Sans, 10);
        DoubleBuffered = true;
        BuildInterface();
        language.SelectedIndex = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "es" ? 1 : 0;
        Translate();
        refresh.Interval = 450;
        refresh.Tick += async (sender, e) => { refresh.Stop(); await Inspect(false); };
        root.TextChanged += (sender, e) => {
            if (changing) return;
            layout = null; manualGame = false; game.Clear(); UpdateButtons();
            refresh.Stop(); refresh.Start();
        };
        game.TextChanged += (sender, e) => { if (!changing) manualGame = true; };
        Shown += async (sender, e) => await Detect();
        FormClosing += (sender, e) => {
            if (busy) {
                e.Cancel = true;
                status.Text = T("Wait for the current operation to finish.", "Espera a que termine la operación en curso.");
            }
        };
        FormClosed += (sender, e) => engine.Dispose();
    }

    Label Caption(Label label, string text, float size, Color color)
    {
        label.Text = text;
        label.ForeColor = color;
        label.Font = new Font(Sans, size);
        label.Dock = DockStyle.Fill;
        label.TextAlign = ContentAlignment.MiddleLeft;
        return label;
    }

    void Style(Button button, bool primary)
    {
        button.AutoSize = true;
        button.Padding = new Padding(14, 1, 14, 1);
        button.Height = 38;
        button.Margin = new Padding(0, 5, 8, 5);
        button.Font = new Font(Sans, 9.5f);
        button.FlatStyle = FlatStyle.Flat;
        button.FlatAppearance.BorderColor = primary ? Green : Border;
        button.BackColor = primary ? Green : Card;
        button.ForeColor = primary ? Background : Foreground;
        button.UseVisualStyleBackColor = false;
        button.Cursor = Cursors.Hand;
    }

    // A rounded shell around a text box, so the field matches the buttons.
    Control Wrap(TextBox box)
    {
        box.BorderStyle = BorderStyle.None;
        box.BackColor = Panel2;
        box.ForeColor = Foreground;
        box.Dock = DockStyle.Fill;
        box.Margin = Padding.Empty;
        var shell = new RoundPanel {
            Fill = Panel2, Line = Border, Radius = 9, Dock = DockStyle.Fill,
            Margin = new Padding(0, 4, box.Multiline ? 0 : 10, 4),
            Padding = box.Multiline ? new Padding(14, 10, 8, 10) : new Padding(14, 11, 14, 3),
        };
        shell.Controls.Add(box);
        return shell;
    }

    static TableLayoutPanel Table(int columns)
    {
        return new TableLayoutPanel {ColumnCount = columns, Dock = DockStyle.Fill, Margin = Padding.Empty};
    }

    // A single-row table whose row fills its band, so docked children get the full height.
    static TableLayoutPanel Band(int columns)
    {
        var table = Table(columns);
        table.RowCount = 1;
        table.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        return table;
    }

    static FlowLayoutPanel Row(params Control[] controls)
    {
        var row = new FlowLayoutPanel {Dock = DockStyle.Fill, Margin = Padding.Empty, WrapContents = false};
        row.Controls.AddRange(controls);
        return row;
    }

    static void Add(TableLayoutPanel panel, Control control, int height)
    {
        int row = panel.RowCount++;
        panel.RowStyles.Add(height == 0 ? new RowStyle(SizeType.Percent, 100) : new RowStyle(SizeType.Absolute, height));
        panel.Controls.Add(control, 0, row);
    }

    void BuildInterface()
    {
        var body = Table(1);
        body.Padding = new Padding(34, 24, 34, 12);
        Controls.Add(body);

        var header = Band(3);
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 62));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        header.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 132));
        var logo = new PictureBox {Dock = DockStyle.Fill, SizeMode = PictureBoxSizeMode.Zoom, Margin = new Padding(0, 4, 14, 4)};
        try {
            using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("LarpRadio.Logo"))
            using (var raw = new Bitmap(stream)) logo.Image = new Bitmap(raw);
        } catch { }
        header.Controls.Add(logo, 0, 0);
        var title = Caption(new Label(), "ViceWave", 24, Foreground);
        title.Font = new Font(Display, 24, FontStyle.Bold);
        header.Controls.Add(title, 1, 0);
        language.DropDownStyle = ComboBoxStyle.DropDownList;
        language.Items.AddRange(new object[]{"English", "Espa\u00f1ol"});
        language.Dock = DockStyle.Top;
        language.Margin = new Padding(0, 16, 0, 0);
        language.BackColor = Card;
        language.ForeColor = Foreground;
        language.DrawMode = DrawMode.OwnerDrawFixed;
        language.DrawItem += (sender, e) => {
            bool selected = (e.State & DrawItemState.Selected) == DrawItemState.Selected;
            using (var brush = new SolidBrush(selected ? Border : Card)) e.Graphics.FillRectangle(brush, e.Bounds);
            if (e.Index >= 0) TextRenderer.DrawText(e.Graphics, language.Items[e.Index].ToString(), language.Font,
                e.Bounds, Foreground, TextFormatFlags.Left | TextFormatFlags.VerticalCenter);
            e.DrawFocusRectangle();
        };
        language.SelectedIndexChanged += (sender, e) => { spanish = language.SelectedIndex == 1; Translate(); };
        header.Controls.Add(language, 2, 0);
        Add(body, header, 64);
        progress.Dock = DockStyle.Fill;
        progress.Margin = new Padding(0, 6, 0, 4);
        progress.Needle = Green;
        Add(body, progress, 30);

        Add(body, Caption(rootLabel, "", 10, Foreground), 28);
        foreach (var button in new[]{browse, browseGame, detect, update, uninstall, mixer, confirm, verify, setupAudio, diagnose}) Style(button, false);
        Style(install, true);

        var pathRow = Band(2);
        pathRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        pathRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        pathRow.Controls.Add(Wrap(root), 0, 0);
        var pathButtons = Row(browse, detect);
        pathButtons.AutoSize = true;
        pathRow.Controls.Add(pathButtons, 1, 0);
        Add(body, pathRow, 50);

        Add(body, Caption(gameLabel, "", 9.5f, Muted), 28);
        var gameRow = Band(2);
        gameRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        gameRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        gameRow.Controls.Add(Wrap(game), 0, 0);
        gameRow.Controls.Add(browseGame, 1, 0);
        Add(body, gameRow, 50);
        Add(body, Caption(state, "", 10, Muted), 34);
        Add(body, Row(install, update, uninstall), 50);

        var audioPanel = new RoundPanel {
            Fill = Panel2, Line = Border, Radius = 12, Dock = DockStyle.Fill,
            Margin = new Padding(0, 8, 0, 6), Padding = new Padding(20, 12, 20, 8),
        };
        var audio = Table(1);
        audio.BackColor = Panel2;
        Add(audio, Caption(audioTitle, "", 11, Foreground), 30);
        audioTitle.Font = new Font(Sans, 11, FontStyle.Bold);
        Add(audio, Caption(audioGuide, "", 9.5f, Muted), 62);
        Add(audio, Row(setupAudio, mixer, confirm, verify, diagnose), 48);
        audioPanel.Controls.Add(audio);
        Add(body, audioPanel, 184);

        Add(body, Caption(status, "", 10, Green), 36);
        details.ReadOnly = true;
        details.Multiline = true;
        details.ScrollBars = ScrollBars.Vertical;
        details.AccessibleName = "Details / Detalles";
        details.ForeColor = Muted;
        details.HandleCreated += (sender, e) => Native.DarkScroll(details);
        var detailShell = Wrap(details);
        details.ForeColor = Muted;
        Add(body, detailShell, 0);

        var footer = Band(2);
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        footer.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        Caption(subtitle, "", 8.5f, Muted);
        footer.Controls.Add(subtitle, 0, 0);
        legal.AutoSize = true;
        legal.Anchor = AnchorStyles.Right;
        legal.Font = new Font(Sans, 8.5f);
        legal.LinkColor = Muted;
        legal.ActiveLinkColor = Green;
        legal.LinkBehavior = LinkBehavior.HoverUnderline;
        legal.LinkClicked += (sender, e) => ShowLicenses();
        footer.Controls.Add(legal, 1, 0);
        Add(body, footer, 28);

        browse.Click += async (sender, e) => {
            var selected = Browse(root.Text);
            if (selected == null) return;
            SetRoot(selected);
            await Inspect(true);
        };
        browseGame.Click += (sender, e) => { var chosen = Browse(game.Text); if (chosen != null) game.Text = chosen; };
        detect.Click += async (sender, e) => await Detect();
        install.Click += async (sender, e) => await Operate("install");
        update.Click += async (sender, e) => await Operate("update");
        uninstall.Click += async (sender, e) => await Operate("uninstall");
        mixer.Click += (sender, e) => {
            try { Process.Start("ms-settings:apps-volume"); }
            catch (Exception error) { ShowError(error); }
        };
        confirm.Click += async (sender, e) => await Operate("audio");
        verify.Click += async (sender, e) => await Operate("verify-audio");
        setupAudio.Click += async (sender, e) => await ScanAudio();
        diagnose.Click += async (sender, e) => await ExportDiagnostics();
    }

    void Translate()
    {
        subtitle.Text = T("ViceWave 1.0. Based on Spotify Radio by Alex Guale Muñoz.", "ViceWave 1.0. Basado en Spotify Radio de Alex Guale Muñoz.");
        rootLabel.Text = T("LARP folder", "Carpeta de LARP");
        root.AccessibleName = rootLabel.Text;
        gameLabel.Text = T("Game folder (optional, LARP usually knows it)", "Carpeta del juego (opcional, LARP suele conocerla)");
        game.AccessibleName = gameLabel.Text;
        browse.Text = browseGame.Text = T("Browse…", "Examinar…");
        detect.Text = T("Detect", "Detectar");
        install.Text = T("Install", "Instalar");
        update.Text = T("Update", "Actualizar");
        uninstall.Text = T("Uninstall", "Desinstalar");
        audioTitle.Text = T("Audio setup", "Configuración de audio");
        audioGuide.Text = T(
            "Close LARP and play a song in Spotify or Spotifast. In the volume mixer, move only that app to a muted output you are not listening to, and keep LARP on your usual one. Then confirm and listen to the short test.",
            "Cierra LARP y reproduce una canción en Spotify o Spotifast. En el mezclador de volumen, mueve solo esa app a una salida silenciada que no estés escuchando y deja LARP en la habitual. Luego confirma y escucha la prueba breve.");
        setupAudio.Text = T("Set up audio", "Configurar audio");
        mixer.Text = T("Open volume mixer", "Abrir mezclador");
        confirm.Text = T("Confirm and test", "Confirmar y probar");
        verify.Text = T("Test again", "Repetir prueba");
        diagnose.Text = T("Diagnostics", "Diagnosticar");
        legal.Text = T("Licenses", "Licencias");
        status.Text = layout == null
            ? T("Choose your LARP folder to begin.", "Elige la carpeta de LARP para comenzar.")
            : T("Installation detected.", "Instalación detectada.");
        UpdateButtons();
    }

    void UpdateButtons()
    {
        root.Enabled = browse.Enabled = detect.Enabled =
            language.Enabled = mixer.Enabled = !busy;
        game.Enabled = browseGame.Enabled = !busy && (layout == null || !layout.installed);
        bool ready = !busy && layout != null;
        progress.Rest = layout == null ? 0.14f : (layout.installed ? 0.72f : 0.42f);
        install.Enabled = ready && !layout.installed && layout.viceHook;
        update.Enabled = ready && layout.installed && layout.viceHook;
        uninstall.Enabled = confirm.Enabled = verify.Enabled = ready && layout.installed;
        setupAudio.Enabled = diagnose.Enabled = ready;
        foreach (var button in new[]{install, update}) {
            button.BackColor = button.Enabled ? Green : Card;
            button.ForeColor = button.Enabled ? Background : Muted;
            button.FlatAppearance.BorderColor = button.Enabled ? Green : Border;
        }
        if (layout == null) {
            state.Text = "\u25CF  " + T("Select the folder that contains LARP or its bin folder.",
                           "Selecciona la carpeta que contiene LARP o su carpeta bin.");
            state.ForeColor = Muted;
            return;
        }
        state.ForeColor = layout.viceHook ? Green : Warning;
        var folder = Same(layout.mods, Path.Combine(layout.root, "bin", "mods")) ? Path.Combine("bin", "mods") : "mods";
        state.Text = "\u25CF  " +
            (layout.viceHook ? T("ViceHook found", "ViceHook detectado") : T("ViceHook missing", "Falta ViceHook")) + ", " +
            (layout.installed ? T("ViceWave installed", "ViceWave instalado")
                              : T("ViceWave not installed", "ViceWave sin instalar")) + "  (" + folder + ")";
    }

    static bool Same(string left, string right) { return String.Equals(left, right, StringComparison.OrdinalIgnoreCase); }

    string Browse(string current)
    {
        using (var dialog = new FolderBrowserDialog {
            ShowNewFolderButton = false,
            Description = T("Choose an existing folder.", "Elige una carpeta existente.")
        }) {
            if (Directory.Exists(current)) dialog.SelectedPath = current;
            return dialog.ShowDialog(this) == DialogResult.OK ? dialog.SelectedPath : null;
        }
    }

    void SetRoot(string folder)
    {
        refresh.Stop();
        changing = true;
        root.Text = folder;
        game.Clear();
        changing = false;
        manualGame = false;
        layout = null;
        lastPreview = null;
    }

    static string FindRoot(string input)
    {
        if (String.IsNullOrWhiteSpace(input) || !Directory.Exists(input)) return null;
        var folder = new DirectoryInfo(input);
        if (Same(folder.Name, "mods") && folder.Parent != null) folder = folder.Parent;
        if (Same(folder.Name, "bin") && folder.Parent != null && File.Exists(Path.Combine(folder.FullName, "larp.exe")))
            folder = folder.Parent;
        return File.Exists(Path.Combine(folder.FullName, "larp.exe")) ||
               File.Exists(Path.Combine(folder.FullName, "bin", "larp.exe")) ? folder.FullName : null;
    }

    static void ReadRegisteredRoots(List<string> candidates)
    {
        foreach (var hive in new[]{Registry.CurrentUser, Registry.LocalMachine})
            try {
                using (var uninstall = hive.OpenSubKey(@"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall")) {
                    if (uninstall == null) continue;
                    foreach (string name in uninstall.GetSubKeyNames())
                        using (var entry = uninstall.OpenSubKey(name)) {
                            if (entry == null) continue;
                            var title = entry.GetValue("DisplayName") as string;
                            if (Same(title, "LARP") || (title != null && title.StartsWith("LarpCity", StringComparison.OrdinalIgnoreCase)))
                                candidates.Add(entry.GetValue("InstallLocation") as string);
                        }
                }
            } catch (System.Security.SecurityException) {} catch (UnauthorizedAccessException) {}
    }

    static string[] FindInstallations()
    {
        var candidates = new List<string>();
        foreach (var process in Process.GetProcessesByName("larp"))
            using (process) {
                try { candidates.Add(Path.GetDirectoryName(process.MainModule.FileName)); }
                catch (System.ComponentModel.Win32Exception) {} catch (InvalidOperationException) {}
            }
        foreach (var start in new[]{Environment.CurrentDirectory, AppDomain.CurrentDomain.BaseDirectory}) {
            var parent = new DirectoryInfo(start);
            for (int level = 0; parent != null && level < 4; ++level, parent = parent.Parent)
                candidates.Add(parent.FullName);
        }
        ReadRegisteredRoots(candidates);
        string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        var places = new List<string> {
            Path.Combine(home, "Downloads"), Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData)
        };
        foreach (var drive in DriveInfo.GetDrives())
            if (drive.DriveType == DriveType.Fixed) places.Add(Path.Combine(drive.Name, "Games"));
        foreach (var place in places.Where(Directory.Exists))
            try { candidates.AddRange(Directory.EnumerateDirectories(place, "Larp*").Take(40)); }
            catch (IOException) {} catch (UnauthorizedAccessException) {}
        return candidates.Select(FindRoot).Where(value => value != null).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
    }

    async Task Detect()
    {
        if (busy) return;
        Begin(T("Looking for LARP…", "Buscando LARP…"));
        try {
            var found = await Task.Run((Func<string[]>)FindInstallations);
            if (found.Length == 1) SetRoot(found[0]);
            else if (found.Length > 1) {
                string chosen = ChooseInstallation(found);
                if (chosen != null) SetRoot(chosen);
            } else {
                status.Text = T("LARP was not detected. Select its folder using Browse.", "No se detectó LARP. Selecciona su carpeta con Examinar.");
                return;
            }
            await LoadLayout();
        } catch (Exception error) { ShowError(error); }
        finally { End(); }
    }

    string ChooseInstallation(string[] found)
    {
        using (var dialog = new Form { Text = rootLabel.Text, StartPosition = FormStartPosition.CenterParent,
                ClientSize = new Size(620, 200), BackColor = Background, ForeColor = Foreground, Font = Font,
                MinimizeBox = false, MaximizeBox = false, FormBorderStyle = FormBorderStyle.FixedDialog }) {
            var list = new ListBox {Dock = DockStyle.Fill, BackColor = Card, ForeColor = Foreground};
            list.Items.AddRange(found);
            list.SelectedIndex = 0;
            var accept = new Button {Text = T("Select", "Elegir"), DialogResult = DialogResult.OK, Dock = DockStyle.Bottom};
            Style(accept, true);
            dialog.Controls.Add(list);
            dialog.Controls.Add(accept);
            dialog.AcceptButton = accept;
            return dialog.ShowDialog(this) == DialogResult.OK ? list.SelectedItem as string : null;
        }
    }

    void ShowLicenses()
    {
        using (var dialog = new Form {Text = legal.Text, StartPosition = FormStartPosition.CenterParent,
                ClientSize = new Size(640, 460), BackColor = Panel2, ForeColor = Foreground, Padding = new Padding(16),
                MinimizeBox = false, MaximizeBox = false}) {
            var text = new TextBox {Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical};
            text.Dock = DockStyle.Fill;
            text.BorderStyle = BorderStyle.None;
            text.BackColor = Panel2;
            text.ForeColor = Foreground;
            text.Font = new Font(Sans, 9.5f);
            text.Text = Engine.Licenses();
            text.HandleCreated += (sender, e) => Native.DarkScroll(text);
            Native.DarkFrame(dialog, Panel2, Foreground, Border);
            dialog.Controls.Add(text);
            dialog.ShowDialog(this);
        }
    }

    void Begin(string message)
    {
        busy = true;
        status.ForeColor = Green;
        status.Text = message;
        details.Clear();
        progress.Running = true;
        UpdateButtons();
    }

    void End()
    {
        busy = false;
        progress.Running = false;
        UpdateButtons();
    }

    async Task Inspect(bool showInvalid)
    {
        if (busy) return;
        var selected = FindRoot(root.Text.Trim());
        if (selected == null) {
            if (showInvalid) ShowError(new InvalidOperationException("LARP executable was not found."));
            return;
        }
        Begin(T("Checking the installation…", "Comprobando la instalación…"));
        try { await LoadLayout(); }
        catch (Exception error) { ShowError(error); }
        finally { End(); }
    }

    async Task LoadLayout(bool report = true)
    {
        string selected = FindRoot(root.Text.Trim());
        if (selected == null) throw new InvalidOperationException("LARP executable was not found.");
        string result = await Task.Run(() => engine.Run("status", selected, null, stage => {}));
        layout = new JavaScriptSerializer().Deserialize<Layout>(result);
        changing = true;
        root.Text = layout.root;
        if (layout.installed || !manualGame) game.Text = layout.game ?? "";
        changing = false;
        if (report) status.Text = layout.viceHook
            ? T("Installation detected.", "Instalación detectada.")
            : T("Install ViceHook before installing or updating the mod.", "Instala ViceHook antes de instalar o actualizar el mod.");
    }

    async Task Operate(string action)
    {
        if (busy || layout == null) return;
        if (action == "uninstall" && MessageBox.Show(this,
            T("Remove ViceWave and restore the original game resources?", "¿Desinstalar ViceWave y restaurar los recursos originales?"),
            uninstall.Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;
        if (action == "audio" && MessageBox.Show(this,
            T("Confirm only if Spotify is playing on a separate output that you cannot physically hear.",
              "Confirma solo si Spotify está reproduciendo en una salida separada que no se escucha físicamente."),
            confirm.Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;
        string selected = layout.root;
        string gameFolder = action == "install" ? game.Text.Trim() : null;
        Begin(T("Preparing…", "Preparando…"));
        bool previewStarted = action == "verify-audio";
        if (action == "audio" || previewStarted) lastPreview = null;
        try {
            string result = await Task.Run(() => engine.Run(action, selected, gameFolder,
                stage => BeginInvoke((Action)(() => ShowStage(stage)))));
            if (action == "audio") {
                previewStarted = true;
                result += Environment.NewLine + await Task.Run(() => engine.Run(
                    "verify-audio", selected, null, stage => BeginInvoke((Action)(() => ShowStage(stage)))));
            }
            details.Text = result;
            await LoadLayout(false);
            switch (action) {
                case "install": status.Text = T("Installed. Configure Spotify audio before opening LARP.", "Instalado. Configura el audio de Spotify antes de abrir LARP."); break;
                case "update": status.Text = T("Updated. Your configuration was preserved.", "Actualizado. Se conservó tu configuración."); break;
                case "uninstall": status.Text = T("Uninstalled. Original game resources were restored.", "Desinstalado. Se restauraron los recursos originales."); break;
                default:
                    RememberPreview(result);
                    bool heard = MessageBox.Show(this,
                        T("Did you hear your Spotify song through your usual speakers or headphones?",
                          "¿Oíste tu canción de Spotify por tus altavoces o auriculares habituales?"),
                        verify.Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes;
                    if (lastPreview != null) lastPreview["heard"] = heard;
                    status.ForeColor = heard ? Green : Warning;
                    status.Text = heard ? T("Audio test passed. You can open LARP.", "Prueba de audio superada. Ya puedes abrir LARP.")
                                        : T("Check headphone or speaker volume and repeat the test.", "Revisa el volumen de tus auriculares o altavoces y repite la prueba.");
                    break;
            }
        } catch (Exception error) {
            if (previewStarted) RememberPreview(error.Message);
            ShowError(error);
        }
        finally { End(); }
    }

    static MatchCollection AudioResults(string value) {
        return Regex.Matches(value, @"(?m)^AudioCheck status=([0-9]{1,3}) hr=([0-9A-Fa-f]{8}) played=([0-9]{1,16})\s*$");
    }

    void RememberPreview(string value) {
        var results = AudioResults(value);
        if (results.Count == 0) return;
        var result = results[results.Count - 1];
        lastPreview = new Dictionary<string, object> {
            {"status", Int32.Parse(result.Groups[1].Value, CultureInfo.InvariantCulture)},
            {"hresult", result.Groups[2].Value},
            {"samplesPlayed", Int64.Parse(result.Groups[3].Value, CultureInfo.InvariantCulture)},
        };
    }

    string AudioAdvice(int code)
    {
        switch (code) {
            case 0: return T("Spotify is using the confirmed output. Run the playback test.", "Spotify usa la salida confirmada. Ejecuta la prueba de reproducción.");
            case 20: return T("Connect your usual speakers or headphones and select them in Windows Sound settings.", "Conecta tus altavoces o auriculares y selecciónalos como salida en Windows.");
            case 21: return T("Windows audio could not be inspected. Check that your outputs are connected and rescan.", "No se pudo consultar el audio de Windows. Comprueba las conexiones y vuelve a detectar.");
            case 22: return T("Open Spotify desktop and play a song on This computer.", "Abre Spotify de escritorio y reproduce una canción en Este equipo.");
            case 23: return T("Play a song on This computer and make sure Spotify is not paused.", "Reproduce una canción en Este equipo y comprueba que Spotify no esté en pausa.");
            case 24: return T("Assign only Spotify to an alternate output in the mixer, then scan again.", "Asigna solo Spotify a una salida alternativa en el mezclador y vuelve a detectar.");
            case 25: return T("Verify the alternate output is physically silent, then choose Confirm and test.", "Comprueba que la salida alternativa no se oiga físicamente y pulsa Confirmar y probar.");
            case 26: return T("Keep Spotify on one silent alternate output and confirm it again.", "Deja Spotify en una sola salida alternativa silenciosa y vuelve a confirmarla.");
            case 28: return T("Connect a separate silent output before setting up ViceWave.", "Conecta una salida alternativa silenciosa antes de configurar ViceWave.");
            case 30: return T("Spotify capture failed. Check playback, Windows audio support and export diagnostics if it persists.", "Falló la captura de Spotify. Comprueba la reproducción y el audio de Windows. Si persiste, exporta un diagnóstico.");
            case 31: return T("The playback device failed. Select your usual Windows output and retry.", "Falló la salida de reproducción. Selecciona tu salida habitual de Windows y reintenta.");
            case 32: return T("The audio route changed during the test. Rescan and repeat setup.", "La ruta de audio cambió durante la prueba. Vuelve a detectarla y configurar el audio.");
            case 33: return T("Spotify was detected but capture was silent. Play a song and check Spotify's volume.", "Spotify se detectó, pero la captura fue silenciosa. Reproduce una canción y revisa su volumen.");
            case 34: return T("Spotify was captured, but Windows did not play the test. Check the main output.", "Se capturó Spotify, pero Windows no reprodujo la prueba. Revisa la salida principal.");
            default: return T("Audio check failed. See the details or export a diagnostic report.", "Falló la comprobación de audio. Revisa los detalles o exporta un diagnóstico.");
        }
    }

    async Task ScanAudio()
    {
        if (busy || layout == null) return;
        string selected = layout.root;
        Begin(T("Detecting Spotify and Windows outputs…", "Detectando Spotify y las salidas de Windows…"));
        try {
            string result = await Task.Run(() => engine.Run("scan-audio", selected, null, null));
            var summary = new List<string>();
            foreach (var line in result.Split(new[]{'\n'}, StringSplitOptions.RemoveEmptyEntries)) {
                string[] device = line.TrimEnd('\r').Split(new[]{'\t'}, 4);
                if (device.Length != 4 || device[0] != "Device") continue;
                string role = device[1] == "main" ? T("Windows main output", "Salida principal de Windows")
                    : device[1] == "output" ? T("Mod playback output", "Salida del mod")
                    : device[1] == "alternate" ? T("Possible alternate", "Posible alternativa")
                    : T("Reserved by Windows", "Reservada por Windows");
                summary.Add(role + " · " + device[3] +
                    (device[2] == "1" ? T(" [Spotify is using this]", " [Spotify usa esta salida]") : ""));
            }
            bool running = result.Contains("Route spotify=1 ");
            summary.Insert(0, running ? T("Spotify desktop is open.", "Spotify de escritorio está abierto.")
                                       : T("Spotify desktop is not detected.", "Spotify de escritorio no está detectado."));
            details.Lines = summary.ToArray();
            var checks = AudioResults(result);
            int code = checks.Count == 0 ? 21 : Int32.Parse(checks[checks.Count-1].Groups[1].Value, CultureInfo.InvariantCulture);
            status.ForeColor = code == 0 ? Green : Warning;
            status.Text = AudioAdvice(code);
        } catch (Exception error) { ShowError(error); }
        finally { End(); }
    }

    async Task ExportDiagnostics()
    {
        if (busy || layout == null) return;
        using (var dialog = new SaveFileDialog {
            Title = T("Save privacy-filtered diagnostics", "Guardar diagnóstico sin datos personales"),
            Filter = "JSON (*.json)|*.json", FileName = "SpotifyRadio-diagnostics.json",
            RestoreDirectory = true
        }) {
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
            string selected = layout.root;
            Begin(T("Collecting diagnostic signals…", "Recopilando señales de diagnóstico…"));
            try {
                string report = await Task.Run(() => engine.Run("diagnose", selected, null, null));
                // Node emits an allowlisted report. Add only the numeric outcome of this window's test.
                if (lastPreview != null)
                    report = report.TrimEnd().TrimEnd('}') + ",\n  \"setupPlayback\": " +
                        new JavaScriptSerializer().Serialize(lastPreview) + "\n}\n";
                new JavaScriptSerializer().DeserializeObject(report);
                File.WriteAllText(dialog.FileName, report, new UTF8Encoding(false));
                status.Text = T("Diagnostic report saved. You can share the JSON file.", "Diagnóstico guardado. Puedes compartir el archivo JSON.");
                details.Text = T("The report contains technical status and counters only.", "El informe contiene solo estados técnicos y contadores.");
            } catch (Exception error) { ShowError(error); }
            finally { End(); }
        }
    }

    void ShowStage(string stage)
    {
        switch (stage) {
            case "checks": status.Text = T("Checking files and backups…", "Verificando archivos y respaldos…"); break;
            case "resources": status.Text = T("Preparing game resource copies…", "Preparando copias de los recursos…"); break;
            case "files": status.Text = T("Updating mod files…", "Actualizando los archivos del mod…"); break;
            case "restore": status.Text = T("Restoring the originals…", "Restaurando los originales…"); break;
            case "audio": status.Text = T("Checking Spotify output…", "Comprobando la salida de Spotify…"); break;
        }
    }

    void ShowError(Exception error)
    {
        details.Text = error.Message;
        status.ForeColor = Warning;
        string message = error.Message;
        var checks = AudioResults(message);
        if (checks.Count > 0) status.Text = AudioAdvice(Int32.Parse(checks[checks.Count-1].Groups[1].Value, CultureInfo.InvariantCulture));
        else if (message.Contains("Close LARP")) status.Text = T("Close LARP and its helpers, then retry. You can leave Spotify open.", "Cierra LARP y sus auxiliares. Puedes dejar Spotify abierto.");
        else if (message.Contains("output") || message.Contains("Audio route")) status.Text = T("Spotify output could not be verified. Check the mixer and try again.", "No se pudo verificar la salida de Spotify. Revisa el mezclador y vuelve a intentar.");
        else if (message.Contains("Unsupported") || message.Contains("Original backup") || message.Contains("resource"))
            status.Text = T("The game resources or backups did not pass verification. See details.", "Los recursos del juego o sus respaldos no pasaron la verificación. Revisa los detalles.");
        else if (message.Contains("ViceHook.dll")) status.Text = T("ViceHook is missing from the selected mods folder.", "Falta ViceHook en la carpeta de mods seleccionada.");
        else if (message.Contains("LARP executable")) status.Text = T("Select the LARP root containing larp.exe or bin.", "Selecciona la raíz de LARP que contiene larp.exe o bin.");
        else if (message.Contains("game-dir.txt")) status.Text = T("Select the game folder and try again.", "Selecciona la carpeta del juego y vuelve a intentar.");
        else status.Text = T("The operation could not finish. See details below.", "La operación no se completó. Consulta los detalles.");
    }

    static int SelfTest()
    {
        using (var driver = new Engine()) {
            string path = Path.Combine(Path.GetTempPath(), "Spotify setup test " + Guid.NewGuid().ToString("N"));
            var bin = Path.Combine(path, "bin");
            var mods = Path.Combine(bin, "mods");
            Directory.CreateDirectory(mods);
            try {
                File.WriteAllText(Path.Combine(bin, "larp.exe"), "");
                File.WriteAllText(Path.Combine(mods, "ViceHook.dll"), "");
                if (!Same(FindRoot(mods), path) || !Same(FindRoot(bin), path)) return 11;
                var result = new JavaScriptSerializer().Deserialize<Layout>(driver.Run("status", path, null, stage => {}));
                if (!Same(result.root, path) || !Same(result.mods, mods) || result.installed || !result.viceHook) return 12;
            } finally {
                File.Delete(Path.Combine(mods, "ViceHook.dll"));
                File.Delete(Path.Combine(bin, "larp.exe"));
                Directory.Delete(mods);
                Directory.Delete(bin);
                Directory.Delete(path);
            }
        }
        return 0;
    }

    [STAThread]
    public static int Main(string[] args)
    {
        if (args.Length == 1 && args[0] == "--self-test") {
            try { return SelfTest(); } catch (Exception error) {
                Console.Error.WriteLine(error);
                return 13;
            }
        }
        if (args.Length >= 1 && args[0] == "--register") {
            try { AppRegistration.Register(!args.Contains("--no-desktop")); return 0; } catch (Exception error) { Console.Error.WriteLine(error); return 1; }
        }
        if (args.Length >= 1 && args[0] == "--unregister") {
            if (!args.Contains("--quiet") && MessageBox.Show("Remove the ViceWave app, its shortcuts and its Apps & features entry?\n\nBuilds that ViceWave is installed into keep working. Remove it from them first if you want it gone from the game.",
                "ViceWave", MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return 0;
            AppRegistration.Unregister();
            return 0;
        }
        // Run from the installed copy, the exe is the app and opens the editor. --setup opens the install window.
        if (args.Length == 0 && AppRegistration.IsInstalledCopy()) args = new[] { "--editor" };
        // First run from anywhere else: offer to install the app.
        if (args.Length == 0 && !AppRegistration.IsRegistered()) {
            var answer = MessageBox.Show("Install ViceWave as an app?\n\nThis adds Start menu and desktop shortcuts and an entry in Apps & features, and opens the editor. It needs no admin rights.\n\nChoose No to only run the setup window.",
                "ViceWave", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (answer == DialogResult.Cancel) return 0;
            if (answer == DialogResult.Yes) {
                try {
                    AppRegistration.Register(true);
                    Process.Start(new ProcessStartInfo(AppRegistration.InstalledExe, "--editor") { UseShellExecute = false });
                    return 0;
                } catch (Exception error) {
                    MessageBox.Show("Could not install the app: " + error.Message, "ViceWave", MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
            }
        }
        if (args.Length == 1 && args[0] == "--editor") {
            bool single;
            using (var editorInstance = new Mutex(true, @"Local\LarpRadioEditor", out single)) {
                if (!single) return 0;
                using (var engine = new Engine()) {
                    try { return engine.RunEditor(); } catch (Exception error) {
                        MessageBox.Show(error.Message, "ViceWave", MessageBoxButtons.OK, MessageBoxIcon.Error);
                        return 1;
                    }
                }
            }
        }
        bool first;
        using (var instance = new Mutex(true, @"Local\SpotifyRadioGraphicalSetup", out first)) {
            if (!first) return 0;
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new Setup());
        }
        return 0;
    }
}
