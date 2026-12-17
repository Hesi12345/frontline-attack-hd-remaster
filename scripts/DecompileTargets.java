//Decompile selected functions. Args: <outDir> <target|@file>...
//Targets: addr:HEX str:EXACT strc:SUBSTR imp:ApiName ref:HEX callers:HEX scalar:HEX name:FuncName
//Options (inline as targets): --maxsize=N (default 40000 bytes) --max=N (per target, default 20)
//@category FrontlineAttack
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.data.StringDataInstance;
import java.io.*; import java.nio.file.*; import java.util.*;

public class DecompileTargets extends GhidraScript {
  long maxSize = 40000; int maxPer = 20;
  @Override protected void run() throws Exception {
    String[] a = getScriptArgs();
    if (a.length < 2) { printerr("usage: <outDir> <targets...>"); return; }
    File out = new File(a[0], currentProgram.getName()); out.mkdirs();
    List<String> targets = new ArrayList<>();
    for (int i = 1; i < a.length; i++) { String t = a[i];
      if (t.startsWith("@")) { for (String l : Files.readAllLines(Paths.get(t.substring(1)))) { l = l.trim(); if (!l.isEmpty() && !l.startsWith("#")) targets.add(l); } }
      else targets.add(t); }
    DecompInterface di = new DecompInterface();
    di.setOptions(new DecompileOptions()); di.toggleCCode(true); di.toggleSyntaxTree(true); di.setSimplificationStyle("decompile");
    if (!di.openProgram(currentProgram)) throw new Exception("Decompiler: " + di.getLastMessage());
    try (PrintWriter idx = new PrintWriter(new OutputStreamWriter(new FileOutputStream(new File(out, "_index.txt"), true), "UTF-8"))) {
      idx.println("# run " + new Date());
      for (String t : targets) {
        if (t.startsWith("--maxsize=")) { maxSize = Long.parseLong(t.substring(10)); continue; }
        if (t.startsWith("--max=")) { maxPer = Integer.parseInt(t.substring(6)); continue; }
        LinkedHashSet<Function> fs = resolve(t);
        idx.println("## " + t + " -> " + fs.size() + " function(s)");
        int n = 0;
        for (Function f : fs) {
          if (n++ >= maxPer) { idx.println("   ... truncated (--max=" + maxPer + ")"); break; }
          String fn = f.getEntryPoint() + "_" + f.getName().replaceAll("[^A-Za-z0-9_@]", "_") + ".c";
          long sz = f.getBody().getNumAddresses();
          String st = writeFunc(di, f, new File(out, fn), t, sz);
          idx.println(String.format("   %s size=%d %s -> %s [%s]", f.getEntryPoint(), sz, f.getName(), fn, st));
        }
      }
    } finally { di.dispose(); }
    println("DecompileTargets DONE " + currentProgram.getName());
  }
  void addContaining(Address from, LinkedHashSet<Function> fs, int depth) {
    Function f = getFunctionContaining(from);
    if (f != null) { if (f.isThunk()) fs.addAll(f.getCallingFunctions(monitor)); else fs.add(f); return; }
    if (depth > 0) for (Reference r : getReferencesTo(from)) addContaining(r.getFromAddress(), fs, depth - 1);
  }
  LinkedHashSet<Function> resolve(String t) throws Exception {
    LinkedHashSet<Function> fs = new LinkedHashSet<>();
    int c = t.indexOf(':'); if (c < 0) { printerr("bad target " + t); return fs; }
    String kind = t.substring(0, c), v = t.substring(c + 1);
    switch (kind) {
      case "addr": { Function f = getFunctionContaining(toAddr(Long.parseUnsignedLong(v, 16))); if (f != null) fs.add(f); else printerr("no function at " + v); break; }
      case "name": { for (Function f : getGlobalFunctions(v)) fs.add(f); break; }
      case "callers": { Function f = getFunctionContaining(toAddr(Long.parseUnsignedLong(v, 16))); if (f != null) fs.addAll(f.getCallingFunctions(monitor)); break; }
      case "ref": { for (Reference r : getReferencesTo(toAddr(Long.parseUnsignedLong(v, 16)))) addContaining(r.getFromAddress(), fs, 1); break; }
      case "str": case "strc": {
        DataIterator it = currentProgram.getListing().getDefinedData(true);
        while (it.hasNext() && !monitor.isCancelled()) { Data d = it.next();
          if (!StringDataInstance.isString(d)) continue;
          String s = StringDataInstance.getStringDataInstance(d).getStringValue(); if (s == null) continue;
          if (kind.equals("str") ? s.equals(v) : s.contains(v))
            for (Reference r : getReferencesTo(d.getAddress())) addContaining(r.getFromAddress(), fs, 1); }
        break; }
      case "imp": {
        SymbolIterator si = currentProgram.getSymbolTable().getExternalSymbols();
        while (si.hasNext()) { Symbol s = si.next(); if (!s.getName().equals(v)) continue;
          for (Reference r : getReferencesTo(s.getAddress())) addContaining(r.getFromAddress(), fs, 1); }
        break; }
      case "scalar": {
        long want = Long.parseUnsignedLong(v, 16);
        InstructionIterator ii = currentProgram.getListing().getInstructions(true);
        while (ii.hasNext() && !monitor.isCancelled()) { Instruction ins = ii.next();
          for (int i = 0; i < ins.getNumOperands(); i++) for (Object o : ins.getOpObjects(i))
            if (o instanceof Scalar && (((Scalar) o).getUnsignedValue() & 0xffffffffL) == want) addContaining(ins.getAddress(), fs, 0); }
        break; }
      default: printerr("unknown target kind " + t);
    }
    return fs;
  }
  String writeFunc(DecompInterface di, Function f, File file, String target, long sz) throws Exception {
    try (PrintWriter w = new PrintWriter(new OutputStreamWriter(new FileOutputStream(file), "UTF-8"))) {
      w.println("// Program : " + currentProgram.getName());
      w.println("// Target  : " + target);
      w.println("// Function: " + f.getName() + " @ " + f.getEntryPoint() + "  size=" + sz + " bytes");
      w.println("// Signature: " + f.getPrototypeString(false, false));
      w.print("// Callers : "); for (Function c : f.getCallingFunctions(monitor)) w.print(c.getEntryPoint() + " " + c.getName() + "; "); w.println();
      w.print("// Callees : "); for (Function c : f.getCalledFunctions(monitor)) w.print(c.getEntryPoint() + " " + c.getName(true) + "; "); w.println();
      w.println("// Strings referenced:");
      Set<String> seen = new LinkedHashSet<>();
      InstructionIterator ii = currentProgram.getListing().getInstructions(f.getBody(), true);
      while (ii.hasNext()) { Instruction ins = ii.next();
        for (Reference r : ins.getReferencesFrom()) { Data d = getDataAt(r.getToAddress());
          if (d != null && StringDataInstance.isString(d)) { String s = StringDataInstance.getStringDataInstance(d).getStringValue();
            if (s != null) seen.add(r.getToAddress() + " \"" + s.replace("\n","\\n").replace("\r","\\r") + "\""); } } }
      for (String s : seen) w.println("//   " + s);
      if (sz > maxSize) { w.println("// SKIPPED: function larger than --maxsize=" + maxSize); return "skipped-size"; }
      DecompileResults res = di.decompileFunction(f, 180, monitor);
      if (res != null && res.decompileCompleted()) { w.println(res.getDecompiledFunction().getC()); return "ok"; }
      w.println("// DECOMPILE FAILED: " + (res == null ? "null" : res.getErrorMessage())); return "failed";
    }
  }
}
