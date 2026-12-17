# Especificación: potencia objetivo de TX y estado de calibración (LCN40 rev 3)

Fuente: traza `carga1` de wl en la Pavilion y análisis estático de wl.o. Estado al 2026-12-11.

## Piezas comunes

- **Retención de ganancia** («override»): PHY 0x4B0 bit 7, 0x43B bit 6 y 0x575 bit 12, los tres a la vez. Con ella a 1, la ganancia de
  TX la fijan los registros y no el motor de control de potencia.
- **Ganancia de TX**, cuatro campos:
  - gm = 0x4B5 bits 0–7, pga = 0x4B5 bits 8–15;
  - pad = 0x4FB bits 0–7;
  - dac = 0x439 bits 7–9.
  
  Para escribirla, primero se lee 0x4FB y luego se escriben 0x4B5 completo, 0x4FB (se conserva el byte alto) y 0x439 (se conservan los
  bits 0–6 y 10–11). Después se activa la retención.
- **Multiplicador de banda base:** tabla 0, entrada 0x57 (16 bits), en el byte alto.
- **Lectura de tablas de 32 bits:** se lee primero la mitad baja (0x456) y después la alta (0x457). Al leer la baja, el hardware retiene la
  alta de la misma entrada y avanza el puntero.
- **Modo del control de potencia** (0x4A4 bits 13–15: 0 = apagado, 7 = por hardware). En cada cambio de modo:
  - siempre: 0x6DA bit 6 = (modo HW), 0x6A3 bit 4 = (no HW), 0x4D0 bit 2 = (HW) y 0x478 bits 0–1 = 1 si es HW (0 si no);
  - si el modo no cambia, termina ahí;
  - si se sale de HW: se ponen a cero los desplazamientos de la tabla 7 (0x340–0x353 y 0x80–0xBF) y 0x46E = 0;
  - si se entra en HW:
    - se cargan la potencia por tasa y el objetivo (solo cuando ya se conocen, es decir, después de la init);
    - 0x4A4 bits 0–8 = índice inicial × 2 (90 en esta placa, 0xB4);
    - 0x4A5 bits 10–12 = 0;
    - 0x46E = 1;
    - se lee la palabra 0xE0 de la SHM (wl anota ahí el contador de tramas transmitidas);
    - se quita la retención de ganancia;
  - si se entra en otro modo, se activa la retención;
  - al final, 0x4A4 bits 13–15 = modo.
- **Índice de potencia actual:** en modo HW es 0x473 bits 0–8 / 2; en otro modo, el último índice fijado por software.
- **Potencia por índice** (paso 5 y la estimación del TSSI). Con el control apagado:
  1. se leen de la tabla 7 las entradas 0x140 + i (multiplicador e IQ) y 0xC0 + i (ganancias);
  2. se escribe la ganancia: gm, pga y pad son los bytes 0, 1 y 2 de las ganancias, y dac son los bits 28–30 de la otra entrada;
  3. 0x4FB bits 8–15 = byte 3 de las ganancias (el PA);
  4. multiplicador = bits 20–27 de la entrada IQ, y se vuelve a activar la retención;
  5. corrección IQ/LO de la entrada, solo si la última calibración de TX la dejó distinta de 0 (antes de la primera, nunca): si el
     coeficiente a guardado ≠ 0, tabla 0 en 0x50–0x51 = bits 10–19 y 0–9 de la entrada IQ (una dirección); si el LO guardado ≠ 0,
     tabla 0 en 0x55 = tabla 7 en 0x1C0 + i (lectura de 32 bits). En la Pavilion a = 0 y solo se copia el LO;
  6. se lee la entrada 0x240 + i y se pone 0x6A6 bits 0–12 = valor × 8;
  7. 0x574 bit 13 = 0.

## Init, pasos 5–7

5. Potencia por índice con i = 40. Traza: 0x4B5 = 0x4DF6, 0x4FB = 0xFFFF, multiplicador 0x40, 0x6A6 = 0x280.
6. 0x472 bits 0–7 = valor de la banda (0x46). wl también pondría 0x550 bits 0–9 si su valor fuera mayor que 0 (en esta placa es 0).
7. Mitigación de interferencias, valores del chip 0xA886: 0x472 bits 0–7 = 0x46, 0x432 bits 0–7 = 0xAF, 0xA57 bits 0–7 = 0x61 y
   bits 8–15 = 0x63.

Las 26 escrituras del núcleo coinciden una a una con las de wl.

## Init, paso 12: control de potencia por hardware

