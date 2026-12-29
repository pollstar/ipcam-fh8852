// Finds functions that reference the given strings.
// Run: -postScript Xrefs.java "substring" ["substring"...]
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.data.StringDataInstance;

public class Xrefs extends GhidraScript {
	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		DataIterator it = currentProgram.getListing().getDefinedData(true);
		while (it.hasNext()) {
			Data d = it.next();
			if (!d.hasStringValue())
				continue;
			String s = d.getDefaultValueRepresentation();
			boolean hit = false;
			for (String a : args)
				if (s.toLowerCase().contains(a.toLowerCase()))
					hit = true;
			if (!hit)
				continue;
			println("STRING " + d.getAddress() + " = " + s);
			for (Reference r : getReferencesTo(d.getAddress())) {
				Address from = r.getFromAddress();
				Function f = getFunctionContaining(from);
				println("   <- " + from + "  " +
					(f == null ? "(outside a function)" : f.getName()));
			}
		}
	}
}
