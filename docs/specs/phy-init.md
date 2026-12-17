# Especificación: inicialización de la PHY LCN40

Estado: borrador 1 (2026-12-10). Fuente: análisis estático de `wl.o` 6.30.223.271 (función en el hueco `init` de la tabla de
operaciones de PHY, nombrada `lcn40_phy_init` en el proyecto Ghidra). Pendiente de verificar con mmiotrace (paso 9).

Regla clean room: este documento describe el comportamiento del hardware con palabras propias. No contiene código descompilado
ni el contenido de las listas de registros de Broadcom. Donde hace falta una lista, se indica su tamaño y su función, y se deja
el contenido para cuando se mida en el hardware (traza).

## Convenciones

- "PHY r" = registro de PHY `r` (acceso por el par PHY control/data, ver `acceso-registros.md`).
- "Radio r" = registro de radio `r` (par RADIO24 control/data).
- "Lista de N palabras" = secuencia de operaciones de registro en el formato descrito en `acceso-registros.md`.
- Campos del estado del driver interpretados por inferencia (confianza entre paréntesis):
  - **revisión de PHY** (alta): se compara con 0, 1, 2, 3 y 6, que coinciden con los sufijos `rev0/1/3/6` de las tablas LCN40.
    Para el BCM43142, b43 indica LCN40 **rev 3**.
  - **ID de radio** (alta): se compara con 0x2065 y 0x2067. **Revisión de radio** (media): 2 selecciona una variante de la tabla de 2065.
  - **chanspec actual** (alta): bits 14–15 = banda (0 = 2,4 GHz, 3 = 5 GHz) y bits 11–13 = ancho de banda (3 = 40 MHz),
    según el formato de chanspec de Broadcom.
  - **frecuencia del cristal en Hz** (alta): se compara con 37 400 000 y 20 000 000 (±1000).
  - **ID de chip** (alta): 0xA886 = 43142, el nuestro.

## Secuencia (camino de la rev 3, la que corresponde a nuestro chip)

1. **Estado de software.** Pone a cero varias banderas internas (calibraciones hechas, modos). No toca el hardware.
   Decide si hay LNA externo según la banda y las variables de la SPROM. Esto solo afecta a qué tablas se eligen más adelante.
2. **Pulso de reset parcial.** Pone a 1 y después a 0 el bit 8 de PHY 0x44A. Ocurre para cualquier revisión distinta de 0.
3. **Carga de tablas de la PHY** (`lcn40_tables_init`). Escribe las tablas internas de la PHY (índice de tablas `phytbl_info`,
   ganancias RX y tabla de ganancias TX de 2,4 GHz) elegidas según la revisión de PHY y si hay LNA/PA externos. También inicializa
   la tabla de control de conmutadores de antena (`sw_ctrl_tbl_init`), que en el wl es exclusiva del chip 0xA886.
   Las tablas fijas son datos de Broadcom (van en el `.fw`); las calculadas y el origen de los mapas de conmutadores están más abajo
   («Tablas calculadas» y «Valores de placa»).
4. **Bloque de registros de la revisión 1/3:**
   1. una lista de 50 palabras;
   2. Radio 0x83 = 0x0740 si el canal es de 40 MHz, 0x0750 en otro caso;
   3. una lista de 14 palabras. Entre otras cosas, escribe Radio 0x84/0x85 con valores fijos que equivalen a sintonizar 2400 MHz
      con un cristal de 37,4 MHz. Los valores no dependen del cristal real; más tarde los pisa la sintonía del canal (comprobado en la traza);
   4. (solo chip 0x4314, no es el nuestro) una lista extra de 49 palabras;
   5. espera de 1 ms;
   6. una lista de 15 palabras;
   7. PHY 0x448: bit 15 = 1 en 2,4 GHz (0 en 5 GHz); bits 8–9 = 01.
5. **Potencia TX inicial:** fija el índice de potencia TX 40 (`set_tx_pwr_by_index`).
6. **Parámetros por banda** (valores de SPROM/NVRAM que el driver guarda):
   - si el valor elegido es > 0, se escribe en los bits 0–9 de PHY 0x550;
   - otro valor por banda va al byte bajo de PHY 0x472;
   - se leen y se guardan PHY 0x550 (bits 0–9), PHY 0xA53 (byte bajo) y PHY 0xA52 (bits 5–12).