1. Se ponen a cero los desplazamientos de la tabla 7.
2. **Estimación del TSSI en reposo** (la lectura del detector sin señal):
   - se guardan el modo, el índice actual, Radio 0xC6 y 0xC7, y PHY 0x410, 0x4DE, 0x4E6 y 0x4E5 (wl también lee 0x4AB);
   - control apagado; se guardan la retención (0x43B bit 6) y la ganancia; retención a 1; potencia por índice 127;
   - 0x4D7 bits 0 y 6 = 1;
   - **preparación del TSSI:**
     - tabla 7, entradas 0–127 y 0x2C0–0x33F = la identidad (0, 1, …, 127), sin el bit de 0x44B;
     - selección de la entrada del TSSI (una lista; Radio 0x1C bits 4–7 = 0 a 20 MHz; 0x637 bits 14–15 = 0);
     - una lista; 0x4A5 bits 0–9 = 0x12C y bits 13–15 = 5 (20 MHz); dos listas más;
     - 0x4D7 bit 3 = 1 y bits 12–14 = 2; se borran los desplazamientos de la tabla 7;
     - tabla 8, entrada 6 (16 bits): tiempo de espera de una muestra, el doble de la suma de:
       - 0x4A5 bits 0–9, 40 y 0x40D bits 0–9;
       - 2^(0x4A5 bits 13–15) y 2^(0x40D bits 12–14);
       - 2 × (2^(0x4A2 bits 12–14) + 0x4A2 bits 0–9).
       
       Con un mínimo de 1600 (en la traza da 1224, así que queda 1600);
     - 0x4A4 bit 12 = 1;
     - tres listas, con Radio 0xCE bit 11 = 0 entre la primera y la segunda (2,4 GHz; rev < 4), y otra lista;
     - 0x4DB, 0x4DC y 0x40A, bits 0–9 y 12–14, = valor de la placa (0x2088); 0x40B = 0x2095 y 0x40C = 0x10AD (mismos bits);
     - Radio 0xC8 bit 8 = 1 y Radio 0x47 bits 8–11 = 0;
   - se guarda el multiplicador y se pone a 0; una lista; 10 µs; 0x4E5 bit 0 = 0 y 0x4DE bit 14 = 0;
   - **trama de prueba OFDM** (la de b43, con PHYCTL1 = 0x1A02 y AUX = 0xD0, como la LCN), con Bluetooth retenido:
     - antes: MMIO 0x6B4 |= 3 y 0x6B8 bits 6–7 = 0;
     - se espera hasta 0,5 s a que la interfaz ECI (0x6F0 = 1, se lee 0x6F2) tenga los bits 4–7 a 0;
     - 0x6B8 bit 7 = 1; se espera hasta 50 ms a que 0x6B6 bit 0 = 0; 0x6B8 bits 6–7 = 1;
     - después: 0x6B4 |= 3 y 0x6B8 bits 6–7 = 0;
   - se lee 0x4AB; **TSSI en reposo = 0x63E bits 0–8** (0xC2 en la traza) → 0x4A6 bits 0–8. 0x63E es un TSSI de 9 bits con signo
     (en wl, `get_tssi` descarta la medida si 0x4AB bit 15 = 0). En la Pavilion, en 1 de cada 4 cargas aproximadamente, una de las
     dos estimaciones lee **0x63E = 0x80FF** (saturado, con 0x4AB = 0x807F y el bit 15 a 1); lo normal es 0x80C1–0x80C2 con 0x4AB =
     0x8070. wl toma la lectura tal cual. **b43 repite la trama** si 0x4AB bit 15 = 0 o la lectura es 0x0FF o 0x100, hasta 4 intentos
     (desde el 2026-12-11; en el chip basta con un segundo intento);
   - 0x44C bit 12 = 0; se restauran el multiplicador, la retención, la ganancia, el índice (40) y el modo; Radio 0xC6 bit 0 y 0xC7
     bit 12; 0x4D0 bits 6–14 = valor de la placa (0x1D4); y se reescriben 0x410, 0x4DE, 0x4E6 y 0x4E5.
3. **Tabla TSSI → potencia** (tabla 7, entradas 0–127, con el bit de 0x44B), con los parámetros PA de la SPROM, b0 = pa0b0,
   b1 = pa0b1 y a1 = pa0b2 (el mismo ajuste que brcmsmac):
   - a = 32768 + a1·t;
   - b = 1024·b0 + 64·b1·t;
   - valor = (2b + a) / (2a), con división entera truncada.
   
   No hay volcado de la SPROM: los tres valores se dedujeron de la tabla de la traza, y la solución es única: **pa0b0 = 6084,
   pa0b1 = −664 y pa0b2 = −73**. b43 usa los de la SPROM si los tiene, y avisa si no coinciden.
4. Una lista; 0x410 bit 7 = 0 (rev < 4); 0x4A8 = 10; 0x4D0 bits 6–14 = 0x1D4; 0x50C bits 0–8 = 0; 0x4A7 bits 0–7 = 0 (el objetivo
   todavía no se conoce).
5. Modo HW.

Las 1284 escrituras del núcleo coinciden una a una con las de wl (con las lecturas del TSSI tomadas de la traza).

- **Argumento en contra:**
  - Tres valores de la placa (0x2088, 0x1D4 y el índice inicial 90) son medidos, no leídos de la SPROM. Su origen en wl son campos
    internos todavía sin identificar.
  - La espera de la ECI puede tardar hasta 0,5 s si el Bluetooth está muy activo.
  - En otra placa con otros parámetros PA, el ajuste deducido no vale; por eso se prefiere la SPROM.

## Recálculo de la potencia objetivo

wl lo hace al final de la init (después del paso 16 y de la diversidad de RX) y después de cada cambio de canal.

1. Se guarda PHY 0x4A4 (control de potencia; con el motor por hardware activo, los bits 13–15 están a 1).
2. **Retención:**
   - PHY 0x6DA bit 6 = 0, 0x6A3 bit 4 = 1, 0x4D0 bit 2 = 0 y 0x478 = 0;
   - 0x46E = 0; a 1 los bits 0x4B0 bit 7, 0x43B bit 6 y 0x575 bit 12;
   - 0x4A4 bits 13–15 = 0 (motor apagado).
