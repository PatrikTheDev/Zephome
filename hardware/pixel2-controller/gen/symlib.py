"""Load KiCad library symbols, flatten 'extends', list pins."""
import os
from sexpr import parse, find, find_all, Q

KICAD_SYM_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/symbols"
_cache = {}


def load_lib(path):
    if path not in _cache:
        _cache[path] = parse(open(path).read())[0]
    return _cache[path]


def get_symbol(lib_id, extra_libs=None):
    """Return flattened symbol s-expr named lib_id (e.g. 'Device:R')."""
    lib, name = lib_id.split(":", 1)
    path = (extra_libs or {}).get(lib) or os.path.join(KICAD_SYM_DIR, lib + ".kicad_sym")
    root = load_lib(path)
    syms = {s[1]: s for s in find_all(root, "symbol")}
    sym = syms[name]
    ext = find(sym, "extends")
    if ext:
        parent = get_symbol(f"{lib}:{ext[1]}", extra_libs)
        pname = parent[1].split(":", 1)[1]
        out = ["symbol", Q(lib_id)]
        child_props = {p[1]: p for p in find_all(sym, "property")}
        for item in parent[2:]:
            if isinstance(item, list) and item[0] == "property":
                out.append(child_props.pop(item[1], item))
            elif isinstance(item, list) and item[0] == "symbol":
                sub = list(item)
                sub[1] = Q(sub[1].replace(pname, name, 1))
                out.append(sub)
            else:
                out.append(item)
        for p in child_props.values():
            out.append(p)
        return out
    out = list(sym)
    out[1] = Q(lib_id)
    return out


def pins(sym):
    """List of dicts: unit, number, name, type, x, y, angle, length (symbol coords, Y up)."""
    res = []
    for sub in find_all(sym, "symbol"):
        # sub name like Name_U_S
        parts = sub[1].rsplit("_", 2)
        unit = int(parts[1])
        for p in find_all(sub, "pin"):
            at = find(p, "at")
            res.append(dict(unit=unit, number=str(find(p, "number")[1]), name=str(find(p, "name")[1]),
                            type=p[1], x=float(at[1]), y=float(at[2]), angle=float(at[3]) if len(at) > 3 else 0.0,
                            length=float(find(p, "length")[1])))
    return res


if __name__ == "__main__":
    import sys
    for lid in sys.argv[1:]:
        s = get_symbol(lid)
        print("==", lid)
        for p in sorted(pins(s), key=lambda p: (p["unit"], p["number"].zfill(3))):
            print(f'  u{p["unit"]} {p["number"]:>4} {p["name"]:14} {p["type"]:14} ({p["x"]},{p["y"]}) a{p["angle"]}')
