//Recon export: imports, strings, functions, classes, summary.
//@category FrontlineAttack
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.address.*;
import ghidra.program.model.data.StringDataInstance;
import java.io.*;
import java.util.*;
import java.util.regex.*;

public class ExportRecon extends GhidraScript {
  static final String[] TAGS = {"PROT","FILE","PATH","REG","ERR","GFX","CLASS","FMT"};
  static final Pattern P_PROT = Pattern.compile("(?i)safedisc|securom|starforce|laserlock|upx|aspack|asprotect|armadillo|tages|protect|secdrv|clcd|cms_|dplayerx|drvmgt|\\.icd\\b|cd-?rom|insert.*(cd|disc)|original disc|no cd");
  static final Pattern P_FILE = Pattern.compile("(?i)\\.(wd|wd1|ex1|ex2|exe|dll|ini|cfg|txt|log|bmp|tga|dds|jpg|jpeg|png|pcx|tex|msh|mesh|bin|dat|lnd|lev|map|mis|wav|mp3|ogg|mid|bik|avi|mpg|smk|fx|vsh|psh|sha|scr|ec|eco|fnt|ttf|reg|htm|html|sav|dmp|tmp)\\b");
  static final Pattern P_PATH = Pattern.compile("[\\\\/]|^[A-Za-z]:");
  static final Pattern P_REG  = Pattern.compile("(?i)^software\\\\|HKEY_|^SYSTEM\\\\");
  static final Pattern P_ERR  = Pattern.compile("(?i)error|fail|cannot|can't|couldn|unable|invalid|assert|warning|not found|missing|exception|corrupt|out of memory|required");
  static final Pattern P_GFX  = Pattern.compile("(?i)direct|d3d|ddraw|dsound|dinput|dplay|dpn|opengl|texture|shader|vertex|resolution|width|height|refresh|bitdepth|renderer|fullscreen|bink|miles|mss|eax|a3d|sound|music|video|network|tcp|udp|lobby|multiplayer|server|client");
  static final Pattern P_CLASS= Pattern.compile("^\\.\\?A[VUW]|::|^C[A-Z][a-z][A-Za-z0-9]+$|^I[A-Z][a-z][A-Za-z0-9]+$");
  static final Pattern P_FMT  = Pattern.compile("%[-0-9.]*[sdifuxXcp]");

