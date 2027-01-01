import com.android.tools.smali.dexlib2.*;
import com.android.tools.smali.dexlib2.builder.MutableMethodImplementation;
import com.android.tools.smali.dexlib2.builder.instruction.*;
import com.android.tools.smali.dexlib2.iface.*;
import com.android.tools.smali.dexlib2.iface.instruction.*;
import com.android.tools.smali.dexlib2.iface.reference.FieldReference;
import com.android.tools.smali.dexlib2.immutable.*;
import com.android.tools.smali.dexlib2.immutable.reference.*;
import com.android.tools.smali.dexlib2.writer.io.FileDataStore;
import com.android.tools.smali.dexlib2.writer.pool.DexPool;
import java.io.File;
import java.util.*;

/** AndroidJava IN.jar HOOKS.dex OUTFOLDER, see android_java.py. Writes those dex files of IN.jar that change. */
public class AndroidJava {
	record Hook(Method with, String target, List<? extends CharSequence> parameters) {}

	static ImmutableMethod copy(Method m, String name, MethodImplementation code) {
		return new ImmutableMethod(m.getDefiningClass(), name, m.getParameters(), m.getReturnType(), m.getAccessFlags(), m.getAnnotations(), m.getHiddenApiRestrictions(), code);
	}

	/** Calls the hook with all that the function gets, and gives back what it returns */
	static MethodImplementation call(Method with) {
		int size = 0;
		for (CharSequence p : with.getParameterTypes()) size += p.charAt(0) == 'J' || p.charAt(0) == 'D' ? 2 : 1;
		MutableMethodImplementation code = new MutableMethodImplementation(size);
		code.addInstruction(new BuilderInstruction3rc(Opcode.INVOKE_STATIC_RANGE, 0, size, ImmutableMethodReference.of(with)));
		char kind = with.getReturnType().charAt(0);
		if (kind == 'V') {
			code.addInstruction(new BuilderInstruction10x(Opcode.RETURN_VOID));
		} else if (kind == 'L') {
			code.addInstruction(new BuilderInstruction11x(Opcode.MOVE_RESULT_OBJECT, 0));
			code.addInstruction(new BuilderInstruction11x(Opcode.RETURN_OBJECT, 0));
		} else {
			throw new IllegalArgumentException("no such hook yet: " + with);
		}
		return code;
	}

	public static void main(String[] a) throws Exception {
		Opcodes android13 = Opcodes.forApi(33);
		Map<String, List<Hook>> hooks = new HashMap<>();
		Map<String, Set<FieldReference>> fields = new HashMap<>();
		DexFile more = DexFileFactory.loadDexFile(new File(a[1]), android13);
		Set<String> own = new HashSet<>();
		for (ClassDef c : more.getClasses()) own.add(c.getType());
		for (ClassDef c : more.getClasses()) for (Method m : c.getMethods()) {
			if ((c.getAccessFlags() & 1) != 0 && (m.getAccessFlags() & 9) == 9) {
				List<? extends CharSequence> p = m.getParameterTypes();
				hooks.computeIfAbsent(p.get(0).toString(), k -> new ArrayList<>()).add(new Hook(m, m.getName(), p.subList(1, p.size())));
			}
			if (m.getImplementation() != null) for (Instruction i : m.getImplementation().getInstructions())
				if (i instanceof ReferenceInstruction r && r.getReference() instanceof FieldReference f && f.getName().equals("mKept") && !own.contains(f.getDefiningClass()))
					fields.computeIfAbsent(f.getDefiningClass(), k -> new HashSet<>()).add(ImmutableFieldReference.of(f));
		}
		int done = 0;
		MultiDexContainer<? extends DexFile> jar = DexFileFactory.loadDexContainer(new File(a[0]), android13);
		for (String name : jar.getDexEntryNames()) {
			DexFile dex = jar.getEntry(name).getDexFile();
			List<ClassDef> classes = new ArrayList<>();
			boolean changed = false;
			for (ClassDef c : dex.getClasses()) {
				List<Hook> here = hooks.getOrDefault(c.getType(), List.of());
				if (here.isEmpty() && !fields.containsKey(c.getType())) {
					classes.add(c);
					continue;
				}
				changed = true;
				List<Method> methods = new ArrayList<>();
				for (Method m : c.getMethods()) {
					Hook h = here.stream().filter(x -> x.target.equals(m.getName()) && x.parameters.toString().equals(m.getParameterTypes().toString()) && x.with.getReturnType().equals(m.getReturnType())).findAny().orElse(null);
					if (h == null) {
						methods.add(m);
						continue;
					}
					methods.add(copy(m, "was$" + m.getName(), m.getImplementation()));
					methods.add(copy(m, m.getName(), call(h.with)));
					System.out.println(c.getType() + "->" + m.getName() + m.getParameterTypes() + " asks " + h.with.getDefiningClass());
					done++;
				}
				List<Field> all = new ArrayList<>();
				c.getFields().forEach(all::add);
				for (FieldReference f : fields.getOrDefault(c.getType(), Set.of())) all.add(new ImmutableField(f.getDefiningClass(), f.getName(), f.getType(), AccessFlags.PUBLIC.getValue() | AccessFlags.VOLATILE.getValue() | AccessFlags.TRANSIENT.getValue(), null, null, Set.of(HiddenApiRestriction.BLACKLIST)));
				classes.add(new ImmutableClassDef(c.getType(), c.getAccessFlags(), c.getSuperclass(), c.getInterfaces(), c.getSourceFile(), c.getAnnotations(), all, methods));
			}
			if (!changed) continue;
			DexPool out = new DexPool(android13);
			for (ClassDef c : classes) out.internClass(c);
			out.writeTo(new FileDataStore(new File(a[2], name)));
		}
		int wanted = hooks.values().stream().mapToInt(List::size).sum();
		if (done != wanted) throw new IllegalStateException(done + " of " + wanted + " functions found");
	}
}
