"""Which function an offset from `crashed` is in, by the program's own symbols: python where.py <exe> <offset, hex>...
The pdb lies beside the exe, or where the build left it."""
import ctypes as C, os, sys
from ctypes import wintypes as W


class Symbol(C.Structure):
    _fields_ = [("size", W.ULONG), ("type", W.ULONG), ("a", C.c_uint64 * 2), ("index", W.ULONG), ("length", W.ULONG), ("base", C.c_uint64), ("flags", W.ULONG), ("value", C.c_uint64),
                ("address", C.c_uint64), ("b", W.ULONG * 3), ("named", W.ULONG), ("most", W.ULONG), ("name", C.c_char * 1024)]


class Line(C.Structure):
    _fields_ = [("size", W.DWORD), ("key", C.c_void_p), ("line", W.DWORD), ("file", C.c_char_p), ("address", C.c_uint64)]


exe, d, me, BASE = os.path.abspath(sys.argv[1]), C.WinDLL("dbghelp"), W.HANDLE(1), 0x140000000
d.SymLoadModuleEx.restype = C.c_uint64
d.SymLoadModuleEx.argtypes = [W.HANDLE, W.HANDLE, C.c_char_p, C.c_char_p, C.c_uint64, W.DWORD, C.c_void_p, W.DWORD]
d.SymFromAddr.argtypes = [W.HANDLE, C.c_uint64, C.c_void_p, C.c_void_p]
d.SymGetLineFromAddr64.argtypes = [W.HANDLE, C.c_uint64, C.c_void_p, C.c_void_p]
d.SymSetOptions(0x2 | 0x10)  # readable names, lines
d.SymInitialize(me, None, False)
if not d.SymLoadModuleEx(me, None, exe.encode("mbcs"), None, BASE, 0, None, 0):
    sys.exit("no symbols for " + exe)
for offset in sys.argv[2:]:
    at, into, s, l = BASE + int(offset, 16), C.c_uint64(), Symbol(), Line()
    s.size, s.most, l.size = 88, 1000, C.sizeof(Line)
    named = d.SymFromAddr(me, at, C.byref(into), C.byref(s))
    lined = d.SymGetLineFromAddr64(me, at, C.byref(W.DWORD()), C.byref(l))
    print(offset, s.name.decode("mbcs", "replace") + f"+{into.value:x}" if named else "?", f"{os.path.basename(l.file.decode('mbcs', 'replace'))}:{l.line}" if lined else "")