3. **Tabla 7** (control de potencia; siempre con PHY 0x44B bit 3 = 1 mientras se escribe, y luego se restaura):
   - 0x340–0x353: 20 desplazamientos por tasa (32 bits con signo). **Cambian por canal**; los canales del borde tienen más recorte;
   - 0x80–0xBF: solo en el chip 0xA886, una constante: 0 y luego 63 veces −12 (propia desde el 2026-12-11).
4. **PHY 0x4A7 = potencia objetivo** (0x24 en la Pavilion, en todos los canales).
5. Se deshace la retención: 0x6DA bit 6 = 1, 0x6A3 bit 4 = 0, 0x4D0 bit 2 = 1, 0x478 = 1, 0x46E = 1, se borran los bits del paso 2
   y 0x4A4 vuelve al valor guardado.

wl apaga el control (paso 2), carga las tablas y el objetivo, y vuelve al modo HW, que las carga otra vez (por eso se escriben tres
veces contando el borrado). El núcleo hace la misma secuencia.

**Cálculo en wl** (código común de potencia y recálculo del LCN40; todo en cuartos de dB). Desde el 2026-12-11 el núcleo lo hace
igual; solo los límites regulatorios son datos de la placa.
1. Por tasa (4 DSSS, 8 OFDM, 8 MCS de una cadena y el resto de modos del `ppr`):
   objetivo = máx(mín(potencia pedida, mín(límite SPROM, límite regulatorio) − recorte de placa), suelo) − recorte por canal.
   - **Límite SPROM:** `maxp2ga0` − 2 · nibble, del nibble bajo al alto. Con SPROM rev ≥ 9, wl lee `cckbw202gpo` (4 DSSS, palabra
     160), `legofdmbw202gpo` (8 OFDM, palabras 162–163) y `mcsbw202gpo` (8 MCS, palabras 178–179); con rev < 9, `cck2gpo`,
     `ofdm2gpo` y `mcs2gpo1 << 16 | mcs2gpo0`. En los valores de 32 bits la primera palabra es la mitad baja.
     - bcma lee todas las revisiones con el formato rev 8, así que b43 los rehace: OFDM = `ofdm2gpo >> 16 | (ofdm5gpo & 0xFFFF)
       << 16`, MCS = `mcs5gpo[1] | mcs5gpo[2] << 16`.
     - En la Pavilion (rev 10): `maxp2ga0` 72, CCK 0x0000, OFDM 0x86444444, MCS 0xB8644444. Límites: DSSS 18 dBm; OFDM 6–36 16,
       48 15 y 54 14 dBm; MCS0–4 16, MCS5 15, MCS6 14 y MCS7 12,5 dBm.
   - **Límite regulatorio:** del CLM de wl (base de datos de Broadcom por país y placa). Ver la tabla de abajo.
   - **Recorte de placa:** `txpwrbckof`. No está en la SPROM, así que wl usa su valor por defecto: 4 (1 dB) en el LCN40, salvo en el
     0xA887.
   - **Recorte por canal:** `2g_cga[canal − 1]`, que tampoco está en la SPROM: 0.
   - El LCN40 suma además un «cambio condicional» al límite SPROM según la temperatura y la batería (`tpc_temp_*`, `tpc_vbat_*`).
     Tampoco está en la SPROM: 0.
   - `sar2g` está en la tabla de la SPROM (rev 9–10), pero el código de wl no lo usa.
2. **Suelo:** ningún objetivo baja de 9 dBm (36), un valor fijo de wl para el LCN40.
3. Mínimo = el menor objetivo habilitado de todo el `ppr`. En la traza siempre es el suelo (los modos que el chip no usa se quedan
   ahí), así que el núcleo toma el suelo. Desplazamiento = objetivo − mínimo. A los 4 DSSS se les suma `cckPwrIdxCorr`, que **wl
   fija en −28 para el 0xA886**.
4. Tabla 7 en 0x340 = −desplazamiento. PHY 0x4A7 = mínimo, acotado entre dos límites:
   - alto = el valor distinto n.º `tssioffsetmax` (8 por defecto) de la tabla TSSI→potencia, contando desde TSSI 0, / 2;
   - bajo = el n.º `tssioffsetmin` (3), contando desde TSSI 127, / 2;
   - si no hay valor n.º n, no hay límite.
   En la Pavilion: 91 y 19, así que no recorta.
5. El hardware busca, para cada trama, el objetivo 0x4A7 − entrada de su tasa.

**Potencia pedida:** en wl, 127 (sin límite) por defecto. En b43 es la que fija mac80211 (la del usuario con `iw`, acotada por la
base regulatoria del kernel); por debajo del suelo no tiene efecto.

**Límites regulatorios de la Pavilion** (dBm), reconstruidos de la traza: límite = objetivo + recorte. En el suelo se toma el mayor
valor compatible. Donde el objetivo coincide con el de la SPROM, el CLM no es el que manda y no se guarda («—»):

| Canales | DSSS | OFDM 6–36 | OFDM 48 | OFDM 54 | MCS0–4 | MCS5 | MCS6 | MCS7 |
|---|---|---|---|---|---|---|---|---|
| 2–10 | 15 | 15 | — | — | 15 | — | — | — |
| 1 | 15 | 14 | 14 | — | 14 | 14 | — | — |
| 11 | 15 | 14,5 | 14,5 | — | 14,5 | 14,5 | — | — |
| 12 | 13,5 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |
| 13 | 10 | 10 | 10 | 10 | 10 | 10 | 10 | 10 |

El `.fw` los guarda como 20 valores con signo por canal (127 = sin límite). Si un canal no tiene valores (el 14), el núcleo usa el
suelo en todas las tasas. Objetivos resultantes (los de wl):

