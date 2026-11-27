import struct
import sys

from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86_const import X86_OP_MEM, X86_REG_RIP

IMAGE_SCN_MEM_EXECUTE = 0x20000000


def parse_pe(data):
    lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    machine, num_sections = struct.unpack_from("<HH", data, lfanew + 4)
    if machine != 0x8664:
        raise SystemExit("not an x64 PE")
    opt = lfanew + 24
    if struct.unpack_from("<H", data, opt)[0] != 0x20B:
        raise SystemExit("not PE32+")
    image_base = struct.unpack_from("<Q", data, opt + 24)[0]
    size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
    section_table = opt + struct.unpack_from("<H", data, lfanew + 20)[0]
    sections = []
    for i in range(num_sections):
        off = section_table + 40 * i
        name = data[off : off + 8].split(b"\0")[0].decode(errors="replace")
        vsize, va, rawsize, raw = struct.unpack_from("<IIII", data, off + 8)
        chars = struct.unpack_from("<I", data, off + 36)[0]
        sections.append(
            {"name": name, "vsize": vsize, "va": va, "rawsize": rawsize, "raw": raw, "chars": chars}
        )
    return image_base, sections, size_of_image


def section_for_rva(sections, rva):
    for s in sections:
        if s["va"] <= rva < s["va"] + max(s["vsize"], s["rawsize"]):
            return s
    return None


def code_for(sections, data, rva, size):
    s = section_for_rva(sections, rva)
    if s is None:
        return None
    off = s["raw"] + (rva - s["va"])
    return data[off : off + size]


def runtime_functions(sections, data):
    pd = next((s for s in sections if s["name"] == ".pdata"), None)
    if pd is None:
        return []
    limit = min(pd["rawsize"], pd["vsize"], len(data) - pd["raw"]) // 12 * 12
    functions = []
    for o in range(pd["raw"], pd["raw"] + limit, 12):
        begin, end, _unwind = struct.unpack_from("<III", data, o)
        if begin == 0:
            break
        if end > begin:
            functions.append((begin, end))
    return functions


def scan_code(md, image_base, code, va, targets, sink, bounds):
    end = len(code)
    off = 0
    while off < end:
        chunk_end = min(off + 0x10000, end)
        last = -1
        try:
            for insn in md.disasm(code[off:chunk_end], va + off):
                last = insn.address + insn.size - va
                for op in insn.operands:
                    if op.type == X86_OP_MEM and op.mem.base == X86_REG_RIP:
                        target_rva = insn.address + insn.size + op.mem.disp - image_base
                        if target_rva in targets:
                            sink.setdefault(bounds, []).append((insn, op.mem.disp, target_rva))
        except Exception:
            last = -1
        if last >= off:
            off = last + 1
            continue
        retry = off + 1
        resumed = False
        while retry < min(off + 16, chunk_end):
            try:
                for _ in md.disasm(code[retry:chunk_end], va + retry):
                    resumed = True
                    break
            except Exception:
                pass
            if resumed:
                off = retry
                break
            retry += 1
        if not resumed:
            off = chunk_end


def main():
    if len(sys.argv) < 3:
        raise SystemExit(f"usage: {sys.argv[0]} <pe-file> <rva-hex> [<rva-hex> ...]")
    data = open(sys.argv[1], "rb").read()
    targets = {int(a, 16) for a in sys.argv[2:]}
    image_base, sections, size_of_image = parse_pe(data)
    if len(data) == size_of_image:
        for s in sections:
            s["raw"], s["rawsize"] = s["va"], s["vsize"]
    print(f"image_base={image_base:#x} targets={', '.join(hex(t) for t in sorted(targets))}")

    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    functions = runtime_functions(sections, data)
    hits = {}

    for s in sections:
        if not s["chars"] & IMAGE_SCN_MEM_EXECUTE:
            continue
        size = max(s["vsize"], s["rawsize"])
        covered = 0
        section_functions = []
        for b, e in functions:
            if e > s["va"] and b < s["va"] + size:
                covered += min(e, s["va"] + size) - max(b, s["va"])
                section_functions.append((max(b, s["va"]), min(e, s["va"] + size)))
        if covered >= size * 0.99:
            for b, e in section_functions:
                code = code_for(sections, data, b, e - b)
                if code is not None:
                    scan_code(md, image_base, code, image_base + b, targets, hits, (b, e))
        else:
            print(
                f"note: .pdata covers {covered}/{size} of {s['name']}; using linear sweep",
                file=sys.stderr,
            )
            code = code_for(sections, data, s["va"], size)
            if code is not None:
                scan_code(md, image_base, code, image_base + s["va"], targets, hits, (s["va"], s["va"] + size))

    if not hits:
        print("no hits")
        return
    for (b, e), insns in sorted(hits.items()):
        print(f"function {b:#x}-{e:#x}")
        for insn, disp, target_rva in insns:
            print(f"  {insn.address - image_base:#x}: {insn.mnemonic} {insn.op_str}   ; rip{disp:+#x} -> {target_rva:#x}")


if __name__ == "__main__":
    main()