  @Override protected void run() throws Exception {
    String[] args = getScriptArgs();
    File base = args.length > 0 ? new File(args[0])
      : new File(getSourceFile().getParentFile().getParentFile().getAbsolutePath(), "analysis");
    File out = new File(base, currentProgram.getName()); out.mkdirs();
    println("ExportRecon -> " + out.getAbsolutePath());
    summary(new File(out,"summary.txt")); imports(new File(out,"imports.txt"));
    strings(new File(out,"strings.txt")); functions(new File(out,"functions.txt"));
    classes(new File(out,"classes.txt"));
    println("ExportRecon DONE " + currentProgram.getName());
  }
  PrintWriter open(File f) throws IOException {
    return new PrintWriter(new BufferedWriter(new OutputStreamWriter(new FileOutputStream(f), "UTF-8")));
  }
  void summary(File f) throws Exception {
    Program p = currentProgram;
    try (PrintWriter w = open(f)) {
      w.println("Program: "+p.getName()); w.println("Path: "+p.getExecutablePath());
      w.println("Format: "+p.getExecutableFormat()); w.println("Language: "+p.getLanguageID()+"  CompilerSpec: "+p.getCompilerSpec().getCompilerSpecID());
      w.println("Compiler (Ghidra): "+p.getCompiler()); w.println("ImageBase: "+p.getImageBase());
      w.println("MD5: "+p.getExecutableMD5()); w.println("SHA256: "+p.getExecutableSHA256());
      w.println("Functions: "+p.getFunctionManager().getFunctionCount()); w.println();
      w.println("Memory blocks (name start-end size perms init entropy[bits/byte]):");
      for (MemoryBlock b : p.getMemory().getBlocks()) {
        String perms=(b.isRead()?"r":"-")+(b.isWrite()?"w":"-")+(b.isExecute()?"x":"-");
        String ent="n/a"; if (b.isInitialized()) { try { ent=String.format("%.3f", entropy(b)); } catch(Exception e){} }
        w.printf("  %-12s %s-%s size=0x%X %s init=%b entropy=%s%n", b.getName(), b.getStart(), b.getEnd(), b.getSize(), perms, b.isInitialized(), ent);
      }
      AddressIterator it = p.getSymbolTable().getExternalEntryPointIterator();
      while (it.hasNext()) { Address a = it.next(); MemoryBlock mb = p.getMemory().getBlock(a);
        w.println("Entry point: "+a+" in "+(mb==null?"?":mb.getName())); }
    }
  }
  double entropy(MemoryBlock b) throws Exception {
    long size=Math.min(b.getSize(),64L*1024*1024), done=0; long[] c=new long[256]; byte[] buf=new byte[65536];
    while (done<size) { int n=(int)Math.min(buf.length,size-done); int got=b.getBytes(b.getStart().add(done),buf,0,n);
      if (got<=0) break; for (int i=0;i<got;i++) c[buf[i]&0xff]++; done+=got; }
    double e=0; for (long x:c) if (x>0){ double pr=(double)x/done; e-=pr*Math.log(pr)/Math.log(2);} return e;
  }
  void imports(File f) throws Exception {
    ExternalManager em=currentProgram.getExternalManager(); ReferenceManager rm=currentProgram.getReferenceManager();
    String[] libs=em.getExternalLibraryNames(); Arrays.sort(libs,String.CASE_INSENSITIVE_ORDER);
    StringBuilder body=new StringBuilder(); int total=0;
    for (String lib:libs) { List<String> lines=new ArrayList<>(); ExternalLocationIterator it=em.getExternalLocations(lib);
      while (it.hasNext()) { ExternalLocation loc=it.next(); String name=loc.getLabel(); String orig=loc.getOriginalImportedName();
        lines.add(String.format("    %-44s%s xrefs~%d", name, (orig!=null&&!orig.equals(name))?" [orig:"+orig+"]":"", iatXrefs(loc.getSymbol(),rm))); }
      Collections.sort(lines,String.CASE_INSENSITIVE_ORDER); total+=lines.size();
      body.append(lib).append("  (").append(lines.size()).append(" functions)\n"); for (String l:lines) body.append(l).append('\n'); body.append('\n'); }
    try (PrintWriter w=open(f)) { w.println("# Imports of "+currentProgram.getName()+" | libraries: "+libs.length+", functions: "+total);
      w.println("# Libraries: "+String.join(", ",libs)); w.println("# xrefs~ = approx. code refs via IAT (-1 = unknown)"); w.println(); w.print(body); }
  }
  int iatXrefs(Symbol s, ReferenceManager rm) {
    try { int n=0; ReferenceIterator ri=rm.getReferencesTo(s.getAddress());
      while (ri.hasNext()) n+=rm.getReferenceCountTo(ri.next().getFromAddress()); return n; } catch(Exception e){ return -1; }
  }
  void strings(File f) throws Exception {
    ReferenceManager rm=currentProgram.getReferenceManager(); Memory mem=currentProgram.getMemory();
    List<String> all=new ArrayList<>(); Map<String,List<String>> by=new LinkedHashMap<>(); for (String t:TAGS) by.put(t,new ArrayList<>());
    DataIterator it=currentProgram.getListing().getDefinedData(true);
    while (it.hasNext()) { Data d=it.next();
      if (!StringDataInstance.isString(d)) continue;
      String s;
      try { s=StringDataInstance.getStringDataInstance(d).getStringValue(); } catch(Exception e){ continue; }
      if (s==null) continue; s=s.replace("\r","\\r").replace("\n","\\n").replace("\t","\\t"); if (s.trim().length()<4) continue;
      List<String> tags=new ArrayList<>();
      if (P_PROT.matcher(s).find()) tags.add("PROT"); if (P_FILE.matcher(s).find()) tags.add("FILE");
      if (P_PATH.matcher(s).find()) tags.add("PATH"); if (P_REG.matcher(s).find()) tags.add("REG");
      if (P_ERR.matcher(s).find()) tags.add("ERR"); if (P_GFX.matcher(s).find()) tags.add("GFX");
      if (P_CLASS.matcher(s).find()) tags.add("CLASS"); if (P_FMT.matcher(s).find()) tags.add("FMT");
      MemoryBlock mb=mem.getBlock(d.getAddress());
      String line=String.format("%s %-6s %-14s xrefs=%-3d %-20s \"%s\"", d.getAddress(), mb==null?"?":mb.getName(), d.getDataType().getName(), rm.getReferenceCountTo(d.getAddress()), String.join(",",tags), s);
      all.add(line); for (String t:tags) by.get(t).add(line); }
    try (PrintWriter w=open(f)) {
      w.println("# Strings of "+currentProgram.getName()+" | total: "+all.size());
      for (String t:TAGS) w.println("#   ["+t+"] "+by.get(t).size()); w.println();
      for (String t:TAGS) { w.println("=== ["+t+"] ("+by.get(t).size()+") ==="); for (String l:by.get(t)) w.println(l); w.println(); }
      w.println("=== ALL STRINGS (by address) ==="); for (String l:all) w.println(l); }
  }
  void functions(File f) throws Exception {
    List<Function> fs=new ArrayList<>(); for (Function fn:currentProgram.getFunctionManager().getFunctions(true)) fs.add(fn);
    int def=0,thunk=0,named=0; long code=0;
    for (Function fn:fs){ code+=fn.getBody().getNumAddresses(); if (fn.isThunk()) thunk++; else if (fn.getSymbol().getSource()==SourceType.DEFAULT) def++; else named++; }
    try (PrintWriter w=open(f)) {
      w.println("# Functions of "+currentProgram.getName()+" | total: "+fs.size()+", named: "+named+", default(FUN_): "+def+", thunks: "+thunk+", code bytes: "+code);
      w.println("# Columns: address  size  xrefs  kind(source)  name"); w.println();
      List<Function> s=new ArrayList<>(fs); s.sort((a,b)->Long.compare(b.getBody().getNumAddresses(),a.getBody().getNumAddresses()));
      w.println("=== TOP 200 LARGEST ==="); for (int i=0;i<Math.min(200,s.size());i++) w.println(row(s.get(i))); w.println();
      w.println("=== NAMED (non-default, non-thunk) ==="); for (Function fn:fs) if(!fn.isThunk()&&fn.getSymbol().getSource()!=SourceType.DEFAULT) w.println(row(fn)); w.println();
      s.sort((a,b)->Integer.compare(b.getSymbol().getReferenceCount(),a.getSymbol().getReferenceCount()));
      w.println("=== TOP 100 MOST REFERENCED ==="); for (int i=0;i<Math.min(100,s.size());i++) w.println(row(s.get(i))); w.println();
      w.println("=== ALL (by address) ==="); for (Function fn:fs) w.println(row(fn)); }
  }
  String row(Function fn){ return String.format("%s %8d %5d %-10s %s", fn.getEntryPoint(), fn.getBody().getNumAddresses(), fn.getSymbol().getReferenceCount(), fn.isThunk()?"THUNK":fn.getSymbol().getSource().toString(), fn.getName(true)); }
  void classes(File f) throws Exception {
    List<String> n=new ArrayList<>(); Iterator<GhidraClass> it=currentProgram.getSymbolTable().getClassNamespaces();
    while (it.hasNext()) n.add(it.next().getName(true)); Collections.sort(n);
    try (PrintWriter w=open(f)) { w.println("# Class namespaces (RTTI etc.) of "+currentProgram.getName()+": "+n.size()); for (String s:n) w.println(s); }
  }
}