| Canales | CCK | OFDM 6–36 | OFDM 48 | OFDM 54 | MCS0–4 | MCS5 | MCS6 | MCS7 |
|---|---|---|---|---|---|---|---|---|
| 2–10 | 14 | 14 | 14 | 13 | 14 | 14 | 13 | 11,5 |
| 1 | 14 | 13 | 13 | 13 | 13 | 13 | 13 | 11,5 |
| 11 | 14 | 13,5 | 13,5 | 13 | 13,5 | 13,5 | 13 | 11,5 |
| 12 | 12,5 | 9 | 9 | 9 | 9 | 9 | 9 | 9 |
| 13 | 9 | 9 | 9 | 9 | 9 | 9 | 9 | 9 |

Las diferencias entre tasas en los canales 2–10 (OFDM 54, MCS6, MCS7) vienen de la SPROM; el CLM pone un límite casi plano por
canal y solo baja en los canales del borde.

- **Argumento en contra:**
  - Los límites regulatorios solo valen para esta placa y para el país que tenía configurado wl. No se pueden calcular: son una
    tabla certificada de Broadcom, y aquí se reconstruyen de una sola traza.
  - Que el mínimo sea siempre el suelo está observado en la traza (canales 1–13), no deducido del código de los demás modos.

## Calibración de TX

- wl calibra una vez, dentro del cambio de canal de la init (paso 11), en las líneas ~21993–47400 de la traza. Orden: lee PHY 0x4A4;
  modo sordo; actualización del PLL; temperatura; **IQ/LO** (propia desde el 2026-12-11); TSSI en reposo; búsqueda del índice y
  **PAPD**; final.
- **Modo sordo** (rev < 4): PHY 0xA00 = 0 al entrar y 0xFF al salir. Al entrar, PHY 0x440 bit 0 pasa por 0 → 1 → 0; al salir, solo
  bit 0 = 1. PHY 0x410 bit 7 = 1 dentro del modo sordo.
- **PLL:** registro 0 del control del PLL de la PMU, bits 2–21 = 0xC1FF8 (en la Pavilion ya tiene ese valor), y después la petición
  de actualización (control de la PMU, bit 10). En b43 se hace con bcma.
- **Tono de prueba:**
  - Arranque: PHY 0x49C bit 0 = 1 y modo sordo.
  - Número de muestras N = k·40 MHz / f, con el menor k ≥ 1 que da un entero (canal de 20 MHz; N = 2 si f = 0). Si N > 256, no hay
    tono.
  - PHY 0x6D6 bits 0–1 = 0 y PHY 0x6DA bit 3 = 1.
  - Muestras: CORDIC (ángulos en grados en coma fija 16.16, 18 iteraciones, vector inicial 39797 = 1/K). El ángulo empieza en 0 y
    avanza (f·36 / 40 000) · 2¹⁶ / 100 por muestra. Muestra = (I·A redondeado, 10 bits) << 10 | (Q·A redondeado, 10 bits). Van
    a la **tabla 21** desde 0 (32 bits). Es el mismo método que brcmsmac (`wlc_lcnphy_start_tx_tone`).
  - PHY 0x6DA |= 0x8080, PHY 0x642 bits 0–7 = N − 1, PHY 0x640 = 0xFFFF y PHY 0x641 = 0.
  - Disparo, hasta 10 intentos con 1 µs entre ellos: para el motor IQ/LO, PHY 0x453 bit 15 = 1 hasta que PHY 0x644 bit 1 = 1; para
    TX normal, PHY 0x63F bit 0 = 1 hasta que PHY 0x644 bit 0 = 1 (y luego encender TX, aún sin especificar).
  - Parada: lee PHY 0x644 y repite hasta 10 veces: si el bit 0 está activo, apaga TX y pone PHY 0x63F bit 1 = 1; si no y el bit 1
    está activo, PHY 0x453 bit 15 = 0. Espera 1 µs y sale cuando los bits 0–1 de 0x644 son 0. Después, lista de 11 palabras, fin del
    modo sordo y PHY 0x49C bit 0 = 0.