7. **ACI** (solo chip 0xA886): inicializa la mitigación de interferencias (`wlc_lcn40phy_aci_init`, que tiene nombre en el binario).
8. **Init de radio:**
   - Se elige la tabla de valores por defecto según el ID de radio: 0x2067 → tabla 2067; 0x2065 → tabla 2065
     (o su variante rev 2 si la revisión de radio es 2). En la Pavilion (radio 0x2065, registro 0 = 0) se usa la **tabla base**:
     sus 43 entradas aparecen todas en la traza, y ninguna de las que distinguen la rev 2. Si el ID no coincide con ninguno, se salta este punto entero.
   - Formato de la tabla: pares (dirección, valor) de 16 bits, terminados con dirección 0xFFFF. La dirección se enmascara a 14 bits.
     Cada par es una escritura de radio.
   - Revisión de PHY 1/3: Radio 0x3F bits 0–2 = 4; Radio 0x0C (máscara 0x3333) = 0x1103, o 0x1102 si la **revisión del chip** es
     distinta de 0 (ver «Valores de placa»).
   - Fija la corrección LO de TX a 0 (`set_tx_locc(0)`).
   - **Desconocido:** qué radio lleva el BCM43142 (2065 o 2067). Hay que leerlo en el hardware (F2/F3).
9. **Fin del encendido de la radio** (revisión 3 y 6): pone a 0 el bit 15 de Radio 0x0A.
   (Las demás revisiones hacen aquí una lista de 30 palabras, esperan hasta ~100 ms el bit 0 de Radio 0x09 y copian una
   calibración de Radio 0x09 bits 8–11 a Radio 0x0D. Eso no aplica a la rev 3.)
10. **Ajustes fijos de radio:** pone a 0 el bit 15 de Radio 0xC9, a 1 el bit 6 de Radio 0xC3, y en Radio 0x02 (máscara 0xF0) escribe un
    valor de 4 bits que sale de la **OTP del chip** (palabra 0x10; ver «Valores de placa»).
11. **Calibración RC del filtro** (solo la primera vez; las siguientes se restauran los valores guardados):
    - Solo se hace con cristal de 37,4 MHz o de 20 MHz; con otro cristal se salta este paso y el de restaurar.
    - Valor objetivo de conteo: con 37,4 MHz, 0x164 (rev < 4) o 0x16E (rev ≥ 4); con 20 MHz, 0xC6 (rev < 4) o 0xBE (rev ≥ 4).
    - Tres mediciones. Antes de cada una se aplica una lista de registros (20, 12 y 12 palabras). Después se programa el objetivo en
      Radio 0x13 (bits 0–12) y se arranca con Radio 0x12 (configuraciones distintas por medición), se espera 50 µs y se sondea
      Radio 0x14 bit 4 (fin de medición) hasta 10 s. El resultado sale de Radio 0x17 (bits 8–12 en la primera medición, bits 0–4 en
      las otras). La primera medición también ajusta Radio 0x40 bits 0–4 (resultado − 4).
    - Los resultados (valores de 5 bits) se empaquetan en grupos de tres campos de 5 bits y se escriben en PHY 0x933, 0x934, 0x935,
      0x936 y 0x937. De ellos se derivan dos valores que se escriben en PHY 0x53C y 0x53D. Una lista final de 12 palabras restaura
      el estado.
      → Hermana abierta: `wlc_lcnphy_rc_cal` (brcmsmac) escribe los mismos registros 0x933–0x937, pero con un valor fijo en vez de medido.
    - Rev ≥ 4 (no es la nuestra): también guarda PHY 0x964–0x966 y corrige Radio 0xAE con una tabla de 16 entradas.
12. **Init del control de potencia TX** (`lcn40_tx_pwr_ctrl_init`): suspende la MAC, borra los offsets de potencia, configura el
    control y vuelve a activar la MAC. → Spec propia pendiente.
