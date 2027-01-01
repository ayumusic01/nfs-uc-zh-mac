#!/usr/bin/env python3
"""Split the giant generated nfsuc_register.cpp into parallel compilable chunks."""
import re, sys, os
from pathlib import Path

root = Path(__file__).resolve().parent
reg = root / "generated/default/nfsuc_register.cpp"
out_dir = root / "src/register_chunks"
out_dir.mkdir(parents=True, exist_ok=True)
N = int(sys.argv[1]) if len(sys.argv) > 1 else 48

text = reg.read_text()
m = re.search(r'void nfsuc_RegisterFunctions\(rex::kernel::IFunctionRegistrar\* registrar\) \{\n(.*)\n\}\s*$', text, re.S)
assert m, "unexpected register layout"
body = m.group(1)
lines = [l for l in body.split("\n") if l.strip()]
lines = [l for l in lines if l.startswith("  registrar->SetFunction(")]
print("entries:", len(lines), "N:", N)
for f in out_dir.glob("*.cpp"): f.unlink()
per = (len(lines) + N - 1) // N
for i in range(N):
    part = lines[i*per:(i+1)*per]
    if not part: continue
    src = (
        '// Generated split of nfsuc_register.cpp (see tools_split_register.py)\n'
        '#include "nfsuc_init.h"\n'
        '#include <rex/kernel/function_dispatcher.h>\n'
        '#include <rex/kernel/module.h>\n\n'
        f'void nfsuc_register_chunk_{i}(rex::kernel::IFunctionRegistrar* registrar) {{\n'
        + "\n".join(part) + "\n}\n"
    )
    (out_dir / f"nfsuc_register_chunk_{i}.cpp").write_text(src)
decls = "\n".join(f"void nfsuc_register_chunk_{i}(rex::kernel::IFunctionRegistrar* registrar);" for i in range(N))
calls = "\n".join(f"  nfsuc_register_chunk_{i}(registrar);" for i in range(N))
reg.write_text(
    '// ReXGlue Generated - nfsuc Function Registration (dispatcher; chunks in src/register_chunks)\n'
    '#include "nfsuc_init.h"\n'
    '#include <rex/kernel/function_dispatcher.h>\n'
    '#include <rex/kernel/module.h>\n\n' + decls + "\n\n"
    'void nfsuc_RegisterFunctions(rex::kernel::IFunctionRegistrar* registrar) {\n' + calls + "\n}\n"
)
print("chunks written to", out_dir)
