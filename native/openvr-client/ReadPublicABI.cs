using System;
using System.Linq;
using Mono.Cecil;
class ReadPublicABI {
 static int Main(string[] args){
  foreach(string path in args){
   using(var a=AssemblyDefinition.ReadAssembly(path)){
    Console.WriteLine("ASSEMBLY "+a.Name.Name);
    foreach(var t in a.MainModule.Types.Where(x=>x.FullName=="Valve.VR.OpenVR"||x.FullName.StartsWith("Valve.VR.IVR")||x.FullName=="Unity.XR.OpenVR.OpenVRLoader")){
     foreach(var f in t.Fields.Where(x=>x.HasConstant&&x.Name.EndsWith("_Version")))Console.WriteLine("VERSION "+f.Name+" "+f.Constant);
     if(t.Name.EndsWith("_FnTable")&&(t.Name.Contains("System")||t.Name.Contains("Input")||t.Name.Contains("Compositor")||t.Name.Contains("RenderModels")||t.Name.Contains("Overlay"))){
      Console.WriteLine("TABLE "+t.Name+" "+t.Fields.Count);
      for(int i=0;i<t.Fields.Count;i++)Console.WriteLine(i+" "+t.Fields[i].Name);
     }
     if(t.FullName=="Unity.XR.OpenVR.OpenVRLoader")foreach(var n in t.NestedTypes.Where(x=>x.Name=="UserDefinedSettings"||x.Name=="TickCallbackDelegate")){
      Console.WriteLine("LAYOUT "+n.Name+" pack="+n.PackingSize);
      foreach(var f in n.Fields)Console.WriteLine(f.Name+" "+f.FieldType.FullName);
      foreach(var m in n.Methods.Where(x=>x.Name=="Invoke"))Console.WriteLine(m.FullName);
     }
    }
   }
  }
  return 0;
 }
}