13. **Fija el canal actual** a través del cambio de canal genérico, que llama a `lcn40_chanspec_set`. → `specs/chanspec.md` (pendiente).
14. **Pulso de reset:** PHY 0x44A = 5 y después 0.
15. Una lista final de 16 palabras.
16. **Memoria compartida con el ucode (SHM):** lee la palabra SHM 0x8E (puntero base, en palabras) y escribe en base·2 + {0x54, 0x56,
    0x7A, 0x5E, 0x72, 0x70, 0x74, 0x78} la configuración de las estimaciones de RSSI y de ruido que hace el ucode: si la estimación
    de RSSI está activa, +0x54 = 1 << (log2 de sus muestras), +0x56 = ese log2 y +0x7A = 0; siempre +0x5E = RSSI activa (0/1); si
    la de ruido está activa, +0x72 = 1 << (log2 de sus muestras), +0x70 = ese log2, +0x74 = 1 y +0x78 = 0. Valores en
    «Valores de placa» (constantes de wl). Antes se interpretó, sin base, como coexistencia y antenas.

## Comparación con LCN (brcmsmac `wlc_phy_init_lcnphy`)

- Misma estructura general: tablas → registros base → radio → calibraciones → canal → potencia.
- Diferencias importantes: LCN40 **mide** la constante RC (LCN usa un valor fijo), usa radios 2065/2067 (LCN usa 2064) y carga la
  tabla de radio en formato (dirección, valor), sin las banderas por banda de la tabla de LCN.

## Verificación con la traza `carga1` (2026-12-10, Pavilion, radio 2065 rev 0, cristal de 20 MHz)

El init completo corre durante `ip link up` (no en `modprobe`) y dura ~130 ms. Todos los pasos aparecen y en este orden:

| Paso | Resultado |
|---|---|
| 1–2 | ✔ Antes del pulso hay unas escrituras que no están en el spec: PHY 0x44A = 0x47 y ajustes de 0x577, 0x44C, 0x575, 0x4B0 y 0x4F9 (probablemente del encendido de la PHY desde la capa BMAC, fuera de `phy_init`). Después, el pulso del bit 8 de 0x44A (0x147 → 0x47). |
| 3 | ✔ 24 cargas de tablas de PHY (0x455 = id<<10 \| offset; datos en 0x456/0x457), con lecturas de comprobación. |
| 4 | ✔ Radio 0x83 = 0x0750 (canal de 20 MHz); la espera de 1 ms se ve en las marcas de tiempo (1,003 ms); PHY 0x448 = 0x8100. |
| 5–6 | ✔ PHY 0x550 no se escribe (el valor por banda no es > 0). Se leen 0x550 = 0x013C, 0xA53 y 0xA52, y 0x472 se reescribe igual. |
| 8 | ✔ Tabla de radio 2065 base. Radio 0x3F bits 0–2 = 4. **Radio 0x0C = 0x1102**: el indicador "pendiente" está activo en esta placa. |
| 9–10 | ✔ Radio 0x0A, 0xC9 y 0xC3 como se espera. El campo de 4 bits de Radio 0x02 vale **0xC**. |
| 11 | ✔ RC cal con objetivo **0xC6** (20 MHz, rev < 4). Las tres mediciones dan **6**, así que Radio 0x40 = 2 (6 − 4) y PHY 0x933–0x936 = 0x18C6 (6, 6, 6), 0x937 = 0x00C6; 0x53C = 0x0A8C, 0x53D = 0x1BA3. Unas 35 lecturas de Radio 0x14 por medición; ~2 ms en total. |
| 12–13 | ✔ Tablas de control de potencia; después chanspec (canal 1) y calibración completa → `specs/calibraciones.md`. |
| 14 | ✔ PHY 0x44A = 5 → 0. (Los pulsos 0x47 → 0 anteriores son de chanspec, no de este paso.) |
| 15 | ✔ PHY 0x440 alterna el bit 0. |
| 16 | ✔ SHM: la palabra 0x8E da la base 0x75C; se escriben base·2 + 0x5E, 0x70 (= 6), 0x72 (= 0x40), 0x74 (= 1) y 0x78 (= 0). No se escriben +0x54, +0x56 ni +0x7A (la estimación de RSSI del ucode está desactivada). |

## Para verificar en la traza (paso 9) — original

