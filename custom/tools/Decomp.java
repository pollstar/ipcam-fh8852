// Decompiles the given functions into C and writes to a file.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.Address;
import java.io.*;
import java.util.*;

public class Decomp extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String outPath = args[0];
        Set<String> want = new HashSet<>();
        for (int i = 1; i < args.length; i++) want.add(args[i]);

        DecompInterface di = new DecompInterface();
        DecompileOptions opts = new DecompileOptions();
        di.setOptions(opts);
        di.openProgram(currentProgram);

        PrintWriter out = new PrintWriter(new FileWriter(outPath));
        FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
        int done = 0;
        while (it.hasNext()) {
            Function f = it.next();
            String nm = f.getName();
            if (!want.isEmpty() && !want.contains(nm)) continue;
            DecompileResults r = di.decompileFunction(f, 120, monitor);
            out.println("/* ===== " + nm + " @ " + f.getEntryPoint() + " ===== */");
            if (r != null && r.decompileCompleted()) {
                out.println(r.getDecompiledFunction().getC());
            } else {
                out.println("/* не удалось: " + (r == null ? "null" : r.getErrorMessage()) + " */");
            }
            out.println();
            done++;
        }
        out.close();
        println("готово функций: " + done);
        di.dispose();
    }
}
