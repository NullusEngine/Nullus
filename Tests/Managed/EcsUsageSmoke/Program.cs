using System.Reflection;
using System.Runtime.InteropServices;
using Nullus;
using Nullus.ECS;

[EcsComponent("Game.Position", Enableable = true)]
public struct Position { public float x; public string label; public float[] values; }
[EcsComponent("Game.Link")]
public struct Link { public Entity target; }

internal static unsafe class Program
{
    private static void Require(bool condition, string text) { if (!condition) throw new Exception(text); }
    private static void Install(NativeApiTable table) => typeof(World).Assembly.GetType("Nullus.ECS.EcsNative")!
        .GetMethod("Install", BindingFlags.Static | BindingFlags.NonPublic)!.Invoke(null, [table]);
    private static int Main(string[] args)
    {
        nint library = NativeLibrary.Load(Path.GetFullPath(args[0]));
        var begin = (delegate* unmanaged<ulong>)NativeLibrary.GetExport(library, "FixtureBegin");
        var end = (delegate* unmanaged<void>)NativeLibrary.GetExport(library, "FixtureEnd");
        var transforms = (delegate* unmanaged<void>)NativeLibrary.GetExport(library, "FixtureTransforms");
        var invoke = (delegate* unmanaged<uint, byte*, uint, byte**, uint*, int>)NativeLibrary.GetExport(library, "FixtureInvoke");
        try
        {
            Require(sizeof(NativeApiTable) == 360, "Native API table size mismatch.");
            Require(Marshal.OffsetOf<NativeApiTable>(nameof(NativeApiTable.InvokeEcs)).ToInt32() == 352, "ECS slot must append to v2 ABI.");
            Require(Marshal.OffsetOf<NativeApiTable>(nameof(NativeApiTable.ReadInputAction)).ToInt32() == 328, "Input ABI moved.");
            Install(new() { Header = new() { Size = 352, AbiVersion = 2 }, InvokeEcs = invoke });
            try { _ = World.Default; throw new Exception("Old host must reject the optional ECS API."); }
            catch (NotSupportedException) { }
            Install(new() { Header = new() { Size = (uint)sizeof(NativeApiTable), AbiVersion = 2 }, InvokeEcs = invoke });
            ulong id = begin(); World world = World.Default!.Value; Require(world.Id == id, "Default World mismatch.");
            world.Register(new Position { x = 0, label = "初始", values = [0] });
            world.Register(new Link());
            Entity entity = world.Create(), other = world.Create();
            world.Add(entity, new Position { x = 2.5f, label = "玩家", values = [1, 2] });
            Position copy = world.Get<Position>(entity); copy.x = 9; copy.values[0] = 7;
            Require(world.Get<Position>(entity).x == 2.5f && world.Get<Position>(entity).values[0] == 1, "Managed data was not copied.");
            world.Set(entity, copy); Require(world.Get<Position>(entity).x == 9, "Set did not update native storage.");
            world.Add(entity, new LocalTransform { position = [3, 4, 5] });
            world.Add(other, new LocalTransform());
            world.Add(entity, new Parent { entity = other });
            transforms(); Require(world.Get<WorldTransform>(entity).matrix[3] == 3, "Native hierarchy reader failed.");
            world.Add(entity, new Link { target = other }); Require(world.Get<Link>(entity).target == other, "Entity reference copy failed.");
            ulong version = world.ChangeToken;
            Require(world.Count(new() { all = ["Game.Position"], changed = [new("Game.Position", version.ToString())] }) == 0, "Changed query returned unchanged data.");
            copy.x = 11; world.Set(entity, copy);
            Require(world.Count(new() { all = ["Game.Position"], changed = [new("Game.Position", version.ToString())] }) == 1, "Changed filter missed the write.");
            world.Enable<Position>(entity, false); Require(world.Query<Position>().Total == 0, "Enableable query did not filter.");
            Require(world.Count(new() { disabled = ["Game.Position"] }) == 1, "Disabled filter failed.");
            int threadCode = Task.Run(() => { try { world.Create(); return 0; } catch (EcsException error) { return error.Code; } }).GetAwaiter().GetResult();
            Require(threadCode == 4, "Foreign thread was not rejected.");
            world.Destroy(other); Require(!other.IsAlive, "Destroyed Entity is alive.");
            try { world.Get<LocalTransform>(other); throw new Exception("Stale Entity access succeeded."); } catch (EcsException) { }
            end(); Require(!entity.IsAlive, "Detached World kept an old Entity alive.");
            ulong next = begin(); Require(next != id, "Restart reused a World identity.");
            Require(!world.IsAlive(entity), "Old World alias after restart."); end();
            Console.WriteLine("ecs-managed-native-smoke: passed (ABI, UTF8, schema, value copies, native transforms, references, queries, owner checks, restart)");
            return 0;
        }
        finally { end(); NativeLibrary.Free(library); }
    }
}
