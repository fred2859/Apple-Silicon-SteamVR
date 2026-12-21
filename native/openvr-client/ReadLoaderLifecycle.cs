using System;
using System.Linq;
using Mono.Cecil;
class ReadLoader{
 static void Main(string[] args){using(var a=AssemblyDefinition.ReadAssembly(args[0])){
 foreach(var r in a.MainModule.AssemblyReferences)Console.WriteLine("REF "+r.FullName);
 foreach(var t in a.MainModule.Types.Where(t=>t.FullName=="Unity.XR.OpenVR.OpenVRLoader"||t.FullName=="Unity.XR.OpenVR.OpenVRSettings"||t.FullName=="Unity.XR.OpenVR.OpenVREvents")){
 Console.WriteLine("TYPE "+t.FullName);
 foreach(var n in t.NestedTypes){Console.WriteLine("NESTED "+n.FullName+" "+n.Attributes+" "+n.PackingSize);foreach(var f in n.Fields)Console.WriteLine(f.Name+" "+f.FieldType.FullName+" "+(f.HasConstant?f.Constant:"")+" "+f.MarshalInfo);}
 foreach(var m in t.Methods.Where(m=>m.HasBody&&new[]{"Initialize","Start","GetSettings","TickCallback","Awake","GetUserDefinedSettings","Update","CleanupTick","OnEnable","SetupFileSystemWatchers","PollEvents",".ctor","SetupFileSystemWatcher","WatchForReload","GetSettings","CleanupReloadWatcher"}.Contains(m.Name))){
 Console.WriteLine(m.FullName);foreach(var i in m.Body.Instructions)Console.WriteLine(i);}
 }
 }}
}
