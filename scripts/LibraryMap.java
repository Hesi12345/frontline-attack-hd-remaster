//Estimate library vs game code ranges by referenced strings & CRT symbols.
//@category FrontlineAttack
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import ghidra.program.model.data.StringDataInstance;
import java.io.*;
import java.util.*;
import java.util.regex.*;

public class LibraryMap extends GhidraScript {
  static final String[] LIB_TAGS = {"ZLIB", "JPEG", "PNG", "D3DX", "DXERR", "CRT"};
  static final Pattern P_ZLIB = Pattern.compile("inflate|deflate|invalid distance|incorrect header check|invalid block type|oversubscribed|incompatible version|need dictionary|invalid literal/length|invalid stored block|Mark Adler|Jean-loup");
  static final Pattern P_JPEG = Pattern.compile("JPEG|Huffman|JFIF|APP14|SOF type|Component %d|quantization|scanlines|thumbnail image|Ss=%d");
  static final Pattern P_PNG  = Pattern.compile("libpng|PNG|png_|IHDR|IDAT|IEND|PLTE|gAMA|tRNS|sBIT|cHRM|zTXt|tEXt|CRC error");
  static final Pattern P_D3DX = Pattern.compile("D3DX|Assembly Error|technique|PIXELSHADER|VERTEXSHADER|ALPHAARG|ADDRESSU|ADDSIGNED|ANISOTROPIC|AnimationSet|AnimationKey|FrameTransformMatrix|MeshMaterialList|SkinWeights|xof ");
  static final Pattern P_DXERR= Pattern.compile("DirectDraw|DIRECTDRAW|DDERR_|D3DERR_|DSERR_|DIERR_");
  static final Pattern P_CRT  = Pattern.compile("R60\\d\\d|Runtime Error|Microsoft Visual C\\+\\+|__GLOBAL_HEAP|__MSVCRT_HEAP|TLOSS error|SING error|DOMAIN error|1#INF|1#QNAN|1#SNAN|1#IND|\\(null\\)|american english|GetLastActivePopup|bad allocation|Unknown exception");
  static final Pattern P_GAME = Pattern.compile("^translate|Textures\\\\|Players\\\\|Levels\\\\|Interface\\\\|Parameters\\\\|\\.tex$|\\.msh$|\\.wd$|Reality Pump|EarthNet|^C[A-Z][a-z]+[A-Za-z]*Data$|CToken::");

  static final long CLUSTER_GAP = 0x8000L;

  @Override protected void run() throws Exception {
    String[] args = getScriptArgs();
    File base = args.length > 0 ? new File(args[0])
      : new File(getSourceFile().getParentFile().getParentFile().getAbsolutePath(), "analysis");
    File outDir = new File(base, "libmap");
    outDir.mkdirs();
    File outFile = new File(outDir, currentProgram.getName() + ".txt");

    Listing listing = currentProgram.getListing();
    List<Function> funcs = new ArrayList<>();
    for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
      if (!f.isExternal()) funcs.add(f);
    }
    funcs.sort(Comparator.comparing(Function::getEntryPoint));

    Map<Function, Set<String>> fTags = new LinkedHashMap<>();
    Map<String, List<Function>> byTag = new LinkedHashMap<>();
    for (String t : LIB_TAGS) byTag.put(t, new ArrayList<>());
    byTag.put("GAME", new ArrayList<>());

    int thunks = 0;
    long totalBytes = 0, thunkBytes = 0;
    for (Function f : funcs) {
      long sz = f.getBody().getNumAddresses();
      totalBytes += sz;
      if (f.isThunk()) { thunks++; thunkBytes += sz; continue; }

      Set<String> tags = new LinkedHashSet<>();
      String fname = f.getName();
      if (f.getSymbol().getSource() != SourceType.DEFAULT &&
          (fname.startsWith("_") || fname.startsWith("Catch@") || fname.startsWith("Unwind@") || fname.equals("entry"))) {
        tags.add("CRT");
      }

      Set<String> strs = collectStrings(listing, f);
      for (String s : strs) {
        if (P_ZLIB.matcher(s).find()) tags.add("ZLIB");
        if (P_JPEG.matcher(s).find()) tags.add("JPEG");
        if (P_PNG.matcher(s).find()) tags.add("PNG");
        if (P_D3DX.matcher(s).find()) tags.add("D3DX");
        if (P_DXERR.matcher(s).find()) tags.add("DXERR");
        if (P_CRT.matcher(s).find()) tags.add("CRT");
        if (P_GAME.matcher(s).find()) tags.add("GAME");
      }

      if (!tags.isEmpty()) {
        fTags.put(f, tags);
        for (String t : tags) byTag.get(t).add(f);
      }
    }