- **IQ/LO** (lo hace a índice fijo):
  1. Guarda el modo del control de potencia (0x4A4 bits 13–15), las ganancias de TX, PHY 0x4FB y el bbmult. Si el modo es 0, guarda
     también el índice actual.
  2. Índice fijo 0x3C (chips 0xA886/0x4314/0xA887). PHY 0x682 = 0x1FF y filtro OFDM id 10.
  3. **Motor del chip** (calibración completa):
     - Guarda PHY 0x6DB, 0x6DA, 0x44B, 0x410, 0x4DE, 0x4E6, 0x4E5 y 0x6F0.
     - PHY 0x6DA |= 0x40. Radio 0x5C–0x5F a desplazamiento 0 (0x88).
     - Tabla 0 en 0x40, 11 valores iniciales: todo 0 salvo la entrada 5 (LO) = valor de la placa `startdiq2g` (por defecto
       0x0A0A).
     - PHY 0x6DA = 0xFFFF; PHY 0x503 bit 3 = 1. Lee PHY 0x4A4 dos veces y pone el bit 12 a 1. Control de potencia apagado.
     - Lazo de vuelta: guarda PHY 0x4DB, lista de 35 palabras, guarda 25 registros de radio (lista del `.fw`), lista de 32, guarda
       PHY 0x4FB byte alto, lista de 53. Radio 0x42 (máscara 0xFEC0) = 0x6CC0 (0x6EC0 con una opción de placa que la Pavilion no
       tiene); Radio 0xC8 bits 2–7 = 1; lista de 14 (2,4 GHz); Radio 0xC2 |= 0x6000; Radio 0x25 bits 0–9 = 0xA3; lista de 16;
       guarda PHY 0x4D7.
     - Ganancias: con la ganancia fija activa (PHY 0x43B bit 6), las guarda y las vuelve a escribir tal cual. wl tiene una tabla de
       sustitución, pero su única entrada de 2,4 GHz es la de todas las ganancias a 0, que aquí no se da.
     - PHY 0x453 = 0xAA9; PHY 0x93D = 0xC0; tabla 0 en 0x00 y en 0x20: dos tablas de 20 valores (`.fw`).
     - Prepara el muestreo (como para el TSSI) y arranca un tono de 2,5 MHz con amplitud 0x58 para el motor. PHY 0x6DA = 0xFFFF.
     - Seis comandos, los de la calibración completa de brcmsmac: 0x8434, 0x8334, 0x8084, 0x8267, 0x8056 y 0x8234, con pasos 0x7A97
       (×3), 0x7A87 (×2) y 0x7B97. Para cada uno: PHY 0x6D6 |= 4, PHY 0x452 = pasos, PHY 0x451 = comando y espera a que 0x451 bits
       14–15 = 0 (lectura cada 100 µs, hasta ~0,5 s). Después lee la tabla 0 en 0x60 (11 resultados), los escribe en 0x40 (punto de
       partida del siguiente) y los vuelve a leer.
     - Al final lee 0x60 otra vez: resultados 0–3 → tabla 0 en 0x50 (IQ) y 5–6 → 0x55 (LO). El motor también deja sus valores en
       Radio 0x5C–0x5F.
     - Para el tono, lista de 20 palabras, restaura los 25 registros de radio, PHY 0x4FB byte alto, 0x4D7, 0x4DB, PHY 0x453 = 0,
       las ganancias guardadas, PHY 0x4A4 (segunda lectura), el modo del control de potencia (primera lectura) y los 8 registros del
       principio.
  4. Lee los desplazamientos de Radio 0x5C–0x5F (dos lecturas de cada uno; desplazamiento = nibble bajo − nibble alto), la tabla 0
     en 0x55 (LO) y en 0x50–0x51 (a, b; una dirección).
  5. Para cada entrada i de 0 a 127: lee la tabla 7 en 0x140 + i, cambia los bits 0–19 a a<<10 | b (conserva los 20–31) y la escribe;
     escribe la tabla 7 en 0x1C0 + i = LO. Cada escritura va con PHY 0x44B bit 3 = 1.
  6. Restaura el bbmult, PHY 0x4FB byte alto, las ganancias, el modo del control de potencia (o el índice si estaba apagado), PHY
     0x682 y el filtro OFDM de la placa.
  - Desplazamiento → registro (al restaurar): ((8 − ((x + 1) >> 1)) << 4) | ((x >> 1) + 8), 4 bits cada mitad.
  - **Verificación:** con los resultados del motor tomados de la traza (entradas de tabla volátiles), las 2141 escrituras del tramo
    21770–27014 (temperatura, modo sordo, IQ/LO) son idénticas a las de wl.
- **TSSI en reposo** (líneas 27015–28508): la misma estimación del paso 12, ahora con la corrección IQ/LO ya calibrada (el índice
  127 y la vuelta al índice de antes copian el LO). Después, Radio 0x21 y 0x22 bits 0–1 = 0.
  **Verificación:** las 3165 escrituras de 21770–28516 son idénticas a las de wl.
- **PAPD** (predistorsión del PA; propio desde el 2026-12-11; líneas 28517–47020). wl lo hace si la placa lo activa (`papden2g`).
  La Pavilion usa el modo 2. Parámetros del modo 2 en 2,4 GHz y 20 MHz: PHY 0x673 = 0x18CE, 0x674 = 0x500, 0x67B = 1000,
  0x67C = 0x40CD, campo de 0x6C9 = 1; 0xDB símbolos en la pasada final; índice inicial 0x2D (45; con chip 0xA887 sería 0x1E).
  1. Guarda el índice de potencia actual. **Escala:** PHY 0x682 bit 0 = 1 y bits 1–8 = 0x80.
  2. **Búsqueda del índice**, dos veces: con paso 3 y luego con paso 1. Objetivo: |entrada 0x3F de la tabla 24| = 0xB3 (módulo de
     I y Q, 12 bits con signo cada uno en los bits 0–11 y 12–23). Cada vez:
     - hace una pasada con 0x19 símbolos y PHY 0x67C = 0x47CF;
     - si el módulo queda por debajo del objetivo, el paso es negativo (más potencia);
     - mueve el índice un paso y repite hasta que el módulo cruza el objetivo; se queda con el índice más cercano de los dos
       últimos. Para si el índice sale de 0–127.
     En la traza: 7 pasadas.
  3. **Pasada final** con 0xDB símbolos al índice encontrado (una placa puede fijar otro índice; la Pavilion no).
  4. **Escala después:** módulo M de la entrada 0x3F (raíz entera). Si M > 0xC0, PHY 0x682 bits 1–8 = (bits 1–8) · 0xC0 / M. En la
     traza no cambia.
  5. Vuelve al índice guardado.