- Que los registros PHY 0x44A, 0x448, 0x550, 0x472 y 0x933–0x937 aparecen en ese orden durante `modprobe wl` o `ip link up`.
- El ID de radio leído y cuál de las dos tablas de radio se escribe.
- El valor real de la calibración RC (los valores escritos en 0x933–0x937) y si hay cristal de 37,4 o 20 MHz.

## Detalle añadido el 2026-12-10 (análisis estático + traza `carga1`)

### Encendido y apagado (fuera de la init, los llama b43 antes)

- **Analógico** (en b43, `switch_analog`): en revisiones ≤ 5 primero hace PHY 0x44A |= 0x47. Al encender borra los bits 0 y 10 de PHY 0x577.
  Al apagar borra en PHY 0x576 los bits 0–4 y 14, y pone a 1 los bits 0 y 10 de 0x577 (override activo con valor 0).
- **Radio** (en b43, `software_rfkill`): en revisiones ≤ 5 también hace 0x44A |= 0x47. Luego aplica una lista de registros: una de 12
  palabras para encender y otra de 27 para apagar.
- Las escrituras de chipcommon 0x3140/0x3144 que aparecen junto al encendido son la notificación de coexistencia con Bluetooth
  (ECI). Son opcionales para F4a.

### Calibración RC (paso 11), con el detalle de la traza

- **Medición 1:**
  - guarda Radio 0x40, pone a 1 el bit 1 de Radio 0x11 y guarda Radio 0x17;
  - aplica la lista de 20 palabras y escribe el objetivo en Radio 0x13 bits 0–12;
  - borra los bits 3–4 de Radio 0x11 y escribe 0x6355 en Radio 0x12 (máscara 0xFFFD);
  - espera 50 µs y sondea Radio 0x14 bit 4 cada 10 µs; al terminar lee 0x14 una vez más;
  - a = Radio 0x17 bits 8–12. Escribe a − 4 en Radio 0x40 bits 0–4. Además, c = 8 si a > 29, y c = a en otro caso.
- **Medición 2:** guarda 0x17, aplica la lista de 12 palabras, escribe el objetivo y arranca con 0x6301 (máscara 0xFF01). Tras la
  misma espera, b = Radio 0x17 bits 0–4.
- **Medición 3:** otra lista de 12 palabras, el objetivo, y arranque con 0x3001 (máscara 0xFF01). Su resultado no se usa.
- **Resultados** (campos de 5 bits, el primero en los bits 10–14):
  - 0x933 = 0x934 = (a, a, a); 0x935 = (b, a, a); 0x936 = (b, b, b); 0x937 = (c, c) en los bits 0–9;
  - con r8 = b + 0x13, r9 = 2·r8 + 0xE y m = (r8 + r9) / 2:
    - 0x53C = ((m − 3)/2 − 8) | (b + 0xF) << 7;
    - 0x53D = (r9 − 9) << 7 | (m − 9).
  - Comprobado: con b = 6 da 0x0A8C y 0x1BA3, igual que la traza.
- Una lista de 12 palabras restaura el estado.

### Diversidad de antena en RX (después de la init, en b43 `set_rx_antenna`)

- En el chip 0xA886, con diversidad (valor > 1) se ponen a 1 PHY 0x44C bit 2 y el host flag 1 bit 0 del ucode (ANTDIV). wl la activa
  (traza: 0x44C 0x100 → 0x104). Con valor ≤ 1 no hace nada en este chip.
- El mismo valor se consulta en los ajustes de la rev 3 del cambio de canal: con diversidad no se escribe 0x471 = 5.

### Tablas calculadas (paso 3, después de las tablas fijas)

1. **Tabla de ganancias de TX** (128 entradas de 5 bytes: gm, pga, pad, dac y multiplicador; datos de Broadcom en el `.fw`):
   - tabla 7, entradas 0xC0 + i = gm | pga << 8 | pad << 16 | 0xFF << 24 (PA interno, 2,4 GHz; con PA externo sería 0x30);
   - se leen las entradas 0x140–0x1BF y se reescriben con bits 28–30 = dac y bits 20–27 = multiplicador. Se conservan los bits 0–19, que
     son los coeficientes IQ que ya había en el chip.
