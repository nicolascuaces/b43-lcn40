# Especificación: 802.11n (HT20, un flujo) en b43 con LCN40

Fuentes:
- el estándar IEEE 802.11 (formato HT mixto, campos HT-SIG, longitud L-SIG, tabla de MCS y tasa de referencia no HT);
- brcmsmac, código abierto del kernel (`main.c`, `rate.c`, `ampdu.c`), para la forma de la cabecera de TX del microcódigo y la tasa de
  respuesta;
- las trazas de wl en la Pavilion;
- el desensamblado de wl, solo para comparar tres funciones: `wlc_phytxctl1_calc`, `wlc_compute_plcp` y `wlc_calc_lsig_len`.

Estado al 2026-12-12; falta la prueba en el hardware.

**Comparación con wl:**
- **`wlc_phytxctl1_calc`:** con LCN40, para MCS da 20 MHz, SISO y la codificación del MCS en los bits 8–13. Para CCK solo da el ancho;
  la tabla legacy se usa únicamente con PHY LP, SSN y LCN. Las dos cosas coinciden con b43.
- **`wlc_compute_plcp`**, rama HT: MCS (+0x80 con 40 MHz o MCS 32), longitud, y el byte 3 = 0x07, más 0x10 con STBC, 0x40 con LDPC y
  0x80 con intervalo corto. Coincide.
- **`wlc_calc_lsig_len`:** ver la sección de longitud L-SIG.

## Lo que se vio con wl

- **Tasa del enlace:** en las trazas guardadas, wl transmitía a 65 y 72 Mbit/s. Son MCS 7 con un flujo a 20 MHz, con intervalo de guarda
  largo y corto. Por tanto, el chip transmite HT y también con intervalo corto.
- **Límites de recepción:** en la init, wl escribe dos palabras de SHM:
  - 0xBA = 0xFFFF (brcmsmac la llama M_MIMO_MAXSYM, la longitud máxima de una trama recibida, en símbolos);
  - 0x3C = 10 (M_WATCHDOG_8TU, vigilante interno del microcódigo).

  Son los valores que brcmsmac usa con A-MPDU de 64 KiB; con 32 KiB usa 0x8000 y 5. En otros microcódigos, 0x3C era la ubicación del IV por
  defecto (b43 la llama `B43_SHM_SH_DEFAULTIV`), pero b43 no la usa.
- **Bloques de tasa OFDM:** el campo de control de PHY 1 está en el desplazamiento 18 de cada bloque. Para llegar al bloque se usa el puntero
  del mapa directo 0x1C0 y el nibble bajo de la señal de tasa.
  - wl lo lee y lo vuelve a escribir igual (en cada cambio de banda, varias veces por traza). Por tanto, el valor viene de los initvals, que
    b43 también carga: 20 MHz, SISO, más la codificación y modulación de la tasa. No hace falta escribir nada.
  - En el desplazamiento 8 va la duración de la respuesta: SIFS + ACK + extensión de señal (60 µs a 6 Mbit/s, 40 µs a 36–54 Mbit/s).
    Viene en los initvals de banda, que b43 también carga.
- **Initvals** (comprobado en el archivo privado): traen 0xBA = 0x8000 y 0x3C = 5, los valores de 32 KiB. wl los sube a 0xFFFF y 10;
  b43 ahora también.

## Cabecera de TX con tasa MCS (formato de microcódigo ≥ 598)

- **PLCP principal y de respaldo (6 bytes):** son los dos símbolos de HT-SIG, sin el CRC (lo pone la PHY):
  - byte 0: MCS (bits 0–6) y ancho de 40 MHz (bit 7, siempre 0 aquí);
  - bytes 1–2: longitud de la PSDU (incluye FCS e ICV);
  - byte 3: suavizado, «no sondeo» y el reservado a 1 (0x07), más el intervalo de guarda corto en el bit 7. Agregación, STBC y LDPC
    quedan a 0;
  - bytes 4–5: 0.
- **Tasa principal** (byte `phy_rate`): el byte 0 de HT-SIG, es decir, el MCS.
- **Palabra de control de PHY:** tipo de trama 2 (HT). Formato mixto, sin la marca de preámbulo corto. La antena es la del núcleo 0, como
  en OFDM.
- **Palabras de control de PHY 1** (principal y de respaldo): 20 MHz y SISO, más la codificación y la modulación del MCS, con la misma
  codificación que las tasas OFDM:

  | MCS | modulación | código | bits por símbolo | tasa de referencia |
  |---|---|---|---|---|
  | 0 | BPSK | 1/2 | 26 | 6 |
  | 1 | QPSK | 1/2 | 52 | 12 |
  | 2 | QPSK | 3/4 | 78 | 18 |
  | 3 | 16-QAM | 1/2 | 104 | 24 |
  | 4 | 16-QAM | 3/4 | 156 | 36 |
  | 5 | 64-QAM | 2/3 | 208 | 48 |
  | 6 | 64-QAM | 3/4 | 234 | 54 |
  | 7 | 64-QAM | 5/6 | 260 | 54 |

  Las tasas de referencia están en Mbit/s; los bits por símbolo son los de datos con 20 MHz y un flujo.
