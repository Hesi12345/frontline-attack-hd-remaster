//Apply proposed function and global data symbols from a CSV file (address,proposed_name,evidence).
//Args: <csvPath> [--dry-run]
//@category FrontlineAttack
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;

public class ApplySymbols extends GhidraScript {

  @Override
  protected void run() throws Exception {
    String[] args = getScriptArgs();
    if (args.length < 1) {
      printerr("Usage: ApplySymbols.java <csvPath> [--dry-run]");
      return;
    }
    Path csvPath = Paths.get(args[0]);
    boolean dryRun = args.length > 1 && "--dry-run".equalsIgnoreCase(args[1]);

    List<String> lines = Files.readAllLines(csvPath, StandardCharsets.UTF_8);
    int renamedFuncs = 0, labeledData = 0, skipped = 0, skippedProtected = 0, errors = 0;

    println("ApplySymbols (" + (dryRun ? "DRY-RUN" : "APPLY") + ") -> " + currentProgram.getName()
        + " from " + csvPath);

    SymbolTable st = currentProgram.getSymbolTable();
    Listing listing = currentProgram.getListing();

    for (int i = 0; i < lines.size(); i++) {
      String raw = lines.get(i).trim();
      if (raw.isEmpty() || raw.startsWith("#")) continue;
      List<String> cols = parseCsvLine(raw);
      if (cols.size() < 2) continue;
      if (i == 0 && "address".equalsIgnoreCase(cols.get(0).trim())) continue;

      String addrStr = cols.get(0).trim();
      String proposed = cols.get(1).trim();
      String evidence = cols.size() >= 3 ? cols.get(2).trim() : "";

      Address addr;
      try {
        addr = toAddr(Long.parseUnsignedLong(addrStr, 16));
      } catch (Exception ex) {
        printerr("Bad address line " + (i + 1) + ": " + addrStr);
        errors++;
        continue;
      }

      Function fn = getFunctionAt(addr);
      if (fn != null) {
        SourceType src = fn.getSymbol().getSource();
        String cur = fn.getName();
        if (proposed.equals(cur)) {
          println("  [SKIP-SAME] " + addr + " func=" + cur);
          skipped++;
        } else if (src == SourceType.IMPORTED) {
          println("  [SKIP-IMPORTED] " + addr + " keep=" + cur + " (proposed=" + proposed + ")");
          skippedProtected++;
        } else if (src != SourceType.DEFAULT) {
          println("  [SKIP-PROTECTED] " + addr + " keep=" + cur + " [" + src + "] (proposed=" + proposed + ")");
          skippedProtected++;
        } else {
          println("  [RENAME-FUNC] " + addr + " " + cur + " -> " + proposed);
          if (!dryRun) {
            fn.setName(proposed, SourceType.USER_DEFINED);
            if (!evidence.isEmpty()) {
              fn.setComment(evidence);
            }
          }
          renamedFuncs++;
        }
        continue;
      }

      Symbol sym = st.getPrimarySymbol(addr);
      if (sym == null || sym.getSource() == SourceType.DEFAULT) {
        String cur = sym == null ? "<none>" : sym.getName();
        println("  [LABEL-DATA] " + addr + " " + cur + " -> " + proposed);
        if (!dryRun) {
          st.createLabel(addr, proposed, SourceType.USER_DEFINED);
          Symbol newSym = st.getPrimarySymbol(addr);
          if (newSym != null) {
            newSym.setPrimary();
          }
          if (!evidence.isEmpty()) {
            listing.setComment(addr, CodeUnit.EOL_COMMENT, evidence);
          }
        }
        labeledData++;
      } else if (proposed.equals(sym.getName())) {
        println("  [SKIP-SAME] " + addr + " sym=" + sym.getName());
        skipped++;
      } else {
        println("  [SKIP-PROTECTED] " + addr + " keep=" + sym.getName() + " [" + sym.getSource() + "] (proposed=" + proposed + ")");
        skippedProtected++;
      }
    }

    println(String.format(
        "ApplySymbols DONE (%s): renamedFuncs=%d, labeledData=%d, skipped=%d, skippedProtected=%d, errors=%d",
        dryRun ? "DRY-RUN" : "APPLIED", renamedFuncs, labeledData, skipped, skippedProtected, errors));
  }

  private static List<String> parseCsvLine(String line) {
    List<String> out = new ArrayList<>();
    StringBuilder sb = new StringBuilder();
    boolean inQuotes = false;
    for (int i = 0; i < line.length(); i++) {
      char c = line.charAt(i);
      if (c == '"') {
        if (inQuotes && i + 1 < line.length() && line.charAt(i + 1) == '"') {
          sb.append('"');
          i++;
        } else {
          inQuotes = !inQuotes;
        }
      } else if (c == ',' && !inQuotes) {
        out.add(sb.toString());
        sb.setLength(0);
      } else {
        sb.append(c);
      }
    }
    out.add(sb.toString());
    return out;
  }
}
