// Декомпилирует функции по имени ИЛИ адресу (0x...), без полного автоанализа.
// Для большого ipcam-stock.bin (автоанализ идёт больше 5 минут, так — 20 секунд):
//   analyzeHeadless ПРОЕКТ p -import ipcam-stock.bin -processor ARM:LE:32:v7 -noanalysis \
//       -scriptPath custom/tools -postScript DecompAt.java ВЫХОД.c имя 0xадрес ...
// Повторно: -process ipcam-stock.bin вместо -import. Адреса совпадают с objdump.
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
      if(ad==null){o.println("/* нет "+a[i]+" */");continue;}
      disassemble(ad); Function f=getFunctionAt(ad); if(f==null) f=createFunction(ad,null);
      if(f==null){o.println("/* не создана "+a[i]+" */");continue;}
      DecompileResults r=di.decompileFunction(f,60,monitor);
      o.println("/* ===== "+f.getName()+" @ "+ad+" ===== */");
      o.println(r.decompileCompleted()?r.getDecompiledFunction().getC():"/* не удалось: "+r.getErrorMessage()+" */");
    }
    o.close(); }
}
