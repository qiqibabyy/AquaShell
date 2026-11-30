using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using AquaShell.Native;

namespace AquaShell.UI.Dock;

/// <summary>Clicks, context menu, drag-to-reorder, drag-out-to-remove and file drops (PRD A4, A7, A8).</summary>
public sealed partial class DockWindow
{
    private const double DragThreshold = 6;
    private const double RemoveDistance = 80;

    private DockItemView? _pressView;
    private Point _pressPoint;
    private bool _dragging;
    private bool _dragRemoving;
    private DockItemView? _dragView;

    public event Action<DockItem>? ItemClicked;
    /// <summary>Item and the physical-pixel point just above its icon.</summary>
    public event Action<DockItem, POINT>? ItemContextMenu;
    public event Action<List<string>>? PinsReordered;
    public event Action<DockItem>? UnpinRequested;
    /// <summary>Paths of dropped .exe / .lnk files and the pinned index to insert at.</summary>
    public event Action<string[], int>? FilesDropped;

    private void WireInput()
    {
        _stage.MouseEnter += (_, _) =>
        {
            _hovering = true;
            _hideTimer.Stop();
            _hoverZone.Visibility = Visibility.Visible;
            if (_hidden) SlideTo(hidden: false);
        };
        _stage.MouseMove += (_, e) =>
        {
            var pos = e.GetPosition(_root);
            if (_pressView != null && e.LeftButton == MouseButtonState.Pressed) DragMove(pos);
            else if (!_dragging) UpdateTargets(pos);
        };
        _stage.MouseLeave += (_, _) =>
        {
            if (_dragging) return;
            _hovering = false;
            _hoverZone.Visibility = Visibility.Collapsed;
            ResetTargets();
            if (_cfg.AutoHide) _hideTimer.Start();
        };
        _stage.MouseLeftButtonUp += (_, e) => EndPress(e.GetPosition(_root));
        _stage.LostMouseCapture += (_, _) => { if (_dragging) FinishDrag(cancel: true); };

        _stage.AllowDrop = true;
        _stage.DragOver += (_, e) =>
        {
            e.Effects = DroppablePaths(e.Data).Length > 0 ? DragDropEffects.Link : DragDropEffects.None;
            e.Handled = true;
        };
        _stage.Drop += (_, e) =>
        {
            var paths = DroppablePaths(e.Data);
            if (paths.Length > 0) FilesDropped?.Invoke(paths, PinIndexAt(e.GetPosition(_root).X, null));
            e.Handled = true;
        };
    }

    private static string[] DroppablePaths(IDataObject data)
    {
        if (!data.GetDataPresent(DataFormats.FileDrop) || data.GetData(DataFormats.FileDrop) is not string[] files) return Array.Empty<string>();
        return files.Where(f => Path.GetExtension(f).ToLowerInvariant() is ".exe" or ".lnk").ToArray();
    }

    private void AttachInput(DockItemView view)
    {
        if (view.IsSeparator) return;
        view.MouseLeftButtonDown += (_, e) =>
        {
            _pressView = view;
            _pressPoint = e.GetPosition(_root);
            e.Handled = true;
        };
        view.MouseRightButtonUp += (_, e) =>
        {
            var anchor = ContextMenuAnchor(view);
            e.Handled = true;
            ResetTargets();
            ItemContextMenu?.Invoke(view.Item, anchor);
        };
    }

    internal static POINT ContextMenuAnchor(DockItemView view)
    {
        var p = view.PointToScreen(new Point(view.ActualWidth / 2, Math.Max(0, view.IconTop - 6)));
        return new POINT((int)p.X, (int)p.Y);
    }

    private void DragMove(Point pos)
    {
        if (!_dragging)
        {
            if (_pressView == null || !_pressView.Item.IsPinned) return;
            if ((pos - _pressPoint).Length < DragThreshold) return;
            _dragging = true;
            _dragView = _pressView;
            _stage.CaptureMouse();
            ResetTargets();
        }
        if (_dragView == null) return;

        double trayTop = _root.ActualHeight - BottomGap - TrayHeight;
        _dragRemoving = pos.Y < trayTop - RemoveDistance;
        _dragView.SetDragVisual(true, _dragRemoving);

        if (!_dragRemoving)
        {
            int target = PinIndexAt(pos.X, _dragView);
            int current = _items.Children.IndexOf(_dragView);
            if (target != current && target >= 0)
            {
                _items.Children.Remove(_dragView);
                _items.Children.Insert(Math.Min(target, _items.Children.Count), _dragView);
            }
        }
        EnsureLoop(); // refresh label position
    }

    /// <summary>Index within the pinned section (pinned views always come first) for an x in root coordinates.</summary>
    private int PinIndexAt(double x, DockItemView? exclude)
    {
        int idx = 0;
        foreach (var v in _items.Children.OfType<DockItemView>())
        {
            if (!v.Item.IsPinned || v.IsLeaving) break;
            if (ReferenceEquals(v, exclude)) continue;
            var center = v.TranslatePoint(new Point(v.ActualWidth / 2, 0), _root).X;
            if (center < x) idx++;
        }
        return idx;
    }

    private void EndPress(Point pos)
    {
        if (_dragging)
        {
            FinishDrag(cancel: false);
            return;
        }
        var view = _pressView;
        _pressView = null;
        if (view != null && (pos - _pressPoint).Length < DragThreshold) ItemClicked?.Invoke(view.Item);
    }

    private void FinishDrag(bool cancel)
    {
        var view = _dragView;
        bool removing = _dragRemoving && !cancel;
        _dragging = false;
        _dragRemoving = false;
        _dragView = null;
        _pressView = null;
        if (_stage.IsMouseCaptured) _stage.ReleaseMouseCapture();
        if (view == null) return;
        view.SetDragVisual(false, false);
        if (removing)
        {
            UnpinRequested?.Invoke(view.Item);
        }
        else
        {
            var ids = _items.Children.OfType<DockItemView>().Where(v => v.Item.IsPinned && !v.IsLeaving).Select(v => v.Item.Pin!.Id).ToList();
            PinsReordered?.Invoke(ids);
        }
        if (!_stage.IsMouseOver)
        {
            _hovering = false;
            _hoverZone.Visibility = Visibility.Collapsed;
            ResetTargets();
        }
    }
}
