#!/usr/bin/env python3
"""Genera el firmware privado de datos del PHY LCN40 rev 3 (b43/lcn40phy_rev3.fw) a partir de wl.o 6.30.223.271.

Este script NO contiene datos de Broadcom: solo direcciones dentro de esa version de wl.o y el formato del archivo.
El archivo generado contiene datos de Broadcom: es privado, igual que el ucode. Nunca se redistribuye.

Uso: python -I extraer_phy_lcn40.py wl.o catalogo.tsv salida.fw [--traza carga1.ops]
     (catalogo.tsv lo produce catalogo_listas.py; con --traza se anaden los tramos de reproduccion medidos en la Pavilion)

Formato (little-endian), definido por nosotros (ver f3/lcn40/lcn40_fw.h):
  cabecera: "L40F", u16 version = 1, u16 numero de entradas
  entrada:  u16 tipo, u16 id, u32 bytes de datos (sin relleno), datos, relleno hasta multiplo de 4
    tipo 1 LISTA        datos: u32 clave, u16 palabras (formato phy_reg_write_array). clave = offset de la lista en .rodata
                        (0x40000000 | offset si esta en .data), o 0x10000 + canal para las listas por canal del sintetizador
                        (canal 0 = lista por defecto)
    tipo 2 TABLA_INIT   id = orden de carga. datos: u16 id de tabla, u16 ancho en bits, u32 offset, u32 n, n valores
                        (u8/u16/u32 segun el ancho)
    tipo 3 RADIO_DEF    datos: pares u16 (direccion, valor) sin el terminador
    tipo 4 CANALES      datos: entradas de 12 bytes (f u16, canal u8, p3..p11 u8)
    tipo 5 BYTES        datos: u32 clave (BLOBS), bytes de un objeto con nombre de wl.o. Claves 0x31000..: limites
                        regulatorios de potencia de TX por canal, reconstruidos de la traza (ver medidos())
    tipo 7 REPRODUCCION datos: u32 clave (TRAMOS), operaciones de 4 bytes: u16 orden, u16 valor. orden>>12 = clase:
                        0 escribir PHY, 1 leer PHY (solo 0x456, que avanza el puntero de tabla), 2 escribir radio,
                        3 esperar <valor> us, 4 escribir SHM compartida; orden & 0xFFF = registro u offset de SHM en bytes.
                        Son escrituras medidas en la traza de wl de la Pavilion (diagnostico y piezas provisionales).
"""
import hashlib, struct, subprocess, sys

MD5_WL = "6889dbd24abf8006de5cc6eddd138518"
T_LISTA, T_TABLA, T_RADIO, T_CANALES, T_BYTES, T_REPRO = 1, 2, 3, 4, 5, 7
ES_DATA = 0x40000000

# Objetos que se copian tal cual (clave = LCN40_B_* de lcn40.h): por nombre de simbolo, o (seccion, offset, bytes) para
# los arreglos locales sin nombre (valores de 9 entradas del paso 12 de chanspec; registros de los filtros de TX)
BLOBS = {1: "LCN40PHY_txdigfiltcoeffs_cck", 2: "LCN40PHY_txdigfiltcoeffs_ofdm", 3: "LCN40PHY_txdigfiltcoeffs_ofdm40",
         4: "dot11lcn40phy_2GHz_gaintable_rev3", 5: "lcn40phy_gain_index_offset_for_pkt_rssi_2g",
         6: (".rodata", 0x2D60D0, 18), 7: (".rodata", 0x2D60B0, 18), 8: (".rodata", 0x2D6090, 18), 9: (".rodata", 0x2D6070, 18),
         10: (".rodata", 0x2D2B00, 34), 11: (".rodata", 0x2D2AD0, 34), 12: (".rodata", 0x2D2AA0, 34),
         # calibracion IQ/LO de TX: registros de radio que guarda (25) y las dos tablas de 20 entradas del motor
         13: (".rodata", 0x2D3530, 50), 14: (".rodata", 0x2D3460, 40), 15: (".rodata", 0x2D3490, 40),
         # calibracion PAPD: registros que guarda (filtro 17, PHY 22, radio 19 de 2,4 GHz) y las 8 muestras de su tono
         16: (".rodata", 0x2D30B0, 34), 17: (".rodata", 0x2D29A0, 44), 18: (".rodata", 0x2D29D0, 38),
         19: (".rodata", 0x2D3030, 32)}

