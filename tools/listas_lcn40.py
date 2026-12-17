#!/usr/bin/env python3
"""Listas de registros (phy_reg_write_array) del codigo LCN40 de wl.o: decodifica y las localiza en una traza.
Este script no contiene datos de Broadcom: lee wl.o y el catalogo de sitios de llamada (catalogo_listas.py).

Uso:
  python -I listas_lcn40.py wl.o catalogo.tsv                  -> imprime cada lista decodificada
  python -I listas_lcn40.py wl.o catalogo.tsv traza.ops [desde] [hasta]
                                                               -> en que lineas de la traza se ejecuta cada lista
Formato de lista (specs/acceso-registros.md): palabra de operacion (bits 13-15), registro, y 1 o 2 valores.
"""
import struct, subprocess, sys

OPS = {0: ("P", "mod", 2), 1: ("P", "and", 1), 2: ("P", "w", 1), 3: ("P", "or", 1),
       4: ("R", "mod", 2), 5: ("R", "and", 1), 6: ("R", "w", 1), 7: ("R", "or", 1)}


def secciones(obj):
    s = {}
    for l in subprocess.run(["readelf", "-S", "-W", obj], capture_output=True, text=True).stdout.splitlines():
        p = l.replace("[ ", "[").split()
        if len(p) > 5 and p[1] in (".rodata", ".data"):
            s[p[1]] = int(p[4], 16)
    return s


def decodificar(words):
    """-> lista de (destino 'P'/'R', op, reg, mascara, valor)"""
    out, i = [], 0
    while i < len(words):
        dst, op, nv = OPS[words[i] >> 13]
        reg = words[i + 1]
        if nv == 2:
            out.append((dst, op, reg, words[i + 2], words[i + 3]))
        else:
            out.append((dst, op, reg, None, words[i + 2]))
        i += 2 + nv
    if i != len(words):
        raise ValueError("lista mal formada")
    return out


def cargar(obj, cat):
    d = open(obj, "rb").read()
    sec = secciones(obj)
    listas = []
    for l in open(cat):
        sitio, fn, s, off, n = l.rstrip("\n").split("\t")
        if s in sec:
            sitio = f"{sitio}@{s}+{off}"   # un sitio puede tener varias listas (ramas)
        if s not in sec or n == "None":
            listas.append((sitio, fn, None)); continue
        off, n = int(off, 16), int(n)
        w = struct.unpack("<%dH" % n, d[sec[s] + off: sec[s] + off + 2 * n])
        try:
            listas.append((sitio, fn, decodificar(w)))
        except (ValueError, IndexError, KeyError):
            listas.append((sitio, fn, "mal"))
    return listas


def texto(e):
    dst, op, reg, m, v = e
    return f"{dst}{reg:03x} {op} " + (f"{m:04x}:{v:04x}" if m is not None else f"{v:04x}")


def escrituras(ops_path, desde, hasta):
    """Escrituras PHY/radio de la traza: (linea, 'P'/'R', reg, valor)"""
    w = []
    for l in open(ops_path):
        p = l.split()
        if len(p) < 5 or p[2] not in ("PW", "RW"):
            continue
        n = int(p[0])
        if n < desde or n > hasta:
            continue
        w.append((n, p[2][0], int(p[3], 16), int(p[4], 16)))
    return w


def coincide(e, wr):
    dst, op, reg, m, v = e
    if wr[1] != dst or wr[2] != reg:
        return False
    if op == "w":
        return wr[3] == v
    if op == "mod":
        return (wr[3] & m) == (v & m)
    if op == "or":
        return (wr[3] & v) == v
    if op == "and":
        return (wr[3] & ~v & 0xFFFF) == 0
    return False


def main():
    obj, cat = sys.argv[1], sys.argv[2]
    listas = cargar(obj, cat)
    if len(sys.argv) == 3:
        for sitio, fn, ops in listas:
            print(f"== {sitio} {fn}")
            if isinstance(ops, list):
                print("   " + "; ".join(texto(e) for e in ops))
            else:
                print("   (sin datos estaticos)")
        return
    desde = int(sys.argv[4]) if len(sys.argv) > 4 else 0
    hasta = int(sys.argv[5]) if len(sys.argv) > 5 else 10**12
    wr = escrituras(sys.argv[3], desde, hasta)
    hallazgos = []
    for sitio, fn, ops in listas:
        if not isinstance(ops, list) or not ops:
            continue
        for i in range(len(wr) - len(ops) + 1):
            if all(coincide(e, wr[i + k]) for k, e in enumerate(ops)):
                hallazgos.append((wr[i][0], wr[i + len(ops) - 1][0], sitio, fn, len(ops)))
    hallazgos.sort()
    for a, b, sitio, fn, n in hallazgos:
        print(f"{a}-{b}\t{sitio}\t{fn}\t{n} ops")


if __name__ == "__main__":
    main()
