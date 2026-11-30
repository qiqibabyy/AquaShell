using System.Windows;
using System.Windows.Media.Animation;

namespace AquaShell.UI.Dock;

public sealed partial class DockWindow
{
    private readonly Dictionary<string, DockItemView> _views = new();

    public IEnumerable<DockItemView> Views => _views.Values;

    /// <summary>
    /// Replace the Dock contents, reusing views by key so running animations survive. Items that
    /// disappear fade out over 150 ms before removal (PRD A2).
    /// </summary>
    public void SetItems(IReadOnlyList<DockItem> items)
    {
        if (_dragging) return; // never reshuffle under the user's pointer
        var keep = new HashSet<string>(items.Select(i => i.Key));
        var oldOrder = _items.Children.OfType<DockItemView>().ToList();

        var newOrder = new List<DockItemView>();
        foreach (var item in items)
        {
            if (_views.TryGetValue(item.Key, out var view) && !view.IsLeaving)
            {
                view.Update(item);
            }
            else
            {
                if (view != null) _views.Remove(item.Key);
                view = new DockItemView(item, IconSize);
                AttachInput(view);
                _views[item.Key] = view;
                view.Opacity = 0;
                view.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, ThemeManager.Ms(150)));
            }
            view.SetRunning(item.IsRunning, _cfg.ShowRunningIndicator);
            newOrder.Add(view);
        }

        // Keep leaving views at their previous slot while they fade.
        for (int i = 0; i < oldOrder.Count; i++)
        {
            var old = oldOrder[i];
            if (keep.Contains(old.Item.Key) && !old.IsLeaving) continue;
            if (!old.IsLeaving)
            {
                old.IsLeaving = true;
                _views.Remove(old.Item.Key);
                var fade = new DoubleAnimation(0, ThemeManager.Ms(150));
                fade.Completed += (_, _) =>
                {
                    _items.Children.Remove(old);
                    if (_monitor != null) Place(_monitor);
                };
                old.BeginAnimation(OpacityProperty, fade);
            }
            newOrder.Insert(Math.Min(i, newOrder.Count), old);
        }

        bool sameOrder = newOrder.Count == _items.Children.Count && newOrder.Select((v, i) => ReferenceEquals(_items.Children[i], v)).All(x => x);
        if (!sameOrder)
        {
            _items.Children.Clear();
            foreach (var v in newOrder) _items.Children.Add(v);
            if (_monitor != null) Place(_monitor);
        }
    }

    public DockItemView? FindView(string key) => _views.GetValueOrDefault(key);

    public void Bounce(string key)
    {
        if (!_views.TryGetValue(key, out var v)) return;
        Reveal();
        v.StartBounce(IconSize);
    }

    public void StopBounce(string key)
    {
        if (_views.TryGetValue(key, out var v)) v.StopBounce();
        if (_cfg.AutoHide && CanAutoHide()) _hideTimer.Start();
    }

    public void Shake(string key)
    {
        if (_views.TryGetValue(key, out var v))
        {
            v.StopBounce();
            v.Shake();
        }
    }
}
