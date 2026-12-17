# Especificación: cambio de canal LCN40 (chanspec_set)

Estado: borrador 1 (2026-12-10). Fuente: análisis estático de `wl.o` 6.30.223.271. La función es la del hueco `chanspec_set` de la tabla
de operaciones de PHY (`lcn40_chanspec_set` en Ghidra) y sus subrutinas. Convenciones y reglas clean room: las de `phy-init.md`.
Caso descrito: **PHY rev 3, chip 0xA886, 2,4 GHz**. Las ramas de 5 GHz o de otros chips solo se mencionan.

Notación: `f` = frecuencia central en MHz (de la tabla de canales); "20/40" = ancho de banda del chanspec;
`X` = frecuencia del cristal en Hz; `Xk` = X/1000. Todas las divisiones son enteras salvo que se diga otra cosa.

## Tabla de información de canales (`lcn40_chan_info_lookup`)

- Entradas de 12 bytes: bytes 0–1 = `f` (MHz, little-endian), byte 2 = número de canal, bytes 3–11 = nueve parámetros de radio
  por canal (p3…p11). Se busca por número de canal.
- Hay tres tablas según la radio: 2067 (64 entradas, 2,4 + 5 GHz), 2065 (60 entradas) y **2065 rev 2 (14 entradas: solo 2,4 GHz)**.
  Pista (sin confirmar): como el BCM43142 es solo de 2,4 GHz, podría llevar la radio 2065 rev 2.

## Secuencia

1. **Estado genérico:** se registra el nuevo chanspec. Si cambia el ancho de banda, se avisa a la capa MAC (`bmac_bw_set`).
   En 2,4 GHz, una máscara de bits por canal (variable de placa) decide si se usa el LNA externo en este canal.
2. **SFO (sample frequency offset):**
   - PHY 0x657 bits 0–11 = redondeo(f · 2/5)
   - PHY 0x658 bits 0–11 = redondeo(2 621 440 / f)

   ✔ Validado: estas fórmulas reproducen exactamente la tabla fija `lcnphy_sfo_cfg` de brcmsmac (canal 1: 965/1087; LCN escribe los
   mismos registros desde esa tabla).