# Tramos de la traza carga1 (lineas) que se guardan como reproduccion (claves = LCN40_REPRO_* de lcn40.h).
# 0x20001: init completo de wl (diagnostico). (Las piezas provisionales 0x22xxx ya no existen: el init es propio.)
# Las de canal (0x21000 + canal) se buscan solas: desde cada escritura del canal en SHM hasta la siguiente.
TRAMOS = {0x20001: (14425, 50566)}
SHM_PASO16 = (47830, 47848)      # escrituras SHM del paso 16 de phy-init.md, dentro del init de wl
FIN_ESCANEO = 94631              # "ip link down" en carga1

# Descriptores de tablas de PHY que carga lcn40_tables_init para la rev 3 en 2,4 GHz sin LNA externo
# (en este orden; comprobado contra la traza carga1: 15 cargas)
DESCRIPTORES = ["dot11lcn40phytbl_info_rev3", "dot11lcn40phytbl_2G_rx_gain_info_rev3"]
RADIO_DEF = "lcn40phy_radio_regs_2065"
CANALES_2065 = (".data", 0xFBCA0, 60)          # tabla de canales de la radio 2065 (lcn40_chan_info_lookup)
LISTAS_CANAL = (".rodata", 0x2D5500, 14, 0x80, 60)  # listas por canal de lcn40_radio_channel_tune (base, n, paso, palabras)


def leer_elf(obj):
    secs, syms = {}, {}
    for l in subprocess.run(["readelf", "-S", "-W", obj], capture_output=True, text=True).stdout.splitlines():
        p = l.replace("[ ", "[").split()
        if len(p) > 5 and p[0].startswith("[") and p[0].strip("[]").isdigit():
            secs[p[0].strip("[]")] = (p[1], int(p[4], 16))
    nombre_sec = {k: v[0] for k, v in secs.items()}
    off_sec = {v[0]: v[1] for v in secs.values()}
    for l in subprocess.run(["readelf", "-s", "-W", obj], capture_output=True, text=True).stdout.splitlines():
        p = l.split()
        if len(p) >= 8 and p[3] == "OBJECT" and p[6] in nombre_sec:
            syms[p[7]] = (nombre_sec[p[6]], int(p[1], 16), int(p[2], 0))
    # relocalizaciones de .rodata: offset -> (simbolo o seccion, addend)
    rel, sec = {}, None
    for l in subprocess.run(["readelf", "-r", "-W", obj], capture_output=True, text=True).stdout.splitlines():
        if l.startswith("Relocation section"):
            sec = l.split("'")[1]; continue
        if sec != ".rela.rodata": continue
        p = l.split()
        if len(p) >= 7 and p[2].startswith("R_X86_64"):
            rel[int(p[0], 16)] = (p[4], int(p[6], 16) * (-1 if p[5] == "-" else 1))
    return off_sec, syms, rel