2. **Tabla 15, conmutadores de antena** (64 entradas de 16 bits). Se arma con dos mapas de la placa de 5 palabras cada uno: M para el
   byte bajo y H para el alto. Para cada estado s (bits 0–5):
   - sel = s bit 0 (cuál byte del par);
   - si s bit 4 (casos de Bluetooth):
     - si M4 bit 9 = 1, sel = M4 bit 10;
     - k = 2 si s bit 3, si no 1 si s bit 5, si no 0;
     - la entrada parte de H3[k] << 8 | M3[k];
     - si M4 bit 8 = 1 se queda así; si no, se le suma (OR) el caso general;
   - caso general: con s bit 2 se usa la palabra 0, con k = 2 si s bit 1 (si no, 0); sin s bit 2 se usa la palabra 1 si s bit 1 (si no, la 2),
     con k = 2 si s bit 5 (si no, 0). Byte k + sel de M y de H.
   
   Antes de la tabla: PHY 0x4E2 bits 0–10 = H4 byte 0 << 8 | M4 byte 0. Mapas de la Pavilion, deducidos de la traza (el ajuste es
   exacto): M = 0x04000400, 0x080C0C08, <addr>, 0, 0x2FF; H = 0. M sale de la variable `swctrlmap_2g` de la SPROM y H vale 0 en
   este chip (ver «Valores de placa»).
