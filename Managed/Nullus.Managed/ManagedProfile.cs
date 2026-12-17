using System.Runtime.CompilerServices;
using System.Text;

namespace Nullus;

[System.ComponentModel.EditorBrowsable(System.ComponentModel.EditorBrowsableState.Never)]
public static unsafe class ManagedProfile
{
    private static delegate* unmanaged<byte> _enabled;
    private static delegate* unmanaged<byte*, byte> _begin;
    private static delegate* unmanaged<void> _end;

    internal static void Install(NativeApiTable api)
    {
        _enabled = api.ProfileEnabled;
        _begin = api.ProfileBegin;
        _end = api.ProfileEnd;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static bool Enter(string name)
    {
        var enabled = _enabled;
        return enabled != null && enabled() != 0 && Begin(name);
    }

    private static bool Begin(string name)
    {
        var begin = _begin;
        if (begin == null || _end == null)
            return false;
        int length = Encoding.UTF8.GetByteCount(name);
        Span<byte> bytes = length < 512 ? stackalloc byte[length + 1] : new byte[length + 1];
        Encoding.UTF8.GetBytes(name, bytes);
        bytes[length] = 0;
        fixed (byte* utf8 = bytes)
            return begin(utf8) != 0;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static void Exit(bool active)
    {
        var end = _end;
        if (active && end != null)
            end();
    }
}
