// Prints the functions that reference a symbol by name.
// Run: -postScript SymRefs.java "name" ["name"...]
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.*;

public class SymRefs extends GhidraScript {
	@Override
	public void run() throws Exception {
		SymbolTable st = currentProgram.getSymbolTable();
		for (String name : getScriptArgs()) {
			for (Symbol s : st.getGlobalSymbols(name)) {
				println("SYMBOL " + name + " @ " + s.getAddress());
				for (Reference r : getReferencesTo(s.getAddress())) {
					Address from = r.getFromAddress();
					Function f = getFunctionContaining(from);
					println("   <- " + from + "  " +
						(f == null ? "(outside a function)" : f.getName()) +
						"  [" + r.getReferenceType() + "]");
				}
			}
		}
	}
}
