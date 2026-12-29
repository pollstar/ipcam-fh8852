// Decompiles functions by name OR address (0x...), without full auto-analysis.
// For the large ipcam-stock.bin (auto-analysis takes over 5 minutes, this way — 20 seconds):
//   analyzeHeadless PROJECT p -import ipcam-stock.bin -processor ARM:LE:32:v7 -noanalysis \
//       -scriptPath custom/tools -postScript DecompAt.java OUTPUT.c name 0xaddress ...
// Again: -process ipcam-stock.bin instead of -import. Addresses match objdump.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.Address;
import ghidra.program.model.symbol.*;
import java.io.*;
public class DecompAt extends GhidraScript {
  public void run() throws Exception {
    String[] a=getScriptArgs(); PrintWriter o=new PrintWriter(new FileWriter(a[0]));
    DecompInterface di=new DecompInterface(); di.setOptions(new DecompileOptions()); di.openProgram(currentProgram);
    for(int i=1;i<a.length;i++){ Address ad=null;
      if(a[i].startsWith("0x")) ad=toAddr(a[i]);
      else { SymbolIterator it=currentProgram.getSymbolTable().getSymbols(a[i]); while(it.hasNext()){Symbol s=it.next(); if(!s.isExternal()){ad=s.getAddress();break;}} }
      if(ad==null){o.println("/* missing "+a[i]+" */");continue;}
      disassemble(ad); Function f=getFunctionAt(ad); if(f==null) f=createFunction(ad,null);
      if(f==null){o.println("/* not created "+a[i]+" */");continue;}
      DecompileResults r=di.decompileFunction(f,60,monitor);
      o.println("/* ===== "+f.getName()+" @ "+ad+" ===== */");
      o.println(r.decompileCompleted()?r.getDecompiledFunction().getC():"/* failed: "+r.getErrorMessage()+" */");
    }
    o.close(); }
}
