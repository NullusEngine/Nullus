using System.Reflection;
using System.Runtime.InteropServices;
using Nullus;

static class Program
{
    [ThreadStatic] private static int depth;
    private static int entered;
    private static int exited;
    private static int invalid;
    private static int recursions;
    private static int continuations;
    private static bool recording;

    [UnmanagedCallersOnly]
    private static byte Enabled() => recording ? (byte)1 : (byte)0;

    [UnmanagedCallersOnly]
    private static unsafe byte Begin(byte* name)
    {
        string method = Marshal.PtrToStringUTF8((nint)name)!;
        if (method.Contains("::Recurse("))
            Interlocked.Increment(ref recursions);
        if (method.Contains("::MoveNext("))
            Interlocked.Increment(ref continuations);
        ++depth;
        Interlocked.Increment(ref entered);
        return 1;
    }

    [UnmanagedCallersOnly]
    private static void End()
    {
        if (--depth < 0)
            Interlocked.Increment(ref invalid);
        Interlocked.Increment(ref exited);
    }

    private static unsafe void Configure()
    {
        var api = new NativeApiTable { ProfileEnabled = &Enabled, ProfileBegin = &Begin, ProfileEnd = &End };
        typeof(ManagedProfile).GetMethod("Install", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, new object[] { api });
    }

    private static int Recurse(int n) => n == 0 ? 1 : n * Recurse(n - 1);

    private static void Throwing() => throw new InvalidOperationException();

    private static IEnumerable<int> Items()
    {
        yield return 1;
        yield return 2;
    }

    private static async Task<int> Resume()
    {
        await Task.Yield();
        return Items().Sum();
    }

    private static void Main()
    {
        Configure();
        if (Recurse(3) != 6 || entered != 0)
            throw new Exception("Disabled hooks emitted a scope.");
        recording = true;
        if (Recurse(5) != 120)
            throw new Exception("Invalid return value.");
        try
        {
            Throwing();
        }
        catch (InvalidOperationException)
        {
        }
        if (Resume().GetAwaiter().GetResult() != 3)
            throw new Exception("Async result changed.");
        recording = false;
        SpinWait.SpinUntil(() => entered == exited, TimeSpan.FromSeconds(2));
        if (depth != 0 || entered != exited || invalid != 0 || recursions != 6 || continuations < 3)
            throw new Exception($"Unbalanced instrumentation: {entered}/{exited}, recursion {recursions}, continuations {continuations}.");
        Console.WriteLine($"Verified {entered} matched samples, {recursions} recursive entries, {continuations} state machine steps.");
    }
}