- **Longitud L-SIG** (`mimo_modelen`, y `mimo_ratelen_fb` para el respaldo): es la longitud que hace que una estación sin HT espere toda la
  trama. Vale 3 · (S + 4) − 3:
  - 4 = dos símbolos de HT-SIG, uno de HT-STF y un HT-LTF;
  - S = símbolos de datos en unidades de 4 µs, contados a la tasa del MCS: ⌈(16 + 8 · longitud + 6) · 1000 / k⌉, con k = 1000 · bits
    por símbolo;
  - con intervalo de guarda corto, k = 4 · ⌈bits por símbolo · 2500 / 9⌉, es decir, 4 veces la tasa en kbps (10/9 de la normal,
    redondeada hacia arriba).

  Así lo calculan wl (`wlc_calc_lsig_len`, visto en el desensamblado) y brcmsmac. Con intervalo corto puede quedar 3 bytes por debajo del
  estándar, que redondea por símbolo: 3 · ⌈(TXTIME − extensión − 20) / 4⌉ − 3, con ⌈0,9 · N⌉. Se sigue al fabricante. Comprobado en
  65 312 casos (MCS 0–7, los dos intervalos, de 14 a 4095 bytes): todos iguales a wl.
- **Tipo de trama de respaldo** (`extra_ft`): 2 (HT) si el respaldo es MCS.
- **Duración** (campo del 802.11): mac80211 la deja en 0 con tasas MCS («la hace el hardware»), y este microcódigo no la calcula.
  - Para unicast sin más fragmentos se pone SIFS + ACK. El ACK va a la tasa de respuesta (siguiente sección) que corresponde a la tasa de
    referencia del MCS, como OFDM.
  - La duración de respaldo (`dur_fb`) se calcula igual con la tasa de respaldo.
  - Los fragmentos HT conservan el valor de mac80211.

## Tasa de respuesta (ACK y CTS) — fallo general de b43, corregido

- **Regla de 802.11**, la misma con la que brcmsmac arma su tabla: la tasa básica más alta que no supera la de la trama, de la misma
  modulación (CCK u OFDM). Si no hay ninguna, la obligatoria más alta de esa modulación que no la supere: en OFDM 6, 12 o 24 Mbit/s; en
  CCK, todas son obligatorias.
- **Mapa de wl en las trazas:** de 24 a 54 Mbit/s apunta al bloque de 24 Mbit/s y 6 y 9 al de 6 Mbit/s, aunque la red solo tenía tasas
  básicas CCK.
- **Lo que hacía b43:** usaba `ieee80211_get_response_rate`, que mezcla CCK y OFDM, y luego leía el mapa directo OFDM con el código CCK.
  El router de la Pavilion solo tiene básicas CCK (1, 2, 5.5 y 11), así que el resultado era:
  - ACK a 18 Mbit/s para todas las tramas de 12 a 54 Mbit/s, incluidas las de 12;
  - ACK a 6 Mbit/s para las de 6 y 9.

  Fue por casualidad, según lo que hay en los initvals en esas posiciones.
- **Comprobado:** la función nueva da lo mismo que el algoritmo de brcmsmac con los 4096 conjuntos posibles de tasas básicas (49 152
  casos).

## Recepción

El tipo de trama del estado de PHY 0 (bits 0–1) vale 0 para CCK, 1 para OFDM, 2 para HT y 3 para VHT. Así lo lee wl
(`wlc_recv_compute_rspec`, desensamblado); esta PHY no recibe VHT. En las tramas HT, los 6 bytes de PLCP traen HT-SIG:
- MCS: byte 0, bits 0–6;
- 40 MHz: byte 0, bit 7;
- intervalo de guarda corto: byte 3, bit 7. wl también lee LDPC (bit 6) y STBC (bits 4–5), que aquí no se anuncian.

Antes, b43 tiraba las HT por tomarlas como CCK con PLCP inválida, y mandaba las de tipo 3 a la rama OFDM. Ahora las de tipo 3 cuentan
como PLCP inválida.

## Capacidades anunciadas (parámetros del módulo)

- **`lcn40_ht`** (0 por defecto):
  - 1: HT20, MCS 0–7 (rx_highest 65), SM power save desactivado, A-MPDU de 64 KiB, densidad 8 µs;
  - 2: además el intervalo de guarda corto (rx_highest 72).

  No se anuncian 40 MHz (el código de canal no los tiene), STBC, LDPC ni greenfield.
- **`lcn40_ampdu_rx`** (0 por defecto): acepta sesiones de block ack como receptor. El microcódigo contesta cada A-MPDU con el block ack
  (brcmsmac solo acepta `RX_START` y no configura nada más) y mac80211 reordena. No hay agregación en TX: la marca `AMPDU_AGGREGATION` sigue
  apagada, así que mac80211 nunca la pide.
  - Rechazar `TX_START` no sirve: mac80211 lo reintentaría con cada trama QoS, con un `synchronize_net()` cada vez.
- **Búfer de RX:** con HT anunciado sube a 38 + 4095 bytes, porque un A-MSDU dentro de una sesión de block ack mide hasta 4095.

## Argumento en contra

- Ninguna traza de MMIO ve la cabecera de TX, que va por DMA. Los valores coinciden con los de wl, pero en qué posición de la cabecera
  va cada uno sale de brcmsmac y b43, cuyo microcódigo (610) es anterior al de wl (832). Si un campo se movió entre versiones, las tramas
  MCS saldrán mal, y solo se verá en la Pavilion. Por eso va apagado por defecto y la prueba
  compara cuatro pasadas en la misma sesión (sin HT, HT, HT con intervalo corto, HT con A-MPDU).
- Que el microcódigo conteste los block ack sin configuración se deduce de brcmsmac, no se ha visto. Si no lo hace, el router reintentará y
  la sesión de block ack caerá. Es la pasada 4.
