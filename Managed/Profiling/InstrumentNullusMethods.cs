using System;
using System.IO;
using System.Linq;
using Microsoft.Build.Framework;
using Mono.Cecil;
using Mono.Cecil.Cil;
using Mono.Cecil.Rocks;

public sealed class InstrumentNullusMethods : Microsoft.Build.Utilities.Task
{
    [Required] public string AssemblyPath { get; set; }
    [Required] public ITaskItem[] References { get; set; }

    public override bool Execute()
    {
        using (var resolver = new DefaultAssemblyResolver())
        {
            foreach (var folder in References.Select(item => Path.GetDirectoryName(item.GetMetadata("FullPath"))).Distinct())
                resolver.AddSearchDirectory(folder);
            bool symbols = File.Exists(Path.ChangeExtension(AssemblyPath, ".pdb"));
            var options = new ReaderParameters { InMemory = true, ReadSymbols = symbols, AssemblyResolver = resolver };
            using (var module = ModuleDefinition.ReadModule(AssemblyPath, options))
            {
                var runtime = module.AssemblyReferences.SingleOrDefault(r => r.Name == "Nullus.Managed");
                if (runtime == null)
                {
                    var reference = References.FirstOrDefault(item =>
                        string.Equals(Path.GetFileName(item.ItemSpec), "Nullus.Managed.dll", StringComparison.OrdinalIgnoreCase));
                    if (reference == null)
                    {
                        Log.LogError("Deep Profile requires a reference to Nullus.Managed.");
                        return false;
                    }
                    runtime = AssemblyNameReference.Parse(System.Reflection.AssemblyName.GetAssemblyName(reference.ItemSpec).FullName);
                    module.AssemblyReferences.Add(runtime);
                }
                var bridge = new TypeReference("Nullus", "ManagedProfile", module, runtime);
                var enter = new MethodReference("Enter", module.TypeSystem.Boolean, bridge);
                enter.Parameters.Add(new ParameterDefinition(module.TypeSystem.String));
                var exit = new MethodReference("Exit", module.TypeSystem.Void, bridge);
                exit.Parameters.Add(new ParameterDefinition(module.TypeSystem.Boolean));
                int count = 0;
                foreach (var type in module.GetTypes())
                {
                    foreach (var method in type.Methods)
                    {
                        if (!method.HasBody || method.Body.Instructions.Count == 0 || method.Name == ".cctor" ||
                            method.CustomAttributes.Any(a => a.AttributeType.FullName == "System.Runtime.InteropServices.UnmanagedCallersOnlyAttribute"))
                            continue;
                        if (method.Body.Instructions.Any(i => i.OpCode == OpCodes.Call &&
                            i.Operand is MethodReference reference && reference.FullName == enter.FullName))
                            continue;
                        Instrument(method, enter, exit);
                        ++count;
                    }
                }
                if (count > 0)
                    module.Write(AssemblyPath, new WriterParameters { WriteSymbols = symbols, DeterministicMvid = true });
                Log.LogMessage(MessageImportance.High, "Nullus Deep Profile instrumented {0} methods in {1}", count, module.Name);
            }
        }
        return true;
    }

    private static void Instrument(MethodDefinition method, MethodReference enter, MethodReference exit)
    {
        var body = method.Body;
        body.SimplifyMacros();
        var il = body.GetILProcessor();
        var first = body.Instructions[0];
        var active = new VariableDefinition(method.Module.TypeSystem.Boolean);
        body.Variables.Add(active);
        var result = method.ReturnType.MetadataType == MetadataType.Void ? null : new VariableDefinition(method.ReturnType);
        if (result != null)
            body.Variables.Add(result);

        var name = method.DeclaringType.FullName + "::" + method.Name + "(" +
            string.Join(",", method.Parameters.Select(p => p.ParameterType.FullName)) + ")";
        il.InsertBefore(first, il.Create(OpCodes.Ldstr, name));
        il.InsertBefore(first, il.Create(OpCodes.Call, enter));
        il.InsertBefore(first, il.Create(OpCodes.Stloc, active));

        // Keep the original return instruction as a branch target. Every exit passes through the outer finally.
        var done = result == null ? il.Create(OpCodes.Ret) : il.Create(OpCodes.Ldloc, result);
        foreach (var instruction in body.Instructions.ToArray())
        {
            if (instruction.OpCode == OpCodes.Tail)
                instruction.OpCode = OpCodes.Nop;
            if (instruction.OpCode != OpCodes.Ret)
                continue;
            if (result == null)
            {
                instruction.OpCode = OpCodes.Leave;
                instruction.Operand = done;
            }
            else
            {
                instruction.OpCode = OpCodes.Stloc;
                instruction.Operand = result;
                il.InsertAfter(instruction, il.Create(OpCodes.Leave, done));
            }
        }
        var cleanup = il.Create(OpCodes.Ldloc, active);
        foreach (var handler in body.ExceptionHandlers)
        {
            if (handler.TryEnd == null)
                handler.TryEnd = cleanup;
            if (handler.HandlerEnd == null)
                handler.HandlerEnd = cleanup;
        }
        il.Append(cleanup);
        il.Emit(OpCodes.Call, exit);
        il.Emit(OpCodes.Endfinally);
        il.Append(done);
        if (result != null)
            il.Emit(OpCodes.Ret);
        body.ExceptionHandlers.Add(new ExceptionHandler(ExceptionHandlerType.Finally)
        {
            TryStart = first,
            TryEnd = cleanup,
            HandlerStart = cleanup,
            HandlerEnd = done
        });
        body.OptimizeMacros();
    }
}
