using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace AquaShell.UI.Dock;

/// <summary>
/// Hover magnification (PRD A5): cosine fall-off over <c>range</c> neighbours, eased toward the
/// target every frame by a rAF-style loop that only runs while something is moving (idle = no work).
/// The stage is shifted so the point under the cursor stays under the cursor as icons grow.
/// </summary>
public sealed partial class DockWindow
{
    private bool _hovering;
    private bool _loopRunning;
    private double _mouseBaseX;
    private double _desiredX;
    private TimeSpan _lastFrame;

    /// <summary>scale(d) = 1 + (max-1)·(cos(π·d/R)+1)/2 for d &lt; R, where R = range + 1 (slots).</summary>
    public static double MagnifyScale(double distanceSlots, double maxScale, int range)
    {
        double r = range + 1;
        if (distanceSlots >= r) return 1;
        return 1 + (maxScale - 1) * (Math.Cos(Math.PI * distanceSlots / r) + 1) / 2;
    }

    private void UpdateTargets(Point posInRoot)
    {
        double s = IconSize;
        double baseStage = BaseStageWidth();
        double baseLeft = (_root.ActualWidth - baseStage) / 2 + 8;
        _mouseBaseX = posInRoot.X - baseLeft;
        _desiredX = posInRoot.X;

        double acc = 0;
        foreach (var v in _items.Children.OfType<DockItemView>())
        {
            double bw = v.BaseWidth(s);
            double center = acc + bw / 2;
            acc += bw;
            if (v.IsSeparator || v.IsLeaving) { v.TargetScale = 1; continue; }
            double d = Math.Abs(_mouseBaseX - center) / (s + DockItemView.Gap);
            v.TargetScale = _dragging ? 1
                : _cfg.MagnificationEnabled ? MagnifyScale(d, _cfg.MagnificationMaxScale, _cfg.MagnificationRange)
                : d < 0.5 ? 1.08 : 1;
        }
        EnsureLoop();
    }

    private void ResetTargets()
    {
        foreach (var v in _views.Values) v.TargetScale = 1;
        EnsureLoop();
    }

    private void EnsureLoop()
    {
        if (_loopRunning) return;
        _loopRunning = true;
        _lastFrame = TimeSpan.Zero;
        CompositionTarget.Rendering += OnFrame;
    }

    private void OnFrame(object? sender, EventArgs e)
    {
        var now = ((RenderingEventArgs)e).RenderingTime;
        double dt = _lastFrame == TimeSpan.Zero ? 1.0 / 60 : Math.Clamp((now - _lastFrame).TotalSeconds, 0.001, 0.05);
        if (now == _lastFrame) return; // same frame reported twice
        _lastFrame = now;

        // Follow the pointer fast (~35 ms time constant), settle within ~100 ms after leaving (PRD A5).
        double tau = ThemeManager.AnimationsEnabled ? 0.035 : 0.0001;
        double k = 1 - Math.Exp(-dt / tau);
        bool moving = false;
        double s = IconSize;
        foreach (var v in _items.Children.OfType<DockItemView>())
        {
            double diff = v.TargetScale - v.Scale;
            if (Math.Abs(diff) < 0.002) v.Scale = v.TargetScale;
            else { v.Scale += diff * k; moving = true; }
            v.ApplySize(s);
        }

        // Shift so the base point under the cursor maps back under the cursor.
        double stageW = _items.Children.OfType<DockItemView>().Sum(v => v.IsSeparator ? v.BaseWidth(s) : s * v.Scale + DockItemView.Gap) + 16;
        double stageLeft = (_root.ActualWidth - stageW) / 2 + 8;
        double offset = _desiredX - (stageLeft + DisplayedX(_mouseBaseX));
        double limit = Math.Max(0, (_root.ActualWidth - stageW) / 2);
        _magShift.X = Math.Abs(stageW - BaseStageWidth()) < 0.5 ? 0 : Math.Clamp(offset, -limit, limit);

        UpdateLabel();

        if (!moving)
        {
            CompositionTarget.Rendering -= OnFrame;
            _loopRunning = false;
        }
    }

    /// <summary>Map a base-layout x (no magnification) to the current magnified layout.</summary>
    private double DisplayedX(double baseX)
    {
        double s = IconSize, accBase = 0, accDisp = 0;
        foreach (var v in _items.Children.OfType<DockItemView>())
        {
            double bw = v.BaseWidth(s);
            double dw = v.IsSeparator ? bw : s * v.Scale + DockItemView.Gap;
            if (baseX < accBase + bw) return accDisp + Math.Max(0, baseX - accBase) / bw * dw;
            accBase += bw;
            accDisp += dw;
        }
        return accDisp + (baseX - accBase);
    }

    /// <summary>Name bubble above the hovered icon (or "移除" while dragging out).</summary>
    private void UpdateLabel()
    {
        DockItemView? target = null;
        string? text = null;
        if (_dragging && _dragView != null)
        {
            target = _dragView;
            text = _dragRemoving ? "移除" : null;
        }
        else if (_hovering && !_hidden && !MenuOpen)
        {
            double s = IconSize, acc = 0, best = double.MaxValue;
            foreach (var v in _items.Children.OfType<DockItemView>())
            {
                double bw = v.BaseWidth(s);
                double d = Math.Abs(_mouseBaseX - (acc + bw / 2));
                acc += bw;
                if (v.IsSeparator || v.IsLeaving) continue;
                if (d < best && d <= bw / 2) { best = d; target = v; }
            }
            text = target?.Item.Name;
        }

        if (target == null || string.IsNullOrEmpty(text))
        {
            _label.Visibility = Visibility.Collapsed;
            return;
        }
        _labelText.Text = text;
        _label.Visibility = Visibility.Visible;
        _label.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
        _root.UpdateLayout();
        var p = target.TranslatePoint(new Point(target.ActualWidth / 2, target.IconTop), _root);
        Canvas.SetLeft(_label, Math.Round(p.X - _label.DesiredSize.Width / 2));
        Canvas.SetTop(_label, Math.Max(0, Math.Round(p.Y - _label.DesiredSize.Height - 10)));
    }
}
