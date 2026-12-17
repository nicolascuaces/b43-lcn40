#!/usr/bin/env python3
"""Extrae el firmware del BCM43142 (d11 core rev 33, PHY LCN40) de wl.o en el formato de archivos de b43.

Uso: python -I scripts/extraer_ucode_lcn40.py wl.o <dir_salida> [--traza carga1.ops]
Crea <dir_salida>/b43/{ucode33_lcn40,lcn400initvals33,lcn400bsinitvals33}.fw

Por qué hace falta: el paquete de firmware habitual de b43 (broadcom-wl-6.30.163.46) solo trae versiones vacías de estos
tres archivos. El wl híbrido 6.30.223.271 sí los contiene, pero guarda cada instrucción del ucode en 7 bytes (valor de
56 bits big endian) en lugar de 8. El chip recibe, por instrucción, primero los 32 bits bajos y luego los 24 altos
(comprobado con mmiotrace: 5333 instrucciones = 10666 palabras). b43 sube el .fw palabra a palabra, así que basta con
desempaquetar.

⚠ El resultado es firmware de Broadcom: es solo para el propio hardware. Nunca redistribuirlo ni subirlo a un repo.
Este script no contiene datos de Broadcom, solo nombres de símbolos y el formato."""
import argparse, hashlib, struct, subprocess, sys
from pathlib import Path

MD5_WL = {"6889dbd24abf8006de5cc6eddd138518": "broadcom-wl-dkms 6.30.223.271 x86_64"}
SIM_UCODE, SIM_IV, SIM_BSIV = "d11ucode33_lcn40", "d11lcn400initvals33", "d11lcn400bsinitvals33"

def simbolos(wl):
    """nombre → (desplazamiento en el archivo, tamaño), leyendo la tabla de símbolos y las secciones con readelf."""
    secs = {}
    for l in subprocess.run(["readelf", "-SW", wl], capture_output=True, text=True, check=True).stdout.splitlines():
        l = l.replace("[ ", "[")
        c = l.split()
        if c and c[0].startswith("[") and c[0].endswith("]") and c[0][1:-1].isdigit() and len(c) > 5:
            secs[int(c[0][1:-1])] = int(c[4], 16)          # offset en el archivo
    out = {}
    for l in subprocess.run(["readelf", "-sW", wl], capture_output=True, text=True, check=True).stdout.splitlines():
        c = l.split()
        if len(c) >= 8 and c[7] in (SIM_UCODE, SIM_IV, SIM_BSIV) and c[6].isdigit():
            out[c[7]] = (secs[int(c[6])] + int(c[1], 16), int(c[2]))
    falta = {SIM_UCODE, SIM_IV, SIM_BSIV} - out.keys()
    if falta:
        sys.exit(f"faltan símbolos: {falta}")
    return out

def cabecera(tipo, tam):
    return struct.pack(">cB2xI", tipo, 1, tam)          # struct b43_fw_header: type, ver=1, pad, size (BE)

def ucode_a_palabras(blob):
    if len(blob) % 7:
        sys.exit(f"ucode de {len(blob)} bytes: no es múltiplo de 7")
    pal = []
    for i in range(0, len(blob), 7):
        v = int.from_bytes(blob[i:i + 7], "big")
        pal += [v & 0xFFFFFFFF, v >> 32]                  # primero los 32 bits bajos, luego los 24 altos
    return pal

def version_ucode(pal):
    """Busca las instrucciones que guardan versión/revisión/fecha/hora en SHM (opcode 0x378, como hace b43-fwcutter)."""
    info = {}
    for i in range(0, len(pal), 2):
        v = (pal[i + 1] << 32) | pal[i]
        op3, op2, op1, opc = v & 0x1FFF, (v >> 13) & 0x1FFF, (v >> 26) & 0x1FFF, (v >> 39) & 0xFFF
        if opc == 0x378 and op3 <= 3 and op3 not in info:
            info[op3] = ((op1 & 0xFF) << 8) | (op2 & 0xFF)
    return info

