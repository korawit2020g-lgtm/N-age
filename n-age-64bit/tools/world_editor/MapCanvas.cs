using System.Drawing.Drawing2D;

namespace NageWorldEditor;

/// <summary>The map: drag a dot to move it, drag the ground to pan, wheel to zoom.</summary>
internal sealed class MapCanvas : Control
{
    public static readonly Color NpcColor = Color.FromArgb(79, 195, 247), MonsterColor = Color.FromArgb(255, 138, 101);
    static readonly PointF Login = new(278, 500); // BASE_LOGIN_POS
    readonly Bitmap map;
    readonly List<Spawn> rows;
    float scale, left, top;
    bool fitted, moved;
    Point start;
    PointF origin;
    int dragging = -2; // -2 nothing, -1 the ground, otherwise a row

    public int Selected = -1;
    public bool Placing;
    public event Action<int>? Picked;
    public event Action<PointF>? Placed;
    public event Action? DragStarted, RowMoved, DragEnded;
    public event Action<PointF>? Hover;

    public MapCanvas(Bitmap map, List<Spawn> rows)
    {
        (this.map, this.rows) = (map, rows);
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Color.FromArgb(20, 23, 28);
    }

    float Dpi => DeviceDpi / 96f;
    PointF ToScreen(double x, double z) => new((float)x * scale + left, (float)z * scale + top);
    PointF ToWorld(Point p) => new((p.X - left) / scale, (p.Y - top) / scale);
    PointF Snap(PointF p) => new(Math.Clamp(MathF.Round(p.X * 4) / 4, 0, map.Width), Math.Clamp(MathF.Round(p.Y * 4) / 4, 0, map.Height));

    public void Fit()
    {
        if (Width < 10 || Height < 10) return;
        scale = Math.Min((float)Width / map.Width, (float)Height / map.Height);
        (left, top, fitted) = ((Width - map.Width * scale) / 2, (Height - map.Height * scale) / 2, true);
        Invalidate();
    }

    public void CenterOn(Spawn s)
    {
        scale = Math.Max(scale, 3 * Dpi);
        (left, top) = (Width / 2f - (float)s.X * scale, Height / 2f - (float)s.Z * scale);
        Invalidate();
    }

    protected override void OnSizeChanged(EventArgs e) { base.OnSizeChanged(e); if (!fitted) Fit(); }

    protected override void OnPaint(PaintEventArgs e)
    {
        Graphics g = e.Graphics;
        g.InterpolationMode = scale < 2 ? InterpolationMode.Bilinear : InterpolationMode.NearestNeighbor;
        g.PixelOffsetMode = PixelOffsetMode.Half;
        g.DrawImage(map, new RectangleF(left, top, map.Width * scale, map.Height * scale));
        g.SmoothingMode = SmoothingMode.AntiAlias;
        float d = Dpi;
        PointF l = ToScreen(Login.X, Login.Y);
        using (var p = new Pen(Color.Gold, 3 * d)) g.DrawRectangle(p, l.X - 7 * d, l.Y - 7 * d, 14 * d, 14 * d);
        Label(g, "จุดเข้าเกม", l.X + 12 * d, l.Y);
        for (int i = 0; i < rows.Count; i++) if (i != Selected) DrawRow(g, rows[i], false, d);
        if (Selected >= 0 && Selected < rows.Count) DrawRow(g, rows[Selected], true, d);
    }

    void DrawRow(Graphics g, Spawn s, bool selected, float d)
    {
        PointF c = ToScreen(s.X, s.Z);
        Color color = s.Monster ? MonsterColor : NpcColor;
        using var fill = new SolidBrush(color);
        using var line = new Pen(color, 2 * d);
        float r = (float)s.Radius * scale;
        if (r > 0)
        {
            using var area = new SolidBrush(Color.FromArgb(50, color));
            g.FillEllipse(area, c.X - r, c.Y - r, 2 * r, 2 * r);
            g.DrawEllipse(line, c.X - r, c.Y - r, 2 * r, 2 * r);
        }
        else
        {
            double a = s.Dir / 32.0 * 2 * Math.PI;
            g.DrawLine(line, c, new PointF(c.X + (float)Math.Sin(a) * 15 * d, c.Y + (float)Math.Cos(a) * 15 * d));
        }
        float size = (selected ? 8 : 5) * d;
        using var edge = new Pen(selected ? Color.White : Color.Black, 2 * d);
        g.FillEllipse(fill, c.X - size, c.Y - size, 2 * size, 2 * size);
        g.DrawEllipse(edge, c.X - size, c.Y - size, 2 * size, 2 * size);
        if (selected || scale > 1.8f * d) Label(g, Title(s), c.X + 12 * d, c.Y);
    }

    public static string Title(Spawn s) => s.Count > 1 ? $"{s.Name} ×{s.Count}" : s.Name;

    void Label(Graphics g, string text, float x, float y)
    {
        Size s = TextRenderer.MeasureText(g, text, Font, Size.Empty, TextFormatFlags.NoPrefix);
        var box = new Rectangle((int)x, (int)y - s.Height / 2, s.Width, s.Height);
        using var back = new SolidBrush(Color.FromArgb(170, 0, 0, 0));
        g.FillRectangle(back, box);
        TextRenderer.DrawText(g, text, Font, box, Color.White, TextFormatFlags.NoPrefix);
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        if (Form.ActiveForm != null) Focus();
        if (e.Button != MouseButtons.Left) return;
        if (Placing) { Placed?.Invoke(Snap(ToWorld(e.Location))); return; }
        double best = 14 * Dpi;
        dragging = -1;
        for (int i = 0; i < rows.Count; i++)
        {
            PointF c = ToScreen(rows[i].X, rows[i].Z);
            double distance = Math.Sqrt(Math.Pow(c.X - e.X, 2) + Math.Pow(c.Y - e.Y, 2));
            if (distance < best) (best, dragging) = (distance, i);
        }
        (start, origin, moved) = (e.Location, new PointF(left, top), false);
        if (dragging >= 0) Picked?.Invoke(dragging);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        Hover?.Invoke(ToWorld(e.Location));
        if (dragging == -2) return;
        if (!moved)
        {
            if (Math.Abs(e.X - start.X) + Math.Abs(e.Y - start.Y) < 5) return;
            moved = true;
            if (dragging >= 0) DragStarted?.Invoke();
        }
        if (dragging >= 0 && dragging < rows.Count)
        {
            PointF p = Snap(ToWorld(e.Location));
            (rows[dragging].X, rows[dragging].Z) = (p.X, p.Y);
            RowMoved?.Invoke();
        }
        else (left, top) = (origin.X + e.X - start.X, origin.Y + e.Y - start.Y);
        Invalidate();
    }

    /// <summary>Self-test only: a left drag from one map position to another, without the real mouse.</summary>
    internal void TestDrag(PointF from, PointF to)
    {
        MouseEventArgs At(PointF w) { PointF s = ToScreen(w.X, w.Y); return new(MouseButtons.Left, 1, (int)Math.Round(s.X), (int)Math.Round(s.Y), 0); }
        MouseEventArgs a = At(from), b = At(to);
        OnMouseDown(a);
        OnMouseMove(b);
        OnMouseUp(b);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        if (moved && dragging >= 0) DragEnded?.Invoke();
        dragging = -2;
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        PointF w = ToWorld(e.Location);
        scale = Math.Clamp(scale * (e.Delta > 0 ? 1.2f : 1 / 1.2f), .3f, 14f * Dpi);
        (left, top) = (e.X - w.X * scale, e.Y - w.Y * scale);
        Invalidate();
    }
}
