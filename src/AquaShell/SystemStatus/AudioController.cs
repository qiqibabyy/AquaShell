using AquaShell.Core;
using AquaShell.Native;

namespace AquaShell.SystemStatus;

/// <summary>Master volume of the default playback device via Core Audio (PRD B4 / B5).</summary>
public sealed class AudioController
{
    private static Guid _ctx = Guid.Empty;
    private IAudioEndpointVolume? _endpoint;
    private DateTime _acquiredAt;

    private IAudioEndpointVolume? Endpoint()
    {
        // Re-acquire periodically so switching headphones / speakers is picked up.
        if (_endpoint != null && DateTime.UtcNow - _acquiredAt < TimeSpan.FromSeconds(10)) return _endpoint;
        ComHelper.Release(_endpoint);
        _endpoint = null;
        try
        {
            var enumerator = (IMMDeviceEnumerator)new MMDeviceEnumeratorCoClass();
            try
            {
                if (enumerator.GetDefaultAudioEndpoint(0 /* eRender */, 1 /* eMultimedia */, out var device) != 0 || device == null) return null;
                var iid = typeof(IAudioEndpointVolume).GUID;
                if (device.Activate(ref iid, 23 /* CLSCTX_ALL */, IntPtr.Zero, out var o) == 0) _endpoint = (IAudioEndpointVolume)o;
                ComHelper.Release(device);
            }
            finally { ComHelper.Release(enumerator); }
            _acquiredAt = DateTime.UtcNow;
        }
        catch (Exception ex)
        {
            Log.Warn($"Audio endpoint unavailable: {ex.Message}");
        }
        return _endpoint;
    }

    /// <summary>Volume 0..1 and mute flag; null when there is no output device.</summary>
    public (float Volume, bool Muted)? Read()
    {
        var ep = Endpoint();
        if (ep == null) return null;
        try
        {
            if (ep.GetMasterVolumeLevelScalar(out var v) != 0) { _endpoint = null; return null; }
            ep.GetMute(out var m);
            return (v, m);
        }
        catch
        {
            _endpoint = null;
            return null;
        }
    }

    public void SetVolume(float v)
    {
        var ep = Endpoint();
        if (ep == null) return;
        v = Math.Clamp(v, 0f, 1f);
        ep.SetMasterVolumeLevelScalar(v, ref _ctx);
        if (v > 0) ep.SetMute(false, ref _ctx);
    }

    public void Step(float delta)
    {
        var cur = Read();
        if (cur != null) SetVolume(cur.Value.Volume + delta);
    }

    public void SetMute(bool mute)
    {
        Endpoint()?.SetMute(mute, ref _ctx);
    }
}