3. **Potencia RF por índice** (tabla 7, 0x240 + i): se leen las entradas 0x140–0x1BF y, con m = entrada >> 20:
   - valor ≈ 2·i + 20·log10(m / 64), en medios dB. El cálculo es en punto fijo: log10 con tabla e interpolación, como el
     `qm_log10` de brcmsmac (ISC);
   - con las dos mantisas llevadas al mismo formato q y d = diferencia (saturada a 16 bits), se toma q' = q − 4 (o 4 − q si q < 4);
   - valor = (5·d + i·2^q' + 2^(q'−2)) >> (q' − 1); en la rev 3 se multiplica por 8 y se divide entre 8 (escala de placa 0 = 8);
   - se reproducen los 128 valores de la traza (0, 2, 4, …, 256).
   
   Luego se copia la entrada del primer índice útil (0) a las anteriores, o sea, se reescribe la entrada 0.
4. **Tabla 24:** 256 entradas de 32 bits = 0x80000.

La tabla 7 se escribe con PHY 0x44B bit 3 = 1; las lecturas, sin él. Verificador: estado final igual a wl. En la secuencia de escrituras
solo difieren los bits 0–19 de 0x140–0x1BF, porque el modelo no conoce lo que había antes en el chip (wl leyó ahí restos anteriores).

### Pasos que el núcleo todavía toma de la traza («sustitutos»)

Ninguno desde el 2026-12-11: la init, la calibración de TX y los cambios de canal son propios. La reproducción de la traza queda
solo como diagnóstico (`lcn40_replay=1`).

### Valores de placa (de dónde salen; análisis del 2026-12-12)

Origen de cada valor de la placa o del chip que usan la init, el cambio de canal y las calibraciones. Fuente: la función de attach
del LCN40 en wl y su tabla de variables de SPROM (nombre, revisiones, palabra y máscara de cada variable). Hasta este análisis, varios
eran valores medidos en la Pavilion sin origen conocido.

**Del chip**
- **Revisión del chip** (la del chip, no la de la PHY; la Pavilion tiene la 1). Si es distinta de 0: Radio 0x0C = 0x1102 en el
  paso 8 (si no, 0x1103); en el cambio de canal, Radio 0x61 bits 0–2 = 5 en 20 MHz (si no, 7) y PHY 0x60A bits 0–9 = 0x28 con sus dos
  entradas de la tabla 8; con revisión 0 se pone además PHY 0x577 bit 7. Es la «opción del chip» de `chanspec.md`.
- **OTP, palabra 0x10, bits 0–3** → Radio 0x02 bits 4–7 (paso 10). Si vale 0 o no se puede leer, 10. wl la lee así en los chips
  0xA886, 0x4314 y 0xA887 (en los demás usa 11). Sin SPROM externa, la OTP entera se ve en ChipCommon a partir de 0x800 (palabra n en
  0x800 + 2n); con SPROM externa, wl lee la OTP bit a bit con sus registros de programación (b43 no lo hace y deja el valor por
  defecto). Pavilion: 0xC (traza). Interpretación (baja): un ajuste de fábrica de la radio.
- **Cristal:** reloj ALP de la PMU (20 MHz en la Pavilion).

**De la SPROM, campos que bcma ya lee**
- pa0b0–pa0b2 (palabras 97–99): tabla TSSI → potencia (`potencia-tx.md`).
- rssismf2g, rssismc2g y rssisav2g (palabra 82, bits 0–3, 4–7 y 8–10): PHY 0x4DB, 0x4DC y 0x40A (máscara 0x73FF) =
  rssisav2g << 12 | rssismc2g << 4 | rssismf2g. Pavilion: 8, 8 y 2 → 0x2088.
- Límites de potencia por tasa (`potencia-tx.md`).

**De la SPROM rev 10, palabras que bcma no conserva** (bcma interpreta todas las revisiones con el formato de la rev 8)
- **cckPwrOffset, palabra 218** (16 bits con signo). PHY 0x4D0 bits 6–14 = 2·cckPwrIdxCorr + cckPwrOffset, con cckPwrIdxCorr = −28
  en el 0xA886. La estimación del TSSI en reposo también lo usa: la potencia de referencia CCK es la menor entre p y p + cckPwrOffset,
  así que un valor positivo no cambia nada. Sin la variable (SPROM de otra revisión), wl usa 10 (16 en placas de tipo 0x5E0 desde la
  revisión 0x1203). Pavilion: PHY 0x4D0 = 0x1D4 = −44 → cckPwrOffset = 12.
- **swctrlmap_2g, palabras 220–228:** cuatro valores de 32 bits (palabra baja primero: 220–221, 222–223, 224–225, 226–227) y uno de
  16 bits (228). Es el mapa M de la tabla 15 (arriba). En el 0xA886, los valores 1 y 2 solo usan su mitad baja y se expanden: con
  bytes b0 (bajo) y b1, el valor queda b0, b1, b1, b0 de byte bajo a alto. El mapa alto H queda en 0: en este chip wl no lee
  `swctrlmapext_2g`. Sin la variable, wl elige mapas por defecto según el tipo y la revisión de placa y `extpagain2g` (no recogidos
  aquí; una SPROM rev 10 siempre trae la variable). Pavilion, deducido de la tabla 15 de la traza: 0x04000400, 0x0C08, 0x0400, 0,
  0x2FF (las mitades altas de 1 y 2 no se usan).
- Cómo se leen en b43: se vuelve a leer la imagen de 230 palabras del mismo sitio que bcma (SPROM externa en ChipCommon 0x800, o
  la región de uso general de la OTP en 0x800 + el desplazamiento del registro de disposición de la OTP) y solo se acepta si su
  revisión, `boardflags` (palabra 66) y pa0b0 coinciden con lo que bcma interpretó. La palabra 0x10 de la OTP solo se acepta si la
  imagen leída de esa misma OTP coincide.

**Constantes de wl** (valores por defecto de variables que solo existen en archivos NVRAM; una placa con SPROM no las tiene)
- `initxidx2g` = 90: primer índice del control de potencia por hardware.
- Filtros digitales de TX: CCK 0x15 (0x1F en el canal 14) y OFDM 2.
- `noise_cal_high_gain_2g` = 70 → PHY 0x472 (paso 6).
- `noise_cal_po_2g` = −3 (0xFF significa −3): base del ajuste de ganancia de RX por temperatura (paso 13 del cambio de canal).
- Estimación de ruido y de RSSI del ucode (paso 16): `noise_log_nsamps` = 6, `noise_iqest_en` = 1, `rssi_log_nsamps` = 8 y
  `rssi_iqest_en` = 0.
- `startdiq2g` = 0x0A0A (calibración IQ/LO), índice inicial del PAPD en el modo 2 = 0x2D (lo cambiaría `pacalidx2g`) y
  cckPwrIdxCorr = −28 (0xA886).
- PHY 0xA57 byte alto = 99 al iniciar la mitigación de interferencias (paso 7). No es de la placa: después el vigilante lo
  mueve en pasos de 3 entre 0x51 y 99 según las interferencias (`specs/potencia-tx.md`, «Mitigación de interferencias»).
