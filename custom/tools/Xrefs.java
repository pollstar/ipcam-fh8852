// Ищет функции, которые ссылаются на заданные строки.
// Запуск: -postScript Xrefs.java "подстрока" ["подстрока"...]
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
			println("СТРОКА " + d.getAddress() + " = " + s);
			for (Reference r : getReferencesTo(d.getAddress())) {
				Address from = r.getFromAddress();
				Function f = getFunctionContaining(from);
				println("   <- " + from + "  " +
					(f == null ? "(вне функции)" : f.getName()));
			}
		}
	}
}
