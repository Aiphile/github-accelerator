// 网络加速器 安装程序（Windows，per-user 安装，无需管理员权限）
// 编译：见 _build/build-installer.ps1；安装包载荷为嵌入资源 payload.zip。
using System;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Windows.Forms;

[assembly: AssemblyTitle("网络加速器 安装程序")]
[assembly: AssemblyDescription("Windows local network accelerator installer")]
[assembly: AssemblyProduct("网络加速器")]
[assembly: AssemblyCompany("Aiphile")]
[assembly: AssemblyCopyright("MIT License")]
[assembly: AssemblyVersion("1.4.2")]
[assembly: AssemblyFileVersion("1.4.2")]

namespace GitHubAcceleratorSetup
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            // 构建/测试用：安装程序.exe /extract <目录>，只解包，不建快捷方式、不启动
            if (args != null && args.Length >= 2 &&
                string.Equals(args[0], "/extract", StringComparison.OrdinalIgnoreCase))
            {
                try
                {
                    InstallerForm.ExtractPayload(args[1], null, null);
                    return 0;
                }
                catch
                {
                    return 1;
                }
            }

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new InstallerForm());
            return 0;
        }
    }

    internal sealed class InstallerForm : Form
    {
        private readonly Label lblStatus;
        private readonly ProgressBar progress;
        private readonly Button btnInstall;
        private readonly Button btnCancel;
        private readonly CheckBox chkDesktop;
        private readonly CheckBox chkLaunch;
        private readonly string targetDir;

        public InstallerForm()
        {
            string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            targetDir = Path.Combine(Path.Combine(localAppData, "Programs"), "GitHubAccelerator");

            Text = "网络加速器 安装程序";
            Font = SystemFonts.MessageBoxFont;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterScreen;
            MaximizeBox = false;
            MinimizeBox = false;
            ClientSize = new Size(520, 292);
            BackColor = Color.White;

            Label title = new Label();
            title.Text = "网络加速器 v1.4.2";
            title.Font = new Font(Font.FontFamily, 16F, FontStyle.Bold);
            title.ForeColor = Color.FromArgb(29, 78, 216);
            title.AutoSize = true;
            title.Location = new Point(28, 22);
            Controls.Add(title);

            Label subtitle = new Label();
            subtitle.Text = "GitHub · 学术文献 · USDA 报告  |  Windows 本地网络加速";
            subtitle.ForeColor = Color.FromArgb(75, 85, 99);
            subtitle.AutoSize = true;
            subtitle.Location = new Point(30, 60);
            Controls.Add(subtitle);

            Label info = new Label();
            info.Text = "将安装到当前用户目录，无需管理员权限：\r\n" + targetDir;
            info.ForeColor = Color.FromArgb(55, 65, 81);
            info.AutoSize = false;
            info.Size = new Size(460, 42);
            info.Location = new Point(30, 90);
            Controls.Add(info);

            chkDesktop = new CheckBox();
            chkDesktop.Text = "创建桌面快捷方式";
            chkDesktop.Checked = true;
            chkDesktop.AutoSize = true;
            chkDesktop.Location = new Point(32, 140);
            Controls.Add(chkDesktop);

            chkLaunch = new CheckBox();
            chkLaunch.Text = "安装完成后立即启动";
            chkLaunch.Checked = true;
            chkLaunch.AutoSize = true;
            chkLaunch.Location = new Point(32, 164);
            Controls.Add(chkLaunch);

            lblStatus = new Label();
            lblStatus.Text = "准备就绪，点击「开始安装」。";
            lblStatus.ForeColor = Color.FromArgb(75, 85, 99);
            lblStatus.AutoSize = false;
            lblStatus.Size = new Size(460, 22);
            lblStatus.Location = new Point(30, 196);
            Controls.Add(lblStatus);

            progress = new ProgressBar();
            progress.Location = new Point(30, 222);
            progress.Size = new Size(460, 12);
            progress.Style = ProgressBarStyle.Continuous;
            Controls.Add(progress);

            btnInstall = new Button();
            btnInstall.Text = "开始安装";
            btnInstall.Size = new Size(112, 34);
            btnInstall.Location = new Point(272, 246);
            btnInstall.Click += OnInstallClick;
            Controls.Add(btnInstall);

            btnCancel = new Button();
            btnCancel.Text = "取消";
            btnCancel.Size = new Size(92, 34);
            btnCancel.Location = new Point(398, 246);
            btnCancel.Click += delegate { Close(); };
            Controls.Add(btnCancel);

            AcceptButton = btnInstall;
            CancelButton = btnCancel;
        }

        private void OnInstallClick(object sender, EventArgs e)
        {
            btnInstall.Enabled = false;
            btnCancel.Enabled = false;
            chkDesktop.Enabled = false;
            chkLaunch.Enabled = false;
            lblStatus.Text = "正在安装...";
            lblStatus.Refresh();

            try
            {
                Directory.CreateDirectory(targetDir);
                ExtractPayload(targetDir, lblStatus, progress);

                string launcher = Path.Combine(targetDir, "启动器.vbs");
                string mainJs = Path.Combine(Path.Combine(targetDir, "src"), "main.js");
                string nodeExe = Path.Combine(Path.Combine(Path.Combine(targetDir, "runtime"), "node"), "node.exe");
                if (!File.Exists(launcher) || !File.Exists(mainJs) || !File.Exists(nodeExe))
                    throw new ApplicationException("安装包内容不完整，请重新下载。");

                if (chkDesktop.Checked)
                {
                    string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
                    CreateShortcut(Path.Combine(desktop, "网络加速器.lnk"), targetDir);
                }
                string programs = Environment.GetFolderPath(Environment.SpecialFolder.Programs);
                CreateShortcut(Path.Combine(programs, "网络加速器.lnk"), targetDir);

                if (chkLaunch.Checked) LaunchLauncher(targetDir);

                progress.Value = progress.Maximum;
                lblStatus.Text = "安装完成";
                MessageBox.Show(this,
                    "安装完成！\r\n\r\n安装位置：" + targetDir +
                    "\r\n桌面与开始菜单已创建「网络加速器」快捷方式。",
                    "网络加速器", MessageBoxButtons.OK, MessageBoxIcon.Information);
                Close();
            }
            catch (Exception ex)
            {
                lblStatus.Text = "安装失败";
                MessageBox.Show(this, "安装失败：" + ex.Message, "网络加速器",
                    MessageBoxButtons.OK, MessageBoxIcon.Error);
                btnInstall.Enabled = true;
                btnCancel.Enabled = true;
                chkDesktop.Enabled = true;
                chkLaunch.Enabled = true;
            }
        }

        internal static void ExtractPayload(string destDir, Label status, ProgressBar bar)
        {
            string root = Path.GetFullPath(destDir);
            if (!root.EndsWith(Path.DirectorySeparatorChar.ToString()))
                root += Path.DirectorySeparatorChar;
            Directory.CreateDirectory(root);

            Assembly asm = Assembly.GetExecutingAssembly();
            using (Stream res = asm.GetManifestResourceStream("payload.zip"))
            {
                if (res == null) throw new ApplicationException("安装包载荷缺失。");
                using (ZipArchive zip = new ZipArchive(res, ZipArchiveMode.Read))
                {
                    if (bar != null) bar.Maximum = Math.Max(1, zip.Entries.Count);
                    int done = 0;
                    foreach (ZipArchiveEntry entry in zip.Entries)
                    {
                        done++;
                        string rel = entry.FullName.Replace('/', Path.DirectorySeparatorChar);
                        if (rel.EndsWith(Path.DirectorySeparatorChar.ToString())) continue;
                        string dest = Path.GetFullPath(Path.Combine(root, rel));
                        if (!dest.StartsWith(root, StringComparison.OrdinalIgnoreCase))
                            throw new ApplicationException("安装包条目非法。");
                        string parent = Path.GetDirectoryName(dest);
                        if (!string.IsNullOrEmpty(parent)) Directory.CreateDirectory(parent);
                        using (Stream src = entry.Open())
                        using (FileStream fs = new FileStream(dest, FileMode.Create, FileAccess.Write, FileShare.None))
                        {
                            src.CopyTo(fs);
                        }
                        if (status != null && bar != null && (done % 4 == 0 || done == zip.Entries.Count))
                        {
                            bar.Value = Math.Min(done, bar.Maximum);
                            status.Text = "正在安装：" + entry.FullName;
                            status.Refresh();
                            bar.Refresh();
                        }
                    }
                }
            }
        }

        private static void CreateShortcut(string linkPath, string dir)
        {
            string wscript = Path.Combine(Environment.SystemDirectory, "wscript.exe");
            string launcher = Path.Combine(dir, "启动器.vbs");
            string icon = Path.Combine(dir, "app.ico") + ",0";

            Type shellType = Type.GetTypeFromProgID("WScript.Shell");
            if (shellType == null) throw new ApplicationException("无法创建快捷方式（WScript.Shell 不可用）。");
            object shell = Activator.CreateInstance(shellType);
            object shortcut = shellType.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod,
                null, shell, new object[] { linkPath });
            Type scType = shortcut.GetType();
            scType.InvokeMember("TargetPath", BindingFlags.SetProperty, null, shortcut, new object[] { wscript });
            scType.InvokeMember("Arguments", BindingFlags.SetProperty, null, shortcut, new object[] { "\"" + launcher + "\"" });
            scType.InvokeMember("WorkingDirectory", BindingFlags.SetProperty, null, shortcut, new object[] { dir });
            scType.InvokeMember("IconLocation", BindingFlags.SetProperty, null, shortcut, new object[] { icon });
            scType.InvokeMember("Description", BindingFlags.SetProperty, null, shortcut,
                new object[] { "网络加速器 - GitHub / 学术文献 / USDA 报告" });
            scType.InvokeMember("Save", BindingFlags.InvokeMethod, null, shortcut, null);
        }

        private static void LaunchLauncher(string dir)
        {
            string wscript = Path.Combine(Environment.SystemDirectory, "wscript.exe");
            string launcher = Path.Combine(dir, "启动器.vbs");
            System.Diagnostics.ProcessStartInfo psi = new System.Diagnostics.ProcessStartInfo();
            psi.FileName = wscript;
            psi.Arguments = "\"" + launcher + "\"";
            psi.WorkingDirectory = dir;
            psi.UseShellExecute = true;
            System.Diagnostics.Process.Start(psi);
        }
    }
}