- **Una pasada de PAPD** (al índice i, con n símbolos):
  - Guarda el bbmult y PHY 0x86D, y pone 0x86D bit 0 = 0. **PAPD desactivado:** PHY 0x676 bit 7, 0x6DA bit 0 y 0x86C bits 2, 6 y
    10 a 0.
  - Lee PHY 0x4D7 dos veces; pone su bit 3 = 1 y los bits 12–14 = 2.
  - Guarda 17 registros del filtro de TX y pone el filtro OFDM id 12.
  - Guarda 22 registros de PHY y 19 de radio (listas del `.fw`), y Radio 0xA0, 0x9F, 0x38, 0x27, 0x34, 0x21 y 0x72.
  - **Lazo de vuelta:**
    - activado: PHY 0x44C bit 0; 0x4B0 bits 10 y 12 (y el 5 con la opción de LNA externo); 0x4F9 bit 7; 0x53F bits 0, 1 y 3;
      0x571 bits 0–1; 0x4DE bit 9;
    - PHY 0x685 bit 13 = 1 y bit 5 = 0; PHY 0x4EB bits 3–5 = bits 0–2; PHY 0x49C bit 0 = 1.
  - **TX encendido:** PHY 0x576 bit 14 = 1; 0x577 bit 10 = 1; 0x44D (máscara 0x4004) = 0x4000; 0x44C bits 2 y 12 = 1; 0x44D bits
    0–1 = 2; 0x44C |= 3; y en 2,4 GHz: 0x44D (máscara 0x28) = 8, 0x44C bits 3 y 5 = 1, 0x939 y 0x938 bit 11 = 1. (Apagado: 0x577
    bit 10 = 0, 0x44C &= 0xEFD0 y 0x938 bit 11 = 0.)
  - Lista de 20 palabras y tabla de conmutadores. wl la construye con su propia copia del código; para los mapas de la Pavilion sale
    idéntica a la normal. Lista de 16 palabras (2,4 GHz).
  - **Ganancias del lazo** (un grupo de 9 campos): PHY 0x44D bit 0 = activo ? 0 : 1; 0x4B1 (máscara 0xB800, o 0xBA00 con LNA
    externo) = c<<11 | a<<15; 0x4FA bits 8–11 = b; 0x53E (máscara 0x1E7F) = e<<9 | d; 0x570 bits 0–7 = g<<4 | f; 0x4DE bits 4–7 = h.
    Primero con «inactivo» y (a, b, c, d, e, f, g, h) = (5, 0, 0, 4, 2, 0, 3, 0); después el lazo otra vez, PHY 0x44D bit 13 = 1
    y 0x44C bit 11 = 1.
  - Lee las ganancias de TX y fija el índice i. Lista de 10 palabras. **Retiene el Bluetooth.**
  - PHY 0x671 = (tabla 7 en 0x240 + i, bits 0–9) · 8; PHY 0x573 bit 3 = 1; PHY 0x572 bits 5–7 = 1.
  - Lista de 16 palabras (2,4 GHz); Radio 0x21 bits 6–7 = 3 y bits 4–5 = 1; Radio 0x3B = 1 (0xA886/0x4314/0xA887); listas de 27
    y 56 palabras; Radio 0x72 bit 5 = 0; Radio 0xCD bit 6 = 1; lista de 24; lazo; ganancias (activo, c = 2, el resto 0); lista de
    56; Radio 0xC8 bit 4 = 1; Radio 0x42 bit 9 = 0 (con la opción de placa de la IQ/LO, 1); listas de 16 y 16 palabras.
  - Espera 2 µs; PHY 0x440 bit 0 = 0; PHY 0x6DA bit 15 = 1; PHY 0x49C bit 0 = 1 (20 MHz); espera 10 µs.
  - **Ganancia del lazo** g (empieza en 5, paso 3): ganancias con e = g; motor con 0xDB símbolos (PHY 0x6CC = 1). Con a y b = PHY 0x6BA
    y 0x6BB (12 bits con signo): si a² + b² < 2¹⁷, g −= paso; si está en [2¹⁷, 2¹⁸), termina; si no, g += paso. g se limita a 0–9;
    termina tras el paso 0, y si no, el paso baja en 1.
  - Ganancias con g, espera 1 ms y **motor** con n símbolos (PHY 0x67C del llamador, 0x6CC = 0). **Libera el Bluetooth.**
  - **Rango válido:** PHY 0x6B4–0x6B7 forman una máscara de 64 bits (0x6B4 abajo). Si tiene bits: lo = el más bajo y hi = el más alto.
    Las entradas 0..lo−1 de la tabla 24 = la entrada lo (wl también lee la hi, sin usarla); entrada 0 = entrada 1; entrada 0x3F =
    0x3E. Después **anota** la tabla 24 entera y PHY 0x671, 0x673, 0x674, 0x675, 0x679, 0x676 y 0x6DA (es lo que se restaura en
    cada canal). Con la variable `papdmagth2g` (−1 en la Pavilion) habría además un recorte por módulo.
  - Lee la entrada 0x3F (wl guarda 10·log10 de su módulo²; no se escribe en el chip).
  - PHY 0x44C &= 0xFFFC; lazo desactivado; restaura radios, los 22 registros de PHY, la tabla de conmutadores, los 17 del filtro y
    0x4D7 (bit 3 y bits 12–14 de las dos lecturas). **PAPD activado**; PHY 0x86D bit 0 como estaba; bbmult.