3. (Opción de placa) Radio 0xC2 bit 11 = 1 y Radio 0xA7 bit 0 = 1.
4. Secuencia corta S (lista de 20 palabras, `lcn40_seq_20w`).
5. **Sintetizador de radio** (`lcn40_radio_channel_tune`; el chip 0xA887 usa otra variante):
   1. Duplicador del cristal: si la opción de placa para la banda vale 1, se usa X' = 2X y Radio 0x7E bit 0 = 1. Si no, X' = X y bit 0 = 0.
   2. V = 9·f en 2,4 GHz (4·f en 5 GHz, además de Radio 0x9D bits 0–2 = 0). Interpretación: proporcional a la frecuencia del VCO.
   3. Radio 0x95 byte bajo = 5.
   4. N = (4·Xk + 5000) / 10000. Radio 0x96 bits 8–15 = N − 1.
   5. D = 4·Xk / (N·1000), restando 1 si (4·Xk/1000) es múltiplo de N. Radio 0x96 byte bajo = D.
   6. Radio 0x93 bits 4–15 = ((N·1000·(D+1)·1024 / Xk) · V / 48 + 1024) / 1024 − 1.
   7. Con V10 = 10·V y Q = (Xk/100)·48: el cociente V10/Q en **coma fija 12.20** (parte fraccionaria redondeada) va a
      Radio 0x9A (bits 4–15 = parte entera, bits 0–3 = 4 bits altos de la fracción) y Radio 0x9B (16 bits bajos de la fracción).
   8. Radio 0x90 bits 5–7 = 3.
   9. Con Q2 = (X'/100 000)·6: V10/Q2 en coma fija 12.20 (**fracción truncada**, no redondeada) va a Radio 0x85 (parte entera << 4 + 4 bits altos de la fracción) y
      Radio 0x84 (16 bits bajos de la fracción).
   10. **Filtro de lazo / bomba de carga:** valores fijos Radio 0x8C bits 0–5 = 0x0E y bits 8–13 = 5; Radio 0x8B bits 0–5 = 5;
       Radio 0x8A y 0x89, los dos campos de 5 bits (bits 0–4 y 8–12) = 0x1F. Radio 0x88 (bits 0–5) y Radio 0x87 (bits 4–9) se
       calculan a partir de V, X' y un parámetro de la SROM por banda.
       → **Pendiente:** fórmula detallada (`specs/pll-loopfilter.md`).
   11. **Arranque del PLL** (`lcn40_pll_start`): lista de 16 palabras, espera de 20 µs, Radio 0x82 bit 6 = 1, espera de 20 µs,
       Radio 0x90 bit 0 = 1, espera de 20 µs, Radio 0x90 bit 1 = 1 y espera de 100 µs.
   12. **Parámetros por canal** (2,4 GHz): Radio 0xC4 bit 10 = 1; Radio 0x9D (máscara 0x3300) ← p4 (bits 12–15) y p3 (bits 8–11);
       Radio 0x28 bits 0–11 ← p6 | p7<<4 | p8<<8; Radio 0x5A bits 8–11 ← p9; Radio 0x61 bits 0–2 ← p10; Radio 0x6B bits 0–2 ← p11.
   13. **Solo chips 0xA886/0x4314:** una lista de 60 palabras **distinta para cada canal 1–13** (y otra por defecto para el resto,
       incluido el 14). Después Radio 0x77 (máscara 0x0F0F) = 0x0606 y Radio 0x61 bits 0–2 = 7 (5 si cierta opción del chip está activa y el canal es de 20 MHz).
       **Lo que deja la lista** (observado en la traza del 2026-12-10, radio 2065, cristal de 20 MHz, canales 1–13): pisa el sintetizador
       y el filtro de lazo que se acaban de calcular. Para nuestro chip, el estado final es el de esta lista, no el de los pasos 5.6–5.10:
       - Radio 0x9A, 0x84 y 0x85: iguales a las fórmulas 5.7 y 5.9.
       - Radio 0x9B: la misma fracción de 5.7, pero **truncada** en vez de redondeada (una unidad menos cuando hay redondeo hacia arriba).
       - Radio 0x93 bits 4–15: la fórmula 5.6 con la constante de redondeo **512** en vez de 1024. Con 20 MHz equivale a
         redondear 0,75·f − 1 (los .5 hacia arriba). Bits 0–3 = 1.
       - Radio 0x95 y 0x96 quedan como en 5.3–5.5. Radio 0x90 queda con los bits 5–7 = 4 (no 3) y los bits 0, 1 y 7 a 1.
       - Filtro de lazo: Radio 0x8C = 0x0D1D, 0x8B = 0x000D, 0x8A = 0x89 = 0x1F1F en todos los canales; Radio 0x88 bits 0–5 y
         Radio 0x87 bits 4–9 cambian solo entre el canal 1 y el resto; Radio 0x6B bits 0–2 bajan de 3 a 1 al subir de canal.
       - Consecuencia: para el 43142 en los canales 1–13 **no hace falta** la fórmula del filtro de lazo (5.10). Basta con poner los valores
         finales. El canal 14 usa la lista por defecto, que no se ha trazado (el regdomain de Colombia no lo escanea).
6. Espera de 10 µs y otra vez la secuencia S.
7. **Radio 0x83** (rev < 4): 2,4 GHz y 20 → 0x0750; 2,4 GHz y 40 → 0x0740 (mismo valor que en la init). En 5 GHz, 0x0710/0x0700 o 0x0750/0x0740 según la sub-banda.
8. **Ajustes de banda base por canal** (`lcn40_chanspec_tweaks`):
   - fs según la banda: 1920 en 2,4 GHz; 3840 o 4320 en 5 GHz (según la sub-banda).
   - PHY 0x960 = redondeo(fs·2^15 / f) − 32768 (16 bits, rev < 4). PHY 0x962 = 0. PHY 0x963 = f / mcd(f, fs).
   - Lista de 12 palabras; rev 1/3: lista de 24 palabras, y después en 2,4 GHz/20: Radio 0x77 (máscara 0x0F0F) = 0x0404 y Radio 0x5A bits 12–15 = 0
     (40: 0x0505 y 0x4000). PHY 0x62A byte bajo = 0x45. PHY 0x800 byte bajo = 0x29 (valor recuperado del ensamblador).
   - Chip 0xA886: **tabla de PHY 8, desplazamiento 1 = 0x00BC** (otros chips: offset 7 = 0x0F, offset 1 = 0x94).
   - rev < 4, en el modo normal (un campo de estado vale 0; pendiente saber cuál):
     20 → ajuste de ganancia en modo 3 (subrutina pendiente) y, si la opción de chip está activa en rev 3, PHY 0x60A bits 0–9 = 0x28 y
     tabla 8 offsets 5 = 4 y 7 = 0x10; después Radio 0xA7 bit 12 = 0. En 40 → Radio 0xA7 bit 12 = 1 y modo 4.
   - Tres ajustes de ganancia (subrutina pendiente) con (índice, valor): en 2,4 GHz/20, (0, 0x15 o 0x1F en el canal 14),
     (1, valor de la SROM o 2 por defecto) y (2, 0). Después PHY 0x448 bits 8–9 = 2.
   - 2,4 GHz: Radio 0xCE bit 2 = 0, Radio 0xC9 bit 0 = 0, Radio 0x58 (máscara 0x3700) = 0x2300 (rev ≠ 6).
   - Radio 0x02 bit 1 = 1.
9. **Relojes de AFE/ADC** (`lcn40_afe_clk_setup`):
   - fs' = 1920 si f < 3500, 3840 si f < 5321 y 4320 en otro caso. PHY 0x6F2 bits 0–12 = fs' / mcd(fs', f).
     PHY 0x6F1 bits 0–14 = redondeo(f·256/15) − 32768 (2,4 GHz; en 5 GHz cambian las constantes).
   - Lista de 20 palabras; rev 1/3: lista de 48 palabras. PHY 0x573 bit 3 = 1; PHY 0x572 bits 5–7 = 3.
   - 20: PHY 0x4EB bits 6–8 = 0 y PHY 0x570 bits 12–13 = 2. 40: PHY 0x4EB bits 6–8 = 2 y PHY 0x570 bits 12–13 = 0.
   - PHY 0x571 bit 3 = 1 → lista de 9 palabras → espera de 100 µs → PHY 0x576 bits 10–11 = 0 → lista de 14 (20) o 13 (40) palabras →
     lista de 13 → espera de 300 µs → lista de 13 → espera de 100 µs → PHY 0x577 bits 0, 6 y 7 = 0 → PHY 0x440 bit 0 = 1 →
     (rev ≠ 6) Radio 0xC8 bit 4 = 1 y Radio 0x42 bit 9 = 0 → PHY 0x577 bit 8 = 1 → PHY 0x576 bit 12 = 1.
   - Interpretación (baja): cambio de reloj del ADC y reset ordenado del front-end analógico.
10. **Banda:** 2,4 GHz → PHY 0x4B0 bit 11 = 0. 5 GHz → PHY 0x4B0 bit 11 = 1 y PHY 0x4B1 bit 14 = 1.
11. **Calibración:** detiene la medición de ruido y lee el sensor de temperatura. Si se puede calibrar: si es el mismo canal que la
    última calibración, la restaura; si no, hace la calibración completa (`calib_modes(8)`). Si no se puede calibrar, aplica la
    calibración guardada de la banda. → `specs/calibraciones.md` (pendiente).
12. **Ajustes de la revisión 3:**
    - lista de 31 palabras; 20: PHY 0xA58 (máscara 0x0FF0) = 0x280; PHY 0x42F bits 3–5 = 3; PHY 0x5FA byte bajo = 0x3E;
    - 40: PHY 0x41F = 0x2D y (si un campo del chip es < 2) PHY 0x471 bits 0–3 = 3; 20: PHY 0x41F = 0x3F y PHY 0x471 bits 0–3 = 5;
    - lista de 15 palabras; PHY 0x5E0–0x5E4 ← 9 valores de 8 bits (dos por registro) y PHY 0x5E5–0x5E9 ← 9 valores de 7 bits
      (dos por registro). Hay un juego de 9+9 valores para 20 y otro para 40 (cuatro tablas fijas de 9 valores);
    - lista de 15 palabras; si la opción del chip está desactivada, PHY 0x577 bit 7 = 1; PHY 0xA57 byte alto = valor de estado;
      **tabla 8, offset 0x3C = 0x14**; PHY 0xA6D byte bajo = 0x1B; PHY 0x572 bits 5–7 = 6 (20) o 3 (40); secuencia S.
13. **Compensación de temperatura** (si está activa en la banda: en 2,4 GHz lo está por defecto): mide la temperatura (como en el
    paso 11), la pasa a grados y le suma un desplazamiento (0 por defecto). Si queda fuera de −75…100 °C no escribe nada. Si no, elige
    una banda con histéresis: h = 5 si la temperatura no bajó desde la última vez (la primera vez se compara con 25 °C), si no 0.
    - por debajo de h − 10 °C («frío»): corrección = byte 0 del ajuste (−5 por defecto);
    - de h − 10 a h («fresco»): byte 1 (−2);
    - de h a h + 50 («normal»): 0;
    - por encima de h + 50 («caliente»): byte 2 (+3).
    Los bytes son de 8 bits con signo; el ajuste por defecto es 0x3FEFB. Escribe base + corrección (base −3 por defecto) en PHY 0xA53
    (byte bajo) y PHY 0xA52 (bits 5–12), los mismos registros que lee la init (paso 6), y guarda la temperatura para la próxima vez.
    En la Pavilion (unos 23 °C) queda en la banda normal: −3 (0xFD), tal como en la traza. Todos los valores son los que wl usa
    cuando la placa no tiene las variables (`temp_offset_2g`, `tempcaladj2g`, `noise_cal_po_2g`, `temp_cal_en_2g`), que solo
    existen en NVRAM.
14. Reanuda la medición de ruido; (chips 0x4334/0xA94E: ACI, no es el nuestro).
15. Lista final de 28 palabras y arranque de una estimación de ruido/IQ.

## Comparación con LCN (brcmsmac `wlc_phy_chanspec_set_lcnphy`)

- LCN: tweaks → tune 2064 → espera de 1 ms → `toggle_afe_pwdn` → SFO desde tabla → filtros IIR de TX → TSSI.
- LCN40 añade: sintetizador calculado a partir del cristal (y no desde una tabla de PLL por canal), reconfiguración de relojes del AFE, calibración
  por canal y compensación de temperatura. Los registros SFO 0x657/0x658 son los mismos.

## Desconocidos / pendientes

- ~~ID de radio real~~ → **0x2065, revisión 0** (traza del 2026-12-10): se usa la tabla de radio 2065 base, no la rev 2.
- ~~La "opción del chip"~~ → es la **revisión del chip** distinta de 0 (la Pavilion tiene la 1); ver `phy-init.md`, «Valores de placa».
  Quedan el campo de estado del paso 8 y las subrutinas de ganancia → más análisis estático.
- Fórmula del filtro de lazo (paso 5.10): solo hace falta para otros chips; para el 0xA886 la sustituye la lista por canal (5.13).
- Valores de la lista por defecto (canal 14 y cualquier otro fuera de 1–13): falta una traza que la use.

## Para verificar en la traza

- Cambio de canal 1 → 6 → 11 con `iw`: Radio 0x84/0x85/0x9A/0x9B deben coincidir con las fórmulas de 5.7 y 5.9 para el cristal real.
  **Es la prueba más barata de que la spec es correcta.**
  ✔ **Verificado el 2026-12-10** en la Pavilion (radio 2065, cristal de 20 MHz): coinciden en los 13 canales de un escaneo. Pendiente: hay una
  escritura extra de 0x9B con el resultado truncado en vez de redondeado, y una sintonía inicial con 0x84/0x85 que no corresponden a ningún canal.
- PHY 0x657/0x658/0x960/0x963/0x6F1/0x6F2 por canal.

## Detalle añadido el 2026-12-10

- **Subrutina de modo de ganancia** (m = 3 en 20 MHz): PHY 0x4EB bits 0–5 = m | m << 3; PHY 0x4F2 bits 8–10 = m.
- **Filtro digital de TX** (tipo 0 CCK, 1 OFDM, 2 OFDM 40 MHz): busca el identificador en la tabla de coeficientes de su tipo (cada entrada
  es un identificador de 16 bits y 16 coeficientes) y escribe los 16 coeficientes en los 16 registros de PHY que corresponden al tipo.
  Después aplica una lista común, **aunque no encuentre el identificador**. En los ajustes se llama tres veces: CCK con 0x15 (0x1F en
  el canal 14), OFDM con el valor de la SPROM (2 si no hay) y OFDM40 con 0.
- **Valores de la rev 3** (registros 0x5E0–0x5E9): 9 valores de 8 bits y 9 de 7 bits para 20 MHz, y otros dos juegos para 40 MHz. Los
  juegos que aparecen primero en el binario son los de la rev 1. Para la rev 3 se usan otros.
- **AFE:** la lista larga se elige según la revisión. La rev 3 (y la 1) usan la de 48 palabras y las demás, la de 72. Otra lista es de 14
  palabras en 20 MHz y de 13 en 40.
- **Filtro de lazo** (Radio 0x87/0x88): los valores calculados difieren entre los canales 1–2 y 3–13, pero la lista por canal los pisa
  siempre. Por eso no se implementan.
- **Escaneo:** en cada canal, wl no recalibra. Restaura la calibración guardada (tablas 0, 7 y 24; Radio 0x5C–0x5F; PHY 0x645–0x64A) y
  borra PHY 0x6D1 bit 2. Esto pertenece a la calibración de TX, que no está en F4a.
- La lectura-escritura de Radio 0x90 sin cambio de valor pertenece al filtro de lazo calculado (Radio 0x88 y 0x87, dos escrituras cada
  uno, y luego 0x90). El núcleo no lo hace porque la lista por canal pisa esos valores. Es la única diferencia en la secuencia de
  escrituras de los cambios de canal.

## Medida de temperatura (paso 11 y 13; implementada el 2026-12-11)

- Guarda Radio 0x18, 0x24, 0x42, 0xC2, 0xC8, 0xD8, 0x0F, 0x10 y PHY 0x577, 0x576, 0x6DA, 0x4A4, 0x50C, 0x410, 0x4DE (tres
  lecturas), 0x4E6, 0x4E5 y 0x440.
- Configura el ADC auxiliar: lista de 24 palabras; PHY 0x40B bits 0–9 = 0x95 y bits 12–14 = 2; PHY 0x40C bits 0–9 = 0xAD y bits
  12–14 = 1; lista de 40 palabras; Radio 0x42 y 0xC8 |= 0xC0; lista de 21 palabras.
- Prepara el muestreo, igual que antes de medir el TSSI en reposo: lista de 6 palabras, 10 µs, PHY 0x4E5 bit 0 = 0, PHY 0x4DE bit 14 = 0.
  Después espera 10 µs, pone PHY 0x4D0 bit 5 = 1 y espera 10 µs.
- Lee PHY 0x476, 0x477, 0x479 y 0x47A (9 bits con signo cada uno). Valor bruto = (r477 − r476 − r479 + r47A) / 2, con desplazamiento
  aritmético.
- Restaura todo lo guardado: de 0x4DE primero los bits 4–7 y el bit 9, y al final el valor completo; de 0x4A4 solo el bit 12 y de
  0x50C los bits 0–8. Lee el contador de tramas del microcódigo (SHM 0xE0), que wl guarda junto a la medida.
- **Grados** = (bruto · 189 + 26836 + 128) >> 8 (valores por defecto de `temp_mult`, `temp_add` y `temp_q`, que solo existen en
  NVRAM). En la Pavilion: bruto −111 → 23 °C al arrancar; −98 → 32 °C tras varios minutos transmitiendo.
- **Lectura sin medir** (vigilante): se releen PHY 0x476, 0x477, 0x479 y 0x47A en ese orden, con la misma fórmula y sin tocar nada
  más. Sirve para el registro y para informar la temperatura. Justo después de una calibración no hay muestra nueva: wl lee 0x81FF
  en los cuatro (traza `conectado150`), bruto 0, y lo guarda igual; b43 no lo muestra en el registro.
- Se mide al principio del paso 11 (antes de la calibración o de su restauración) y otra vez en el paso 13.
- **Verificación:** con las lecturas del modelo alineadas, la secuencia de escrituras de los 13 cambios de canal del escaneo es idéntica
  a la de wl. La única excepción es el filtro de lazo calculado (Radio 0x88/0x87, paso 5.10), que la lista por canal pisa después.
- **Argumento en contra:** la conversión a grados es la de wl con sus valores por defecto, no una calibración de este chip; el
  sensor no se ha comparado con un termómetro. Las bandas «frío», «fresco» y «caliente» no se han visto nunca en una traza (la
  Pavilion no pasó de 32 °C).
