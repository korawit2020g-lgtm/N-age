using System.Text;

namespace NageWorldEditor;

internal static class Program
{
    const string Title = "N-Age World Editor";

    // N-Age-WorldEditor.exe [--file world_spawns.tsv] [--client C:\Nage9-Test64] [--selftest out.png]
    [STAThread]
    static int Main(string[] args)
    {
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        ApplicationConfiguration.Initialize();
        string? Arg(string name) => Array.IndexOf(args, name) is >= 0 and var i && i + 1 < args.Length ? args[i + 1] : null;
        string? test = Arg("--selftest");
        try
        {
            string file = Path.GetFullPath(Arg("--file") ?? Path.Combine(AppContext.BaseDirectory, "data", "world_spawns.tsv"));
            string client = Arg("--client") ?? @"C:\Nage9-Test64";
            if (test != null) return SelfTest(file, client, test);
            if (!File.Exists(file))
            {
                using var open = new OpenFileDialog { Title = "เลือกไฟล์ world_spawns.tsv", Filter = "จุดเกิด (*.tsv)|*.tsv" };
                if (open.ShowDialog() != DialogResult.OK) return 0;
                file = open.FileName;
            }
            while (!ClientData.IsClient(client))
            {
                using var folder = new FolderBrowserDialog { Description = "เลือกโฟลเดอร์ตัวเกม N-Age (ใช้อ่านแผนที่อย่างเดียว)", UseDescriptionForTitle = true };
                if (folder.ShowDialog() != DialogResult.OK) return 0;
                client = folder.SelectedPath;
            }
            Application.Run(new EditorForm(file, client));
            return 0;
        }
        catch (Exception e)
        {
            if (test != null) File.WriteAllText(test + ".txt", e.ToString());
            else MessageBox.Show(e.Message, Title, MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }

    /// <summary>Drives the real form off screen on a scratch file, without taking focus.</summary>
    static int SelfTest(string file, string client, string picture)
    {
        void Need(bool ok, string what) { if (!ok) throw new InvalidOperationException("selftest: " + what); }
        string before = File.ReadAllText(file);
        List<Spawn> rows = SpawnTable.Parse(before);
        Need(SpawnTable.Format(rows) == before, "round trip changed the file");
        int borbon = rows.Count(s => s.Map == 1);
        var models = ClientData.LoadModels(client).Select(m => m.Id).ToHashSet();
        Need(SpawnTable.Check(rows.FindAll(s => s.Map == 1), models) == null, "shipped table rejected");
        foreach (Action<Spawn> spoil in new Action<Spawn>[] { s => s.Model = 35, s => s.Name = "", s => s.Name = "中", s => s.Name = new string('ก', 17),
                     s => s.X = double.NaN, s => s.Count = 51, s => s.Radius = 51, s => s.Speed = 0, s => s.Dir = 32, s => s.Hp = 0 })
        {
            Spawn s = rows[0].Clone();
            spoil(s);
            Need(SpawnTable.Check([s], models) != null, "bad row accepted");
        }
        using var form = new EditorForm(file, client, true) { ShowInTaskbar = false };
        form.StartPosition = FormStartPosition.Manual;
        form.Location = new Point(-20000, -20000);
        form.Show();
        form.Add(new PointF(290, 510));
        Need(form.SaveFile() && SpawnTable.Parse(File.ReadAllText(file)).Count == rows.Count + 1, "add + save");
        form.Duplicate();
        form.Delete();
        form.Pick(borbon);
        form.Delete();
        Need(form.SaveFile() && File.ReadAllText(file) == before, "delete + save did not restore the file");
        File.AppendAllText(file, "# changed by someone else\n");
        Need(!form.SaveFile(), "overwrote a file changed outside");
        form.Canvas.CenterOn(form.Rows[9]);
        double oldX = form.Rows[9].X, oldZ = form.Rows[9].Z;
        form.Canvas.TestDrag(new PointF((float)oldX, (float)oldZ), new PointF((float)oldX + 20, (float)oldZ - 10));
        Need(Math.Abs(form.Rows[9].X - oldX - 20) < 1 && Math.Abs(form.Rows[9].Z - oldZ + 10) < 1, "drag");
        form.Undo();
        Need(form.Rows[9].X == oldX && form.Rows[9].Z == oldZ, "undo drag");
        form.Canvas.Fit();
        form.Pick(9);
        Application.DoEvents();
        using var shot = new Bitmap(form.Width, form.Height);
        form.DrawToBitmap(shot, new Rectangle(Point.Empty, shot.Size));
        shot.Save(picture);
        File.WriteAllText(picture + ".txt", "PASS");
        return 0;
    }
}