- **Motor PAPD** (n símbolos; tabla 24 a 0x80000 antes):
  - PHY 0x6A3 bit 0 sube y baja, y bit 1 = 0. Tabla 24, entradas 0–63 = 0x80000, una dirección por entrada.
  - Registros: 0x67A = 3; 0x673; 0x679 = 0; 0x674; lista de 9 palabras; 0x6C9 = campo << 12; lista de 15; 0x6CE = 0x6CB = 0; 0x6CC;
    lista de 12; 0x6A1 = 0x200; 0x6A2 = 0; 0x67E = n; 0x687 = 0x60; 0x640 = (n + 1) · 20 − 1; 0x677 = 0.
  - Tabla 21: 8 muestras (`.fw`). Luego 0x642 = 7 (20 MHz), 0x67B, 0x67C, 0x67D = 0 y bbmult 0.
  - Arranque: 0x6D3 bit 15 sube y baja; 0x68B = 0; 0x676 = 0xB8A1. Espera a que 0x676 bit 0 = 0, con lecturas cada 10 µs hasta 1 s.
- **Final de la calibración:** tabla TSSI→potencia (como en el paso 12), PHY 0x4A8 bits 0–7 = 0x10, el modo del control de potencia
  leído al empezar y fin del modo sordo. wl además deja retenido el Bluetooth si su modo de coexistencia es 3 o 5. b43 no gestiona esa
  coexistencia, así que no lo hace.
- **Verificación:** con los resultados de los motores tomados de la traza, las 13 709 escrituras de 21770–47437 (toda la calibración) y
  las 19 236 de la init completa son idénticas a las de wl. La única excepción es la diversidad de antena (0x44C bit 2), que b43
  aplica al final. Los 13 cambios de canal restauran la tabla PAPD calculada por el núcleo con la misma secuencia que wl.
- **En cada cambio de canal** wl no recalibra, restaura lo guardado. **Propio desde el 2026-12-11** (commit 48ba4de):
  - al final de la init el núcleo lee y guarda el resultado: tabla 0 en 0x50/0x51 (corrección IQ, a y b) y 0x55 (LO); Radio
    0x5C–0x5F; PHY 0x645 y 0x646 bits 0–9;
  - al restaurar: tabla 0 en 0x50–0x51 con una sola dirección y en 0x55; tabla 7 en 0x140–0x1BF, bits 0–19 = a<<10 | b (los bits
    20–27 se conservan) y en 0x1C0–0x23F = LO; Radio 0x5C–0x5F; si hay PAPD, tabla 24 en 0x00–0x3F y PHY 0x671, 0x673, 0x674, 0x675,
    0x679, 0x676 y 0x6DA; PHY 0x645/0x647/0x649 bits 0–9 = x y 0x646/0x648/0x64A = y;
  - al final: PHY 0x6D1 bit 2 = 0 y PHY 0x676 bit 7 = 1.
  
  La tabla 24 y los 7 registros del PAPD que se restauran son los que anota la última pasada de PAPD (antes de completar la escala y
  volver al índice), no los del final de la init. La medida de temperatura previa (paso 11) también es propia (`specs/chanspec.md`).
- **En el chip** (2026-12-11, 13 cargas): ningún motor se quedó colgado. PAPD en el índice 52–54, ganancia del lazo 4 y |0x3F| entre
  182 y 202 (objetivo 179; wl en la traza: 53 y 192), con 7 u 8 pasadas. IQ entre −7 y 2 / −14 y −17 (wl: 0 / −15) y TSSI en reposo
  193–194 (wl: 194). b43 registra un resumen de cada calibración («TX cal: …») y avisa si el motor PAPD no termina.