def ivs_a_b43(blob):
    out, n = bytearray(), 0
    for i in range(0, len(blob), 8):
        reg, tam, val = struct.unpack_from("<HHI", blob, i)
        if reg == 0xFFFF:
            break
        if reg & 0x8000:
            sys.exit(f"desplazamiento de IV fuera de rango: {reg:#x}")
        if tam == 4:
            out += struct.pack(">HI", reg | 0x8000, val)
        elif tam == 2:
            out += struct.pack(">HH", reg, val)
        else:
            sys.exit(f"IV con tamaño {tam}")
        n += 1
    return n, bytes(out)

def palabras_subidas(ops):
    """El tramo más largo de escrituras a SHM_DATA (0x164) tras SHM_CONTROL (0x160) = 0x03000000 (ucode)."""
    tramos, cur, ctl = [], [], None
    for l in open(ops):
        c = l.split()
        if len(c) < 5:
            continue
        if c[2] == "MW" and c[3] == "0164":
            cur.append(int(c[4], 16)); continue
        if c[2] == "MW" and c[3] == "0160":
            if ctl == "3000000" and cur: tramos.append(cur)
            cur, ctl = [], c[4]; continue
        if c[2] == "MR" and c[3] in ("03e0", "0120", "0160"):
            continue
        if ctl == "3000000" and cur: tramos.append(cur)
        cur, ctl = [], None
    if ctl == "3000000" and cur: tramos.append(cur)
    return max(tramos, key=len) if tramos else []

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("wl"); ap.add_argument("salida"); ap.add_argument("--traza")
    a = ap.parse_args()
    datos = Path(a.wl).read_bytes()
    md5 = hashlib.md5(datos).hexdigest()
    print(f"wl.o md5 {md5}: {MD5_WL.get(md5, 'DESCONOCIDO (sigo, pero revisa el resultado)')}")
    s = simbolos(a.wl)
    trozo = lambda n: datos[s[n][0]:s[n][0] + s[n][1]]

    pal = ucode_a_palabras(trozo(SIM_UCODE))
    print(f"ucode: {s[SIM_UCODE][1]} bytes = {len(pal) // 2} instrucciones = {len(pal)} palabras")
    v = version_ucode(pal)
    if v:
        fecha = v.get(2, 0); hora = v.get(3, 0)
        print(f"  versión {v.get(0)}.{v.get(1)}  fecha 20{(fecha >> 12) & 0xF:02d}-{(fecha >> 8) & 0xF:02d}-{fecha & 0xFF:02d}"
              f"  hora {hora >> 11:02d}:{(hora >> 5) & 0x3F:02d}:{hora & 0x1F:02d}")
    if a.traza:
        sub = palabras_subidas(a.traza)
        ok = sub == pal
        print(f"  comparación con la traza: {len(sub)} palabras subidas → {'IDÉNTICO ✔' if ok else 'DISTINTO ✘'}")
        if not ok:
            sys.exit(1)

    d = Path(a.salida) / "b43"; d.mkdir(parents=True, exist_ok=True)
    cuerpo = b"".join(struct.pack(">I", w) for w in pal)
    (d / "ucode33_lcn40.fw").write_bytes(cabecera(b"u", len(cuerpo)) + cuerpo)
    for sim, nombre in ((SIM_IV, "lcn400initvals33"), (SIM_BSIV, "lcn400bsinitvals33")):
        n, cuerpo = ivs_a_b43(trozo(sim))
        (d / f"{nombre}.fw").write_bytes(cabecera(b"i", n) + cuerpo)
        print(f"{nombre}: {n} valores iniciales")
    for f in sorted(d.glob("*33*.fw")):
        print(f"  {f}  {f.stat().st_size} bytes")

if __name__ == "__main__":
    main()