def main():
    obj, cat, salida = sys.argv[1:4]
    traza = sys.argv[5] if len(sys.argv) > 5 and sys.argv[4] == "--traza" else None
    d = open(obj, "rb").read()
    if hashlib.md5(d).hexdigest() != MD5_WL:
        sys.exit("wl.o no es la version 6.30.223.271 esperada (md5 distinto)")
    off_sec, syms, rel = leer_elf(obj)

    def bytes_en(sec, off, n):
        return d[off_sec[sec] + off: off_sec[sec] + off + n]

    def destino(nombre, addend):
        if nombre in off_sec:
            return nombre, addend
        s, a, _ = syms[nombre]
        return s, a + addend

    entradas = []

    def entrada(tipo, ident, datos):
        # la cabecera lleva la longitud real; el relleno hasta multiplo de 4 va aparte
        entradas.append(struct.pack("<HHI", tipo, ident, len(datos)) + datos + b"\0" * (-len(datos) % 4))

    # 1. listas de registros del catalogo (una vez cada una, aunque se llame desde varios sitios)
    n_listas = 0
    vistas = {}
    for l in open(cat):
        sitio, fn, s, off, n = l.rstrip("\n").split("\t")
        if s not in (".rodata", ".data") or n == "None":
            continue
        clave = int(off, 16) | (ES_DATA if s == ".data" else 0)
        assert clave > 0x2FFFF, "clave de lista en el rango reservado"
        if clave in vistas:
            assert vistas[clave] == int(n), f"lista {clave:#x} con dos longitudes"
            continue
        vistas[clave] = int(n)
        w = bytes_en(s, int(off, 16), 2 * int(n))
        entrada(T_LISTA, n_listas, struct.pack("<I", clave) + w)
        n_listas += 1
    # listas por canal: el canal se deduce de la propia lista (registros del sintetizador 0x84/0x85)
    s, base, n, paso, palabras = LISTAS_CANAL
    canales = {}
    for i in range(n):
        w = struct.unpack("<%dH" % palabras, bytes_en(s, base + i * paso, 2 * palabras))
        canales[i] = w
    asignadas = asignar_canales(canales)
    for i, w in canales.items():
        entrada(T_LISTA, n_listas, struct.pack("<I", 0x10000 + asignadas[i]) + struct.pack("<%dH" % len(w), *w))
        n_listas += 1

    # 2. tablas de init
    orden = 0
    for desc in DESCRIPTORES:
        s, a, tam = syms[desc]
        assert s == ".rodata" and tam % 24 == 0
        for k in range(tam // 24):
            e = a + 24 * k
            _, ln, tid, toff, ancho = struct.unpack("<QIIII", bytes_en(s, e, 24))
            ts, ta = destino(*rel[e])
            nb = ln * ancho // 8
            datos = bytes_en(ts, ta, nb)
            entrada(T_TABLA, orden, struct.pack("<HHII", tid, ancho, toff, ln) + datos)
            orden += 1

    # 3. tabla de radio por defecto (pares hasta 0xFFFF)
    s, a, tam = syms[RADIO_DEF]
    pares = struct.unpack("<%dH" % (tam // 2), bytes_en(s, a, tam))
    fin = next(i for i in range(0, len(pares), 2) if pares[i] == 0xFFFF)
    entrada(T_RADIO, 0, struct.pack("<%dH" % fin, *pares[:fin]))

    # 4. tabla de canales de la radio 2065
    s, a, n = CANALES_2065
    tabla = bytes_en(s, a, 12 * n)
    f0, ch0 = struct.unpack("<HB", tabla[:3])
    assert (f0, ch0) == (2412, 1), "la tabla de canales no empieza en el canal 1"
    entrada(T_CANALES, 0, tabla)

    # 5. objetos con nombre
    for clave, nombre in BLOBS.items():
        s, a, tam = syms[nombre] if isinstance(nombre, str) else nombre
        entrada(T_BYTES, clave, struct.pack("<I", clave) + bytes_en(s, a, tam))

    # 6. valores medidos y tramos de reproduccion (opcional)
    n_repro = n_med = 0
    if traza:
        for clave, datos in sorted(medidos(traza).items()):
            entrada(T_BYTES, clave & 0xFFFF, struct.pack("<I", clave) + datos)
            n_med += 1
        for clave, ops in reproducciones(traza).items():
            entrada(T_REPRO, clave & 0xFFFF, struct.pack("<I", clave) + b"".join(struct.pack("<HH", *o) for o in ops))
            n_repro += 1

    with open(salida, "wb") as f:
        f.write(b"L40F" + struct.pack("<HH", 1, len(entradas)) + b"".join(entradas))
    print(f"{salida}: {n_listas} listas ({len(canales)} por canal), {orden} tablas, {fin // 2} registros de radio, "
          f"{n} canales, {len(BLOBS)} objetos, {n_med} medidos, {n_repro} reproducciones; {sum(map(len, entradas)) + 8} bytes")
    print("canal de cada lista por canal: " + ", ".join(f"#{i}->{asignadas[i]}" for i in sorted(asignadas)))


def leer_traza(traza):
    lineas = []
    for l in open(traza):
        p = l.split()
        if len(p) >= 5 and p[2] in ("PW", "PR", "RW", "MW"):
            lineas.append((int(p[0]), float(p[1]), p[2], int(p[3], 16), int(p[4], 16)))
    return lineas


def tramos_canal(lineas):
    """Canal -> (primera, ultima linea) del primer paso del escaneo por ese canal: desde la escritura del canal en SHM
    (objaddr 0x10028 + dato en 0x164) hasta la siguiente."""
    marcas = []
    for i, (n, t, op, r, v) in enumerate(lineas):
        if op == "MW" and r == 0x160 and v == 0x10028 and n > TRAMOS[0x20001][1]:
            dato = next(x for x in lineas[i + 1:] if x[2] == "MW")
            marcas.append((n, dato[4]))
    res = {}
    for k, (n, canal) in enumerate(marcas):
        fin = marcas[k + 1][0] - 1 if k + 1 < len(marcas) else FIN_ESCANEO
        res.setdefault(canal, (n, fin))
    return res


# Potencia de TX (recalculo de la potencia objetivo, specs/potencia-tx.md): estado final de PHY 0x4A7 y de la tabla 7
# en 0x80..0xBF (igual en todos los canales) y 0x340..0x353 (por canal) despues de cada paso de wl por un canal.
TXPWR_IDX = (0x80, 64)
TXPWR_TASAS = (0x340, 20)


# Calculo de wl (specs/potencia-tx.md): objetivo = max(min(SPROM, regulatorio) - recorte, suelo); entrada en 0x340 =
# -(objetivo - suelo), mas cckPwrIdxCorr en las 4 DSSS; PHY 0x4A7 = suelo (los topes de la tabla TSSI no recortan).
TXPWR_SUELO = 36            # 9 dBm en cuartos de dB, minimo de wl para el LCN40
TXPWR_RECORTE = 4           # txpwrbckof: no esta en la SPROM, wl usa 4 en el LCN40 (salvo 0xA887)
TXPWR_CCK = -28             # cckPwrIdxCorr: wl lo fija en -28 para el 0xA886
TXPWR_SIN_LIMITE = 127
# Limites de la SPROM de la Pavilion (rev 10, leida por b43 el 2026-12-11): maxp2ga0 y los nibbles de cckbw202gpo,
# legofdmbw202gpo y mcsbw202gpo (el nucleo los lee de la SPROM; aqui solo sirven para separar lo regulatorio).
SPROM_MAXPWR, SPROM_CCK, SPROM_OFDM, SPROM_MCS = 72, 0x0000, 0x86444444, 0xB8644444


def limite_sprom(i):
    po, n = (SPROM_CCK, i) if i < 4 else (SPROM_OFDM, i - 4) if i < 12 else (SPROM_MCS, i - 12)
    return SPROM_MAXPWR - 2 * ((po >> (4 * n)) & 0xF)


def limites_txpwr(r4a7, tasas):
    """Limites regulatorios por tasa (cuartos de dB) que, con los de la SPROM, reproducen la tabla 0x340 y PHY 0x4A7 de
    wl en un canal. Donde manda la SPROM, sin limite (127); en el suelo, el mayor valor compatible."""
    assert r4a7 == TXPWR_SUELO, f"PHY 0x4A7 = {r4a7}, no el suelo"
    ent = [v - (1 << 32) if v & 0x80000000 else v for v in tasas]
    lim = []
    for i, e in enumerate(ent):
        obj = -e - (TXPWR_CCK if i < 4 else 0) + TXPWR_SUELO
        assert obj >= TXPWR_SUELO, f"tasa {i}: objetivo {obj} bajo el suelo"
        l = obj + TXPWR_RECORTE
        assert l <= limite_sprom(i), f"tasa {i}: objetivo por encima de la SPROM"
        lim.append(TXPWR_SIN_LIMITE if l == limite_sprom(i) else l)
    for i, l in enumerate(lim):             # de vuelta, como el nucleo (sin limite del usuario)
        obj = max(min(l, limite_sprom(i)) - TXPWR_RECORTE, TXPWR_SUELO)
        assert -(obj - TXPWR_SUELO + (TXPWR_CCK if i < 4 else 0)) == ent[i]
    return lim


def medidos(traza):
    from estado_traza import estado
    lineas = leer_traza(traza)
    puntos = {1: TRAMOS[0x20001][1]}            # canal 1: al final del init de wl
    for canal, (desde, hasta) in tramos_canal(lineas).items():
        puntos.setdefault(canal, hasta)
    res, idx = {}, None
    for canal, hasta in sorted(puntos.items()):
        reg, _, _, _, tablas = estado(traza, 14380, hasta)
        t = [tablas[(7, TXPWR_IDX[0] + i)] for i in range(TXPWR_IDX[1])]
        assert idx is None or t == idx, f"la tabla 7 @0x80 cambia en el canal {canal}"
        idx = t
        tasas = [tablas[(7, TXPWR_TASAS[0] + i)] for i in range(TXPWR_TASAS[1])]
        res[0x31000 + canal] = struct.pack("<20b", *limites_txpwr(reg["P"][0x4A7] & 0xFF, tasas))
    # (tabla 7 @0x80: constante del 0xA886, la calcula el núcleo; solo se comprueba que no cambia entre canales)
    assert idx == [0] + [0xFFFFFFF4] * 63, "la tabla 7 @0x80 no es la constante del 0xA886"
    return res


def reproducciones(traza):
    """Tramos de la traza como operaciones (clase<<12 | registro, valor), con esperas donde la traza muestra un hueco."""
    lineas = leer_traza(traza)
    tramos = dict(TRAMOS)
    for canal, t in tramos_canal(lineas).items():
        tramos[0x21000 + canal] = t
    res = {}
    for clave, (desde, hasta) in sorted(tramos.items()):
        ops, t_ant, objaddr = [], None, None
        for n, t, op, r, v in lineas:
            if n < desde or n > hasta:
                continue
            o = None
            if op == "PW":
                o = (0x0000 | r, v)
            elif op == "PR" and r == 0x456:
                o = (0x1000 | r, 0)
            elif op == "RW":
                o = (0x2000 | r, v)
            elif op == "MW" and clave == 0x20001 and SHM_PASO16[0] <= n <= SHM_PASO16[1]:
                if r == 0x160:
                    objaddr = v
                elif r in (0x164, 0x166) and objaddr is not None and objaddr >> 16 == 1:
                    o = (0x4000 | (((objaddr & 0xFFFF) << 2) + (r - 0x164)), v)
            if o is None:
                continue
            assert (o[0] & 0xFFF) == (o[0] & 0xFFFF) - (o[0] & 0xF000)
            if t_ant is not None:
                hueco = round((t - t_ant) * 1e6)
                if hueco >= 40:
                    ops.append((0x3000, min(hueco, 5000)))
            ops.append(o)
            t_ant = t
        res[clave] = ops
    return res


def asignar_canales(canales):
    """Lee Radio 0x85/0x84 de cada lista y deduce el canal (f = valor * 100000 * 6 / 2^20 / 9 con cristal de 20 MHz,
    specs/chanspec.md paso 5.9). La lista que no corresponde a 2412 + 5(c-1) MHz se toma como la de por defecto (0)."""
    from listas_lcn40 import decodificar
    res = {}
    for i, w in canales.items():
        regs = {r: v for dst, op, r, m, v in decodificar(list(w)) if dst == "R" and op in ("w", "mod")}
        if 0x85 not in regs or 0x84 not in regs:
            res[i] = 0; continue
        q = ((regs[0x85] >> 4) << 20) | ((regs[0x85] & 0xF) << 16) | regs[0x84]   # coma fija 12.20
        v10 = q * (20_000_000 // 100_000 * 6) / (1 << 20)
        f = round(v10 / 90)
        c = (f - 2407) // 5 if f != 2484 else 14
        res[i] = c if 1 <= c <= 14 and 2407 + 5 * c == f else 0
    return res


if __name__ == "__main__":
    sys.path.insert(0, __import__("os").path.dirname(__file__))
    main()