    AddressSet libUnion = new AddressSet();
    StringBuilder clusterSb = new StringBuilder();
    for (String t : LIB_TAGS) {
      List<Function> list = byTag.get(t);
      if (list.isEmpty()) continue;
      List<List<Function>> clusters = new ArrayList<>();
      List<Function> cur = new ArrayList<>();
      cur.add(list.get(0));
      for (int i = 1; i < list.size(); i++) {
        Function prev = list.get(i - 1), nxt = list.get(i);
        long gap = nxt.getEntryPoint().subtract(prev.getBody().getMaxAddress());
        if (gap > CLUSTER_GAP) { clusters.add(cur); cur = new ArrayList<>(); }
        cur.add(nxt);
      }
      clusters.add(cur);

      for (List<Function> cl : clusters) {
        if (cl.size() < 3) continue;
        Address start = cl.get(0).getEntryPoint();
        Address end = cl.get(cl.size() - 1).getBody().getMaxAddress();
        int fnInRange = 0, gameInRange = 0;
        long bytesInRange = 0;
        for (Function f : funcs) {
          if (f.getEntryPoint().compareTo(start) >= 0 && f.getEntryPoint().compareTo(end) <= 0) {
            fnInRange++;
            bytesInRange += f.getBody().getNumAddresses();
            Set<String> ts = fTags.get(f);
            if (ts != null && ts.contains("GAME")) gameInRange++;
          }
        }
        libUnion.add(start, end);
        clusterSb.append(String.format("  %-6s %s - %s  tagged=%-4d funcs=%-5d bytes=%-8d game_tagged=%d%n",
          t, start, end, cl.size(), fnInRange, bytesInRange, gameInRange));
      }
    }

    int estLibFuncs = 0;
    long estLibBytes = 0;
    for (Function f : funcs) {
      if (!f.isThunk() && libUnion.contains(f.getEntryPoint())) {
        estLibFuncs++;
        estLibBytes += f.getBody().getNumAddresses();
      }
    }
    int nonThunk = funcs.size() - thunks;
    int estGameFuncs = nonThunk - estLibFuncs;
    long estGameBytes = (totalBytes - thunkBytes) - estLibBytes;

    // 0x10000 bucket histogram
    Map<Long, int[]> buckets = new TreeMap<>();
    String[] allTags = {"ZLIB", "JPEG", "PNG", "D3DX", "DXERR", "CRT", "GAME"};
    for (Function f : funcs) {
      long b = f.getEntryPoint().getOffset() & ~0xFFFFL;
      int[] arr = buckets.computeIfAbsent(b, k -> new int[1 + allTags.length]);
      arr[0]++;
      Set<String> ts = fTags.get(f);
      if (ts != null) {
        for (int i = 0; i < allTags.length; i++) {
          if (ts.contains(allTags[i])) arr[1 + i]++;
        }
      }
    }

    try (PrintWriter w = new PrintWriter(new OutputStreamWriter(new FileOutputStream(outFile), "UTF-8"))) {
      w.println("# LibraryMap of " + currentProgram.getName());
      w.println("# Total non-external funcs: " + funcs.size() + " (thunks: " + thunks + ", non-thunk: " + nonThunk + "), code bytes: " + totalBytes);
      w.println();
      w.println("=== TAG TOTALS ===");
      for (String t : allTags) {
        List<Function> l = byTag.get(t);
        if (l.isEmpty()) w.printf("  %-6s count=0%n", t);
        else w.printf("  %-6s count=%-4d min=%s max=%s%n", t, l.size(), l.get(0).getEntryPoint(), l.get(l.size()-1).getEntryPoint());
      }
      w.println();
      w.println("=== CLUSTERS (gap <= 0x" + Long.toHexString(CLUSTER_GAP) + ", >=3 tagged) ===");
      w.print(clusterSb.toString());
      w.println();
      w.println("=== ESTIMATE ===");
      w.println("  Non-thunk total : " + nonThunk + " funcs, " + (totalBytes - thunkBytes) + " bytes");
      w.println("  Est. libraries  : " + estLibFuncs + " funcs, " + estLibBytes + " bytes");
      w.println("  Est. game code  : " + estGameFuncs + " funcs, " + estGameBytes + " bytes");
      w.println("  Thunks          : " + thunks + " funcs, " + thunkBytes + " bytes");
      w.println();
      w.println("=== HISTOGRAM (0x10000 buckets) ===");
      w.println("  BUCKET     TOTAL  ZLIB JPEG PNG  D3DX DXER CRT  GAME");
      for (Map.Entry<Long, int[]> e : buckets.entrySet()) {
        int[] a = e.getValue();
        w.printf("  0x%08x %5d  %4d %4d %4d %4d %4d %4d %4d%n",
          e.getKey(), a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
      }
      w.println();
      w.println("=== TAGGED FUNCTIONS (non-GAME-only) ===");
      for (Map.Entry<Function, Set<String>> e : fTags.entrySet()) {
        Set<String> ts = e.getValue();
        if (ts.size() == 1 && ts.contains("GAME")) continue;
        Function f = e.getKey();
        w.printf("  %s %6d %-24s %s%n", f.getEntryPoint(), f.getBody().getNumAddresses(), String.join(",", ts), f.getName());
      }
    }
    println("LibraryMap DONE " + currentProgram.getName());
  }

  Set<String> collectStrings(Listing listing, Function f) {
    Set<String> res = new LinkedHashSet<>();
    InstructionIterator ii = listing.getInstructions(f.getBody(), true);
    while (ii.hasNext()) {
      Instruction ins = ii.next();
      for (Reference r : ins.getReferencesFrom()) {
        Data d = getDataAt(r.getToAddress());
        if (d == null) continue;
        if (StringDataInstance.isString(d)) {
          String s = StringDataInstance.getStringDataInstance(d).getStringValue();
          if (s != null) res.add(s);
        } else if (d.isPointer() && d.getValue() instanceof Address) {
          Data d2 = getDataAt((Address) d.getValue());
          if (d2 != null && StringDataInstance.isString(d2)) {
            String s = StringDataInstance.getStringDataInstance(d2).getStringValue();
            if (s != null) res.add(s);
          }
        }
      }
    }
    return res;
  }
}