- **Recalibración periódica.** El vigilante de wl corre cada segundo. Su parte del LCN40 repite la calibración completa
  (`calib_modes(2)`, el mismo camino que el modo 8 de la init) en dos casos: si el canal no es el de la última calibración o si pasó
  el periodo «glacial» (120 s; brcmsmac usa los mismos periodos, 15/60/120 s). No la repite si está escaneando, asociándose o con otra
  tarea pendiente.
  - Con el MAC en marcha, antes escribe SHM 0xB8 = 10000 y lo suspende; al final lo reactiva (0xB8 no se restaura).
  - **Orden de cada pasada** (trazas `conectado150` y `largo300`): mitigación de interferencias, recalibración (si toca), índice
    inicial del control por hardware y temperatura.
  - **Mitigación de interferencias** (solo 0xA886; `wlc_lcn40phy_aci_upd`, con nombre en el binario). Desde el 2026-12-12 también
    en b43. Con el MAC suspendido toda la pasada:
    - lee dos contadores del microcódigo: fallos de detección de portadora (SHM 0x10E, `rxcrsglitch`) y tramas con la cabecera
      PLCP mala (SHM 0x10C, `rxbadplcp`). Los nombres y posiciones salen de `struct macstat` de brcmsmac (`d11.h`: el bloque
      empieza en SHM 0xE0 con `txallfrm`, el contador de tramas del índice inicial). Calcula cuántos hubo desde la pasada anterior
      (en 16 bits) y guarda los nuevos;
    - **apagada:** si hubo menos de 1000 fallos y menos de 40 cabeceras malas, la pasada cuenta como «en calma» y anota la hora.
      Si ya pasaron 3 s o más desde la última calma, la enciende (solo la marca: sin escribir nada) y anota la hora;
    - **encendida:** si hubo más de 500 fallos y más de 30 cabeceras malas, hay interferencia: anota la hora y da un paso: PHY
      0x472 bits 0–7 − 3 (hasta 0x36), PHY 0x432 bits 0–7 + 3 con signo (hasta 0xB8), PHY 0xA57 bits 0–7 − 3 (hasta 0x4F) y bits
      8–15 − 3 (hasta 0x51). Escribe los cuatro en ese orden (aunque no cambien) y aplica la secuencia de 20 palabras de los pasos
      4, 6 y 12 del cambio de canal;
    - si pasaron más de 3 s desde la última baliza de nuestra BSS, o lleva encendida 20 s o más sin interferencia, da un paso
      atrás hacia los valores base (0x46, 0xAF, 0x61, 99), los escribe con la misma secuencia y anota la hora. Al volver PHY 0xA57
      bits 8–15 a 99 la apaga. Se repite cada 20 s sin interferencia (o cada pasada sin balizas);
    - el tiempo es el del vigilante (un tic por segundo, también cuando se salta la pasada, y quieto con la interfaz apagada);
    - la init (paso 7) escribe los valores base, la deja apagada y anota la hora; el cambio de canal (paso 12) escribe el valor
      actual de PHY 0xA57 bits 8–15;
    - además avisa a la selección de tasas de wl al encenderse y apagarse; mac80211 no tiene equivalente;
    - **tiempo desde la última baliza:** wl lo pone a 0 al unirse a una BSS (`wlc_BSSinit`) y al recibir una baliza de ella. No
      encontré dónde lo incrementa; de las trazas: asociado o sin asociar la mitigación funciona, y en una IBSS sin vecinos no se
      enciende nunca (cuenta desde la unión). b43 lo calcula así: asociado o en una IBSS, segundos desde la última baliza con
      nuestro BSSID o desde el último cambio de BSSID; si no, 0;
    - con la coexistencia Bluetooth activa, wl puede apagarla (modo de interferencias 0) desde un aviso de Bluetooth; b43 no lleva
      esa coexistencia, así que no aplica;
    - **verificación** (`scripts/verificar_aci.py`): con los contadores de cada pasada de cinco trazas de wl (conectado 150 s y
      300 s, canal11, solo escaneo, IBSS), las 396 pasadas del núcleo escriben exactamente lo mismo que wl. En las conectadas se
      enciende a los pocos segundos de subir la interfaz (la banda de 2,4 GHz de la casa está saturada) y se queda en el tope.
  - En cada pasada del vigilante, fuera de un escaneo, actualiza además el índice inicial del control por hardware y relee la
    temperatura (desde el 2026-12-12 también en b43):
    - si el control por hardware está activo (PHY 0x4A4 bits 13–15 = 7), lee el contador de tramas del microcódigo (SHM 0xE0). Si
      desde la última vez salieron más de 2^npt tramas (npt = 0 en el 0xA886), guarda el contador, toma el índice al que convergió
      el control (PHY 0x473 bits 0–8 / 2) como nuevo índice inicial y lo escribe en PHY 0x4A4 bits 0–8 (en medios pasos). El
      contador también se guarda cada vez que se activa el modo por hardware;
    - el índice inicial empieza en 90 (`initxidx2g`) y lo usan todas las activaciones del modo por hardware siguientes, incluida la
      del final de cada calibración. En la traza `conectado150` pasa de 90 a 76, 75 y 73 mientras hay datos, y la recalibración
      siguiente arranca en 73;
    - el NPT en sí (promediado del TSSI, PHY 0x4A5 bits 10–12) no cambia: el tope `tssimaxnpt` vale 0 por defecto;
    - la secuencia de wl en la traza (0x4A4, SHM 0xE0, 0x4A4, 0x473, 0x4A4 → escritura, y después 0x476, 0x477, 0x479, 0x47A) es la
      misma que la de b43.
  - En b43: desde el 2026-12-12 el vigilante del LCN40 corre **cada segundo** (operación `pwork_1sec`: con ella, el trabajo
    periódico de b43 corre cada segundo y el resto cada 15), en el orden de wl. Recalibra si cambió el canal o si pasaron
    `lcn40_recal` segundos (120 por defecto; 0 = solo en la init). No hace nada durante un escaneo, que b43 marca con el bit «skip
    CFP update» de las host flags. Aplica la misma SHM 0xB8 y la misma suspensión del MAC.
- **Argumento en contra:** que converja en una Pavilion, a temperatura ambiente y en pocos canales, no lo demuestra en caliente ni con
  otra placa. Y la mitigación de interferencias suspende el MAC cada segundo, como wl: con mucho tráfico puede costar algo de
  rendimiento, a cambio de no saturar el receptor.

## Cabecera de TX (ruta de b43)

- `wlc_phytxctl1_calc` se usa para los tipos de PHY 4–8, 0xA (LCN40) y 0xB. Para LCN40, CCK lleva solo el ancho de banda (20 MHz = 2)
  y OFDM, la tabla de tasas legacy, igual que la N-PHY en b43. Por eso b43 rellena `phy_ctl1` también para LCN40.
- **Antena de TX:** para LCN40, wl pone `txchain << 6` = **0x0040** (máscara de cores, el core 0), no 0x00C0 «auto». En la SHM,
  ACK/CTS y respuestas a sondeos = 0x0040, **sin el campo de potencia 0xFC00** que pone b43 por defecto (traza: wl 0x40,
  b43 0xFCC0). El campo de potencia por tasa (bits 10–15) solo se usa en la N-PHY rev > 8.
