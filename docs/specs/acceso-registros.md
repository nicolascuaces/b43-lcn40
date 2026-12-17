# Especificación: acceso a registros PHY y radio (paso 7)

Estado: borrador 1 (2026-12-10). Fuente: análisis estático de las funciones de acceso a registros del wl (`phy_reg_write`,
`write_radio_reg`, `phy_reg_write_array`), contrastado con `ref-b43/b43.h`. Todos los offsets son relativos a la ventana MMIO del core
d11 (802.11) en el BAR0. En mmiotrace se verán sumados a la base del core.

## PHY

- **Escritura:** una sola escritura de 32 bits en el offset **0x3FC**, con el valor `(dato << 16) | registro`. Es decir, escribe
  a la vez PHY_CONTROL (0x3FC, registro) y PHY_DATA (0x3FE, dato). Para b43 son `B43_MMIO_PHY_CONTROL` y `B43_MMIO_PHY_DATA`.
  → **En mmiotrace, cada escritura PHY aparecerá como una sola escritura de 32 bits en +0x3FC.** Las operaciones and/or/mod se
  verán como lectura + escritura.
- **Vaciado del bus PCI:** en un bus PCI, cada cierto número de escrituras seguidas (un contador del driver) se lee 16 bits de
  **0x3E0** (PHY_VER) para forzar el vaciado. b43 hace lo mismo (`B43_MAX_WRITES_IN_ROW`). En las trazas son lecturas que se pueden
  ignorar al comparar.

## Radio

- Según la revisión del core d11: para rev < 24 (salvo 22 en ciertos casos) o rev 27 se usan **0x3F6/0x3FA** (RADIO_CONTROL / DATA_LOW).
  Para las demás se usa **0x3D8/0x3DA** (RADIO24_CONTROL / RADIO24_DATA).
  Nuestro core es rev 33, así que usa **0x3D8 (dirección) + 0x3DA (dato)**, dos escrituras de 16 bits. Coincide con b43 LCN
  (`b43_phy_lcn_op_radio_write`).
- **Vaciado:** cada cierto número de escrituras se lee 32 bits de **0x120** (MACCTL).
- **Lectura:** se escribe en 0x3D8 la dirección **con el bit 0x200 puesto**, y se lee 0x3DA (en la traza las lecturas aparecen como
  `0x2xx`). La escritura usa la dirección sin ese bit. El stub de F3 no lo ponía (corregido el 2026-12-10).

## Listas de operaciones (`phy_reg_write_array`)

- Secuencia de palabras de 16 bits. La longitud se cuenta en palabras.
- Cada entrada empieza con una palabra de operación (los 3 bits altos indican la operación) y una palabra de registro (13 bits bajos).
  Les siguen uno o dos valores:

| Bits 13–15 | Operación | Palabras de la entrada |
|---|---|---|
| 0 (0x0000) | PHY modificar (máscara, valor) | 4 |
| 1 (0x2000) | PHY AND | 3 |
| 2 (0x4000) | PHY escribir | 3 |
| 3 (0x6000) | PHY OR | 3 |
| 4 (0x8000) | Radio modificar (máscara, valor) | 4 |
| 5 (0xA000) | Radio AND | 3 |
| 6 (0xC000) | Radio escribir | 3 |
| 7 (0xE000) | Radio OR | 3 |

(Verificado en el ensamblador, no solo en el decompilado.)

## Tablas de valores por defecto de radio (LCN40)

- Pares (dirección de 16 bits, valor de 16 bits), terminados con dirección 0xFFFF. La dirección se enmascara a 14 bits.

## Avisos de método

- El decompilado de Ghidra **perdió un argumento** en al menos una llamada a la función de "radio modificar" (`lcn40_phy_init`, Radio 0x02).
  Antes de dar por bueno un valor del decompilado, hay que mirar el ensamblador (`objdump -dr`).
- Estructura `pi_fptr` del wl 6.30: tabla de punteros a funciones de cada PHY. Mapa de huecos en `NOTAS.md` (hallazgo 6).

## Tablas de PHY (verificado con la traza)

- 0x455 = id << 10 | desplazamiento. Para tablas de 32 bits se escribe primero la parte alta en 0x457 y luego la baja en 0x456. La
  escritura en 0x456 guarda la entrada y avanza el desplazamiento. **Una lectura de 0x456 también lo avanza.**

## Memoria compartida (SHM) desde el PHY

- Ventana 0x160 (dirección) / 0x164 (dato; 0x166 para la mitad alta). Rutado 1 = compartida, dirección = 1 << 16 | (byte >> 2).
  En b43 equivale a `b43_shm_read16/write16(B43_SHM_SHARED, byte)`.
