#!/usr/bin/env python3
"""Post-process ReXGlue-generated code for NFS Undercover (45410876).

NFS Undercover uses an Xbox 360 style non-local context switch (setjmp/longjmp
via sub_82D335D0 / sub_82D33CF0). ReXGlue 0.16.1 leaves RtlUnwind and
__C_specific_handler unimplemented, so the guest's SEH unwinding target
0x82AC8784 is a mid-function label inside sub_82AC8730 rather than a PPCFunc.

This script:
  1. Splits sub_82AC8730 into an impl with a `resume_at_82AC8784` entry.
  2. Adds a local try/catch loop *after* the function prologue so a guest
     context switch restores PPCContext without re-executing the -2112(r1)
     stack allocation (which would exhaust the 256 KiB guest stack).
  3. Exports sub_82AC8730_resume_82AC8784 for game_fibers.cpp's fiber target
     resolution.

It is idempotent: running it on an already-patched tree is a no-op.
"""

import sys
from pathlib import Path

TARGET = "sub_82AC8730"
RESUME_LABEL = "loc_82AC8784"
EARLY_LABEL = "loc_82AC8A0C_EARLY"


def patch(path: Path) -> bool:
    text = path.read_text()
    if "sub_82AC8730_resume_82AC8784" in text:
        return False

    start_marker = f"DEFINE_REX_FUNC({TARGET}) {{\n"
    idx = text.find(start_marker)
    if idx < 0:
        return False

    # Find the end of this function: next top-level DEFINE_REX_FUNC or EOF.
    body_start = idx + len(start_marker)
    next_fn = text.find("\nDEFINE_REX_FUNC(", body_start)
    body_end = next_fn + 1 if next_fn >= 0 else len(text)
    body = text[body_start:body_end]

    if "REX_FUNC_PROLOGUE();" not in body:
        raise RuntimeError(f"unexpected body layout in {path}")
    body = body.replace("\tREX_FUNC_PROLOGUE();\n", "", 1)
    body = body.replace("\tu32 ea{};\n", "", 1)
    body = body.replace("goto loc_82AC8A0C;", f"goto {EARLY_LABEL};")

    label_marker = "\t// cmpwi r3,0\n"
    label_idx = body.find(label_marker)
    if label_idx < 0:
        raise RuntimeError(f"catch label {RESUME_LABEL} body not found in {path}")
    body = (
        body[:label_idx]
        + f"{RESUME_LABEL}:\n\tfor (;;) {{\n\ttry {{\n"
        + body[label_idx:]
    )

    # Strip the final closing brace of the function body and append the
    # catch handler + early-exit label + wrapper definitions.
    stripped = body.rstrip()
    assert stripped.endswith("}"), f"unexpected function tail in {path}"
    stripped = stripped[:-1].rstrip("\n")
    suffix = (
        "\t} catch (...) {\n"
        "\t\tif (RestoreGuestContextSwitch(ctx)) continue;\n"
        "\t\tthrow;\n"
        "\t}\n"
        "\t}\n"
        f"{EARLY_LABEL}:\n"
        "\tctx.r3.s64 = -2147483648;\n"
        "\tctx.r3.u64 = ctx.r3.u64 | 16389;\n"
        "\tctx.r1.s64 = ctx.r1.s64 + 2112;\n"
        "\t__restgprlr_28(ctx, base);\n"
        "\treturn;\n"
        "}\n"
        f"DEFINE_REX_FUNC({TARGET}) {{ {TARGET}_impl(ctx, base, false); }}\n"
        'extern "C" void sub_82AC8730_resume_82AC8784(PPCContext& ctx, u8* base) { '
        f"{TARGET}_impl(ctx, base, true); }}\n"
    )
    body = stripped + "\n" + suffix

    header = (
        "bool RestoreGuestContextSwitch(PPCContext& ctx);\n\n"
        f"static void {TARGET}_impl(PPCContext& ctx, u8* base, bool resume_at_82AC8784) {{\n"
        "\tu32 ea{};\n"
        "\tif (resume_at_82AC8784) goto loc_82AC8784;\n"
    )
    new_text = text[:idx] + header + body + text[body_end:]
    path.write_text(new_text)
    return True


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(
        __file__
    ).parent / "generated" / "default"
    files = sorted(root.glob("nfsuc_recomp.*.cpp"))
    patched = 0
    for f in files:
        if patch(f):
            print(f"patched {f.name}")
            patched += 1
    print(f"post-codegen patch: {patched} file(s) modified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
